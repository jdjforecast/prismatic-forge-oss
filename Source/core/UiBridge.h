#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <atomic>

namespace vf
{

// A MIDI event stored inline (no heap), used for the per-block event list.
struct MidiEvent
{
    int sample = 0;
    uint8_t bytes[3] { 0, 0, 0 };
    uint8_t size = 0;

    juce::MidiMessage toMessage() const noexcept { return juce::MidiMessage (bytes, (int) size); }

    static MidiEvent noteOn (int sample, int note, uint8_t velocity, int channel = 1) noexcept
    {
        return { sample, { (uint8_t) (0x90 | ((channel - 1) & 15)), (uint8_t) (note & 127), velocity }, 3 };
    }
    static MidiEvent noteOff (int sample, int note, int channel = 1) noexcept
    {
        return { sample, { (uint8_t) (0x80 | ((channel - 1) & 15)), (uint8_t) (note & 127), 0 }, 3 };
    }
    bool isNoteOn() const noexcept  { return (bytes[0] & 0xf0) == 0x90 && bytes[2] > 0; }
    bool isNoteOff() const noexcept { return (bytes[0] & 0xf0) == 0x80 || ((bytes[0] & 0xf0) == 0x90 && bytes[2] == 0); }
    int note() const noexcept       { return bytes[1]; }
};

// Fixed-capacity, sample-ordered event list rebuilt every block (never allocates).
class EventList
{
public:
    static constexpr int kCapacity = 2048;

    void clear() noexcept { count = 0; }
    int size() const noexcept { return count; }
    const MidiEvent& operator[] (int i) const noexcept { return events[(size_t) i]; }

    bool add (const MidiEvent& e) noexcept
    {
        if (count >= kCapacity)
            return false;
        // insertion keeps order stable for equal timestamps
        int i = count++;
        while (i > 0 && events[(size_t) i - 1].sample > e.sample)
        {
            events[(size_t) i] = events[(size_t) i - 1];
            --i;
        }
        events[(size_t) i] = e;
        return true;
    }

    void addFrom (const juce::MidiBuffer& buffer) noexcept
    {
        addFrom (buffer, [] (const MidiEvent&) { return true; });
    }

    // Only the events `keep` accepts (e.g. without notes that are mapped to scene pads).
    template <typename Keep>
    void addFrom (const juce::MidiBuffer& buffer, Keep&& keep) noexcept
    {
        for (const auto meta : buffer)
        {
            const auto size = meta.numBytes;
            if (size <= 0 || size > 3)
                continue;   // sysex etc. are not used by the synth
            MidiEvent e;
            e.sample = meta.samplePosition;
            e.size = (uint8_t) size;
            for (int b = 0; b < size; ++b)
                e.bytes[b] = meta.data[b];
            if (keep (e))
                add (e);
        }
    }

private:
    std::array<MidiEvent, kCapacity> events {};
    int count = 0;
};

// On-screen keyboard -> audio thread (SPSC, lock-free).
class UiNoteQueue
{
public:
    void push (int note, int velocity, bool on) noexcept
    {
        int s1, n1, s2, n2;
        fifo.prepareToWrite (1, s1, n1, s2, n2);
        if (n1 > 0)
        {
            items[(size_t) s1] = { note, velocity, on };
            fifo.finishedWrite (1);
        }
    }

    void drainInto (EventList& list) noexcept
    {
        int s1, n1, s2, n2;
        fifo.prepareToRead (fifo.getNumReady(), s1, n1, s2, n2);
        auto emit = [&] (const Item& it)
        {
            list.add (it.on ? MidiEvent::noteOn (0, it.note, (uint8_t) juce::jlimit (1, 127, it.velocity))
                            : MidiEvent::noteOff (0, it.note));
        };
        for (int i = 0; i < n1; ++i) emit (items[(size_t) (s1 + i)]);
        for (int i = 0; i < n2; ++i) emit (items[(size_t) (s2 + i)]);
        fifo.finishedRead (n1 + n2);
    }

private:
    struct Item { int note = 0, velocity = 0; bool on = false; };
    juce::AbstractFifo fifo { 256 };
    std::array<Item, 256> items {};
};

// Notes currently sounding (post Vibe transform) for the keyboard display.
struct HeldNotes
{
    std::array<std::atomic<uint32_t>, 4> bits {};
    void set (int note, bool on) noexcept
    {
        const auto mask = 1u << (note & 31);
        if (on) bits[(size_t) (note >> 5) & 3].fetch_or (mask, std::memory_order_relaxed);
        else    bits[(size_t) (note >> 5) & 3].fetch_and (~mask, std::memory_order_relaxed);
    }
    bool isOn (int note) const noexcept { return (bits[(size_t) (note >> 5) & 3].load (std::memory_order_relaxed) >> (note & 31)) & 1u; }
    void clear() noexcept { for (auto& b : bits) b.store (0); }
};

// Mono output snapshot for the oscilloscope (audio writes, UI reads; tearing is harmless).
struct ScopeBuffer
{
    static constexpr int kSize = 4096;
    std::array<float, kSize> data {};
    std::atomic<int> writePos { 0 };

    void push (const float* l, const float* r, int n) noexcept
    {
        int w = writePos.load (std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
        {
            data[(size_t) w] = 0.5f * (l[i] + r[i]);
            w = (w + 1) & (kSize - 1);
        }
        writePos.store (w, std::memory_order_release);
    }
};

} // namespace vf
