#pragma once
#include <JuceHeader.h>
#include "../DSP/Engine.h"
#include "AutoPhaseLookAndFeel.h"

// PHASE scope: kick (x) against the bass as heard (y), both in the focus band. A line leaning
// "/" means they push together; "\" means they cancel; a fat ellipse means they're 90 deg apart.
class PhaseScope : public juce::Component
{
public:
    explicit PhaseScope(Engine& e) : engine(e) {}

    void paint(juce::Graphics& g) override
    {
        using namespace juce;
        using namespace AutoPhasePalette;
        auto r = getLocalBounds().toFloat().reduced(2.f);
        float s = jmin(r.getWidth(), r.getHeight());
        r = r.withSizeKeepingCentre(s, s);
        auto c = r.getCentre();

        g.setColour(bg.brighter(0.04f));
        g.fillEllipse(r);
        g.setColour(edge);
        g.drawEllipse(r, 1.f);
        g.drawLine(r.getX(), c.y, r.getRight(), c.y, 0.6f);
        g.drawLine(c.x, r.getY(), c.x, r.getBottom(), 0.6f);
        g.setColour(green.withAlpha(0.35f));   // the "in phase" diagonal
        g.drawLine(c.x - s * 0.33f, c.y + s * 0.33f, c.x + s * 0.33f, c.y - s * 0.33f, 1.f);

        const int n = Engine::kScopePoints;
        int w = engine.scopeWrite.load(std::memory_order_acquire);
        float peak = 1e-4f;
        for (int i = 0; i < n; ++i)
            peak = jmax(peak, std::abs(engine.scopeX[(size_t) i].load()), std::abs(engine.scopeY[(size_t) i].load()));
        float k = s * 0.45f / peak;

        // oldest -> newest, fading in, so the trace reads as motion rather than a scribble
        for (int i = 1; i < n; ++i)
        {
            int a = (w + i - 1) % n, b = (w + i) % n;
            Point<float> p0 { c.x + k * engine.scopeX[(size_t) a].load(), c.y - k * engine.scopeY[(size_t) a].load() };
            Point<float> p1 { c.x + k * engine.scopeX[(size_t) b].load(), c.y - k * engine.scopeY[(size_t) b].load() };
            g.setColour(cyan.withAlpha(0.08f + 0.8f * (float) i / (float) n));
            g.drawLine({ p0, p1 }, 1.3f);
        }
    }

private:
    Engine& engine;
};

// SPACE strip: 30 Hz - 1 kHz, the cuts chosen for this hit drawn as dips, lit while they cut.
class SpaceStrip : public juce::Component
{
public:
    explicit SpaceStrip(Engine& e) : engine(e) {}
    float amountDb = 6.f;
    bool on = true;

    void paint(juce::Graphics& g) override
    {
        using namespace juce;
        using namespace AutoPhasePalette;
        auto r = getLocalBounds().toFloat();
        g.setColour(bg.brighter(0.04f));
        g.fillRoundedRectangle(r, 6.f);
        g.setColour(edge);
        g.drawRoundedRectangle(r.reduced(0.5f), 6.f, 1.f);

        auto plot = r.reduced(8.f, 6.f).withTrimmedBottom(12.f);
        auto xOf = [&] (float hz) { return plot.getX() + plot.getWidth() * std::log(hz / 30.f) / std::log(1000.f / 30.f); };
        g.setFont(Font(FontOptions{}.withHeight(9.f)));
        for (float hz : { 50.f, 100.f, 200.f, 500.f })
        {
            g.setColour(edge);
            g.drawVerticalLine((int) xOf(hz), plot.getY(), plot.getBottom());
            g.setColour(muted.withAlpha(0.7f));
            g.drawText(String((int) hz), Rectangle<float>(30.f, 12.f).withCentre({ xOf(hz), plot.getBottom() + 7.f }), Justification::centred);
        }

        float active = on ? engine.bellActive.load() : 0.f;
        Path p;
        for (int i = 0; i <= 120; ++i)
        {
            float hz = 30.f * std::pow(1000.f / 30.f, (float) i / 120.f), dip = 0.f;
            for (int b = 0; b < Engine::kMaxBells; ++b)
            {
                float f = engine.bellFreq[(size_t) b].load(), d = engine.bellDepth[(size_t) b].load();
                if (d <= 0.f) continue;
                float oct = std::log2(hz / f) * 4.f;   // Q 4: about a quarter-octave wide
                dip += d * std::exp(-oct * oct);
            }
            float depth = jmin(1.f, dip) * jlimit(0.f, 1.f, amountDb / 18.f);
            auto pt = Point<float>(xOf(hz), plot.getY() + 4.f + depth * (plot.getHeight() - 6.f) * (0.35f + 0.65f * active));
            if (i == 0) p.startNewSubPath(pt); else p.lineTo(pt);
        }
        g.setColour((on ? amber : muted).withAlpha(0.45f + 0.55f * active));
        g.strokePath(p, PathStrokeType(2.f, PathStrokeType::curved, PathStrokeType::rounded));
    }

private:
    Engine& engine;
};
