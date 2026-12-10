#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>

// UTF-8 szövegekhez (ékezetes magyar feliratok)
inline juce::String hu (const char* s) { return juce::String::fromUTF8 (s); }

inline juce::String noteName (int n)
{
    return juce::String (n) + " (" + juce::MidiMessage::getMidiNoteName (n, true, true, 3) + ")";
}

//==============================================================================
/** MIDI learn: MIDI CC / pitch bend -> plugin paraméter hozzárendelések.
    A handleMidi() a MIDI szálon fut, a UI az üzenetszálon olvas. */
class MidiLearnManager : public juce::ChangeBroadcaster
{
public:
    static constexpr int pitchBendCC = 128; // pitch bend "CC"-ként kezelve

    struct Mapping
    {
        int paramIndex = -1;
        int channel = 0;      // 1..16, 0 = bármely
        int cc = -1;          // 0..127, 128 = pitch bend
        float minValue = 0.0f, maxValue = 1.0f;
    };

    void setPlugin (juce::AudioPluginInstance* p)
    {
        const juce::ScopedLock sl (lock);
        plugin = p;
        mappings.clear();
        learningParam = -1;
        sendChangeMessage();
    }

    /** true, ha az üzenetet elnyelte (tanulás vagy hozzárendelt CC). */
    bool handleMidi (const juce::MidiMessage& m)
    {
        int cc = -1, value7 = 0;
        float norm = 0.0f;

        if (m.isController())
        {
            cc = m.getControllerNumber();
            value7 = m.getControllerValue();
            norm = (float) value7 / 127.0f;
        }
        else if (m.isPitchWheel())
        {
            cc = pitchBendCC;
            norm = (float) m.getPitchWheelValue() / 16383.0f;
        }
        else
            return false;

        const juce::ScopedLock sl (lock);
        if (plugin == nullptr)
            return false;

        const int learnIdx = learningParam.load();
        if (learnIdx >= 0)
        {
            mappings.removeIf ([&] (const Mapping& x) { return x.paramIndex == learnIdx
                                                            || (x.cc == cc && x.channel == m.getChannel()); });
            Mapping nm;
            nm.paramIndex = learnIdx;
            nm.channel = m.getChannel();
            nm.cc = cc;
            mappings.add (nm);
            learningParam = -1;
            sendChangeMessage();
            return true;
        }

        bool consumed = false;
        auto& params = plugin->getParameters();

        for (auto& mp : mappings)
        {
            if (mp.cc != cc || (mp.channel != 0 && mp.channel != m.getChannel()))
                continue;

            if (auto* p = params[mp.paramIndex])
            {
                p->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, mp.minValue + norm * (mp.maxValue - mp.minValue)));
                consumed = true;
            }
        }
        return consumed && ! passThroughMapped.load();
    }

    void startLearning (int paramIndex) { learningParam = paramIndex; sendChangeMessage(); }
    void cancelLearning()               { learningParam = -1; sendChangeMessage(); }
    int  getLearningParam() const       { return learningParam.load(); }

    void removeMappingForParam (int paramIndex)
    {
        const juce::ScopedLock sl (lock);
        mappings.removeIf ([&] (const Mapping& x) { return x.paramIndex == paramIndex; });
        sendChangeMessage();
    }

    void clearAll()
    {
        const juce::ScopedLock sl (lock);
        mappings.clear();
        sendChangeMessage();
    }

    juce::String describeMappingForParam (int paramIndex) const
    {
        const juce::ScopedLock sl (lock);
        for (auto& mp : mappings)
            if (mp.paramIndex == paramIndex)
                return (mp.cc == pitchBendCC ? juce::String ("Pitch bend") : "CC " + juce::String (mp.cc))
                       + (mp.channel > 0 ? " / ch " + juce::String (mp.channel) : juce::String (" / omni"));
        return {};
    }

    std::unique_ptr<juce::XmlElement> toXml() const
    {
        auto xml = std::make_unique<juce::XmlElement> ("MIDILEARN");
        const juce::ScopedLock sl (lock);
        xml->setAttribute ("passThrough", passThroughMapped.load());
        for (auto& mp : mappings)
        {
            auto* e = xml->createNewChildElement ("MAP");
            e->setAttribute ("param", mp.paramIndex);
            e->setAttribute ("channel", mp.channel);
            e->setAttribute ("cc", mp.cc);
            e->setAttribute ("min", mp.minValue);
            e->setAttribute ("max", mp.maxValue);
        }
        return xml;
    }

    void fromXml (const juce::XmlElement& xml)
    {
        const juce::ScopedLock sl (lock);
        mappings.clear();
        passThroughMapped = xml.getBoolAttribute ("passThrough", false);
        for (auto* e : xml.getChildWithTagNameIterator ("MAP"))
        {
            Mapping mp;
            mp.paramIndex = e->getIntAttribute ("param", -1);
            mp.channel    = e->getIntAttribute ("channel", 0);
            mp.cc         = e->getIntAttribute ("cc", -1);
            mp.minValue   = (float) e->getDoubleAttribute ("min", 0.0);
            mp.maxValue   = (float) e->getDoubleAttribute ("max", 1.0);
            if (mp.paramIndex >= 0 && mp.cc >= 0)
                mappings.add (mp);
        }
        sendChangeMessage();
    }

    /** Ha true, a hozzárendelt CC a pluginhoz is továbbmegy. */
    std::atomic<bool> passThroughMapped { false };

