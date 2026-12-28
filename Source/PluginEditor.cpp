#include "PluginEditor.h"
#define HZ_ACCENT 0xff00c8ff   // AutoPhase cyan
#include "UI/Look.h"

using namespace AutoPhasePalette;

namespace
{
void configureCaption(juce::Label& l, const juce::String& text)
{
    l.setText(text, juce::dontSendNotification);
    l.setJustificationType(juce::Justification::centred);
    l.setFont(juce::Font(juce::FontOptions{}.withHeight(10.f).withStyle("Bold")));
    l.setColour(juce::Label::textColourId, muted);
}

void configureValue(juce::Label& l, float size, juce::Colour c)
{
    l.setJustificationType(juce::Justification::centred);
    l.setFont(juce::Font(juce::FontOptions{}.withHeight(size).withStyle("Bold")));
    l.setColour(juce::Label::textColourId, c);
}

constexpr int kWidth = 860, kHeight = 610;

hzui::LicenceHost hostFor(AutoPhaseAudioProcessor& p)
{
    hzui::LicenceHost h;
    h.licence = &p.licence;
    h.info = [&p] { return p.licenceInfo; };
    h.setInfo = [&p] (const hz::LicenceInfo& i) { p.setLicenceInfo(i); };
    h.title = "AUTOPHASE";
    h.features = { "FIX: the bass turns on every kick so they push together",
                   "BEFORE / NOW: how in phase it was, and how it is now",
                   "AUTO + AMOUNT: keep it locked, choose how far",
                   "Every future upgrade feature" };
    h.buyUrl = aph::buyUrl;
    return h;
}
}

AutoPhaseAudioProcessorEditor::AutoPhaseAudioProcessorEditor(AutoPhaseAudioProcessor& p)
    : AudioProcessorEditor(&p), processor(p), waveView(p.getEngine()), learnView(p.getEngine()), proPanel(hostFor(p))
{
    setLookAndFeel(&laf);
    addAndMakeVisible(waveView);
    addAndMakeVisible(learnView);

    learnButton.onClick = [this] { processor.startLearn(); };
    fixButton.onClick   = [this]
    {
        if (fixLocked()) { openPro("FIX IS PART OF THE UPGRADE. LEARN STAYS FREE"); return; }
        processor.fix();
    };
    addAndMakeVisible(learnButton);
    addAndMakeVisible(fixButton);

    // AUTO is driven by hand (not a ButtonAttachment) so a locked click never changes the parameter.
    autoButton.onClick = [this]
    {
        if (fixLocked()) { openPro("AUTO IS PART OF THE UPGRADE. LEARN STAYS FREE"); return; }
        if (auto* prm = processor.apvts.getParameter("auto"))
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost(prm->getValue() > 0.5f ? 0.f : 1.f);
            prm->endChangeGesture();
        }
    };
    addAndMakeVisible(autoButton);

    amountSlider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    amountSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    amountAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(processor.apvts, "amount", amountSlider);
    amountSlider.onLockedClick = [this] { openPro("AMOUNT IS PART OF THE UPGRADE. LEARN STAYS FREE"); };
    addAndMakeVisible(amountSlider);

    configureCaption(amountCap, "AMOUNT");
    configureValue(amountVal, 18.f, ink);
    for (auto* l : { &amountCap, &amountVal })
        addAndMakeVisible(l);

    latencyLabel.setJustificationType(juce::Justification::centred);
    latencyLabel.setFont(juce::Font(juce::FontOptions{}.withHeight(10.f)));
    latencyLabel.setColour(juce::Label::textColourId, muted.withAlpha(0.8f));
    addAndMakeVisible(latencyLabel);

    licenceButton.onClick = [this] { openPro({}); };
    licenceButton.setTooltip("Free: LEARN tells you how in phase the kick and bass are. The upgrade adds FIX, AUTO and AMOUNT.");
    addAndMakeVisible(licenceButton);
    proLaf = std::make_unique<hzui::HardwareLookAndFeel>();
    proPanel.setLookAndFeel(proLaf.get());
    proPanel.onLicenceChanged = [this] { timerCallback(); repaint(); };
    addChildComponent(proPanel);

    setSize(kWidth, kHeight);
    timerCallback();
    startTimerHz(60);
}

AutoPhaseAudioProcessorEditor::~AutoPhaseAudioProcessorEditor()
{
    proPanel.setLookAndFeel(nullptr);
    setLookAndFeel(nullptr);
}

