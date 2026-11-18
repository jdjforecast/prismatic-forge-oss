#include "VibeEngine.h"
#include "../midi/ControllerProfile.h"

namespace vf
{

using theory::Scale;

namespace
{
    bool isWhiteKey (int note) noexcept
    {
        switch (((note % 12) + 12) % 12)
        {
            case 0: case 2: case 4: case 5: case 7: case 9: case 11: return true;
            default: return false;
        }
    }

    int whiteIndex (int note) noexcept
    {
        static const int idx[12] { 0, -1, 1, -1, 2, 3, -1, 4, -1, 5, -1, 6 };
        return idx[((note % 12) + 12) % 12];
    }

    int blackIndex (int note) noexcept          // C# D# F# G# A# -> 0..4
    {
        static const int idx[12] { -1, 0, -1, 1, -1, -1, 2, -1, 3, -1, 4, -1 };
        return idx[((note % 12) + 12) % 12];
    }

    uint32_t hash (uint32_t a, uint32_t b) noexcept
    {
        uint32_t h = a * 0x85ebca6bu ^ (b + 0x9e3779b9u + (a << 6) + (a >> 2));
        h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
        return h;
    }

    uint8_t destFor (vibe::LaneOutput o) noexcept
    {
        switch (o)
        {
            case vibe::LaneOutput::Synth:   return 1;
            case vibe::LaneOutput::MidiOut: return 2;
            case vibe::LaneOutput::Both:    return 3;
            case vibe::LaneOutput::Count:   break;
        }
        return 1;
    }
}

VibeEngine::Settings VibeEngine::fromPatch (const Patch& p)
{
    Settings s;
    s.on = p.on (P::VibeOn);
    s.mpe = p.on (P::MpeOn);
    s.key = juce::jlimit (0, 11, p.choice (P::VibeKey));
    s.scale = (Scale) juce::jlimit (0, (int) Scale::Count - 1, p.choice (P::VibeScale));
    s.lock = p.on (P::VibeLock);
    s.chordMode = juce::jlimit (0, 2, p.choice (P::VibeChords));
    s.voicing = (theory::Voicing) juce::jlimit (0, (int) theory::Voicing::Count - 1, p.choice (P::VibeVoicing));
    s.voiceLead = p.on (P::VibeVoiceLead);
    s.octave = juce::jlimit (-2, 2, (int) std::lround (p[P::VibeOctave]));
    s.patternOn = p.on (P::PatOn);
    s.stepBeats = rateToBeats (p.choice (P::PatRate));
    s.swing = juce::jlimit (0.0f, 1.0f, p[P::PatSwing]);
    s.gate = juce::jlimit (0.05f, 1.0f, p[P::PatGate]);
    s.octaves = juce::jlimit (1, 3, (int) std::lround (p[P::PatOctaves]));
    s.source = p.choice (P::PatSource) == 1 ? Source::ChordTrack : Source::HeldKeys;
    s.jam = p.on (P::VibeJam);
    s.feel.strumMs = juce::jlimit (0.0f, 80.0f, p[P::PatStrum]);
    s.feel.velocityJitter = juce::jlimit (0.0f, 1.0f, p[P::PatVelJitter]);
    s.feel.timingJitter = juce::jlimit (0.0f, 1.0f, p[P::PatTimeJitter]);
    s.feel.shiftMs = juce::jlimit (-30.0f, 30.0f, p[P::PatTimeShift]);
    s.split = p.on (P::VibeSplit);
    s.splitSub = p.on (P::VibeSplitSub);
    return s;
}

double VibeEngine::rateToBeats (int rate) noexcept
{
    switch (rate)
    {
        case 0: return 1.0;
        case 1: return 0.5;
        case 2: return 1.0 / 3.0;
        case 3: return 0.25;
        case 4: return 1.0 / 6.0;
        case 5: return 0.125;
        default: return 0.25;
    }
}

bool VibeEngine::stepPlays (float probability, int64_t stepIndex, int length, uint32_t lane, uint32_t seed) noexcept
{
    if (probability >= 1.0f)
        return true;
    const auto loop = (uint32_t) (stepIndex / length);
    const auto idx = (uint32_t) (int) (stepIndex % length);
    return (float) (hash (loop * 131u + idx, seed + lane * 7919u) & 0xffff) / 65535.0f < probability;
}

void VibeEngine::prepare (double sr) noexcept
{
    sampleRate = sr;
    reset();
}

void VibeEngine::reset() noexcept
{
    for (auto& m : mapped) m.fill ({});
    synthRef.fill (0);
    for (auto& r : synthRefCh) r.fill (0);
    for (auto& ch : midiRef) ch.fill (0);
    for (auto& p : partRef) p.fill (0);
    keysPartWas = -1;
    heldRef.fill (0);
    latched.fill (0);
    latchArmed = false;
    numPending = 0;
    numDelayedOns = 0;
    splitRawCount = -1;
    split = {};
    sampleClock = 0;
    lanes.fill ({});
    lastVoicingCount = trackVoicingCount = 0;
    trackSlot = -1;
    patternRoot = trackRoot = -1;
    expectedPpq = -1.0;
    nextBlockSample = -1;
    wasPatternOn = wasTrackPlaying = false;
    stopRequested = false;
    for (auto& c : currentStep) c = -1;
    currentSlot = -1;
}

//==============================================================================
void VibeEngine::capture (double ppq, int note, int velocity, bool on, int8_t lane) noexcept
{
    int s1, n1, s2, n2;
    captureFifo.prepareToWrite (1, s1, n1, s2, n2);
    if (n1 > 0)
    {
        captureItems[(size_t) s1] = { ppq, (uint8_t) note, (uint8_t) velocity, on, lane };
        captureFifo.finishedWrite (1);
    }
}

int VibeEngine::popCaptured (CapturedNote* dest, int max) noexcept
{
    int s1, n1, s2, n2;
    captureFifo.prepareToRead (std::min (max, captureFifo.getNumReady()), s1, n1, s2, n2);
    for (int i = 0; i < n1; ++i) dest[i] = captureItems[(size_t) (s1 + i)];
    for (int i = 0; i < n2; ++i) dest[n1 + i] = captureItems[(size_t) (s2 + i)];
    captureFifo.finishedRead (n1 + n2);
    return n1 + n2;
}

bool VibeEngine::popPlayedChord (PlayedChord& c) noexcept
{
    int s1, n1, s2, n2;
    chordFifo.prepareToRead (1, s1, n1, s2, n2);
    if (n1 == 0) return false;
    c = chordItems[(size_t) s1];
    chordFifo.finishedRead (1);
    return true;
}

void VibeEngine::postChord (const std::array<uint8_t, 128>& counts) noexcept
{
    uint16_t mask = 0;
    int lowest = -1, count = 0;
    for (int n = 0; n < 128; ++n)
        if (counts[(size_t) n] > 0)
        {
            mask |= (uint16_t) (1u << (n % 12));
            if (lowest < 0) lowest = n;
            ++count;
        }
    if (count < 2 || mask == lastPostedMask)
        return;
    lastPostedMask = mask;
    int s1, n1, s2, n2;
    chordFifo.prepareToWrite (1, s1, n1, s2, n2);
    if (n1 > 0)
    {
        chordItems[(size_t) s1] = { mask, (int8_t) lowest };
        chordFifo.finishedWrite (1);
    }
}

bool VibeEngine::anyHeld() const noexcept
{
    for (auto r : heldRef) if (r > 0) return true;
    return false;
}

//==============================================================================
void VibeEngine::emitOn (EventList& out, EventList& midiOut, int sample, int note, int velocity, uint8_t dest, uint8_t channel, int8_t lane,
                         uint8_t synthChannel) noexcept
{
    note = juce::jlimit (0, 127, note);
    const auto vel = (uint8_t) juce::jlimit (1, 127, velocity);
    if ((dest & ToSynth) != 0)
    {
        const auto ch = (size_t) juce::jlimit (1, 16, (int) synthChannel);
        ++synthRef[(size_t) note];
        if (synthRefCh[ch - 1][(size_t) note]++ > 0)
            out.add (MidiEvent::noteOff (sample, note, (int) ch));       // same pitch again: retrigger cleanly
        out.add (MidiEvent::noteOn (sample, note, vel, (int) ch));
    }
    if ((dest & ToPart) != 0 && partLists != nullptr)
    {
        // A lane's own part (SEQ-2): counted per part, so lanes and the keys never cut each other there either.
        const int part = partOf (dest);
        const int ch = juce::jlimit (1, 16, (int) synthChannel);
        if (partRef[(size_t) part][(size_t) note]++ > 0)
            partLists[part].add (MidiEvent::noteOff (sample, note, ch));
        partLists[part].add (MidiEvent::noteOn (sample, note, vel, ch));
    }
    if ((dest & ToDrums) != 0 && partLists != nullptr)
        partLists[vibe::kLanes].add (MidiEvent::noteOn (sample, note, vel));      // a kit hit (one-shot)
    if ((dest & ToMidi) != 0)
    {
        const int ch = juce::jlimit (1, 16, (int) channel);
        auto& ref = midiRef[(size_t) ch - 1][(size_t) note];
        if (ref++ > 0)
            midiOut.add (MidiEvent::noteOff (sample, note, ch));
        midiOut.add (MidiEvent::noteOn (sample, note, vel, ch));
    }
    if (dest != ToDrums)                                  // kit hits from the keys are not chord notes (review M9)
        capture (blockPpq + sample / samplesPerBeat, note, velocity, true, lane);
}

void VibeEngine::emitOff (EventList& out, EventList& midiOut, int sample, int note, uint8_t dest, uint8_t channel, int8_t lane,
                          uint8_t synthChannel) noexcept
{
    note = juce::jlimit (0, 127, note);
    const auto sch = (size_t) juce::jlimit (1, 16, (int) synthChannel);
    if ((dest & ToSynth) != 0 && synthRefCh[sch - 1][(size_t) note] > 0)
    {
        if (synthRef[(size_t) note] > 0) --synthRef[(size_t) note];
        if (--synthRefCh[sch - 1][(size_t) note] == 0)
            out.add (MidiEvent::noteOff (sample, note, (int) sch));
    }
    if ((dest & ToPart) != 0)
    {
        auto& ref = partRef[(size_t) partOf (dest)][(size_t) note];
        if (ref > 0 && --ref == 0 && partLists != nullptr)
            partLists[partOf (dest)].add (MidiEvent::noteOff (sample, note, (int) sch));
    }
    if ((dest & ToMidi) != 0)
    {
        const int ch = juce::jlimit (1, 16, (int) channel);
        auto& ref = midiRef[(size_t) ch - 1][(size_t) note];
        if (ref > 0 && --ref == 0)
            midiOut.add (MidiEvent::noteOff (sample, note, ch));
    }
    // Capture records what each lane played, even while another lane keeps the same pitch sounding.
    if (dest != ToDrums)
        capture (blockPpq + sample / samplesPerBeat, note, 0, false, lane);
}

void VibeEngine::noteOn (int sample, int note, int velocity, const Settings& s, EventList& out, EventList& midiOut, int channel) noexcept
{
    channel = juce::jlimit (1, 16, channel);
    auto& m = mapped[(size_t) (s.mpe ? channel - 1 : 0)][(size_t) note];
    if (m.active)
        noteOff (sample, note, out, midiOut, channel, s.mpe);    // repeated note-on without note-off

    capture (blockPpq + sample / samplesPerBeat, note, velocity, true, kInputLane);
    m = {};
    m.active = true;
    m.synthChannel = (uint8_t) (s.mpe ? channel : 1);
    int notes[8];
    int count = 0;
    int root = -1;
    // SEQ-2: with Vibe on the keys play the selected lane's part, or the kit (its raw note: no scale, no chord) - unless
    // they are feeding the pattern, which they then do exactly as before.
    const bool feedsPattern = s.on && s.patternOn && s.source == Source::HeldKeys;
    if (s.on && ! feedsPattern && partLists != nullptr && s.keysPart >= 0)
        m.dest = s.keysPart >= vibe::kLanes ? (uint8_t) ToDrums : partDest (s.keysPart);

    if (! s.on || m.dest == ToDrums)
        notes[count++] = note;
    else
    {
        const int played = s.lock ? theory::snapToScale (note, s.key, s.scale) : note;
        if (s.chordMode != 0)
        {
            // White keys C D E F G A B = degrees I..VII of the key and the black keys the common
            // borrowed chords (a major V in minor, bVI, bVII...); "any key" = the chord built on the
            // (scale-snapped) note. The chord's root sits at or just below the pressed key.
            theory::Chord chord;
            if (s.chordMode == 2)
                chord = isWhiteKey (note) ? theory::diatonicChord (s.key, s.scale, whiteIndex (note))
                                          : theory::blackKeyChord (s.key, s.scale, blackIndex (note));
            else
                chord = theory::diatonicChord (s.key, s.scale,
                                               std::max (0, theory::degreeOf (theory::snapToScale (note, s.key, s.scale), s.key, s.scale)));
            root = ((chord.root % 12) + 12) % 12;
            const int base = note + 12 * s.octave;
            count = theory::voice (chord, s.voicing, base, s.voiceLead ? lastVoicing : nullptr,
                                   s.voiceLead ? lastVoicingCount : 0, notes, 8);
            if (s.voiceRange.lo > 0 || s.voiceRange.hi < 127)
                count = controller::foldInto (notes, count, s.voiceRange);   // the keyboard's zone (PF-044)
            std::copy (notes, notes + count, lastVoicing);
            lastVoicingCount = count;
        }
        else
            notes[count++] = juce::jlimit (0, 127, played);
    }

    m.count = (uint8_t) count;
    for (int i = 0; i < count; ++i) m.notes[i] = (uint8_t) juce::jlimit (0, 127, notes[i]);

    const bool toPattern = s.on && s.patternOn && s.source == Source::HeldKeys;
    m.toPattern = toPattern;
    if (toPattern)
    {
        if (latchArmed || ! s.jam)
        {
            latched.fill (0);                          // a new chord replaces the latched one
            latchArmed = false;
        }
        for (int i = 0; i < count; ++i)
        {
            ++heldRef[m.notes[i]];
            latched[m.notes[i]] = 1;
        }
        patternRoot = root;                            // the latest chord key names the root
        postChord (heldRef);
        return;
    }
    for (int i = 0; i < count; ++i)
        emitOn (out, midiOut, sample, m.notes[i], velocity, m.dest, 1, kKeysLane, m.synthChannel);
    if ((m.dest & ToPart) != 0)
        postChord (partRef[(size_t) partOf (m.dest)]);
    else if (m.dest == ToSynth)
        postChord (synthRef);
}

void VibeEngine::noteOff (int sample, int note, EventList& out, EventList& midiOut, int channel, bool mpe) noexcept
{
    channel = juce::jlimit (1, 16, channel);
    Mapped* found = &mapped[(size_t) (mpe ? channel - 1 : 0)][(size_t) note];
    // MPE switched while the key was down: it was tracked on another channel's row.
    for (size_t c = 0; c < mapped.size() && ! found->active; ++c)
        if (mapped[c][(size_t) note].active)
            found = &mapped[c][(size_t) note];
    auto& m = *found;
    capture (blockPpq + sample / samplesPerBeat, note, 0, false, kInputLane);
    if (! m.active)
    {
        // Unknown note (e.g. pressed before the plugin started): pass the release through.
        const auto ch = (uint8_t) (mpe ? channel : 1);
        if (synthRefCh[(size_t) ch - 1][(size_t) note] > 0) emitOff (out, midiOut, sample, note, ToSynth, 1, kKeysLane, ch);
        return;
    }
    for (int i = 0; i < m.count; ++i)
    {
        if (m.toPattern) { if (heldRef[m.notes[i]] > 0) --heldRef[m.notes[i]]; }
        else emitOff (out, midiOut, sample, m.notes[i], m.dest, 1, kKeysLane, m.synthChannel);
    }
    m = {};
}

void VibeEngine::releasePattern (EventList& out, EventList& midiOut, int sample) noexcept
{
    numDelayedOns = 0;                                  // strummed notes not yet on never sound
    for (int i = 0; i < numPending; ++i)
    {
        const auto& p = pending[(size_t) i];
        emitOff (out, midiOut, sample, p.note, p.dest, p.channel, p.lane);
    }
    numPending = 0;
    for (auto& c : currentStep) c = -1;
}

void VibeEngine::releaseAll (EventList& out, EventList& midiOut, int sample) noexcept
{
    releasePattern (out, midiOut, sample);
    for (int n = 0; n < 128; ++n)
    {
        for (int ch = 1; ch <= 16; ++ch)
            while (synthRefCh[(size_t) ch - 1][(size_t) n] > 0) emitOff (out, midiOut, sample, n, ToSynth, 1, kKeysLane, (uint8_t) ch);
        for (int ch = 1; ch <= 16; ++ch)
            while (midiRef[(size_t) ch - 1][(size_t) n] > 0) emitOff (out, midiOut, sample, n, ToMidi, (uint8_t) ch, kKeysLane);
        for (int part = 0; part < vibe::kLanes; ++part)
            while (partRef[(size_t) part][(size_t) n] > 0) emitOff (out, midiOut, sample, n, partDest (part), 1, kKeysLane);
    }
    for (auto& m : mapped) m.fill ({});
    heldRef.fill (0);
    latched.fill (0);
    latchArmed = false;
}

void VibeEngine::flushPending (EventList& out, EventList& midiOut, int upTo) noexcept
{
    // Strummed notes whose time has come: on now, pending (off later) like every pattern note.
    int d = 0;
    for (int i = 0; i < numDelayedOns; ++i)
    {
        const auto on = delayedOns[(size_t) i];
        if (on.due < sampleClock + upTo && numPending < (int) pending.size())
        {
            const int at = (int) juce::jlimit ((int64_t) 0, (int64_t) std::max (0, upTo - 1), on.due - sampleClock);
            emitOn (out, midiOut, at, on.note, on.velocity, on.dest, on.channel, on.lane);
            pending[(size_t) numPending++] = { on.note, on.due + on.length, on.slide, on.lane, on.dest, on.channel };
        }
        else if (on.due >= sampleClock + upTo)
            delayedOns[(size_t) d++] = on;
    }
    numDelayedOns = d;
    int w = 0;
    for (int i = 0; i < numPending; ++i)
    {
        const auto p = pending[(size_t) i];
        if (p.due < sampleClock + upTo)
            emitOff (out, midiOut, (int) juce::jlimit ((int64_t) 0, (int64_t) std::max (0, upTo - 1), p.due - sampleClock), p.note, p.dest, p.channel, p.lane);
        else
            pending[(size_t) w++] = p;
    }
    numPending = w;
}

int VibeEngine::patternNotes (const Settings& s, int* dest, int max, bool rootFirst) const noexcept
{
    int n = 0;
    int root = -1;
    if (s.source == Source::HeldKeys)
    {
        const bool held = anyHeld();
        const auto& set = held ? heldRef : latched;
        if (! held && ! s.jam)
            return 0;
        for (int note = 0; note < 128 && n < max; ++note)
            if (set[(size_t) note] > 0) dest[n++] = note;
        root = patternRoot;
        if (n == 1 && max >= 3)
        {
            // One key with chords off: fill in its chord from the scale (3rd and 5th) instead of
            // arpeggiating octaves of a single note; a note outside the scale gets a 5th and octave.
            const int base = dest[0];
            const int degree = theory::degreeOf (base, s.key, s.scale);
            const auto chord = theory::diatonicChord (s.key, s.scale, std::max (0, degree));
            const bool fits = degree >= 0 && ((chord.root - base) % 12 + 12) % 12 == 0;
            dest[1] = base + (fits ? chord.third() : 7);
            dest[2] = base + (fits ? chord.fifth() : 12);
            n = 3;
        }
    }
    else
    {
        int sorted[8];
        const int count = std::min (trackVoicingCount, 8);
        std::copy (trackVoicing, trackVoicing + count, sorted);
        std::sort (sorted, sorted + count);
        for (int i = 0; i < count && n < max; ++i)
            dest[n++] = sorted[i];
        root = trackRoot;
    }
    if (! rootFirst || n == 0 || root < 0 || dest[0] % 12 == root)
        return n;

    // Root at or below the lowest voiced note, then the other chord tones in order.
    int tmp[16];
    int k = 0;
    tmp[k++] = dest[0] - ((dest[0] % 12 - root + 12) % 12);
    for (int i = 0; i < n && k < std::min (max, 16); ++i)
        if (dest[i] % 12 != root)
            tmp[k++] = dest[i];
    std::copy (tmp, tmp + k, dest);
    return k;
}

int VibeEngine::splitNotes (int lane, const Settings& s, int* dest, int max) noexcept
{
    // Held keys: the bass is the lowest key (an inversion stays one); the chord track: its root.
    int raw[16];
    const int n = patternNotes (s, raw, 16, s.source == Source::ChordTrack);
    if (n == 0)
        return 0;
    if (n != splitRawCount || ! std::equal (raw, raw + n, splitRaw) || s.splitSub != splitSubFor
        || s.splitRange.lo != splitRangeFor.lo || s.splitRange.hi != splitRangeFor.hi)
    {
        const auto previous = split;                    // voice-led against the last chord
        split = theory::splitChord (raw, n, previous.chord, previous.chordCount, s.splitRange, s.splitSub);
        std::copy (raw, raw + n, splitRaw);
        splitRawCount = n;
        splitSubFor = s.splitSub;
        splitRangeFor = s.splitRange;
    }
    int k = 0;
    if (lane == 1)                                      // Bass: sub under the bass
    {
        if (split.sub >= 0 && k < max) dest[k++] = split.sub;
        if (split.bass >= 0 && k < max) dest[k++] = split.bass;
        return k;
    }
    if (lane == 3 && split.lead >= 0 && max > 0)        // Free: the lead on its own
    {
        dest[k++] = split.lead;
        return k;
    }
    for (int i = 0; i < split.chordCount && k < max; ++i)
        dest[k++] = split.chord[i];
    return k;
}

void VibeEngine::triggerStep (int lane, int64_t stepIndex, int sample, const Settings& s, const Transport& t,
                              const vibe::Sequencer& seq, EventList& out, EventList& midiOut) noexcept
{
    const auto& p = seq.lanes[(size_t) lane];
    const auto& ls = seq.settings[(size_t) lane];
    auto& st8 = lanes[(size_t) lane];
    const int length = juce::jlimit (1, vibe::kMaxSteps, p.length);
    const int idx = (int) (stepIndex % length);
    currentStep[(size_t) lane] = idx;
    const auto& st = p.steps[(size_t) idx];
    if (! st.on)
        return;
    // Probability: deterministic per (loop, step, lane, seed) so a pattern repeats the same way.
    if (st.probability < 1.0f && ! stepPlays (st.probability, stepIndex, length, (uint32_t) lane, seq.seed))
        return;

    int source[16];
    const int count = s.split ? splitNotes (lane, s, source, 16) : patternNotes (s, source, 16, lane == 1);
    if (count == 0)
        return;

    const int octave = 12 * (st.octave + ls.octave);
    int notes[16];
    int n = 0;
    if (st.chord)
    {
        for (int i = 0; i < count; ++i) notes[n++] = source[i] + octave;
    }
    else if (st.note == vibe::kArpNext)
    {
        const int span = count * s.octaves;
        int k = 0;
        switch (p.arp)
        {
            case vibe::ArpMode::Up:     k = st8.arpIndex % span; ++st8.arpIndex; break;
            case vibe::ArpMode::Down:   k = span - 1 - (st8.arpIndex % span); ++st8.arpIndex; break;
            case vibe::ArpMode::UpDown:
            {
                if (span == 1) { k = 0; break; }
                const int period = 2 * span - 2;
                const int pos = st8.arpIndex % period;
                k = pos < span ? pos : period - pos;
                ++st8.arpIndex;
                break;
            }
            case vibe::ArpMode::Random:
                st8.rng = hash (st8.rng, (uint32_t) stepIndex);
                k = (int) (st8.rng % (uint32_t) span);
                break;
        }
        notes[n++] = source[k % count] + 12 * std::min (k / count, 2) + octave;
    }
    else
    {
        const int i = st.note;
        notes[n++] = source[i % count] + 12 * std::min (i / count, 2) + octave;
    }

    const double stepBeats = ls.rate >= 0 ? rateToBeats (ls.rate) : s.stepBeats;
    const double stepSamples = stepBeats * t.samplesPerBeat();
    // A slide reaches the next step's real (swung) time: even steps wait longer, odd steps less (review I3).
    const double gapSamples = stepSamples * (1.0 + ((stepIndex & 1) == 0 ? 0.5 : -0.5) * (double) s.swing);
    double lengthSamples = st.slide ? gapSamples + 0.02 * stepSamples : stepSamples * (double) s.gate * st.gate;
    if (! st.slide)
        lengthSamples = std::max (lengthSamples, stepSamples * (double) ls.minGate);   // lane "long notes"
    lengthSamples = std::max (lengthSamples, 0.004 * t.sampleRate);
    // The groove (PF-052): its velocity scale, and its probability on top of the step's own.
    const auto groove = vibe::grooveAt (seq.groove, (double) stepIndex * stepBeats, stepBeats, t.bpm);
    if (! vibe::groovePlays (groove.probability, stepIndex, (uint32_t) lane, seq.seed))
        return;
    const float feelVel = s.feel.velocityJitter > 0.0f ? vibe::feelVelocity (s.feel, stepIndex, (uint32_t) lane, seq.seed) : 1.0f;
    const int velocity = juce::jlimit (1, 127, (int) std::lround ((float) (st.accent ? 127 : st.velocity) * groove.velocity * feelVel));
    // Solo (SEQ-2): a lane that is not soloed plays nothing - its arp and steps move on, so it comes back in place.
    if (s.soloMask != 0 && ((s.soloMask >> lane) & 1) == 0)
        return;
    uint8_t dest = destFor (ls.output);
    // A lane with its own sound (SEQ-2): its synth notes go to its part.
    if ((dest & ToSynth) != 0 && partLists != nullptr && ((s.ownParts >> lane) & 1) != 0)
        dest = (uint8_t) ((dest & ~ToSynth) | partDest (lane));
    // Strum (PF-062): a chord's notes low to high, strumMs apart, all inside the first half of the step.
    const double strumSamples = n > 1 && s.feel.strumMs > 0.0f
                                  ? std::min ((double) s.feel.strumMs * 0.001 * t.sampleRate, 0.5 * stepSamples / (double) (n - 1)) : 0.0;

    for (int i = 0; i < n; ++i)
    {
        if (strumSamples > 0.0 && i > 0)
        {
            if (numDelayedOns < (int) delayedOns.size())
            {
                const auto delay = (int64_t) std::lround ((double) i * strumSamples);
                delayedOns[(size_t) numDelayedOns++] = { juce::jlimit (0, 127, notes[i]), velocity, sampleClock + sample + delay,
                                                         std::max ((int64_t) 1, (int64_t) lengthSamples - delay), st.slide, (int8_t) lane, dest, ls.channel };
            }
            continue;
        }
        const int note = juce::jlimit (0, 127, notes[i]);
        // A note still held by this lane's slide step: extend it instead of retriggering (303 tie).
        bool tied = false;
        for (int k = 0; k < numPending; ++k)
        {
            auto& pk = pending[(size_t) k];
            if (pk.lane == lane && pk.note == note && pk.slide)
            {
                pk.due = sampleClock + sample + (int64_t) lengthSamples;
                pk.slide = st.slide;
                tied = true;
                break;
            }
        }
        if (tied) continue;
        // Same pitch still ringing in this lane from a longer gate: end it here first.
        for (int k = 0; k < numPending; ++k)
            if (pending[(size_t) k].lane == lane && pending[(size_t) k].note == note)
            {
                const auto old = pending[(size_t) k];
                pending[(size_t) k] = pending[(size_t) --numPending];
                emitOff (out, midiOut, sample, old.note, old.dest, old.channel, old.lane);
                break;
            }
        if (numPending >= (int) pending.size()) break;
        emitOn (out, midiOut, sample, note, velocity, dest, ls.channel, (int8_t) lane);
        pending[(size_t) numPending++] = { note, sampleClock + sample + (int64_t) lengthSamples, st.slide, (int8_t) lane, dest, ls.channel };
    }
}

void VibeEngine::selectTrackSlot (double ppq, const Settings& s, const vibe::Sequencer& seq) noexcept
{
    const int slots = juce::jlimit (1, vibe::kMaxSlots, seq.numSlots);
    const int slot = (int) std::fmod (std::floor (std::max (0.0, ppq) / seq.slotBeats), (double) slots);
    if (slot == trackSlot)
        return;
    trackSlot = slot;
    currentSlot = slot;
    const int value = seq.slots[(size_t) slot];
    if (value == vibe::kEmptySlot)
    {
        trackVoicingCount = 0;
        trackRoot = -1;
        return;
    }
    const auto chord = theory::slotChord (s.key, s.scale, value);   // any chord, borrowed too
    trackRoot = ((chord.root % 12) + 12) % 12;
    int notes[8];
    const int base = 57 + 12 * s.octave;        // A3 area: works for pads and stabs
    int count = theory::voice (chord, s.voicing, base, s.voiceLead && trackVoicingCount > 0 ? trackVoicing : nullptr,
                               s.voiceLead ? trackVoicingCount : 0, notes, 8);
    if (s.voiceRange.lo > 0 || s.voiceRange.hi < 127)
        count = controller::foldInto (notes, count, s.voiceRange);           // the keyboard's zone (PF-044)
    std::copy (notes, notes + count, trackVoicing);
    trackVoicingCount = count;
    std::array<uint8_t, 128> counts {};
    for (int i = 0; i < trackVoicingCount; ++i) counts[(size_t) trackVoicing[i]] = 1;
    postChord (counts);
}

//==============================================================================
void VibeEngine::process (const EventList& in, EventList& out, EventList& midiOut, const Settings& s, const Transport& t,
                          int numSamples, const vibe::Sequencer* seq, EventList* parts) noexcept
{
    out.clear();
    midiOut.clear();
    partLists = parts;
    if (partLists != nullptr)
    {
        for (int i = 0; i <= vibe::kLanes; ++i)
            partLists[i].clear();
        // The keys moved away from a part (another lane, the kit, Vibe off): let go of what they held there - the pedal,
        // the bend and the pressure - so its lane's notes do not stay sustained or detuned (review I1).
        const int8_t keysNow = s.on && s.keysPart >= 0 && s.keysPart < vibe::kLanes ? s.keysPart : (int8_t) -1;
        if (keysPartWas >= 0 && keysNow != keysPartWas)
        {
            auto& was = partLists[keysPartWas];
            was.add ({ 0, { 0xb0, 64, 0 }, 3 });                         // sustain off
            was.add ({ 0, { 0xe0, 0, 64 }, 3 });                         // pitch bend centre
            was.add ({ 0, { 0xd0, 0, 0 }, 2 });                          // channel pressure 0
        }
        keysPartWas = keysNow;
    }
    blockPpq = t.ppqAtStart;
    samplesPerBeat = t.samplesPerBeat();

    // Host transport stop: lanes, arps and the Jam chord end here; note-offs go out only for the notes
    // that are actually sounding. Keys pressed after this play normally.
    if (stopRequested)
    {
        stopRequested = false;
        releaseAll (out, midiOut, 0);
        for (auto& l : lanes) l.arpIndex = 0;
        trackSlot = -1;
        currentSlot = -1;
        trackVoicingCount = 0;
        lastVoicingCount = 0;
    }

    // Host loop / jump back: steps before the new position may play again.
    if (expectedPpq >= 0.0 && t.ppqAtStart < expectedPpq - 1.0e-3)
    {
        for (auto& l : lanes) l.lastPpq = -1.0e12;
        trackSlot = -1;
    }
    expectedPpq = t.ppqAtStart + numSamples / samplesPerBeat;

    // Block start on the ppq axis in whole samples, continuous from block to block (a host jump or a
    // tempo change starts a new count).
    {
        const int64_t start = absoluteSample (t.ppqAtStart);
        blockStartSample = nextBlockSample >= 0 && std::llabs (start - nextBlockSample) <= 2 ? nextBlockSample : start;
        nextBlockSample = blockStartSample + numSamples;
    }

    const bool patternActive = s.on && s.patternOn && seq != nullptr;
    if (wasPatternOn && ! patternActive)
    {
        releasePattern (out, midiOut, 0);
        latched.fill (0);                       // a Jam chord does not come back when the pattern is re-enabled
        latchArmed = false;
    }
    wasPatternOn = patternActive;

    // Chord track: the chord for the current slot, voiced (with voice leading between slots).
    const bool trackPlaying = patternActive && s.source == Source::ChordTrack && t.playing;
    if (trackPlaying)
        selectTrackSlot (t.ppqAtStart, s, *seq);
    else if (wasTrackPlaying)
    {
        releasePattern (out, midiOut, 0);
        trackSlot = -1;
        currentSlot = -1;
        trackVoicingCount = 0;
    }
    wasTrackPlaying = trackPlaying;

    // Step times of every enabled lane inside this block (swing delays odd steps).
    struct StepAt { int lane; int64_t k; int sample; double time, grid; };   // grid: where the step sits unmoved
    StepAt steps[128];
    int numSteps = 0;
    if (patternActive && (s.source == Source::HeldKeys || trackPlaying))
    {
        const double p0 = t.ppqAtStart;
        for (int lane = 0; lane < vibe::kLanes; ++lane)
        {
            const auto& ls = seq->settings[(size_t) lane];
            if (! ls.enabled)
                continue;
            const double sb = ls.rate >= 0 ? rateToBeats (ls.rate) : s.stepBeats;
            const double swingOffset = s.swing * 0.5 * sb;
            const double halfSample = 0.5 / samplesPerBeat;
            for (int64_t k = (int64_t) std::floor ((p0 - swingOffset) / sb) - 1; numSteps < 128; ++k)
            {
                // Swing delays odd steps; the groove (PF-052) and the human feel (PF-062) move each step.
                const double time = (double) k * sb + ((k & 1) != 0 ? swingOffset : 0.0)
                                  + vibe::stepOffsetBeats (seq->groove, s.feel, k, sb, (uint32_t) lane, seq->seed, t.bpm);
                // Decided on whole samples of the ppq axis: a step on a block boundary belongs to exactly
                // one block even when host positions differ from ours by an ulp (review I1).
                int64_t at = absoluteSample (time) - blockStartSample;
                if (at >= numSamples) break;
                if (time <= lanes[(size_t) lane].lastPpq + halfSample) continue;
                // Pushed ahead of its place into a block that did not play it (the first after play or a loop jump): it
                // plays at the block's start rather than never.
                if (at < 0)
                {
                    const int64_t nominal = absoluteSample ((double) k * sb + ((k & 1) != 0 ? swingOffset : 0.0)) - blockStartSample;
                    if (nominal < 0 || nominal >= numSamples) continue;
                    at = 0;
                }
                // Insertion by sample position (stable across lanes).
                StepAt st { lane, k, (int) at, time, (double) k * sb };
                int pos = numSteps++;
                while (pos > 0 && steps[pos - 1].sample > st.sample) { steps[pos] = steps[pos - 1]; --pos; }
                steps[pos] = st;
            }
        }
    }

    // Walk input events and steps in time order so each step sees the keys held at that moment.
    int e = 0, st = 0;
    while (e < in.size() || st < numSteps)
    {
        const bool takeEvent = st >= numSteps || (e < in.size() && in[e].sample <= steps[st].sample);
        flushPending (out, midiOut, takeEvent ? juce::jlimit (0, numSamples, in[e].sample) : steps[st].sample);
        if (takeEvent)
        {
            const auto& ev = in[e++];
            const int sample = juce::jlimit (0, numSamples - 1, ev.sample);
            const uint8_t status = ev.bytes[0] & 0xf0;
            if (ev.isNoteOn())
                noteOn (sample, ev.note(), ev.bytes[2], s, out, midiOut, (ev.bytes[0] & 15) + 1);
            else if (ev.isNoteOff())
            {
                noteOff (sample, ev.note(), out, midiOut, (ev.bytes[0] & 15) + 1, s.mpe);
                // Hold mode: the pattern stops the moment the last key is released - unless Jam
                // mode latches the chord until the next one.
                if (patternActive && s.source == Source::HeldKeys && ! anyHeld())
                {
                    if (s.jam)
                        latchArmed = true;
                    else
                    {
                        releasePattern (out, midiOut, sample);
                        for (auto& l : lanes) l.arpIndex = 0;
                    }
                }
            }
            else if (status == 0xb0 && (ev.bytes[1] == 123 || ev.bytes[1] == 120))
            {
                releaseAll (out, midiOut, sample);
                out.add (ev);
                if (partLists != nullptr)                // all notes / sound off: every part (review I1)
                    for (int part = 0; part < vibe::kLanes; ++part)
                        partLists[part].add (ev);
            }
            else
            {
                MidiEvent copy = ev;
                copy.sample = sample;
                out.add (copy);                      // CCs, pitch bend, aftertouch pass through
                // ... to the part the keys play too (SEQ-2): the wheel and the bend reach the sound you play.
                if (partLists != nullptr && s.on && s.keysPart >= 0 && s.keysPart < vibe::kLanes)
                    partLists[s.keysPart].add (copy);
            }
        }
        else
        {
            lanes[(size_t) steps[st].lane].lastPpq = steps[st].time;
            if (trackPlaying)          // the chord of the step's own bar, even pushed ahead of it (a negative shift / groove)
                selectTrackSlot (steps[st].grid + 1.0e-9, s, *seq);
            triggerStep (steps[st].lane, steps[st].k, steps[st].sample, s, t, *seq, out, midiOut);
            ++st;
        }
    }

    // Jam mode switched off while a chord was latched: stop it.
    if (patternActive && ! s.jam && ! anyHeld() && latchArmed)
    {
        latchArmed = false;
        latched.fill (0);
        releasePattern (out, midiOut, 0);
    }

    flushPending (out, midiOut, numSamples);
    sampleClock += numSamples;
}

} // namespace vf