private:
    juce::CriticalSection lock;
    juce::AudioPluginInstance* plugin = nullptr;
    juce::Array<Mapping> mappings;
    std::atomic<int> learningParam { -1 };
};

//==============================================================================
/** E-dob előfeldolgozás: csatornaszűrés, hangjegy átírás, velocity görbe,
    áthallás (crosstalk) szűrés minimum velocityvel. */
class DrumMapper
{
public:
    DrumMapper() { resetMap(); }

    void resetMap()
    {
        for (int i = 0; i < 128; ++i)
            noteMap[(size_t) i] = i;
    }

    /** false = az üzenetet el kell dobni. A MIDI szálon fut. */
    bool process (juce::MidiMessage& m)
    {
        const int inCh = inputChannel.load();
        if (inCh > 0 && m.getChannel() != inCh)
            return false;

        if (! enabled.load())
            return true;

        const bool isNote = m.isNoteOnOrOff() || m.isAftertouch();
        if (! isNote)
        {
            applyOutChannel (m);
            return true;
        }

        const int inNote = m.getNoteNumber();
        const int outNote = noteMap[(size_t) inNote].load();

        if (m.isNoteOn())
        {
            lastHitNote = inNote;
            lastHitVelocity = m.getVelocity();
            hitCounter.fetch_add (1);

            if (m.getVelocity() < minVelocity.load())
                return false; // áthallás / ghost ütés

            if (outNote < 0)
                return false;

            const float v = (float) m.getVelocity() / 127.0f;
            const int newVel = juce::jlimit (1, 127, juce::roundToInt (127.0f * std::pow (v, velocityCurve.load())));
            const auto ts = m.getTimeStamp();
            m = juce::MidiMessage::noteOn (m.getChannel(), outNote, (juce::uint8) newVel);
            m.setTimeStamp (ts);
        }
        else
        {
            if (outNote < 0)
                return false;
            m.setNoteNumber (outNote);
        }

        applyOutChannel (m);
        return true;
    }

    std::unique_ptr<juce::XmlElement> toXml() const
    {
        auto xml = std::make_unique<juce::XmlElement> ("DRUMMAP");
        xml->setAttribute ("enabled", enabled.load());
        xml->setAttribute ("inCh", inputChannel.load());
        xml->setAttribute ("outCh", outputChannel.load());
        xml->setAttribute ("curve", velocityCurve.load());
        xml->setAttribute ("minVel", minVelocity.load());
        juce::StringArray s;
        for (auto& n : noteMap) s.add (juce::String (n.load()));
        xml->setAttribute ("map", s.joinIntoString (","));
        return xml;
    }

    void fromXml (const juce::XmlElement& xml)
    {
        enabled       = xml.getBoolAttribute ("enabled", true);
        inputChannel  = xml.getIntAttribute ("inCh", 0);
        outputChannel = xml.getIntAttribute ("outCh", 0);
        velocityCurve = (float) xml.getDoubleAttribute ("curve", 1.0);
        minVelocity   = xml.getIntAttribute ("minVel", 0);
        auto s = juce::StringArray::fromTokens (xml.getStringAttribute ("map"), ",", {});
        resetMap();
        for (int i = 0; i < juce::jmin (128, s.size()); ++i)
            noteMap[(size_t) i] = juce::jlimit (-1, 127, s[i].getIntValue());
    }

    std::array<std::atomic<int>, 128> noteMap;      // -1 = némítás
    std::atomic<bool>  enabled { true };
    std::atomic<int>   inputChannel { 0 };          // 0 = omni
    std::atomic<int>   outputChannel { 0 };         // 0 = változatlan
    std::atomic<float> velocityCurve { 1.0f };      // <1 = érzékenyebb, >1 = keményebb
    std::atomic<int>   minVelocity { 0 };

    std::atomic<int>   lastHitNote { -1 }, lastHitVelocity { 0 };
    std::atomic<juce::uint32> hitCounter { 0 };

private:
    void applyOutChannel (juce::MidiMessage& m)
    {
        const int oc = outputChannel.load();
        if (oc > 0 && m.getChannel() > 0)
            m.setChannel (oc);
    }
};
