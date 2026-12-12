#include "ParameterPanel.h"

//==============================================================================
class ParameterPanel::Row : public juce::Component
{
public:
    explicit Row (ParameterPanel& o) : owner (o)
    {
        addAndMakeVisible (name);
        addAndMakeVisible (value);
        addAndMakeVisible (mapping);
        addAndMakeVisible (learn);
        addAndMakeVisible (clear);
        mapping.setColour (juce::Label::textColourId, juce::Colours::orange);
        value.setJustificationType (juce::Justification::centredRight);

        learn.setClickingTogglesState (false);
        learn.onClick = [this]
        {
            auto& ml = owner.engine.midiLearn;
            if (ml.getLearningTarget() == paramIndex) ml.cancelLearning();
            else                                     ml.startLearning (paramIndex);
        };
        clear.onClick = [this] { owner.engine.midiLearn.removeMappingForTarget (paramIndex); };
    }

    void update (int newTarget)
    {
        paramIndex = newTarget;
        auto& eng = owner.engine;

        if (MixerTarget::isMixer (paramIndex))
        {
            static const char* names[] = { "[Keverő] Bejövő hang (playback)", "[Keverő] Plugin hangerő", "[Keverő] Master" };
            const std::atomic<float>* gains[] = { &eng.inputGain, &eng.pluginGain, &eng.masterGain };
            const int i = MixerTarget::index (paramIndex);
            name.setText (hu (names[i]), juce::dontSendNotification);
            const float g = gains[i]->load();
            value.setText (g <= 0.0f ? juce::String ("-inf dB") : juce::String (juce::Decibels::gainToDecibels (g), 1) + " dB",
                           juce::dontSendNotification);
        }
        else
        {
            auto* plugin = eng.getPlugin();
            auto* p = plugin != nullptr ? plugin->getParameters()[paramIndex] : nullptr;
            if (p == nullptr) return;
            name.setText (juce::String (paramIndex) + ": " + p->getName (64), juce::dontSendNotification);
            value.setText (p->getCurrentValueAsText(), juce::dontSendNotification);
        }

        auto map = eng.midiLearn.describeMappingForTarget (paramIndex);
        mapping.setText (map, juce::dontSendNotification);
        clear.setEnabled (map.isNotEmpty());

        const bool learning = eng.midiLearn.getLearningTarget() == paramIndex;
        learn.setButtonText (learning ? hu ("Mozgasd…") : "Learn");
        learn.setColour (juce::TextButton::buttonColourId,
                         learning ? juce::Colours::darkred : getLookAndFeel().findColour (juce::TextButton::buttonColourId));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (2, 1);
        clear.setBounds (r.removeFromRight (60));
        r.removeFromRight (4);
        learn.setBounds (r.removeFromRight (120));
        r.removeFromRight (4);
        mapping.setBounds (r.removeFromRight (150));
        value.setBounds (r.removeFromRight (80));
        name.setBounds (r);
    }

private:
    ParameterPanel& owner;
    int paramIndex = -1;
    juce::Label name, value, mapping;
    juce::TextButton learn { "Learn" }, clear { hu ("Törlés") };
};

//==============================================================================
ParameterPanel::ParameterPanel (HostEngine& e) : engine (e)
{
    title.setText ("MIDI learn", juce::dontSendNotification);
    title.setFont (juce::FontOptions (18.0f, juce::Font::bold));
    hint.setText (hu ("Learn: kattints, majd mozgasd a MIDI kontrollert / fédert (CC, NRPN, RPN, pitch bend, aftertouch). "
                      "Érintéses tanulás: kattints, tekerd meg a gombot a plugin ablakában, majd a kontrollert."),
                  juce::dontSendNotification);
    hint.setColour (juce::Label::textColourId, juce::Colours::grey);

    filterBox.setTextToShowWhenEmpty (hu ("Szűrés név szerint…"), juce::Colours::grey);
    filterBox.onTextChange = [this] { rebuildFilter(); };

    touchLearnButton.onClick = [this]
    {
        touchLearnArmed = ! touchLearnArmed.load();
        touchedParam = -1;
        touchLearnButton.setColour (juce::TextButton::buttonColourId,
                                    touchLearnArmed ? juce::Colours::darkred
                                                    : getLookAndFeel().findColour (juce::TextButton::buttonColourId));
    };
    clearAllButton.onClick = [this] { engine.midiLearn.clearAll(); };
    passThroughToggle.onClick = [this] { engine.midiLearn.passThroughMapped = passThroughToggle.getToggleState(); };

    monitorTitle.setText (hu ("MIDI monitor (bejövő üzenetek)"), juce::dontSendNotification);
    monitor.setMultiLine (true);
    monitor.setReadOnly (true);
    monitor.setScrollbarsShown (true);
    monitor.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain));
    addAndMakeVisible (monitorTitle);
    addAndMakeVisible (monitor);

    list.setModel (this);
    list.setRowHeight (26);

    for (auto* c : std::initializer_list<juce::Component*> { &title, &hint, &filterBox, &touchLearnButton,
                                                              &clearAllButton, &passThroughToggle, &list })
        addAndMakeVisible (c);

    engine.midiLearn.addChangeListener (this);
    rebuildFilter();
    startTimerHz (10);
}