void AutoPhaseAudioProcessorEditor::updateLicenceButton()
{
    const auto& li = processor.licenceInfo;
    const auto t = li.kind == hz::LicenceInfo::none || li.kind == hz::LicenceInfo::invalid ? juce::String("UNLOCK FIX: 7-DAY FREE TRIAL")
                                                                                         : li.buttonText();
    const bool warn = li.kind == hz::LicenceInfo::trialExpired || li.kind == hz::LicenceInfo::needsActivation;
    if (licenceButton.getButtonText() != t || (bool) licenceButton.getProperties()["warn"] != warn)
    {
        licenceButton.setButtonText(t);
        licenceButton.getProperties().set("warn", warn);
        licenceButton.setColour(juce::TextButton::textColourOffId, warn ? amber : li.unlocked() ? muted : cyan);
        resized();
    }
}

// Padlocks on everything the upgrade adds (always visible, no hover).
void AutoPhaseAudioProcessorEditor::paintOverChildren(juce::Graphics& g)
{
    if (! fixLocked() || proPanel.isVisible()) return;
    auto lockOn = [&g] (juce::Rectangle<int> b)
    {
        hzui::padlock(g, juce::Rectangle<float>((float) b.getRight() - 17.f, (float) b.getY() + 5.f, 10.f, 12.f), amber);
    };
    lockOn(fixButton.getBounds());
    lockOn(autoButton.getBounds());
    auto kb = amountSlider.getBounds().toFloat();
    hzui::padlock(g, juce::Rectangle<float>(kb.getCentreX() - 7.f, kb.getCentreY() - 9.f, 14.f, 17.f), amber);
}

void AutoPhaseAudioProcessorEditor::timerCallback()
{
    if (const int v = processor.licenceVersion.load(); v != seenLicenceVersion)
    {
        seenLicenceVersion = v;
        proPanel.licenceChanged();
        amountSlider.setLockedShown(fixLocked());
        updateLicenceButton();
        repaint();
    }
    auto& e = processor.getEngine();
    waveView.refresh();

    const bool nowIn = processor.isSidechainConnected();
    if (nowIn != kickIn) { kickIn = nowIn; repaint(headerArea); }

    // Smooth, not blocky: readouts ease towards the latest hit.
    const float targetAngle = e.uiTarget.load(), targetGain = e.uiHitGainDb.load(), lock = e.uiLock.load();
    const float k = snapReadouts ? 1.f : 0.18f;
    shownAngle += k * std::remainder(juce::radiansToDegrees(targetAngle) - shownAngle, 360.f);   // degrees, the short way round
    shownAngle = std::remainder(shownAngle, 360.f);
    shownGain  += k * (targetGain - shownGain);
    shownLock  += k * (lock - shownLock);

    const bool active = shownLock > 0.02f && e.uiHitCount.load() > 0;
    auto sign = [] (float v) { return (v >= 0.f ? "+" : "-") + juce::String(std::abs(v), 1); };
    if (active)
        waveView.setReadout("BASS TURNED " + juce::String(juce::roundToInt(shownAngle)) + juce::String(juce::CharPointer_UTF8("\xc2\xb0"))
                            + "   LOW END " + sign(shownGain) + " dB", cyan);
    else
        waveView.setReadout(processor.isSidechainConnected() ? "BASS UNTOUCHED" : "", muted);

    learnView.tick(kickIn, lock > 0.5f, snapReadouts || k >= 1.f);
    const int ls = e.learnState.load();
    learnButton.setButtonText(ls == Engine::learnRunning ? "LEARNING" : ls == Engine::learnDone ? "LEARN AGAIN" : "LEARN");
    const bool locked = fixLocked();
    const bool autoRuns = processor.apvts.getRawParameterValue("auto")->load() > 0.5f && ! locked;
    fixButton.setEnabled(locked || (ls == Engine::learnDone && ! autoRuns));   // locked: a click opens the upgrade
    fixButton.setButtonText(ls == Engine::learnDone && autoRuns ? "FIXED" : "FIX");
    autoButton.setToggleState(autoRuns, juce::dontSendNotification);

    snapReadouts = false;
    amountVal.setText(juce::String(juce::roundToInt((float) amountSlider.getValue())) + "%", juce::dontSendNotification);
    latencyLabel.setText("LATENCY " + juce::String(juce::roundToInt(1000.0 * processor.getLatencySamples()
                                                                   / juce::jmax(1.0, processor.getSampleRate()))) + " MS",
                         juce::dontSendNotification);
}

