#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "UI/AutoPhaseLookAndFeel.h"
#include "UI/CurveEditor.h"
#include "UI/Meters.h"
#include "UI/WaveView.h"

// Two pages. SIMPLE: the WAVES display and one FIX knob (+ SUB ONLY). ADVANCED: the big curve
// display across the top (one beat after the kick: kick, bass, duck curve, playhead), and three
// sections underneath - DUCK, PHASE, SPACE.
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
    void refreshNow() { timerCallback(); }
    void showView(int view) { setView(view); }

private:
    AutoPhaseAudioProcessor& processor;
    AutoPhaseLookAndFeel laf;

    // SIMPLE page
    juce::Component simplePage, advancedPage;
    juce::TextButton modeButton { "ADVANCED" }, subOnlyButton { "SUB ONLY" };
    juce::Slider fixSlider;
    juce::Label fixCap, fixVal, simpleHint, simpleReadout;
    bool advanced = false;

    CurveEditor curveEditor;
    WaveView waveView;
    PhaseScope scope;
    SpaceStrip strip;

    // Top bar
    juce::TextButton shapeButton, quantizeButton { "QUANTIZE" }, saveButton { "SAVE" };
    juce::TextButton curveViewButton { "CURVE" }, wavesViewButton { "WAVES" };
    juce::TextButton rateDown { "-" }, rateUp { "+" }, sensDown { "-" }, sensUp { "+" };
    juce::Label rateValue, rateCaption, sensValue, sensCaption, statusLabel, latencyLabel;

    // DUCK
    juce::TextButton fullButton { "FULL" }, subButton { "SUB" }, bandButton { "BAND" };
    juce::Slider depthSlider, clickSlider, splitSlider, bandLoSlider, bandHiSlider;
    juce::Label depthCap, clickCap, splitCap, bandLoCap, bandHiCap;
    juce::Label depthVal, clickVal, splitVal, bandLoVal, bandHiVal;

    // PHASE
    juce::TextButton phaseOnButton { "ON" }, autoButton { "AUTO" }, manualButton { "MANUAL" };
    juce::Slider focusSlider, angleSlider, lengthSlider;
    juce::Label focusCap, angleCap, lengthCap, focusVal, angleVal, lengthVal, phaseReadout;

    // SPACE
    juce::TextButton spaceOnButton { "ON" };
    juce::Slider amountSlider;
    juce::Label amountCap, amountVal, spaceReadout;

    using SlAtt  = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BtnAtt = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::vector<std::unique_ptr<SlAtt>>  slAtts;
    std::vector<std::unique_ptr<BtnAtt>> btnAtts;

    juce::Rectangle<int> headerArea, duckPanel, phasePanel, spacePanel, simplePanel;
    int lastShapeVersion = -1;
    float shownGain = 0.f;

    void knob(juce::Slider&, juce::Label& cap, const juce::String& name, juce::Label& val, const char* paramId);
    void setView(int view);
    void applyMode();
    void setChoice(const char* id, int index);
    void step(const char* id, float delta);
    void showShapeMenu();
    void saveShape();
    static juce::File userShapeFolder();
    void drawLogo(juce::Graphics&, juce::Rectangle<int> area);
    void drawPanel(juce::Graphics&, juce::Rectangle<int> r, const juce::String& title);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AutoPhaseAudioProcessorEditor)
};
