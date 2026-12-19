#include "DuckCurve.h"

// Positive curve = slow start (bass comes back late), negative = fast start.
float DuckShape::bend(float t, float curve)
{
    if (std::abs(curve) < 1e-4f) return t;
    float k = 1.0f + 6.0f * std::abs(curve);
    return curve > 0 ? std::pow(t, k) : 1.0f - std::pow(1.0f - t, k);
}

float DuckShape::evaluate(float x) const
{
    if (points.empty()) return 1.0f;
    if (x <= points.front().x) return points.front().y;
    for (size_t i = 0; i + 1 < points.size(); ++i)
    {
        const auto& a = points[i];
        const auto& b = points[i + 1];
        if (x < b.x)
        {
            float span = b.x - a.x;
            if (span <= 1e-6f) return b.y;   // vertical step
            return a.y + (b.y - a.y) * bend((x - a.x) / span, a.curve);
        }
    }
    return points.back().y;
}

juce::ValueTree DuckShape::toValueTree() const
{
    juce::ValueTree v("Curve");
    v.setProperty("name", name, nullptr);
    for (auto& p : points)
    {
        juce::ValueTree pt("P");
        pt.setProperty("x", p.x, nullptr);
        pt.setProperty("y", p.y, nullptr);
        pt.setProperty("c", p.curve, nullptr);
        v.appendChild(pt, nullptr);
    }
    return v;
}

DuckShape DuckShape::fromValueTree(const juce::ValueTree& v)
{
    DuckShape s;
    s.name = v.getProperty("name", "Custom").toString();
    for (auto pt : v)
        s.points.push_back({ (float) pt.getProperty("x", 0.0f), (float) pt.getProperty("y", 1.0f),
                             (float) pt.getProperty("c", 0.0f) });
    if (s.points.size() < 2) return preset(0);
    return s;
}

const std::vector<DuckShape::Preset>& DuckShape::presets()
{
    static const std::vector<Preset> list = {
        { "Pump",   { { 0, 0, 0.35f }, { 0.6f, 1, 0 }, { 1, 1, 0 } } },
        { "Step",   { { 0, 0, 0 }, { 0.35f, 0, 0 }, { 0.35f, 1, 0 }, { 1, 1, 0 } } },
        { "Smooth", { { 0, 0, -0.2f }, { 0.12f, 0.15f, 0.25f }, { 0.55f, 1, 0 }, { 1, 1, 0 } } },
        { "Fast",   { { 0, 0, -0.3f }, { 0.25f, 1, 0 }, { 1, 1, 0 } } },
        { "Slow",   { { 0, 0, 0.5f }, { 0.9f, 1, 0 }, { 1, 1, 0 } } },
        { "Linear", { { 0, 0, 0 }, { 1, 1, 0 } } },
        { "Exp",    { { 0, 0, 0.75f }, { 1, 1, 0 } } },
        { "Log",    { { 0, 0, -0.75f }, { 1, 1, 0 } } },
        { "Hold",   { { 0, 0, 0 }, { 0.2f, 0, 0.3f }, { 0.55f, 1, 0 }, { 1, 1, 0 } } },
        { "Gate",   { { 0, 0, 0 }, { 0.15f, 0, 0 }, { 0.15f, 1, 0 }, { 1, 1, 0 } } },
        { "Half",   { { 0, 0.5f, 0.2f }, { 0.5f, 1, 0 }, { 1, 1, 0 } } },
        { "Soft",   { { 0, 0.3f, -0.4f }, { 0.35f, 1, 0 }, { 1, 1, 0 } } },
        { "Tail",   { { 0, 0, 0 }, { 0.3f, 0, -0.5f }, { 0.75f, 1, 0 }, { 1, 1, 0 } } },
    };
    return list;
}

DuckShape DuckShape::preset(int index)
{
    auto& list = presets();
    DuckShape s;
    const auto& pr = list[(size_t) juce::jlimit(0, (int) list.size() - 1, index)];
    s.points = pr.points;
    s.name = pr.name;
    return s;
}
