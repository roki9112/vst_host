#include "DrumPanel.h"

class DrumPanel::Row : public juce::Component
{
public:
    explicit Row (DrumPanel& o) : owner (o)
    {
        setInterceptsMouseClicks (false, true);
        addAndMakeVisible (inLabel);
        addAndMakeVisible (arrow);
        addAndMakeVisible (outBox);
        arrow.setText (hu ("→"), juce::dontSendNotification);
        arrow.setJustificationType (juce::Justification::centred);

        outBox.addItem (hu ("— némítás —"), 1);
        for (int n = 0; n < 128; ++n)
            outBox.addItem (noteName (n), n + 2);

        outBox.onChange = [this]
        {
            if (note >= 0)
                owner.dm.noteMap[(size_t) note] = outBox.getSelectedId() - 2;
        };
    }

    void update (int newNote)
    {
        note = newNote;
        inLabel.setText (hu ("Be: ") + noteName (note), juce::dontSendNotification);
        outBox.setSelectedId (owner.dm.noteMap[(size_t) note].load() + 2, juce::dontSendNotification);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (4, 2);
        inLabel.setBounds (r.removeFromLeft (140));
        arrow.setBounds (r.removeFromLeft (30));
        outBox.setBounds (r.removeFromLeft (200));
    }

private:
    DrumPanel& owner;
    int note = -1;
    juce::Label inLabel, arrow;
    juce::ComboBox outBox;
};

//==============================================================================
DrumPanel::DrumPanel (HostEngine& e) : engine (e), dm (e.drumMapper)
{
    title.setText (hu ("E-dob / MIDI vezérlés"), juce::dontSendNotification);
    title.setFont (juce::FontOptions (18.0f, juce::Font::bold));

    inChLabel.setText (hu ("Bemeneti csatorna"), juce::dontSendNotification);
    outChLabel.setText (hu ("Kimeneti csatorna"), juce::dontSendNotification);
    curveLabel.setText (hu ("Velocity görbe"), juce::dontSendNotification);
    minVelLabel.setText (hu ("Áthallás szűrő (min. vel.)"), juce::dontSendNotification);

    inChBox.addItem ("Omni", 1);
    outChBox.addItem (hu ("Változatlan"), 1);
    for (int i = 1; i <= 16; ++i)
    {
        inChBox.addItem (juce::String (i), i + 1);
        outChBox.addItem (juce::String (i), i + 1);
    }
    inChBox.onChange  = [this] { dm.inputChannel  = inChBox.getSelectedId() - 1; };
    outChBox.onChange = [this] { dm.outputChannel = outChBox.getSelectedId() - 1; };

    curveSlider.setRange (0.3, 3.0, 0.01);
    curveSlider.setSkewFactorFromMidPoint (1.0);
    curveSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 60, 20);
    curveSlider.setTooltip (hu ("<1: halk ütés is hangosabb, >1: keményebb ütés kell"));
    curveSlider.onValueChange = [this] { dm.velocityCurve = (float) curveSlider.getValue(); };

    minVelSlider.setRange (0, 60, 1);
    minVelSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 60, 20);
    minVelSlider.onValueChange = [this] { dm.minVelocity = (int) minVelSlider.getValue(); };

    enableToggle.onClick = [this] { dm.enabled = enableToggle.getToggleState(); };
    lowLatencyToggle.setTooltip (hu ("Be: az ütés azonnal szól (kisebb késés, dobhoz ajánlott). "
                                     "Ki: időbélyeg szerinti, egyenletes időzítés, de kb. egy buffernyi plusz késés."));
    lowLatencyToggle.onClick = [this] { engine.lowLatencyMidi = lowLatencyToggle.getToggleState(); };

    padLearnButton.onClick = [this]
    {
        padLearnArmed = ! padLearnArmed;
        lastSeenHit = dm.hitCounter.load();
        padLearnButton.setColour (juce::TextButton::buttonColourId,
                                  padLearnArmed ? juce::Colours::darkred
                                                : getLookAndFeel().findColour (juce::TextButton::buttonColourId));
    };
    resetButton.onClick = [this] { dm.resetMap(); list.updateContent(); refreshFromEngine(); };

    lastHitLabel.setColour (juce::Label::textColourId, juce::Colours::lightgreen);

    list.setModel (this);
    list.setRowHeight (26);

    for (auto* c : std::initializer_list<juce::Component*> { &title, &enableToggle, &inChLabel, &outChLabel, &curveLabel,
                                                              &minVelLabel, &inChBox, &outChBox, &curveSlider, &minVelSlider,
                                                              &padLearnButton, &resetButton, &lastHitLabel, &list, &lowLatencyToggle })
        addAndMakeVisible (c);

    refreshFromEngine();
    startTimerHz (30);
}

