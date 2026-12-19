#include "PluginEditor.h"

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

void configureValue(juce::Label& l, float size = 13.f)
{
    l.setJustificationType(juce::Justification::centred);
    l.setFont(juce::Font(juce::FontOptions{}.withHeight(size).withStyle("Bold")));
    l.setColour(juce::Label::textColourId, ink);
}

constexpr int kWidth = 860, kHeight = 610;
}

AutoPhaseAudioProcessorEditor::AutoPhaseAudioProcessorEditor(AutoPhaseAudioProcessor& p)
    : AudioProcessorEditor(&p), processor(p), curveEditor(p), waveView(p.getEngine()), scope(p.getEngine()), strip(p.getEngine())
{
    setLookAndFeel(&laf);

    // Two pages over the same window; the big WAVES display sits on top of both.
    for (auto* page : { &simplePage, &advancedPage })
    {
        page->setInterceptsMouseClicks(false, true);
        addChildComponent(page);
    }
    addChildComponent(waveView);

    // ---- SIMPLE: one big FIX knob and SUB ONLY
    fixSlider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    fixSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    slAtts.push_back(std::make_unique<SlAtt>(processor.apvts, "fix", fixSlider));
    configureCaption(fixCap, "FIX");
    configureValue(fixVal, 22.f);
    subOnlyButton.setClickingTogglesState(true);
    btnAtts.push_back(std::make_unique<BtnAtt>(processor.apvts, "subOnly", subOnlyButton));
    simpleHint.setJustificationType(juce::Justification::centredLeft);
    simpleHint.setFont(juce::Font(juce::FontOptions{}.withHeight(11.f)));
    simpleHint.setColour(juce::Label::textColourId, muted);
    simpleReadout.setJustificationType(juce::Justification::centredRight);
    simpleReadout.setFont(juce::Font(juce::FontOptions{}.withHeight(12.f).withStyle("Bold")));
    simpleReadout.setColour(juce::Label::textColourId, cyan);
    for (auto* c : std::initializer_list<juce::Component*> { &fixSlider, &fixCap, &fixVal, &subOnlyButton, &simpleHint, &simpleReadout })
        simplePage.addAndMakeVisible(c);

    modeButton.onClick = [this] { setChoice("mode", processor.apvts.getRawParameterValue("mode")->load() > 0.5f ? 0 : 1); };
    addAndMakeVisible(modeButton);

    advancedPage.addAndMakeVisible(curveEditor);
    advancedPage.addAndMakeVisible(scope);
    advancedPage.addAndMakeVisible(strip);

    // ---- top bar
    shapeButton.onClick = [this] { showShapeMenu(); };
    saveButton.onClick  = [this] { saveShape(); };
    quantizeButton.setClickingTogglesState(true);
    btnAtts.push_back(std::make_unique<BtnAtt>(processor.apvts, "quantize", quantizeButton));
    rateDown.onClick = [this] { step("duckRate", -1.f); };
    rateUp.onClick   = [this] { step("duckRate", +1.f); };
    sensDown.onClick = [this] { step("sensitivity", -2.f); };
    sensUp.onClick   = [this] { step("sensitivity", +2.f); };
    curveViewButton.onClick = [this] { setView(0); };
    wavesViewButton.onClick = [this] { setView(1); };
    for (auto* b : { &shapeButton, &saveButton, &quantizeButton, &rateDown, &rateUp, &sensDown, &sensUp,
                     &curveViewButton, &wavesViewButton })
        advancedPage.addAndMakeVisible(b);
    configureValue(rateValue);  configureCaption(rateCaption, "RATE");
    configureValue(sensValue);  configureCaption(sensCaption, "TRIGGER");
    for (auto* l : { &rateValue, &rateCaption, &sensValue, &sensCaption }) advancedPage.addAndMakeVisible(l);

    statusLabel.setJustificationType(juce::Justification::centredRight);
    statusLabel.setFont(juce::Font(juce::FontOptions{}.withHeight(12.f).withStyle("Bold")));
    addAndMakeVisible(statusLabel);
    latencyLabel.setJustificationType(juce::Justification::centred);
    latencyLabel.setFont(juce::Font(juce::FontOptions{}.withHeight(10.f)));
    latencyLabel.setColour(juce::Label::textColourId, muted.withAlpha(0.8f));
    addAndMakeVisible(latencyLabel);

    // ---- DUCK
    fullButton.onClick = [this] { setChoice("duckTarget", 0); };
    subButton.onClick  = [this] { setChoice("duckTarget", 1); };
    bandButton.onClick = [this] { setChoice("duckTarget", 2); };
    for (auto* b : { &fullButton, &subButton, &bandButton }) advancedPage.addAndMakeVisible(b);
    knob(depthSlider, depthCap, "DEPTH", depthVal, "duckDepth");
    knob(clickSlider, clickCap, "CLICK", clickVal, "duckClick");
    knob(splitSlider, splitCap, "SPLIT", splitVal, "duckSplit");
    knob(bandLoSlider, bandLoCap, "LOW", bandLoVal, "bandLo");
    knob(bandHiSlider, bandHiCap, "HIGH", bandHiVal, "bandHi");

    // ---- PHASE
    phaseOnButton.setClickingTogglesState(true);
    btnAtts.push_back(std::make_unique<BtnAtt>(processor.apvts, "phaseOn", phaseOnButton));
    autoButton.onClick   = [this] { setChoice("phaseMode", 0); };
    manualButton.onClick = [this] { setChoice("phaseMode", 1); };
    for (auto* b : { &phaseOnButton, &autoButton, &manualButton }) advancedPage.addAndMakeVisible(b);
    knob(focusSlider, focusCap, "FOCUS", focusVal, "focus");
    knob(angleSlider, angleCap, "ANGLE", angleVal, "phaseAngle");
    knob(lengthSlider, lengthCap, "KICK LENGTH", lengthVal, "kickLength");
    configureValue(phaseReadout, 12.f);
    phaseReadout.setColour(juce::Label::textColourId, cyan);
    advancedPage.addAndMakeVisible(phaseReadout);

    // ---- SPACE
    spaceOnButton.setClickingTogglesState(true);
    btnAtts.push_back(std::make_unique<BtnAtt>(processor.apvts, "spaceOn", spaceOnButton));
    advancedPage.addAndMakeVisible(spaceOnButton);
    knob(amountSlider, amountCap, "AMOUNT", amountVal, "spaceAmount");
    configureValue(spaceReadout, 11.f);
    spaceReadout.setColour(juce::Label::textColourId, amber);
    advancedPage.addAndMakeVisible(spaceReadout);

    curveEditor.onEdited = [this] { shapeButton.setButtonText("SHAPE: CUSTOM"); };

    setView(processor.uiView);
    setSize(kWidth, kHeight);
    applyMode();
    startTimerHz(60);
}

