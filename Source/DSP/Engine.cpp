#include "Engine.h"
#include "QuadratureTables.h"

namespace
{
// Nearest designed rate; other rates shift the 90-degree band proportionally.
const QuadratureTable& tableFor(double sr)
{
    const QuadratureTable* best = &kQuadratureTables[0];
    for (auto& t : kQuadratureTables)
        if (std::abs(std::log(t.sampleRate / sr)) < std::abs(std::log(best->sampleRate / sr))) best = &t;
    return *best;
}

int nextPow2(int n) { int p = 1; while (p < n) p <<= 1; return p; }

float wrapPi(float x)
{
    x = std::fmod(x + juce::MathConstants<float>::pi, juce::MathConstants<float>::twoPi);
    if (x < 0) x += juce::MathConstants<float>::twoPi;
    return x - juce::MathConstants<float>::pi;
}

constexpr float kQuietRatio = 0.03f;   // a stretch this far below the bass's level (-15 dB) counts as quiet
}

void Engine::prepare(double sampleRate, int numChannels)
{
    sr = sampleRate;
    numCh = juce::jlimit(1, 2, numChannels);

    maxWindow = (int) std::ceil(kMaxWindowMs * 0.001 * sr);
    slowMax   = (int) std::ceil(kSlowGlideMs * 0.001 * sr);
    quickLen  = juce::jmax(2, (int) std::round(kQuickGlideMs * 0.001 * sr));
    latency   = maxWindow + slowMax;
    delayLen  = latency + 1;

    const auto& table = tableFor(sr);
    ch.assign((size_t) numCh, Channel {});
    for (auto& c : ch)
    {
        for (size_t i = 0; i < c.chI.s.size(); ++i) { c.chI.s[i].a = table.i[i]; c.chQ.s[i].a = table.q[i]; }
        c.dI.assign((size_t) delayLen, 0.0f);
        c.dQ.assign((size_t) delayLen, 0.0f);
        c.dDry.assign((size_t) delayLen, 0.0f);
        c.dLo.assign((size_t) delayLen, 0.0f);
        // 4th-order Butterworth low-pass at kSubsonicHz (double precision: very low cutoff)
        auto design = [this] (Biquad& b, double q)
        {
            const double w = 2.0 * juce::MathConstants<double>::pi * kSubsonicHz / sr, cs = std::cos(w), al = std::sin(w) / (2.0 * q), a0 = 1.0 + al;
            b.b0 = (1.0 - cs) / 2.0 / a0; b.b1 = (1.0 - cs) / a0; b.b2 = b.b0; b.a1 = -2.0 * cs / a0; b.a2 = (1.0 - al) / a0;
        };
        design(c.lo1, 0.5411961); design(c.lo2, 1.3065630);
    }

    const juce::dsp::ProcessSpec spec { sr, 512u, 4u };
    focus.setType(juce::dsp::LinkwitzRileyFilterType::lowpass);
    focus.prepare(spec);

    int histSize = nextPow2(latency + maxWindow + 64);
    histMask = histSize - 1;
    for (auto* v : { &hKick, &hI, &hQ, &hDry, &hKickRaw, &hBassSq }) v->assign((size_t) histSize, 0.0f);

    shortLen = (int) std::round(0.005 * sr);
    riseLag  = (int) std::round(0.010 * sr);
    sqMask   = nextPow2(shortLen + 1) - 1;
    e5Mask   = nextPow2(riseLag + 1) - 1;
    sqHist.assign((size_t) sqMask + 1, 0.0f);
    e5Hist.assign((size_t) e5Mask + 1, 0.0f);
    minE5 = (float) shortLen * 1e-7f;   // ~-70 dBFS: silence and noise floors never count as a kick
    msLen = juce::jmax(1, (int) std::round(0.001 * sr));

    peakDecay  = (float) std::exp(-1.0 / (3.0 * sr));
    kickEnvRel = (float) std::exp(-1.0 / (0.150 * sr));

    setSettings(set);
    reset();
}

