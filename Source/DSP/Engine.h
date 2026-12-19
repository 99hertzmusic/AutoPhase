#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <limits>
#include <vector>
#include "DuckCurve.h"

// AutoPhase engine: goes on the bass, kick in the sidechain. Every kick is found in a lookahead,
// then three things happen to the bass around it:
//
//  DUCK   the drawn curve restarts on every kick (bass silent on the kick's first sample, after a
//         short CLICK fade), over the whole bass, just its sub, or a band. Or (autoDuck, the
//         Simple page) the duck follows the kick itself: held down until the kick's low end has
//         peaked, then the bass comes back as the kick fades, so there's no gap and no overlap.
//  PHASE  the bass is phase-rotated (level and tone untouched) to the angle that makes it add up
//         with the kick wherever the duck lets it through. AUTO moves the angle only while the duck
//         has the bass silent, so the move can't be heard; with no duck it glides in just before
//         the hit. The angle is then held for the whole hit (moving it during a hit pitch-bends).
//  SPACE  up to three narrow cuts where the kick and the bass overlap, ridden by the kick's own
//         envelope so they only cut while the kick plays.
//
// Rotation: two allpass chains 90 degrees apart (15 Hz to 18-20 kHz, < 0.2 deg error), output
// cos(t) * I + sin(t) * Q. The whole bass is rotated: rotating only a low band leaves the bands out
// of phase at the crossover and notches it (fully, at 180 deg).
//
// Design notes + the original Python model: analysis/. Tests: Source/Diagnostic/DiagMain.cpp.
class Engine
{
public:
    static constexpr double kMaxWindowMs = 200.0;
    static constexpr double kGlideMs     = 40.0;
    static constexpr double kMaxClickMs  = 10.0;
    static constexpr int kTimelineBins = 512;
    static constexpr int kScopePoints  = 512;
    static constexpr int kMaxBells     = 3;
    static constexpr int kEnvPoints    = (int) kMaxWindowMs + 1;   // auto duck: 1 ms steps
    static constexpr int kWavePoints   = 512;

    enum class DuckTarget { full = 0, sub, band };

    struct Settings
    {
        bool  phaseOn = true, phaseAuto = true;
        float manualAngle = 0.0f;              // radians, MANUAL mode
        float focusHz = 150.0f, windowMs = 150.0f, sensitivityDb = -24.0f;
        float duckDepth = 1.0f, clickMs = 2.0f, cycleSeconds = 0.5f;
        DuckTarget target = DuckTarget::sub;
        float splitHz = 90.0f, bandLoHz = 20.0f, bandHiHz = 200.0f;
        bool  spaceOn = true;
        float spaceDb = 6.0f;
        bool  autoDuck = false;            // duck follows the kick instead of the drawn curve
    };

    void prepare(double sampleRate, int numChannels);
    void reset();
    void setSettings(const Settings&);   // once per block

    // bass: main bus (processed in place, 1-2 ch). kick: sidechain mono mix, or nullptr if absent.
    void process(juce::AudioBuffer<float>& bass, const float* kick, int numSamples);

    int getLatencySamples() const { return latency; }

    CurveLUT curve;   // the editor publishes the drawn shape here

    // Diagnostics only: hold the rotation at a fixed angle (NaN = normal),
    // and optionally record the per-sample angle and duck gain.
    float forcedAngle = std::numeric_limits<float>::quiet_NaN();
    std::vector<float>* traceAngle = nullptr;
    std::vector<float>* traceGain  = nullptr;

    // ---- UI readouts (audio thread writes, UI reads) ----
    std::atomic<float> uiAngle     { 0.0f };   // rotation the output is hearing right now, radians
    std::atomic<float> uiTarget    { 0.0f };   // angle chosen for the most recent hit
    std::atomic<float> uiHitGainDb { 0.0f };   // low end gained on that hit vs. the dry bass
    std::atomic<int>   uiHitCount  { 0 };
    std::atomic<float> uiKickLevel { 0.0f };   // 0..1 envelope of the sidechain
    std::atomic<float> uiDuckGain  { 1.0f };

