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

constexpr float kClosedGain = 0.03f;   // duck counts as "closed" (bass inaudible) below this
constexpr float kBellQ = 4.0f;
}

void Engine::prepare(double sampleRate, int numChannels)
{
    sr = sampleRate;
    numCh = juce::jlimit(1, 2, numChannels);

    maxWindow   = (int) std::ceil(kMaxWindowMs * 0.001 * sr);
    glideMaxLen = (int) std::ceil(kGlideMs * 0.001 * sr);
    latency     = maxWindow + glideMaxLen;
    delayLen    = latency + 1;

    const auto& table = tableFor(sr);
    ch.assign((size_t) numCh, Channel {});
    for (auto& c : ch)
    {
        for (size_t i = 0; i < c.chI.s.size(); ++i) { c.chI.s[i].a = table.i[i]; c.chQ.s[i].a = table.q[i]; }
        c.dI.assign((size_t) delayLen, 0.0f);
        c.dQ.assign((size_t) delayLen, 0.0f);
        c.dDry.assign((size_t) delayLen, 0.0f);
    }

    const juce::dsp::ProcessSpec spec { sr, 512u, 4u };
    focus.setType(juce::dsp::LinkwitzRileyFilterType::lowpass);
    scopeFilter.setType(juce::dsp::LinkwitzRileyFilterType::lowpass);
    bandAllpass.setType(juce::dsp::LinkwitzRileyFilterType::allpass);
    for (auto* f : { &focus, &splitA, &splitB, &bandAllpass, &scopeFilter, &anSplit }) f->prepare(spec);

    int histSize = nextPow2(latency + maxWindow + 64);
    histMask = histSize - 1;
    for (auto* v : { &hKick, &hI, &hQ, &hDry, &hIu, &hQu, &hDryu, &hKickRaw, &hBassRaw }) v->assign((size_t) histSize, 0.0f);

    shortLen = (int) std::round(0.005 * sr);
    riseLag  = (int) std::round(0.010 * sr);
    sqMask   = nextPow2(shortLen + 1) - 1;
    e5Mask   = nextPow2(riseLag + 1) - 1;
    sqHist.assign((size_t) sqMask + 1, 0.0f);
    e5Hist.assign((size_t) e5Mask + 1, 0.0f);
    minE5 = (float) shortLen * 1e-7f;   // ~-70 dBFS: silence and noise floors never count as a kick
    msK.assign((size_t) nextPow2((int) std::ceil(latency / (0.001 * sr)) + kTailLookMs + 64), 0.0f);
    msKMask = (int) msK.size() - 1;
    tailAtk = (float) (1.0 - std::exp(-1.0 / (0.001 * sr)));
    tailRel = (float) (1.0 - std::exp(-1.0 / (0.008 * sr)));

    // Space analysis runs at ~48 kHz whatever the session rate (it only looks below 1 kHz).
    fftDecim = juce::jmax(1, (int) std::round(sr / 48000.0));
    fftSize  = nextPow2(maxWindow / fftDecim + 1);
    int order = 0; while ((1 << order) < fftSize) ++order;
    fft = std::make_unique<juce::dsp::FFT>(order);
    fftK.assign((size_t) fftSize * 2, 0.0f);
    fftB.assign((size_t) fftSize * 2, 0.0f);

    peakDecay  = (float) std::exp(-1.0 / (3.0 * sr));
    lockStep   = (float) (1.0 / (0.020 * sr));
    kickEnvRel = (float) std::exp(-1.0 / (0.150 * sr));
    envRel     = (float) std::exp(-1.0 / (0.040 * sr));
    manualCoef = (float) (1.0 - std::exp(-1.0 / (0.050 * sr)));
    msLen      = juce::jmax(1, (int) std::round(0.001 * sr));

    setSettings(set);
    reset();
}

