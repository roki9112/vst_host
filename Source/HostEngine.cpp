#include "HostEngine.h"

HostEngine::HostEngine (juce::AudioDeviceManager& dm) : deviceManager (dm)
{
    keyboardState.addListener (&midiCollector);
    midiCollector.reset (sampleRate);

    // MIDI learn -> keverő hangerők (a csúszkákkal azonos skálán)
    midiLearn.onMixerValue = [this] (int target, float norm)
    {
        const float db = (float) faderRange().convertFrom0to1 (norm);
        const float gain = db <= -60.0f ? 0.0f : juce::Decibels::decibelsToGain (db);
        switch (target)
        {
            case MixerTarget::input:  inputGain  = gain; break;
            case MixerTarget::plugin: pluginGain = gain; break;
            case MixerTarget::master: masterGain = gain; break;
            default: return;
        }
        const auto i = (size_t) MixerTarget::index (target);
        mixerDbFromMidi[i] = db;
        mixerMidiCounter[i].fetch_add (1);
    };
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
    {
        const juce::SpinLock::ScopedLockType sl (midiFifoWriteLock);
        midiFifo.reset(); // leállás alatt felgyűlt régi ütések ne szóljanak
    }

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

    // Alacsony késleltetésű MIDI: a beérkezett üzenetek azonnal, a blokk elejére
    {
        int start1, size1, start2, size2;
        midiFifo.prepareToRead (midiFifo.getNumReady(), start1, size1, start2, size2);
        for (int i = 0; i < size1; ++i) midiBuffer.addEvent (midiRing[(size_t) (start1 + i)].data, midiRing[(size_t) (start1 + i)].size, 0);
        for (int i = 0; i < size2; ++i) midiBuffer.addEvent (midiRing[(size_t) (start2 + i)].data, midiRing[(size_t) (start2 + i)].size, 0);
        midiFifo.finishedRead (size1 + size2);
    }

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

    // 3) Keverés: kimenet = (dry * inputGain + wet * pluginGain) * master
    float outPk = 0.0f;
    const bool ramping = smoothIn.isSmoothing() || smoothPlug.isSmoothing() || smoothMaster.isSmoothing();

    if (! ramping)
    {
        // Gyors út (szinte mindig ez fut): vektoros (SIMD) műveletek
        const float gMs = smoothMaster.getCurrentValue();
        const float gIn = smoothIn.getCurrentValue() * gMs;
        const float gPl = smoothPlug.getCurrentValue() * gMs;

        for (int ch = 0; ch < numOutputs; ++ch)
        {
            auto* out = outputs[ch];
            if (out == nullptr) continue;

            if (numInputs > 0 && gIn > 0.0f)
                juce::FloatVectorOperations::copyWithMultiply (out, dryBuffer.getReadPointer (ch % numInputs), gIn, numSamples);
            else
                juce::FloatVectorOperations::clear (out, numSamples);

            if (wetChannels > 0 && gPl > 0.0f)
                juce::FloatVectorOperations::addWithMultiply (out, procBuffer.getReadPointer (ch % wetChannels), gPl, numSamples);

            const auto range = juce::FloatVectorOperations::findMinAndMax (out, numSamples);
            outPk = juce::jmax (outPk, -range.getStart(), range.getEnd());
        }
    }
    else
    {
        // Hangerő-változás közben (kb. 20 ms): mintánkénti, kattanásmentes áttűnés
        for (int ch = 0; ch < numOutputs; ++ch)
            if (outputs[ch] != nullptr)
                juce::FloatVectorOperations::clear (outputs[ch], numSamples);

        for (int i = 0; i < numSamples; ++i)
        {
            const float gMs = smoothMaster.getNextValue();
            const float gIn = smoothIn.getNextValue() * gMs;
            const float gPl = smoothPlug.getNextValue() * gMs;

            for (int ch = 0; ch < numOutputs; ++ch)
            {
                if (outputs[ch] == nullptr) continue;

                float s = 0.0f;
                if (numInputs > 0)
                    s += dryBuffer.getSample (ch % numInputs, i) * gIn;
                if (wetChannels > 0)
                    s += procBuffer.getSample (ch % wetChannels, i) * gPl;

                outputs[ch][i] = s;
                outPk = juce::jmax (outPk, std::abs (s));
            }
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
    if (monitorEnabled.load())
        addToMonitor (message);

    // 1) MIDI learn / hozzárendelt CC-k
    if (midiLearn.handleMidi (message))
        return;

    // 2) E-dob mapping
    juce::MidiMessage m (message);
    if (! drumMapper.process (m))
        return;

    // 3) Tovább a pluginnak
    if (lowLatencyMidi.load() && m.getRawDataSize() <= 3)
    {
        // több MIDI eszköz is írhat egyszerre -> rövid spinlock (csak a MIDI szálak között)
        const juce::SpinLock::ScopedLockType sl (midiFifoWriteLock);
        int start1, size1, start2, size2;
        midiFifo.prepareToWrite (1, start1, size1, start2, size2);
        if (size1 > 0)
        {
            auto& e = midiRing[(size_t) start1];
            e.size = m.getRawDataSize();
            std::memcpy (e.data, m.getRawData(), (size_t) e.size);
            midiFifo.finishedWrite (1);
        }
    }
    else
    {
        midiCollector.addMessageToQueue (m); // időbélyeg szerint, egyenletes időzítés
    }
}

void HostEngine::addToMonitor (const juce::MidiMessage& m)
{
    const int n = juce::jmin (m.getRawDataSize(), 24);
    juce::String line = juce::String::toHexString (m.getRawData(), n, 1);
    if (m.getRawDataSize() > n) line << " ...";
    line = line.toUpperCase().paddedRight (' ', 12) + "  " + m.getDescription();

    const juce::ScopedLock sl (monitorLock);
    monitorLines.add (line);
    if (monitorLines.size() > 60)
        monitorLines.removeRange (0, monitorLines.size() - 60);
    monitorCounter.fetch_add (1);
}
