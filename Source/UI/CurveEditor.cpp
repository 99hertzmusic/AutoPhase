#include "CurveEditor.h"
#include "AutoPhaseLookAndFeel.h"

using namespace AutoPhasePalette;

CurveEditor::CurveEditor(AutoPhaseAudioProcessor& p) : processor(p), shape(p.getShape())
{
    setRepaintsOnMouseActivity(false);
}

juce::Rectangle<float> CurveEditor::plot() const { return getLocalBounds().toFloat().reduced(14.f, 12.f); }

juce::Rectangle<float> CurveEditor::kickLane() const
{
    auto r = plot();
    return r.removeFromTop(r.getHeight() * 0.28f);
}

juce::Rectangle<float> CurveEditor::bassLane() const
{
    auto r = plot();
    r.removeFromTop(r.getHeight() * 0.28f + 8.f);
    return r;
}

juce::Point<float> CurveEditor::toScreen(float x, float y) const
{
    auto b = bassLane();
    return { b.getX() + x * b.getWidth(), b.getBottom() - y * b.getHeight() };
}

float CurveEditor::toX(float px) const { auto b = bassLane(); return juce::jlimit(0.f, 1.f, (px - b.getX()) / b.getWidth()); }
float CurveEditor::toY(float py) const { auto b = bassLane(); return juce::jlimit(0.f, 1.f, (b.getBottom() - py) / b.getHeight()); }

juce::Point<float> CurveEditor::handlePos(int s) const
{
    const auto& a = shape.points[(size_t) s];
    const auto& b = shape.points[(size_t) s + 1];
    float mx = 0.5f * (a.x + b.x);
    float my = a.y + (b.y - a.y) * DuckShape::bend(0.5f, a.curve);
    return toScreen(mx, my);
}

int CurveEditor::pointAt(juce::Point<float> pos) const
{
    for (int i = 0; i < (int) shape.points.size(); ++i)
        if (toScreen(shape.points[(size_t) i].x, shape.points[(size_t) i].y).getDistanceFrom(pos) < 9.f) return i;
    return -1;
}

int CurveEditor::handleAt(juce::Point<float> pos) const
{
    for (int s = 0; s + 1 < (int) shape.points.size(); ++s)
    {
        const auto& a = shape.points[(size_t) s];
        const auto& b = shape.points[(size_t) s + 1];
        if (b.x - a.x < 0.03f || std::abs(b.y - a.y) < 0.02f) continue;   // steps and flats can't bend
        if (handlePos(s).getDistanceFrom(pos) < 8.f) return s;
    }
    return -1;
}

int CurveEditor::segmentAt(float x) const
{
    for (int s = 0; s + 1 < (int) shape.points.size(); ++s)
        if (x >= shape.points[(size_t) s].x && x <= shape.points[(size_t) s + 1].x) return s;
    return -1;
}

void CurveEditor::commit()
{
    shape.name = "Custom";
    processor.setShape(shape);
    if (onEdited) onEdited();
    repaint();
}