AutoPhaseAudioProcessorEditor::~AutoPhaseAudioProcessorEditor()
{
    setLookAndFeel(nullptr);
}

void AutoPhaseAudioProcessorEditor::knob(juce::Slider& s, juce::Label& cap, const juce::String& name, juce::Label& val, const char* paramId)
{
    s.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    s.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    slAtts.push_back(std::make_unique<SlAtt>(processor.apvts, paramId, s));
    advancedPage.addAndMakeVisible(s);
    configureCaption(cap, name);
    advancedPage.addAndMakeVisible(cap);
    configureValue(val);
    advancedPage.addAndMakeVisible(val);
}

void AutoPhaseAudioProcessorEditor::applyMode()
{
    advanced = processor.apvts.getRawParameterValue("mode")->load() > 0.5f;
    simplePage.setVisible(! advanced);
    advancedPage.setVisible(advanced);
    modeButton.setButtonText(advanced ? "SIMPLE" : "ADVANCED");
    setView(processor.uiView);
    resized();
    repaint();
}

void AutoPhaseAudioProcessorEditor::setView(int view)
{
    processor.uiView = view;
    curveEditor.setVisible(view == 0);
    waveView.setVisible(view == 1 || ! advanced);
    curveViewButton.setToggleState(view == 0, juce::dontSendNotification);
    wavesViewButton.setToggleState(view == 1, juce::dontSendNotification);
}

