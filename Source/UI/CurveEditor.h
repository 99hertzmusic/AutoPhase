#pragma once
#include <JuceHeader.h>
#include "../PluginProcessor.h"

// The big display: one Rate cycle after the kick. Kick on top, bass underneath, the duck curve
// drawn over the bass (Kickstart-style filled shape) with a playhead riding it.
//
// Editing: drag a point; drag a line to move that whole level/step; drag the small circle in the
// middle of a line to bend it; double-click to add or remove a point. QUANTIZE snaps to 1/16.
class CurveEditor : public juce::Component
{
public:
    explicit CurveEditor(AutoPhaseAudioProcessor& p);

    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;

    void reloadFromProcessor() { shape = processor.getShape(); repaint(); }
    void setQuantize(bool q) { quantize = q; }

    std::function<void()> onEdited;   // the shape was changed by hand

private:
    AutoPhaseAudioProcessor& processor;
    DuckShape shape;
    bool quantize = true;

    enum class Drag { none, point, bend, level };
    Drag drag = Drag::none;
    int dragIndex = -1, hoverPoint = -1, hoverHandle = -1;
    float dragStartY = 0, dragStartCurve = 0, dragStartA = 0, dragStartB = 0;

    juce::Rectangle<float> plot() const;
    juce::Rectangle<float> kickLane() const;
    juce::Rectangle<float> bassLane() const;
    juce::Point<float> toScreen(float x, float y) const;
    float toX(float px) const;
    float toY(float py) const;
    juce::Point<float> handlePos(int segment) const;
    int pointAt(juce::Point<float>) const;
    int handleAt(juce::Point<float>) const;
    int segmentAt(float x) const;
    float snap(float x) const { return quantize ? std::round(x * 16.0f) / 16.0f : x; }
    void commit();
};
