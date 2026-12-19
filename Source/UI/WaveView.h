#pragma once
#include <JuceHeader.h>
#include "../DSP/Engine.h"
#include "AutoPhaseLookAndFeel.h"

// WAVES: the latest hit drawn as lines over its Kick Length, in the focus band, so you can see
// whether the kick and the bass swing the same way. Kick in amber; bass before the rotation in
// grey, after it in cyan. The bass is drawn as heard (through the duck, shaded where it's held
// down). Kick and bass are each scaled to their own peak: this is about timing, not level.
class WaveView : public juce::Component
{
public:
    explicit WaveView(Engine& e) : engine(e) {}

    // Repaints only when a new hit has been published.
    void refresh()
    {
        if (int v = engine.wvVersion.load(std::memory_order_acquire); v != shownVersion)
        {
            shownVersion = v;
            repaint();
        }
    }

    void paint(juce::Graphics& g) override
    {
        using namespace juce;
        using namespace AutoPhasePalette;
        auto area = getLocalBounds().toFloat();
        g.setColour(bg.brighter(0.04f));
        g.fillRoundedRectangle(area, 8.f);
        g.setColour(edge);
        g.drawRoundedRectangle(area.reduced(0.5f), 8.f, 1.f);

        auto plot = area.reduced(14.f, 12.f);
        auto top = plot.removeFromTop(16.f);
        plot.removeFromBottom(14.f);
        const float ms = engine.wvMs.load();
        const int n = Engine::kWavePoints;
        auto xAt = [&] (int i) { return plot.getX() + plot.getWidth() * (float) i / (float) (n - 1); };

        // time grid
        g.setFont(Font(FontOptions{}.withHeight(9.f)));
        const float tick = ms <= 60.f ? 5.f : ms <= 120.f ? 10.f : 25.f;
        for (float t = tick; t < ms; t += tick)
        {
            float x = plot.getX() + plot.getWidth() * t / ms;
            g.setColour(edge.withAlpha(0.6f));
            g.drawVerticalLine((int) x, plot.getY(), plot.getBottom());
            g.setColour(muted.withAlpha(0.7f));
            g.drawText(String((int) t) + " ms", Rectangle<float>(40.f, 12.f).withCentre({ x, plot.getBottom() + 8.f }), Justification::centred);
        }
        g.setColour(edge);
        g.drawHorizontalLine((int) plot.getCentreY(), plot.getX(), plot.getRight());

        drawLegend(g, top);

        if (shownVersion == 0 && engine.wvVersion.load() == 0)
        {
            g.setColour(muted);
            g.setFont(Font(FontOptions{}.withHeight(13.f)));
            g.drawText("Waiting for a kick...", plot, Justification::centred);
            return;
        }

        // the duck: shade where the bass is held down
        for (int i = 0; i + 1 < n; ++i)
        {
            float shade = 1.f - jlimit(0.f, 1.f, engine.wvDuck[(size_t) i].load());
            if (shade < 0.02f) continue;
            g.setColour(Colours::black.withAlpha(0.35f * shade));
            g.fillRect(Rectangle<float>(xAt(i), plot.getY(), xAt(i + 1) - xAt(i) + 0.5f, plot.getHeight()));
        }

        // bass lines as heard: scaled by the duck, so the part the duck mutes stays flat
        auto heard = [&] (auto& wave, int i) { return wave[(size_t) i].load() * jlimit(0.f, 1.f, engine.wvDuck[(size_t) i].load()); };
        float kp = 1e-6f, bp = 1e-6f, raw = 1e-6f;
        for (int i = 0; i < n; ++i)
        {
            kp  = jmax(kp, std::abs(engine.wvKick[(size_t) i].load()));
            bp  = jmax(bp, std::abs(heard(engine.wvBefore, i)), std::abs(heard(engine.wvAfter, i)));
            raw = jmax(raw, std::abs(engine.wvBefore[(size_t) i].load()));
        }
        bp = jmax(bp, 0.05f * raw);   // a near-closed duck mustn't blow its leftovers up to full size
        const float half = plot.getHeight() * 0.46f, mid = plot.getCentreY();

        auto line = [&] (auto value)
        {
            Path p;
            for (int i = 0; i < n; ++i)
            {
                Point<float> pt { xAt(i), mid - half * value(i) };
                if (i == 0) p.startNewSubPath(pt); else p.lineTo(pt);
            }
            return p;
        };
        const PathStrokeType thin(1.3f, PathStrokeType::curved, PathStrokeType::rounded);
        const PathStrokeType thick(2.2f, PathStrokeType::curved, PathStrokeType::rounded);

        g.setColour(muted.withAlpha(0.6f));
        g.strokePath(line([&] (int i) { return heard(engine.wvBefore, i) / bp; }), thin);
        g.setColour(amber.withAlpha(0.95f));
        g.strokePath(line([&] (int i) { return engine.wvKick[(size_t) i].load() / kp; }), thick);
        g.setColour(hot);
        g.strokePath(line([&] (int i) { return heard(engine.wvAfter, i) / bp; }), thick);
    }

private:
    Engine& engine;
    int shownVersion = 0;

    void drawLegend(juce::Graphics& g, juce::Rectangle<float> r)
    {
        using namespace juce;
        using namespace AutoPhasePalette;
        g.setFont(Font(FontOptions{}.withHeight(10.f).withStyle("Bold")));
        auto key = [&] (Colour c, const String& name, float w)
        {
            auto k = r.removeFromLeft(w);
            g.setColour(c);
            g.fillRoundedRectangle(k.removeFromLeft(14.f).withSizeKeepingCentre(14.f, 3.f), 1.5f);
            g.setColour(muted);
            g.drawText(name, k.withTrimmedLeft(5.f), Justification::centredLeft);
        };
        key(amber, "KICK", 60.f);
        key(muted.withAlpha(0.7f), "BASS BEFORE", 104.f);
        key(hot, "BASS AFTER", 98.f);
        g.setColour(muted.withAlpha(0.75f));
        g.setFont(Font(FontOptions{}.withHeight(10.f)));
        g.drawText("in phase = peaks line up  |  bass as heard, dark = ducked", r.removeFromLeft(280.f), Justification::centredLeft);

        if (engine.wvVersion.load() == 0) return;
        auto pct = [] (float m) { return String(roundToInt(100.f * m)) + "%"; };
        float before = engine.wvMatchBefore.load(), after = engine.wvMatchAfter.load();
        g.setFont(Font(FontOptions{}.withHeight(11.f).withStyle("Bold")));
        auto right = r;
        g.setColour(after > before + 0.005f ? green : after < before - 0.005f ? amber : muted);
        g.drawText(pct(after), right.removeFromRight(40.f), Justification::centredRight);
        g.setColour(muted);
        g.drawText("MATCH  " + pct(before) + "  ->", right.removeFromRight(110.f), Justification::centredRight);
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WaveView)
};
