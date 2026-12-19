// Headless test runner for AutoPhase. The phase tests mirror analysis/sim2.py so the plugin and the
// reference model are judged by the same yardstick.
//
//   AutoPhaseDiag                          run the self-test (exit 0 = pass)
//   AutoPhaseDiag --wav <dir>              also write dry / processed listening mixes
//   AutoPhaseDiag --kick k.wav --bass b.wav [--out dir]
//                                          process your own stems (plugin defaults) and score the
//                                          phase lock per hit; writes bass_out.wav + mixes
#include <JuceHeader.h>
#include "../PluginProcessor.h"

#include <chrono>
#include <cstdio>
#include <random>

namespace
{
using Signal = std::vector<float>;
constexpr float kPi = juce::MathConstants<float>::pi;
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

int failures = 0;
void check(bool ok, const juce::String& what)
{
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

juce::String argValue(int argc, char** argv, const char* name)
{
    for (int i = 1; i < argc - 1; ++i)
        if (juce::String(argv[i]) == name) return argv[i + 1];
    return {};
}

// ---------------------------------------------------------------- test material (= sim.py synth)
struct Scene { Signal kick, bass; std::vector<int> hits; };

Signal oneKick(double fs, float kickEndHz)
{
    const int kLen = (int) (0.35 * fs);
    Signal one((size_t) kLen);
    double ph = 0;
    for (int i = 0; i < kLen; ++i)
    {
        double t = i / fs, f = kickEndHz + (180.0 - kickEndHz) * std::exp(-t / 0.025);
        ph += 2 * M_PI * f / fs;
        one[(size_t) i] = (float) (std::sin(ph) * std::exp(-t / 0.12) * 0.8);
    }
    return one;
}

Scene synth(double fs, unsigned seed, float kickEndHz, std::vector<float> notes, float bassGain = 1.3f)
{
    Scene s;
    const double beat = 60.0 / 124.0;
    const int N = (int) (16 * beat * fs);
    s.kick.assign((size_t) N, 0.f);
    s.bass.assign((size_t) N, 0.f);

    auto one = oneKick(fs, kickEndHz);
    for (int b = 0; b < 16; ++b)
    {
        int st = (int) (b * beat * fs);
        s.hits.push_back(st);
        for (size_t i = 0; i < one.size() && st + (int) i < N; ++i) s.kick[(size_t) st + i] += one[i];
    }

    std::mt19937 rng(seed);
    double ph = std::uniform_real_distribution<double>(0, 2 * M_PI)(rng);
    for (int i = 0; i < N; ++i)
    {
        double nf = notes[(size_t) ((int) (i / (fs * beat * 1.5)) % (int) notes.size())];
        ph += 2 * M_PI * nf / fs;
        s.bass[(size_t) i] = bassGain * (float) (0.6 * std::sin(ph) + 0.15 * std::sin(2 * ph + 0.3) + 0.05 * std::sin(3 * ph));
    }
    return s;
}

Signal tone(double fs, int N, std::initializer_list<std::pair<double, double>> partials)
{
    Signal y((size_t) N, 0.f);
    for (int i = 0; i < N; ++i)
        for (auto [hz, amp] : partials) y[(size_t) i] += (float) (amp * std::sin(2 * M_PI * hz * i / fs));
    return y;
}

// ---------------------------------------------------------------- running the plugin
// Defaults here = phase only (duck and space off), so the phase tests measure just the phase.
struct Config
{
    bool  useDefaults = false;   // plugin defaults, untouched
    float forced = kNaN;
    bool  phaseOn = true, phaseAuto = true;
    float kickLengthMs = 150.f;
    float duckDepth = 0.f, clickMs = 2.f;
    int   preset = 0, rate = 2, target = 0;   // target: 0 Full, 1 Sub, 2 Band
    float splitHz = 90.f;
    bool  spaceOn = false;
    float spaceDb = 6.f;
    bool  trace = false;
    bool  simple = false;   // the Simple page (auto duck) instead of Advanced
    float fix = 100.f;
    bool  subOnly = true;
};

Config forcedAt(float angle, Config base = {}) { base.forced = angle; return base; }

struct Render { Signal out; std::vector<float> angle, gain; int latency = 0; std::array<float, 3> bells {};
                std::vector<std::pair<float, float>> match; std::vector<int> hitAt; };   // WAVES match before/after, per hit shown

void setP(AutoPhaseAudioProcessor& p, const char* id, float v)
{
    auto* prm = p.apvts.getParameter(id);
    prm->setValueNotifyingHost(prm->convertTo0to1(v));
}

Render render(double fs, const Signal& bass, const Signal* kick, int block = 512, Config cfg = {})
{
    AutoPhaseAudioProcessor p;
    if (! cfg.useDefaults)
    {
        setP(p, "mode", cfg.simple ? 0.f : 1.f);
        setP(p, "fix", cfg.fix);
        setP(p, "subOnly", cfg.subOnly ? 1.f : 0.f);
        setP(p, "phaseOn", cfg.phaseOn ? 1.f : 0.f);
        setP(p, "phaseMode", cfg.phaseAuto ? 0.f : 1.f);
        setP(p, "kickLength", cfg.kickLengthMs);
        setP(p, "duckDepth", cfg.duckDepth);
        setP(p, "duckClick", cfg.clickMs);
        setP(p, "duckRate", (float) cfg.rate);
        setP(p, "duckTarget", (float) cfg.target);
        setP(p, "duckSplit", cfg.splitHz);
        setP(p, "spaceOn", cfg.spaceOn ? 1.f : 0.f);
        setP(p, "spaceAmount", cfg.spaceDb);
        p.setShape(DuckShape::preset(cfg.preset));
    }
    p.prepareToPlay(fs, block);
    auto& e = p.getEngine();
    e.forcedAngle = cfg.forced;

    Render r;
    if (cfg.trace) { e.traceAngle = &r.angle; e.traceGain = &r.gain; }
    r.latency = p.getLatencySamples();
    const int N = (int) bass.size();
    r.out.resize((size_t) N);
    juce::AudioBuffer<float> buf(4, block);
    juce::MidiBuffer midi;
    int shownWaves = 0;
    for (int pos = 0; pos < N; pos += block)
    {
        int n = juce::jmin(block, N - pos);
        buf.setSize(4, n, false, false, true);
        for (int c = 0; c < 2; ++c) buf.copyFrom(c, 0, bass.data() + pos, n);
        for (int c = 2; c < 4; ++c)
            if (kick) buf.copyFrom(c, 0, kick->data() + pos, n); else buf.clear(c, 0, n);
        p.processBlock(buf, midi);
        std::memcpy(r.out.data() + pos, buf.getReadPointer(0), sizeof(float) * (size_t) n);
        if (! cfg.trace) r.angle.push_back(e.uiAngle.load());
        if ((int) r.hitAt.size() < e.uiHitCount.load()) r.hitAt.push_back(pos + n - r.latency);
        if (int v = e.wvVersion.load(); v != shownWaves)
            { shownWaves = v; r.match.push_back({ e.wvMatchBefore.load(), e.wvMatchAfter.load() }); }
    }
    for (int b = 0; b < 3; ++b) r.bells[(size_t) b] = e.bellFreq[(size_t) b].load();
    e.traceAngle = e.traceGain = nullptr;
    return r;
}

Signal delayed(const Signal& x, int d)
{
    Signal y(x.size(), 0.f);
    for (size_t i = (size_t) d; i < x.size(); ++i) y[i] = x[i - (size_t) d];
    return y;
}

// 4th-order Butterworth low-pass @150 Hz, then energy over [start, start+len)
double lowEnergy(double fs, const Signal& a, const Signal& b, int start, int len)
{
    juce::IIRFilter f1, f2;
    f1.setCoefficients(juce::IIRCoefficients::makeLowPass(fs, 150.0, 0.5411961));
    f2.setCoefficients(juce::IIRCoefficients::makeLowPass(fs, 150.0, 1.3065630));
    double e = 0;
    int end = juce::jmin((int) a.size(), start + len);
    for (int i = 0; i < end; ++i)
    {
        float y = f2.processSingleSampleRaw(f1.processSingleSampleRaw(a[(size_t) i] + b[(size_t) i]));
        if (i >= start) e += (double) y * y;
    }
    return e;
}

double rms(const Signal& x, int start, int len)
{
    double e = 0; int n = 0;
    for (int i = juce::jmax(0, start); i < juce::jmin((int) x.size(), start + len); ++i, ++n) e += (double) x[(size_t) i] * x[(size_t) i];
    return std::sqrt(e / juce::jmax(1, n));
}

double db(double ratio) { return 20.0 * std::log10(juce::jmax(1e-12, ratio)); }

// ---------------------------------------------------------------- phase lock
struct HitStats { double dryMean = 0, dryWorst = 0, procMean = 0, procWorst = 0, worstAngleMean = 0; int n = 0; };

HitStats scoreScene(double fs, const Scene& s, Config cfg = {})
{
    auto proc = render(fs, s.bass, &s.kick, 512, cfg);
    const int D = proc.latency, L = (int) (0.25 * fs);
    auto kd = delayed(s.kick, D);

    std::vector<Render> fixed;
    for (int a = 0; a < 36; ++a)
        fixed.push_back(render(fs, s.bass, &s.kick, 512, forcedAt(-kPi + 2 * kPi * a / 36, cfg)));

    HitStats st;
    st.dryWorst = st.procWorst = 1e9;
    for (size_t h = 1; h < s.hits.size(); ++h)
    {
        int at = s.hits[h] + D;
        double best = 0, worst = 1e30;
        for (auto& f : fixed)
        {
            double e = lowEnergy(fs, kd, f.out, at, L);
            best = juce::jmax(best, e); worst = juce::jmin(worst, e);
        }
        double dry = 10 * std::log10(lowEnergy(fs, s.kick, s.bass, s.hits[h], L) / best);
        double pr  = 10 * std::log10(lowEnergy(fs, kd, proc.out, at, L) / best);
        st.dryMean += dry; st.procMean += pr; st.worstAngleMean += 10 * std::log10(worst / best);
        st.dryWorst = juce::jmin(st.dryWorst, dry); st.procWorst = juce::jmin(st.procWorst, pr);
        ++st.n;
    }
    st.dryMean /= st.n; st.procMean /= st.n; st.worstAngleMean /= st.n;
    return st;
}

void testLocking(double fs)
{
    std::printf("\nPhase lock at %.0f Hz (dB below the best angle per hit; 0 = perfect)\n", fs);
    const float A1 = 55.f;
    struct Case { const char* name; float kickEnd; std::vector<float> notes; };
    std::vector<Case> cases = {
        { "in key, moving bass ", A1,     { A1, A1 * 1.189207f, A1 * 0.749154f, A1 * 0.890899f } },
        { "kick on E2         ", 82.41f,  { A1, A1 * 1.189207f, A1 * 0.749154f, A1 * 0.890899f } },
        { "same note as kick  ", A1,      { A1, A1, A1 * 1.0001f, A1 * 1.003f } },
    };
    for (auto& c : cases)
        for (unsigned seed : { 1u, 2u })
        {
            auto st = scoreScene(fs, synth(fs, seed, c.kickEnd, c.notes));
            std::printf("  %s seed %u | dry %5.2f / worst %5.2f | locked %5.2f / worst %5.2f | (worst angle %5.2f)\n",
                        c.name, seed, st.dryMean, st.dryWorst, st.procMean, st.procWorst, st.worstAngleMean);
            check(st.procMean > -0.25 && st.procWorst > -0.75 && st.procWorst >= st.dryWorst - 0.05,
                  juce::String("locks within 0.25 dB avg / 0.75 dB worst: ") + c.name);
        }
}

void testLockingWithDuck(double fs)
{
    std::printf("\nPhase lock under a duck (Pump, 100%%): aligns what the duck lets through\n");
    for (int target : { 0, 1 })   // FULL, SUB (90 Hz split: only the low part is ducked)
    for (unsigned seed : { 1u, 2u })
    {
        Config cfg; cfg.duckDepth = 100.f; cfg.preset = 0; cfg.rate = 2; cfg.target = target;
        auto st = scoreScene(fs, synth(fs, seed, 55.f, { 55.f, 65.41f, 41.2f, 49.f }), cfg);
        std::printf("  %s seed %u | locked %5.2f / worst %5.2f | (worst angle %5.2f)\n", target ? "SUB " : "FULL", seed, st.procMean, st.procWorst, st.worstAngleMean);
        check(st.procMean > -0.25 && st.procWorst > -0.75, juce::String("locks within 0.25 dB avg / 0.75 dB worst with the duck on: ") + (target ? "SUB" : "FULL"));
    }
}

void testHeldDuringHits(double fs)
{
    std::printf("\nRotation is held while each kick plays (no pitch bending)\n");
    auto s = synth(fs, 3, 55.f, { 55.f, 65.4f, 41.2f, 49.f });
    Config cfg; cfg.trace = true;
    auto r = render(fs, s.bass, &s.kick, 512, cfg);
    double worst = 0;
    for (size_t h = 1; h < s.hits.size(); ++h)
    {
        int a = s.hits[h] + r.latency + 2, b = juce::jmin((int) r.angle.size(), a + (int) (0.2 * fs));
        for (int i = a + 1; i < b; ++i)
            worst = juce::jmax(worst, (double) std::abs(std::remainder(r.angle[(size_t) i] - r.angle[(size_t) a], 2 * M_PI)));
    }
    check(worst < 0.001, juce::String("max drift inside a hit: ") + juce::String(juce::radiansToDegrees(worst), 4) + " deg");
}

void testPhaseHiddenInDuck(double fs)
{
    std::printf("\nAUTO phase only moves while the duck has the bass silent\n");
    auto s = synth(fs, 4, 55.f, { 55.f, 65.4f, 41.2f, 49.f });
    for (int preset : { 1, 0 })   // Step, Pump: both start fully closed
    {
        // 1/8: the bass comes back while the kick is still ringing, so there's something to align
        Config cfg; cfg.duckDepth = 100.f; cfg.preset = preset; cfg.rate = 1; cfg.trace = true; cfg.clickMs = 2.f;
        auto r = render(fs, s.bass, &s.kick, 512, cfg);
        int moves = 0, audibleMoves = 0;
        for (size_t i = 1; i < r.angle.size(); ++i)
            if (std::abs(r.angle[i] - r.angle[i - 1]) > 1e-6f)
            {
                ++moves;
                if (r.gain[i] >= 0.03f) ++audibleMoves;
            }
        check(moves > 0 && audibleMoves == 0, juce::String(DuckShape::presets()[(size_t) preset].name) + ": "
              + juce::String(moves) + " samples of movement, " + juce::String(audibleMoves) + " while the bass was audible");
    }
}

// ---------------------------------------------------------------- duck
void testWaves(double fs)
{
    std::printf("\nWAVES view: match (kick vs bass as heard) before -> after the rotation\n");
    struct Case { const char* name; Config cfg; float minMean; };
    Config duck; duck.duckDepth = 100.f;
    Config off;  off.phaseOn = false;
    for (auto& c : { Case { "phase only", {}, 0.1f }, Case { "Pump duck ", duck, 0.1f }, Case { "phase OFF ", off, -1.f } })
    {
        auto sc = synth(fs, 1, 55.f, { 55.f, 65.41f, 41.2f, 49.f });
        auto r = render(fs, sc.bass, &sc.kick, 256, c.cfg);
        double mb = 0, ma = 0, worst = 0;
        for (auto [b, a] : r.match) { mb += b; ma += a; worst = std::min(worst, (double) (a - b)); }
        int n = juce::jmax(1, (int) r.match.size());
        mb /= n; ma /= n;
        std::printf("  %s | %2d hits | before %+5.0f%%  after %+5.0f%% | worst change %+5.1f%%\n",
                    c.name, (int) r.match.size(), 100 * mb, 100 * ma, 100 * worst);
        // The dry bass isn't exactly one of the rotations, so on a hit where nothing lines up
        // (both under ~10%) it can beat the best rotation by a few points.
        if (c.cfg.phaseOn)
            check((int) r.match.size() >= 15 && worst > -0.04 && ma > mb + c.minMean,
                  juce::String("every hit shown, never worse after: ") + c.name);
        else
            check((int) r.match.size() >= 15 && std::abs(ma - mb) < 1e-4, "phase off: before = after");
    }
}

// SIMPLE: the duck follows the kick. Silent on its first sample, held while the kick's low end is
// still building, then the bass only ever rises (no re-ducking, no gap) and is fully back once
// the kick has died away.
// Kick detection on the hard cases the pack benchmark found: a long boomy kick retriggered over its
// own ringing tail, a kick with a rumbly room tail (must not add hits), and quiet ghost kicks.
void testDetect(double fs)
{
    std::printf("\nKick detection (Simple page)\n");
    std::mt19937 rng(7);
    std::normal_distribution<float> nd(0.f, 1.f);
    auto track = [&] (double bpm, std::vector<std::pair<double, float>> pattern, int bars, auto oneShot, std::vector<int>& hits)
    {
        const double spb = 60.0 / bpm;
        const int N = (int) (bars * 4 * spb * fs);
        Signal k((size_t) N, 0.f);
        hits.clear();
        std::vector<float> gains;
        for (int b = 0; b < bars; ++b)
            for (auto [beat, g] : pattern) { hits.push_back((int) ((b * 4 + beat) * spb * fs)); gains.push_back(g); }
        for (size_t i = 0; i < hits.size(); ++i)
        {
            int end = i + 1 < hits.size() ? hits[i + 1] : N;   // choked at the next hit
            Signal one = oneShot(end - hits[i]);
            const int fade = (int) (0.001 * fs);
            for (int j = 0; j < (int) one.size() && hits[i] + j < N; ++j)
                k[(size_t) (hits[i] + j)] += gains[i] * one[(size_t) j] * (j >= (int) one.size() - fade ? (float) ((int) one.size() - j) / fade : 1.f);
        }
        return k;
    };
    auto score = [&] (const Signal& kick, const std::vector<int>& hits, const char* what)
    {
        Signal bass = tone(fs, (int) kick.size(), { { 55.0, 0.3 } });
        Config cfg; cfg.simple = true;
        auto r = render(fs, bass, &kick, 64, cfg);
        int matched = 0;
        for (int h : hits)
            for (int d : r.hitAt) if (d >= h - (int) (0.015 * fs) && d <= h + 64 + (int) (0.015 * fs)) { ++matched; break; }
        int extra = (int) r.hitAt.size() - matched;
        check(matched == (int) hits.size() && extra == 0,
              juce::String(what) + ": caught " + juce::String(matched) + "/" + juce::String((int) hits.size()) + ", extra " + juce::String(extra));
    };
    std::vector<int> hits;

    auto boom = [&] (int len)   // 808-style: pitch drop into a 50 Hz tone, still ringing (~-8 dB) at the next hit
    {
        Signal y((size_t) len); double ph = 0;
        for (int i = 0; i < len; ++i)
        {
            double t = i / fs, f = 50.0 + 100.0 * std::exp(-t / 0.015);
            ph += 2 * M_PI * f / fs;
            y[(size_t) i] = (float) (0.8 * std::sin(ph) * std::exp(-t / 0.35));
        }
        return y;
    };
    score(track(132, { { 0, 1.f }, { 1.75, 1.f }, { 2.5, 1.f } }, 4, boom, hits), hits, "808 retriggered while still ringing");

    auto rumbly = [&] (int len)   // short kick + a wobbling low rumble (~-20 dB peaks, like the Linn kick) for half a second
    {
        Signal y = oneKick(fs, 50.f); y.resize((size_t) len, 0.f);
        juce::IIRFilter lp; lp.setCoefficients(juce::IIRCoefficients::makeLowPass(fs, 120.0));
        for (int i = 0; i < len; ++i)
        {
            double t = i / fs;
            float n = lp.processSingleSampleRaw(nd(rng));
            y[(size_t) i] += (float) (0.3 * n * (0.6 + 0.4 * std::sin(2 * M_PI * 9 * t)) * std::exp(-t / 0.4) * (t > 0.06 ? 1.0 : t / 0.06));
        }
        return y;
    };
    score(track(124, { { 0, 1.f }, { 0.75, 1.f }, { 2, 1.f }, { 2.75, 1.f } }, 4, rumbly, hits), hits, "kick with a rumbly room tail (no false hits)");

    auto plain = [&] (int len) { Signal y = oneKick(fs, 50.f); y.resize((size_t) len, 0.f); return y; };
    const float ghost = std::pow(10.f, -10.f / 20.f);
    // (a ghost buried under the last kick's tail needs no duck of its own: the bass is still down)
    score(track(128, { { 0, 1.f }, { 1, ghost }, { 2, 1.f }, { 2.75, ghost } }, 4, plain, hits), hits, "ghost kicks 10 dB quieter");
}

void testSimple(double fs)
{
    std::printf("\nSimple page (one FIX knob): the duck follows the kick\n");
    auto s = synth(fs, 1, 55.f, { 55.f, 65.41f, 41.2f, 49.f });
    for (float fix : { 100.f, 60.f })
    {
        Config cfg; cfg.simple = true; cfg.fix = fix; cfg.subOnly = false; cfg.trace = true;
        auto r = render(fs, s.bass, &s.kick, 512, cfg);
        const int click = (int) std::round(0.002 * fs);
        double worstAt = 0, worstPre = 0, worstDrop = 0, worstBack = 0, latestBack = 0;
        const int slack = (int) std::round(0.0005 * fs);   // onset found to within 0.5 ms, as in the Duck test
        for (size_t h = 1; h + 1 < s.hits.size(); ++h)
        {
            int at = s.hits[h] + r.latency, next = s.hits[h + 1] + r.latency;
            worstAt  = juce::jmax(worstAt, std::abs(r.gain[(size_t) (at + slack)] - (1.0 - fix / 100.0)));
            worstPre = juce::jmax(worstPre, std::abs(r.gain[(size_t) (at - click - 2)] - 1.0));
            int back = -1;
            for (int i = at + slack + 1; i < next - click - 2; ++i)
            {
                worstDrop = juce::jmax(worstDrop, (double) (r.gain[(size_t) i - 1] - r.gain[(size_t) i]));
                if (back < 0 && r.gain[(size_t) i] > 0.999f) back = i;
            }
            worstBack  = juce::jmax(worstBack, 1.0 - r.gain[(size_t) (next - click - 3)]);
            latestBack = juce::jmax(latestBack, (back - at) * 1000.0 / fs);
        }
        juce::String tag = "FIX " + juce::String((int) fix) + "%: ";
        check(worstAt < 1e-3, tag + "bass at " + juce::String(100 - (int) fix) + "% from the kick's first sample (error " + juce::String(worstAt, 5) + ")");
        check(worstPre < 1e-3, tag + "untouched until the 2 ms fade before the kick");
        check(worstDrop < 1e-4, tag + "after the kick the bass only comes back up (worst dip " + juce::String(worstDrop, 6) + ")");
        check(worstBack < 1e-3 && latestBack < 400, tag + "fully back " + juce::String(latestBack, 0) + " ms after the kick (kick fades out over ~350 ms)");
    }
    for (bool sub : { false, true })
    for (unsigned seed : { 1u, 2u })
    {
        Config cfg; cfg.simple = true; cfg.subOnly = sub;
        auto st = scoreScene(fs, synth(fs, seed, 55.f, { 55.f, 65.41f, 41.2f, 49.f }), cfg);
        std::printf("  phase lock, %s, seed %u | locked %5.2f / worst %5.2f dB below the best angle\n", sub ? "SUB ONLY" : "full    ", seed, st.procMean, st.procWorst);
        check(st.procMean > -0.25 && st.procWorst > -0.75, "phase locks under the auto duck too");
    }
}

void testDuck(double fs)
{
    std::printf("\nDuck\n");
    auto s = synth(fs, 1, 55.f, { 55.f });
    const int N = (int) s.kick.size();
    auto bass = tone(fs, N, { { 50.0, 0.5 } });

    Config cfg; cfg.duckDepth = 100.f; cfg.preset = 5 /* Linear */; cfg.rate = 1 /* 1/8 */; cfg.trace = true; cfg.clickMs = 2.f;
    auto r = render(fs, bass, &s.kick, 512, cfg);
    const int cycle = (int) std::round(0.5 * 60.0 / 120.0 * fs);   // 1/8 at 120 bpm (no host tempo)
    const int click = (int) std::round(0.002 * fs);

    double worstOnset = 0, worstMid = 0, worstPre = 0;
    for (size_t h = 1; h < s.hits.size(); ++h)
    {
        int at = s.hits[h] + r.latency;
        // where the gain actually bottoms out vs. the kick's real first sample
        int firstClosed = -1;
        for (int i = at - (int) (0.005 * fs); i < at + (int) (0.005 * fs); ++i)
            if (r.gain[(size_t) i] <= 0.001f) { firstClosed = i; break; }
        worstOnset = juce::jmax(worstOnset, std::abs((double) (firstClosed - at)) * 1000.0 / fs);
        worstMid = juce::jmax(worstMid, std::abs(r.gain[(size_t) (at + cycle / 2)] - 0.5));
        worstPre = juce::jmax(worstPre, std::abs(r.gain[(size_t) (at - click - 2)] - 1.0));
    }
    check(worstOnset <= 0.5, "bass silent from the kick's first sample (worst error " + juce::String(worstOnset, 3) + " ms)");
    check(worstPre < 1e-3, "untouched until the CLICK fade starts (max dip " + juce::String(worstPre, 5) + ")");
    check(worstMid < 0.01, "follows the drawn curve (Linear: half way = 0.5, worst error " + juce::String(worstMid, 4) + ")");

    // SUB: the low end ducks, the top passes
    Config sub = cfg; sub.target = 1; sub.splitHz = 90.f; sub.preset = 1 /* Step */; sub.trace = false;
    auto low  = render(fs, tone(fs, N, { { 40.0, 0.5 } }), &s.kick, 512, sub);
    auto high = render(fs, tone(fs, N, { { 1000.0, 0.5 } }), &s.kick, 512, sub);
    double lowDuck = -1e9, highDev = 0;
    for (size_t h = 1; h < s.hits.size(); ++h)
    {
        int at = s.hits[h] + low.latency;
        // Step holds the bass closed for 0.35 of the cycle (87 ms at 1/8, 120 bpm)
        lowDuck = juce::jmax(lowDuck, db(rms(low.out, at + (int) (0.01 * fs), (int) (0.06 * fs)) / 0.3536));
        highDev = juce::jmax(highDev, std::abs(db(rms(high.out, at, (int) (0.1 * fs)) / 0.3536)));
    }
    check(lowDuck < -24.0, "SUB: 40 Hz (an octave under the 90 Hz split) ducked to " + juce::String(lowDuck, 1) + " dB during the hit");
    check(highDev < 0.1, "SUB: 1 kHz untouched (within " + juce::String(highDev, 3) + " dB)");
}

// ---------------------------------------------------------------- space
void testSpace(double fs)
{
    std::printf("\nSpace\n");
    auto s = synth(fs, 1, 55.f, { 55.f });
    const int N = (int) s.kick.size();
    auto bass = tone(fs, N, { { 55.0, 0.4 }, { 400.0, 0.2 } });   // 55 Hz fights the kick, 400 Hz doesn't

    Config off; off.phaseOn = false;
    Config on = off; on.spaceOn = true; on.spaceDb = 12.f;
    auto a = render(fs, bass, &s.kick, 512, off), b = render(fs, bass, &s.kick, 512, on);

    // Level of one frequency over a window (Hann-weighted projection onto that sine).
    auto bandRms = [fs] (const Signal& x, double hz, int start, int len)
    {
        double re = 0, im = 0, wsum = 0;
        for (int i = 0; i < len; ++i)
        {
            double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / (len - 1)), ph = 2 * M_PI * hz * (start + i) / fs;
            re += w * x[(size_t) (start + i)] * std::cos(ph); im += w * x[(size_t) (start + i)] * std::sin(ph); wsum += w;
        }
        return std::sqrt(re * re + im * im) / wsum;
    };

    double cut = 0, between = 0, top = 0;
    int n = 0;
    for (size_t h = 2; h < s.hits.size(); ++h)
    {
        int at = s.hits[h] + a.latency;
        if (at + (int) (0.46 * fs) >= N) break;
        ++n;
        cut     += db(bandRms(b.out, 55.0, at + (int) (0.01 * fs), (int) (0.04 * fs)) / bandRms(a.out, 55.0, at + (int) (0.01 * fs), (int) (0.04 * fs)));
        between += db(bandRms(b.out, 55.0, at + (int) (0.40 * fs), (int) (0.06 * fs)) / bandRms(a.out, 55.0, at + (int) (0.40 * fs), (int) (0.06 * fs)));
        top     += db(bandRms(b.out, 400.0, at, (int) (0.1 * fs)) / bandRms(a.out, 400.0, at, (int) (0.1 * fs)));
    }
    cut /= n; between /= n; top /= n;
    check(b.bells[0] > 45.f && b.bells[0] < 70.f, "cut placed where they overlap: " + juce::String(b.bells[0], 1) + " Hz");
    check(cut < -4.0, "cuts the overlap while the kick plays (" + juce::String(cut, 2) + " dB at 55 Hz)");
    check(std::abs(between) < 0.5, "lets go between kicks (" + juce::String(between, 2) + " dB)");
    check(std::abs(top) < 0.5, "leaves the rest of the bass alone (400 Hz " + juce::String(top, 2) + " dB)");
}

// ---------------------------------------------------------------- transparency, invariance, cpu
// Magnitude response of an impulse rendered through the plugin, read from the latency onward.
std::pair<float, float> responseRange(const Render& r, double fs, double loHz, double hiHz)
{
    const int fftOrder = 17, F = 1 << fftOrder;
    std::vector<float> buf((size_t) F * 2, 0.f);
    for (int i = 0; i < F && r.latency + i < (int) r.out.size(); ++i) buf[(size_t) i] = r.out[(size_t) (r.latency + i)];
    juce::dsp::FFT fft(fftOrder);
    fft.performFrequencyOnlyForwardTransform(buf.data());
    float lo = 1e9f, hi = 0.f;
    for (int k = (int) (loHz * F / fs); k <= (int) (hiHz * F / fs); ++k)
        { lo = juce::jmin(lo, buf[(size_t) k]); hi = juce::jmax(hi, buf[(size_t) k]); }
    return { lo, hi };
}

void testTransparency(double fs)
{
    std::printf("\nTransparency and latency at %.0f Hz\n", fs);
    const int N = (int) (3 * fs);
    Signal imp((size_t) N, 0.f); imp[0] = 1.f;
    const double top = juce::jmin(18000.0, 0.41 * fs);

    Config off; off.phaseOn = false;
    auto r = render(fs, imp, nullptr, 512, off);
    int peakAt = (int) (std::max_element(r.out.begin(), r.out.end(), [] (float a, float b) { return std::abs(a) < std::abs(b); }) - r.out.begin());
    check(peakAt == r.latency && std::abs(r.out[(size_t) peakAt] - 1.f) < 1e-6f,
          "PHASE off = dry bass, delayed by exactly the reported latency (" + juce::String(r.latency) + " samples, "
          + juce::String(1000.0 * r.latency / fs, 1) + " ms)");

    for (float a : { 0.0f, 0.7f, 2.0f, -2.9f, kPi })
    {
        auto [lo, hi] = responseRange(render(fs, imp, nullptr, 512, forcedAt(a)), fs, 20.0, top);
        check(db(hi / lo) < 0.05, "rotated " + juce::String(juce::radiansToDegrees(a), 0) + " deg: level flat 20 Hz-"
              + juce::String(top / 1000.0, 1) + " kHz (ripple " + juce::String(db(hi / lo), 4) + " dB)");
    }

    Config defaults; defaults.useDefaults = true;
    auto [lo, hi] = responseRange(render(fs, imp, nullptr, 512, defaults), fs, 20.0, top);
    check(db(hi / lo) < 0.05, "plugin defaults, no kick: flat (ripple " + juce::String(db(hi / lo), 4) + " dB)");
}

void testBlockSizes(double fs)
{
    std::printf("\nHost buffer size does not change the result (plugin defaults: duck + phase + space)\n");
    auto s = synth(fs, 5, 55.f, { 55.f, 65.4f });
    Config d; d.useDefaults = true;
    auto a = render(fs, s.bass, &s.kick, 512, d), b = render(fs, s.bass, &s.kick, 37, d), c = render(fs, s.bass, &s.kick, 2048, d);
    float d1 = 0, d2 = 0;
    for (size_t i = 0; i < a.out.size(); ++i)
        { d1 = juce::jmax(d1, std::abs(a.out[i] - b.out[i])); d2 = juce::jmax(d2, std::abs(a.out[i] - c.out[i])); }
    // Space retunes its cuts every 32 samples, counted from the block start, so allow float noise.
    check(d1 < 1e-4f && d2 < 1e-4f, "512 vs 37 vs 2048 samples: max diff " + juce::String(juce::jmax(d1, d2), 9));
}

void testCpu(double fs)
{
    std::printf("\nCPU (plugin defaults)\n");
    auto s = synth(fs, 1, 55.f, { 55.f, 65.4f });
    Signal bass, kick;
    for (int rep = 0; rep < 8; ++rep)   // ~1 minute of audio
        { bass.insert(bass.end(), s.bass.begin(), s.bass.end()); kick.insert(kick.end(), s.kick.begin(), s.kick.end()); }
    Config d; d.useDefaults = true;
    auto t0 = std::chrono::steady_clock::now();
    render(fs, bass, &kick, 256, d);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double audio = bass.size() / fs;
    std::printf("  %.1f s of stereo audio in %.3f s = %.0fx realtime (%.2f%% of one core)\n", audio, secs, audio / secs, 100 * secs / audio);
    check(secs / audio < 0.02, "uses under 2% of one core");
}

// ---------------------------------------------------------------- WAV I/O
bool readWav(const juce::File& f, Signal& out, double& fs, int& chans, juce::AudioBuffer<float>& full)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(f));
    if (! r) return false;
    fs = r->sampleRate; chans = (int) r->numChannels;
    full.setSize(chans, (int) r->lengthInSamples);
    r->read(&full, 0, (int) r->lengthInSamples, 0, true, true);
    out.assign((size_t) full.getNumSamples(), 0.f);
    for (int c = 0; c < chans; ++c)
        for (int i = 0; i < full.getNumSamples(); ++i) out[(size_t) i] += full.getSample(c, i) / (float) chans;
    return true;
}