void AutoPhaseAudioProcessorEditor::setChoice(const char* id, int index)
{
    if (auto* prm = processor.apvts.getParameter(id))
    {
        prm->beginChangeGesture();
        prm->setValueNotifyingHost(prm->convertTo0to1((float) index));
        prm->endChangeGesture();
    }
}

void AutoPhaseAudioProcessorEditor::step(const char* id, float delta)
{
    if (auto* prm = processor.apvts.getParameter(id))
    {
        float v = processor.apvts.getRawParameterValue(id)->load() + delta;
        prm->beginChangeGesture();
        prm->setValueNotifyingHost(prm->convertTo0to1(prm->getNormalisableRange().snapToLegalValue(v)));
        prm->endChangeGesture();
    }
}

juce::File AutoPhaseAudioProcessorEditor::userShapeFolder()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("99Hertz").getChildFile("AutoPhase").getChildFile("Shapes");
}

void AutoPhaseAudioProcessorEditor::showShapeMenu()
{
    juce::PopupMenu menu;
    const auto& presets = DuckShape::presets();
    for (int i = 0; i < (int) presets.size(); ++i)
        menu.addItem(i + 1, presets[(size_t) i].name);

    auto files = userShapeFolder().findChildFiles(juce::File::findFiles, false, "*.xml");
    files.sort();
    if (! files.isEmpty())
    {
        menu.addSeparator();
        menu.addSectionHeader("YOUR SHAPES");
        for (int i = 0; i < files.size(); ++i)
            menu.addItem(1000 + i, files[i].getFileNameWithoutExtension());
    }

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&shapeButton),
        [this, files] (int id)
        {
            DuckShape s;
            if (id >= 1000)
            {
                auto xml = juce::XmlDocument::parse(files[id - 1000]);
                if (xml == nullptr) return;
                s = DuckShape::fromValueTree(juce::ValueTree::fromXml(*xml));
                s.name = files[id - 1000].getFileNameWithoutExtension();
            }
            else if (id > 0) s = DuckShape::preset(id - 1);
            else return;
            processor.setShape(s);
            curveEditor.reloadFromProcessor();
        });
}

void AutoPhaseAudioProcessorEditor::saveShape()
{
    auto* w = new juce::AlertWindow("Save shape", "Name this shape:", juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor("name", processor.getShape().name == "Custom" ? "My Shape" : processor.getShape().name);
    w->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([this, w] (int result)
    {
        auto name = juce::File::createLegalFileName(w->getTextEditorContents("name").trim());
        if (result != 1 || name.isEmpty()) return;
        auto s = processor.getShape();
        s.name = name;
        auto folder = userShapeFolder();
        folder.createDirectory();
        if (auto xml = s.toValueTree().createXml())
            xml->writeTo(folder.getChildFile(name + ".xml"));
        processor.setShape(s);
    }), true);
}