void AutoPhaseAudioProcessorEditor::drawLogo(juce::Graphics& g, juce::Rectangle<int> area)
{
    g.setFont(juce::Font(juce::FontOptions{}.withHeight(24.f).withStyle("Bold")));
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(g.getCurrentFont(), "Auto", 0.0f, 0.0f);
    int autoW = (int) std::ceil(glyphs.getBoundingBox(0, glyphs.getNumGlyphs(), true).getWidth());
    g.setColour(ink);
    g.drawText("Auto", area.getX(), area.getY(), autoW + 6, area.getHeight(), juce::Justification::centredLeft);
    g.setColour(cyan);
    g.drawText("Phase", area.getX() + autoW, area.getY(), area.getWidth() - autoW,
               area.getHeight(), juce::Justification::centredLeft);
}

void AutoPhaseAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(bg);
    auto bounds = getLocalBounds().toFloat().reduced(8.f);
    g.setColour(panel);
    g.fillRoundedRectangle(bounds, 10.f);
    g.setColour(edge);
    g.drawRoundedRectangle(bounds, 10.f, 1.f);

    auto header = headerArea;
    drawLogo(g, header.removeFromLeft(150));
    g.setColour(muted.withAlpha(0.7f));
    g.setFont(juce::Font(juce::FontOptions{}.withHeight(11.f)));
    g.drawText("v" + juce::String(ProjectInfo::versionString) + " | 99Hertz", header.removeFromLeft(140), juce::Justification::centredLeft);

    // Kick status pill
    auto pill = statusArea.toFloat();
    const auto c = kickIn ? green : amber;
    g.setColour(c.withAlpha(0.14f));
    g.fillRoundedRectangle(pill, pill.getHeight() * 0.5f);
    g.setColour(c.withAlpha(0.8f));
    g.drawRoundedRectangle(pill.reduced(0.5f), pill.getHeight() * 0.5f, 1.f);
    g.setColour(c);
    g.fillEllipse(pill.withWidth(pill.getHeight()).reduced(9.f).translated(4.f, 0.f));
    g.setFont(juce::Font(juce::FontOptions{}.withHeight(12.f).withStyle("Bold")));
    g.drawText(kickIn ? "KICK IN: SIDE CHAIN" : "NO KICK", pill.withTrimmedLeft(pill.getHeight()), juce::Justification::centredLeft);

    g.setColour(panel2);
    g.fillRoundedRectangle(panelArea.toFloat(), 8.f);
    g.setColour(edge);
    g.drawRoundedRectangle(panelArea.toFloat().reduced(0.5f), 8.f, 1.f);
    for (auto& d : dividers)
        g.drawVerticalLine(d.getX(), (float) d.getY(), (float) d.getBottom());
}

void AutoPhaseAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced(20);
    auto header = area.removeFromTop(40);
    headerArea = header;
    statusArea = header.removeFromRight(196).withSizeKeepingCentre(196, 28);
    header.removeFromRight(10);
    {
        const int w = juce::jmin(header.getWidth() - 300, (int) std::ceil(hzui::textWidth(laf.getTextButtonFont(licenceButton, 28), licenceButton.getButtonText())) + 36);
        licenceButton.setBounds(header.removeFromRight(juce::jmax(80, w)).withSizeKeepingCentre(juce::jmax(80, w), 28));
    }
    proPanel.setBounds(getLocalBounds());

    area.removeFromTop(6);
    latencyLabel.setBounds(area.removeFromBottom(16));
    waveView.setBounds(area.removeFromTop(300));
    area.removeFromTop(12);
    panelArea = area;

    auto r = area.reduced(14, 12);
    // LEARN / FIX | where it already is | AUTO + AMOUNT
    auto left = r.removeFromLeft(140);
    auto right = r.removeFromRight(214);
    dividers[0] = { left.getRight() + 6, r.getY() + 6, 1, r.getHeight() - 12 };
    dividers[1] = { right.getX() - 6, r.getY() + 6, 1, r.getHeight() - 12 };
    r.reduce(14, 0);

    auto buttons = left.withSizeKeepingCentre(128, 92);
    learnButton.setBounds(buttons.removeFromTop(42));
    buttons.removeFromTop(8);
    fixButton.setBounds(buttons.removeFromTop(42));

    learnView.setBounds(r);

    auto autoCol = right.removeFromLeft(96);
    autoButton.setBounds(autoCol.withSizeKeepingCentre(90, 42));
    amountVal.setBounds(right.removeFromBottom(22));
    amountCap.setBounds(right.removeFromBottom(14));
    amountSlider.setBounds(right.withSizeKeepingCentre(juce::jmin(110, right.getHeight()), juce::jmin(110, right.getHeight())));
}
