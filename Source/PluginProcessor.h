#pragma once
#include <JuceHeader.h>
#include "DSP/Engine.h"
#include "Licence/Licence.h"

namespace aph
{
inline constexpr const char* licenceProduct = "autophase";
inline constexpr const char* buyUrl = "https://99hertz.com/autophase?utm_source=plugin&utm_medium=autophase&utm_campaign=upgrade";
}

// Goes on the BASS. Route the kick into the sidechain: it is only the reference. On every kick the
// bass is phase-rotated so it pushes the same way as the kick. Nothing is ducked or cut.
class AutoPhaseAudioProcessor : public juce::AudioProcessor
{
public:
    AutoPhaseAudioProcessor();
    ~AutoPhaseAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override
    {
#ifdef JucePlugin_Name
        return JucePlugin_Name;
#else
        return "AutoPhase";
#endif
    }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    Engine& getEngine() { return engine; }
    bool isSidechainConnected() const { return sidechainConnected.load(); }

    // LEARN: audio passes through untouched (AUTO off) while the next kicks are measured.
    void startLearn();
    // FIX: AUTO on. Part of the upgrade: without the trial or a key it does nothing (the editor opens the
    // upgrade panel instead) and the audio stays bit-exact passthrough whatever AUTO says.
    void fix();

    // ── Licence ── free: LEARN and its verdict. Upgrade (or 7-day trial): FIX / AUTO / AMOUNT.
    hz::Licence licence { aph::licenceProduct };
    hz::LicenceInfo licenceInfo;                 // message thread
    std::atomic<bool> upgraded { false };
    std::atomic<int> licenceVersion { 0 };
    void setLicenceInfo(const hz::LicenceInfo& i) { licenceInfo = i; upgraded.store(i.unlocked()); ++licenceVersion; }
    std::unique_ptr<hz::LicenceWatcher> licenceWatcher;

private:
    Engine engine;
    juce::HeapBlock<float> kickMono;
    int kickMonoSize = 0;
    std::atomic<bool> sidechainConnected { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AutoPhaseAudioProcessor)
};
