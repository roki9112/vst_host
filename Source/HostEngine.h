#pragma once
#include "MidiProcessing.h"

/** Audio + MIDI motor: bemenet -> (plugin) -> kimenet, dry/wet keverés. */
class HostEngine : public juce::AudioIODeviceCallback,
                   public juce::MidiInputCallback
{
public:
    explicit HostEngine (juce::AudioDeviceManager&);
    ~HostEngine() override;

    /** Üzenetszálról hívandó. A régi plugint felszabadítja. */
    void setPlugin (std::unique_ptr<juce::AudioPluginInstance> newPlugin);
    juce::AudioPluginInstance* getPlugin() const noexcept { return plugin.get(); }

    double getSampleRate() const noexcept { return sampleRate; }
    int    getBlockSize()  const noexcept { return blockSize; }

    // Keverő (lineáris gain)
    std::atomic<float> inputGain  { 1.0f };  // bejövő (dry) hang a kimeneten
    std::atomic<float> pluginGain { 1.0f };  // plugin kimenete (wet)
    std::atomic<float> masterGain { 1.0f };
    std::atomic<bool>  feedInputToPlugin { true };  // effektnél kell, hangszernél lehet ki
    std::atomic<bool>  bypass { false };

    // Kijelzéshez
    std::atomic<float> inputPeak { 0.0f }, outputPeak { 0.0f };
    std::atomic<int>   lastMidiType { 0 }, lastMidiData1 { 0 }, lastMidiData2 { 0 }, lastMidiChannel { 0 };
    std::atomic<juce::uint32> midiCounter { 0 };

    MidiLearnManager midiLearn;
    DrumMapper drumMapper;
    juce::MidiKeyboardState keyboardState;

    // AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                           float* const* outputs, int numOutputs,
                                           int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;

    // MidiInputCallback
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;

private:
    juce::AudioDeviceManager& deviceManager;
    juce::CriticalSection pluginLock;
    std::unique_ptr<juce::AudioPluginInstance> plugin;

    juce::MidiMessageCollector midiCollector;
    juce::MidiBuffer midiBuffer;
    juce::AudioBuffer<float> procBuffer, dryBuffer;

    juce::SmoothedValue<float> smoothIn, smoothPlug, smoothMaster;

    double sampleRate = 44100.0;
    int blockSize = 512;
    bool deviceRunning = false;

    static constexpr int maxChannels = 64;

    void preparePlugin (juce::AudioPluginInstance&);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HostEngine)
};
