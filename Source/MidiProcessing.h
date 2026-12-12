#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <functional>

// UTF-8 szövegekhez (ékezetes magyar feliratok)
inline juce::String hu (const char* s) { return juce::String::fromUTF8 (s); }

inline juce::String noteName (int n)
{
    return juce::String (n) + " (" + juce::MidiMessage::getMidiNoteName (n, true, true, 3) + ")";
}

//==============================================================================
/** Keverő hangerő célok (MIDI learn) és a féder-skála (ugyanaz, mint a csúszkáké). */
namespace MixerTarget
{
    constexpr int input = -10, plugin = -11, master = -12;
    inline bool isMixer (int t) { return t <= input && t >= master; }
    inline int  index (int t)   { return input - t; } // 0, 1, 2
}

inline juce::NormalisableRange<double> faderRange()
{
    juce::NormalisableRange<double> r (-60.0, 12.0);
    r.setSkewForCentre (-12.0);
    return r;
}

//==============================================================================
/** MIDI forrás: CC, NRPN, RPN, pitch bend, channel pressure, poly aftertouch. */
struct MidiSource
{
    enum Type { CC = 0, NRPN, RPN, PitchBend, ChannelPressure, PolyAftertouch };
    int type = CC;
    int channel = 0;   // 1..16
    int number = 0;    // CC szám / NRPN-RPN paraméter (MSB*128+LSB) / hang szám

    bool operator== (const MidiSource& o) const { return type == o.type && channel == o.channel && number == o.number; }

    juce::String describe() const
    {
        juce::String s;
        switch (type)
        {
            case CC:              s = "CC " + juce::String (number); break;
            case NRPN:            s = "NRPN " + juce::String (number >> 7) + ":" + juce::String (number & 127); break;
            case RPN:             s = "RPN " + juce::String (number >> 7) + ":" + juce::String (number & 127); break;
            case PitchBend:       s = "Pitch bend"; break;
            case ChannelPressure: s = "Ch. pressure"; break;
            case PolyAftertouch:  s = "Poly AT " + juce::String (number); break;
            default: break;
        }
        return s + " / ch " + juce::String (channel);
    }
};

/** Bejövő MIDI -> (forrás, 0..1 érték). NRPN/RPN sorozatokat (CC 99/98/101/100 + 6/38) összerakja. */
class MidiSourceParser
{
public:
    /** true, ha értékes eseményt adott vissza. 'protocol' = csak paraméterválasztó CC volt. */
    bool parse (const juce::MidiMessage& m, MidiSource& src, float& value, bool& protocol)
    {
        protocol = false;
        const int ch = juce::jlimit (1, 16, m.getChannel());
        auto& st = state[(size_t) ch];
        src.channel = ch;

        if (m.isController())
        {
            const int cc = m.getControllerNumber(), v = m.getControllerValue();
            switch (cc)
            {
                case 99:  st.msb = v; st.rpn = false; st.active = true; protocol = true; return false;
                case 98:  st.lsb = v; st.rpn = false; st.active = true; protocol = true; return false;
                case 101: st.msb = v; st.rpn = true;  st.active = ! (v == 127 && st.lsb == 127); protocol = true; return false;
                case 100: st.lsb = v; st.rpn = true;  st.active = ! (v == 127 && st.msb == 127); protocol = true; return false;
                case 96: case 97: if (st.active) { protocol = true; return false; } break;
                case 6:
                    if (st.active)
                    {
                        st.dataMsb = v;
                        src.type = st.rpn ? MidiSource::RPN : MidiSource::NRPN;
                        src.number = st.msb * 128 + st.lsb;
                        value = (float) v / 127.0f;
                        return true;
                    }
                    break;
                case 38:
                    if (st.active)
                    {
                        src.type = st.rpn ? MidiSource::RPN : MidiSource::NRPN;
                        src.number = st.msb * 128 + st.lsb;
                        value = (float) (st.dataMsb * 128 + v) / 16383.0f;
                        return true;
                    }
                    break;
                default: break;
            }
            src.type = MidiSource::CC;
            src.number = cc;
            value = (float) v / 127.0f;
            return true;
        }
        if (m.isPitchWheel())
        {
            src.type = MidiSource::PitchBend; src.number = 0;
            value = (float) m.getPitchWheelValue() / 16383.0f;
            return true;
        }
        if (m.isChannelPressure())
        {
            src.type = MidiSource::ChannelPressure; src.number = 0;
            value = (float) m.getChannelPressureValue() / 127.0f;
            return true;
        }
        if (m.isAftertouch())
        {
            src.type = MidiSource::PolyAftertouch; src.number = m.getNoteNumber();
            value = (float) m.getAfterTouchValue() / 127.0f;
            return true;
        }
        return false;
    }

private:
    struct ChannelState { int msb = 127, lsb = 127, dataMsb = 0; bool rpn = false, active = false; };
    std::array<ChannelState, 17> state {};
};