void DrumPanel::refreshFromEngine()
{
    enableToggle.setToggleState (dm.enabled.load(), juce::dontSendNotification);
    lowLatencyToggle.setToggleState (engine.lowLatencyMidi.load(), juce::dontSendNotification);
    inChBox.setSelectedId (dm.inputChannel.load() + 1, juce::dontSendNotification);
    outChBox.setSelectedId (dm.outputChannel.load() + 1, juce::dontSendNotification);
    curveSlider.setValue (dm.velocityCurve.load(), juce::dontSendNotification);
    minVelSlider.setValue (dm.minVelocity.load(), juce::dontSendNotification);

    for (int i = 0; i < 128; ++i)
        if (auto* r = dynamic_cast<Row*> (list.getComponentForRowNumber (i)))
            r->update (i);
}

void DrumPanel::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected)
{
    const double age = juce::Time::getMillisecondCounterHiRes() - hitTime[(size_t) row];
    if (age < 400.0)
        g.fillAll (juce::Colours::green.withAlpha ((float) (0.6 * (1.0 - age / 400.0))));
    else if (selected)
        g.fillAll (juce::Colours::blue.withAlpha (0.3f));

    juce::ignoreUnused (w, h);
}

juce::Component* DrumPanel::refreshComponentForRow (int row, bool, juce::Component* existing)
{
    auto* r = dynamic_cast<Row*> (existing);
    if (row < 0 || row >= 128) { delete existing; return nullptr; }
    if (r == nullptr) { delete existing; r = new Row (*this); }
    r->update (row);
    return r;
}

void DrumPanel::timerCallback()
{
    if (! isShowing())
        return; // rejtett fülön nincs újrarajzolás

    const double now = juce::Time::getMillisecondCounterHiRes();
    const auto c = dm.hitCounter.load();
    if (c != lastSeenHit)
    {
        lastFlashTime = now;
        lastSeenHit = c;
        const int n = dm.lastHitNote.load();
        if (n >= 0 && n < 128)
        {
            hitTime[(size_t) n] = juce::Time::getMillisecondCounterHiRes();
            lastHitLabel.setText (hu ("Utolsó ütés: ") + noteName (n) + "  vel " + juce::String (dm.lastHitVelocity.load()),
                                  juce::dontSendNotification);

            if (padLearnArmed)
            {
                padLearnArmed = false;
                padLearnButton.setColour (juce::TextButton::buttonColourId,
                                          getLookAndFeel().findColour (juce::TextButton::buttonColourId));
                list.selectRow (n);
                list.scrollToEnsureRowIsOnscreen (n);
            }
        }
    }

    // csak az ütésjelzés lecsengése alatt kell rajzolni
    if (now - lastFlashTime < 450.0)
        list.repaint();
}

void DrumPanel::resized()
{
    auto r = getLocalBounds().reduced (8);
    title.setBounds (r.removeFromTop (26));

    auto row1 = r.removeFromTop (28);
    enableToggle.setBounds (row1.removeFromLeft (180));
    inChLabel.setBounds (row1.removeFromLeft (120));
    inChBox.setBounds (row1.removeFromLeft (90));
    row1.removeFromLeft (12);
    outChLabel.setBounds (row1.removeFromLeft (120));
    outChBox.setBounds (row1.removeFromLeft (110));
    row1.removeFromLeft (12);
    lowLatencyToggle.setBounds (row1.removeFromLeft (220));

    r.removeFromTop (4);
    auto row2 = r.removeFromTop (28);
    curveLabel.setBounds (row2.removeFromLeft (110));
    curveSlider.setBounds (row2.removeFromLeft (260));
    row2.removeFromLeft (12);
    minVelLabel.setBounds (row2.removeFromLeft (170));
    minVelSlider.setBounds (row2.removeFromLeft (260));

    r.removeFromTop (4);
    auto row3 = r.removeFromTop (28);
    padLearnButton.setBounds (row3.removeFromLeft (180));
    row3.removeFromLeft (8);
    resetButton.setBounds (row3.removeFromLeft (150));
    row3.removeFromLeft (12);
    lastHitLabel.setBounds (row3);

    r.removeFromTop (6);
    list.setBounds (r);
}
