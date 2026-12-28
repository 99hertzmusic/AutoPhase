#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "UI/AutoPhaseLookAndFeel.h"
#include "UI/WaveView.h"
#include "UI/LearnView.h"
#include "UI/Widgets.h"

namespace hzui { class HardwareLookAndFeel; }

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
    void openPro(const juce::String& reason) { proPanel.show(reason); }
    bool proPanelShown() const { return proPanel.isVisible(); }

private:
    AutoPhaseAudioProcessor& processor;
    AutoPhaseLookAndFeel laf;
    WaveView waveView;
    LearnView learnView;

    juce::TextButton learnButton { "LEARN" }, fixButton { "FIX" }, autoButton { "AUTO" };
    hzui::Dial amountSlider;
    juce::Label amountCap, amountVal, latencyLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> amountAtt;

    // Licence: LEARN is free; FIX / AUTO / AMOUNT are the upgrade (padlocked, a click opens the panel).
    std::unique_ptr<hzui::HardwareLookAndFeel> proLaf;   // the family look for the upgrade card
    juce::TextButton licenceButton;
    hzui::ProPanel proPanel;
    int seenLicenceVersion = -1;
    bool fixLocked() const { return ! processor.upgraded.load(); }
    void updateLicenceButton();
    void paintOverChildren(juce::Graphics&) override;

    juce::Rectangle<int> headerArea, statusArea, panelArea;
    juce::Rectangle<int> dividers[2];
    bool kickIn = false;
    float shownAngle = 0.f, shownGain = 0.f, shownLock = 0.f;
    bool snapReadouts = false;

    void drawLogo(juce::Graphics&, juce::Rectangle<int>);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AutoPhaseAudioProcessorEditor)
};