void Engine::reset()
{
    for (auto* f : { &focus, &splitA, &splitB, &bandAllpass, &scopeFilter, &anSplit }) f->reset();
    for (auto& c : ch)
    {
        for (auto* chain : { &c.chI, &c.chQ })
            for (auto& f : chain->s) f.x1 = f.y1 = 0.0;
        std::fill(c.dI.begin(), c.dI.end(), 0.0f);
        std::fill(c.dQ.begin(), c.dQ.end(), 0.0f);
        std::fill(c.dDry.begin(), c.dDry.end(), 0.0f);
        for (auto& b : c.bells) b = Biquad {};
    }
    for (auto* v : { &hKick, &hI, &hQ, &hDry, &hIu, &hQu, &hDryu, &hKickRaw, &hBassRaw, &sqHist, &e5Hist })
        std::fill(v->begin(), v->end(), 0.0f);
    delayPos = 0;
    e5Sum = 0.0; peak = 1e-12f; kickEnv = kickEnvOut = 0.0f;
    msMax.fill(0.0f); msPos = msFill = 0; msCur = pastMax = 0.0f;
    std::fill(msK.begin(), msK.end(), 0.0f); msBlock = 0; tailBlock = -1;
    msKCur = tailMax = tailEnv = 0.0f; curEnvPeak = 1e-9f;
    sampleIndex = 0; lastOnset = -(1ll << 40);
    hitHead = hitCount = 0;
    cur = g0 = g1 = lastAutoTarget = 0.0f; glidePos = 1 << 30;
    lock = set.phaseOn ? 1.0f : 0.0f;
    cycleStart = -(1ll << 40); duckGain = 1.0f; fadeStart = fadeEnd = -1; lastBin = -1; curEnvLen = 0;
    bellF.fill(100.0f); bellD.fill(0.0f); bellGainNow.fill(0.0f); hitKickPeak = 1e-6f;
}

void Engine::setSettings(const Settings& s)
{
    set = s;
    focus.setCutoffFrequency(juce::jlimit(30.0f, 400.0f, s.focusHz));
    scopeFilter.setCutoffFrequency(juce::jlimit(30.0f, 400.0f, s.focusHz));
    window   = juce::jlimit(1, maxWindow, (int) std::round(s.windowMs * 0.001 * sr));
    thresh   = std::pow(10.0f, s.sensitivityDb / 10.0f);
    cycleLen = juce::jmax(16, (int) std::round(s.cycleSeconds * sr));
    clickLen = juce::jlimit(0, (int) (kMaxClickMs * 0.001 * sr), (int) std::round(s.clickMs * 0.001 * sr));

    if (s.target == DuckTarget::sub)
    {
        splitA.setCutoffFrequency(juce::jlimit(20.0f, 1000.0f, s.splitHz));
        anSplit.setCutoffFrequency(juce::jlimit(20.0f, 1000.0f, s.splitHz));
    }
    else if (s.target == DuckTarget::band)
    {
        float lo = juce::jlimit(20.0f, 2000.0f, s.bandLoHz);
        float hi = juce::jlimit(lo * 1.05f, 4000.0f, s.bandHiHz);
        splitA.setCutoffFrequency(hi);
        splitB.setCutoffFrequency(lo);
        bandAllpass.setCutoffFrequency(lo);
    }
}

float Engine::duckGainAt(const float* lut, int j) const
{
    if (j < 0) return 1.0f;
    float shape = CurveLUT::lookup(lut, juce::jmin(1.0f, (float) j / (float) cycleLen));
    return 1.0f - set.duckDepth * (1.0f - shape);
}

// Auto duck: 1 - depth * (how much of the kick's low end is still to come). Held fully down until
// the kick's body has peaked, then the bass rises as the kick decays; after the envelope it
// finishes coming back over 20 ms.
float Engine::autoGainAt(const std::array<float, kEnvPoints>& env, int envLen, int j) const
{
    if (j < 0 || envLen <= 0) return 1.0f;
    float pos = (float) j / (float) msLen, e;
    int m = (int) pos;
    if (m + 1 < envLen) e = env[(size_t) m] + (env[(size_t) m + 1] - env[(size_t) m]) * (pos - (float) m);
    else e = env[(size_t) envLen - 1] * juce::jmax(0.0f, 1.0f - (pos - (float) (envLen - 1)) / 20.0f);
    return 1.0f - set.duckDepth * e;
}

