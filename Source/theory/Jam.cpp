#include "Jam.h"
#include "../params/ParamTable.h"

namespace vf::jam
{

namespace
{
    // Pattern Style choices (ParamTable order).
    enum Style
    {
        ArpUp, ArpDown, ArpUpDown, ArpRandom, OffbeatBass, Rolling16ths, TranceGate, Dembow, Tresillo,
        UKGarage, TechnoStab, BrokenChord, HipHopBounce, PluckSequence, AcidLine, ReeseRoll, ChordPump, AfroGroove, Sustain
    };

    juce::String styleName (int style)
    {
        const auto& names = spec (P::PatStyle).choices;
        return juce::isPositiveAndBelow (style, names.size()) ? names[style] : juce::String ("?");
    }

    // "Pattern Rate" choices in beats: 1/4, 1/8, 1/8T, 1/16, 1/16T, 1/32.
    double rateBeats (int rate) noexcept
    {
        static constexpr double beats[] { 1.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125 };
        return beats[juce::jlimit (0, 5, rate)];
    }

    bool leadLike (Role r) noexcept
    {
        return r == Role::Lead || r == Role::SupersawLead || r == Role::Hoover;
    }
}

// "Jam · 124 BPM House · synth plays Arp (Pluck Sequence, long notes) · MIDI out: Bass (Offbeat Bass)".
// Lanes whose grid the user drew are named "your grid".
static juce::String summaryFor (const Result& r, const Context& c, const std::array<bool, vibe::kLanes>& edited)
{
    const auto band = bandFor (c.bpm);
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");      // (a raw UTF-8 literal would be read as Latin-1)
    auto style = [&] (int lane) { return edited[(size_t) lane] ? juce::String ("your grid") : styleName (r.styles[lane]); };
    const int s = r.synthLane;
    juce::String how = style (s);
    if (r.minGates[s] > 0.0f)
        how << ", long notes";
    if (r.rates[s] >= 0 && band < Band::HalfTime)
        how << ", " << spec (P::PatRate).choices[r.rates[s]];
    auto text = "Jam" + dot + juce::String (juce::roundToInt (c.bpm)) + " BPM " + bandName (band) + dot
              + "synth plays " + vibe::laneName (s) + " (" + how + ")";
    if (r.companionLane >= 0)
        text << dot << "MIDI out: " << vibe::laneName (r.companionLane) << " (" << style (r.companionLane) << ")";
    text << dot << "drums: " << vibe::drumStyleNames()[juce::jlimit (0, vibe::drumStyleNames().size() - 1, r.drumStyle)];
    return text;
}

int attackBucket (float a) noexcept
{
    return a < 0.02f ? 0 : (a < 0.08f ? 1 : (a < 0.25f ? 2 : 3));
}

Band bandFor (double bpm) noexcept
{
    if (bpm < 100.0) return Band::Slow;
    if (bpm < 118.0) return Band::Mid;
    if (bpm < 130.5) return Band::House;
    if (bpm < 145.0) return Band::Techno;
    if (bpm < 160.0) return Band::HalfTime;
    return Band::DnB;
}

const char* bandName (Band b) noexcept
{
    switch (b)
    {
        case Band::Slow:     return "Hip-Hop / Reggaeton tempo";
        case Band::Mid:      return "Afro / Downtempo";
        case Band::House:    return "House";
        case Band::Techno:   return "Techno";
        case Band::HalfTime: return "Half-time";
        case Band::DnB:      return "Drum & Bass";
    }
    return "";
}

int laneForRole (Role role) noexcept
{
    switch (role)
    {
        case Role::Bass: case Role::Sub808: case Role::Reese: case Role::AcidBass: case Role::Growl:
        case Role::Rumble: case Role::LogDrum: case Role::OrganBass:
            return 1;
        case Role::Lead: case Role::Pluck: case Role::Bell: case Role::Arp:
            return 2;
        case Role::VocalChop: case Role::Kick: case Role::Snare: case Role::Clap: case Role::HiHat: case Role::Perc:
            return 3;
        case Role::Hoover: case Role::SupersawLead: case Role::Pad: case Role::Stab: case Role::Keys:
        case Role::Atmos: case Role::Drone: case Role::Count:
            break;
    }
    return 0;
}

Result plan (const Context& c)
{
    Result r;
    const auto band = bandFor (c.bpm);
    r.synthLane = laneForRole (c.role);
    r.companionLane = r.synthLane == 1 ? 0 : 1;            // bass sounds get chords, everything else a bass line

    // Tempo decides the groove first...
    int chords = ChordPump, bass = OffbeatBass, arp = PluckSequence, free = UKGarage;
    switch (band)
    {
        case Band::Slow:     chords = HipHopBounce; bass = Tresillo;    arp = BrokenChord;   free = Dembow; break;
        case Band::Mid:      chords = ChordPump;    bass = Tresillo;    arp = PluckSequence; free = AfroGroove; break;
        case Band::House:    chords = ChordPump;    bass = OffbeatBass; arp = PluckSequence; free = UKGarage; break;
        case Band::Techno:   chords = TechnoStab;   bass = Rolling16ths; arp = ArpUpDown;    free = TechnoStab; break;
        case Band::HalfTime: chords = HipHopBounce; bass = Tresillo;    arp = ArpDown;       free = HipHopBounce; break;
        case Band::DnB:      chords = BrokenChord;  bass = ReeseRoll;   arp = PluckSequence; free = Rolling16ths; break;
    }

    // ...then the genre of the sound refines it...
    switch (c.genre)
    {
        case Genre::Reggaeton: case Genre::Dembow:
            chords = Dembow; bass = Tresillo; free = Dembow; break;
        case Genre::UKGarage:
            chords = UKGarage; free = UKGarage; break;
        case Genre::AcidTechno:
            bass = AcidLine; break;
        case Genre::HardTechno:
            chords = TechnoStab; bass = Rolling16ths; break;
        case Genre::Trance: case Genre::HardDance:
            chords = TranceGate; arp = ArpUp; break;
        case Genre::AfroHouse: case Genre::Afrobeats: case Genre::Amapiano:
            arp = AfroGroove; free = AfroGroove; break;
        case Genre::DeepHouse: case Genre::TechHouse: case Genre::ProgressiveHouse:
            chords = ChordPump; bass = OffbeatBass; break;
        case Genre::LiquidDnB: case Genre::NeuroDnB: case Genre::Jungle:
            bass = ReeseRoll; break;
        case Genre::Trap: case Genre::Drill: case Genre::BoomBap: case Genre::LoFi: case Genre::Phonk:
            chords = HipHopBounce; bass = Tresillo; break;
        case Genre::MelodicTechno:
            arp = PluckSequence; break;
        default:
            break;
    }

    // ...and a few sounds have their own signature line.
    switch (c.role)
    {
        case Role::AcidBass:  bass = AcidLine; break;
        case Role::Reese:     bass = ReeseRoll; break;
        case Role::Rumble:    bass = Rolling16ths; break;
        case Role::LogDrum:   bass = AfroGroove; break;
        case Role::OrganBass: bass = OffbeatBass; break;
        case Role::Arp:       arp = band >= Band::Techno ? ArpUpDown : ArpUp; break;
        case Role::Stab:      if (chords == ChordPump || chords == BrokenChord) chords = TechnoStab; break;
        case Role::Pad: case Role::Atmos: case Role::Drone:
            chords = Sustain; break;                   // slow sounds need the chord held, not 30 ms hits
        default: break;
    }

    r.styles[0] = chords;
    r.styles[1] = bass;
    r.styles[2] = arp;
    r.styles[3] = free;

    // Drum lane: the tempo band picks a groove, the genre refines it (vibe::drumStyleNames order).
    enum { FourFloor, Techno, House, Trap, Drill, DembowD, BoomBap, Garage, Breakbeat, DnB, AfroHouse, Minimal, LoFiD, OneDrop };
    int drums = House;
    switch (band)
    {
        case Band::Slow:     drums = BoomBap; break;
        case Band::Mid:      drums = AfroHouse; break;
        case Band::House:    drums = House; break;
        case Band::Techno:   drums = Techno; break;
        case Band::HalfTime: drums = Trap; break;
        case Band::DnB:      drums = DnB; break;
    }
    switch (c.genre)
    {
        case Genre::Reggaeton: case Genre::Dembow:                        drums = DembowD; break;
        case Genre::UKGarage:                                             drums = Garage; break;
        case Genre::Trap: case Genre::Phonk: case Genre::Dubstep: case Genre::FutureBass: drums = Trap; break;
        case Genre::Drill:                                                drums = Drill; break;
        case Genre::BoomBap:                                              drums = BoomBap; break;
        case Genre::LoFi:                                                 drums = LoFiD; break;
        case Genre::AfroHouse: case Genre::Afrobeats: case Genre::Amapiano: drums = AfroHouse; break;
        case Genre::MinimalTechno: case Genre::Ambient:                   drums = Minimal; break;
        case Genre::HardTechno: case Genre::AcidTechno: case Genre::MelodicTechno: drums = Techno; break;
        case Genre::DeepHouse: case Genre::TechHouse: case Genre::ProgressiveHouse: drums = House; break;
        case Genre::BigRoom: case Genre::Trance: case Genre::HardDance:  drums = FourFloor; break;
        case Genre::LiquidDnB: case Genre::NeuroDnB: case Genre::Jungle:  drums = DnB; break;
        default: break;
    }
    r.drumStyle = drums;

    // Fast tempos: chords and arps move in 8ths (half-time feel), bass keeps rolling in 16ths.
    if (band >= Band::HalfTime)
        r.rates[0] = r.rates[2] = r.rates[3] = 1;

    // Note lengths for the lane that plays the synth: leads sing long notes, and a sound whose
    // attack takes a good part of the step needs long notes - and a slower lane when even a whole
    // step is too short for it to speak. Pads and drones already hold the chord (Sustain).
    const int s = r.synthLane;
    if (! isDrumRole (c.role) && r.styles[s] != Sustain)
    {
        const double beatSec = 60.0 / std::max (20.0, c.bpm);
        const int laneRate = r.rates[s] >= 0 ? r.rates[s] : juce::jlimit (0, 5, c.globalRate);
        const double stepSec = rateBeats (laneRate) * beatSec;
        if (leadLike (c.role) || c.attack > 0.2 * stepSec)
            r.minGates[s] = 0.9f;
        if (c.attack > 0.5 * stepSec)
        {
            int slower = 0;                                                 // 1/4 unless 1/8 is enough
            if (rateBeats (laneRate) < rateBeats (1) && c.attack <= 0.5 * rateBeats (1) * beatSec)
                slower = 1;
            r.rates[s] = slower;
            r.minGates[s] = 0.95f;
        }
    }

    r.summary = summaryFor (r, c, {});
    return r;
}

Result configure (vibe::Sequencer& seq, const Context& c)
{
    auto r = plan (c);
    for (int lane = 0; lane < vibe::kLanes; ++lane)
    {
        auto& ls = seq.settings[(size_t) lane];
        auto& pattern = seq.lanes[(size_t) lane];
        if (! pattern.edited)                            // grids the user drew are theirs
            pattern = vibe::makeStyle (r.styles[lane]);

        ls.enabled = lane == r.synthLane || lane == r.companionLane;
        if (lane == r.synthLane)          ls.output = vibe::LaneOutput::Synth;
        else if (lane == r.companionLane) ls.output = vibe::LaneOutput::MidiOut;
        // (lanes Jam switches off keep their output, so turning one back on does what it did before)
        ls.rate = (int8_t) r.rates[lane];
        ls.minGate = r.minGates[lane];
    }
    if (! seq.drums.edited)                              // a drum grid the user drew is theirs too
        seq.drums = vibe::makeDrumStyle (r.drumStyle, seq.drums);
    std::array<bool, vibe::kLanes> edited {};
    for (int lane = 0; lane < vibe::kLanes; ++lane)
        edited[(size_t) lane] = seq.lanes[(size_t) lane].edited;
    r.summary = summaryFor (r, c, edited);
    return r;
}

} // namespace vf::jam
