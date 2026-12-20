#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <limits>
#include <vector>

// AutoPhase 0.4 engine: PHASE ONLY. Goes on the bass, the kick comes in on the sidechain purely as
// the reference to line up to. Nothing is ducked, cut or carved: level and tone stay as they are.
//
// Every kick is found in a look-ahead. Over the kick's body (KICK window) the engine works out the
// rotation angle that makes the bass push the speaker the same way as the kick in the low end, and
// holds the bass at that angle for the whole hit (moving the angle during a hit pitch-bends it).
//
// Moving the angle without being heard (there is no duck to hide it any more):
//  1. Only move when it's worth it: a hit that would gain less than kMinMoveDb over the angle
//     already held keeps that angle. Looping patterns settle on one angle and stop moving.
//  2. Move where the bass is quiet: between the previous hit and this one, the quietest 10 ms of
//     the bass is found; if it's well below the bass's level, the angle moves there in 10 ms.
//  3. Otherwise (a held sub or a long 808) the angle glides slowly over the whole gap, up to
//     kSlowGlideMs, ending at the kick. A slow glide is a pitch offset of only angle/(4*time):
//     180 degrees over 150 ms is under 5.3 Hz for a moment, under the kick that follows.
//
// Rotation: two allpass chains 90 degrees apart (15 Hz to 18-20 kHz, < 0.2 deg error), output
// cos(t) * I + sin(t) * Q over the whole bass (rotating only a low band notches the crossover).
// With no kick coming in (or AUTO off / AMOUNT 0) the bass passes through untouched (delayed by the
// latency only). Locking in: crossfade to the rotation at the angle that sounds like the bass as
// it was (no dip in the low end), then glide to the target. Letting go: glide back to that angle,
// then crossfade out.
class Engine
{
public:
    static constexpr double kWindowMs    = 150.0;   // how much of each kick is lined up
    static constexpr double kMaxWindowMs = 200.0;
    static constexpr double kSlowGlideMs = 150.0;
    static constexpr double kQuickGlideMs = 10.0;
    static constexpr double kMinMoveDb   = 0.25;
    static constexpr double kMinLoudGlideMs = 40.0;   // shortest glide while the bass is sounding
    static constexpr double kBigGainDb   = 1.5;      // worth a 40 ms glide into the last hit's tail
    static constexpr double kNoKickSeconds = 2.0;   // sidechain silent this long = NO KICK
    static constexpr int kWavePoints   = 512;

    struct Settings
    {
        bool  autoOn = true;
        float amount = 1.0f;                // 0..1 of the way from the bass as it was to the ideal angle
        float focusHz = 150.0f, windowMs = (float) kWindowMs, sensitivityDb = -24.0f;
    };

    void prepare(double sampleRate, int numChannels);
    void reset();
    void setSettings(const Settings&);   // once per block

    // bass: main bus (processed in place, 1-2 ch). kick: sidechain mono mix, or nullptr if absent.
    void process(juce::AudioBuffer<float>& bass, const float* kick, int numSamples);

    int getLatencySamples() const { return latency; }

    // Diagnostics only: hold the rotation at a fixed angle (NaN = normal), record the per-sample angle.
    float forcedAngle = std::numeric_limits<float>::quiet_NaN();
    std::vector<float>* traceAngle = nullptr;
    int movesMade = 0, movesQuick = 0, movesSlow = 0, movesSkipped = 0;   // diagnostics counters

    // ---- UI readouts (audio thread writes, UI reads)
    std::atomic<float> uiAngle     { 0.0f };   // rotation the output is hearing right now, radians
    std::atomic<float> uiTarget    { 0.0f };   // how far the latest hit's bass is turned from how it came in
    std::atomic<float> uiHitGainDb { 0.0f };   // low end gained on that hit vs. the bass as it was
    std::atomic<int>   uiHitCount  { 0 };
    std::atomic<float> uiKickLevel { 0.0f };   // 0..1 envelope of the sidechain
    std::atomic<bool>  kickPresent { false };  // something is coming in on the sidechain
    std::atomic<float> uiLock      { 0.0f };   // 0 = passing through, 1 = lined up

    // Waves: the latest hit over its window, in the focus band - kick, bass before and after the
    // rotation. Match = how well kick and bass push together, -1..1, before and after.
    std::array<std::atomic<float>, kWavePoints> wvKick {}, wvBefore {}, wvAfter {};
    std::atomic<float> wvMs { 150.0f }, wvMatchBefore { 0.0f }, wvMatchAfter { 0.0f };
    std::atomic<int>   wvVersion { 0 };

