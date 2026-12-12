#include "MainComponent.h"

//==============================================================================
class MainComponent::PluginWindow : public juce::DocumentWindow
{
public:
    PluginWindow (juce::AudioPluginInstance& p, std::function<void()> onClose)
        : DocumentWindow (p.getName(), juce::Colours::darkgrey, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
          closeCallback (std::move (onClose))
    {
        juce::AudioProcessorEditor* ed = p.hasEditor() ? p.createEditorAndMakeActive() : nullptr;
        if (ed == nullptr)
            ed = new juce::GenericAudioProcessorEditor (p);

        setUsingNativeTitleBar (true);
        setContentOwned (ed, true);
        setResizable (ed->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    ~PluginWindow() override { clearContentComponent(); }
    void closeButtonPressed() override { if (closeCallback) closeCallback(); }

private:
    std::function<void()> closeCallback;
};

//==============================================================================
MainComponent::MainComponent()
    : engine (std::make_unique<HostEngine> (deviceManager)),
      keyboard (engine->keyboardState, juce::MidiKeyboardComponent::horizontalKeyboard)
{
    juce::PropertiesFile::Options opts;
    opts.applicationName = "VstHost";
    opts.filenameSuffix = ".settings";
    opts.osxLibrarySubFolder = "Application Support";
    opts.folderName = "VstHost";
    appProperties.setStorageParameters (opts);
    auto* settings = appProperties.getUserSettings();

    juce::addDefaultFormatsToManager (formatManager);
    juce::Logger::writeToLog ("Plugin formatumok: " + juce::String (formatManager.getNumFormats()));

    // Audio eszköz (ASIO is, ha Windows-on elérhető) — mentett beállítás visszaállítása
    auto savedAudio = settings->getXmlValue ("audioDeviceState");
    juce::Logger::writeToLog ("Audio eszkoz megnyitasa...");
    auto audioError = deviceManager.initialise (2, 2, savedAudio.get(), true);
    juce::Logger::writeToLog ("Audio eszkoz: " + (audioError.isEmpty() ? juce::String ("OK") : audioError)
                              + (deviceManager.getCurrentAudioDevice() != nullptr
                                     ? " (" + deviceManager.getCurrentAudioDevice()->getTypeName() + ": "
                                         + deviceManager.getCurrentAudioDevice()->getName() + ")"
                                     : juce::String (" (nincs eszkoz)")));

    if (auto pl = settings->getXmlValue ("pluginList"))
        knownPlugins.recreateFromXml (*pl);
    knownPlugins.addChangeListener (this);
    deviceManager.addChangeListener (this);

    // --- Felső sáv
    loadButton.onClick = [this]
    {
        const int idx = pluginBox.getSelectedItemIndex();
        if (juce::isPositiveAndBelow (idx, pluginTypes.size()))
            loadPlugin (pluginTypes[idx]);
    };
    unloadButton.onClick = [this] { unloadPlugin(); };
    editorButton.onClick = [this] { showEditor(); };
    saveButton.onClick = [this] { saveSession(); };
    openButton.onClick = [this] { openSession(); };
    bypassToggle.onClick = [this] { engine->bypass = bypassToggle.getToggleState(); };
    feedInputToggle.setToggleState (true, juce::dontSendNotification);
    feedInputToggle.setTooltip (hu ("Effektnél be, hangszernél (pl. dob plugin) általában ki"));
    feedInputToggle.onClick = [this] { engine->feedInputToPlugin = feedInputToggle.getToggleState(); };
    pluginNameLabel.setText (hu ("Nincs plugin betöltve"), juce::dontSendNotification);
    pluginNameLabel.setFont (juce::FontOptions (16.0f, juce::Font::bold));

    for (auto* c : std::initializer_list<juce::Component*> { &pluginBox, &loadButton, &unloadButton, &editorButton,
                                                              &saveButton, &openButton, &bypassToggle, &feedInputToggle,
                                                              &pluginNameLabel })
        addAndMakeVisible (c);

    // --- Keverő
    setupGainSlider (inputGainSlider,  inputGainLabel,  hu ("Bejövő hang (playback)"), engine->inputGain,  0.0);
    setupGainSlider (pluginGainSlider, pluginGainLabel, hu ("Plugin"),                 engine->pluginGain, 0.0);
    setupGainSlider (masterSlider,     masterLabel,     hu ("Master"),                 engine->masterGain, 0.0);
    addAndMakeVisible (midiActivityLabel);
    addAndMakeVisible (statusLabel);
    statusLabel.setColour (juce::Label::textColourId, juce::Colours::grey);

    // --- Fülek
    juce::Logger::writeToLog ("Fulek letrehozasa...");
    deviceSelector = std::make_unique<juce::AudioDeviceSelectorComponent> (deviceManager, 0, 64, 0, 64,
                                                                           true,   // MIDI bemenetek
                                                                           false,
                                                                           true,   // sztereó párok
                                                                           false);
    auto deadMansPedal = appProperties.getUserSettings()->getFile().getSiblingFile ("RecentlyCrashedPluginsList");
    pluginListComponent = std::make_unique<juce::PluginListComponent> (formatManager, knownPlugins, deadMansPedal,
                                                                       appProperties.getUserSettings(), true);
    parameterPanel = std::make_unique<ParameterPanel> (*engine);
    drumPanel = std::make_unique<DrumPanel> (*engine);

    const auto tabColour = getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId);
    tabs.addTab (hu ("Audio / MIDI (ASIO)"), tabColour, deviceSelector.get(), false);
    tabs.addTab (hu ("Plugin keresés"), tabColour, pluginListComponent.get(), false);
    tabs.addTab ("MIDI learn", tabColour, parameterPanel.get(), false);
    tabs.addTab (hu ("E-dob"), tabColour, drumPanel.get(), false);
    addAndMakeVisible (tabs);

    keyboard.setAvailableRange (24, 96);
    addAndMakeVisible (keyboard);

    refreshPluginBox();
    pluginBox.setSelectedItemIndex (settings->getIntValue ("lastPluginIndex", 0), juce::dontSendNotification);

    // Utolsó session automatikus visszaállítása
    if (auto last = settings->getXmlValue ("lastSession"))
    {
        juce::Logger::writeToLog ("Elozo session visszaallitasa...");
        restoreSession (*last);
    }

    setSize (1000, 760);
    startTimerHz (25);
}

MainComponent::~MainComponent()
{
    auto* settings = appProperties.getUserSettings();
    if (auto s = createSessionXml())
        settings->setValue ("lastSession", s.get());
    settings->setValue ("lastPluginIndex", pluginBox.getSelectedItemIndex());
    if (auto a = deviceManager.createStateXml())
        settings->setValue ("audioDeviceState", a.get());
    settings->saveIfNeeded();

    knownPlugins.removeChangeListener (this);
    deviceManager.removeChangeListener (this);
    closeEditor();
    tabs.clearTabs();
    engine->setPlugin (nullptr);
    parameterPanel = nullptr;
    drumPanel = nullptr;
}

//==============================================================================
void MainComponent::setupGainSlider (juce::Slider& s, juce::Label& l, const juce::String& name,
                                     std::atomic<float>& target, double defaultDb)
{
    s.setSliderStyle (juce::Slider::LinearHorizontal);
    auto range = faderRange(); // ugyanaz a skála, mint a MIDI learnnél
    range.interval = 0.1;
    s.setNormalisableRange (range);
    s.setNumDecimalPlacesToDisplay (1);
    s.setTextValueSuffix (" dB");
    s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 80, 20);
    s.setDoubleClickReturnValue (true, defaultDb);
    s.textFromValueFunction = [] (double v) { return v <= -60.0 ? juce::String ("-inf dB") : juce::String (v, 1) + " dB"; };
    s.onValueChange = [&s, &target]
    {
        target = s.getValue() <= -60.0 ? 0.0f : juce::Decibels::decibelsToGain ((float) s.getValue());
    };
    s.setValue (defaultDb, juce::sendNotificationSync);

    l.setText (name, juce::dontSendNotification);
    addAndMakeVisible (s);
    addAndMakeVisible (l);
}

void MainComponent::refreshPluginBox()
{
    const auto current = pluginBox.getText();
    pluginTypes = knownPlugins.getTypes();
    std::sort (pluginTypes.begin(), pluginTypes.end(),
               [] (const auto& a, const auto& b) { return a.name.compareIgnoreCase (b.name) < 0; });

    pluginBox.clear (juce::dontSendNotification);
    for (int i = 0; i < pluginTypes.size(); ++i)
    {
        auto& d = pluginTypes.getReference (i);
        pluginBox.addItem (d.name + "  [" + d.pluginFormatName + (d.isInstrument ? hu (", hangszer]") : "]"), i + 1);
        if (pluginBox.getItemText (i) == current)
            pluginBox.setSelectedItemIndex (i, juce::dontSendNotification);
    }
    pluginBox.setTextWhenNothingSelected (pluginTypes.isEmpty() ? hu ("Nincs plugin — keresd meg a 'Plugin keresés' fülön")
                                                                : hu ("Válassz plugint…"));
}

void MainComponent::loadPlugin (const juce::PluginDescription& desc, std::function<void (bool)> onDone)
{
    closeEditor();
    statusLabel.setText (hu ("Betöltés: ") + desc.name + "...", juce::dontSendNotification);

    juce::Logger::writeToLog ("Plugin betoltese: " + desc.fileOrIdentifier);
    juce::Component::SafePointer<MainComponent> safeThis (this);
    formatManager.createPluginInstanceAsync (desc, engine->getSampleRate(), engine->getBlockSize(),
        [safeThis, desc, onDone] (std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& error)
        {
            if (safeThis == nullptr)
                return;

            auto& self = *safeThis;
            if (instance == nullptr)
            {
                self.statusLabel.setText (hu ("Hiba: ") + error, juce::dontSendNotification);
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                        hu ("Plugin betöltése sikertelen"), error);
                if (onDone) onDone (false);
                return;
            }

            // Hangszereknél alapból ne menjen be a bemenet
            self.feedInputToggle.setToggleState (! desc.isInstrument, juce::sendNotificationSync);

            self.engine->setPlugin (std::move (instance));
            self.parameterPanel->pluginChanged();
            self.pluginNameLabel.setText (desc.name + " (" + desc.pluginFormatName + ")", juce::dontSendNotification);
            self.statusLabel.setText (hu ("Betöltve: ") + desc.name, juce::dontSendNotification);
            if (onDone) onDone (true);
            else        self.showEditor();
        });
}