void writeWav(const juce::File& f, const std::vector<const Signal*>& chans, double fs, int bits = 24)
{
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os(f.createOutputStream().release());
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.get(), fs, (unsigned) chans.size(), bits, {}, 0));
    if (! w) return;
    os.release();
    juce::AudioBuffer<float> b((int) chans.size(), (int) chans[0]->size());
    for (int c = 0; c < (int) chans.size(); ++c) b.copyFrom(c, 0, chans[(size_t) c]->data(), b.getNumSamples());
    w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
}

Signal mix(const Signal& a, const Signal& b) { Signal y(a.size()); for (size_t i = 0; i < a.size(); ++i) y[i] = a[i] + b[i]; return y; }
Signal unDelay(const Signal& x, int d) { Signal y(x.begin() + d, x.end()); y.resize(x.size(), 0.f); return y; }

void writeListening(const juce::File& dir)
{
    dir.createDirectory();
    const double fs = 48000;
    auto s = synth(fs, 2, 55.f, { 55.f, 55.f, 55.f * 1.0001f, 55.f * 1.003f });
    Config phaseOnly;
    Config defaults; defaults.useDefaults = true;
    auto p = render(fs, s.bass, &s.kick, 512, phaseOnly), d = render(fs, s.bass, &s.kick, 512, defaults);
    auto dry = mix(s.kick, s.bass);
    auto lockedMix = mix(s.kick, unDelay(p.out, p.latency)), fullMix = mix(s.kick, unDelay(d.out, d.latency));
    writeWav(dir.getChildFile("kick_bass_dry.wav"), { &dry }, fs);
    writeWav(dir.getChildFile("kick_bass_phase_only.wav"), { &lockedMix }, fs);
    writeWav(dir.getChildFile("kick_bass_defaults.wav"), { &fullMix }, fs);
    std::printf("\nListening files: %s/{kick_bass_dry,kick_bass_phase_only,kick_bass_defaults}.wav\n", dir.getFullPathName().toRawUTF8());
}