void Engine::reset()
{
    focus.reset();
    for (auto& c : ch)
    {
        for (auto* chain : { &c.chI, &c.chQ })
            for (auto& f : chain->s) f.x1 = f.y1 = 0.0;
        std::fill(c.dI.begin(), c.dI.end(), 0.0f);
        std::fill(c.dQ.begin(), c.dQ.end(), 0.0f);
        std::fill(c.dDry.begin(), c.dDry.end(), 0.0f);
        std::fill(c.dLo.begin(), c.dLo.end(), 0.0f);
        c.lo1.z1 = c.lo1.z2 = c.lo2.z1 = c.lo2.z2 = 0.0;
    }
    for (auto* v : { &hKick, &hI, &hQ, &hDry, &hKickRaw, &hBassSq, &sqHist, &e5Hist })
        std::fill(v->begin(), v->end(), 0.0f);
    delayPos = 0;
    e5Sum = 0.0; peak = 1e-12f; kickEnv = 0.0f;
    msMax.fill(0.0f); msPos = msFill = 0; msCur = pastMax = 0.0f;
    sampleIndex = 0; lastOnset = lastHitEnd = -(1ll << 40); lastKickSample = -(1ll << 40);
    hitHead = hitCount = 0;
    cur = g0 = g1 = held = 0.0f; glidePos = 1 << 30;
    lock = lockTarget = 0.0f; lockStep = 0.0f; lockArmed = false; fadeWait = 0; lastAsWas = 0.0f;
    movesMade = movesQuick = movesSlow = movesSkipped = 0;
    aN = aPos = 0; afterCount.store(0);
    kickPresent.store(false); uiLock.store(0.0f);
}

void Engine::setSettings(const Settings& s)
{
    set = s;
    focus.setCutoffFrequency(juce::jlimit(30.0f, 400.0f, s.focusHz));
    window = juce::jlimit(1, maxWindow, (int) std::round(s.windowMs * 0.001 * sr));
    thresh = std::pow(10.0f, s.sensitivityDb / 10.0f);
}

// The detector fires a few ms into the hit (5 ms energy window, focus filter delay). Walk back
// through the raw kick to its first sample, so the angle is in place exactly when the kick starts.
long long Engine::refineOnset(long long n) const
{
    const int span = (int) std::round(0.015 * sr);
    float pk = 0.0f;
    for (long long t = n - span; t <= n; ++t) pk = juce::jmax(pk, std::abs(readHist(hKickRaw, t)));
    if (pk <= 0.0f) return n;
    const int quiet = juce::jmax(2, (int) std::round(0.001 * sr));
    long long onset = n - span;
    for (long long t = n; t >= n - span; --t)
    {
        float m = 0.0f;
        for (long long u = t - quiet + 1; u <= t; ++u) m = juce::jmax(m, std::abs(readHist(hKickRaw, u)));
        if (m < 0.02f * pk) { onset = t + 1; break; }
    }
    return juce::jmin(onset, n);
}