void AutoPhaseAudioProcessorEditor::timerCallback()
{
    auto& e = processor.getEngine();
    auto param = [this] (const char* id) { return processor.apvts.getRawParameterValue(id)->load(); };

    if ((param("mode") > 0.5f) != advanced) applyMode();

    // SIMPLE
    fixVal.setText(juce::String(juce::roundToInt(param("fix"))) + "%", juce::dontSendNotification);
    simpleHint.setText(param("subOnly") > 0.5f
                           ? "Ducks only the bass under " + juce::String(juce::roundToInt(AutoPhaseAudioProcessor::kSimpleSplitHz)) + " Hz; its top stays"
                           : "Ducks the whole bass", juce::dontSendNotification);
    {
        const bool fixOn = param("fix") > 0.f;
        int deg = juce::roundToInt(juce::radiansToDegrees(e.uiAngle.load()));
        float gain = e.uiHitGainDb.load();
        simpleReadout.setText(! fixOn ? "OFF - bass untouched"
                              : e.uiHitCount.load() == 0 ? "Waiting for a kick..."
                              : "Bass turned " + juce::String(deg > 0 ? "+" : "") + juce::String(deg) + juce::String(juce::CharPointer_UTF8("\xc2\xb0"))
                                + "\nLow end " + juce::String(gain >= 0 ? "+" : "") + juce::String(gain, 1) + " dB",
                              juce::dontSendNotification);
    }

    if (int v = processor.shapeVersion.load(); v != lastShapeVersion)
    {
        lastShapeVersion = v;
        curveEditor.reloadFromProcessor();
    }
    shapeButton.setButtonText("SHAPE: " + processor.getShape().name.toUpperCase());
    curveEditor.setQuantize(param("quantize") > 0.5f);
    if (advanced && curveEditor.isVisible()) curveEditor.repaint();
    if (waveView.isVisible()) waveView.refresh();

    rateValue.setText(AutoPhaseAudioProcessor::rateNames()[(int) param("duckRate")], juce::dontSendNotification);
    sensValue.setText(juce::String(param("sensitivity"), 0) + " dB", juce::dontSendNotification);

    const bool hasKick = processor.isSidechainConnected();
    statusLabel.setText(hasKick ? "Kick in" : "Send your kick to the sidechain", juce::dontSendNotification);
    statusLabel.setColour(juce::Label::textColourId, hasKick ? green : amber);

    double sr = processor.getSampleRate() > 0 ? processor.getSampleRate() : 48000.0;
    latencyLabel.setText("Latency " + juce::String(juce::roundToInt(1000.0 * processor.getLatencySamples() / sr))
                         + " ms - your DAW lines this up automatically", juce::dontSendNotification);

    // DUCK
    const int target = (int) param("duckTarget");
    fullButton.setToggleState(target == 0, juce::dontSendNotification);
    subButton.setToggleState(target == 1, juce::dontSendNotification);
    bandButton.setToggleState(target == 2, juce::dontSendNotification);
    for (auto* c : std::initializer_list<juce::Component*> { &splitSlider, &splitCap, &splitVal })
        c->setVisible(target == 1);
    for (auto* c : std::initializer_list<juce::Component*> { &bandLoSlider, &bandLoCap, &bandLoVal, &bandHiSlider, &bandHiCap, &bandHiVal })
        c->setVisible(target == 2);
    depthVal.setText(juce::String(juce::roundToInt(param("duckDepth"))) + "%", juce::dontSendNotification);
    clickVal.setText(juce::String(param("duckClick"), 1) + " ms", juce::dontSendNotification);
    splitVal.setText(juce::String(juce::roundToInt(param("duckSplit"))) + " Hz", juce::dontSendNotification);
    bandLoVal.setText(juce::String(juce::roundToInt(param("bandLo"))) + " Hz", juce::dontSendNotification);
    bandHiVal.setText(juce::String(juce::roundToInt(param("bandHi"))) + " Hz", juce::dontSendNotification);

    // PHASE
    const bool manual = param("phaseMode") > 0.5f, phaseOn = param("phaseOn") > 0.5f;
    autoButton.setToggleState(! manual, juce::dontSendNotification);
    manualButton.setToggleState(manual, juce::dontSendNotification);
    for (auto* c : std::initializer_list<juce::Component*> { &angleSlider, &angleCap, &angleVal }) c->setVisible(manual);
    for (auto* c : std::initializer_list<juce::Component*> { &focusSlider, &focusCap, &focusVal }) c->setVisible(! manual);
    focusVal.setText(juce::String(juce::roundToInt(param("focus"))) + " Hz", juce::dontSendNotification);
    angleVal.setText(juce::String(juce::roundToInt(param("phaseAngle"))) + juce::String(juce::CharPointer_UTF8("\xc2\xb0")), juce::dontSendNotification);
    lengthVal.setText(juce::String(juce::roundToInt(param("kickLength"))) + " ms", juce::dontSendNotification);
    shownGain += 0.2f * (e.uiHitGainDb.load() - shownGain);
    int deg = juce::roundToInt(juce::radiansToDegrees(e.uiAngle.load()));
    phaseReadout.setText(! phaseOn ? "OFF" : juce::String(deg > 0 ? "+" : "") + juce::String(deg) + juce::String(juce::CharPointer_UTF8("\xc2\xb0"))
                         + (manual ? juce::String() : "   " + juce::String(shownGain >= 0 ? "+" : "") + juce::String(shownGain, 1) + " dB"),
                         juce::dontSendNotification);
    scope.repaint();

    // SPACE
    strip.on = param("spaceOn") > 0.5f;
    strip.amountDb = param("spaceAmount");
    strip.repaint();
    amountVal.setText("-" + juce::String(param("spaceAmount"), 1) + " dB", juce::dontSendNotification);
    juce::String cuts;
    for (int b = 0; b < Engine::kMaxBells; ++b)
        if (e.bellDepth[(size_t) b].load() > 0.f)
            cuts << (cuts.isEmpty() ? "" : "  ") << juce::roundToInt(e.bellFreq[(size_t) b].load()) << " Hz";
    spaceReadout.setText(strip.on ? (cuts.isEmpty() ? "no overlap" : cuts) : "OFF", juce::dontSendNotification);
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

void AutoPhaseAudioProcessorEditor::drawPanel(juce::Graphics& g, juce::Rectangle<int> r, const juce::String& title)
{
    g.setColour(panel2);
    g.fillRoundedRectangle(r.toFloat(), 8.f);
    g.setColour(edge);
    g.drawRoundedRectangle(r.toFloat().reduced(0.5f), 8.f, 1.f);
    g.setColour(cyan);
    g.setFont(juce::Font(juce::FontOptions{}.withHeight(12.f).withStyle("Bold")));
    g.drawText(title, r.reduced(12, 8).removeFromTop(18), juce::Justification::centredLeft);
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
    drawLogo(g, header.removeFromLeft(220));
    g.setColour(muted.withAlpha(0.7f));
    g.setFont(juce::Font(juce::FontOptions{}.withHeight(11.f)));
    g.drawText("v0.3.1 | 99Hertz", header.removeFromLeft(140), juce::Justification::centredLeft);

    if (advanced)
    {
        drawPanel(g, duckPanel, "DUCK");
        drawPanel(g, phasePanel, "PHASE");
        drawPanel(g, spacePanel, "SPACE");
    }
    else
        drawPanel(g, simplePanel, "");
}

void AutoPhaseAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced(20);

    for (auto* page : { &simplePage, &advancedPage }) page->setBounds(getLocalBounds());

    auto header = area.removeFromTop(40);
    headerArea = header;
    modeButton.setBounds(header.removeFromRight(100).withSizeKeepingCentre(100, 26));
    header.removeFromRight(12);
    statusLabel.setBounds(header.removeFromRight(260));

    if (! advanced)
    {
        // SIMPLE: the big WAVES display, then FIX in the middle, SUB ONLY left, readout right
        area.removeFromTop(6);
        latencyLabel.setBounds(area.removeFromBottom(16));
        waveView.setBounds(area.removeFromTop(330));
        area.removeFromTop(12);
        simplePanel = area;
        auto r = area.reduced(16, 10);
        auto mid = r.withSizeKeepingCentre(160, r.getHeight());
        fixSlider.setBounds(mid.removeFromTop(mid.getHeight() - 40).withSizeKeepingCentre(130, 130));
        fixCap.setBounds(mid.removeFromTop(14));
        fixVal.setBounds(mid.removeFromTop(26));
        auto left = r.removeFromLeft((r.getWidth() - 180) / 2);
        subOnlyButton.setBounds(left.withSizeKeepingCentre(120, 28).withX(left.getX()));
        simpleHint.setBounds(left.withTrimmedTop(left.getHeight() / 2 + 18).removeFromTop(18));
        auto right = r.removeFromRight((r.getWidth() - 180) / 2 + 2);
        simpleReadout.setBounds(right.withSizeKeepingCentre(right.getWidth(), 40));
        return;
    }

    area.removeFromTop(6);
    auto bar = area.removeFromTop(30);
    shapeButton.setBounds(bar.removeFromLeft(160).reduced(0, 2));
    bar.removeFromLeft(14);
    rateCaption.setBounds(bar.removeFromLeft(40));
    rateDown.setBounds(bar.removeFromLeft(28).reduced(0, 2));
    rateValue.setBounds(bar.removeFromLeft(56));
    rateUp.setBounds(bar.removeFromLeft(28).reduced(0, 2));
    bar.removeFromLeft(14);
    quantizeButton.setBounds(bar.removeFromLeft(96).reduced(0, 2));
    bar.removeFromLeft(8);
    saveButton.setBounds(bar.removeFromLeft(64).reduced(0, 2));
    bar.removeFromLeft(14);
    curveViewButton.setBounds(bar.removeFromLeft(70).reduced(0, 2));
    wavesViewButton.setBounds(bar.removeFromLeft(70).reduced(0, 2));
    sensUp.setBounds(bar.removeFromRight(28).reduced(0, 2));
    sensValue.setBounds(bar.removeFromRight(64));
    sensDown.setBounds(bar.removeFromRight(28).reduced(0, 2));
    sensCaption.setBounds(bar.removeFromRight(70));

    area.removeFromTop(8);
    curveEditor.setBounds(area.removeFromTop(250));
    waveView.setBounds(curveEditor.getBounds());
    latencyLabel.setBounds(area.removeFromBottom(16));
    area.removeFromTop(12);

    const int gap = 12, w = (area.getWidth() - 2 * gap) / 3;
    duckPanel  = area.removeFromLeft(w);  area.removeFromLeft(gap);
    phasePanel = area.removeFromLeft(w);  area.removeFromLeft(gap);
    spacePanel = area;

    auto place = [] (juce::Rectangle<int> col, juce::Slider& s, juce::Label& cap, juce::Label& val, int size)
    {
        s.setBounds(col.removeFromTop(size).withSizeKeepingCentre(size, size));
        cap.setBounds(col.removeFromTop(14));
        val.setBounds(col.removeFromTop(18));
    };

    // DUCK: target pills, then DEPTH | CLICK | SPLIT (or LOW + HIGH)
    {
        auto r = duckPanel.reduced(12, 8);
        auto pills = r.removeFromTop(18).withTrimmedLeft(60);
        int pw = pills.getWidth() / 3;
        fullButton.setBounds(pills.removeFromLeft(pw).reduced(2, 0));
        subButton.setBounds(pills.removeFromLeft(pw).reduced(2, 0));
        bandButton.setBounds(pills.reduced(2, 0));
        r.removeFromTop(14);
        int cw = r.getWidth() / 3;
        place(r.removeFromLeft(cw), depthSlider, depthCap, depthVal, 64);
        place(r.removeFromLeft(cw), clickSlider, clickCap, clickVal, 64);
        place(r, splitSlider, splitCap, splitVal, 64);
        auto lo = r.removeFromLeft(r.getWidth() / 2), hi = r;
        place(lo, bandLoSlider, bandLoCap, bandLoVal, 44);
        place(hi, bandHiSlider, bandHiCap, bandHiVal, 44);
    }

    // PHASE: ON / AUTO / MANUAL, scope on the left, FOCUS-or-ANGLE + KICK LENGTH on the right
    {
        auto r = phasePanel.reduced(12, 8);
        auto pills = r.removeFromTop(18).withTrimmedLeft(64);
        int pw = pills.getWidth() / 3;
        phaseOnButton.setBounds(pills.removeFromLeft(pw).reduced(2, 0));
        autoButton.setBounds(pills.removeFromLeft(pw).reduced(2, 0));
        manualButton.setBounds(pills.reduced(2, 0));
        r.removeFromTop(10);
        phaseReadout.setBounds(r.removeFromBottom(18));
        auto left = r.removeFromLeft(r.getWidth() / 2);
        scope.setBounds(left.reduced(4));
        auto top = r.removeFromTop(r.getHeight() / 2);
        place(top, focusSlider, focusCap, focusVal, 40);
        place(top, angleSlider, angleCap, angleVal, 40);
        place(r, lengthSlider, lengthCap, lengthVal, 40);
    }

    // SPACE: ON, AMOUNT, the strip
    {
        auto r = spacePanel.reduced(12, 8);
        auto pills = r.removeFromTop(18).withTrimmedLeft(64);
        spaceOnButton.setBounds(pills.removeFromLeft(pills.getWidth() / 3).reduced(2, 0));
        r.removeFromTop(10);
        spaceReadout.setBounds(r.removeFromBottom(18));
        auto left = r.removeFromLeft(80);
        place(left, amountSlider, amountCap, amountVal, 60);
        r.removeFromLeft(6);
        strip.setBounds(r.reduced(0, 4));
    }
}