// The kick's focused (low) end in 1 ms blocks; the envelope at each step is the loudest block
// from there on, over the hit's peak - so it's 1 until the body has peaked, then follows its
// decay with none of the ripple a follower would get from a 50 Hz wave.
void Engine::computeEnvelope(Hit& h)
{
    const int n = juce::jmin(kEnvPoints, window / msLen);
    float pk = 1e-9f;
    for (int m = 0; m < n; ++m)
    {
        float b = 0.0f;
        for (int i = 0; i < msLen; ++i) b = juce::jmax(b, std::abs(readHist(hKick, h.onset + (long long) m * msLen + i)));
        h.env[(size_t) m] = b;
        pk = juce::jmax(pk, b);
    }
    float run = 0.0f;
    for (int m = n - 1; m >= 0; --m) { run = juce::jmax(run, h.env[(size_t) m]); h.env[(size_t) m] = run / pk; }
    h.envPeak = pk;
    h.envLen = n;
}

// The detector fires a few ms into the hit (5 ms energy window, focus filter delay). Walk back
// through the raw kick to its first sample, so the duck lands exactly on it.
long long Engine::refineOnset(long long n) const
{
    const int span = (int) std::round(0.015 * sr);
    float pk = 0.0f;
    for (long long t = n - span; t <= n; ++t) pk = juce::jmax(pk, std::abs(readHist(hKickRaw, t)));
    if (pk <= 0.0f) return n;
    // The onset is just after the last quiet stretch (1 ms below 2% of this hit's level) before the
    // detection point. A stretch, not a sample: a kick crosses zero many times inside the hit.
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
    const float* lut = curve.get();
    computeEnvelope(h);
    double c0 = 0, c1 = 0, cd = 0, ek = 0, eb = 0;
    float kp = 1e-6f;
    for (int j = 1; j <= window; ++j)
    {
        long long t = h.onset + j;
        double w = hitGainAt(lut, h, j);   // the bass is only heard as much as the duck lets it through
        double k = readHist(hKick, t), I = heard(hI, hIu, t, w), Q = heard(hQ, hQu, t, w);
        c0 += k * I;  c1 += k * Q;  cd += k * heard(hDry, hDryu, t, w);
        ek += k * k;  eb += 0.5 * (I * I + Q * Q);
        kp = juce::jmax(kp, std::abs(readHist(hKickRaw, t)));
    }
    h.kickPeak = kp;

    double mag = std::sqrt(c0 * c0 + c1 * c1);
    bool informative = ek > 1e-12 && eb > 1e-14 && mag > 1e-9 * std::sqrt(ek * eb);
    h.target = informative ? (float) std::atan2(c1, c0) : lastAutoTarget;   // nothing heard: keep the angle
    h.gainDb = 0.0f;
    if (informative)
    {
        lastAutoTarget = h.target;
        double best = ek + eb + 2.0 * mag, dry = ek + eb + 2.0 * cd;
        h.gainDb = (float) (10.0 * std::log10(best / juce::jmax(dry, 1e-6 * best)));
    }

    // Move the angle inside the duck when it's closed long enough, else glide in before the hit.
    // (The auto duck at part depth never fully closes: its quietest stretch counts instead.)
    int closed = 0;
    const int maxClosed = (int) (0.020 * sr);
    const float quiet = set.autoDuck ? juce::jmax(kClosedGain, 1.0f - 0.9f * set.duckDepth) : kClosedGain;
    while (closed < maxClosed && hitGainAt(lut, h, closed) < quiet) ++closed;
    if (closed >= (int) (0.002 * sr))
    {
        h.glideStart = h.onset;
        h.glideLen   = juce::jmin(closed, (int) (0.010 * sr));
    }
    else
    {
        h.glideStart = h.onset - glideMaxLen;
        h.glideLen   = glideMaxLen;
    }

    chooseBells(h);
    h.computed = true;
}

