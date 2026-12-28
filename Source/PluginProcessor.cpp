#include "PluginProcessor.h"
#ifndef AUTOPHASE_DIAG
#include "PluginEditor.h"
#endif

juce::AudioProcessorValueTreeState::ParameterLayout AutoPhaseAudioProcessor::createParameterLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> params;
    // Parameter IDs are new in 0.4 (the duck/space ones are gone), so old sessions load with these
    // defaults; setStateInformation carries an old PHASE OFF over to AUTO off.
    params.push_back(std::make_unique<AudioParameterBool>(ParameterID { "auto", 2 }, "Auto", true));
    params.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "amount", 2 }, "Amount",
        NormalisableRange<float>(0.f, 100.f, 0.1f), 100.f, AudioParameterFloatAttributes().withLabel("%")));
    return { params.begin(), params.end() };
}

AutoPhaseAudioProcessor::AutoPhaseAudioProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)
          .withInput("Kick", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "AutoPhase", createParameterLayout())
{
#if AUTOPHASE_DIAG || AUTOPHASE_UI_TEST
    upgraded.store(true);   // the offline tests run the full plugin; the lock tests switch it off
#else
    setLicenceInfo(licence.check());
    licenceWatcher = std::make_unique<hz::LicenceWatcher>(licence, licenceInfo, [this] (const hz::LicenceInfo& i) { setLicenceInfo(i); });
#endif
}

AutoPhaseAudioProcessor::~AutoPhaseAudioProcessor()
{
    licenceWatcher.reset();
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

    Engine::Settings s;
    s.autoOn = param("auto") > 0.5f && upgraded.load();   // locked: AUTO off = bit-exact passthrough (LEARN still runs)
    s.amount = param("amount") / 100.f;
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
    engine.process(main, kick, numSamples);
    sidechainConnected.store(engine.kickPresent.load());
}

static void setParamFromUi(juce::AudioProcessorValueTreeState& apvts, const char* id, float value)
{
    if (auto* p = apvts.getParameter(id))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(value));
        p->endChangeGesture();
    }
}

void AutoPhaseAudioProcessor::startLearn()
{
    setParamFromUi(apvts, "auto", 0.f);
    engine.learnCount.store(0);
    engine.learnState.store(Engine::learnRunning);
    engine.learnRequest.store(true);
}

void AutoPhaseAudioProcessor::fix()
{
    if (! upgraded.load()) return;
    setParamFromUi(apvts, "auto", 1.f);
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
    state.setProperty("version", "1.0", nullptr);
    auto r = engine.getLearnResult();
    if (r.hits > 0)
    {
        juce::ValueTree learn("Learn");
        learn.setProperty("score", r.score, nullptr);
        learn.setProperty("lossDb", r.lossDb, nullptr);
        learn.setProperty("worstDb", r.worstDb, nullptr);
        learn.setProperty("offsetDeg", r.offsetDeg, nullptr);
        learn.setProperty("spreadDeg", r.spreadDeg, nullptr);
        learn.setProperty("hits", r.hits, nullptr);
        state.appendChild(learn, nullptr);
    }
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

// Old (0.1-0.3) sessions hold duck / space / manual-phase parameters: they are ignored. If the old
// session had PHASE switched off, AUTO starts off so the bass still passes through untouched.
void AutoPhaseAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName(apvts.state.getType())) return;
    auto state = juce::ValueTree::fromXml(*xml);
    state.removeChild(state.getChildWithName("Curve"), nullptr);

    Engine::LearnResult learned;
    if (auto l = state.getChildWithName("Learn"); l.isValid())
    {
        learned.score = l.getProperty("score"); learned.lossDb = l.getProperty("lossDb");
        learned.worstDb = l.getProperty("worstDb"); learned.offsetDeg = l.getProperty("offsetDeg");
        learned.spreadDeg = l.getProperty("spreadDeg"); learned.hits = l.getProperty("hits");
    }
    engine.restoreLearnResult(learned);

    bool hasAuto = false, oldPhaseOff = false;
    for (auto child : state)
    {
        auto id = child.getProperty("id").toString();
        if (id == "auto") hasAuto = true;
        if (id == "phaseOn" && (float) child.getProperty("value") < 0.5f) oldPhaseOff = true;
    }
    for (int i = state.getNumChildren(); --i >= 0;)
    {
        auto id = state.getChild(i).getProperty("id").toString();
        if (id != "auto" && id != "amount") state.removeChild(i, nullptr);   // incl. Learn (kept in the engine)
    }
    apvts.replaceState(state);
    if (! hasAuto)
        if (auto* p = apvts.getParameter("auto"))
            p->setValueNotifyingHost(oldPhaseOff ? 0.f : 1.f);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AutoPhaseAudioProcessor();
}