void MainComponent::unloadPlugin()
{
    closeEditor();
    engine->setPlugin (nullptr);
    parameterPanel->pluginChanged();
    pluginNameLabel.setText (hu ("Nincs plugin betöltve"), juce::dontSendNotification);
}

void MainComponent::showEditor()
{
    if (pluginWindow != nullptr) { pluginWindow->toFront (true); return; }
    if (auto* p = engine->getPlugin())
    {
        juce::Component::SafePointer<MainComponent> sp (this);
        pluginWindow = std::make_unique<PluginWindow> (*p, [sp]
        {
            juce::MessageManager::callAsync ([sp]
            {
                if (sp != nullptr)
                    sp->closeEditor();
            });
        });
    }
}

void MainComponent::closeEditor()
{
    pluginWindow = nullptr; // az editor a plugin előtt törlődik
}

//==============================================================================
std::unique_ptr<juce::XmlElement> MainComponent::createSessionXml()
{
    auto xml = std::make_unique<juce::XmlElement> ("VSTHOSTSESSION");
    xml->setAttribute ("inputGainDb", inputGainSlider.getValue());
    xml->setAttribute ("pluginGainDb", pluginGainSlider.getValue());
    xml->setAttribute ("masterDb", masterSlider.getValue());
    xml->setAttribute ("feedInput", feedInputToggle.getToggleState());
    xml->setAttribute ("bypass", bypassToggle.getToggleState());
    xml->setAttribute ("lowLatencyMidi", engine->lowLatencyMidi.load());

    if (auto* p = engine->getPlugin())
    {
        xml->addChildElement (p->getPluginDescription().createXml().release());
        juce::MemoryBlock state;
        p->getStateInformation (state);
        xml->createNewChildElement ("PLUGINSTATE")->addTextElement (state.toBase64Encoding());
    }

    xml->addChildElement (engine->midiLearn.toXml().release());
    xml->addChildElement (engine->drumMapper.toXml().release());
    return xml;
}

