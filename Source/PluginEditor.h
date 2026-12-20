#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "UI/AutoPhaseLookAndFeel.h"
#include "UI/WaveView.h"
#include "UI/LearnView.h"

// One page: header with the kick status, the big wave display of the latest hit (with what AUTO
// did to it), and underneath LEARN / FIX with where the bass already is, then AUTO and AMOUNT.
class AutoPhaseAudioProcessorEditor : public juce::AudioProcessorEditor,
                                      private juce::Timer
{
public:
    explicit AutoPhaseAudioProcessorEditor(AutoPhaseAudioProcessor&);
    ~AutoPhaseAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void timerCallback() override;

    // Immediate refresh for the headless UI snapshot tool (no wall-clock time passes there).
    void refreshNow() { snapReadouts = true; timerCallback(); }

private:
    AutoPhaseAudioProcessor& processor;
    AutoPhaseLookAndFeel laf;
    WaveView waveView;
    LearnView learnView;

    juce::TextButton learnButton { "LEARN" }, fixButton { "FIX" }, autoButton { "AUTO" };
    juce::Slider amountSlider;
    juce::Label amountCap, amountVal, latencyLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> amountAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> autoAtt;

    juce::Rectangle<int> headerArea, statusArea, panelArea;
    juce::Rectangle<int> dividers[2];
    bool kickIn = false;
    float shownAngle = 0.f, shownGain = 0.f, shownLock = 0.f;
    bool snapReadouts = false;

    void drawLogo(juce::Graphics&, juce::Rectangle<int>);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AutoPhaseAudioProcessorEditor)
};
