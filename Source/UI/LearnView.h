#pragma once
#include <JuceHeader.h>
#include "../DSP/Engine.h"
#include "AutoPhaseLookAndFeel.h"

// LEARN result: a ring showing how in phase kick and bass already are (0-100 %), and next to it
// the verdict, the low end lost on the kicks, how far the bass is turned and how much that moves
// hit to hit, and after FIX the score now. While learning: the ring fills one step per kick.
class LearnView : public juce::Component
{
public:
    explicit LearnView(Engine& e) : engine(e) {}

    // 60 Hz from the editor: eases the shown values so nothing jumps.
    void tick(bool kickIn, bool autoLocked, bool snap)
    {
        const int state = engine.learnState.load();
        const float k = snap ? 1.f : 0.15f;
        const float score = state == Engine::learnDone ? engine.learnScore.load() : 0.f;
        const float progress = state == Engine::learnRunning ? (float) engine.learnCount.load() / Engine::kLearnHits
                             : state == Engine::learnDone ? 1.f : 0.f;
        const bool showNow = state == Engine::learnDone && autoLocked && engine.afterCount.load() > 0;
        const float now = showNow ? engine.afterScore.load() : 0.f;
        shownScore    += k * (score - shownScore);
        shownProgress += k * (progress - shownProgress);
        shownNow      += k * (now - shownNow);
        if (state != lastState || kickIn != lastKick || showNow != lastShowNow || std::abs(score - shownScore) > 0.05f
            || std::abs(progress - shownProgress) > 0.002f || std::abs(now - shownNow) > 0.05f || snap)
            repaint();
        lastState = state; lastKick = kickIn; lastShowNow = showNow;
    }

    void paint(juce::Graphics& g) override
    {
        using namespace juce;
        using namespace AutoPhasePalette;
        auto r = getLocalBounds().toFloat();
        const int state = engine.learnState.load();

        // ---- ring
        auto ringArea = r.removeFromLeft(juce::jmin(r.getHeight(), 136.f)).withSizeKeepingCentre(juce::jmin(r.getHeight(), 136.f), juce::jmin(r.getHeight(), 136.f)).reduced(4.f);
        const auto centre = ringArea.getCentre();
        const float rad = ringArea.getWidth() * 0.5f - 6.f;
        const float a0 = -MathConstants<float>::pi * 0.75f, span = MathConstants<float>::pi * 1.5f;
        auto arc = [&] (float from, float to, Colour c, float w)
        {
            Path p; p.addCentredArc(centre.x, centre.y, rad, rad, 0.f, a0 + span * from, a0 + span * to, true);
            g.setColour(c); g.strokePath(p, PathStrokeType(w, PathStrokeType::curved, PathStrokeType::rounded));
        };
        arc(0.f, 1.f, edge, 9.f);
        const Colour verdictColour = state != Engine::learnDone ? cyan
                                   : engine.learnLossDb.load() > -0.5f ? green
                                   : engine.learnLossDb.load() > -1.5f ? amber : hot;
        if (state == Engine::learnRunning)
        {
            arc(0.f, juce::jmax(0.001f, shownProgress), cyan.withAlpha(0.85f), 9.f);
        }
        else if (state == Engine::learnDone)
        {
            arc(0.f, juce::jmax(0.001f, shownScore / 100.f), verdictColour, 9.f);
            if (shownNow > 0.5f)   // after FIX: a thin inner ring for now
            {
                Path p; p.addCentredArc(centre.x, centre.y, rad - 12.f, rad - 12.f, 0.f, a0, a0 + span * shownNow / 100.f, true);
                g.setColour(green); g.strokePath(p, PathStrokeType(4.f, PathStrokeType::curved, PathStrokeType::rounded));
            }
        }
        g.setColour(state == Engine::learnDone ? ink : muted);
        g.setFont(Font(FontOptions{}.withHeight(26.f).withStyle("Bold")));
        const String big = state == Engine::learnDone ? String(roundToInt(shownScore)) + "%"
                         : state == Engine::learnRunning ? String(engine.learnCount.load()) + "/" + String(Engine::kLearnHits) : "-";
        g.drawText(big, Rectangle<float>(rad * 2.f, 30.f).withCentre(centre.translated(0.f, -4.f)), Justification::centred);
        g.setColour(muted);
        g.setFont(Font(FontOptions{}.withHeight(10.f).withStyle("Bold")));
        g.drawText("IN PHASE", Rectangle<float>(rad * 2.f, 14.f).withCentre(centre.translated(0.f, 20.f)), Justification::centred);

        // ---- words
        auto t = r.reduced(14.f, 4.f);
        auto line = [&] (const String& s, float h, Colour c, bool bold = true)
        {
            g.setColour(c);
            g.setFont(Font(FontOptions{}.withHeight(h).withStyle(bold ? "Bold" : "Regular")));
            g.drawText(s, t.removeFromTop(h + 7.f), Justification::centredLeft);
        };
        if (state == Engine::learnNone)
        {
            t.removeFromTop(t.getHeight() * 0.5f - 14.f);
            line("NOT LEARNED YET", 15.f, muted);
            return;
        }
        if (state == Engine::learnRunning)
        {
            t.removeFromTop(t.getHeight() * 0.5f - 26.f);
            if (! lastKick) { line("NO KICK ON THE SIDE CHAIN", 15.f, amber); line("LEARNING PAUSED", 12.f, muted); }
            else { line("LEARNING " + String(engine.learnCount.load()) + "/" + String(Engine::kLearnHits), 15.f, cyan);
                   line("BASS UNTOUCHED WHILE LISTENING", 12.f, muted); }
            return;
        }
        const float loss = engine.learnLossDb.load();
        const String verdict = loss > -0.5f ? "ALREADY LINED UP"
                             : loss > -1.5f ? "SOME LOSS - PRESS FIX" : "BIG LOSS - PRESS FIX";
        line(verdict, 15.f, verdictColour);
        if (loss > -0.5f) line("NOTHING TO FIX", 12.f, green);
        line("LOSING " + String(std::abs(loss), 1) + " dB ON THE KICKS", 12.f, ink);
        line("BASS " + String(roundToInt(std::abs(engine.learnOffsetDeg.load()))) + String(CharPointer_UTF8("\xc2\xb0"))
             + " OFF  " + String(CharPointer_UTF8("\xc2\xb1")) + String(roundToInt(engine.learnSpreadDeg.load()))
             + String(CharPointer_UTF8("\xc2\xb0")) + " HIT TO HIT", 12.f, ink);
        if (lastShowNow)
            line("BEFORE " + String(roundToInt(engine.learnScore.load())) + "%   NOW " + String(roundToInt(shownNow)) + "%", 13.f, green);
    }

private:
    Engine& engine;
    float shownScore = 0.f, shownProgress = 0.f, shownNow = 0.f;
    int lastState = -1;
    bool lastKick = false, lastShowNow = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LearnView)
};
