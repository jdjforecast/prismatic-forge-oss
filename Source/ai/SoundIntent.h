#pragma once

#include <juce_core/juce_core.h>
#include <array>

namespace vf
{

// ---- Typed vocabulary shared by the parser, the style catalog and the patch generator -----

enum class Role
{
    Bass, Sub808, Reese, AcidBass, Hoover, Growl, Rumble, LogDrum, OrganBass,
    Lead, SupersawLead, Pad, Pluck, Stab, Keys, Bell, Arp, Atmos, VocalChop, Drone,
    Kick, Snare, Clap, HiHat, Perc,
    Count
};

inline bool isDrumRole (Role r) noexcept { return r >= Role::Kick && r <= Role::Perc; }
// Struck sounds whose transient is the sound: no granular FX or Grain variant, it smears the hit into a cloud (PF-015).
inline bool isPercussiveRole (Role r) noexcept { return isDrumRole (r) || r == Role::Bell; }
// Melodic sounds whose hit is the sound: their variations never soften the attack (GEN-07c). Drums keep theirs through the
// guards (transient 10 ms, kick attack 5 ms); stabs may swell (the GEN-07 references do, for up to 650 ms).
inline bool isStruckMelodicRole (Role r) noexcept
{
    return r == Role::Bell || r == Role::Pluck || r == Role::Keys || r == Role::LogDrum || r == Role::Arp;
}

enum class Genre
{
    MelodicTechno, HardTechno, AcidTechno, MinimalTechno, DeepHouse, TechHouse, AfroHouse, ProgressiveHouse,
    UKGarage, Amapiano, BigRoom, FutureBass, Dubstep, Trance, HardDance, LiquidDnB, NeuroDnB, Jungle,
    Trap, Drill, BoomBap, LoFi, Reggaeton, Dembow, Phonk, Afrobeats, Ambient, Generic,
    Count
};

enum class Dim
{
    Brightness, Warmth, Grit, Movement, Space, Width, Punch, Length, Thickness, Texture, Metallic, Pump, Energy, Vintage,
    Weight,         // appended (GEN-10): low-end body; Thickness is density / width
    Count
};

enum class Flag { Glide, AcidResonance, Vocal, PitchDrop, Count };

// Named characters of the variations (GEN-03): A direct, B darker, C aggressive, D experimental.
enum class Character { Direct, Darker, Aggressive, Experimental };

constexpr int kNumRoles = (int) Role::Count;
constexpr int kNumGenres = (int) Genre::Count;
constexpr int kNumDims = (int) Dim::Count;
constexpr int kNumFlags = (int) Flag::Count;

struct NamedItem
{
    const char* key;          // stable machine key (presets, state, style files)
    const char* display;      // short UI name
    const char* description;  // plain-language description
};

const std::array<NamedItem, kNumRoles>& roleInfo();
const std::array<NamedItem, kNumGenres>& genreInfo();
const std::array<NamedItem, kNumDims>& dimInfo();
const std::array<NamedItem, kNumFlags>& flagInfo();

// Five plain-words levels (low -> high) per dimension; used for UI hints and summaries.
const std::array<const char*, 5>& dimLevels (Dim d);
// Adjectives for naming ("Dark" / "Bright", ...): index 0 = low end, 1 = high end.
std::pair<const char*, const char*> dimAdjectives (Dim d);

struct SoundIntent
{
    std::array<float, kNumRoles> role {};      // normalised distribution (sums to 1 when any evidence)
    std::array<float, kNumGenres> genre {};
    std::array<float, kNumDims> dim {};        // target 0..1
    std::array<float, kNumDims> dimWeight {};  // 0 = not specified (keep archetype), 1 = strongly specified
    std::array<bool, kNumDims> negated {};     // the user negated this dimension ("not bright")
    std::array<float, kNumFlags> flag {};      // probability 0..1

    bool hasRoleEvidence = false, hasGenreEvidence = false;
    float roleConfidence = 0.0f, genreConfidence = 0.0f;

    enum class Kind { NewSound, Tweak } kind = Kind::NewSound;
    Dim tweakDim = Dim::Brightness;
    float tweakDirection = 1.0f;   // +1 more, -1 less
    float tweakAmount = 0.5f;      // 0..1

    bool spanish = false;          // prompt contained Spanish vocabulary
    double latencyMs = 0.0;

    // Style catalog matches (indices into StyleCatalog moods / references) with weights.
    std::vector<std::pair<int, float>> moods;
    std::vector<std::pair<int, float>> references;
    bool wantsKit = false;         // "drums", "drum kit", "beat" -> expand into kit pieces
    int waveShape = -1;            // named oscillator shape: 0 saw, 1 square, 2 sine, 3 triangle, 4 pulse
    juce::String label;            // chip label for multi-sound prompts ("Bass", "Kick", ...)
    juce::String segmentText;      // the prompt segment this intent came from

    SoundIntent() { dim.fill (0.5f); }

    Role topRole() const;
    Genre topGenre() const;
    void normalise();              // renormalise distributions
    juce::String summary() const;  // "Bass · Acid Techno · dark, gritty, moving"
};

} // namespace vf
