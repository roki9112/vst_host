#pragma once
#include "HostEngine.h"

/** Plugin paraméterek listája MIDI learn gombokkal. */
class ParameterPanel : public juce::Component,
                       private juce::ListBoxModel,
                       private juce::ChangeListener,
                       private juce::AudioProcessorListener,
                       private juce::Timer
{
public:
    explicit ParameterPanel (HostEngine&);
    ~ParameterPanel() override;

    /** Plugin csere után hívandó (üzenetszál). */
    void pluginChanged();

    void resized() override;

private:
    HostEngine& engine;
    juce::AudioPluginInstance* observed = nullptr;

    juce::Label title, hint;
    juce::TextEditor filterBox;
    juce::TextButton touchLearnButton { hu ("Érintéses tanulás") },
                     clearAllButton   { hu ("Összes törlése") };
    juce::ToggleButton passThroughToggle { hu ("Hozzárendelt CC a pluginnak is") };
    juce::ListBox list;
    juce::Label monitorTitle;
    juce::TextEditor monitor;
    juce::uint32 lastMonitorCount = 0;

    juce::Array<int> visibleParams;   // >= 0: plugin paraméter, MixerTarget::*: keverő
    std::atomic<bool> touchLearnArmed { false };
    std::atomic<int>  touchedParam { -1 };

    void rebuildFilter();

    // ListBoxModel
    int getNumRows() override { return visibleParams.size(); }
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow (int row, bool selected, juce::Component* existing) override;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    // AudioProcessorListener (bármely szálról jöhet)
    void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float) override;
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override;

    class Row;
    friend class Row;
};
