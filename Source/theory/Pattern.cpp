#include "Pattern.h"
#include "../dsp/drums/Kits.h"

namespace vf::vibe
{

namespace
{
    // Helpers to write 16-step grids compactly.
    Step note (int8_t n, int8_t oct = 0, uint8_t vel = 100, float gate = 1.0f)
    {
        Step s;
        s.on = true;
        s.note = n;
        s.octave = oct;
        s.velocity = vel;
        s.gate = gate;
        return s;
    }

    Step chordHit (uint8_t vel = 100, float gate = 1.0f)
    {
        Step s = note (0, 0, vel, gate);
        s.chord = true;
        return s;
    }

    Pattern grid16 (std::initializer_list<std::pair<int, Step>> hits)
    {
        Pattern p;
        p.length = 16;
        for (const auto& [i, s] : hits)
            if (i >= 0 && i < kMaxSteps) p.steps[(size_t) i] = s;
        return p;
    }

    Pattern arp (ArpMode mode)
    {
        Pattern p;
        p.length = 16;
        p.arp = mode;
        for (int i = 0; i < 16; ++i)
            p.steps[(size_t) i] = note (kArpNext, 0, (uint8_t) (i % 4 == 0 ? 110 : 92), 0.8f);
        return p;
    }
}

int numStyles() { return 19; }

float suggestedSwing (int style)
{
    switch (style)
    {
        case 9:  return 0.55f;   // UK Garage
        case 12: return 0.45f;   // Hip-Hop Bounce
        case 17: return 0.3f;    // Afro Groove
        default: return -1.0f;
    }
}

// Step gates are the designed note lengths in steps (with the Gate parameter at its default 1.0):
// stabs ~0.6, arps and plucks 0.7-0.8, offbeat chords 1.6 (between a 1/16 and a 1/8), grooves on
// 8ths 1.6, laid-back hip-hop chords up to 4 steps.
Pattern makeStyle (int style)
{
    Pattern p;
    switch (style)
    {
        case 0: p = arp (ArpMode::Up); break;
        case 1: p = arp (ArpMode::Down); break;
        case 2: p = arp (ArpMode::UpDown); break;
        case 3: p = arp (ArpMode::Random); break;

        case 4:   // Offbeat Bass: the classic house / techno "and" of every beat
            p = grid16 ({ { 2, note (0, -1, 110, 1.4f) }, { 6, note (0, -1, 110, 1.4f) },
                          { 10, note (0, -1, 110, 1.4f) }, { 14, note (0, -1, 110, 1.4f) } });
            break;

        case 5:   // Rolling 16ths: leaves the downbeats for the kick
        {
            p.length = 16;
            for (int i = 0; i < 16; ++i)
                if (i % 4 != 0)
                    p.steps[(size_t) i] = note (0, -1, (uint8_t) (i % 4 == 2 ? 115 : 88), 0.8f);
            break;
        }

        case 6:   // Trance Gate: the whole chord chopped in 16ths
        {
            p.length = 16;
            for (int i = 0; i < 16; ++i)
                p.steps[(size_t) i] = chordHit ((uint8_t) (i % 2 == 0 ? 110 : 85), 0.6f);
            break;
        }

        case 7:   // Dembow: boom-ch-boom-chick on the chord (0, 3, 4, 6 per half bar)
            p = grid16 ({ { 0, chordHit (115, 1.0f) }, { 3, chordHit (95, 0.8f) }, { 4, chordHit (105, 1.0f) }, { 6, chordHit (95, 0.8f) },
                          { 8, chordHit (115, 1.0f) }, { 11, chordHit (95, 0.8f) }, { 12, chordHit (105, 1.0f) }, { 14, chordHit (95, 0.8f) } });
            break;

        case 8:   // Tresillo 3-3-2 (bass)
            p = grid16 ({ { 0, note (0, -1, 115, 2.4f) }, { 3, note (0, -1, 100, 2.4f) }, { 6, note (0, -1, 105, 1.6f) },
                          { 8, note (0, -1, 115, 2.4f) }, { 11, note (2, -1, 100, 2.4f) }, { 14, note (1, -1, 105, 1.6f) } });
            break;

        case 9:   // UK Garage 2-step chord stabs (use with swing)
            p = grid16 ({ { 0, chordHit (110, 1.0f) }, { 3, chordHit (95, 0.8f) }, { 6, chordHit (100, 1.0f) },
                          { 10, chordHit (105, 0.8f) }, { 13, chordHit (95, 0.8f) } });
            break;

        case 10:  // Techno Stab: short syncopated hits
        {
            p = grid16 ({ { 3, chordHit (100, 0.6f) }, { 6, chordHit (118, 0.6f) }, { 10, chordHit (100, 0.6f) }, { 13, chordHit (110, 0.6f) } });
            p.steps[6].accent = true;
            break;
        }

        case 11:  // Broken Chord (8ths): 1-5-3-5 motion
            p = grid16 ({ { 0, note (0, 0, 100, 1.6f) }, { 2, note (2, 0, 100, 1.6f) }, { 4, note (1, 0, 100, 1.6f) }, { 6, note (2, 0, 100, 1.6f) },
                          { 8, note (0, 0, 100, 1.6f) }, { 10, note (2, 0, 100, 1.6f) }, { 12, note (1, 0, 100, 1.6f) }, { 14, note (3, 0, 100, 1.6f) } });
            break;

        case 12:  // Hip-Hop Bounce: laid-back chord hits
            p = grid16 ({ { 0, chordHit (110, 4.0f) }, { 7, chordHit (95, 2.4f) }, { 10, chordHit (100, 4.0f) } });
            break;

        case 13:  // Pluck Sequence
        {
            const int8_t notes[16] { 0, 1, 2, 1, 3, 2, 1, 2, 0, 1, 2, 3, 2, 1, 0, 1 };
            p.length = 16;
            for (int i = 0; i < 16; ++i)
                if (i != 7 && i != 15)
                    p.steps[(size_t) i] = note (notes[i], 0, (uint8_t) (i % 4 == 0 ? 112 : 90), 0.7f);
            break;
        }

        case 14:  // Acid Line: accents, slides and octave jumps (303 style)
        {
            struct A { int8_t n, oct; bool acc, slide; bool on; };
            const A a[16] { { 0,-1,true,false,true }, { 0,-1,false,false,true }, { 0,0,false,true,true }, { 0,-1,false,false,true },
                            { 2,-1,true,false,true }, { 0,-1,false,true,true }, { 1,-1,false,false,true }, { 0,0,false,false,false },
                            { 0,-1,true,false,true }, { 0,-1,false,true,true }, { 3,-1,false,false,true }, { 2,-1,false,false,true },
                            { 0,0,true,true,true }, { 0,-1,false,false,true }, { 1,-1,false,true,true }, { 0,-1,false,false,true } };
            p.length = 16;
            for (int i = 0; i < 16; ++i)
                if (a[i].on)
                {
                    auto s = note (a[i].n, a[i].oct, 96, 0.7f);
                    s.accent = a[i].acc;
                    s.slide = a[i].slide;
                    p.steps[(size_t) i] = s;
                }
            break;
        }

        case 15:  // Reese Roll: long rolling bass notes with slides (DnB)
        {
            p = grid16 ({ { 0, note (0, -1, 110, 1.9f) }, { 6, note (0, -1, 100, 1.2f) }, { 10, note (2, -1, 100, 0.9f) }, { 12, note (1, -1, 105, 1.9f) } });
            p.steps[6].slide = true;
            break;
        }

        case 16:  // Chord Pump: offbeat chords that breathe with the sidechain
            p = grid16 ({ { 2, chordHit (105, 1.6f) }, { 6, chordHit (105, 1.6f) }, { 10, chordHit (105, 1.6f) }, { 14, chordHit (105, 1.6f) } });
            break;

        case 17:  // Afro Groove: syncopated plucks
            p = grid16 ({ { 0, note (0, 0, 110, 1.0f) }, { 3, note (2, 0, 95, 1.0f) }, { 6, note (1, 0, 100, 1.0f) },
                          { 8, note (3, 0, 105, 1.0f) }, { 10, note (2, 0, 95, 1.0f) }, { 13, note (1, 0, 100, 1.0f) } });
            break;

        case 18:  // Sustain: the chord held and tied from step to step (pads, drones); changes with the chord
            p.length = 16;
            for (auto i = 0; i < 16; ++i)
            {
                p.steps[(size_t) i] = chordHit (100, 1.0f);
                p.steps[(size_t) i].slide = true;
            }
            break;

        default: p = arp (ArpMode::Up); break;
    }
    p.style = juce::jlimit (0, numStyles() - 1, style);
    p.edited = false;
    return p;
}

std::unique_ptr<juce::XmlElement> toXml (const Pattern& p)
{
    auto xml = std::make_unique<juce::XmlElement> ("Pattern");
    xml->setAttribute ("length", p.length);
    xml->setAttribute ("arp", (int) p.arp);
    xml->setAttribute ("style", p.style);
    xml->setAttribute ("edited", p.edited ? 1 : 0);
    xml->setAttribute ("numSlots", p.numSlots);
    xml->setAttribute ("slotBeats", (double) p.slotBeats);
    xml->setAttribute ("seed", (int) p.seed);
    juce::StringArray slots;
    for (auto d : p.slots) slots.add (juce::String ((int) d));
    xml->setAttribute ("slots", slots.joinIntoString (","));
    for (int i = 0; i < p.length; ++i)
    {
        const auto& s = p.steps[(size_t) i];
        if (! s.on) continue;
        auto* e = xml->createNewChildElement ("S");
        e->setAttribute ("i", i);
        e->setAttribute ("n", (int) s.note);
        if (s.chord) e->setAttribute ("c", 1);
        if (s.octave != 0) e->setAttribute ("o", (int) s.octave);
        e->setAttribute ("v", (int) s.velocity);
        if (s.accent) e->setAttribute ("a", 1);
        if (s.slide) e->setAttribute ("sl", 1);
        if (s.gate != 1.0f) e->setAttribute ("g", (double) s.gate);
        if (s.probability < 1.0f) e->setAttribute ("p", (double) s.probability);
    }
    return xml;
}

int8_t sanitiseSlot (int v) noexcept
{
    // Rest, a degree 0..6, or a chromatic chord (theory::kChromaticSlot + 0..23).
    if (v >= 32 && v < 32 + 24)
        return (int8_t) v;
    return (int8_t) juce::jlimit (-1, 6, v);
}

Pattern fromXml (const juce::XmlElement& xml)
{
    Pattern p;
    p.length = juce::jlimit (1, kMaxSteps, xml.getIntAttribute ("length", 16));
    p.arp = (ArpMode) juce::jlimit (0, 3, xml.getIntAttribute ("arp", 0));
    p.style = juce::jlimit (0, numStyles() - 1, xml.getIntAttribute ("style", 0));
    p.edited = xml.getIntAttribute ("edited", 0) != 0;
    p.numSlots = juce::jlimit (1, kMaxSlots, xml.getIntAttribute ("numSlots", 4));
    p.slotBeats = (float) juce::jlimit (1.0, 8.0, xml.getDoubleAttribute ("slotBeats", 4.0));
    p.seed = (uint32_t) xml.getIntAttribute ("seed", 1);
    const auto slots = juce::StringArray::fromTokens (xml.getStringAttribute ("slots"), ",", "");
    for (int i = 0; i < kMaxSlots; ++i)
        p.slots[(size_t) i] = i < slots.size() ? sanitiseSlot (slots[i].getIntValue()) : kEmptySlot;
    for (auto* e : xml.getChildWithTagNameIterator ("S"))
    {
        const int i = e->getIntAttribute ("i", -1);
        if (i < 0 || i >= kMaxSteps) continue;
        Step s;
        s.on = true;
        s.note = (int8_t) juce::jlimit (0, (int) kArpNext, e->getIntAttribute ("n"));
        s.chord = e->getIntAttribute ("c") != 0;
        s.octave = (int8_t) juce::jlimit (-2, 2, e->getIntAttribute ("o"));
        s.velocity = (uint8_t) juce::jlimit (1, 127, e->getIntAttribute ("v", 100));
        s.accent = e->getIntAttribute ("a") != 0;
        s.slide = e->getIntAttribute ("sl") != 0;
        s.gate = (float) juce::jlimit (0.05, 4.0, e->getDoubleAttribute ("g", 1.0));
        s.probability = (float) juce::jlimit (0.0, 1.0, e->getDoubleAttribute ("p", 1.0));
        p.steps[(size_t) i] = s;
    }
    return p;
}

//==============================================================================
const char* laneName (int lane)
{
    static const char* const names[] { "Chords", "Bass", "Arp", "Free" };
    return names[juce::jlimit (0, kLanes - 1, lane)];
}

Sequencer::Sequencer()
{
    // Chords play the main style; bass and arp are ready but off until chosen (or set by Jam mode).
    drums = makeDrumStyle (0);                // ready, off until switched on (or by Jam)
    lanes[0] = makeStyle (0);
    lanes[1] = makeStyle (4);                 // offbeat bass
    lanes[2] = makeStyle (13);                // pluck sequence
    lanes[3] = makeStyle (11);                // broken chord
    settings[1].enabled = false;
    settings[1].octave = 0;                   // bass styles already sit an octave down
    settings[1].channel = 2;
    settings[2].enabled = false;
    settings[2].octave = 1;
    settings[2].channel = 3;
    settings[3].enabled = false;
    settings[3].channel = 4;
}

//==============================================================================
const char* drumVoiceName (int voice)
{
    static const char* names[kDrumVoices] { "Kick", "Snare", "Clap", "Closed hat", "Open hat", "Perc" };
    return names[(size_t) juce::jlimit (0, kDrumVoices - 1, voice)];
}

int drumVoiceForNote (int note) noexcept
{
    switch (note)
    {
        case 35: case 36: return 0;
        case 38: case 40: return 1;
        case 39:          return 2;
        case 42: case 44: return 3;
        case 46:          return 4;
        case 37:          return 5;
        default:          return -1;
    }
}

int drumNote (int voice) noexcept
{
    static constexpr int notes[kDrumVoices] { 36, 38, 39, 42, 46, 37 };
    return notes[(size_t) juce::jlimit (0, kDrumVoices - 1, voice)];
}

const juce::StringArray& drumStyleNames()
{
    static const juce::StringArray names { "Four on the floor", "Techno", "House", "Trap", "Drill", "Dembow",
                                           "Boom bap", "UK garage", "Breakbeat", "Drum & bass", "Afro house",
                                           "Minimal", "Lo-fi", "One drop" };
    return names;
}

DrumLane makeDrumStyle (int style, const DrumLane& keep)
{
    DrumLane d;
    d.enabled = keep.enabled;
    d.output = keep.output;
    d.channel = keep.channel;
    d.level = keep.level;
    d.fxSend = keep.fxSend;
    d.rate = keep.rate;
    d.kit = keep.kit;
    d.missingKit = keep.missingKit;
    d.lineText = keep.lineText;                       // pattern lines are the user's: a new style keeps them
    d.lines = keep.lines;
    d.lineGrammar = keep.lineGrammar;
    d.length = 16;
    d.style = juce::jlimit (0, drumStyleNames().size() - 1, style);
    d.edited = false;

    // hits (voice, steps, velocity): 100 = normal, 127 = accent, 40-70 = ghost notes.
    auto hit = [&d] (DrumVoice v, std::initializer_list<int> steps, int vel = 100)
    {
        for (int k : steps)
            d.vel[(size_t) v][(size_t) k] = (uint8_t) vel;
    };
    auto hats16 = [&d] (DrumVoice v, int strong, int weak)
    {
        for (int k = 0; k < 16; ++k)
            d.vel[(size_t) v][(size_t) k] = (uint8_t) ((k % 2) == 0 ? strong : weak);
    };
    using V = DrumVoice;
    switch (d.style)
    {
        case 0:  hit (V::Kick, { 0, 4, 8, 12 }); hit (V::Clap, { 4, 12 }); hit (V::ClosedHat, { 2, 6, 10, 14 }); break;
        case 1:  hit (V::Kick, { 0, 4, 8, 12 }, 110); hats16 (V::ClosedHat, 45, 70); hit (V::OpenHat, { 2, 6, 10, 14 }, 90);
                 hit (V::Clap, { 4, 12 }, 85); hit (V::Perc, { 3, 11 }, 55); break;
        case 2:  hit (V::Kick, { 0, 4, 8, 12 }); hit (V::Clap, { 4, 12 }); hit (V::OpenHat, { 2, 6, 10, 14 }, 85);
                 hit (V::ClosedHat, { 1, 3, 5, 7, 9, 11, 13, 15 }, 50); hit (V::Perc, { 7, 15 }, 60); break;
        case 3:  hit (V::Kick, { 0, 6, 10 }); hit (V::Snare, { 8 }); hit (V::Clap, { 8 }, 90); hats16 (V::ClosedHat, 90, 55);
                 hit (V::ClosedHat, { 13, 15 }, 75); hit (V::OpenHat, { 14 }, 70);
                 d.roll[(size_t) V::ClosedHat][13] = 3; d.roll[(size_t) V::ClosedHat][15] = 2;    // trap hat rolls (PF-062)
                 break;
        case 4:  hit (V::Kick, { 0, 3, 10 }); hit (V::Snare, { 8 }); hit (V::Snare, { 15 }, 45);
                 hit (V::ClosedHat, { 0, 3, 6, 8, 11, 14 }, 85); hit (V::Perc, { 13 }, 60);
                 d.roll[(size_t) V::ClosedHat][6] = 2; d.roll[(size_t) V::ClosedHat][14] = 3;     // drill triplet roll
                 break;
        case 5:  hit (V::Kick, { 0, 4, 8, 12 }); hit (V::Snare, { 3, 6, 11, 14 }); hit (V::ClosedHat, { 0, 2, 4, 6, 8, 10, 12, 14 }, 70); break;
        case 6:  hit (V::Kick, { 0, 7, 10 }); hit (V::Snare, { 4, 12 }); hit (V::ClosedHat, { 0, 2, 4, 6, 8, 10, 12, 14 }, 80);
                 hit (V::OpenHat, { 14 }, 60); break;
        case 7:  hit (V::Kick, { 0, 10 }); hit (V::Clap, { 4, 12 }); hit (V::ClosedHat, { 2, 6, 10, 14 }, 90);
                 hit (V::ClosedHat, { 3, 7, 11, 15 }, 45); hit (V::Perc, { 7 }, 60); break;
        case 8:  hit (V::Kick, { 0, 10 }); hit (V::Snare, { 4, 12 }); hit (V::Snare, { 7, 9 }, 45);
                 hit (V::ClosedHat, { 0, 2, 4, 6, 8, 10, 12, 14 }, 80); hit (V::OpenHat, { 6 }, 60); break;
        case 9:  hit (V::Kick, { 0, 10 }); hit (V::Snare, { 4, 12 }, 110); hit (V::Snare, { 7, 15 }, 40);
                 hit (V::ClosedHat, { 0, 2, 4, 6, 8, 10, 12, 14 }, 75); break;
        case 10: hit (V::Kick, { 0, 4, 8, 12 }); hit (V::Perc, { 3, 6, 10, 13 }, 80); hit (V::OpenHat, { 2, 6, 10, 14 }, 75);
                 hit (V::Clap, { 12 }, 80); hats16 (V::ClosedHat, 40, 30); break;
        case 11: hit (V::Kick, { 0, 4, 8, 12 }); hit (V::ClosedHat, { 2, 6, 10, 14 }, 70); hit (V::Perc, { 7, 13 }, 60);
                 hit (V::Clap, { 12 }, 80); break;
        case 12: hit (V::Kick, { 0, 9 }, 90); hit (V::Snare, { 4, 12 }, 85); hit (V::ClosedHat, { 0, 2, 4, 6, 8, 10, 12, 14 }, 55); break;
        case 13: hit (V::Kick, { 8 }); hit (V::Perc, { 8 }, 90); hit (V::ClosedHat, { 0, 2, 4, 6, 8, 10, 12, 14 }, 65); break;
        default: break;
    }
    return d;
}

std::unique_ptr<juce::XmlElement> toXml (const Sequencer& s)
{
    auto xml = std::make_unique<juce::XmlElement> ("Sequencer");
    xml->setAttribute ("numSlots", s.numSlots);
    xml->setAttribute ("slotBeats", (double) s.slotBeats);
    xml->setAttribute ("seed", (int) s.seed);
    juce::StringArray slots;
    for (auto d : s.slots) slots.add (juce::String ((int) d));
    xml->setAttribute ("slots", slots.joinIntoString (","));
    if (s.grooveIndex >= 0 && s.grooveIndex < (int) grooves().size())
        xml->setAttribute ("groove", grooves()[(size_t) s.grooveIndex].id);   // by id: indices may move
    else if (s.grooveIndex == kLoopGroove && s.loopGroove.active())
        xml->setAttribute ("groove", "loop");
    else if (s.missingGroove.isNotEmpty())
        xml->setAttribute ("groove", s.missingGroove);                        // not installed here: kept for when it is
    if (s.loopGroove.active())                     // as a groove file (SPEC 11.3)
        xml->createNewChildElement ("LoopGroove")->addTextElement (grooveToJson ({ "from_loop", "From loop", s.loopGroove }));
    for (int i = 0; i < kLanes; ++i)
    {
        auto* lane = xml->createNewChildElement ("Lane");
        const auto& ls = s.settings[(size_t) i];
        lane->setAttribute ("enabled", ls.enabled ? 1 : 0);
        lane->setAttribute ("output", (int) ls.output);
        lane->setAttribute ("channel", (int) ls.channel);
        lane->setAttribute ("octave", (int) ls.octave);
        lane->setAttribute ("rate", (int) ls.rate);
        if (ls.minGate > 0.0f)
            lane->setAttribute ("minGate", (double) ls.minGate);
        if (s.locked[(size_t) i])                         // SEQ-1, only when on: a set that never used locks is unchanged
            lane->setAttribute ("locked", 1);
        lane->addChildElement (toXml (s.lanes[(size_t) i]).release());
    }
    auto* drums = xml->createNewChildElement ("Drums");
    const auto& d = s.drums;
    drums->setAttribute ("enabled", d.enabled ? 1 : 0);
    drums->setAttribute ("length", d.length);
    drums->setAttribute ("rate", (int) d.rate);
    drums->setAttribute ("output", (int) d.output);
    drums->setAttribute ("channel", (int) d.channel);
    drums->setAttribute ("level", (double) d.level);
    drums->setAttribute ("fxSend", (double) d.fxSend);
    drums->setAttribute ("style", d.style);
    // The kit by id (indices may move when kits are added): "auto" follows the style.
    const auto& kits = vf::drums::kits();
    drums->setAttribute ("kit", d.missingKit.isNotEmpty() ? d.missingKit                     // not installed here: kept (F-02)
                                : d.kit >= 0 && d.kit < (int) kits.size() ? kits[(size_t) d.kit].id : juce::String ("auto"));
    drums->setAttribute ("edited", d.edited ? 1 : 0);
    if (s.locked[(size_t) kLanes])
        drums->setAttribute ("locked", 1);
    for (int v = 0; v < kDrumVoices; ++v)
    {
        juce::StringArray row, rolls, chances;
        bool anyRoll = false, anyChance = false;
        for (int k = 0; k < kMaxSteps; ++k)
        {
            row.add (juce::String ((int) d.vel[(size_t) v][(size_t) k]));
            rolls.add (juce::String ((int) d.roll[(size_t) v][(size_t) k]));
            chances.add (juce::String ((int) d.chance[(size_t) v][(size_t) k]));
            anyRoll = anyRoll || d.roll[(size_t) v][(size_t) k] > 1;
            anyChance = anyChance || d.chance[(size_t) v][(size_t) k] < 100;
        }
        auto* r = drums->createNewChildElement ("Row");
        r->setAttribute ("steps", row.joinIntoString (","));
        if (anyRoll)
            r->setAttribute ("rolls", rolls.joinIntoString (","));
        if (anyChance)                                    // SEQ-4, only when a step is below 100: other sets are unchanged
            r->setAttribute ("chance", chances.joinIntoString (","));
        const auto& text = d.lineText[(size_t) v];
        if (text.isNotEmpty())
        {
            r->setAttribute ("line", text);
            // Only a line that needs grammar 2 says so: one that compiles with grammar 1 (every line before SEQ-4) is unchanged.
            if (d.lineGrammar[(size_t) v] >= 2 && ! compileLine (text, 1).ok && compileLine (text, d.lineGrammar[(size_t) v]).ok)
                r->setAttribute ("grammar", (int) d.lineGrammar[(size_t) v]);
        }
    }
    return xml;
}

Sequencer sequencerFromXml (const juce::XmlElement& xml, juce::StringArray* missing)
{
    Sequencer s;
    auto readTrack = [&s] (const juce::XmlElement& e)
    {
        s.numSlots = juce::jlimit (1, kMaxSlots, e.getIntAttribute ("numSlots", s.numSlots));
        s.slotBeats = (float) juce::jlimit (1.0, 8.0, e.getDoubleAttribute ("slotBeats", s.slotBeats));
        s.seed = (uint32_t) e.getIntAttribute ("seed", (int) s.seed);
        const auto slots = juce::StringArray::fromTokens (e.getStringAttribute ("slots"), ",", "");
        if (! slots.isEmpty())
            for (int i = 0; i < kMaxSlots; ++i)
                s.slots[(size_t) i] = i < slots.size() ? sanitiseSlot (slots[i].getIntValue()) : kEmptySlot;
    };

    if (xml.hasTagName ("Pattern"))          // a set saved before lanes existed: it becomes the Chords lane
    {
        s.lanes[0] = fromXml (xml);
        readTrack (xml);
        return s;
    }
    readTrack (xml);
    if (const auto* loop = xml.getChildByName ("LoopGroove"))
        if (auto g = parseGroove (loop->getAllSubText()))                         // invalid: no loop groove
            s.loopGroove = g->groove;
    const auto grooveId = xml.getStringAttribute ("groove");
    if (const int g = findGroove (grooveId); g >= 0)                               // none or unknown: no groove
    {
        s.grooveIndex = (int16_t) g;
        s.groove = grooves()[(size_t) g].groove;
    }
    else if (grooveId == "loop" && s.loopGroove.active())
    {
        s.grooveIndex = kLoopGroove;
        s.groove = s.loopGroove;
    }
    else if (grooveId.isNotEmpty() && grooveId != "loop")                         // from a pack that is not installed (F-02)
    {
        s.missingGroove = grooveId;
        if (missing != nullptr)
            missing->add ("groove \"" + grooveId + "\" (plays without a groove)");
    }
    int i = 0;
    for (auto* lane : xml.getChildWithTagNameIterator ("Lane"))
    {
        if (i >= kLanes) break;
        auto& ls = s.settings[(size_t) i];
        ls.enabled = lane->getIntAttribute ("enabled", 1) != 0;
        ls.output = (LaneOutput) juce::jlimit (0, (int) LaneOutput::Count - 1, lane->getIntAttribute ("output", 0));
        ls.channel = (uint8_t) juce::jlimit (1, 16, lane->getIntAttribute ("channel", 1));
        ls.octave = (int8_t) juce::jlimit (-2, 2, lane->getIntAttribute ("octave", 0));
        ls.rate = (int8_t) juce::jlimit (-1, 5, lane->getIntAttribute ("rate", -1));
        ls.minGate = (float) juce::jlimit (0.0, 1.5, lane->getDoubleAttribute ("minGate", 0.0));
        s.locked[(size_t) i] = lane->getIntAttribute ("locked", 0) != 0;
        if (auto* p = lane->getChildByName ("Pattern"))
            s.lanes[(size_t) i] = fromXml (*p);
        ++i;
    }
    if (auto* dx = xml.getChildByName ("Drums"))
    {
        auto& d = s.drums;
        d.enabled = dx->getIntAttribute ("enabled", 0) != 0;
        d.length = juce::jlimit (1, kMaxSteps, dx->getIntAttribute ("length", 16));
        d.rate = (int8_t) juce::jlimit (-1, 5, dx->getIntAttribute ("rate", -1));
        d.output = (DrumOutput) juce::jlimit (0, (int) DrumOutput::Count - 1, dx->getIntAttribute ("output", 0));
        d.channel = (uint8_t) juce::jlimit (1, 16, dx->getIntAttribute ("channel", 10));
        d.level = (float) juce::jlimit (0.0, 1.0, dx->getDoubleAttribute ("level", 0.8));
        d.fxSend = (float) juce::jlimit (0.0, 1.0, dx->getDoubleAttribute ("fxSend", 0.0));
        d.style = juce::jlimit (0, drumStyleNames().size() - 1, dx->getIntAttribute ("style", 0));
        // A set saved before kits existed played the default sound: it stays on Classic (not Auto, which would change it).
        const auto kit = dx->getStringAttribute ("kit", "classic");
        const int found = kit == "auto" ? -1 : vf::drums::findKit (kit);
        if (kit != "auto" && found < 0)                                            // from a pack that is not installed (F-02)
        {
            d.missingKit = kit;
            if (missing != nullptr)
                missing->add ("drum kit \"" + kit + "\" (Classic plays instead)");
        }
        d.kit = kit == "auto" ? (int16_t) -1 : (int16_t) std::max (0, found);
        d.edited = dx->getIntAttribute ("edited", 0) != 0;
        s.locked[(size_t) kLanes] = dx->getIntAttribute ("locked", 0) != 0;
        int v = 0;
        for (auto* row : dx->getChildWithTagNameIterator ("Row"))
        {
            if (v >= kDrumVoices) break;
            const auto steps = juce::StringArray::fromTokens (row->getStringAttribute ("steps"), ",", "");
            const auto rolls = juce::StringArray::fromTokens (row->getStringAttribute ("rolls"), ",", "");
            const auto chances = juce::StringArray::fromTokens (row->getStringAttribute ("chance"), ",", "");
            // A pattern line (AL-06): compiled again with the grammar it was saved with (1 unless the set says 2); one that
            // no longer compiles keeps its text and plays the grid.
            // Grammar 1 is kept only where it matters: a line saved without "grammar" that grammar 1 refuses (its error stays an
            // error). Any line grammar 1 reads compiles the same with grammar 2, so it (and an empty row) gets the current one.
            d.lineText[(size_t) v] = row->getStringAttribute ("line");
            const auto& text = d.lineText[(size_t) v];
            d.lineGrammar[(size_t) v] = (uint8_t) (row->hasAttribute ("grammar") ? juce::jlimit (1, kLineGrammar, row->getIntAttribute ("grammar"))
                                                   : text.isEmpty() || compileLine (text, 1).ok ? kLineGrammar : 1);
            if (const auto compiled = compileLine (d.lineText[(size_t) v], d.lineGrammar[(size_t) v]); compiled.ok)
                d.lines[(size_t) v] = compiled.line;
            for (int k = 0; k < kMaxSteps; ++k)
            {
                d.vel[(size_t) v][(size_t) k] = (uint8_t) juce::jlimit (0, 127, k < steps.size() ? steps[k].getIntValue() : 0);
                d.roll[(size_t) v][(size_t) k] = (uint8_t) juce::jlimit (0, 4, k < rolls.size() ? rolls[k].getIntValue() : 0);
                d.chance[(size_t) v][(size_t) k] = (uint8_t) juce::jlimit (0, 100, k < chances.size() ? chances[k].getIntValue() : 100);
            }
            ++v;
        }
    }
    return s;
}

} // namespace vf::vibe
