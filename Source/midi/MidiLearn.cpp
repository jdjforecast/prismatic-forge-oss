#include "MidiLearn.h"

namespace vf
{

MidiLearn::MidiLearn()
{
    for (auto& m : map)
        m.store (-1);
    for (auto& m : noteMap)
        m.store (-1);
    lastCcNorm.fill (-1.0f);
    lastCcValue.fill (-1);
    loadAkaiDefaults();
}

void MidiLearn::arm (P param, CcMode mode) noexcept
{
    armedMode.store ((int) mode);
    armedParam.store (idx (param));
}

void MidiLearn::clearParam (P param) noexcept
{
    for (auto* table : { &map, &noteMap })
        for (auto& m : *table)
        {
            const auto v = m.load();
            if (v >= 0 && unpackParam (v) == idx (param))
                m.store (-1);
        }
}

void MidiLearn::clearAll() noexcept
{
    for (auto& m : map)
        m.store (-1);
    for (auto& m : noteMap)
        m.store (-1);
}

void MidiLearn::loadAkaiDefaults() noexcept
{
    for (int i = 0; i < kNumMacros; ++i)
        map[(size_t) (70 + i)].store (pack (idx (P::MacroEnergy) + i, CcMode::Absolute));
}

std::vector<MidiLearn::Mapping> MidiLearn::mappings() const
{
    std::vector<Mapping> out;
    for (int cc = 0; cc < 128; ++cc)
    {
        const auto v = map[(size_t) cc].load();
        if (v >= 0)
            out.push_back ({ cc, (P) unpackParam (v), unpackMode (v) });
    }
    return out;
}

int MidiLearn::ccForParam (P param) const noexcept
{
    for (int cc = 0; cc < 128; ++cc)
    {
        const auto v = map[(size_t) cc].load();
        if (v >= 0 && unpackParam (v) == idx (param))
            return cc;
    }
    return -1;
}

std::vector<MidiLearn::NoteMapping> MidiLearn::noteMappings() const
{
    std::vector<NoteMapping> out;
    for (int note = 0; note < 128; ++note)
    {
        const auto v = noteMap[(size_t) note].load();
        if (v >= 0)
            out.push_back ({ note, (v >> 16) & 0xff, (P) unpackParam (v) });
    }
    return out;
}

int MidiLearn::noteForParam (P param, int* channel) const noexcept
{
    for (int note = 0; note < 128; ++note)
    {
        const auto v = noteMap[(size_t) note].load();
        if (v >= 0 && unpackParam (v) == idx (param))
        {
            if (channel != nullptr) *channel = (v >> 16) & 0xff;
            return note;
        }
    }
    return -1;
}

bool MidiLearn::consumesNote (int channel, int note) const noexcept
{
    const auto v = noteMap[(size_t) (note & 127)].load (std::memory_order_acquire);
    if (v < 0)
        return false;
    const int ch = (v >> 16) & 0xff;
    return ch == 0 || ch == channel;
}

std::unique_ptr<juce::XmlElement> MidiLearn::toXml() const
{
    auto xml = std::make_unique<juce::XmlElement> ("MidiLearn");
    for (const auto& m : mappings())
    {
        auto* e = xml->createNewChildElement ("Map");
        e->setAttribute ("cc", m.cc);
        e->setAttribute ("param", spec (m.param).id);   // stable string ID, not the enum index
        e->setAttribute ("mode", (int) m.mode);
    }
    for (const auto& n : noteMappings())
    {
        auto* e = xml->createNewChildElement ("Note");
        e->setAttribute ("note", n.note);
        e->setAttribute ("channel", n.channel);
        e->setAttribute ("param", spec (n.param).id);
    }
    return xml;
}

void MidiLearn::fromXml (const juce::XmlElement& xml)
{
    clearAll();
    for (auto* e : xml.getChildWithTagNameIterator ("Map"))
    {
        const int cc = e->getIntAttribute ("cc", -1);
        const int param = findParamIndex (e->getStringAttribute ("param"));
        const int mode = juce::jlimit (0, 4, e->getIntAttribute ("mode", 0));
        if (cc >= 0 && cc < 128 && param >= 0)
            map[(size_t) cc].store (pack (param, (CcMode) mode));
    }
    for (auto* e : xml.getChildWithTagNameIterator ("Note"))
    {
        const int note = e->getIntAttribute ("note", -1);
        const int channel = juce::jlimit (0, 16, e->getIntAttribute ("channel", 0));
        const int param = findParamIndex (e->getStringAttribute ("param"));
        if (note >= 0 && note < 128 && param >= 0 && isTrigger (param))
            noteMap[(size_t) note].store ((param & 0xffff) | (channel << 16));
    }
}

bool MidiLearn::popLearned (int& cc, int& param) noexcept
{
    const int c = learnedCc.exchange (-1);
    if (c < 0)
        return false;
    cc = c;
    param = learnedParam.load();
    return true;
}

void MidiLearn::process (const juce::MidiBuffer& midi, Patch& current, ControlLayer& layer, Hits* hits, bool masterOnly) noexcept
{
    if (pickupResetRequested.exchange (false))
        pickedUp.fill (false);

    // Removes every other mapping (CC or note) of a parameter being learned.
    auto forget = [this] (int param) noexcept
    {
        for (auto* table : { &map, &noteMap })
            for (auto& slot : *table)
            {
                const auto v = slot.load (std::memory_order_relaxed);
                if (v >= 0 && unpackParam (v) == param)
                    slot.store (-1, std::memory_order_relaxed);
            }
    };

    for (const auto meta : midi)
    {
        if (meta.numBytes != 3)
            continue;    // (never builds a MidiMessage, so SysEx cannot allocate)
        const int status = meta.data[0] & 0xf0;

        // Pads that send notes: a note-on hits the mapped trigger (learned with its channel).
        if (status == 0x90 && (meta.data[2] & 0x7f) > 0)
        {
            const int note = meta.data[1] & 0x7f;
            const int channel = (meta.data[0] & 0x0f) + 1;
            const int armed = armedParam.load (std::memory_order_acquire);
            if (armed >= 0 && isTrigger (armed))
            {
                forget (armed);
                noteMap[(size_t) note].store ((armed & 0xffff) | (channel << 16), std::memory_order_release);
                armedParam.store (-1, std::memory_order_release);
                learnedParam.store (armed);
                learnedCc.store (1000 + note);                   // (UI feedback: >= 1000 = a note)
            }
            const auto v = noteMap[(size_t) note].load (std::memory_order_acquire);
            if (v >= 0 && hits != nullptr)
            {
                const int ch = (v >> 16) & 0xff;
                if (ch == 0 || ch == channel)
                    hits->add (unpackParam (v));
            }
            continue;
        }
        if (status != 0xb0 || (masterOnly && (meta.data[0] & 0x0f) != 0))
            continue;

        const int cc = meta.data[1] & 0x7f;
        const int value = meta.data[2] & 0x7f;
        if (! isLearnable (cc))
            continue;

        const int armed = armedParam.load (std::memory_order_acquire);
        if (armed >= 0 && armed < kNumParams)
        {
            // Remove any other CC / note mapped to this parameter, then map this CC.
            forget (armed);
            auto mode = (CcMode) armedMode.load();
            if (isTrigger (armed) && mode != CcMode::PadToggle)
                mode = CcMode::PadMomentary;
            map[(size_t) cc].store (pack (armed, mode), std::memory_order_release);
            armedParam.store (-1, std::memory_order_release);
            learnedParam.store (armed);
            learnedCc.store (cc);
            pickedUp[(size_t) cc] = true;
            lastCcValue[(size_t) cc] = -1;
        }

        const auto packed = map[(size_t) cc].load (std::memory_order_acquire);
        const int last = lastCcValue[(size_t) cc];
        lastCcValue[(size_t) cc] = value;
        if (packed < 0)
            continue;

        const int param = unpackParam (packed);
        if (param >= kNumParams)
            continue;

        if (isTrigger (param))
        {
            // Pads: momentary (and older absolute mappings) fire on the press only; toggle pads fire
            // on every change.
            const bool press = value >= 64 && (last < 64);
            const bool change = last >= 0 ? ((value >= 64) != (last >= 64)) : value >= 64;
            if ((unpackMode (packed) == CcMode::PadToggle ? change : press) && hits != nullptr)
                hits->add (param);
            continue;
        }

        const auto& s = paramTable()[(size_t) param];
        const float currentNorm = s.normalise (current.v[(size_t) param]);
        const float ccNorm = (float) value / 127.0f;
        float newNorm = currentNorm;

        switch (unpackMode (packed))
        {
            case CcMode::Absolute:
            {
                // Soft takeover: ignore the knob until it reaches (or crosses) the current value.
                auto& picked = pickedUp[(size_t) cc];
                const float lastNorm = lastCcNorm[(size_t) cc];
                if (! picked)
                {
                    const bool near = std::abs (ccNorm - currentNorm) < 0.04f;
                    const bool crossed = lastNorm >= 0.0f && ((lastNorm - currentNorm) * (ccNorm - currentNorm) <= 0.0f);
                    picked = near || crossed;
                }
                lastCcNorm[(size_t) cc] = ccNorm;
                if (! picked)
                    continue;
                newNorm = ccNorm;
                break;
            }
            case CcMode::RelativeTwos:
            {
                const int delta = value < 64 ? value : value - 128;
                newNorm = juce::jlimit (0.0f, 1.0f, currentNorm + (float) delta / 100.0f);
                break;
            }
            case CcMode::RelativeOffset64:
            {
                const int delta = value - 64;
                newNorm = juce::jlimit (0.0f, 1.0f, currentNorm + (float) delta / 100.0f);
                break;
            }
            case CcMode::PadMomentary:
            case CcMode::PadToggle:
                newNorm = ccNorm;                       // (a pad mode on a knob: behaves like absolute)
                break;
        }

        const float real = s.denormalise (newNorm);
        layer.write (param, real);
        current.v[(size_t) param] = real;
    }
}

} // namespace vf
