#pragma once
#include "HostEngine.h"
#include "ParameterPanel.h"
#include "DrumPanel.h"

class MainComponent : public juce::Component,
                      private juce::ChangeListener,
                      private juce::Timer
{
public:
    MainComponent();
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::ApplicationProperties appProperties;
    juce::AudioDeviceManager deviceManager;
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;
    std::unique_ptr<HostEngine> engine;

    // Felső sáv
    juce::ComboBox pluginBox;
    juce::TextButton loadButton { hu ("Betöltés") }, unloadButton { hu ("Kivétel") },
                     editorButton { hu ("Plugin ablak") },
                     saveButton { hu ("Session mentése") }, openButton { hu ("Session megnyitása") };
    juce::ToggleButton bypassToggle { "Bypass" }, feedInputToggle { hu ("Bemenet a pluginba") };
    juce::Label pluginNameLabel;

    // Keverő
    juce::Slider inputGainSlider, pluginGainSlider, masterSlider;
    juce::Label inputGainLabel, pluginGainLabel, masterLabel, midiActivityLabel, statusLabel;
    float inMeter = 0.0f, outMeter = 0.0f;
    juce::Rectangle<int> inMeterArea, outMeterArea;
    juce::uint32 lastMidiCount = 0;
    std::array<juce::uint32, 3> lastMixerMidiCount {};
    double midiFlashTime = 0.0;

    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    std::unique_ptr<juce::AudioDeviceSelectorComponent> deviceSelector;
    std::unique_ptr<juce::PluginListComponent> pluginListComponent;
    std::unique_ptr<ParameterPanel> parameterPanel;
    std::unique_ptr<DrumPanel> drumPanel;

    juce::MidiKeyboardComponent keyboard;

    class PluginWindow;
    std::unique_ptr<PluginWindow> pluginWindow;
    std::unique_ptr<juce::FileChooser> fileChooser;
    juce::Array<juce::PluginDescription> pluginTypes;

    void refreshPluginBox();
    void loadPlugin (const juce::PluginDescription&, std::function<void (bool)> onDone = {});
    void unloadPlugin();
    void showEditor();
    void closeEditor();
    void saveSession();
    void openSession();
    void restoreSession (const juce::XmlElement&);
    std::unique_ptr<juce::XmlElement> createSessionXml();
    void setupGainSlider (juce::Slider&, juce::Label&, const juce::String& name, std::atomic<float>& target, double defaultDb);

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