void MainComponent::restoreSession (const juce::XmlElement& xml)
{
    inputGainSlider.setValue (xml.getDoubleAttribute ("inputGainDb", 0.0), juce::sendNotificationSync);
    pluginGainSlider.setValue (xml.getDoubleAttribute ("pluginGainDb", 0.0), juce::sendNotificationSync);
    masterSlider.setValue (xml.getDoubleAttribute ("masterDb", 0.0), juce::sendNotificationSync);
    bypassToggle.setToggleState (xml.getBoolAttribute ("bypass", false), juce::sendNotificationSync);
    engine->lowLatencyMidi = xml.getBoolAttribute ("lowLatencyMidi", true);

    if (auto* d = xml.getChildByName ("DRUMMAP"))
        engine->drumMapper.fromXml (*d);
    drumPanel->refreshFromEngine();

    // A keverő hozzárendelései plugin nélkül is visszaállnak
    if (auto* l = xml.getChildByName ("MIDILEARN"))
        engine->midiLearn.fromXml (*l);
    parameterPanel->pluginChanged();

    juce::PluginDescription desc;
    auto* descXml = xml.getChildByName ("PLUGIN");
    if (descXml == nullptr || ! desc.loadFromXml (*descXml))
    {
        unloadPlugin();
        return;
    }

    const auto stateB64 = xml.getChildElementAllSubText ("PLUGINSTATE", {});
    const bool feedInput = xml.getBoolAttribute ("feedInput", true);
    std::shared_ptr<juce::XmlElement> learnXml;
    if (auto* l = xml.getChildByName ("MIDILEARN"))
        learnXml = std::make_shared<juce::XmlElement> (*l);

    juce::Component::SafePointer<MainComponent> safeThis (this);
    loadPlugin (desc, [safeThis, stateB64, feedInput, learnXml] (bool ok)
    {
        if (! ok || safeThis == nullptr) return;
        auto& self = *safeThis;

        if (auto* p = self.engine->getPlugin())
        {
            juce::MemoryBlock mb;
            if (stateB64.isNotEmpty() && mb.fromBase64Encoding (stateB64))
                p->setStateInformation (mb.getData(), (int) mb.getSize());
        }
        self.feedInputToggle.setToggleState (feedInput, juce::sendNotificationSync);
        if (learnXml != nullptr)
            self.engine->midiLearn.fromXml (*learnXml);
        self.parameterPanel->pluginChanged();
    });
}