void CurveEditor::mouseMove(const juce::MouseEvent& e)
{
    int hp = pointAt(e.position), hh = hp < 0 ? handleAt(e.position) : -1;
    if (hp != hoverPoint || hh != hoverHandle) { hoverPoint = hp; hoverHandle = hh; repaint(); }
    setMouseCursor(hp >= 0 || hh >= 0 ? juce::MouseCursor::DraggingHandCursor
                   : bassLane().contains(e.position) ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void CurveEditor::mouseDown(const juce::MouseEvent& e)
{
    drag = Drag::none;
    if ((dragIndex = pointAt(e.position)) >= 0) { drag = Drag::point; return; }
    if ((dragIndex = handleAt(e.position)) >= 0)
    {
        drag = Drag::bend;
        dragStartY = e.position.y;
        dragStartCurve = shape.points[(size_t) dragIndex].curve;
        return;
    }
    if (bassLane().expanded(0, 6).contains(e.position) && (dragIndex = segmentAt(toX(e.position.x))) >= 0)
    {
        drag = Drag::level;   // move this whole level/step
        dragStartY = e.position.y;
        dragStartA = shape.points[(size_t) dragIndex].y;
        dragStartB = shape.points[(size_t) dragIndex + 1].y;
    }
}

void CurveEditor::mouseDrag(const juce::MouseEvent& e)
{
    auto& pts = shape.points;
    if (drag == Drag::point)
    {
        auto& p = pts[(size_t) dragIndex];
        p.y = toY(e.position.y);
        if (dragIndex > 0 && dragIndex < (int) pts.size() - 1)   // the ends stay at the cycle's edges
            p.x = juce::jlimit(pts[(size_t) dragIndex - 1].x, pts[(size_t) dragIndex + 1].x, snap(toX(e.position.x)));
    }
    else if (drag == Drag::bend)
    {
        const auto& a = pts[(size_t) dragIndex];
        const auto& b = pts[(size_t) dragIndex + 1];
        float dy = (e.position.y - dragStartY) / bassLane().getHeight() * 2.5f;
        // Dragging down sags the line whichever way it slopes
        pts[(size_t) dragIndex].curve = juce::jlimit(-1.f, 1.f, dragStartCurve + (b.y > a.y ? dy : -dy));
    }
    else if (drag == Drag::level)
    {
        float dy = -(e.position.y - dragStartY) / bassLane().getHeight();
        pts[(size_t) dragIndex].y = juce::jlimit(0.f, 1.f, dragStartA + dy);
        pts[(size_t) dragIndex + 1].y = juce::jlimit(0.f, 1.f, dragStartB + dy);
    }
    else return;
    commit();
}

void CurveEditor::mouseUp(const juce::MouseEvent&) { drag = Drag::none; }

void CurveEditor::mouseDoubleClick(const juce::MouseEvent& e)
{
    auto& pts = shape.points;
    int hit = pointAt(e.position);
    if (hit > 0 && hit < (int) pts.size() - 1)
        pts.erase(pts.begin() + hit);
    else if (hit < 0 && bassLane().contains(e.position))
    {
        DuckShape::Point np { snap(toX(e.position.x)), toY(e.position.y), 0.f };
        auto it = std::upper_bound(pts.begin(), pts.end(), np.x, [] (float x, const DuckShape::Point& p) { return x < p.x; });
        if (it == pts.begin()) it = pts.begin() + 1;
        pts.insert(it, np);
    }
    else return;
    commit();
}

void CurveEditor::paint(juce::Graphics& g)
{
    using namespace juce;
    auto& e = processor.getEngine();
    auto area = getLocalBounds().toFloat();

    g.setColour(bg.brighter(0.04f));
    g.fillRoundedRectangle(area, 8.f);
    g.setColour(edge);
    g.drawRoundedRectangle(area.reduced(0.5f), 8.f, 1.f);

    auto kl = kickLane(), bl = bassLane();

    // 1/16 grid across both lanes, beats stronger
    for (int i = 1; i < 16; ++i)
    {
        float x = bl.getX() + bl.getWidth() * (float) i / 16.f;
        g.setColour(edge.withAlpha(i % 4 == 0 ? 0.9f : 0.35f));
        g.drawVerticalLine((int) x, kl.getY(), bl.getBottom());
    }

    // Waveforms from the last cycle as heard: mirrored peak bars
    const int nb = Engine::kTimelineBins;
    auto drawLane = [&] (Rectangle<float> lane, auto& bins, Colour c, float scale)
    {
        Path p;
        float mid = lane.getCentreY(), half = lane.getHeight() * 0.48f;
        p.startNewSubPath(lane.getX(), mid);
        for (int i = 0; i < nb; ++i)
            p.lineTo(lane.getX() + lane.getWidth() * (float) i / (float) (nb - 1), mid - half * jmin(1.f, bins[(size_t) i].load() * scale));
        for (int i = nb - 1; i >= 0; --i)
            p.lineTo(lane.getX() + lane.getWidth() * (float) i / (float) (nb - 1), mid + half * jmin(1.f, bins[(size_t) i].load() * scale));
        p.closeSubPath();
        g.setColour(c);
        g.fillPath(p);
    };
    float kickPeak = 1e-4f, bassPeak = 1e-4f;
    for (int i = 0; i < nb; ++i)
    {
        kickPeak = jmax(kickPeak, e.tlKick[(size_t) i].load());
        bassPeak = jmax(bassPeak, e.tlBassIn[(size_t) i].load());
    }
    drawLane(kl, e.tlKick, amber.withAlpha(0.75f), 1.f / kickPeak);
    drawLane(bl, e.tlBassIn, muted.withAlpha(0.18f), 1.f / bassPeak);   // before the duck
    drawLane(bl, e.tlBassOut, cyan.withAlpha(0.35f), 1.f / bassPeak);   // as heard

    // Lane labels on a small backing so the waveforms never hide them
    g.setFont(Font(FontOptions{}.withHeight(9.5f).withStyle("Bold")));
    for (auto [name, lane] : { std::pair<const char*, Rectangle<float>> { "KICK", kl }, { "BASS", bl } })
    {
        auto tag = Rectangle<float>(lane.getX() + 4.f, lane.getY() + 2.f, 34.f, 14.f);
        g.setColour(bg.withAlpha(0.75f));
        g.fillRoundedRectangle(tag, 3.f);
        g.setColour(muted);
        g.drawText(name, tag, Justification::centred);
    }

    // The curve: filled underneath like Kickstart, crisp line on top
    Path line, fill;
    const int steps = 256;
    for (int i = 0; i <= steps; ++i)
    {
        float x = (float) i / steps;
        auto pt = toScreen(x, shape.evaluate(x));
        if (i == 0) { line.startNewSubPath(pt); fill.startNewSubPath(bl.getX(), bl.getBottom()); }
        line.lineTo(pt); fill.lineTo(pt);
    }
    // Steps (two points at the same x) need their vertical edge drawn explicitly
    fill.lineTo(bl.getRight(), bl.getBottom());
    fill.closeSubPath();
    ColourGradient grad(cyan.withAlpha(0.30f), bl.getX(), bl.getY(), cyan.withAlpha(0.03f), bl.getX(), bl.getBottom(), false);
    g.setGradientFill(grad);
    g.fillPath(fill);
    g.setColour(hot);
    g.strokePath(line, PathStrokeType(2.4f, PathStrokeType::curved, PathStrokeType::rounded));

    // Bend handles + points
    for (int s = 0; s + 1 < (int) shape.points.size(); ++s)
    {
        const auto& a = shape.points[(size_t) s];
        const auto& b = shape.points[(size_t) s + 1];
        if (b.x - a.x < 0.03f || std::abs(b.y - a.y) < 0.02f) continue;
        auto h = handlePos(s);
        g.setColour((s == hoverHandle ? hot : muted).withAlpha(0.9f));
        g.drawEllipse(Rectangle<float>(9.f, 9.f).withCentre(h), 1.5f);
    }
    for (int i = 0; i < (int) shape.points.size(); ++i)
    {
        auto pt = toScreen(shape.points[(size_t) i].x, shape.points[(size_t) i].y);
        float d = i == hoverPoint ? 13.f : 10.f;
        g.setColour(bg);
        g.fillEllipse(Rectangle<float>(d, d).withCentre(pt));
        g.setColour(hot);
        g.drawEllipse(Rectangle<float>(d, d).withCentre(pt), 2.f);
    }

    // Playhead riding the curve
    float ph = e.tlPlayhead.load();
    if (ph < 0.999f)
    {
        float x = bl.getX() + ph * bl.getWidth();
        g.setColour(ink.withAlpha(0.35f));
        g.drawVerticalLine((int) x, kl.getY(), bl.getBottom());
        auto dot = toScreen(ph, shape.evaluate(ph));
        g.setColour(hot.withAlpha(0.25f));
        g.fillEllipse(Rectangle<float>(22.f, 22.f).withCentre(dot));
        g.setColour(ink);
        g.fillEllipse(Rectangle<float>(9.f, 9.f).withCentre(dot));
    }
}
