#pragma once
#include "HostEngine.h"

/** E-dob beállítások: csatorna, velocity görbe, áthallás szűrő, pad -> hang átírás. */
class DrumPanel : public juce::Component,
                  private juce::ListBoxModel,
                  private juce::Timer
{
public:
    explicit DrumPanel (HostEngine&);
    void resized() override;
    void refreshFromEngine();

private:
    HostEngine& engine;
    DrumMapper& dm;

    juce::Label title;
    juce::ToggleButton enableToggle { hu ("Mapping bekapcsolva") },
                       lowLatencyToggle { hu ("Alacsony késleltetésű MIDI") };
    juce::Label inChLabel, outChLabel, curveLabel, minVelLabel, lastHitLabel;
    juce::ComboBox inChBox, outChBox;
    juce::Slider curveSlider, minVelSlider;
    juce::TextButton padLearnButton { hu ("Pad tanulás (üss rá)") }, resetButton { hu ("Alaphelyzet (1:1)") };
    juce::ListBox list;

    bool padLearnArmed = false;
    juce::uint32 lastSeenHit = 0;
    std::array<double, 128> hitTime {};
    double lastFlashTime = 0.0;

    int getNumRows() override { return 128; }
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    juce::Component* refreshComponentForRow (int row, bool selected, juce::Component* existing) override;
    void timerCallback() override;

    class Row;
};