void MainComponent::saveSession()
{
    fileChooser = std::make_unique<juce::FileChooser> (hu ("Session mentése"),
                                                       juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                       "*.vsthost");
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (f == juce::File()) return;
                                  if (auto xml = createSessionXml())
                                      xml->writeTo (f.withFileExtension ("vsthost"));
                              });
}

void MainComponent::openSession()
{
    fileChooser = std::make_unique<juce::FileChooser> (hu ("Session megnyitása"),
                                                       juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                       "*.vsthost");
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  if (auto xml = juce::parseXML (fc.getResult()))
                                      if (xml->hasTagName ("VSTHOSTSESSION"))
                                          restoreSession (*xml);
                              });
}

//==============================================================================
void MainComponent::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    auto* settings = appProperties.getUserSettings();
    if (source == &knownPlugins)
    {
        if (auto xml = knownPlugins.createXml())
            settings->setValue ("pluginList", xml.get());
        refreshPluginBox();
    }
    else if (source == &deviceManager)
    {
        if (auto xml = deviceManager.createStateXml())
            settings->setValue ("audioDeviceState", xml.get());
    }
    settings->saveIfNeeded();
}

void MainComponent::timerCallback()
{
    const float newIn  = juce::jmax (engine->inputPeak.load(),  inMeter  * 0.85f);
    const float newOut = juce::jmax (engine->outputPeak.load(), outMeter * 0.85f);
    // csak akkor rajzol, ha látható a változás
    if (std::abs (newIn - inMeter) > 0.001f || std::abs (newOut - outMeter) > 0.001f)
    {
        inMeter = newIn < 0.0005f ? 0.0f : newIn;
        outMeter = newOut < 0.0005f ? 0.0f : newOut;
        repaint (inMeterArea.getUnion (outMeterArea));
    }

    // MIDI-ről mozgatott hangerők -> csúszkák
    juce::Slider* sliders[] = { &inputGainSlider, &pluginGainSlider, &masterSlider };
    for (size_t i = 0; i < 3; ++i)
    {
        const auto mc = engine->mixerMidiCounter[i].load();
        if (mc != lastMixerMidiCount[i])
        {
            lastMixerMidiCount[i] = mc;
            if (! sliders[i]->isMouseButtonDown())
                sliders[i]->setValue (engine->mixerDbFromMidi[i].load(), juce::dontSendNotification);
        }
    }

    const auto c = engine->midiCounter.load();
    if (c != lastMidiCount)
    {
        lastMidiCount = c;
        midiFlashTime = juce::Time::getMillisecondCounterHiRes();
        const int t = engine->lastMidiType, d1 = engine->lastMidiData1, d2 = engine->lastMidiData2, ch = engine->lastMidiChannel;
        juce::String txt = "MIDI ch" + juce::String (ch) + ": ";
        switch (t)
        {
            case 1:  txt << "Note On " << noteName (d1) << " vel " << d2; break;
            case 2:  txt << "Note Off " << noteName (d1); break;
            case 3:  txt << "CC " << d1 << " = " << d2; break;
            case 4:  txt << "Pitch bend " << d1; break;
            default: txt << "egyéb"; break;
        }
        midiActivityLabel.setText (txt, juce::dontSendNotification);
    }
    const bool recent = juce::Time::getMillisecondCounterHiRes() - midiFlashTime < 150.0;
    midiActivityLabel.setColour (juce::Label::textColourId, recent ? juce::Colours::lightgreen : juce::Colours::grey);

    if (auto* dev = deviceManager.getCurrentAudioDevice())
    {
        auto s = dev->getTypeName() + ": " + dev->getName() + "  |  "
                 + juce::String (dev->getCurrentSampleRate(), 0) + " Hz, " + juce::String (dev->getCurrentBufferSizeSamples())
                 + " minta, latency ~" + juce::String ((dev->getInputLatencyInSamples() + dev->getOutputLatencyInSamples())
                                                      * 1000.0 / juce::jmax (1.0, dev->getCurrentSampleRate()), 1) + " ms";
        if (! statusLabel.getText().startsWith (hu ("Betöltés")) && ! statusLabel.getText().startsWith ("Hiba"))
            statusLabel.setText (s, juce::dontSendNotification);
    }
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));

    auto drawMeter = [&g] (juce::Rectangle<int> r, float level, const juce::String& label)
    {
        g.setColour (juce::Colours::black);
        g.fillRect (r);
        const float db = juce::Decibels::gainToDecibels (level, -60.0f);
        const float frac = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f);
        auto bar = r.toFloat().withWidth ((float) r.getWidth() * frac);
        g.setColour (level >= 1.0f ? juce::Colours::red : (db > -6.0f ? juce::Colours::yellow : juce::Colours::limegreen));
        g.fillRect (bar);
        g.setColour (juce::Colours::white);
        g.setFont (11.0f);
        g.drawText (label, r.reduced (4, 0), juce::Justification::centredLeft);
    };
    drawMeter (inMeterArea, inMeter, "IN");
    drawMeter (outMeterArea, outMeter, "OUT");
}