    // Timeline: one cycle since the last kick, as it is heard (kick, bass before/after the duck)
    std::array<std::atomic<float>, kTimelineBins> tlKick {}, tlBassIn {}, tlBassOut {};
    std::atomic<float> tlPlayhead { 1.0f };

    // Phase scope: focused kick (x) against focused bass as heard (y)
    std::array<std::atomic<float>, kScopePoints> scopeX {}, scopeY {};
    std::atomic<int> scopeWrite { 0 };

    // Space: the cuts chosen for the current hit, and how hard they're cutting right now (0..1)
    std::array<std::atomic<float>, kMaxBells> bellFreq {}, bellDepth {};
    std::atomic<float> bellActive { 0.0f };

    // Waves: the latest hit as it plays, over its Kick Length, all in the focus band - the kick,
    // the bass before and after the rotation (level not ducked), and the duck gain. Match = how
    // well kick and bass push together where the bass is heard, -1..1, before and after.
    std::array<std::atomic<float>, kWavePoints> wvKick {}, wvBefore {}, wvAfter {}, wvDuck {};
    std::atomic<float> wvMs { 150.0f }, wvMatchBefore { 0.0f }, wvMatchAfter { 0.0f };
    std::atomic<int>   wvVersion { 0 };

private:
    // Poles sit as close as 0.99985 to the unit circle, so the state is kept in double.
    struct Allpass1 { double a = 0, x1 = 0, y1 = 0;
        double process(double x) { double y = a * x - x1 + a * y1; x1 = x; y1 = y; return y; } };
    struct Chain { std::array<Allpass1, 7> s;
        double process(double x) { for (auto& f : s) x = f.process(x); return x; } };

    struct Biquad
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        float process(float x) { float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    };

    struct Channel
    {
        Chain chI, chQ;
        std::vector<float> dI, dQ, dDry;   // output delay lines (latency)
        std::array<Biquad, kMaxBells> bells;
    };

    struct Hit
    {
        long long onset = 0, computeAt = 0, glideStart = 0;
        int glideLen = 1;
        bool computed = false, valid = false, clickDone = false, onsetDone = false, glideDone = false;
        float target = 0, gainDb = 0, kickPeak = 1e-6f;
        std::array<float, kMaxBells> freq {}, depth {};
        // auto duck: how much of this kick's low end is still to come, 1 ms steps (1 -> 0)
        std::array<float, kEnvPoints> env {};
        int envLen = 0;
        float envPeak = 1e-9f;   // the kick's loudest 1 ms block (focused) - the auto duck's 100%
    };

    double sr = 48000.0;
    int numCh = 2;
    Settings set;
    std::vector<Channel> ch;

    juce::dsp::LinkwitzRileyFilter<float> focus;          // analysis only: 0 kick, 1 I, 2 Q, 3 dry
    juce::dsp::LinkwitzRileyFilter<float> splitA, splitB; // duck target: sub split / band edges
    juce::dsp::LinkwitzRileyFilter<float> bandAllpass;    // keeps the band's outside parts in phase
    juce::dsp::LinkwitzRileyFilter<float> scopeFilter;    // focused bass as heard, for the scope
    juce::dsp::LinkwitzRileyFilter<float> anSplit;        // analysis: the SUB split, as the output does it

    // History, input time. Sized to hold the full latency so output-time values can be read back.
    // hI/hQ/hDry: the part of the (focused) bass the duck acts on; hIu/hQu/hDryu: the part it lets
    // through untouched (above the split, with SUB). Heard = pass + duck gain * ducked part.
    std::vector<float> hKick, hI, hQ, hDry, hIu, hQu, hDryu, hKickRaw, hBassRaw;
    int histMask = 0, delayLen = 0, delayPos = 0;   // history is indexed by absolute input sample