// WAVES: what the hit sounds like in the focus band. Read at the hit's onset on the output side;
// the history still holds the whole window then (it is sized latency + max window).
void Engine::publishWaves(const Hit& h, float angle)
{
    const float* lut = curve.get();
    const float cs = std::cos(angle), sn = std::sin(angle), lk = set.phaseOn ? 1.0f : 0.0f;
    // Both scored against the same bass level (the I/Q average, which no rotation changes), so
    // the number moves only with how the waves line up - the same sum computeHit maximises.
    double kb = 0, ka = 0, kk = 0, bb = 0;
    for (int j = 1; j <= window; ++j)
    {
        long long t = h.onset + j;
        double w = hitGainAt(lut, h, j), k = readHist(hKick, t), d = heard(hDry, hDryu, t, w);
        double I = heard(hI, hIu, t, w), Q = heard(hQ, hQu, t, w);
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
        float d = (float) heard(hDry, hDryu, t, 1.0);
        wvKick[(size_t) i].store(readHist(hKick, t));
        wvBefore[(size_t) i].store(d);
        wvAfter[(size_t) i].store(d + lk * ((float) (cs * heard(hI, hIu, t, 1.0) + sn * heard(hQ, hQu, t, 1.0)) - d));
        wvDuck[(size_t) i].store(hitGainAt(lut, h, j));
    }
    wvMs.store((float) (1000.0 * window / sr));
    wvVersion.fetch_add(1, std::memory_order_release);
}

// SPACE: compare what the kick and the (ducked) bass put into the same window, and cut the bass
// where both are strong. Score = how close each is to its own loudest point; best three peaks.
void Engine::chooseBells(Hit& h)
{
    h.freq.fill(100.0f);
    h.depth.fill(0.0f);
    const float* lut = curve.get();

    std::fill(fftK.begin(), fftK.end(), 0.0f);
    std::fill(fftB.begin(), fftB.end(), 0.0f);
    const int m = juce::jmin(fftSize, window / fftDecim);
    if (m < 64) return;
    double ek = 0, eb = 0;
    for (int i = 0; i < m; ++i)
    {
        int j = 1 + i * fftDecim;
        long long t = h.onset + j;
        float hann = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * (float) i / (float) (m - 1));
        float k = readHist(hKickRaw, t), b = readHist(hBassRaw, t) * hitGainAt(lut, h, j);
        fftK[(size_t) i] = k * hann;  fftB[(size_t) i] = b * hann;
        ek += (double) k * k;  eb += (double) b * b;
    }
    if (ek < 1e-9 || eb < 1e-9) return;

    fft->performFrequencyOnlyForwardTransform(fftK.data(), true);
    fft->performFrequencyOnlyForwardTransform(fftB.data(), true);

    const double binHz = sr / fftDecim / fftSize;
    const int b0 = juce::jmax(1, (int) std::ceil(30.0 / binHz)), b1 = juce::jmin(fftSize / 2 - 2, (int) (1000.0 / binHz));
    if (b1 <= b0 + 2) return;
    float kMax = 1e-20f, bMax = 1e-20f;
    for (int b = b0; b <= b1; ++b) { kMax = juce::jmax(kMax, fftK[(size_t) b]); bMax = juce::jmax(bMax, fftB[(size_t) b]); }
    auto score = [&] (int b)
    {
        float kd = 20.0f * std::log10(fftK[(size_t) b] / kMax + 1e-9f);
        float bd = 20.0f * std::log10(fftB[(size_t) b] / bMax + 1e-9f);
        return juce::jmin(kd, bd);
    };

    struct Peak { float hz, s; };
    std::vector<Peak> peaks;
    for (int b = b0 + 1; b < b1; ++b)
    {
        float s = score(b);
        if (s > -24.0f && s >= score(b - 1) && s > score(b + 1)) peaks.push_back({ (float) (b * binHz), s });
    }
    std::sort(peaks.begin(), peaks.end(), [] (const Peak& a, const Peak& b) { return a.s > b.s; });

    int n = 0;
    for (auto& p : peaks)
    {
        bool clear = true;
        for (int i = 0; i < n; ++i)
            if (std::abs(std::log2(p.hz / h.freq[(size_t) i])) < 1.0f / 3.0f) clear = false;
        if (! clear) continue;
        h.freq[(size_t) n]  = p.hz;
        h.depth[(size_t) n] = (p.s + 24.0f) / 24.0f;
        if (++n == kMaxBells) break;
    }
}

