#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <vector>

// The drawn ducking shape over one cycle (x 0..1 = one Rate length after the kick, y 0..1 = bass
// gain, 0 = silent). Edited on the message thread; the audio thread only reads a lookup table.
struct DuckShape
{
    struct Point { float x = 0, y = 0, curve = 0; };   // curve bends the segment to the NEXT point, -1..1
    std::vector<Point> points;
    juce::String name = "Custom";

    float evaluate(float x) const;
    static float bend(float t, float curve);

    juce::ValueTree toValueTree() const;
    static DuckShape fromValueTree(const juce::ValueTree&);

    struct Preset { const char* name; std::vector<Point> points; };
    static const std::vector<Preset>& presets();
    static DuckShape preset(int index);
};

// Double-buffered lookup table. The editor publishes, the audio thread reads whichever is current.
struct CurveLUT
{
    static constexpr int size = 1024;
    using Table = std::array<float, size + 1>;

    CurveLUT() { publish(DuckShape::preset(0)); }

    void publish(const DuckShape& shape)
    {
        int w = 1 - active.load(std::memory_order_acquire);
        for (int i = 0; i <= size; ++i)
            tables[(size_t) w][(size_t) i] = juce::jlimit(0.0f, 1.0f, shape.evaluate((float) i / (float) size));
        active.store(w, std::memory_order_release);
    }

    const float* get() const { return tables[(size_t) active.load(std::memory_order_acquire)].data(); }

    static float lookup(const float* t, float x)
    {
        float p = juce::jlimit(0.0f, 1.0f, x) * (float) size;
        int i = juce::jmin((int) p, size - 1);
        float f = p - (float) i;
        return t[i] + f * (t[i + 1] - t[i]);
    }

private:
    std::array<Table, 2> tables {};
    std::atomic<int> active { 0 };
};
