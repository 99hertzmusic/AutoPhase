#include <JuceHeader.h>
#include "../PluginProcessor.h"
#include "../PluginEditor.h"

#include <fstream>

namespace
{
constexpr int kWidth = 860;
constexpr int kHeight = 610;

struct LayoutStats
{
    int visibleComponents = 0;
    int outOfBounds = 0;
    int zeroSized = 0;
};

juce::File getDefaultOutputDir()
{
    return juce::File::getCurrentWorkingDirectory().getChildFile("build").getChildFile("ui_snapshots");
}

juce::File parseOutputDir(int argc, char** argv)
{
    for (int i = 1; i < argc - 1; ++i)
        if (juce::String(argv[i]) == "--out")
            return juce::File(argv[i + 1]);
    return getDefaultOutputDir();
}

void processMessages()
{
    juce::Timer::callPendingTimersSynchronously();
}

LayoutStats scanLayout(juce::Component& component, std::ofstream& report, const juce::String& path)
{
    LayoutStats stats;
    for (auto* child : component.getChildren())
    {
        if (child == nullptr || ! child->isVisible()) continue;
        ++stats.visibleComponents;

        auto childBounds = child->getBounds();
        auto parentBounds = component.getLocalBounds();
        auto childPath = path + "/" + child->getName();
        if (childPath.endsWithChar('/'))
            childPath += child->getComponentID().isNotEmpty() ? child->getComponentID() : juce::String("Component");

        if (childBounds.isEmpty())
        {
            ++stats.zeroSized;
            report << "ZERO_SIZE," << childPath << "," << childBounds.toString() << "\n";
        }
        if (! parentBounds.contains(childBounds))
        {
            ++stats.outOfBounds;
            report << "OUT_OF_BOUNDS," << childPath << ","
                   << "parent=" << parentBounds.toString().toStdString()
                   << ",child=" << childBounds.toString().toStdString() << "\n";
        }

        auto nested = scanLayout(*child, report, childPath);
        stats.visibleComponents += nested.visibleComponents;
        stats.outOfBounds += nested.outOfBounds;
        stats.zeroSized += nested.zeroSized;
    }
    return stats;
}

int countChangedPixels(const juce::Image& image)
{
    if (! image.isValid()) return 0;
    const auto background = image.getPixelAt(0, 0);
    int changed = 0;
    for (int y = 0; y < image.getHeight(); y += 4)
        for (int x = 0; x < image.getWidth(); x += 4)
            if (image.getPixelAt(x, y) != background) ++changed;
    return changed;
}

bool writePng(const juce::Image& image, const juce::File& output)
{
    output.deleteFile();
    if (auto stream = output.createOutputStream())
    {
        juce::PNGImageFormat png;
        return png.writeImageToStream(image, *stream);
    }
    return false;
}

void setParam(AutoPhaseAudioProcessor& p, const char* id, float value)
{
    if (auto* param = p.apvts.getParameter(id))
        param->setValueNotifyingHost(param->convertTo0to1(value));
}

// Feed a 124 bpm kick (sidechain) + moving bass (main) through the processor, ticking the editor
// like its 60 Hz timer would, so the display shows real hits and a rotation.
void runBlocks(AutoPhaseAudioProcessor& p, AutoPhaseAudioProcessorEditor& editor, double seconds, bool withKick)
{
    constexpr double sr = 48000.0;
    constexpr int blockSize = 800;   // = one 60 Hz UI frame
    juce::AudioBuffer<float> buffer(4, blockSize);
    juce::MidiBuffer midi;
    static long long t = 0;
    static double bassPhase = 0.0;
    const double beat = 60.0 / 124.0;
    const double notes[4] = { 55.0, 65.41, 41.2, 49.0 };
    int numBlocks = (int) (seconds * sr / blockSize);
    for (int b = 0; b < numBlocks; ++b)
    {
        for (int i = 0; i < blockSize; ++i, ++t)
        {
            double sec = (double) t / sr, inBeat = std::fmod(sec, beat);
            double f = 55.0 + 125.0 * std::exp(-inBeat / 0.025);
            float kick = withKick ? (float) (0.8 * std::sin(2 * M_PI * f * inBeat) * std::exp(-inBeat / 0.12)) : 0.f;
            bassPhase += 2 * M_PI * notes[(int) (sec / (beat * 1.5)) % 4] / sr;
            float bass = (float) (0.7 * std::sin(bassPhase));
            buffer.setSample(0, i, bass); buffer.setSample(1, i, bass);
            buffer.setSample(2, i, kick); buffer.setSample(3, i, kick);
        }
        p.processBlock(buffer, midi);
        editor.refreshNow();
    }
}

bool captureAt(AutoPhaseAudioProcessorEditor& editor, const juce::String& tag,
              const juce::File& outputDir, std::ofstream& report)
{
    if (auto* ap = dynamic_cast<AutoPhaseAudioProcessor*>(editor.getAudioProcessor()))
    {
        auto& e = ap->getEngine();
        double num = 0, nb = 0, na = 0;
        for (int i = 0; i < Engine::kWavePoints; ++i)
        { double b = e.wvBefore[(size_t) i].load(), a = e.wvAfter[(size_t) i].load(); num += a * b; nb += b * b; na += a * a; }
        report << "READOUT," << tag << ",turned=" << juce::radiansToDegrees(e.uiTarget.load())
               << ",corr_before_after=" << num / std::sqrt(nb * na + 1e-30) << ",hits=" << e.uiHitCount.load() << ",waves=" << e.wvVersion.load() << "\n";
    }
    editor.refreshNow();
    editor.resized();
    editor.repaint();
    processMessages();

    auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f);
    auto output = outputDir.getChildFile("autophase_ui_" + tag + ".png");
    auto changedPixels = countChangedPixels(image);
    auto wrote = writePng(image, output);