// ---------------------------------------------------------------- your own stems
int processStems(const juce::File& kickFile, const juce::File& bassFile, const juce::File& outDir)
{
    Signal kick, bassMono; double fsK = 0, fsB = 0; int chK = 0, chB = 0;
    juce::AudioBuffer<float> kickFull, bassFull;
    if (! readWav(kickFile, kick, fsK, chK, kickFull) || ! readWav(bassFile, bassMono, fsB, chB, bassFull))
        { std::printf("Could not read the kick or bass file.\n"); return 1; }
    if (fsK != fsB) { std::printf("Kick and bass must share a sample rate (%.0f vs %.0f).\n", fsK, fsB); return 1; }
    const double fs = fsB;
    size_t N = juce::jmax(kick.size(), bassMono.size());
    kick.resize(N, 0.f); bassMono.resize(N, 0.f);

    // 1) the full plugin at its defaults, stereo, for listening
    AutoPhaseAudioProcessor p;
    p.prepareToPlay(fs, 512);
    const int D = p.getLatencySamples(), block = 512, total = (int) N + D;
    juce::AudioBuffer<float> io(4, block);
    juce::MidiBuffer midi;
    Signal outL((size_t) total), outR((size_t) total);
    for (int pos = 0; pos < total; pos += block)
    {
        int n = juce::jmin(block, total - pos);
        io.setSize(4, n, false, false, true);
        io.clear();
        for (int i = 0; i < n; ++i)
        {
            int src = pos + i;
            if (src < bassFull.getNumSamples())
                for (int c = 0; c < 2; ++c) io.setSample(c, i, bassFull.getSample(juce::jmin(c, chB - 1), src));
            if (src < (int) N) { io.setSample(2, i, kick[(size_t) src]); io.setSample(3, i, kick[(size_t) src]); }
        }
        p.processBlock(io, midi);
        std::memcpy(outL.data() + pos, io.getReadPointer(0), sizeof(float) * (size_t) n);
        std::memcpy(outR.data() + pos, io.getReadPointer(1), sizeof(float) * (size_t) n);
    }
    Signal outLeft(outL.begin() + D, outL.end()), outRight(outR.begin() + D, outR.end());
    outDir.createDirectory();
    writeWav(outDir.getChildFile("bass_out.wav"), { &outLeft, &outRight }, fs);
    Signal mono(N), dryMix(N), outMix(N);
    for (size_t i = 0; i < N; ++i)
    {
        mono[i] = 0.5f * (outLeft[i] + outRight[i]);
        outMix[i] = kick[i] + mono[i];
        dryMix[i] = kick[i] + bassMono[i];
    }
    writeWav(outDir.getChildFile("kick_bass_dry.wav"), { &dryMix }, fs);
    writeWav(outDir.getChildFile("kick_bass_out.wav"), { &outMix }, fs);

    // 2) phase lock alone, scored per hit against the best fixed angle (brute force)
    auto proc = render(fs, bassMono, &kick);
    std::vector<int> onsets;   // hit times (block accuracy) from a phase-only run
    {
        AutoPhaseAudioProcessor q; q.prepareToPlay(fs, 512);
        setP(q, "duckDepth", 0.f); setP(q, "spaceOn", 0.f);
        int last = 0;
        for (int pos = 0; pos < total; pos += block)
        {
            int n = juce::jmin(block, total - pos);
            io.setSize(4, n, false, false, true); io.clear();
            for (int i = 0; i < n; ++i)
                if (pos + i < (int) N) { io.setSample(0, i, bassMono[(size_t) (pos + i)]); io.setSample(1, i, bassMono[(size_t) (pos + i)]);
                                         io.setSample(2, i, kick[(size_t) (pos + i)]); io.setSample(3, i, kick[(size_t) (pos + i)]); }
            q.processBlock(io, midi);
            int hc = q.getEngine().uiHitCount.load();
            if (hc != last) { onsets.push_back(pos - D); last = hc; }
        }
    }
    auto kd = delayed(kick, proc.latency);
    std::vector<Render> fixed;
    for (int a = 0; a < 36; ++a) fixed.push_back(render(fs, bassMono, &kick, 512, forcedAt(-kPi + 2 * kPi * a / 36)));
    const int L = (int) (0.25 * fs);
    std::printf("%zu kick hits. Phase lock per hit, dB below the best possible angle (0 = perfect):\n", onsets.size());
    std::printf("     time |   dry  locked   worst-angle\n");
    double sumDry = 0, sumLock = 0, worstDry = 0, worstLock = 0; int n = 0;
    for (int on : onsets)
    {
        if (on < 0 || on + L >= (int) N) continue;
        double best = 0, worst = 1e30;
        for (auto& f : fixed) { double e = lowEnergy(fs, kd, f.out, on + proc.latency, L); best = juce::jmax(best, e); worst = juce::jmin(worst, e); }
        if (best <= 0) continue;
        double dry = 10 * std::log10(juce::jmax(1e-12, lowEnergy(fs, kick, bassMono, on, L)) / best);
        double lk  = 10 * std::log10(juce::jmax(1e-12, lowEnergy(fs, kd, proc.out, on + proc.latency, L)) / best);
        std::printf("  %7.3f s | %6.2f  %6.2f  %6.2f\n", on / fs, dry, lk, 10 * std::log10(worst / best));
        sumDry += dry; sumLock += lk; worstDry = juce::jmin(worstDry, dry); worstLock = juce::jmin(worstLock, lk); ++n;
    }
    if (n > 0)
        std::printf("Dry: avg %.2f, worst %.2f dB  |  Locked: avg %.2f, worst %.2f dB  (below best possible)\n",
                    sumDry / n, worstDry, sumLock / n, worstLock);
    std::printf("Wrote bass_out.wav (plugin defaults), kick_bass_dry.wav, kick_bass_out.wav to %s\n", outDir.getFullPathName().toRawUTF8());
    return 0;
}
}