void Engine::updateBellCoeffs(float envNorm)
{
    for (int i = 0; i < kMaxBells; ++i)
    {
        float gainDb = set.spaceOn ? -set.spaceDb * bellD[(size_t) i] * envNorm : 0.0f;
        if (std::abs(gainDb - bellGainNow[(size_t) i]) < 0.05f) continue;
        bellGainNow[(size_t) i] = gainDb;

        double A = std::pow(10.0, gainDb / 40.0);
        double w0 = juce::MathConstants<double>::twoPi * juce::jlimit(20.0, 0.45 * sr, (double) bellF[(size_t) i]) / sr;
        double alpha = std::sin(w0) / (2.0 * kBellQ), cs = std::cos(w0);
        double a0 = 1.0 + alpha / A;
        for (auto& c : ch)
        {
            auto& bq = c.bells[(size_t) i];
            bq.b0 = (float) ((1.0 + alpha * A) / a0);
            bq.b1 = (float) (-2.0 * cs / a0);
            bq.b2 = (float) ((1.0 - alpha * A) / a0);
            bq.a1 = (float) (-2.0 * cs / a0);
            bq.a2 = (float) ((1.0 - alpha / A) / a0);
        }
    }
}

void Engine::process(juce::AudioBuffer<float>& bass, const float* kick, int numSamples)
{
    const int nc = juce::jmin(numCh, bass.getNumChannels());
    float* data[2] = { bass.getWritePointer(0), bass.getWritePointer(nc > 1 ? 1 : 0) };
    const float midScale = 1.0f / (float) nc;
    const float* lut = curve.get();
    const float lockTarget = set.phaseOn ? 1.0f : 0.0f;
    const int scopeEvery = juce::jmax(1, (int) std::round(sr / 12000.0));

    for (int n = 0; n < numSamples; ++n)
    {
        // ================= input side: quadrature pair, analysis history, onset detection
        float mI = 0, mQ = 0, mDry = 0;
        for (int c = 0; c < nc; ++c)
        {
            auto& st = ch[(size_t) c];
            float x = data[c][n];
            float I = (float) st.chI.process(x), Q = (float) st.chQ.process(x);
            st.dI[(size_t) delayPos] = I;
            st.dQ[(size_t) delayPos] = Q;
            st.dDry[(size_t) delayPos] = x;
            mI += I; mQ += Q; mDry += x;
        }
        const float k = kick != nullptr ? kick[n] : 0.0f;
        // Same filter on all four, so the focus band's own phase shift cancels out of the comparison.
        const float kf = focus.processSample(0, k);
        writeHist(hKick, kf);
        {
            // With SUB only the low part is ducked, so the analysis splits the same way.
            // (BAND is analysed as if the whole bass were ducked.)
            const float f[3] = { focus.processSample(1, mI * midScale), focus.processSample(2, mQ * midScale),
                                 focus.processSample(3, mDry * midScale) };
            std::vector<float>* duckPart[3] = { &hI, &hQ, &hDry };
            std::vector<float>* passPart[3] = { &hIu, &hQu, &hDryu };
            for (int i = 0; i < 3; ++i)
            {
                float lo = f[i], hi = 0.0f;
                if (set.target == DuckTarget::sub) anSplit.processSample(i, f[i], lo, hi);
                writeHist(*duckPart[i], lo);
                writeHist(*passPart[i], hi);
            }
        }
        writeHist(hKickRaw, k);
        writeHist(hBassRaw, mDry * midScale);

        kickEnv = juce::jmax(std::abs(k), kickEnv * kickEnvRel);

        // Onsets are found on the focused kick, so snares/hats on a drum bus mostly don't trigger.
        float k2 = kf * kf;
        e5Sum += k2 - (double) sqHist[(size_t) ((sampleIndex - shortLen) & sqMask)];
        sqHist[(size_t) (sampleIndex & sqMask)] = k2;
        float e5 = (float) juce::jmax(0.0, e5Sum);
        peak = juce::jmax(e5, peak * peakDecay);
        float e5Old = e5Hist[(size_t) ((sampleIndex - riseLag) & e5Mask)];
        e5Hist[(size_t) (sampleIndex & e5Mask)] = e5;

        msCur = juce::jmax(msCur, e5);
        msKCur = juce::jmax(msKCur, std::abs(kf));
        if (++msFill >= msLen)
        {
            msK[(size_t) (msBlock++ & msKMask)] = msKCur;
            msKCur = 0.0f;
            msMax[(size_t) msPos] = msCur;
            msPos = (msPos + 1) % kMsRing;
            msFill = 0; msCur = 0.0f;
            pastMax = 0.0f;   // blocks 11..40 back = roughly 10-40 ms ago
            for (int j = 11; j <= 40; ++j) pastMax = juce::jmax(pastMax, msMax[(size_t) ((msPos - j + kMsRing) % kMsRing)]);
        }

        // A new kick is either a sharp rise (3x in 10 ms) that reaches within ~15 dB of the kick's
        // level, or a retrigger over a ringing tail: 1.5x above anything in the last 10-40 ms and
        // within 6 dB of the kick's level. Room rumble or a wobbling tail does neither.
        // (Benchmark on 8 kicks x 4 patterns: fixes missed retriggers and false hits in tails.)
        const bool sharpRise   = e5 > 3.0f * e5Old && e5 > juce::jmin(1.0f, 7.5f * thresh) * peak;
        const bool overTheTail = e5 > 1.5f * pastMax && e5 > 0.25f * peak;

        // One lock per kick: a second bump inside the same kick (or a ghost note) must not restart
        // the duck or re-rotate the bass while the first is still ringing.
        if (sampleIndex - lastOnset > window && e5 > thresh * peak && e5 > minE5
            && (sharpRise || overTheTail) && hitCount < (int) hits.size())
        {
            lastOnset = sampleIndex;
            auto& h = hits[(size_t) ((hitHead + hitCount) % (int) hits.size())];
            h = Hit {};
            h.onset = refineOnset(sampleIndex);
            h.computeAt = h.onset + window;
            h.valid = true;
            ++hitCount;
        }

        for (int i = 0; i < hitCount; ++i)
        {
            auto& h = hits[(size_t) ((hitHead + i) % (int) hits.size())];
            if (! h.computed && sampleIndex >= h.computeAt) computeHit(h);
        }

        // ================= output side (latency samples behind the input)
        const long long out = sampleIndex - latency;
        for (int i = 0; i < hitCount; ++i)
        {
            auto& h = hits[(size_t) ((hitHead + i) % (int) hits.size())];
            if (! h.clickDone && out >= h.onset - clickLen)
            {
                h.clickDone = true;
                fadeFrom = duckGain; fadeStart = out; fadeEnd = h.onset;
                fadeTo = set.autoDuck ? (h.computed ? hitGainAt(lut, h, 0) : 1.0f - set.duckDepth) : duckGainAt(lut, 0);
            }
            if (! h.glideDone && h.computed && out >= h.glideStart)
            {
                h.glideDone = true;
                if (h.computed && set.phaseAuto)
                {
                    g0 = cur; g1 = cur + wrapPi(h.target - cur);
                    glideLen = juce::jmax(1, h.glideLen); glidePos = 0;
                }
            }
            if (! h.onsetDone && out >= h.onset)
            {
                h.onsetDone = true;
                cycleStart = h.onset;
                fadeEnd = -1;
                curEnv = h.env;
                curEnvLen = h.computed ? h.envLen : 0;
                curEnvPeak = h.computed ? h.envPeak : 1e-9f;
                if (h.computed)
                {
                    bellF = h.freq; bellD = h.depth; hitKickPeak = h.kickPeak;
                    for (int b = 0; b < kMaxBells; ++b)
                        { bellFreq[(size_t) b].store(h.freq[(size_t) b]); bellDepth[(size_t) b].store(h.depth[(size_t) b]); }
                    uiTarget.store(wrapPi(h.target));
                    uiHitGainDb.store(h.gainDb);
                }
                // the angle this hit will be held at
                float angle = ! std::isnan(forcedAngle) ? forcedAngle
                            : ! set.phaseAuto ? set.manualAngle
                            : h.computed ? h.target : cur;
                publishWaves(h, angle);
                uiHitCount.fetch_add(1);
            }
        }
        while (hitCount > 0)
        {
            auto& h = hits[(size_t) hitHead];
            if (! (h.clickDone && h.glideDone && h.onsetDone)) break;
            hitHead = (hitHead + 1) % (int) hits.size();
            --hitCount;
        }

        // ---- rotation
        if (! std::isnan(forcedAngle)) { cur = forcedAngle; glidePos = glideLen; }
        else if (! set.phaseAuto)
            cur += manualCoef * wrapPi(set.manualAngle - cur);
        else if (glidePos < glideLen)
        {
            ++glidePos;
            float t = (float) glidePos / (float) glideLen;
            cur = g0 + (g1 - g0) * 0.5f * (1.0f - std::cos(juce::MathConstants<float>::pi * t));
            if (glidePos == glideLen) cur = wrapPi(cur);
        }
        if (lock != lockTarget)
            lock = lock < lockTarget ? juce::jmin(lockTarget, lock + lockStep) : juce::jmax(lockTarget, lock - lockStep);

        // ---- duck gain: CLICK fade into the hit, then the drawn curve
        if (fadeEnd > out && out >= fadeStart)
        {
            float t = (float) (out - fadeStart) / (float) juce::jmax<long long>(1, fadeEnd - fadeStart);
            duckGain = fadeFrom + (fadeTo - fadeFrom) * t;
        }
        else
        {
            long long j = out - cycleStart;
            if (set.autoDuck)
            {
                // hand over 25 ms before the envelope ends: its last blocks only see to the window edge
                if (curEnvLen > 0 && j >= 0 && j >= (long long) juce::jmax(0, curEnvLen - 1 - kTailLookMs) * msLen)
                {
                    // past the hit's envelope: the loudest the kick is over the next 25 ms, live
                    const long long m0 = out / msLen;
                    if (m0 != tailBlock)
                    {
                        // look ahead up to 25 ms, but not into the next detected kick (it brings its own duck)
                        long long stop = m0 + kTailLookMs;
                        for (int i = 0; i < hitCount; ++i)
                        {
                            const auto& nh = hits[(size_t) ((hitHead + i) % (int) hits.size())];
                            if (! nh.onsetDone) stop = juce::jmin(stop, (nh.onset - clickLen) / msLen - 3);
                        }
                        tailBlock = m0; tailMax = 0.0f;
                        for (long long m = m0; m <= stop; ++m) tailMax = juce::jmax(tailMax, msK[(size_t) (m & msKMask)]);
                    }
                    // Falls with the kick; only a real new rise (a ghost or retrigger under the tail, 25%+)
                    // pushes it back down - a wobbling tail must not make the bass pump.
                    const float target = juce::jmin(1.0f, tailMax / curEnvPeak);
                    if (target > 1.25f * tailEnv + 0.02f) tailEnv += (target - tailEnv) * tailAtk;
                    else if (target < tailEnv)           tailEnv += (target - tailEnv) * tailRel;
                    duckGain = 1.0f - set.duckDepth * tailEnv;
                }
                else
                {
                    duckGain = autoGainAt(curEnv, curEnvLen, (int) juce::jmin<long long>(j, 1 << 30));
                    tailEnv = set.duckDepth > 0.0f ? (1.0f - duckGain) / set.duckDepth : 0.0f;   // hand over smoothly
                }
            }
            else
                duckGain = j > (long long) cycleLen ? duckGainAt(lut, cycleLen) : duckGainAt(lut, (int) j);
        }

        // ---- space: cuts ride the kick's envelope as it is heard
        const float kOut = readHist(hKickRaw, out);
        kickEnvOut = juce::jmax(std::abs(kOut), kickEnvOut * envRel);
        if (++bellCounter >= 32)
        {
            bellCounter = 0;
            float envNorm = juce::jlimit(0.0f, 1.0f, kickEnvOut / juce::jmax(1e-6f, hitKickPeak));
            updateBellCoeffs(envNorm);
            bellActive.store(set.spaceOn ? envNorm : 0.0f);
        }

        // ---- output per channel: rotate (PHASE off crossfades to dry) -> space -> duck
        const float cs = std::cos(cur), sn = std::sin(cur);
        const int rd = (delayPos + 1) % delayLen;   // oldest sample = latency samples ago
        float midIn = 0.0f, midOut = 0.0f;
        for (int c = 0; c < nc; ++c)
        {
            auto& st = ch[(size_t) c];
            float dry = st.dDry[(size_t) rd];
            float y = dry + lock * (cs * st.dI[(size_t) rd] + sn * st.dQ[(size_t) rd] - dry);
            for (auto& b : st.bells) y = b.process(y);
            midIn += y;

            switch (set.target)
            {
                case DuckTarget::full: y *= duckGain; break;
                case DuckTarget::sub:
                {
                    float lo = 0, hi = 0;
                    splitA.processSample(c, y, lo, hi);
                    y = hi + duckGain * lo;
                    break;
                }
                case DuckTarget::band:
                {
                    float lo2 = 0, hi2 = 0, lo1 = 0, band = 0;
                    splitA.processSample(c, y, lo2, hi2);
                    splitB.processSample(c, lo2, lo1, band);
                    y = bandAllpass.processSample(c, hi2) + lo1 + duckGain * band;
                    break;
                }
            }
            data[c][n] = y;
            midOut += y;
        }
        midIn *= midScale; midOut *= midScale;

        if (traceAngle) traceAngle->push_back(cur);
        if (traceGain)  traceGain->push_back(duckGain);

        // ---- timeline: one cycle since the last kick
        long long j = out - cycleStart;
        if (j >= 0 && j < cycleLen)
        {
            int bin = (int) (j * kTimelineBins / cycleLen);
            if (bin != lastBin)
            {
                if (lastBin >= 0 && lastBin < kTimelineBins && bin > lastBin)
                {
                    tlKick[(size_t) lastBin].store(binKick);
                    tlBassIn[(size_t) lastBin].store(binIn);
                    tlBassOut[(size_t) lastBin].store(binOut);
                }
                binKick = binIn = binOut = 0.0f;
                lastBin = bin;
            }
            binKick = juce::jmax(binKick, std::abs(kOut));
            binIn   = juce::jmax(binIn, std::abs(midIn));
            binOut  = juce::jmax(binOut, std::abs(midOut));
        }

        // ---- phase scope: focused kick vs focused bass as heard
        float bassFocused = scopeFilter.processSample(0, midOut);
        if (++scopeDecim >= scopeEvery)
        {
            scopeDecim = 0;
            int w = scopeWrite.load(std::memory_order_relaxed);
            scopeX[(size_t) w].store(readHist(hKick, out));
            scopeY[(size_t) w].store(bassFocused);
            scopeWrite.store((w + 1) % kScopePoints, std::memory_order_release);
        }

        delayPos = (delayPos + 1) % delayLen;
        ++sampleIndex;
    }

    if (nc == 1 && bass.getNumChannels() > 1)
        bass.copyFrom(1, 0, bass, 0, 0, numSamples);

    const long long out = sampleIndex - latency;
    tlPlayhead.store(juce::jlimit(0.0f, 1.0f, (float) (out - cycleStart) / (float) cycleLen));
    uiAngle.store(wrapPi(cur));
    uiKickLevel.store(juce::jmin(1.0f, kickEnv));
    uiDuckGain.store(duckGain);
}
