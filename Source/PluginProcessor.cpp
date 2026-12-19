#include "PluginProcessor.h"
#ifndef AUTOPHASE_DIAG
#include "PluginEditor.h"
#endif

const juce::StringArray& AutoPhaseAudioProcessor::rateNames()
{
    static const juce::StringArray names { "1/16", "1/8", "1/4", "1/2", "1 bar" };
    return names;
}

double AutoPhaseAudioProcessor::rateBeats(int index)
{
    static const double beats[] = { 0.25, 0.5, 1.0, 2.0, 4.0 };
    return beats[juce::jlimit(0, 4, index)];
}

juce::AudioProcessorValueTreeState::ParameterLayout AutoPhaseAudioProcessor::createParameterLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> params;
    auto hz = AudioParameterFloatAttributes().withLabel("Hz");

    // ---- SIMPLE: one knob. The duck follows the kick, phase AUTO, space - all scaled by FIX.
    params.push_back(std::make_unique<AudioParameterChoice>(ParameterID { "mode", 1 }, "Mode",
        StringArray { "Simple", "Advanced" }, 0));
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "fix", 1 }, "Fix",
        NormalisableRange<float>(0.f, 100.f, 0.1f), 100.f, AudioParameterFloatAttributes().withLabel("%")));
    params.push_back(std::make_unique<AudioParameterBool>(ParameterID { "subOnly", 1 }, "Sub Only", true));

    // ---- DUCK
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "duckDepth", 1 }, "Duck Depth",
        NormalisableRange<float>(0.f, 100.f, 0.1f), 100.f, AudioParameterFloatAttributes().withLabel("%")));
    // Short fade that finishes at the hit, so the cut doesn't click.
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "duckClick", 1 }, "Click",
        NormalisableRange<float>(0.f, (float) Engine::kMaxClickMs, 0.1f), 2.f, AudioParameterFloatAttributes().withLabel("ms")));
    params.push_back(std::make_unique<AudioParameterChoice>(ParameterID { "duckRate", 1 }, "Rate", rateNames(), 2));
    params.push_back(std::make_unique<AudioParameterChoice>(ParameterID { "duckTarget", 1 }, "Duck",
        StringArray { "Full", "Sub", "Band" }, 1));
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "duckSplit", 1 }, "Split",
        NormalisableRange<float>(30.f, 300.f, 1.f, 0.5f), 90.f, hz));
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "bandLo", 1 }, "Band Low",
        NormalisableRange<float>(20.f, 1000.f, 1.f, 0.4f), 20.f, hz));
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "bandHi", 1 }, "Band High",
        NormalisableRange<float>(40.f, 2000.f, 1.f, 0.4f), 200.f, hz));
    params.push_back(std::make_unique<AudioParameterBool>(ParameterID { "quantize", 1 }, "Quantize", true));

    // ---- PHASE
    params.push_back(std::make_unique<AudioParameterBool>(ParameterID { "phaseOn", 1 }, "Phase", true));
    params.push_back(std::make_unique<AudioParameterChoice>(ParameterID { "phaseMode", 1 }, "Phase Mode",
        StringArray { "Auto", "Manual" }, 0));
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "phaseAngle", 1 }, "Phase Angle",
        NormalisableRange<float>(-180.f, 180.f, 1.f), 0.f, AudioParameterFloatAttributes().withLabel("deg")));
    // Which part of the low end gets lined up: the analysis listens below this.
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "focus", 1 }, "Focus",
        NormalisableRange<float>(40.f, 300.f, 1.f, 0.5f), 150.f, hz));
    // How much of each kick hit is lined up (long enough to cover the body, not just the click),
    // and the shortest gap between two kicks.
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "kickLength", 1 }, "Kick Length",
        NormalisableRange<float>(40.f, (float) Engine::kMaxWindowMs, 1.f), 150.f,
        AudioParameterFloatAttributes().withLabel("ms")));
    // How quiet a kick hit can be (relative to the loudest recent hit) and still trigger.
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "sensitivity", 1 }, "Sensitivity",
        NormalisableRange<float>(-40.f, -6.f, 0.5f), -24.f, AudioParameterFloatAttributes().withLabel("dB")));

    // ---- SPACE
    params.push_back(std::make_unique<AudioParameterBool>(ParameterID { "spaceOn", 1 }, "Space", true));
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "spaceAmount", 1 }, "Space Amount",
        NormalisableRange<float>(0.f, 18.f, 0.1f), 6.f, AudioParameterFloatAttributes().withLabel("dB")));

    return { params.begin(), params.end() };
}

AutoPhaseAudioProcessor::AutoPhaseAudioProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)
          .withInput("Kick", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "AutoPhase", createParameterLayout())
{
    setShape(shape);
}