    report << "SNAPSHOT," << tag << "," << output.getFullPathName().toStdString() << ","
           << image.getWidth() << "x" << image.getHeight() << ","
           << "changed_sample_pixels=" << changedPixels << ","
           << "write=" << (wrote ? "ok" : "failed") << "\n";

    auto stats = scanLayout(editor, report, tag);
    report << "LAYOUT_SUMMARY," << tag << ","
           << "visible=" << stats.visibleComponents << ","
           << "out_of_bounds=" << stats.outOfBounds << ","
           << "zero_sized=" << stats.zeroSized << "\n";

    return wrote && image.isValid() && changedPixels > 20 && stats.outOfBounds == 0 && stats.zeroSized == 0;
}
}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;

    auto outputDir = parseOutputDir(argc, argv);
    if (! outputDir.createDirectory())
    {
        std::cerr << "Failed to create output directory: " << outputDir.getFullPathName() << "\n";
        return 1;
    }

    auto reportFile = outputDir.getChildFile("autophase_ui_report.csv");
    reportFile.deleteFile();
    std::ofstream report(reportFile.getFullPathName().toStdString());
    report << "type,tag,details_a,details_b,details_c\n";

    AutoPhaseAudioProcessor processor;
    processor.setRateAndBufferSizeDetails(48000.0, 800);
    processor.prepareToPlay(48000.0, 800);

    AutoPhaseAudioProcessorEditor editor(processor);
    editor.setSize(kWidth, kHeight);
    processMessages();

    bool ok = true;

    runBlocks(processor, editor, 0.5, false);
    ok = captureAt(editor, "no_kick", outputDir, report) && ok;

    processor.startLearn();
    runBlocks(processor, editor, 0.5, false);
    ok = captureAt(editor, "learn_no_kick", outputDir, report) && ok;

    runBlocks(processor, editor, 1.6, true);
    ok = captureAt(editor, "learning", outputDir, report) && ok;

    runBlocks(processor, editor, 3.5, true);
    ok = captureAt(editor, "learned", outputDir, report) && ok;

    processor.fix();
    runBlocks(processor, editor, 5.0, true);
    ok = captureAt(editor, "fixed_before_now", outputDir, report) && ok;

    runBlocks(processor, editor, 0.73, true);
    ok = captureAt(editor, "running_later", outputDir, report) && ok;

    setParam(processor, "amount", 50.f);
    runBlocks(processor, editor, 1.5, true);
    ok = captureAt(editor, "amount_50", outputDir, report) && ok;
    setParam(processor, "amount", 100.f);

    setParam(processor, "auto", 0.f);
    runBlocks(processor, editor, 1.5, true);
    ok = captureAt(editor, "auto_off", outputDir, report) && ok;
    setParam(processor, "auto", 1.f);

    runBlocks(processor, editor, 1.5, true);
    runBlocks(processor, editor, 3.0, false);
    ok = captureAt(editor, "kick_stopped", outputDir, report) && ok;

    report.close();

    std::cout << "AutoPhase UI snapshots written to " << outputDir.getFullPathName() << "\n";
    std::cout << "Report: " << reportFile.getFullPathName() << "\n";

    return ok ? 0 : 2;
}