ParameterPanel::~ParameterPanel()
{
    engine.midiLearn.removeChangeListener (this);
    if (observed != nullptr)
        observed->removeListener (this);
}

void ParameterPanel::pluginChanged()
{
    if (observed != nullptr)
        observed->removeListener (this);

    observed = engine.getPlugin();
    if (observed != nullptr)
        observed->addListener (this);

    passThroughToggle.setToggleState (engine.midiLearn.passThroughMapped.load(), juce::dontSendNotification);
    rebuildFilter();
}

void ParameterPanel::rebuildFilter()
{
    visibleParams.clear();
    auto f = filterBox.getText().trim();

    for (int t : { MixerTarget::input, MixerTarget::plugin, MixerTarget::master })
        if (f.isEmpty() || hu ("keverő hangerő bejövő plugin master playback").containsIgnoreCase (f))
            visibleParams.add (t);

    if (auto* p = engine.getPlugin())
    {
        auto& params = p->getParameters();
        for (int i = 0; i < params.size(); ++i)
            if (f.isEmpty() || params[i]->getName (128).containsIgnoreCase (f))
                visibleParams.add (i);
    }
    list.updateContent();
    list.repaint();
}

juce::Component* ParameterPanel::refreshComponentForRow (int row, bool, juce::Component* existing)
{
    auto* r = dynamic_cast<Row*> (existing);
    if (row >= visibleParams.size())
    {
        delete existing;
        return nullptr;
    }
    if (r == nullptr)
    {
        delete existing;
        r = new Row (*this);
    }
    r->update (visibleParams[row]);
    return r;
}

void ParameterPanel::changeListenerCallback (juce::ChangeBroadcaster*)
{
    list.updateContent();
    for (int i = 0; i < visibleParams.size(); ++i)
        if (auto* r = dynamic_cast<Row*> (list.getComponentForRowNumber (i)))
            r->update (visibleParams[i]);
}

void ParameterPanel::timerCallback()
{
    // Rejtett fülön nincs munka (a MIDI monitor is leáll)
    const bool showing = isShowing();
    engine.monitorEnabled = showing;
    if (! showing)
        return;

    // Érintéses tanulás: a plugin GUI-n mozgatott paraméter learn módba kerül
    const int t = touchedParam.exchange (-1);
    if (touchLearnArmed && t >= 0)
    {
        touchLearnArmed = false;
        touchLearnButton.setColour (juce::TextButton::buttonColourId,
                                    getLookAndFeel().findColour (juce::TextButton::buttonColourId));
        engine.midiLearn.startLearning (t);

        filterBox.clear();
        rebuildFilter();
        const int row = visibleParams.indexOf (t);
        list.scrollToEnsureRowIsOnscreen (row);
        list.selectRow (row);
    }

    // MIDI monitor
    const auto mc = engine.monitorCounter.load();
    if (mc != lastMonitorCount)
    {
        lastMonitorCount = mc;
        auto lines = engine.getMidiMonitorLines();
        monitor.setText (lines.joinIntoString ("\n"), false);
        monitor.moveCaretToEnd();
    }

    // értékek frissítése a látható sorokban
    for (int i = list.getRowContainingPosition (0, 0), n = 0; i >= 0 && i < visibleParams.size() && n < 60; ++i, ++n)
        if (auto* r = dynamic_cast<Row*> (list.getComponentForRowNumber (i)))
            r->update (visibleParams[i]);
}

void ParameterPanel::audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index)
{
    if (touchLearnArmed)
        touchedParam = index;
}

void ParameterPanel::audioProcessorParameterChanged (juce::AudioProcessor* proc, int index, float)
{
    // Néhány VST2 plugin nem küld gesture-t, ezért a változást is figyeljük
    if (touchLearnArmed && touchedParam.load() < 0 && engine.midiLearn.getLearningTarget() == MidiLearnManager::none)
        if (auto* p = proc->getParameters()[index])
            if (p->isAutomatable() && ! p->isMetaParameter())
                touchedParam = index;
}

void ParameterPanel::resized()
{
    auto r = getLocalBounds().reduced (8);
    title.setBounds (r.removeFromTop (26));
    hint.setBounds (r.removeFromTop (36));
    auto bar = r.removeFromTop (28);
    filterBox.setBounds (bar.removeFromLeft (220));
    bar.removeFromLeft (8);
    touchLearnButton.setBounds (bar.removeFromLeft (150));
    bar.removeFromLeft (8);
    clearAllButton.setBounds (bar.removeFromLeft (120));
    bar.removeFromLeft (8);
    passThroughToggle.setBounds (bar);
    r.removeFromTop (6);
    auto right = r.removeFromRight (juce::jmin (380, r.getWidth() / 3));
    r.removeFromRight (6);
    monitorTitle.setBounds (right.removeFromTop (22));
    monitor.setBounds (right);
    list.setBounds (r);
}