void MainComponent::resized()
{
    auto r = getLocalBounds().reduced (8);

    auto top = r.removeFromTop (28);
    pluginBox.setBounds (top.removeFromLeft (300));
    top.removeFromLeft (6);
    for (auto* b : { &loadButton, &unloadButton, &editorButton })
    {
        b->setBounds (top.removeFromLeft (95));
        top.removeFromLeft (4);
    }
    openButton.setBounds (top.removeFromRight (140));
    top.removeFromRight (4);
    saveButton.setBounds (top.removeFromRight (130));

    r.removeFromTop (6);
    auto row2 = r.removeFromTop (24);
    pluginNameLabel.setBounds (row2.removeFromLeft (360));
    bypassToggle.setBounds (row2.removeFromLeft (90));
    feedInputToggle.setBounds (row2.removeFromLeft (180));

    r.removeFromTop (6);
    auto mixer = r.removeFromTop (3 * 26 + 24);
    auto meters = mixer.removeFromRight (220);
    for (auto [s, l] : { std::pair { &inputGainSlider, &inputGainLabel },
                         std::pair { &pluginGainSlider, &pluginGainLabel },
                         std::pair { &masterSlider, &masterLabel } })
    {
        auto line = mixer.removeFromTop (26);
        l->setBounds (line.removeFromLeft (170));
        s->setBounds (line.reduced (0, 2));
    }
    midiActivityLabel.setBounds (mixer.removeFromTop (24));

    meters.removeFromLeft (12);
    inMeterArea = meters.removeFromTop (20);
    meters.removeFromTop (6);
    outMeterArea = meters.removeFromTop (20);

    statusLabel.setBounds (r.removeFromBottom (22));
    keyboard.setBounds (r.removeFromBottom (70));
    keyboard.setKeyWidth ((float) keyboard.getWidth() / 43.0f); // 24..96 = 43 fehér billentyű
    r.removeFromBottom (6);
    tabs.setBounds (r);
}