    // Onset detector
    std::vector<float> sqHist, e5Hist;   // focused kick^2 (5 ms running sum) and that sum's own history
    int sqMask = 0, e5Mask = 0;
    double e5Sum = 0.0;
    int shortLen = 0, riseLag = 0;
    float thresh = 0.004f, peak = 1e-12f, peakDecay = 0.9999f;
    // 1 ms block maxima of that 5 ms energy, so a new hit can be judged against the loudest the
    // kick was 10-40 ms ago (a ringing tail never beats its own recent max; a retrigger does).
    static constexpr int kMsRing = 48;
    std::array<float, kMsRing> msMax {};
    int msPos = 0, msFill = 0;
    float msCur = 0.0f, pastMax = 0.0f, minE5 = 0.0f;

    // Auto duck past the hit's envelope: follow the kick's low end live (from the look-ahead
    // history) for as long as it rings, so long kicks and ghost notes under a tail keep the bass down.
    static constexpr int kTailLookMs = 25;   // covers a full cycle at 40 Hz: no ripple
    std::vector<float> msK;                  // 1 ms block maxima of the focused kick, by block number
    int msKMask = 0;
    long long msBlock = 0, tailBlock = -1;
    float msKCur = 0.0f, tailMax = 0.0f, tailEnv = 0.0f, tailAtk = 0.0f, tailRel = 0.0f, curEnvPeak = 1e-9f;
    long long sampleIndex = 0, lastOnset = -(1ll << 40);

    std::array<Hit, 32> hits {};
    int hitHead = 0, hitCount = 0;

    // Rotation
    float cur = 0.0f, g0 = 0.0f, g1 = 0.0f, lastAutoTarget = 0.0f;
    int glideLen = 1, glidePos = 1 << 30, glideMaxLen = 1;
    int window = 1, maxWindow = 1, latency = 0;
    float lock = 1.0f, lockStep = 0.0f, manualCoef = 0.0f;

    // Duck (output time)
    long long cycleStart = -(1ll << 40);
    int cycleLen = 1, clickLen = 0;
    float duckGain = 1.0f, fadeFrom = 1.0f, fadeTo = 0.0f;
    std::array<float, kEnvPoints> curEnv {};   // auto duck envelope of the hit playing now
    int curEnvLen = 0, msLen = 48;
    long long fadeStart = -1, fadeEnd = -1;
    int lastBin = -1;
    float binKick = 0, binIn = 0, binOut = 0;

    // Space
    std::array<float, kMaxBells> bellF {}, bellD {};
    float kickEnvOut = 0.0f, envAtt = 0.0f, envRel = 0.0f, hitKickPeak = 1e-6f;
    int bellCounter = 0;
    std::array<float, kMaxBells> bellGainNow {};
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> fftK, fftB;
    int fftDecim = 1, fftSize = 1;

    float kickEnv = 0.0f, kickEnvRel = 0.0f;
    int scopeDecim = 0;

    float duckGainAt(const float* lut, int samplesSinceOnset) const;
    float autoGainAt(const std::array<float, kEnvPoints>& env, int envLen, int samplesSinceOnset) const;
    float hitGainAt(const float* lut, const Hit& h, int j) const
        { return set.autoDuck ? autoGainAt(h.env, h.envLen, j) : duckGainAt(lut, j); }
    void computeEnvelope(Hit&);
    long long refineOnset(long long detectedAt) const;
    void computeHit(Hit&);
    void publishWaves(const Hit&, float angle);
    void chooseBells(Hit&);
    void updateBellCoeffs(float envNorm);
    float readHist(const std::vector<float>& h, long long index) const { return h[(size_t) (index & histMask)]; }
    double heard(const std::vector<float>& duck, const std::vector<float>& pass, long long t, double w) const
        { return readHist(pass, t) + w * readHist(duck, t); }
    void writeHist(std::vector<float>& h, float v) { h[(size_t) (sampleIndex & histMask)] = v; }
};