// ---------------------------------------------------------------- batch benchmark
// --bench --kick k.wav --bass b.wav --mode simple|full|phase [--fix N] --out low.wav [--listen out.wav]
// Writes the low end (LP 300 Hz, decimated x8) of: kick, dry bass, AUTO output, the AUTO duck gain,
// then the output at 24 fixed angles, all latency-aligned, so a script can score each hit against
// the best angle for that hit. Prints the hit count the engine saw.
int bench(int argc, char** argv)
{
    auto cwd = juce::File::getCurrentWorkingDirectory();
    Signal kick, bass; double fsK = 0, fsB = 0; int chK = 0, chB = 0;
    juce::AudioBuffer<float> kf, bf;
    if (! readWav(cwd.getChildFile(argValue(argc, argv, "--kick")), kick, fsK, chK, kf)
        || ! readWav(cwd.getChildFile(argValue(argc, argv, "--bass")), bass, fsB, chB, bf) || fsK != fsB)
        { std::printf("bench: bad input\n"); return 1; }
    const double fs = fsB;
    const auto mode = argValue(argc, argv, "--mode");
    const auto fixArg = argValue(argc, argv, "--fix");
    Config cfg;
    if (mode == "phase") { cfg.phaseOn = true; cfg.phaseAuto = true; }   // Advanced: phase lock only
    else { cfg.simple = true; cfg.subOnly = mode != "full"; cfg.fix = fixArg.isNotEmpty() ? fixArg.getFloatValue() : 100.f; }

    const size_t N0 = juce::jmax(kick.size(), bass.size());
    const int pad = (int) (0.5 * fs);
    kick.resize(N0 + (size_t) pad, 0.f); bass.resize(N0 + (size_t) pad, 0.f);

    Config tc = cfg; tc.trace = true;
    auto autoR = render(fs, bass, &kick, 512, tc);
    const int D = autoR.latency;
    std::vector<Signal> chans { kick, bass, Signal(autoR.out.begin() + D, autoR.out.end()), Signal() };
    chans[3].assign(autoR.gain.begin() + juce::jmin((int) autoR.gain.size(), D), autoR.gain.end());
    const int kAngles = 24;
    for (int a = 0; a < kAngles; ++a)
    {
        auto r = render(fs, bass, &kick, 512, forcedAt(-kPi + 2 * kPi * a / kAngles, cfg));
        chans.emplace_back(r.out.begin() + D, r.out.end());
    }

    if (auto lis = argValue(argc, argv, "--listen"); lis.isNotEmpty())
    {
        Signal mix(N0);
        for (size_t i = 0; i < N0; ++i) mix[i] = kick[i] + chans[2][i];
        Signal b2(chans[2].begin(), chans[2].begin() + (long) N0);
        writeWav(cwd.getChildFile(lis), { &mix }, fs);
        writeWav(cwd.getChildFile(lis).withFileExtension("bass.wav"), { &b2 }, fs);
    }

    // low-pass + decimate (the gain channel is only decimated)
    const int dec = 8;
    std::vector<Signal> low;
    for (size_t c = 0; c < chans.size(); ++c)
    {
        Signal& x = chans[c];
        x.resize(N0, c == 3 ? 1.f : 0.f);
        juce::IIRFilter f1, f2;
        f1.setCoefficients(juce::IIRCoefficients::makeLowPass(fs, 300.0, 0.5411961));
        f2.setCoefficients(juce::IIRCoefficients::makeLowPass(fs, 300.0, 1.3065630));
        Signal y;
        for (size_t i = 0; i < N0; ++i)
        {
            float v = c == 3 ? x[i] : f2.processSingleSampleRaw(f1.processSingleSampleRaw(x[i]));
            if (i % dec == 0) y.push_back(v);
        }
        low.push_back(std::move(y));
    }
    std::vector<const Signal*> ptrs;
    for (auto& s : low) ptrs.push_back(&s);
    writeWav(cwd.getChildFile(argValue(argc, argv, "--out")), ptrs, fs / dec, 32);

    std::printf("latency %d hits %zu\nonsets", D, autoR.hitAt.size());
    for (int h : autoR.hitAt) std::printf(" %d", h);
    std::printf("\n");
    return 0;
}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    for (int i = 1; i < argc; ++i)
        if (juce::String(argv[i]) == "--bench") return bench(argc, argv);

    auto kickArg = argValue(argc, argv, "--kick"), bassArg = argValue(argc, argv, "--bass");
    if (kickArg.isNotEmpty() || bassArg.isNotEmpty())
    {
        auto outArg = argValue(argc, argv, "--out");
        auto cwd = juce::File::getCurrentWorkingDirectory();
        return processStems(cwd.getChildFile(kickArg), cwd.getChildFile(bassArg),
                            outArg.isNotEmpty() ? cwd.getChildFile(outArg) : cwd.getChildFile("autophase_out"));
    }

    std::printf("AutoPhase self-test\n");
    auto only = argValue(argc, argv, "--only");   // e.g. --only duck
    auto want = [&] (const char* name) { return only.isEmpty() || only == name; };
    if (want("lock"))  for (double fs : { 44100.0, 48000.0, 96000.0 }) testLocking(fs);
    if (want("lockduck")) testLockingWithDuck(48000);
    if (want("held"))  testHeldDuringHits(48000);
    if (want("hidden")) testPhaseHiddenInDuck(48000);
    if (want("waves")) testWaves(48000);
    if (want("simple")) for (double fs : { 44100.0, 96000.0 }) testSimple(fs);
    if (want("detect")) for (double fs : { 44100.0, 96000.0 }) testDetect(fs);
    if (want("duck"))  for (double fs : { 44100.0, 96000.0 }) testDuck(fs);
    if (want("space")) testSpace(48000);
    if (want("flat"))  for (double fs : { 44100.0, 96000.0 }) testTransparency(fs);
    if (want("blocks")) testBlockSizes(48000);
    if (want("cpu"))   testCpu(48000);

    auto wavArg = argValue(argc, argv, "--wav");
    if (wavArg.isNotEmpty())
        writeListening(juce::File::getCurrentWorkingDirectory().getChildFile(wavArg));

    std::printf("\n%s (%d failure%s)\n", failures == 0 ? "ALL PASS" : "FAILED", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
