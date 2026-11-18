#include "MidiExport.h"
#include "../presets/PresetManager.h"

namespace vf::midiexport
{

namespace
{
    constexpr int kPpq = 960;

    uint32_t bitFor (int8_t lane) noexcept
    {
        return lane == VibeEngine::kInputLane ? kKeysPlayed
             : lane == VibeEngine::kKeysLane  ? kChordNotes
                                               : laneBit (lane);
    }

    // Pairs note-ons with their note-offs per source (open notes end at `endBeat`), keeping only
    // the sources in `what`.
    std::vector<NoteEvent> pairUp (const std::vector<VibeEngine::CapturedNote>& events, double originBeat, double endBeat,
                                   uint32_t what)
    {
        std::vector<NoteEvent> out;
        constexpr int kSources = vibe::kLanes + 3;       // the keys, the chord notes, the four lanes and the drums (SEQ-4)
        std::array<std::array<int, 128>, kSources> open;
        for (auto& o : open) o.fill (-1);
        std::vector<size_t> drumNotes;                   // the drum lane's notes (indices into out)
        for (const auto& e : events)
        {
            if ((bitFor (e.lane) & what) == 0)
                continue;
            const int source = juce::jlimit (0, kSources - 1, e.lane + 2);
            auto& src = open[(size_t) source];
            if (e.on)
            {
                if (src[e.note] >= 0)
                    out[(size_t) src[e.note]].length = std::max (0.01, e.ppq - originBeat - out[(size_t) src[e.note]].start);
                out.push_back ({ e.ppq - originBeat, 0.25, e.note, std::max (1, (int) e.velocity) });
                src[e.note] = (int) out.size() - 1;
                if (source == vibe::kLanes + 2)
                    drumNotes.push_back (out.size() - 1);
            }
            else if (src[e.note] >= 0)
            {
                auto& n = out[(size_t) src[e.note]];
                n.length = std::max (0.01, e.ppq - originBeat - n.start);
                src[e.note] = -1;
            }
        }
        for (auto& src : open)
            for (int n = 0; n < 128; ++n)
                if (src[(size_t) n] >= 0)
                {
                    auto& ev = out[(size_t) src[(size_t) n]];
                    ev.length = std::max (0.01, endBeat - originBeat - ev.start);
                }
        // A drum hit is captured with its off a quarter step later (SEQ-4): rolls and line hits can come sooner, so each ends
        // where the next hit of its pitch starts.
        std::sort (drumNotes.begin(), drumNotes.end(), [&out] (size_t a, size_t b)
                   { return out[a].note != out[b].note ? out[a].note < out[b].note : out[a].start < out[b].start; });
        for (size_t i = 0; i + 1 < drumNotes.size(); ++i)
        {
            auto& a = out[drumNotes[i]];
            const auto& b = out[drumNotes[i + 1]];
            if (a.note == b.note)
                a.length = std::min (a.length, std::max (0.01, b.start - a.start));
        }
        std::stable_sort (out.begin(), out.end(), [] (const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
        return out;
    }
}

juce::File clipsDir()
{
    return presets::rootDir().getParentDirectory().getChildFile ("Clips");
}

std::vector<NoteEvent> fromCaptured (const std::deque<VibeEngine::CapturedNote>& captured, int bars, double beatsPerBar,
                                     uint32_t what)
{
    // The window ends on the bar after the last note of the chosen sources.
    const VibeEngine::CapturedNote* last = nullptr;
    for (auto it = captured.rbegin(); it != captured.rend(); ++it)
        if ((bitFor (it->lane) & what) != 0) { last = &*it; break; }
    if (last == nullptr)
        return {};
    const double lastBeat = last->ppq;
    const double endBar = std::ceil ((lastBeat + 1.0e-6) / beatsPerBar) * beatsPerBar;
    const double startBeat = std::max (endBar - bars * beatsPerBar, std::floor (captured.front().ppq / beatsPerBar) * beatsPerBar);
    std::vector<VibeEngine::CapturedNote> window;
    for (const auto& c : captured)
        if (c.ppq >= startBeat - 1.0e-6)
            window.push_back (c);
    auto notes = pairUp (window, startBeat, endBar, what);
    // Notes that were already sounding when the window starts are dropped (their onset is outside).
    notes.erase (std::remove_if (notes.begin(), notes.end(), [] (const NoteEvent& n) { return n.start < -1.0e-6; }), notes.end());
    return notes;
}

std::vector<NoteEvent> renderClip (const VibeEngine::Settings& settingsIn, const vibe::Sequencer& seqIn, int bars,
                                   bool usePattern, double bpm, uint32_t lanes)
{
    auto settings = settingsIn;
    auto seq = seqIn;
    settings.on = true;
    settings.source = VibeEngine::Source::ChordTrack;
    settings.patternOn = true;
    for (int l = 0; l < vibe::kLanes; ++l)
        if ((lanes & laneBit (l)) == 0)
            seq.settings[(size_t) l].enabled = false;
    if (! usePattern)
    {
        // Held chords: one chord hit per slot, lasting the whole slot (Chords lane only).
        auto& pattern = seq.lanes[0];
        pattern = vibe::Pattern();
        const int stepsPerSlot = juce::jmax (1, (int) std::lround (seq.slotBeats / 0.25));
        pattern.length = juce::jlimit (1, vibe::kMaxSteps, stepsPerSlot);
        pattern.steps[0].on = true;
        pattern.steps[0].chord = true;
        pattern.steps[0].velocity = 96;
        pattern.steps[0].gate = (float) stepsPerSlot * 0.97f / std::max (0.05f, settings.gate);
        seq.settings[0] = {};
        for (int l = 1; l < vibe::kLanes; ++l)
            seq.settings[(size_t) l].enabled = false;
        settings.stepBeats = 0.25;
        settings.swing = 0.0f;
    }

    const double sr = 48000.0;
    constexpr int block = 512;
    const double beats = bars * 4.0;
    const int total = (int) std::ceil (beats * 60.0 / bpm * sr) + block;

    auto engine = std::make_unique<VibeEngine>();
    engine->prepare (sr);
    Transport t;
    t.sampleRate = sr;
    t.bpm = bpm;
    t.playing = true;
    EventList none;
    auto out = std::make_unique<EventList>();
    auto midiOut = std::make_unique<EventList>();
    std::vector<VibeEngine::CapturedNote> events;
    for (int pos = 0; pos < total; pos += block)
    {
        t.ppqAtStart = pos / t.samplesPerBeat();
        engine->process (none, *out, *midiOut, settings, t, block, &seq);
        VibeEngine::CapturedNote buf[512];
        for (int n; (n = engine->popCaptured (buf, 512)) > 0;)
            for (int i = 0; i < n; ++i)
                if (buf[i].ppq < beats - 1.0e-6 || ! buf[i].on)
                    events.push_back (buf[i]);
    }
    auto notes = pairUp (events, 0.0, beats, kAllLanes);
    for (auto& n : notes)
        n.length = std::min (n.length, beats - n.start);
    return notes;
}

std::vector<NoteEvent> renderDrumClip (const vibe::DrumLane& d, int bars, float swing, const vibe::Groove& groove, double bpm,
                                       uint32_t seed, const vibe::Feel& feel)
{
    std::vector<NoteEvent> out;
    const double sb = d.rate >= 0 ? VibeEngine::rateToBeats (d.rate) : 0.25;
    const double beats = bars * 4.0;
    const int length = juce::jlimit (1, vibe::kMaxSteps, d.length);
    const double swingOffset = juce::jlimit (0.0f, 1.0f, swing) * 0.5 * sb;
    // As DrumMachine plays it: swing, the groove's and the feel's timing (PF-052 / PF-062), velocity, probability, rolls.
    auto stepTime = [&] (int k) { return k * sb + ((k & 1) != 0 ? swingOffset : 0.0) + vibe::stepOffsetBeats (groove, feel, k, sb, 100u, seed, bpm); };
    for (int k = 0; (double) k * sb < beats - 1.0e-9; ++k)
    {
        const int step = k % length;
        const auto g = vibe::grooveAt (groove, k * sb, sb, bpm);
        const double time = std::max (0.0, stepTime (k)), next = std::max (time, stepTime (k + 1));
        for (int v = 0; v < vibe::kDrumVoices; ++v)
        {
            const int vel = d.vel[(size_t) v][(size_t) step];
            const int chance = d.chance[(size_t) v][(size_t) step];
            if (vel <= 0 || d.lines[(size_t) v].active() || ! vibe::groovePlays (g.probability, k, 100u + (uint32_t) v, seed)
                || (chance < 100 && ! VibeEngine::stepPlays ((float) chance / 100.0f, k, length, (uint32_t) (vibe::kLanes + v), seed)))
                continue;
            const float jitter = feel.velocityJitter > 0.0f ? vibe::feelVelocity (feel, k, 100u + (uint32_t) v, seed) : 1.0f;
            const int r = std::max (1, (int) d.roll[(size_t) v][(size_t) step]);
            for (int j = 0; j < r; ++j)
            {
                const double at = time + (next - time) * (double) j / (double) r;
                const int played = juce::jlimit (1, 127, (int) std::lround ((float) vel * g.velocity * jitter * (j > 0 ? vibe::kRollRepeat : 1.0f)));
                out.push_back ({ at, 0.5 * sb / (double) r, vibe::drumNote (v), played });
            }
        }
    }
    // Pattern lines (AL-06), as DrumMachine plays them: their exact beats, repeating every `cycles` bars.
    for (int row = 0; row < vibe::kDrumVoices; ++row)
    {
        const auto& line = d.lines[(size_t) row];
        if (! line.active())
            continue;
        const double period = 4.0 * line.cycles;
        for (int m = 0; (double) m * period < beats - 1.0e-9; ++m)
            for (int i = 0; i < line.count; ++i)
            {
                const auto& h = line.hits[(size_t) i];
                const double at = m * period + h.beat;
                if (at >= beats - 1.0e-9) break;
                if (vibe::groovePlays (h.probability, (int64_t) m * vibe::kLineHits + i, 200u + (uint32_t) row, seed))
                    out.push_back ({ at, 0.125, vibe::drumNote (h.voice >= 0 ? h.voice : row), h.velocity });
            }
    }
    std::sort (out.begin(), out.end(), [] (const NoteEvent& a, const NoteEvent& b) { return a.start < b.start; });
    return out;
}

juce::File write (const std::vector<NoteEvent>& notes, double bpm, const juce::String& name, const juce::File& folder)
{
    return writeTracks ({ Track { name, notes, 1 } }, bpm, name, folder);
}

juce::File writeTracks (const std::vector<Track>& tracks, double bpm, const juce::String& name, const juce::File& folderIn)
{
    const auto folder = folderIn == juce::File() ? clipsDir() : folderIn;
    folder.createDirectory();
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S");
    const auto safe = juce::File::createLegalFileName (name.isEmpty() ? juce::String ("clip") : name);
    // PrismaticForge_<what>_<timestamp>.mid (SPEC 13.3), kept in Music/VibeForge/Clips so it survives.
    auto file = folder.getNonexistentChildFile ("PrismaticForge_" + safe.replaceCharacter (' ', '-') + "_" + stamp, ".mid", false);

    juce::MidiFile mf;
    mf.setTicksPerQuarterNote (kPpq);
    for (size_t t = 0; t < tracks.size(); ++t)
    {
        const auto& tr = tracks[t];
        const int ch = juce::jlimit (1, 16, tr.channel);
        juce::MidiMessageSequence track;
        if (t == 0)
        {
            track.addEvent (juce::MidiMessage::tempoMetaEvent ((int) std::lround (60000000.0 / bpm)), 0.0);
            track.addEvent (juce::MidiMessage::timeSignatureMetaEvent (4, 4), 0.0);
        }
        track.addEvent (juce::MidiMessage::textMetaEvent (3, tr.name.isNotEmpty() ? tr.name : safe), 0.0);
        for (const auto& n : tr.notes)
        {
            const double on = n.start * kPpq, off = (n.start + n.length) * kPpq;
            track.addEvent (juce::MidiMessage::noteOn (ch, juce::jlimit (0, 127, n.note), (juce::uint8) juce::jlimit (1, 127, n.velocity)), on);
            track.addEvent (juce::MidiMessage::noteOff (ch, juce::jlimit (0, 127, n.note)), std::max (on + 1.0, off - 1.0));
        }
        track.updateMatchedPairs();
        track.sort();
        mf.addTrack (track);
    }
    juce::FileOutputStream os (file);
    if (! os.openedOk() || ! mf.writeTo (os))
        return {};
    return file;
}

std::vector<NoteEvent> read (const juce::File& file)
{
    std::vector<NoteEvent> out;
    juce::FileInputStream in (file);
    juce::MidiFile mf;
    if (! in.openedOk() || ! mf.readFrom (in))
        return out;
    const double ppq = mf.getTimeFormat() > 0 ? mf.getTimeFormat() : kPpq;
    for (int t = 0; t < mf.getNumTracks(); ++t)
    {
        juce::MidiMessageSequence seq (*mf.getTrack (t));
        seq.updateMatchedPairs();
        for (int i = 0; i < seq.getNumEvents(); ++i)
        {
            const auto* e = seq.getEventPointer (i);
            if (! e->message.isNoteOn()) continue;
            const double start = e->message.getTimeStamp() / ppq;
            const double end = e->noteOffObject != nullptr ? e->noteOffObject->message.getTimeStamp() / ppq : start + 0.25;
            out.push_back ({ start, end - start, e->message.getNoteNumber(), e->message.getVelocity() });
        }
    }
    std::sort (out.begin(), out.end(), [] (const NoteEvent& a, const NoteEvent& b) { return a.start < b.start || (! (b.start < a.start) && a.note < b.note); });
    return out;
}

} // namespace vf::midiexport