void Engine::computeHit(Hit& h)
{
    // Low-end sum over the kick window: kick . bass rotated by t = c0 cos t + c1 sin t.
    double c0 = 0, c1 = 0, cd = 0, ek = 0, eb = 0, ed = 0, dI = 0, dQ = 0;
    for (int j = 1; j <= window; ++j)
    {
        long long t = h.onset + j;
        double k = readHist(hKick, t), I = readHist(hI, t), Q = readHist(hQ, t), d = readHist(hDry, t);
        c0 += k * I;  c1 += k * Q;  cd += k * d;
        ek += k * k;  eb += 0.5 * (I * I + Q * Q);  ed += d * d;
        dI += d * I;  dQ += d * Q;   // which angle sounds like the bass as it was (for AMOUNT)
    }

    const double mag = std::sqrt(c0 * c0 + c1 * c1);
    const bool informative = ek > 1e-12 && eb > 1e-14 && mag > 1e-9 * std::sqrt(ek * eb);
    auto energyAt = [&] (double a) { return ek + eb + 2.0 * (c0 * std::cos(a) + c1 * std::sin(a)); };
    const double dryE = ek + ed + 2.0 * cd;

    const bool locked = lock > 0.999f && lockTarget > 0.5f;
    h.prevHeld = held;
    h.hasAsWas = (dI * dI + dQ * dQ) > 1e-18;
    if (h.hasAsWas) h.asWas = (float) std::atan2(dQ, dI);
    float target = held;
    h.move = false;
    if (informative)
    {
        const float ideal = (float) std::atan2(c1, c0);
        const float asWas = h.hasAsWas ? h.asWas : ideal;
        const float want = wrapPi(asWas + set.amount * wrapPi(ideal - asWas));
        if (! locked)
            { target = want; h.move = true; }                // locking in: hidden by the fade
        else if ((h.gainOverHeldDb = (float) (10.0 * std::log10(juce::jmax(1e-30, energyAt(want)) / juce::jmax(1e-30, energyAt(held))))) >= kMinMoveDb)
            { target = want; h.move = true; }
        else
            ++movesSkipped;
    }
    h.target = target;
    held = target;

    // Where to move: the quietest 10 ms of the bass between the last hit and this one, if it's quiet
    // enough; else a slow glide over that whole gap, ending as the kick starts.
    const long long spanStart = juce::jmax(h.onset - (long long) slowMax, h.glideStart /* = previous hit's end */);
    const int spanLen = (int) juce::jmax(0ll, h.onset - spanStart);
    double hitMean = 0;
    for (int j = 1; j <= window; ++j) hitMean += readHist(hBassSq, h.onset + j);
    hitMean /= window;
    long long quietAt = -1;
    if (spanLen >= quickLen)
    {
        double run = 0, best = 1e30;
        for (int j = 0; j < quickLen; ++j) run += readHist(hBassSq, spanStart + j);
        for (long long s = spanStart;; ++s)
        {
            if (run < best) { best = run; quietAt = s; }
            if (s + quickLen >= h.onset) break;
            run += readHist(hBassSq, s + quickLen) - readHist(hBassSq, s);
        }
        if (best / quickLen > kQuietRatio * juce::jmax(hitMean, 1e-12)) quietAt = -1;
    }
    const int minLoud = (int) std::round(kMinLoudGlideMs * 0.001 * sr);
    if (quietAt >= 0)
        { h.glideStart = quietAt; h.glideLen = quickLen; if (h.move) ++movesQuick; }
    else
    {
        // No quiet spot: glide over the whole gap. A gap too short for a slow glide (hits back to
        // back) only moves for a big gain, over kMinLoudGlideMs reaching back into the last hit's tail.
        if (spanLen < minLoud && h.move && locked && h.gainOverHeldDb < kBigGainDb)
            { h.move = false; target = h.target = held = h.prevHeld; ++movesSkipped; }
        h.glideLen = juce::jmax(spanLen, minLoud);
        h.glideStart = h.onset - h.glideLen;
        if (h.move) ++movesSlow;
    }
    if (h.move) ++movesMade;

    // LEARN / after-FIX scores, from the bass as it came in (dryE) and as AUTO holds it.
    const double bestE = ek + eb + 2.0 * mag, worstE = juce::jmax(0.0, ek + eb - 2.0 * mag);
    if (informative && bestE - worstE > 1e-9 * bestE)
    {
        // score = share of the low-end swing already won, summed over hits. The swing counts as at
        // least 3 dB, so a hit where the angle can barely change anything reads as fine, not 0 %.
        const double swing = juce::jmax(bestE - worstE, 0.5 * bestE);
        auto scoreOf = [&] (double e) { return juce::jlimit(0.0, swing, swing - (bestE - e)); };
        auto lossOf  = [&] (double e) { return juce::jmin(0.0, 10.0 * std::log10(juce::jmax(1e-30, e) / bestE)); };
        if (learnState.load(std::memory_order_relaxed) == learnRunning && lN < kLearnHits)
        {
            const double loss = lossOf(dryE);
            const float ideal = (float) std::atan2(c1, c0);
            const float off = h.hasAsWas ? wrapPi(h.asWas - ideal) : 0.0f;
            lScore += scoreOf(dryE); lRange += swing; lLoss += loss; lWorst = juce::jmin(lWorst, loss);
            const double w = bestE - worstE;   // hits where the angle matters set the typical offset
            lCos += w * std::cos(off); lSin += w * std::sin(off); lW += w;
            ++lN;
            learnCount.store(lN);
            if (lN == kLearnHits)
            {
                const double R = juce::jlimit(1e-9, 1.0, std::sqrt(lCos * lCos + lSin * lSin) / juce::jmax(1e-30, lW));
                learnScore.store((float) (100.0 * lScore / juce::jmax(1e-30, lRange)));
                learnLossDb.store((float) (lLoss / lN));
                learnWorstDb.store((float) lWorst);
                learnOffsetDeg.store(juce::radiansToDegrees((float) std::atan2(lSin, lCos)));
                learnSpreadDeg.store(juce::radiansToDegrees((float) std::sqrt(-2.0 * std::log(R))));   // circular std
                learnState.store(learnDone);
            }
        }
        if (locked)
        {
            aScore[(size_t) aPos] = (float) scoreOf(energyAt(h.target));
            aRange[(size_t) aPos] = (float) swing;
            aLoss[(size_t) aPos]  = (float) lossOf(energyAt(h.target));
            aPos = (aPos + 1) % kLearnHits;
            aN = juce::jmin(aN + 1, kLearnHits);
            double sc = 0, rg = 0; float lo = 0;
            for (int i = 0; i < aN; ++i) { sc += aScore[(size_t) i]; rg += aRange[(size_t) i]; lo += aLoss[(size_t) i]; }
            afterScore.store((float) (100.0 * sc / juce::jmax(1e-30, rg)));
            afterLossDb.store(lo / (float) aN);
            afterCount.store(aN);
        }
    }
    h.gainDb = informative ? (float) (10.0 * std::log10(juce::jmax(1e-30, energyAt(h.target)) / juce::jmax(1e-30 * energyAt(h.target), dryE)))
                           : 0.0f;
    h.computed = true;
}