bool AutoPhaseAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto mono = juce::AudioChannelSet::mono(), stereo = juce::AudioChannelSet::stereo();
    auto out = layouts.getMainOutputChannelSet();
    if (out != mono && out != stereo) return false;
    if (layouts.getMainInputChannelSet() != out) return false;

    auto sc = layouts.getChannelSet(true, 1);
    return sc == mono || sc == stereo || sc.isDisabled();
}

void AutoPhaseAudioProcessor::setShape(const DuckShape& s)
{
    shape = s;
    engine.curve.publish(shape);
}

void AutoPhaseAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    engine.prepare(sampleRate, getMainBusNumOutputChannels());
    kickMonoSize = juce::jmax(1, samplesPerBlock);
    kickMono.allocate((size_t) kickMonoSize, true);
    setLatencySamples(engine.getLatencySamples());
}

void AutoPhaseAudioProcessor::releaseResources() {}

void AutoPhaseAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    auto param = [this] (const char* id) { return apvts.getRawParameterValue(id)->load(); };

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto bpm = pos->getBpm(); bpm.hasValue() && *bpm > 20.0)
                lastBpm.store(*bpm);

    Engine::Settings s;
    s.duckDepth    = param("duckDepth") / 100.f;
    s.clickMs      = param("duckClick");
    s.cycleSeconds = (float) (rateBeats((int) param("duckRate")) * 60.0 / lastBpm.load());
    s.target       = (Engine::DuckTarget) (int) param("duckTarget");
    s.splitHz      = param("duckSplit");
    s.bandLoHz     = param("bandLo");
    s.bandHiHz     = param("bandHi");
    s.phaseOn      = param("phaseOn") > 0.5f;
    s.phaseAuto    = param("phaseMode") < 0.5f;
    s.manualAngle  = juce::degreesToRadians(param("phaseAngle"));
    s.focusHz      = param("focus");
    s.windowMs     = param("kickLength");
    s.sensitivityDb = param("sensitivity");
    s.spaceOn      = param("spaceOn") > 0.5f;
    s.spaceDb      = param("spaceAmount");
    if (param("mode") < 0.5f)   // Simple
    {
        const float fix = param("fix") / 100.f;
        s.autoDuck    = true;
        s.duckDepth   = fix;
        s.clickMs     = 2.f;
        s.target      = param("subOnly") > 0.5f ? Engine::DuckTarget::sub : Engine::DuckTarget::full;
        s.splitHz     = kSimpleSplitHz;
        s.phaseOn     = fix > 0.f;
        s.phaseAuto   = true;
        s.focusHz     = 150.f;
        s.windowMs    = (float) Engine::kMaxWindowMs;   // the whole kick, so the duck follows all of it
        s.spaceOn     = fix > 0.f;
        s.spaceDb     = 6.f * fix;
    }
    engine.setSettings(s);

    auto main = getBusBuffer(buffer, true, 0);
    auto side = getBusCount(true) > 1 ? getBusBuffer(buffer, true, 1) : juce::AudioBuffer<float>();
    const int scCh = side.getNumChannels();

    const float* kick = nullptr;
    if (scCh > 0)
    {
        if (numSamples > kickMonoSize)   // hosts may exceed the prepared block size
        {
            kickMonoSize = numSamples;
            kickMono.allocate((size_t) kickMonoSize, true);
        }
        juce::FloatVectorOperations::copy(kickMono.get(), side.getReadPointer(0), numSamples);
        for (int c = 1; c < scCh; ++c)
            juce::FloatVectorOperations::add(kickMono.get(), side.getReadPointer(c), numSamples);
        if (scCh > 1)
            juce::FloatVectorOperations::multiply(kickMono.get(), 1.0f / (float) scCh, numSamples);
        kick = kickMono.get();
    }
    sidechainConnected.store(scCh > 0 && engine.uiKickLevel.load() > 1e-4f);

    engine.process(main, kick, numSamples);
}

juce::AudioProcessorEditor* AutoPhaseAudioProcessor::createEditor()
{
#ifndef AUTOPHASE_DIAG
    return new AutoPhaseAudioProcessorEditor(*this);
#else
    return nullptr;
#endif
}

void AutoPhaseAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.removeChild(state.getChildWithName("Curve"), nullptr);
    state.appendChild(shape.toValueTree(), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void AutoPhaseAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
        if (xml->hasTagName(apvts.state.getType()))
        {
            auto state = juce::ValueTree::fromXml(*xml);
            auto curveTree = state.getChildWithName("Curve");
            if (curveTree.isValid())
            {
                setShape(DuckShape::fromValueTree(curveTree));
                shapeVersion.fetch_add(1);
            }
            state.removeChild(curveTree, nullptr);
            apvts.replaceState(state);
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AutoPhaseAudioProcessor();
}
