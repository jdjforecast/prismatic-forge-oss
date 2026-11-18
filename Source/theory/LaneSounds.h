#pragma once

#include "Pattern.h"
#include "../params/Patch.h"
#include <juce_core/juce_core.h>
#include <array>
#include <memory>

namespace vf::vibe
{

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"

// SEQ-2: the sound each melodic lane plays. "Main sound" is the SOUND page's (the one engine every lane shared before
// SEQ-2); an own sound is the lane's part - an engine and effects of its own. Message thread; the audio thread plays a
// LaneMix made from it. Not host parameters: the set and vibe files keep it (<LaneSounds>, only when not the default).
struct LaneSound
{
    bool own = false;
    Patch patch = Patch::defaults();          // the stored sound parameters (as a preset keeps them)
    juce::String name, role, presetFile;
    float level = 1.0f;                       // linear, 0..2
    float pan = 0.0f;                         // -1 (left) .. 1 (right)

    bool operator== (const LaneSound& o) const
    {
        return own == o.own && patch.v == o.patch.v && name == o.name && role == o.role && presetFile == o.presetFile
            && level == o.level && pan == o.pan;
    }
};

constexpr int kDrumsLane = kLanes;            // the drum lane in solo and keys (after Chords, Bass, Arp, Free)
constexpr int kMainKeys = -1;                 // the keys play the main sound

struct LaneSounds
{
    std::array<LaneSound, kLanes> lanes {};
    std::array<bool, kLanes + 1> solo {};     // Chords, Bass, Arp, Free, Drums
    int keys = kMainKeys;                     // the lane the keys play: its sound (the main one when it has none), the kit for Drums

    bool anySolo() const noexcept { for (bool b : solo) if (b) return true; return false; }
    bool anyOwn() const noexcept { for (const auto& l : lanes) if (l.own) return true; return false; }
    bool isDefault() const noexcept { return ! anyOwn() && ! anySolo() && keys == kMainKeys; }
    bool operator== (const LaneSounds& o) const { return lanes == o.lanes && solo == o.solo && keys == o.keys; }
};

// Voices a lane's part may sound at once (the main sound keeps 16): Chords 8, Bass 2, Arp 4, Free 4.
int partVoiceLimit (int lane) noexcept;

// <LaneSounds solo="0,1,0,0,0" keys="1"><Lane index="1" name=".." role=".." file=".." level="1" pan="0"><P id v/>...
// Lanes on the main sound are not written. Unknown parameter ids are ignored; missing ones keep their defaults.
std::unique_ptr<juce::XmlElement> toXml (const LaneSounds& s);
LaneSounds laneSoundsFromXml (const juce::XmlElement& xml);

// A lane sound from a patch: only the parameters a preset stores (the sound, its effects, the macros); the rest default.
Patch laneSoundPatch (const Patch& from);

// The parameters a lane sound is made of (what a preset stores, plus the engine it plays on): the ones Edit in SOUND
// swaps into the host parameters and back (SEQ-3). Built at load time; no allocation when asked.
bool isLaneSoundParam (int paramIndex) noexcept;
// Two lane sounds that differ in their macros only (a quick control moved): the part glides there, it does not fade.
bool differsInMacrosOnly (const Patch& a, const Patch& b) noexcept;

// Engine 6 (SEQ-3, coordinator 2026-10-20): the main sound plus the lane parts and the drums goes through a ceiling (0.97,
// as each sound's own output) and a part that has been silent for a second rests. Sets made on engine 5 or older play as
// before.
constexpr int kLaneMixEngine = 6;

// The Sound menu (SEQ-3, spec §4.3). The word Generate and Sounds for this vibe add for a lane: Chords "keys", Bass
// "bass", Arp "pluck", Free "lead".
juce::String laneRoleWord (int lane);
// The preset roles Browse shows for a lane: Chords keys / pad / stab, Bass the bass family, Arp pluck / arp / bell, Free
// lead / supersaw.
juce::StringArray laneRoleKeys (int lane);
// A Generate prompt for a lane: the text, with the lane's role word added when it names no sound type (and does not
// tweak the lane's own sound, "darker"), so the generator's rule parser keeps the lane's role.
juce::String lanePrompt (int lane, const juce::String& text, bool laneHasSound);

// What the audio thread plays: per lane its own sound (macros applied), gains and a version that changes with the sound
// (the part fades over to a new one); solo and keys routing. Built on the message thread, handed over whole.
struct LaneMix
{
    std::array<bool, kLanes> own {};
    std::array<Patch, kLanes> patch {};
    std::array<uint32_t, kLanes> version {};
    // Changes with any change of the sound, its macros included. A new serial with the same version: the part glides to
    // the new patch in place (quick controls, SEQ-3), without the fade a new version makes.
    std::array<uint32_t, kLanes> serial {};
    std::array<float, kLanes> gainL {}, gainR {};
    uint8_t solo = 0;                         // a bit per lane, bit kDrumsLane = the drums; 0 = no solo
    int8_t keysPart = -1;                     // where live keys go: -1 the main engine, 0..3 a lane's part, kDrumsLane the kit
    // Edit in SOUND (SEQ-3): the lane whose sound is in the host parameters (-1: none). While it is set, the main sound
    // plays `held` (the parameters as they were) for the lane-sound parameters; with `editLive` that lane's part plays
    // the parameters instead of its patch (not yet while they are being written, nor while they are being put back).
    int8_t editLane = -1;
    bool editLive = false;
    Patch held;
    uint32_t publishSerial = 0;               // which publish this is: the processor writes parameters once the audio has it
};

LaneMix makeMix (const LaneSounds& s, const std::array<uint32_t, kLanes>& versions, const std::array<uint32_t, kLanes>& serials);

#pragma clang diagnostic pop

} // namespace vf::vibe
