#include "HostEngine.h"

HostEngine::HostEngine (juce::AudioDeviceManager& dm) : deviceManager (dm)
{
    keyboardState.addListener (&midiCollector);
    midiCollector.reset (sampleRate);
    deviceManager.addAudioCallback (this);
    deviceManager.addMidiInputDeviceCallback ({}, this); // minden engedélyezett MIDI bemenet
}

HostEngine::~HostEngine()
{
    deviceManager.removeMidiInputDeviceCallback ({}, this);
    deviceManager.removeAudioCallback (this);
    keyboardState.removeListener (&midiCollector);
    setPlugin (nullptr);
}

void HostEngine::preparePlugin (juce::AudioPluginInstance& p)
{
    p.setRateAndBufferSizeDetails (sampleRate, blockSize);
    p.prepareToPlay (sampleRate, blockSize);
}

void HostEngine::setPlugin (std::unique_ptr<juce::AudioPluginInstance> newPlugin)
{
    if (newPlugin != nullptr)
        preparePlugin (*newPlugin);

    std::unique_ptr<juce::AudioPluginInstance> old;
    {
        const juce::ScopedLock sl (pluginLock);
        old = std::move (plugin);
        plugin = std::move (newPlugin);
        midiLearn.setPlugin (plugin.get());
    }

    if (old != nullptr)
        old->releaseResources();
}

void HostEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    sampleRate = device->getCurrentSampleRate();
    blockSize  = device->getCurrentBufferSizeSamples();

    procBuffer.setSize (maxChannels, juce::jmax (blockSize, 4096));
    dryBuffer .setSize (maxChannels, juce::jmax (blockSize, 4096));
    midiBuffer.ensureSize (4096);
    midiCollector.reset (sampleRate);

    for (auto* s : { &smoothIn, &smoothPlug, &smoothMaster })
        s->reset (sampleRate, 0.02);
    smoothIn.setCurrentAndTargetValue (inputGain.load());
    smoothPlug.setCurrentAndTargetValue (pluginGain.load());
    smoothMaster.setCurrentAndTargetValue (masterGain.load());

    const juce::ScopedLock sl (pluginLock);
    if (plugin != nullptr)
    {
        plugin->releaseResources();
        preparePlugin (*plugin);
    }
    deviceRunning = true;
}

void HostEngine::audioDeviceStopped()
{
    const juce::ScopedLock sl (pluginLock);
    if (plugin != nullptr)
        plugin->releaseResources();
    deviceRunning = false;
}

void HostEngine::audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                                   float* const* outputs, int numOutputs,
                                                   int numSamples,
                                                   const juce::AudioIODeviceCallbackContext&)
{
    juce::ScopedNoDenormals noDenormals;

    numInputs = juce::jmin (numInputs, maxChannels);
    numSamples = juce::jmin (numSamples, procBuffer.getNumSamples());

    // 1) Bemenet bemásolása + csúcs
    float inPk = 0.0f;
    for (int ch = 0; ch < numInputs; ++ch)
    {
        if (inputs[ch] != nullptr)
        {
            dryBuffer.copyFrom (ch, 0, inputs[ch], numSamples);
            inPk = juce::jmax (inPk, dryBuffer.getMagnitude (ch, 0, numSamples));
        }
        else
            dryBuffer.clear (ch, 0, numSamples);
    }
    inputPeak = juce::jmax (inPk, inputPeak.load() * 0.9f);

    smoothIn.setTargetValue (inputGain.load());
    smoothPlug.setTargetValue (pluginGain.load());
    smoothMaster.setTargetValue (masterGain.load());

    // 2) Plugin feldolgozás
    int wetChannels = 0;
    midiBuffer.clear();
    midiCollector.removeNextBlockOfMessages (midiBuffer, numSamples);

    {
        const juce::ScopedTryLock tl (pluginLock);
        if (tl.isLocked() && plugin != nullptr && ! bypass.load())
        {
            const int pIn  = plugin->getTotalNumInputChannels();
            const int pOut = plugin->getTotalNumOutputChannels();
            const int pCh  = juce::jmin (maxChannels, juce::jmax (pIn, pOut));

            for (int ch = 0; ch < pCh; ++ch)
            {
                if (feedInputToPlugin.load() && ch < pIn && numInputs > 0)
                    procBuffer.copyFrom (ch, 0, dryBuffer, ch % numInputs, 0, numSamples); // mono bemenet -> sztereó
                else
                    procBuffer.clear (ch, 0, numSamples);
            }

            juce::AudioBuffer<float> view (procBuffer.getArrayOfWritePointers(), pCh, numSamples);
            plugin->processBlock (view, midiBuffer);
            wetChannels = pOut;
        }
    }

    // 3) Keverés: kimenet = dry * inputGain + wet * pluginGain, * master
    for (int ch = 0; ch < numOutputs; ++ch)
        if (outputs[ch] != nullptr)
            juce::FloatVectorOperations::clear (outputs[ch], numSamples);

    float outPk = 0.0f;
    for (int i = 0; i < numSamples; ++i)
    {
        const float gIn = smoothIn.getNextValue();
        const float gPl = smoothPlug.getNextValue();
        const float gMs = smoothMaster.getNextValue();

        for (int ch = 0; ch < numOutputs; ++ch)
        {
            if (outputs[ch] == nullptr) continue;

            float s = 0.0f;
            if (numInputs > 0)
                s += dryBuffer.getSample (ch % numInputs, i) * gIn;
            if (wetChannels > 0)
                s += procBuffer.getSample (ch % wetChannels, i) * gPl;

            s *= gMs;
            outputs[ch][i] = s;
            outPk = juce::jmax (outPk, std::abs (s));
        }
    }
    outputPeak = juce::jmax (outPk, outputPeak.load() * 0.9f);
}

void HostEngine::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    if (message.isActiveSense() || message.isMidiClock())
        return;

    lastMidiChannel = message.getChannel();
    if (message.isNoteOn())            { lastMidiType = 1; lastMidiData1 = message.getNoteNumber(); lastMidiData2 = message.getVelocity(); }
    else if (message.isNoteOff())      { lastMidiType = 2; lastMidiData1 = message.getNoteNumber(); lastMidiData2 = 0; }
    else if (message.isController())   { lastMidiType = 3; lastMidiData1 = message.getControllerNumber(); lastMidiData2 = message.getControllerValue(); }
    else if (message.isPitchWheel())   { lastMidiType = 4; lastMidiData1 = message.getPitchWheelValue(); lastMidiData2 = 0; }
    else                               { lastMidiType = 5; }
    midiCounter.fetch_add (1);

    // 1) MIDI learn / hozzárendelt CC-k
    if (midiLearn.handleMidi (message))
        return;

    // 2) E-dob mapping
    juce::MidiMessage m (message);
    if (! drumMapper.process (m))
        return;

    // 3) Tovább a pluginnak (időbélyeg megmarad)
    midiCollector.addMessageToQueue (m);
}
