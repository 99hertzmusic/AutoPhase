// Headless test runner for AutoPhase 1.0 (phase only; LEARN free, FIX / AUTO / AMOUNT the upgrade).
//
//   AutoPhaseDiag                          run the self-test (exit 0 = pass); --only <group>
//   AutoPhaseDiag --kick k.wav --bass b.wav [--out dir]
//                                          process your own stems, score each hit, write A/B files
//   AutoPhaseDiag --packbench list.txt     benchmark: lines "bass <path>" / "kick <path>"
#include <JuceHeader.h>
#include "../PluginProcessor.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <new>
#include <random>

// ---------------------------------------------------------------- allocation counter
// Counts every heap allocation made while gCountAllocs is set (the audio-thread test).
static std::atomic<bool> gCountAllocs { false };
static std::atomic<long> gAllocs { 0 };
void* operator new(std::size_t n)
{
    if (gCountAllocs.load(std::memory_order_relaxed)) gAllocs.fetch_add(1);
    if (void* p = std::malloc(n == 0 ? 1 : n)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return operator new(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept
{
    if (gCountAllocs.load(std::memory_order_relaxed)) gAllocs.fetch_add(1);
    return std::malloc(n == 0 ? 1 : n);
}
void* operator new[](std::size_t n, const std::nothrow_t& t) noexcept { return operator new(n, t); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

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

double db(double ratio) { return 20.0 * std::log10(juce::jmax(1e-12, ratio)); }

// ---------------------------------------------------------------- test material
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

Signal kickTrack(double fs, int N, const std::vector<int>& hits, const Signal& one)
{
    Signal k((size_t) N, 0.f);
    for (int st : hits)
        for (size_t i = 0; i < one.size() && st + (int) i < N; ++i) k[(size_t) st + i] += one[i];
    return k;
}

std::vector<int> beats(double fs, double bpm, int count, double offsetBeats = 0)
{
    std::vector<int> h;
    for (int b = 0; b < count; ++b) h.push_back((int) ((b + offsetBeats) * 60.0 / bpm * fs));
    return h;
}

Scene synth(double fs, unsigned seed, float kickEndHz, std::vector<float> notes, float bassGain = 1.3f)
{
    Scene s;
    const double beat = 60.0 / 124.0;
    const int N = (int) (16 * beat * fs);
    s.hits = beats(fs, 124, 16);
    s.kick = kickTrack(fs, N, s.hits, oneKick(fs, kickEndHz));
    s.bass.assign((size_t) N, 0.f);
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

// A long 808: each note pitch-drops into a sustained tone and rings into the next one (no gap).
Signal long808(double fs, int N, double bpm, std::vector<float> notes, double beatsPerNote = 2.0)
{
    Signal y((size_t) N, 0.f);
    const int noteLen = (int) (beatsPerNote * 60.0 / bpm * fs);
    double ph = 0;
    for (int i = 0; i < N; ++i)
    {
        int idx = i / noteLen; double t = (i % noteLen) / fs;
        double f = notes[(size_t) (idx % (int) notes.size())] * (1.0 + 0.6 * std::exp(-t / 0.012));
        ph += 2 * M_PI * f / fs;
        double env = 0.25 + 0.75 * std::exp(-t / 0.6);
        y[(size_t) i] = (float) (0.7 * env * std::tanh(1.3 * std::sin(ph)));
    }
    return y;
}

// ---------------------------------------------------------------- running the plugin
struct Config
{
    bool  autoOn = true;
    float amount = 100.f;
    float forced = kNaN;
    bool  trace = false;
    bool  kickBusOff = false;   // sidechain bus disabled (host passes no kick)
    bool  locked = false;       // no trial / key: FIX, AUTO and AMOUNT are the upgrade
};

Config forcedAt(float angle) { Config c; c.forced = angle; return c; }

struct Render { Signal out, outR; std::vector<float> angle; int latency = 0;
                std::vector<std::pair<float, float>> match; std::vector<int> hitAt;
                int movesMade = 0, movesQuick = 0, movesSlow = 0, movesSkipped = 0; };

void setP(AutoPhaseAudioProcessor& p, const char* id, float v)
{
    auto* prm = p.apvts.getParameter(id);
    prm->setValueNotifyingHost(prm->convertTo0to1(v));
}

Render render(double fs, const Signal& bass, const Signal* kick, int block = 512, Config cfg = {})
{
    AutoPhaseAudioProcessor p;
    if (cfg.locked) p.upgraded.store(false);
    setP(p, "auto", cfg.autoOn ? 1.f : 0.f);
    setP(p, "amount", cfg.amount);
    if (cfg.kickBusOff)
        if (auto* sc = p.getBus(true, 1)) sc->enable(false);
    p.prepareToPlay(fs, block);
    auto& e = p.getEngine();
    e.forcedAngle = cfg.forced;

    Render r;
    if (cfg.trace) { r.angle.reserve(bass.size() + 4096); e.traceAngle = &r.angle; }
    r.latency = p.getLatencySamples();
    const int N = (int) bass.size();
    r.out.resize((size_t) N);
    r.outR.resize((size_t) N);
    const int nch = p.getTotalNumInputChannels();
    juce::AudioBuffer<float> buf(juce::jmax(4, nch), block);
    juce::MidiBuffer midi;
    int shownWaves = 0;
    for (int pos = 0; pos < N; pos += block)
    {
        int n = juce::jmin(block, N - pos);
        buf.setSize(nch, n, false, false, true);
        for (int c = 0; c < 2; ++c) buf.copyFrom(c, 0, bass.data() + pos, n);
        for (int c = 2; c < nch; ++c)
            if (kick) buf.copyFrom(c, 0, kick->data() + pos, n); else buf.clear(c, 0, n);
        p.processBlock(buf, midi);
        std::memcpy(r.out.data() + pos, buf.getReadPointer(0), sizeof(float) * (size_t) n);
        std::memcpy(r.outR.data() + pos, buf.getReadPointer(1), sizeof(float) * (size_t) n);
        if ((int) r.hitAt.size() < e.uiHitCount.load()) r.hitAt.push_back(pos + n - r.latency);
        if (int v = e.wvVersion.load(); v != shownWaves)
            { shownWaves = v; r.match.push_back({ e.wvMatchBefore.load(), e.wvMatchAfter.load() }); }
    }
    r.movesMade = e.movesMade; r.movesQuick = e.movesQuick; r.movesSlow = e.movesSlow; r.movesSkipped = e.movesSkipped;
    e.traceAngle = nullptr;
    return r;
}

Signal delayed(const Signal& x, int d)
{
    Signal y(x.size(), 0.f);
    for (size_t i = (size_t) d; i < x.size(); ++i) y[i] = x[i - (size_t) d];
    return y;
}
Signal unDelay(const Signal& x, int d) { Signal y(x.begin() + juce::jmin(d, (int) x.size()), x.end()); y.resize(x.size(), 0.f); return y; }
Signal mix(const Signal& a, const Signal& b) { Signal y(a.size()); for (size_t i = 0; i < a.size(); ++i) y[i] = a[i] + b[i]; return y; }

// 4th-order Butterworth filters in double precision (float biquads at 25 Hz / 96 kHz are noisy)
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    Biquad(double fs, double hz, double q, bool high)
    {
        const double w = 2 * M_PI * hz / fs, c = std::cos(w), al = std::sin(w) / (2 * q), a0 = 1 + al;
        if (high) { b0 = (1 + c) / 2; b1 = -(1 + c); b2 = (1 + c) / 2; }
        else      { b0 = (1 - c) / 2; b1 = 1 - c;    b2 = (1 - c) / 2; }
        b0 /= a0; b1 /= a0; b2 /= a0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
    }
    double process(double x) { double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};
Signal butter4(double fs, const Signal& x, double hz, bool high)
{
    Biquad f1(fs, hz, 0.5411961, high), f2(fs, hz, 1.3065630, high);
    Signal y(x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = (float) f2.process(f1.process(x[i]));
    return y;
}
Signal lowPass(double fs, const Signal& x, double hz = 150.0) { return butter4(fs, x, hz, false); }
Signal highPass(double fs, const Signal& x, double hz) { return butter4(fs, x, hz, true); }

double energy(const Signal& x, int start, int len)
{
    double e = 0;
    for (int i = juce::jmax(0, start); i < juce::jmin((int) x.size(), start + len); ++i) e += (double) x[(size_t) i] * x[(size_t) i];
    return e;
}
double rms(const Signal& x, int start, int len) { return std::sqrt(energy(x, start, len) / juce::jmax(1, len)); }

// ---------------------------------------------------------------- per-hit scoring
// The plugin's output at a fixed angle t is exactly cos(t) * out(0) + sin(t) * out(90), so two
// forced renders give every angle. For each hit: low-end energy of kick + bass over 250 ms, as dB
// below the best angle that hit could have had. "Best static" = the one angle best for the whole
// clip (what a fixed phase-rotation plugin set perfectly by hand would give).
struct Scores { double dryMean = 0, dryWorst = 0, autoMean = 0, autoWorst = 0, staticMean = 0, staticWorst = 0;
                int n = 0, nMatter = 0, within05 = 0; double rmsDiffDb = 0; };

Scores scoreHits(double fs, const Signal& kick, const Signal& bass, const std::vector<int>& onsets,
                 const Render& autoR, const Render& r0, const Render& r90, int lenMs = 250)
{
    const int D = autoR.latency, L = (int) (lenMs * 0.001 * fs), N = (int) bass.size();
    auto kl = lowPass(fs, kick), dl = lowPass(fs, bass);
    auto al = lowPass(fs, unDelay(autoR.out, D)), il = lowPass(fs, unDelay(r0.out, D)), ql = lowPass(fs, unDelay(r90.out, D));

    struct H { double kk, ii, qq, ki, kq, iq, dry, au; };
    std::vector<H> hs;
    for (int on : onsets)
    {
        if (on < 0 || on + L >= N - D) continue;   // the output needs the whole window too
        H h {};
        for (int i = on; i < on + L; ++i)
        {
            double k = kl[(size_t) i], I = il[(size_t) i], Q = ql[(size_t) i], d = dl[(size_t) i], a = al[(size_t) i];
            h.kk += k * k; h.ii += I * I; h.qq += Q * Q; h.ki += k * I; h.kq += k * Q; h.iq += I * Q;
            h.dry += (k + d) * (k + d); h.au += (k + a) * (k + a);
        }
        hs.push_back(h);
    }
    auto eAt = [] (const H& h, double t)
    {
        double c = std::cos(t), s = std::sin(t);
        return h.kk + c * c * h.ii + s * s * h.qq + 2 * c * s * h.iq + 2 * c * h.ki + 2 * s * h.kq;
    };
    constexpr int G = 720;
    double bestStatic = 0, bestSum = -1;
    for (int g = 0; g < G; ++g)
    {
        double t = 2 * M_PI * g / G, sum = 0;
        for (auto& h : hs) sum += 10 * std::log10(juce::jmax(1e-30, eAt(h, t)));
        if (sum > bestSum) { bestSum = sum; bestStatic = t; }
    }
    Scores s;
    s.dryWorst = s.autoWorst = s.staticWorst = 0;
    for (auto& h : hs)
    {
        double best = 0, worst = 1e30;
        for (int g = 0; g < G; ++g) { double e = eAt(h, 2 * M_PI * g / G); best = juce::jmax(best, e); worst = juce::jmin(worst, e); }
        if (best <= 1e-20) continue;
        double dr = 10 * std::log10(juce::jmax(1e-30, h.dry) / best);
        double au = 10 * std::log10(juce::jmax(1e-30, h.au) / best);
        double st = 10 * std::log10(juce::jmax(1e-30, eAt(h, bestStatic)) / best);
        s.dryMean += dr; s.autoMean += au; s.staticMean += st;
        s.dryWorst = juce::jmin(s.dryWorst, dr); s.autoWorst = juce::jmin(s.autoWorst, au); s.staticWorst = juce::jmin(s.staticWorst, st);
        ++s.n;
        if (10 * std::log10(best / juce::jmax(1e-30, worst)) > 1.0) { ++s.nMatter; if (au > -0.5) ++s.within05; }
    }
    if (s.n > 0) { s.dryMean /= s.n; s.autoMean /= s.n; s.staticMean /= s.n; }
    s.rmsDiffDb = db(rms(autoR.out, D, N - D) / juce::jmax(1e-12, rms(bass, 0, N - D)));
    return s;
}

Scores scoreScene(double fs, const Scene& sc, Config cfg = {})
{
    auto a = render(fs, sc.bass, &sc.kick, 512, cfg);
    auto r0 = render(fs, sc.bass, &sc.kick, 512, forcedAt(0.f)), r90 = render(fs, sc.bass, &sc.kick, 512, forcedAt(kPi / 2));
    const std::vector<int>& on = sc.hits;
    return scoreHits(fs, sc.kick, sc.bass, on, a, r0, r90);
}

// ---------------------------------------------------------------- LEARN
struct Learned { Engine::LearnResult r; bool untouched = true; bool done = false; };

// Press LEARN at the start and play the clip; checks the audio stays bit-exact the whole time.
Learned learnOn(double fs, const Signal& bass, const Signal& kick, int block = 512, bool locked = false)
{
    AutoPhaseAudioProcessor p;
    if (locked) p.upgraded.store(false);
    p.prepareToPlay(fs, block);
    p.startLearn();
    const int D = p.getLatencySamples(), N = (int) bass.size();
    juce::AudioBuffer<float> buf(4, block);
    juce::MidiBuffer midi;
    Learned L;
    for (int pos = 0; pos < N; pos += block)
    {
        int n = juce::jmin(block, N - pos);
        buf.setSize(4, n, false, false, true);
        for (int c = 0; c < 2; ++c) buf.copyFrom(c, 0, bass.data() + pos, n);
        for (int c = 2; c < 4; ++c) buf.copyFrom(c, 0, kick.data() + pos, n);
        p.processBlock(buf, midi);
        for (int i = 0; i < n; ++i)
        {
            const int src = pos + i - D;
            const float want = src >= 0 ? bass[(size_t) src] : 0.f;
            if (buf.getSample(0, i) != want || buf.getSample(1, i) != want) L.untouched = false;
        }
    }
    L.done = p.getEngine().learnState.load() == Engine::learnDone;
    L.r = p.getEngine().getLearnResult();
    return L;
}

// Offline answer for the same 8 hits: low-end loss vs the best angle over the same 150 ms window.
double offlineLoss(double fs, const Signal& bass, const Signal& kick, const std::vector<int>& hits)
{
    std::vector<int> first(hits.begin(), hits.begin() + juce::jmin((int) hits.size(), Engine::kLearnHits));
    auto a = render(fs, bass, &kick, 512, forcedAt(0.f));   // stand-in for AUTO (only dry is used)
    auto r0 = a, r90 = render(fs, bass, &kick, 512, forcedAt(kPi / 2));
    return scoreHits(fs, kick, bass, first, a, r0, r90, 150).dryMean;
}

juce::String verdictOf(float loss) { return loss > -0.5f ? "ALREADY LINED UP" : loss > -1.5f ? "SOME LOSS" : "BIG LOSS"; }

void testLearn(double fs)
{
    std::printf("\nLEARN (%.0f Hz): where the bass already is, audio untouched\n", fs);
    auto sc = synth(fs, 2, 55.f, { 55.f, 65.41f, 41.2f, 49.f });
    sc.bass.resize(sc.bass.size() + (size_t) fs, 0.f); sc.kick.resize(sc.bass.size(), 0.f);
    // already lined up: AutoPhase's own output used as the input bass; inverted: that, upside down
    auto locked = render(fs, sc.bass, &sc.kick);
    Signal aligned = unDelay(locked.out, locked.latency), inverted = aligned;
    for (auto& v : inverted) v = -v;
    struct Case { const char* name; const Signal* bass; const char* want; };
    for (auto& c : { Case { "as it comes  ", &sc.bass, nullptr }, Case { "lined up     ", &aligned, "ALREADY LINED UP" },
                     Case { "upside down  ", &inverted, "BIG LOSS" } })
    {
        auto L = learnOn(fs, *c.bass, sc.kick);
        const double off = offlineLoss(fs, *c.bass, sc.kick, sc.hits);
        std::printf("  %s | %3.0f%% in phase | losing %5.2f dB (offline %5.2f) | worst %5.2f | %4.0f deg off, +-%3.0f | %s\n",
                    c.name, L.r.score, L.r.lossDb, off, L.r.worstDb, L.r.offsetDeg, L.r.spreadDeg, verdictOf(L.r.lossDb).toRawUTF8());
        check(L.done && L.untouched && std::abs(L.r.lossDb - off) < 0.5 && (c.want == nullptr || verdictOf(L.r.lossDb) == c.want),
              juce::String(c.name).trim() + ": learned 8 hits, audio bit-exact, matches offline within 0.5 dB"
              + (c.want ? juce::String(", says ") + c.want : juce::String()));
    }
    // no kick: never finishes, never touches the audio
    Signal silent(sc.bass.size(), 0.f);
    auto L = learnOn(fs, sc.bass, silent);
    check(! L.done && L.untouched, "no kick: keeps waiting, audio bit-exact");

    // FIX: after-score near 100 %
    AutoPhaseAudioProcessor p; p.prepareToPlay(fs, 512);
    p.startLearn();
    Signal b = sc.bass, k = sc.kick;
    for (int rep = 0; rep < 2; ++rep) { b.insert(b.end(), sc.bass.begin(), sc.bass.end()); k.insert(k.end(), sc.kick.begin(), sc.kick.end()); }
    juce::AudioBuffer<float> buf(4, 512); juce::MidiBuffer midi;
    bool fixed = false;
    for (int pos = 0; pos + 512 <= (int) b.size(); pos += 512)
    {
        if (! fixed && pos >= (int) sc.bass.size()) { p.fix(); fixed = true; }
        for (int c = 0; c < 2; ++c) buf.copyFrom(c, 0, b.data() + pos, 512);
        for (int c = 2; c < 4; ++c) buf.copyFrom(c, 0, k.data() + pos, 512);
        p.processBlock(buf, midi);
    }
    auto& e = p.getEngine();
    std::printf("  FIX: before %.0f%% -> now %.0f%% (%d hits), losing %.2f -> %.2f dB\n",
                e.learnScore.load(), e.afterScore.load(), e.afterCount.load(), e.learnLossDb.load(), e.afterLossDb.load());
    check(e.afterCount.load() == Engine::kLearnHits && e.afterScore.load() > 90.f && e.afterLossDb.load() > -0.25f
          && e.afterScore.load() > e.learnScore.load(),
          "after FIX: score shown next to before, over 90% and losing under 0.25 dB (the 0.25 dB move threshold)");

    // saved with the session
    juce::MemoryBlock mb; p.getStateInformation(mb);
    AutoPhaseAudioProcessor q; q.setStateInformation(mb.getData(), (int) mb.getSize());
    auto r = q.getEngine().getLearnResult();
    check(q.getEngine().learnState.load() == Engine::learnDone && std::abs(r.score - e.learnScore.load()) < 1e-3f
          && std::abs(r.lossDb - e.learnLossDb.load()) < 1e-3f, "learned result saved and restored with the session");
}

// ---------------------------------------------------------------- tests
void testLocking(double fs)
{
    std::printf("\nPhase lock at %.0f Hz, dB below the best angle per hit (0 = perfect). No duck.\n", fs);
    const float A1 = 55.f;
    struct Case { const char* name; float kickEnd; std::vector<float> notes; };
    std::vector<Case> cases = {
        { "moving bass  ", A1,     { A1, A1 * 1.189207f, A1 * 0.749154f, A1 * 0.890899f } },
        { "kick on E2   ", 82.41f, { A1, A1 * 1.189207f, A1 * 0.749154f, A1 * 0.890899f } },
        { "same note    ", A1,     { A1, A1, A1 * 1.0001f, A1 * 1.003f } },
    };
    for (auto& c : cases)
        for (unsigned seed : { 1u, 2u })
        {
            auto st = scoreScene(fs, synth(fs, seed, c.kickEnd, c.notes));
            std::printf("  %s seed %u | dry %6.2f / worst %6.2f | best static %6.2f / %6.2f | AUTO %6.2f / %6.2f | level %+.3f dB\n",
                        c.name, seed, st.dryMean, st.dryWorst, st.staticMean, st.staticWorst, st.autoMean, st.autoWorst, st.rmsDiffDb);
            check(st.autoMean > -0.35 && st.autoWorst > -1.0 && st.autoMean >= st.staticMean - 0.05,
                  juce::String("AUTO within 0.35 dB avg / 1 dB worst of the best per hit, never below best static: ") + c.name);
        }
}

// AMOUNT: 0 = untouched, 50 = part way, 100 = full lock.
void testAmount(double fs)
{
    std::printf("\nAMOUNT\n");
    auto sc = synth(fs, 3, 55.f, { 55.f, 65.41f, 41.2f, 49.f });
    double prev = -1e9;
    for (float amt : { 0.f, 50.f, 100.f })
    {
        Config c; c.amount = amt;
        auto st = scoreScene(fs, sc, c);
        std::printf("  AMOUNT %3.0f%% | avg %6.2f dB below best (dry %6.2f)\n", amt, st.autoMean, st.dryMean);
        check(st.autoMean >= prev - 0.05, "AMOUNT " + juce::String(amt, 0) + "% lines up at least as well as less AMOUNT");
        prev = st.autoMean;
    }
}

// No level change: output RMS = input RMS within 0.1 dB, octave-band tone within 0.2 dB, on real
// bass-like material with the angle moving.
void testLevel(double fs)
{
    std::printf("\nNo level or tone change at %.0f Hz\n", fs);
    const int N = (int) (16 * 60.0 / 124.0 * fs);
    auto hits = beats(fs, 124, 16);
    struct Case { const char* name; Signal bass; };
    std::mt19937 rng(11);
    std::normal_distribution<float> nd(0.f, 1.f);
    Signal reese((size_t) N);
    { double p1 = 0, p2 = 0; for (int i = 0; i < N; ++i) { p1 += 2 * M_PI * 43.0 / fs; p2 += 2 * M_PI * 43.4 / fs;
        double saw1 = 2 * std::fmod(p1 / (2 * M_PI), 1.0) - 1, saw2 = 2 * std::fmod(p2 / (2 * M_PI), 1.0) - 1;
        reese[(size_t) i] = (float) (0.35 * (saw1 + saw2)); } }
    Signal noisy = synth(fs, 4, 55.f, { 55.f, 49.f, 61.7f }).bass;
    for (auto& v : noisy) v += 0.03f * nd(rng);
    std::vector<Case> cases = { { "sustained 43 Hz sine", tone(fs, N, { { 43.0, 0.7 } }) },
                                { "detuned saw reese   ", reese },
                                { "moving bass + noise ", noisy },
                                { "long 808            ", long808(fs, N, 124, { 43.65f, 49.f, 38.9f }) } };
    auto kick = kickTrack(fs, N, hits, oneKick(fs, 50.f));
    for (auto& c : cases)
    {
        auto r = render(fs, c.bass, &kick);
        auto out = unDelay(r.out, r.latency);
        const int from = (int) (0.3 * fs), len = N - from - r.latency;
        double d = db(rms(out, from, len) / rms(c.bass, from, len));
        double worstBand = 0;
        for (double lo = 31.25; lo < 8000; lo *= 2)
        {
            auto bo = lowPass(fs, highPass(fs, out, lo), lo * 2), bi = lowPass(fs, highPass(fs, c.bass, lo), lo * 2);
            double ei = energy(bi, from, len), eo = energy(bo, from, len), all = energy(c.bass, from, len);
            if (ei > 0.1 * all) worstBand = juce::jmax(worstBand, std::abs(10 * std::log10(eo / ei)));
        }
        std::printf("  %s | level %+.3f dB | worst octave %.3f dB | %d moves\n", c.name, d, worstBand, r.movesMade);
        check(std::abs(d) < 0.1 && worstBand < 0.2, juce::String("level within 0.1 dB, tone within 0.2 dB per octave (octaves holding 10%+ of the energy): ") + c.name);
    }
}

// No clicks or zipper when the angle moves: sustained 40-60 Hz sines and a long 808 under a kick
// every beat, tempo chosen so the best angle jumps every hit. Measures the output's energy above
// 1 kHz (a pure sine has none, so anything there is an artefact of the move) and how much the
// level wobbles (a rotation of a sine should not change its level at all).
void testClicks(double fs)
{
    std::printf("\nNo clicks / zipper when the angle moves (%.0f Hz)\n", fs);
    const double bpm = 124;
    const int N = (int) (32 * 60.0 / bpm * fs);
    auto hits = beats(fs, bpm, 32);
    struct Case { juce::String name; Signal bass; double hfFloorDb; };
    std::vector<Case> cases;
    for (double hz : { 40.0, 47.0, 53.0, 60.0 }) cases.push_back({ juce::String(hz, 0) + " Hz sine     ", tone(fs, N, { { hz, 0.7 } }), -200 });
    cases.push_back({ "long 808 (tanh)", long808(fs, N, bpm, { 43.65f, 49.f, 38.9f, 55.f }), 0 });
    const int win = (int) (0.005 * fs);
    for (auto& c : cases)
    {
        // a kick tuned to the bass, so the best angle changes from hit to hit
        const double kickHz = c.hfFloorDb < -100 ? c.name.getDoubleValue() : 46.0;
        auto kick = kickTrack(fs, N, hits, oneKick(fs, (float) kickHz));
        Config cfg; cfg.trace = true;
        auto r = render(fs, c.bass, &kick, 512, cfg);
        auto out = unDelay(r.out, r.latency);
        // References: the same bass at 12 fixed angles (no moves). A static rotation reshapes
        // transients a little, so a window only counts as a click if it beats every fixed angle.
        std::vector<Signal> hfRefs;
        Signal refOut;
        for (int a = 0; a < 12; ++a)
        {
            auto ref = render(fs, c.bass, &kick, 512, forcedAt(-kPi + 2 * kPi * a / 12));
            auto o = unDelay(ref.out, ref.latency);
            if (a == 0) refOut = o;
            hfRefs.push_back(highPass(fs, o, 1000.0));
        }
        hfRefs.push_back(highPass(fs, c.bass, 1000.0));
        const double bassRms = rms(c.bass, 0, N);
        auto hfOut = highPass(fs, out, 1000.0);
        // worstHf: extra energy vs the bass level; worstRatio: how much louder that 5 ms is than the
        // loudest fixed angle (a click shows as both; a reshaped transient only as a tiny ratio).
        double worstHf = -200, worstAt = 0, worstRatio = 0;
        const int from = (int) (0.05 * fs), to = N - r.latency - win;
        for (int s = from; s < to; s += win / 2)
        {
            double er = 0;
            for (auto& h : hfRefs) er = juce::jmax(er, energy(h, s, win));
            const double eo = energy(hfOut, s, win);
            double extra = juce::jmax(0.0, eo - er);
            double v = 10 * std::log10(juce::jmax(1e-30, extra / win) / (bassRms * bassRms));
            if (v > -90) worstRatio = juce::jmax(worstRatio, 10 * std::log10(eo / juce::jmax(1e-30, er)));
            if (v > worstHf) { worstHf = v; worstAt = s / fs; }
        }
        // Level wobble (sines): the sine's own envelope (demodulated at its frequency, 25 Hz
        // smoothing, so a glide's few-Hz offset still passes), output vs input.
        double wobble = 0, wobbleAt = 0;
        if (c.hfFloorDb < -100)
        {
            const double hz = c.name.getDoubleValue();
            auto envelope = [&] (const Signal& x)
            {
                Signal re(x.size()), im(x.size());
                for (size_t i = 0; i < x.size(); ++i)
                    { double w = 2 * M_PI * hz * i / fs; re[i] = (float) (x[i] * std::cos(w)); im[i] = (float) (-x[i] * std::sin(w)); }
                re = lowPass(fs, re, 25.0); im = lowPass(fs, im, 25.0);
                Signal env(x.size());
                for (size_t i = 0; i < x.size(); ++i) env[i] = 2.f * std::sqrt(re[i] * re[i] + im[i] * im[i]);
                return env;
            };
            auto eo = envelope(out), ei = envelope(c.bass);
            for (int s = (int) (0.4 * fs); s < to; ++s)
            {
                double w = std::abs(db(eo[(size_t) s] / juce::jmax(1e-9f, ei[(size_t) s])));
                if (w > wobble) { wobble = w; wobbleAt = s / fs; }
            }
        }
        // fastest the angle moved (= momentary pitch offset)
        double maxHz = 0, maxHzLoud = 0;
        for (size_t i = 1; i < r.angle.size(); ++i)
        {
            float a = r.angle[i], b = r.angle[i - 1];
            if (std::isnan(a) || std::isnan(b)) continue;
            double da = std::remainder((double) a - b, 2 * M_PI) * fs / (2 * M_PI);
            maxHz = juce::jmax(maxHz, std::abs(da));
        }
        juce::ignoreUnused(maxHzLoud);
        std::printf("  %s | moves %2d (quiet-spot %2d, slow %2d, skipped %2d) | extra HF %7.1f dB (at %.3f s, %+.2f dB vs fixed angles) | level wobble %.3f dB (at %.3f s) | max pitch offset %.1f Hz\n",
                    c.name.toRawUTF8(), r.movesMade, r.movesQuick, r.movesSlow, r.movesSkipped, worstHf, worstAt, worstRatio, wobble, wobbleAt, maxHz);
        const bool sine = c.hfFloorDb < -100;
        check(r.movesMade >= 4 && (worstHf < -70.0 || worstRatio < 1.0) && (! sine || wobble < 0.25),
              c.name.trim() + ": angle moved " + juce::String(r.movesMade) + "x, no click (HF < -70 dB or < 1 dB over a fixed angle)"
              + (sine ? ", level steady (< 0.25 dB)" : ""));
    }
}

// NO KICK: the bass comes out bit-for-bit as it went in (delayed by the latency only).
void testPassthrough(double fs)
{
    std::printf("\nNO KICK / AUTO off / AMOUNT 0 = untouched (bit-exact) at %.0f Hz\n", fs);
    const int N = (int) (6 * fs);
    std::mt19937 rng(3);
    std::normal_distribution<float> nd(0.f, 0.2f);
    Signal bass = synth(fs, 9, 55.f, { 55.f, 61.7f, 41.2f }).bass;
    bass.resize((size_t) N, 0.f);
    for (auto& v : bass) v = 0.5f * v + nd(rng);
    Signal silent((size_t) N, 0.f);
    auto sc = synth(fs, 9, 55.f, { 55.f });
    Signal kick = sc.kick; kick.resize((size_t) N, 0.f);
    auto exact = [&] (const Render& r, int from, int to)
    {
        for (int i = juce::jmax(from, 0); i < to; ++i)
        {
            float want = i - r.latency >= 0 ? bass[(size_t) (i - r.latency)] : 0.f;
            if (r.out[(size_t) i] != want || r.outR[(size_t) i] != want) return false;
        }
        return true;
    };
    Config busOff; busOff.kickBusOff = true;
    check(exact(render(fs, bass, nullptr, 512, busOff), 0, N), "sidechain bus off: bit-exact");
    check(exact(render(fs, bass, &silent), 0, N), "sidechain connected but silent: bit-exact");
    Config off; off.autoOn = false;
    check(exact(render(fs, bass, &kick, 512, off), 0, N), "kick in, AUTO off: bit-exact");
    Config zero; zero.amount = 0.f;
    check(exact(render(fs, bass, &kick, 512, zero), 0, N), "kick in, AMOUNT 0: bit-exact");

    // The kick stops (8 s of kicks then nothing): after the NO KICK time the bass is untouched again.
    const int M = (int) (14 * fs);
    Signal b2 = tone(fs, M, { { 50.0, 0.5 }, { 100.0, 0.1 } });
    auto hits = beats(fs, 124, 16);
    Signal k2 = kickTrack(fs, M, hits, oneKick(fs, 50.f));
    auto r = render(fs, b2, &k2);
    const int lastHit = hits.back() + (int) (0.35 * fs);
    const int backAt = lastHit + (int) ((Engine::kNoKickSeconds + 0.25) * fs) + r.latency;
    bool ok = true;
    for (int i = backAt; i < M; ++i) if (r.out[(size_t) i] != b2[(size_t) (i - r.latency)]) { ok = false; break; }
    check(ok, "kick stops: bass is bit-exact again " + juce::String(Engine::kNoKickSeconds + 0.25, 2) + " s after the last kick");
}

// Latency: what the host is told = where the bass actually comes out.
void testLatency(double fs)
{
    std::printf("\nLatency at %.0f Hz\n", fs);
    const int N = (int) (2 * fs);
    Signal imp((size_t) N, 0.f); imp[0] = 1.f;
    auto r = render(fs, imp, nullptr);
    int peakAt = (int) (std::max_element(r.out.begin(), r.out.end(), [] (float a, float b) { return std::abs(a) < std::abs(b); }) - r.out.begin());
    AutoPhaseAudioProcessor p; p.prepareToPlay(fs, 512);
    check(peakAt == r.latency && r.out[(size_t) peakAt] == 1.f && p.getLatencySamples() == r.latency
          && r.latency == p.getEngine().getLatencySamples(),
          "reported " + juce::String(r.latency) + " samples (" + juce::String(1000.0 * r.latency / fs, 1) + " ms) = measured");

    // With the lock on, the kick-aligned bass lines up at the same latency: the rotated impulse's
    // energy centre is at the reported latency (allpass group delay aside, 20 Hz-20 kHz).
    auto rf = render(fs, imp, nullptr, 512, forcedAt(1.1f));
    double e = 0;
    for (int i = 0; i < r.latency; ++i) e += (double) rf.out[(size_t) i] * rf.out[(size_t) i];
    check(e < 1e-12, "rotated output never comes out before the reported latency");
}

std::pair<float, float> responseRange(const Signal& y, int latency, double fs, double loHz, double hiHz)
{
    const int fftOrder = 17, F = 1 << fftOrder;
    std::vector<float> buf((size_t) F * 2, 0.f);
    for (int i = 0; i < F && latency + i < (int) y.size(); ++i) buf[(size_t) i] = y[(size_t) (latency + i)];
    juce::dsp::FFT fft(fftOrder);
    fft.performFrequencyOnlyForwardTransform(buf.data());
    float lo = 1e9f, hi = 0.f;
    for (int k = (int) (loHz * F / fs); k <= (int) (hiHz * F / fs); ++k)
        { lo = juce::jmin(lo, buf[(size_t) k]); hi = juce::jmax(hi, buf[(size_t) k]); }
    return { lo, hi };
}

void testFlat(double fs)
{
    std::printf("\nTone unchanged at any angle (%.0f Hz)\n", fs);
    const int N = (int) (3 * fs);
    Signal imp((size_t) N, 0.f); imp[0] = 1.f;
    const double top = juce::jmin(18000.0, 0.41 * fs);
    for (float a : { 0.0f, 0.7f, 2.0f, -2.9f, kPi })
    {
        auto r = render(fs, imp, nullptr, 512, forcedAt(a));
        auto [lo, hi] = responseRange(r.out, r.latency, fs, 20.0, top);
        check(db(hi / lo) < 0.05, "rotated " + juce::String(juce::radiansToDegrees(a), 0) + " deg: flat 20 Hz-"
              + juce::String(top / 1000.0, 1) + " kHz (ripple " + juce::String(db(hi / lo), 4) + " dB)");
    }
}

// Zero heap allocations inside processBlock, with kicks, moves, lock in and let go.
void testAllocations(double fs)
{
    std::printf("\nAudio thread allocations\n");
    auto sc = synth(fs, 6, 55.f, { 55.f, 65.41f, 41.2f });
    Signal bass = sc.bass, kick = sc.kick;
    bass.resize(bass.size() + (size_t) (3 * fs), 0.3f);   // kick stops: let go
    kick.resize(bass.size(), 0.f);
    for (int block : { 64, 512, 1024 })
    {
        AutoPhaseAudioProcessor p;
        p.prepareToPlay(fs, block);
        juce::AudioBuffer<float> buf(4, block);
        juce::MidiBuffer midi;
        long allocs = 0;
        const int N = (int) bass.size();
        for (int pos = 0; pos < N; pos += block)
        {
            int n = juce::jmin(block, N - pos);
            buf.setSize(4, n, false, false, true);
            for (int c = 0; c < 2; ++c) buf.copyFrom(c, 0, bass.data() + pos, n);
            for (int c = 2; c < 4; ++c) buf.copyFrom(c, 0, kick.data() + pos, n);
            if (pos == N / 2) setP(p, "amount", 60.f);
            if (pos == N * 3 / 4) setP(p, "auto", 0.f);
            gAllocs = 0; gCountAllocs = true;
            p.processBlock(buf, midi);
            gCountAllocs = false;
            allocs += gAllocs.load();
        }
        check(allocs == 0 && p.getEngine().uiHitCount.load() >= 15,
              "block " + juce::String(block) + ": " + juce::String(allocs) + " allocations in processBlock over "
              + juce::String(p.getEngine().uiHitCount.load()) + " hits");
    }
}

// Licence: LEARN and its verdict are free; FIX / AUTO / AMOUNT need the trial or a key.
// Locked = bit-exact passthrough whatever AUTO and AMOUNT say.
void testLicence(double fs)
{
    std::printf("\nLicence at %.0f Hz: LEARN free, FIX is the upgrade\n", fs);
    auto sc = synth(fs, 2, 55.f, { 55.f, 65.41f, 41.2f, 49.f });
    sc.bass.resize(sc.bass.size() + (size_t) fs, 0.f); sc.kick.resize(sc.bass.size(), 0.f);
    const int N = (int) sc.bass.size();
    auto exact = [&] (const Render& r)
    {
        for (int i = 0; i < N; ++i)
        {
            const float want = i - r.latency >= 0 ? sc.bass[(size_t) (i - r.latency)] : 0.f;
            if (r.out[(size_t) i] != want || r.outR[(size_t) i] != want) return false;
        }
        return true;
    };
    Config lockedCfg; lockedCfg.locked = true;
    auto lockedRun = render(fs, sc.bass, &sc.kick, 512, lockedCfg);
    check(exact(lockedRun), "locked, AUTO on, AMOUNT 100%, kicks in: bit-exact passthrough");
    Config lockedHalf = lockedCfg; lockedHalf.amount = 50.f;
    check(exact(render(fs, sc.bass, &sc.kick, 256, lockedHalf)), "locked, AMOUNT 50%, 256-sample blocks: bit-exact passthrough");
    check(! exact(render(fs, sc.bass, &sc.kick)), "unlocked (trial / key), same input: AUTO turns the bass");

    // LEARN works the same without a licence (same verdict, audio untouched)
    auto free = learnOn(fs, sc.bass, sc.kick, 512, true), paid = learnOn(fs, sc.bass, sc.kick, 512, false);
    check(free.done && free.untouched && free.r.hits == paid.r.hits && std::abs(free.r.lossDb - paid.r.lossDb) < 1e-6f
          && std::abs(free.r.score - paid.r.score) < 1e-6f,
          "locked: LEARN finishes 8 kicks, audio bit-exact, same verdict as unlocked ("
          + juce::String(juce::roundToInt(free.r.score)) + "%, " + juce::String(free.r.lossDb, 2) + " dB)");

    // FIX while locked does nothing; unlocking (trial started / key pasted) lets it run; locking again
    // (trial ran out) returns to bit-exact passthrough.
    AutoPhaseAudioProcessor p; p.upgraded.store(false);
    p.prepareToPlay(fs, 512);
    const int D = p.getLatencySamples();
    p.startLearn();
    juce::AudioBuffer<float> buf(4, 512); juce::MidiBuffer midi;
    auto autoParam = [&p] { return p.apvts.getRawParameterValue("auto")->load(); };
    // Stream the scene, keeping input and output, and compare against the delayed input.
    std::vector<float> inL, outL;
    auto stream = [&] (int reps)
    {
        for (int rep = 0; rep < reps; ++rep)
            for (int pos = 0; pos + 512 <= N; pos += 512)
            {
                for (int c = 0; c < 2; ++c) buf.copyFrom(c, 0, sc.bass.data() + pos, 512);
                for (int c = 2; c < 4; ++c) buf.copyFrom(c, 0, sc.kick.data() + pos, 512);
                inL.insert(inL.end(), sc.bass.data() + pos, sc.bass.data() + pos + 512);
                p.processBlock(buf, midi);
                outL.insert(outL.end(), buf.getReadPointer(0), buf.getReadPointer(0) + 512);
            }
    };
    auto untouchedFrom = [&] (size_t from)
    {
        for (size_t i = juce::jmax(from, (size_t) D); i < outL.size(); ++i)
            if (outL[i] != inL[i - (size_t) D]) return false;
        return true;
    };
    stream(1);
    const bool learned = p.getEngine().learnState.load() == Engine::learnDone;
    p.fix();
    stream(1);
    check(learned && autoParam() < 0.5f && untouchedFrom(0),
          "locked: LEARN gives its verdict, FIX leaves AUTO off and the bass bit-exact");
    p.upgraded.store(true);   // trial started / key pasted
    p.fix();
    const size_t afterUnlock = outL.size();
    stream(1);
    bool moved = false;
    for (size_t i = afterUnlock; i < outL.size(); ++i) if (outL[i] != inL[i - (size_t) D]) { moved = true; break; }
    check(autoParam() > 0.5f && moved && p.getEngine().afterCount.load() > 0, "unlocked: FIX turns AUTO on and the bass is turned (BEFORE/NOW shown)");
    p.upgraded.store(false);  // trial ran out mid-session
    const size_t afterRelock = outL.size();
    stream(1);
    check(untouchedFrom(afterRelock + (size_t) (0.5 * fs)), "trial ends mid-session: bit-exact passthrough again within 0.5 s");

    // the licence file this plugin reads
    hz::Licence l(aph::licenceProduct);
    check(l.keyFile().getFileName() == "autophase.key" && l.product == "autophase", "licence id 'autophase' (reads autophase.key)");
}

void testState()
{
    std::printf("\nState\n");
    juce::MemoryBlock mb;
    {
        AutoPhaseAudioProcessor p;
        setP(p, "auto", 0.f); setP(p, "amount", 37.f);
        p.getStateInformation(mb);
    }
    AutoPhaseAudioProcessor q;
    q.setStateInformation(mb.getData(), (int) mb.getSize());
    auto v = [] (AutoPhaseAudioProcessor& p, const char* id) { return p.apvts.getParameter(id)->convertFrom0to1(p.apvts.getParameter(id)->getValue()); };
    check(v(q, "auto") < 0.5f && std::abs(v(q, "amount") - 37.f) < 0.05f, "round trip: AUTO off, AMOUNT 37% restored");

    // A 0.3 session: duck, space, curve and manual phase settings.
    auto oldState = [&] (bool phaseOn)
    {
        juce::String xml = "<AutoPhase>"
            "<PARAM id=\"mode\" value=\"1\"/><PARAM id=\"duckDepth\" value=\"80\"/><PARAM id=\"duckTarget\" value=\"1\"/>"
            "<PARAM id=\"phaseOn\" value=\"" + juce::String(phaseOn ? 1 : 0) + "\"/><PARAM id=\"phaseMode\" value=\"1\"/>"
            "<PARAM id=\"phaseAngle\" value=\"90\"/><PARAM id=\"spaceOn\" value=\"1\"/><PARAM id=\"spaceAmount\" value=\"9\"/>"
            "<PARAM id=\"fix\" value=\"100\"/><PARAM id=\"subOnly\" value=\"1\"/>"
            "<Curve points=\"0 0 0.5 1\"/></AutoPhase>";
        juce::MemoryBlock b;
        juce::AudioProcessor::copyXmlToBinary(*juce::parseXML(xml), b);
        return b;
    };
    for (bool on : { true, false })
    {
        AutoPhaseAudioProcessor p;
        auto b = oldState(on);
        p.setStateInformation(b.getData(), (int) b.getSize());
        // and it runs
        p.prepareToPlay(48000, 512);
        juce::AudioBuffer<float> buf(4, 512); buf.clear();
        juce::MidiBuffer midi;
        for (int i = 0; i < 100; ++i) p.processBlock(buf, midi);
        bool silent = buf.getMagnitude(0, 0, 512) == 0.f;
        juce::MemoryBlock again; p.getStateInformation(again);
        auto x = juce::AudioProcessor::getXmlFromBinary(again.getData(), (int) again.getSize());
        bool clean = x != nullptr && x->getChildByAttribute("id", "duckDepth") == nullptr && x->getChildByName("Curve") == nullptr;
        check(v(p, "auto") == (on ? 1.f : 0.f) && std::abs(v(p, "amount") - 100.f) < 0.01f && silent && clean,
              juce::String("0.3 session with duck settings, PHASE ") + (on ? "on" : "off") + " loads: AUTO " + (on ? "on" : "off")
              + ", AMOUNT 100%, old settings dropped, nothing ducked");
    }
    {
        AutoPhaseAudioProcessor p;
        const char junk[] = "not a state";
        p.setStateInformation(junk, (int) sizeof(junk));
        check(v(p, "auto") == 1.f, "garbage state is ignored safely");
    }
}

void testBlockSizes(double fs)
{
    std::printf("\nHost buffer size does not change the result\n");
    auto s = synth(fs, 5, 55.f, { 55.f, 65.4f });
    auto a = render(fs, s.bass, &s.kick, 512), b = render(fs, s.bass, &s.kick, 37), c = render(fs, s.bass, &s.kick, 2048);
    float d1 = 0, d2 = 0;
    for (size_t i = 0; i < a.out.size(); ++i)
        { d1 = juce::jmax(d1, std::abs(a.out[i] - b.out[i])); d2 = juce::jmax(d2, std::abs(a.out[i] - c.out[i])); }
    check(d1 == 0.f && d2 == 0.f, "512 vs 37 vs 2048 samples: max diff " + juce::String(juce::jmax(d1, d2), 9));
}

void testWaves(double fs)
{
    std::printf("\nWave display: match (kick vs bass) before -> after\n");
    auto sc = synth(fs, 1, 55.f, { 55.f, 65.41f, 41.2f, 49.f });
    auto r = render(fs, sc.bass, &sc.kick, 256);
    double mb = 0, ma = 0, worst = 0;
    for (size_t i = 1; i < r.match.size(); ++i) { auto [b, a] = r.match[i]; mb += b; ma += a; worst = std::min(worst, (double) (a - b)); }
    int n = juce::jmax(1, (int) r.match.size() - 1);
    mb /= n; ma /= n;
    std::printf("  %2d hits | before %+5.0f%%  after %+5.0f%% | worst change %+5.1f%%\n", (int) r.match.size(), 100 * mb, 100 * ma, 100 * worst);
    check((int) r.match.size() >= 15 && worst > -0.04 && ma > mb + 0.1, "every hit shown, after lines up better than before");
}

void testCpu(double fs)
{
    std::printf("\nCPU\n");
    auto s = synth(fs, 1, 55.f, { 55.f, 65.4f });
    Signal bass, kick;
    for (int rep = 0; rep < 8; ++rep)
        { bass.insert(bass.end(), s.bass.begin(), s.bass.end()); kick.insert(kick.end(), s.kick.begin(), s.kick.end()); }
    auto t0 = std::chrono::steady_clock::now();
    render(fs, bass, &kick, 256);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double audio = bass.size() / fs;
    std::printf("  %.1f s of stereo audio in %.3f s = %.0fx realtime (%.2f%% of one core, run at background priority)\n", audio, secs, audio / secs, 100 * secs / audio);
    check(secs / audio < 0.03, "uses under 3% of one core");
}

void testDetect(double fs)
{
    std::printf("\nKick detection\n");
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
        auto r = render(fs, bass, &kick, 64);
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
    score(track(128, { { 0, 1.f }, { 1, ghost }, { 2, 1.f }, { 2.75, ghost } }, 4, plain, hits), hits, "ghost kicks 10 dB quieter");
}
// ---------------------------------------------------------------- WAV I/O
bool readWav(const juce::File& f, Signal& mono, double& fs, juce::AudioBuffer<float>& full)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(fm.createReaderFor(f));
    if (! r) return false;
    fs = r->sampleRate;
    const int chans = (int) r->numChannels;
    full.setSize(chans, (int) r->lengthInSamples);
    r->read(&full, 0, (int) r->lengthInSamples, 0, true, true);
    mono.assign((size_t) full.getNumSamples(), 0.f);
    for (int c = 0; c < chans; ++c)
        for (int i = 0; i < full.getNumSamples(); ++i) mono[(size_t) i] += full.getSample(c, i) / (float) chans;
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

Signal resample(const Signal& x, double from, double to)
{
    if (from == to) return x;
    Signal y((size_t) (x.size() * to / from));
    for (size_t i = 0; i < y.size(); ++i)
    {
        double p = i * from / to; size_t a = (size_t) p; double f = p - a;
        float v0 = a < x.size() ? x[a] : 0.f, v1 = a + 1 < x.size() ? x[a + 1] : 0.f;
        y[i] = (float) (v0 + f * (v1 - v0));
    }
    return y;
}

// ---------------------------------------------------------------- your own stems
int processStems(const juce::File& kickFile, const juce::File& bassFile, const juce::File& outDir)
{
    Signal kick, bassMono; double fsK = 0, fsB = 0;
    juce::AudioBuffer<float> kickFull, bassFull;
    if (! readWav(kickFile, kick, fsK, kickFull) || ! readWav(bassFile, bassMono, fsB, bassFull))
        { std::printf("Could not read the kick or bass file.\n"); return 1; }
    if (fsK != fsB) { std::printf("Kick and bass must share a sample rate (%.0f vs %.0f).\n", fsK, fsB); return 1; }
    const double fs = fsB;
    const size_t N = juce::jmax(kick.size(), bassMono.size());
    kick.resize(N, 0.f); bassMono.resize(N, 0.f);
    auto chan = [&] (juce::AudioBuffer<float>& b, int c) { Signal s((size_t) N, 0.f);
        for (int i = 0; i < juce::jmin((int) N, b.getNumSamples()); ++i) s[(size_t) i] = b.getSample(juce::jmin(c, b.getNumChannels() - 1), i); return s; };
    Signal bL = chan(bassFull, 0), bR = chan(bassFull, 1), kL = chan(kickFull, 0), kR = chan(kickFull, 1);

    // 1) the plugin at its defaults on the stereo bass (kick on the sidechain)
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
            if (pos + i < (int) N)
            {
                size_t s = (size_t) (pos + i);
                io.setSample(0, i, bL[s]); io.setSample(1, i, bR[s]); io.setSample(2, i, kL[s]); io.setSample(3, i, kR[s]);
            }
        p.processBlock(io, midi);
        std::memcpy(outL.data() + pos, io.getReadPointer(0), sizeof(float) * (size_t) n);
        std::memcpy(outR.data() + pos, io.getReadPointer(1), sizeof(float) * (size_t) n);
    }
    Signal oL(outL.begin() + D, outL.end()), oR(outR.begin() + D, outR.end());
    auto& e = p.getEngine();
    std::printf("Engine: %d hits, %d angle moves (%d in a quiet spot, %d slow glides), %d kept the held angle\n",
                e.uiHitCount.load(), e.movesMade, e.movesQuick, e.movesSlow, e.movesSkipped);

    // 2) level: bass alone in vs out; the mixes level-matched for a fair A/B
    auto stereoRms = [&] (const Signal& l, const Signal& r) { return std::sqrt(0.5 * (energy(l, 0, (int) N) + energy(r, 0, (int) N)) / (double) N); };
    const double bassDiff = db(stereoRms(oL, oR) / stereoRms(bL, bR));
    Signal aL = mix(kL, bL), aR = mix(kR, bR), xL = mix(kL, oL), xR = mix(kR, oR);
    const double mixDiff = db(stereoRms(xL, xR) / stereoRms(aL, aR));
    const float g = (float) std::pow(10.0, -mixDiff / 20.0);
    for (auto* s : { &xL, &xR }) for (auto& v : *s) v *= g;
    std::printf("Bass alone: output level %+.3f dB vs input (nothing turned down)\n", bassDiff);
    std::printf("Kick + bass: %+.2f dB louder with AutoPhase (the low end adds up instead of cancelling); B turned down by that for the A/B\n", mixDiff);

    outDir.createDirectory();
    writeWav(outDir.getChildFile("A - kick + bass (dry).wav"), { &aL, &aR }, fs);
    writeWav(outDir.getChildFile("B - kick + bass (AutoPhase, level matched).wav"), { &xL, &xR }, fs);
    writeWav(outDir.getChildFile("bass only - AutoPhase output.wav"), { &oL, &oR }, fs);

    // 3) per-hit score vs the best angle, and vs the best single static angle
    auto autoR = render(fs, bassMono, &kick, 64);
    auto r0 = render(fs, bassMono, &kick, 512, forcedAt(0.f)), r90 = render(fs, bassMono, &kick, 512, forcedAt(kPi / 2));
    auto st = scoreHits(fs, kick, bassMono, autoR.hitAt, autoR, r0, r90);
    std::printf("%d hits scored (%d where the angle matters by > 1 dB). dB below the best angle per hit (0 = perfect):\n", st.n, st.nMatter);
    std::printf("  dry          avg %6.2f  worst %6.2f\n", st.dryMean, st.dryWorst);
    std::printf("  best static  avg %6.2f  worst %6.2f   (one fixed rotation, set perfectly by hand)\n", st.staticMean, st.staticWorst);
    std::printf("  AutoPhase    avg %6.2f  worst %6.2f   (%d/%d within 0.5 dB where it matters)\n", st.autoMean, st.autoWorst, st.within05, st.nMatter);
    {
        auto L = learnOn(fs, bassMono, kick);
        std::vector<int> firstHits(autoR.hitAt.begin(), autoR.hitAt.end());
        const double off = offlineLoss(fs, bassMono, kick, firstHits);
        std::printf("LEARN: %s, %.0f%% in phase, losing %.2f dB (offline %.2f dB on the same 8 hits), worst %.2f, bass %.0f deg off +-%.0f; audio %s\n",
                    L.done ? verdictOf(L.r.lossDb).toRawUTF8() : "did not finish", L.r.score, L.r.lossDb, off, L.r.worstDb,
                    L.r.offsetDeg, L.r.spreadDeg, L.untouched ? "untouched (bit-exact)" : "CHANGED");
    }
    std::printf("Wrote A/B files to %s\n", outDir.getFullPathName().toRawUTF8());
    return 0;
}

// ---------------------------------------------------------------- pack benchmark
// list: "bass <path>" and "kick <path>" lines. Every bass x every kick x 3 patterns (four on the
// floor, 2-step, pushed), plus synthetic sine subs and long 808s. Per hit: AUTO vs the best angle
// and vs the best static angle; level change per combo; extra HF (click check) vs a fixed angle.
int packBench(const juce::File& listFile)
{
    const double fs = 48000.0;
    std::vector<std::pair<juce::String, Signal>> basses, kicks;
    for (auto line : juce::StringArray::fromLines(listFile.loadFileAsString()))
    {
        line = line.trim();
        if (line.isEmpty()) continue;
        auto kind = line.upToFirstOccurrenceOf(" ", false, false), path = line.fromFirstOccurrenceOf(" ", false, false);
        Signal m; double f = 0; juce::AudioBuffer<float> full;
        if (! readWav(juce::File(path), m, f, full)) { std::printf("skip (unreadable): %s\n", path.toRawUTF8()); continue; }
        m = resample(m, f, fs);
        (kind == "kick" ? kicks : basses).push_back({ juce::File(path).getFileNameWithoutExtension(), m });
    }
    // synthetic: sine subs on random in-key lines, long 808s
    std::mt19937 rng(2026);
    const float roots[] = { 41.2f, 43.65f, 46.25f, 49.f, 51.91f, 55.f, 58.27f, 61.74f };
    for (int i = 0; i < 12; ++i)
    {
        const int N = (int) (8 * 4 * 60.0 / 128.0 * fs);
        std::vector<float> notes;
        for (int k = 0; k < 4; ++k) notes.push_back(roots[rng() % 8]);
        Signal y((size_t) N); double ph = 0;
        const int noteLen = (int) ((1.5 + (rng() % 3) * 0.5) * 60.0 / 128.0 * fs);
        for (int s = 0; s < N; ++s) { ph += 2 * M_PI * notes[(size_t) ((s / noteLen) % 4)] / fs; y[(size_t) s] = (float) (0.6 * std::sin(ph)); }
        basses.push_back({ "sine sub " + juce::String(i + 1), y });
    }
    for (int i = 0; i < 6; ++i)
    {
        const int N = (int) (8 * 4 * 60.0 / 140.0 * fs);
        basses.push_back({ "long 808 " + juce::String(i + 1), long808(fs, N, 140, { roots[rng() % 8], roots[rng() % 8], roots[rng() % 8] }, 2.0 + (i % 3)) });
    }

    struct Pattern { const char* name; std::vector<double> beatsInBar; };
    const std::vector<Pattern> patterns = { { "4x4", { 0, 1, 2, 3 } }, { "2-step", { 0, 1.75, 2.5 } }, { "pushed", { 0, 0.75, 2, 2.75 } } };
    const double bpm = 128.0;

    double sumDry = 0, sumAuto = 0, sumStatic = 0, worstAuto = 0, worstStatic = 0, worstDry = 0, worstLevel = 0, worstHf = -200;
    long nHits = 0, nMatter = 0, nWithin = 0, nMoves = 0, nQuick = 0, nSlow = 0, nSkip = 0, autoBeatsStatic = 0, combos = 0;
    juce::String worstLevelName, worstHfName, worstAutoName;
    double worstClickRatio = 0;
    double learnMaxDiff = 0, learnSumDiff = 0; long learnN = 0, learnSameVerdict = 0, learnTouched = 0, learnUnfinished = 0;
    for (auto& [bn, bassIn] : basses)
        for (auto& [kn, one] : kicks)
            for (auto& pat : patterns)
            {
                Signal bass = bassIn;
                const int N = (int) juce::jmin(bass.size(), (size_t) (16 * 60.0 / bpm * fs * 4));
                bass.resize((size_t) N);
                if (rms(bass, 0, N) < 1e-4) continue;
                std::vector<int> hits;
                for (int bar = 0; ; ++bar)
                {
                    bool more = false;
                    for (double b : pat.beatsInBar)
                    {
                        int at = (int) ((bar * 4 + b) * 60.0 / bpm * fs);
                        if (at < N - (int) (0.3 * fs)) { hits.push_back(at); more = true; }
                    }
                    if (! more) break;
                }
                // choke each kick at the next one
                Signal kick((size_t) N, 0.f);
                for (size_t h = 0; h < hits.size(); ++h)
                {
                    int end = h + 1 < hits.size() ? hits[h + 1] : N;
                    for (int i = 0; i < end - hits[h] && i < (int) one.size(); ++i) kick[(size_t) (hits[h] + i)] = one[(size_t) i];
                }
                Config tc; tc.trace = false;
                auto a = render(fs, bass, &kick, 512, tc);
                auto r0 = render(fs, bass, &kick, 512, forcedAt(0.f)), r90 = render(fs, bass, &kick, 512, forcedAt(kPi / 2));
                auto st = scoreHits(fs, kick, bass, hits, a, r0, r90);
                ++combos;
                sumDry += st.dryMean * st.n; sumAuto += st.autoMean * st.n; sumStatic += st.staticMean * st.n; nHits += st.n;
                nMatter += st.nMatter; nWithin += st.within05;
                if (st.autoMean >= st.staticMean - 0.01) ++autoBeatsStatic;
                worstDry = juce::jmin(worstDry, st.dryWorst); worstStatic = juce::jmin(worstStatic, st.staticWorst);
                juce::String name = bn + " / " + kn + " / " + pat.name;
                if (st.autoWorst < worstAuto) { worstAuto = st.autoWorst; worstAutoName = name; }
                if (std::abs(st.rmsDiffDb) > std::abs(worstLevel)) { worstLevel = st.rmsDiffDb; worstLevelName = name; }
                nMoves += a.movesMade; nQuick += a.movesQuick; nSlow += a.movesSlow; nSkip += a.movesSkipped;

                // LEARN vs the offline answer on a sample of pairs (as is, and the bass upside down)
                if (std::strcmp(pat.name, "4x4") == 0 && combos % 5 == 1)
                {
                    for (int flip = 0; flip < 2; ++flip)
                    {
                        Signal b2 = bass;
                        if (flip) for (auto& v : b2) v = -v;
                        auto L = learnOn(fs, b2, kick);
                        if (! L.done) { ++learnUnfinished; continue; }
                        const double off = offlineLoss(fs, b2, kick, hits);
                        learnMaxDiff = juce::jmax(learnMaxDiff, std::abs(L.r.lossDb - off));
                        learnSumDiff += std::abs(L.r.lossDb - off); ++learnN;
                        if (verdictOf(L.r.lossDb) == verdictOf((float) off)) ++learnSameVerdict;
                        if (! L.untouched) ++learnTouched;
                    }
                }

                // click check: extra energy above 2 kHz in any 5 ms vs the same bass at a fixed angle
                // (the louder of angle 0 / 90 / dry, so the rotation's own reshaping doesn't count)
                const int D = a.latency, win = (int) (0.005 * fs);
                auto hA = highPass(fs, unDelay(a.out, D), 2000.0), h0 = highPass(fs, unDelay(r0.out, D), 2000.0),
                     h9 = highPass(fs, unDelay(r90.out, D), 2000.0), hd = highPass(fs, bass, 2000.0);
                const double br = rms(bass, 0, N);
                // The loudest any fixed angle can be in a window, exactly: E(t) = a + b cos2t + c sin2t
                // from the angle-0 and angle-90 outputs and their cross energy.
                for (int s = win; s < N - D - win; s += win / 2)
                {
                    double eI = 0, eQ = 0, eIQ = 0, eA = 0;
                    for (int i = s; i < s + win; ++i)
                    {
                        const double I = h0[(size_t) i], Q = h9[(size_t) i], A = hA[(size_t) i];
                        eI += I * I; eQ += Q * Q; eIQ += I * Q; eA += A * A;
                    }
                    const double aa = 0.5 * (eI + eQ), bb = 0.5 * (eI - eQ);
                    const double eMax = juce::jmax(aa + std::sqrt(bb * bb + eIQ * eIQ), energy(hd, s, win));
                    double v = 10 * std::log10(juce::jmax(1e-30, (eA - eMax) / win) / (br * br));
                    if (v > -60.0) worstClickRatio = juce::jmax(worstClickRatio, 10 * std::log10(eA / juce::jmax(1e-30, eMax)));
                    if (v > worstHf) { worstHf = v; worstHfName = name; }
                }
            }
        std::printf("\nPACK BENCHMARK: %zu basses x %zu kicks x %zu patterns = %ld combos, %ld hits (no duck)\n",
                    basses.size(), kicks.size(), patterns.size(), combos, nHits);
    std::printf("dB below the best angle per hit (0 = perfect):\n");
    std::printf("  dry          avg %6.2f  worst %6.2f\n", sumDry / juce::jmax(1L, nHits), worstDry);
    std::printf("  best static  avg %6.2f  worst %6.2f   (one fixed rotation per combo, set perfectly)\n", sumStatic / juce::jmax(1L, nHits), worstStatic);
    std::printf("  AutoPhase    avg %6.2f  worst %6.2f   (%s)\n", sumAuto / juce::jmax(1L, nHits), worstAuto, worstAutoName.toRawUTF8());
    std::printf("  where the angle matters (> 1 dB): %ld hits, %.1f%% within 0.5 dB of best\n", nMatter, 100.0 * nWithin / juce::jmax(1L, nMatter));
    std::printf("  AutoPhase >= best static on %ld/%ld combos\n", autoBeatsStatic, combos);
    std::printf("Moves: %ld (%ld quiet spot, %ld slow glide), %ld hits kept the held angle\n", nMoves, nQuick, nSlow, nSkip);
    std::printf("Level: worst bass in vs out %+.3f dB (%s)\n", worstLevel, worstLevelName.toRawUTF8());
    std::printf("LEARN vs offline on %ld pairs (as is + upside down): loss differs by %.2f dB avg, %.2f dB worst; same verdict on %ld; audio changed on %ld; unfinished %ld\n",
                learnN, learnSumDiff / juce::jmax(1L, learnN), learnMaxDiff, learnSameVerdict, learnTouched, learnUnfinished);
    std::printf("Clicks: worst extra energy above 2 kHz in any 5 ms vs the loudest fixed angle: %.1f dB below the bass (%s)\n", worstHf, worstHfName.toRawUTF8());
    std::printf("        where that extra is within 60 dB of the bass, it is at most %+.2f dB over the loudest fixed angle\n", worstClickRatio);
    return 0;
}
}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    if (auto list = argValue(argc, argv, "--packbench"); list.isNotEmpty())
        return packBench(juce::File::getCurrentWorkingDirectory().getChildFile(list));

    auto kickArg = argValue(argc, argv, "--kick"), bassArg = argValue(argc, argv, "--bass");
    if (kickArg.isNotEmpty() || bassArg.isNotEmpty())
    {
        auto outArg = argValue(argc, argv, "--out");
        auto cwd = juce::File::getCurrentWorkingDirectory();
        return processStems(cwd.getChildFile(kickArg), cwd.getChildFile(bassArg),
                            outArg.isNotEmpty() ? cwd.getChildFile(outArg) : cwd.getChildFile("autophase_out"));
    }

    if (argValue(argc, argv, "--only") == "mykey")   // Sam's Mac: does the saved key unlock AutoPhase? (never prints the key)
    {
        auto info = hz::Licence(aph::licenceProduct).check();
        const char* k[] = { "none", "trial", "pro", "trialExpired", "invalid", "saveFailed", "needsActivation" };
        std::printf("autophase licence on this Mac: %s, product %s, unlocked %s\n", k[(int) info.kind],
                    info.product.toRawUTF8(), info.unlocked() ? "yes" : "no");
        return info.unlocked() ? 0 : 1;
    }
    std::printf("AutoPhase 1.0 self-test (phase only; LEARN free, FIX the upgrade)\n");
    auto only = argValue(argc, argv, "--only");
    auto want = [&] (const char* name) { return only.isEmpty() || only == name; };
    if (want("lock"))    for (double fs : { 44100.0, 48000.0, 96000.0 }) testLocking(fs);
    if (want("amount"))  testAmount(48000);
    if (want("level"))   for (double fs : { 44100.0, 96000.0 }) testLevel(fs);
    if (want("clicks"))  for (double fs : { 44100.0, 96000.0 }) testClicks(fs);
    if (want("pass"))    for (double fs : { 44100.0, 48000.0 }) testPassthrough(fs);
    if (want("latency")) for (double fs : { 44100.0, 48000.0, 96000.0 }) testLatency(fs);
    if (want("flat"))    for (double fs : { 44100.0, 96000.0 }) testFlat(fs);
    if (want("alloc"))   testAllocations(48000);
    if (want("state"))   testState();
    if (want("licence")) for (double fs : { 44100.0, 48000.0 }) testLicence(fs);
    if (want("blocks"))  testBlockSizes(48000);
    if (want("waves"))   testWaves(48000);
    if (want("detect"))  for (double fs : { 44100.0, 96000.0 }) testDetect(fs);
    if (want("learn"))   for (double fs : { 44100.0, 96000.0 }) testLearn(fs);
    if (want("cpu"))     testCpu(48000);

    std::printf("\n%s (%d failure%s)\n", failures == 0 ? "ALL PASS" : "FAILED", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