//==============================================================================
/** MIDI learn: MIDI forrás -> plugin paraméter vagy keverő hangerő.
    A handleMidi() a MIDI szálon fut, a UI az üzenetszálon olvas. */
class MidiLearnManager : public juce::ChangeBroadcaster
{
public:
    static constexpr int none = -1;

    struct Mapping
    {
        int target = none;    // >= 0: plugin paraméter index, MixerTarget::*: keverő
        MidiSource source;
        float minValue = 0.0f, maxValue = 1.0f;
    };

    /** Keverő célok beállítása (a HostEngine adja meg). */
    std::function<void (int target, float normValue)> onMixerValue;

    void setPlugin (juce::AudioPluginInstance* p)
    {
        const juce::ScopedLock sl (lock);
        plugin = p;
        mappings.removeIf ([] (const Mapping& x) { return x.target >= 0; }); // a keverő hozzárendelések maradnak
        if (learningTarget.load() >= 0)
            learningTarget = none;
        sendChangeMessage();
    }

    /** true, ha az üzenetet elnyelte (tanulás vagy hozzárendelt forrás). */
    bool handleMidi (const juce::MidiMessage& m)
    {
        MidiSource src;
        float norm = 0.0f;
        bool protocol = false;

        const juce::ScopedLock sl (lock);
        if (! parser.parse (m, src, norm, protocol))
            return false;

        const int learnTarget = learningTarget.load();
        if (learnTarget != none)
        {
            mappings.removeIf ([&] (const Mapping& x) { return x.target == learnTarget || x.source == src; });
            Mapping nm;
            nm.target = learnTarget;
            nm.source = src;
            mappings.add (nm);
            learningTarget = none;
            sendChangeMessage();
            return true;
        }

        bool consumed = false;
        for (auto& mp : mappings)
        {
            if (! (mp.source == src))
                continue;

            const float v = juce::jlimit (0.0f, 1.0f, mp.minValue + norm * (mp.maxValue - mp.minValue));

            if (mp.target >= 0)
            {
                if (plugin != nullptr)
                    if (auto* p = plugin->getParameters()[mp.target])
                    {
                        p->setValueNotifyingHost (v);
                        consumed = true;
                    }
            }
            else if (MixerTarget::isMixer (mp.target) && onMixerValue)
            {
                onMixerValue (mp.target, v);
                consumed = true;
            }
        }
        return consumed && ! passThroughMapped.load();
    }

    void startLearning (int target) { learningTarget = target; sendChangeMessage(); }
    void cancelLearning()           { learningTarget = none; sendChangeMessage(); }
    int  getLearningTarget() const  { return learningTarget.load(); }

    void removeMappingForTarget (int target)
    {
        const juce::ScopedLock sl (lock);
        mappings.removeIf ([&] (const Mapping& x) { return x.target == target; });
        sendChangeMessage();
    }

    void clearAll()
    {
        const juce::ScopedLock sl (lock);
        mappings.clear();
        sendChangeMessage();
    }

    juce::String describeMappingForTarget (int target) const
    {
        const juce::ScopedLock sl (lock);
        for (auto& mp : mappings)
            if (mp.target == target)
                return mp.source.describe();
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
            e->setAttribute ("target", mp.target);
            e->setAttribute ("type", mp.source.type);
            e->setAttribute ("channel", mp.source.channel);
            e->setAttribute ("number", mp.source.number);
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
            if (e->hasAttribute ("target"))
            {
                mp.target         = e->getIntAttribute ("target", none);
                mp.source.type    = e->getIntAttribute ("type", MidiSource::CC);
                mp.source.number  = e->getIntAttribute ("number", 0);
            }
            else // régi formátum
            {
                mp.target = e->getIntAttribute ("param", none);
                const int cc = e->getIntAttribute ("cc", -1);
                mp.source.type   = cc == 128 ? MidiSource::PitchBend : MidiSource::CC;
                mp.source.number = cc == 128 ? 0 : cc;
            }
            mp.source.channel = juce::jmax (1, e->getIntAttribute ("channel", 1));
            mp.minValue = (float) e->getDoubleAttribute ("min", 0.0);
            mp.maxValue = (float) e->getDoubleAttribute ("max", 1.0);
            if (mp.target != none && (mp.target >= 0 || MixerTarget::isMixer (mp.target)))
                mappings.add (mp);
        }
        sendChangeMessage();
    }

    /** Ha true, a hozzárendelt üzenet a pluginhoz is továbbmegy. */
    std::atomic<bool> passThroughMapped { false };

private:
    juce::CriticalSection lock;
    juce::AudioPluginInstance* plugin = nullptr;
    juce::Array<Mapping> mappings;
    MidiSourceParser parser;
    std::atomic<int> learningTarget { none };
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