// WAVES: the hit in the focus band, read at its onset on the output side (the history still holds
// the whole window then).
void Engine::publishWaves(const Hit& h, float angle, float lk)
{
    const float cs = std::cos(angle), sn = std::sin(angle);
    double kb = 0, ka = 0, kk = 0, bb = 0;
    for (int j = 1; j <= window; ++j)
    {
        long long t = h.onset + j;
        double k = readHist(hKick, t), d = readHist(hDry, t), I = readHist(hI, t), Q = readHist(hQ, t);
        kb += k * d;  ka += k * (d + lk * (cs * I + sn * Q - d));
        kk += k * k;  bb += 0.5 * (I * I + Q * Q);
    }
    const double norm = kk * bb > 1e-18 ? 1.0 / std::sqrt(kk * bb) : 0.0;
    wvMatchBefore.store(juce::jlimit(-1.0f, 1.0f, (float) (kb * norm)));
    wvMatchAfter.store(juce::jlimit(-1.0f, 1.0f, (float) (ka * norm)));

    for (int i = 0; i < kWavePoints; ++i)
    {
        int j = 1 + (int) ((long long) i * (window - 1) / (kWavePoints - 1));
        long long t = h.onset + j;
        float d = readHist(hDry, t);
        wvKick[(size_t) i].store(readHist(hKick, t));
        wvBefore[(size_t) i].store(d);
        wvAfter[(size_t) i].store(d + lk * (cs * readHist(hI, t) + sn * readHist(hQ, t) - d));
    }
    wvMs.store((float) (1000.0 * window / sr));
    wvVersion.fetch_add(1, std::memory_order_release);
}