    // ---- LEARN: listens to the next kLearnHits kicks (the bass as it comes in, whatever the
    // output is doing) and reports where it already is. Never touches the audio.
    static constexpr int kLearnHits = 8;
    enum LearnState { learnNone = 0, learnRunning = 1, learnDone = 2 };
    struct LearnResult
    {
        float score = 0;      // 0-100 %: share of the possible low-end swing already won (100 = best angle, 0 = worst)
        float lossDb = 0;     // average low end lost on the kicks vs the best angle (<= 0)
        float worstDb = 0;    // worst single hit
        float offsetDeg = 0;  // how far the bass is turned from lined up (typical)
        float spreadDeg = 0;  // how much that changes hit to hit
        int   hits = 0;
    };
    std::atomic<bool>  learnRequest { false };   // set by the UI; picked up on the audio thread
    std::atomic<int>   learnState   { learnNone };
    std::atomic<int>   learnCount   { 0 };
    std::atomic<float> learnScore { 0.0f }, learnLossDb { 0.0f }, learnWorstDb { 0.0f },
                       learnOffsetDeg { 0.0f }, learnSpreadDeg { 0.0f };
    // After FIX: the same score for what AUTO is doing now (last kLearnHits locked hits).
    std::atomic<float> afterScore { 0.0f }, afterLossDb { 0.0f };
    std::atomic<int>   afterCount { 0 };
    LearnResult getLearnResult() const;
    void restoreLearnResult(const LearnResult&);   // from a saved session

private:
    // Poles sit as close as 0.99985 to the unit circle, so the state is kept in double.
    struct Allpass1 { double a = 0, x1 = 0, y1 = 0;
        double process(double x) { double y = a * x - x1 + a * y1; x1 = x; y1 = y; return y; } };
    struct Chain { std::array<Allpass1, 7> s;
        double process(double x) { for (auto& f : s) x = f.process(x); return x; } };

    // Sub-sonic split: below ~3 Hz (DC, drift) the 90-degree pair isn't 90 degrees, so that part
    // is kept out of the rotation and added back as it is (x = lo + (x - lo), exact).
    struct Biquad { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double process(double x) { double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };

    struct Channel
    {
        Chain chI, chQ;
        Biquad lo1, lo2;
        std::vector<float> dI, dQ, dDry, dLo;   // output delay lines (latency)
    };
    static constexpr double kSubsonicHz = 3.0;

    struct Hit
    {
        long long onset = 0, computeAt = 0, glideStart = 0;
        int glideLen = 1;
        bool computed = false, glideDone = false, onsetDone = false, move = false;
        float target = 0, gainDb = 0, asWas = 0, prevHeld = 0, gainOverHeldDb = 0;
        bool hasAsWas = false;
    };

    double sr = 48000.0;
    int numCh = 2;
    Settings set;
    std::vector<Channel> ch;

    juce::dsp::LinkwitzRileyFilter<float> focus;   // analysis only: 0 kick, 1 I, 2 Q, 3 dry

    // History by absolute input sample: focused kick / I / Q / dry, raw kick, raw bass energy.
    std::vector<float> hKick, hI, hQ, hDry, hKickRaw, hBassSq;
    int histMask = 0, delayLen = 0, delayPos = 0;

    // Onset detector
    std::vector<float> sqHist, e5Hist;
    int sqMask = 0, e5Mask = 0;
    double e5Sum = 0.0;
    int shortLen = 0, riseLag = 0, msLen = 48;
    float thresh = 0.004f, peak = 1e-12f, peakDecay = 0.9999f;
    static constexpr int kMsRing = 48;
    std::array<float, kMsRing> msMax {};
    int msPos = 0, msFill = 0;
    float msCur = 0.0f, pastMax = 0.0f, minE5 = 0.0f;
    long long sampleIndex = 0, lastOnset = -(1ll << 40), lastHitEnd = -(1ll << 40);

    std::array<Hit, 32> hits {};
    int hitHead = 0, hitCount = 0;

    // Rotation
    float cur = 0.0f, g0 = 0.0f, g1 = 0.0f, held = 0.0f;   // held = angle the last computed hit settled on
    int glideLen = 1, glidePos = 1 << 30;
    int window = 1, maxWindow = 1, slowMax = 1, quickLen = 1, latency = 0;
    float lock = 0.0f, lockStep = 0.0f, lockTarget = 0.0f;
    bool lockArmed = false;   // kick + AUTO + AMOUNT: lock fades in on the next move (under a kick)
    int fadeWait = 0;         // disarming: the angle first glides back to the bass's own, then fades
    float lastAsWas = 0.0f;   // angle that sounds like the bass as it came in (latest hit)

    float kickEnv = 0.0f, kickEnvRel = 0.0f;
    long long lastKickSample = -(1ll << 40);

    // LEARN accumulators (audio thread)
    int lN = 0;
    double lScore = 0, lRange = 0, lW = 0, lLoss = 0, lWorst = 0, lCos = 0, lSin = 0;
    std::array<float, kLearnHits> aScore {}, aRange {}, aLoss {};
    int aN = 0, aPos = 0;

    long long refineOnset(long long detectedAt) const;
    void computeHit(Hit&);
    void publishWaves(const Hit&, float angle, float lk);
    float readHist(const std::vector<float>& h, long long index) const { return h[(size_t) (index & histMask)]; }
    void writeHist(std::vector<float>& h, float v) { h[(size_t) (sampleIndex & histMask)] = v; }
};
