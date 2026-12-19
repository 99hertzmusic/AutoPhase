#pragma once
#include <JuceHeader.h>

// 99 Hertz "Auto" product family palette — matches AutoChords / AutoPress / AutoDrums.
namespace AutoPhasePalette
{
    const juce::Colour bg     { 0xff101522 };
    const juce::Colour panel  { 0xff182033 };
    const juce::Colour panel2 { 0xff202a3e };
    const juce::Colour ink    { 0xffeef4ff };
    const juce::Colour muted  { 0xff8fa4bd };
    const juce::Colour cyan   { 0xff00c8ff };
    const juce::Colour edge   { 0xff2b3b55 };
    const juce::Colour hot    { 0xff34e1ff };
    const juce::Colour amber  { 0xffffb648 };
    const juce::Colour green  { 0xff53e0a4 };
}

// Thin-ring knob + outlined-pill buttons, matching the rest of the 99 Hertz "Auto" plugin line.
class AutoPhaseLookAndFeel : public juce::LookAndFeel_V4
{
public:
    AutoPhaseLookAndFeel()
    {
        using namespace AutoPhasePalette;

        setColour(juce::Slider::rotarySliderFillColourId,    cyan);
        setColour(juce::Slider::rotarySliderOutlineColourId, edge);
        setColour(juce::Slider::thumbColourId,                hot);
        setColour(juce::Slider::textBoxTextColourId,          ink);
        setColour(juce::Slider::textBoxOutlineColourId,       juce::Colours::transparentBlack);
        setColour(juce::Slider::textBoxBackgroundColourId,    juce::Colours::transparentBlack);

        setColour(juce::TextButton::buttonColourId,   panel2);
        setColour(juce::TextButton::buttonOnColourId, cyan.withAlpha(0.22f));
        setColour(juce::TextButton::textColourOffId,  muted);
        setColour(juce::TextButton::textColourOnId,   cyan);

        setColour(juce::Label::textColourId,       ink);
        setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    }

    // Thin background track + a gradient value arc (green -> cyan -> hot), the same style as
    // the AutoPress gain-reduction meter, wrapped around the knob instead of a straight bar.
    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float startAngle, float endAngle,
                          juce::Slider& slider) override
    {
        using namespace AutoPhasePalette;
        using namespace juce;

        auto area = Rectangle<float>((float) x, (float) y, (float) width, (float) height).reduced(4.f);
        float cx = area.getCentreX();
        float cy = area.getCentreY();
        float r  = jmin(area.getWidth(), area.getHeight()) * 0.5f - 3.f;
        float angle = startAngle + sliderPos * (endAngle - startAngle);
        float pos01 = jlimit(0.f, 1.f, sliderPos);

        bool hovered  = slider.isMouseOver(true);
        bool dragging = slider.isMouseButtonDown();

        if (hovered || dragging)
        {
            g.setColour(cyan.withAlpha(dragging ? 0.14f : 0.08f));
            g.fillEllipse(cx - r, cy - r, r * 2.f, r * 2.f);
        }

        // Background track (full circle, dim)
        Path track;
        track.addCentredArc(cx, cy, r, r, 0.0f, startAngle, endAngle, true);
        g.setColour(edge);
        g.strokePath(track, PathStrokeType(3.5f, PathStrokeType::curved, PathStrokeType::rounded));

        if (pos01 > 0.002f)
        {
            Path valueArc;
            valueArc.addCentredArc(cx, cy, r, r, 0.0f, startAngle, angle, true);

            // Meter-style 3-stop gradient along the arc's chord: green -> cyan -> hot.
            float sx = cx + r * std::sin(startAngle), sy = cy - r * std::cos(startAngle);
            float ex = cx + r * std::sin(angle),      ey = cy - r * std::cos(angle);
            ColourGradient grad(green, sx, sy, hot, ex, ey, false);
            grad.addColour(0.5, cyan);

            // A soft, continuously-breathing glow behind the crisp arc — one smooth shape whose
            // opacity pulses, rather than several stepped/banded rings (which read as "clunky").
            // Only the main Intensity knob opts in (by having animPhase set at all). Tracks
            // glowPos01 (the LIVE build position) rather than the target arc's own position, so
            // it breathes with what's actually happening, not with wherever you set the target.
            if (slider.getProperties().contains("animPhase"))
            {
                float glowPos = (float) (double) slider.getProperties().getWithDefault("glowPos01", (double) pos01);
                float phase   = (float) (double) slider.getProperties().getWithDefault("animPhase", 0.0);
                float rateHz  = jmap(glowPos, 0.f, 1.f, 0.45f, 3.2f);
                float pulse   = 0.5f + 0.5f * std::sin(phase * rateHz * MathConstants<float>::twoPi);
                float glowAlpha = jlimit(0.f, 1.f, glowPos * (0.35f + 0.65f * pulse));

                ColourGradient glowGrad(green.withAlpha(glowAlpha), sx, sy, hot.withAlpha(glowAlpha), ex, ey, false);
                glowGrad.addColour(0.5, cyan.withAlpha(glowAlpha));
                g.setGradientFill(glowGrad);
                g.strokePath(valueArc, PathStrokeType(9.5f, PathStrokeType::curved, PathStrokeType::rounded));
            }

            g.setGradientFill(grad);
            g.strokePath(valueArc, PathStrokeType(3.5f, PathStrokeType::curved, PathStrokeType::rounded));

            // Bright tip marker — the TARGET you've set.
            g.setColour(hot);
            g.fillEllipse(ex - 3.2f, ey - 3.2f, 6.4f, 6.4f);
        }

        // Live marker — a small hollow ring showing where the build actually is right now within
        // its cycle, distinct from the solid tip above (the target). Auto mode only.
        if ((bool) slider.getProperties().getWithDefault("showLiveMarker", false))
        {
            float livePos  = (float) (double) slider.getProperties().getWithDefault("livePos01", 0.0);
            float liveAngle = startAngle + jlimit(0.f, 1.f, livePos) * (endAngle - startAngle);
            float lx = cx + r * std::sin(liveAngle);
            float ly = cy - r * std::cos(liveAngle);
            g.setColour(juce::Colours::white.withAlpha(0.9f));
            g.drawEllipse(lx - 4.f, ly - 4.f, 8.f, 8.f, 1.6f);
        }

        // Small centre dot
        g.setColour(muted.withAlpha(0.6f));
        g.fillEllipse(cx - 2.f, cy - 2.f, 4.f, 4.f);
    }

    // Outlined pill: transparent fill, muted border/text off, cyan border+text on — matches the
    // AutoPress "GLUE" style mode toggle.
    void drawButtonBackground(juce::Graphics& g, juce::Button& button,
                               const juce::Colour&, bool highlighted, bool down) override
    {
        using namespace AutoPhasePalette;
        auto r = button.getLocalBounds().toFloat().reduced(0.5f);
        bool on = button.getToggleState();
        float corner = r.getHeight() * 0.5f;

        if (on || down)
        {
            g.setColour(cyan.withAlpha(0.12f));
            g.fillRoundedRectangle(r, corner);
            g.setColour(cyan);
            g.drawRoundedRectangle(r, corner, 1.4f);
        }
        else
        {
            g.setColour(panel2);
            g.fillRoundedRectangle(r, corner);
            g.setColour(highlighted ? muted : edge);
            g.drawRoundedRectangle(r, corner, 1.f);
        }
    }

    juce::Font getTextButtonFont(juce::TextButton&, int) override
    {
        return juce::Font(juce::FontOptions{}.withHeight(11.f).withStyle("Bold"));
    }
};