void Engine::process(juce::AudioBuffer<float>& bass, const float* kick, int numSamples)
{
    const int nc = juce::jmin(numCh, bass.getNumChannels());
    float* data[2] = { bass.getWritePointer(0), bass.getWritePointer(nc > 1 ? 1 : 0) };
    const float midScale = 1.0f / (float) nc;
    const bool forced = ! std::isnan(forcedAngle);
    const long long noKickLen = (long long) (kNoKickSeconds * sr);

    if (learnRequest.exchange(false))
    {
        lN = 0; lScore = lRange = lLoss = lWorst = lCos = lSin = lW = 0.0;
        aN = aPos = 0;
        learnCount.store(0); afterCount.store(0);
        learnState.store(learnRunning);
    }

    for (int n = 0; n < numSamples; ++n)
    {
        // ================= input side: quadrature pair, analysis history, onset detection
        float mI = 0, mQ = 0, mDry = 0;
        for (int c = 0; c < nc; ++c)
        {
            auto& st = ch[(size_t) c];
            float x = data[c][n];
            const double lo = st.lo2.process(st.lo1.process(x));
            const double hi = (double) x - lo;
            float I = (float) st.chI.process(hi), Q = (float) st.chQ.process(hi);
            st.dLo[(size_t) delayPos] = (float) lo;
            st.dI[(size_t) delayPos] = I;
            st.dQ[(size_t) delayPos] = Q;
            st.dDry[(size_t) delayPos] = x;
            mI += I; mQ += Q; mDry += x;
        }
        const float k = kick != nullptr ? kick[n] : 0.0f;
        // Same filter on all four, so the focus band's own phase shift cancels out of the comparison.
        const float kf = focus.processSample(0, k);
        writeHist(hKick, kf);
        writeHist(hI,   focus.processSample(1, mI * midScale));
        writeHist(hQ,   focus.processSample(2, mQ * midScale));
        writeHist(hDry, focus.processSample(3, mDry * midScale));
        writeHist(hKickRaw, k);
        writeHist(hBassSq, mDry * midScale * mDry * midScale);

        kickEnv = juce::jmax(std::abs(k), kickEnv * kickEnvRel);
        if (std::abs(k) > 1e-4f) lastKickSample = sampleIndex;   // any kick sound above -80 dBFS
        const bool present = kick != nullptr && sampleIndex - lastKickSample < noKickLen;

        // Onsets are found on the focused kick, so snares/hats on a drum bus mostly don't trigger.
        float k2 = kf * kf;
        e5Sum += k2 - (double) sqHist[(size_t) ((sampleIndex - shortLen) & sqMask)];
        sqHist[(size_t) (sampleIndex & sqMask)] = k2;
        float e5 = (float) juce::jmax(0.0, e5Sum);
        peak = juce::jmax(e5, peak * peakDecay);
        float e5Old = e5Hist[(size_t) ((sampleIndex - riseLag) & e5Mask)];
        e5Hist[(size_t) (sampleIndex & e5Mask)] = e5;

        msCur = juce::jmax(msCur, e5);
        if (++msFill >= msLen)
        {
            msMax[(size_t) msPos] = msCur;
            msPos = (msPos + 1) % kMsRing;
            msFill = 0; msCur = 0.0f;
            pastMax = 0.0f;   // blocks 11..40 back = roughly 10-40 ms ago
            for (int j = 11; j <= 40; ++j) pastMax = juce::jmax(pastMax, msMax[(size_t) ((msPos - j + kMsRing) % kMsRing)]);
        }

        // A new kick: a sharp rise (3x in 10 ms) near the kick's level, or a retrigger over a
        // ringing tail (1.5x above anything 10-40 ms ago, within 6 dB of the kick's level).
        // (the 1.5x over 10-40 ms ago stops a low kick's own 5 ms energy ripple re-triggering)
        const bool sharpRise   = e5 > 3.0f * e5Old && e5 > 1.5f * pastMax && e5 > juce::jmin(1.0f, 7.5f * thresh) * peak;
        const bool overTheTail = e5 > 1.5f * pastMax && e5 > 0.25f * peak;
        if (sampleIndex - lastOnset > window && e5 > thresh * peak && e5 > minE5
            && (sharpRise || overTheTail) && hitCount < (int) hits.size())
        {
            lastOnset = sampleIndex;
            auto& h = hits[(size_t) ((hitHead + hitCount) % (int) hits.size())];
            h = Hit {};
            h.onset = refineOnset(sampleIndex);
            h.computeAt = h.onset + window;
            h.glideStart = lastHitEnd;          // computeHit reads it as the gap's start
            lastHitEnd = h.onset + window;
            ++hitCount;
        }
        for (int i = 0; i < hitCount; ++i)
        {
            auto& h = hits[(size_t) ((hitHead + i) % (int) hits.size())];
            if (! h.computed && sampleIndex >= h.computeAt) computeHit(h);
        }

        // ================= output side (latency samples behind the input)
        const bool armed = present && set.autoOn && set.amount > 0.001f;
        if (! armed && lockTarget > 0.0f)
        {
            // Let go: glide back to the bass's own angle (slowly), then crossfade to dry in 50 ms.
            lockTarget = 0.0f;
            lockStep = (float) (1.0 / (0.050 * sr));
            g0 = cur; g1 = cur + wrapPi(lastAsWas - cur);
            glideLen = slowMax; glidePos = 0;
            fadeWait = slowMax;
        }
        lockArmed = armed;

        const long long out = sampleIndex - latency;
        for (int i = 0; i < hitCount; ++i)
        {
            auto& h = hits[(size_t) ((hitHead + i) % (int) hits.size())];
            if (! h.glideDone && h.computed && out >= h.glideStart)
            {
                h.glideDone = true;
                if (h.hasAsWas) lastAsWas = h.asWas;
                if (lockArmed && lockTarget < 0.5f)
                {
                    lockTarget = 1.0f;
                    fadeWait = 0;
                    if (lock <= 0.0f)
                    {
                        // Lock in: first half crossfades to the rotation at the bass's own angle
                        // (same low end, no dip), second half glides to the target.
                        const int half = juce::jmax(1, h.glideLen / 2);
                        const float from = h.hasAsWas ? h.asWas : h.target;
                        cur = g0 = from; g1 = from + wrapPi(h.target - from);
                        glideLen = juce::jmax(1, h.glideLen - half); glidePos = -half;
                        lockStep = 1.0f / (float) half;
                    }
                    else
                    {
                        // Caught while letting go: glide straight on to the target and fade back up.
                        g0 = cur; g1 = cur + wrapPi(h.target - cur);
                        glideLen = juce::jmax(1, h.glideLen); glidePos = 0;
                        lockStep = 1.0f / (float) glideLen;
                    }
                }
                else if (h.move && lockTarget > 0.5f)
                {
                    g0 = cur; g1 = cur + wrapPi(h.target - cur);
                    glideLen = juce::jmax(1, h.glideLen); glidePos = 0;
                }
            }
            if (! h.onsetDone && out >= h.onset)
            {
                h.onsetDone = true;
                if (h.computed)
                {
                    uiTarget.store(wrapPi(h.target - (h.hasAsWas ? h.asWas : h.target)));   // vs the bass as it was
                    uiHitGainDb.store(lockTarget > 0.5f ? h.gainDb : 0.0f);
                }
                publishWaves(h, forced ? forcedAngle : h.target, forced ? 1.0f : lockTarget);
                uiHitCount.fetch_add(1);
            }
        }
        while (hitCount > 0)
        {
            auto& h = hits[(size_t) hitHead];
            if (! (h.glideDone && h.onsetDone)) break;
            hitHead = (hitHead + 1) % (int) hits.size();
            --hitCount;
        }

        // ---- rotation
        if (forced) { cur = forcedAngle; lock = 1.0f; }
        else
        {
            if (glidePos < glideLen && ++glidePos > 0)
            {
                float t = (float) glidePos / (float) glideLen;
                cur = g0 + (g1 - g0) * 0.5f * (1.0f - std::cos(juce::MathConstants<float>::pi * t));
                if (glidePos == glideLen) cur = wrapPi(cur);
            }
            if (fadeWait > 0) --fadeWait;
            else if (lock != lockTarget)
                lock = lock < lockTarget ? juce::jmin(lockTarget, lock + lockStep) : juce::jmax(lockTarget, lock - lockStep);
        }

        // ---- output: dry + lock * (rotated - dry). lock 0 = the bass exactly as it came in.
        const float cs = std::cos(cur), sn = std::sin(cur);
        const int rd = (delayPos + 1) % delayLen;   // oldest sample = latency samples ago
        for (int c = 0; c < nc; ++c)
        {
            auto& st = ch[(size_t) c];
            const float dry = st.dDry[(size_t) rd];
            data[c][n] = lock <= 0.0f ? dry : dry + lock * (cs * st.dI[(size_t) rd] + sn * st.dQ[(size_t) rd] + st.dLo[(size_t) rd] - dry);
        }
        if (traceAngle != nullptr) traceAngle->push_back(lock > 0.0f ? cur : std::numeric_limits<float>::quiet_NaN());

        delayPos = (delayPos + 1) % delayLen;
        ++sampleIndex;
    }

    // mono input on a stereo bus: the second channel follows the first
    if (bass.getNumChannels() > nc)
        for (int c = nc; c < bass.getNumChannels(); ++c) bass.copyFrom(c, 0, bass, 0, 0, numSamples);

    uiAngle.store(wrapPi(cur));
    uiKickLevel.store(juce::jmin(1.0f, kickEnv));
    kickPresent.store(kick != nullptr && sampleIndex - lastKickSample < noKickLen);
    uiLock.store(lock);
}

Engine::LearnResult Engine::getLearnResult() const
{
    LearnResult r;
    r.score = learnScore.load(); r.lossDb = learnLossDb.load(); r.worstDb = learnWorstDb.load();
    r.offsetDeg = learnOffsetDeg.load(); r.spreadDeg = learnSpreadDeg.load();
    r.hits = learnState.load() == learnDone ? kLearnHits : 0;
    return r;
}

void Engine::restoreLearnResult(const LearnResult& r)
{
    learnScore.store(r.score); learnLossDb.store(r.lossDb); learnWorstDb.store(r.worstDb);
    learnOffsetDeg.store(r.offsetDeg); learnSpreadDeg.store(r.spreadDeg);
    learnCount.store(r.hits);
    learnState.store(r.hits > 0 ? learnDone : learnNone);
}
