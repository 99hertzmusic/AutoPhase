#pragma once
#include <JuceHeader.h>
#include "DSP/Engine.h"

// Goes on the BASS. Route the kick into the sidechain. On every kick the bass is ducked (Simple:
// following the kick itself; Advanced: by the drawn curve), phase-rotated to add up with the
// kick, and carved where the two overlap.
class AutoPhaseAudioProcessor : public juce::AudioProcessor
{
public:
    AutoPhaseAudioProcessor();
    ~AutoPhaseAudioProcessor() override = default;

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
    static constexpr float kSimpleSplitHz = 120.f;   // SUB ONLY on the Simple page ducks below this
    int uiView = 0;   // big display: 0 curve, 1 waves (editor only, kept while the plugin is open)
    bool isSidechainConnected() const { return sidechainConnected.load(); }

    // The drawn duck shape. Message thread only; setShape also publishes it to the audio thread.
    const DuckShape& getShape() const { return shape; }
    void setShape(const DuckShape&);
    std::atomic<int> shapeVersion { 0 };   // bumps when the shape changes from outside the editor

    static const juce::StringArray& rateNames();
    static double rateBeats(int index);
    double getBpm() const { return lastBpm.load(); }

private:
    Engine engine;
    DuckShape shape = DuckShape::preset(0);
    juce::HeapBlock<float> kickMono;
    int kickMonoSize = 0;
    std::atomic<bool> sidechainConnected { false };
    std::atomic<double> lastBpm { 120.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AutoPhaseAudioProcessor)
};
