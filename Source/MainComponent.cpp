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

    // Audio eszköz (ASIO is, ha Windows-on elérhető) — mentett beállítás visszaállítása
    auto savedAudio = settings->getXmlValue ("audioDeviceState");
    deviceManager.initialise (2, 2, savedAudio.get(), true);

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
        restoreSession (*last);

    setSize (1000, 760);
    startTimerHz (30);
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
    s.setRange (-60.0, 12.0, 0.1);
    s.setSkewFactorFromMidPoint (-12.0);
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

void MainComponent::loadPlugin (const juce::PluginDescription& desc,
