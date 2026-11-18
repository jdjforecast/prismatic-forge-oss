// The base-patch pool of VibeForgeDataset (C2 / C3) and the role label every --recipe patch row carries (ML-1). Tools
// and tests only: never part of the plug-in.
//
// A pool entry's role is what its source already knows about the sound: the role a factory sound was generated for
// (GeneratedPatch::role, from the parsed prompt), or an imported preset's category code in its preview's name ("BS Example
// Bass" -> Bass, libraryimport::classify). Anything else is unknown, never a guess: an import whose preview has no code
// (its stored role is then the matcher's guess, SoundMatcher.cpp) or whose code names no role ("SY" Synth: the
// importer's Stab is only the matcher's hint), and every entry of a pool file made before ML-1. Imported arps and
// sequences (AR / SQ) are phrases whose timbre varies: their class is Arp's (pluck), not a measured one.
//
// Role classes (C3), from the generator's roles (SoundIntent.h):
//   bass   Bass, 808, Reese, Acid, Growl, Rumble, Log Drum, Organ Bass (the generator's bass roles, PatchGenerator.cpp)
//   lead   Lead, Supersaw, Hoover, Vocal
//   pad    Pad, Drone
//   pluck  Pluck, Stab, Arp (short decaying notes)
//   keys   Keys, Bell
//   fx     Atmos (textures, risers, noise)
//   drum   Kick, Snare, Clap, Hi-hat, Perc
//   unknown
#pragma once

#include "../Source/ai/PatchGenerator.h"
#include "../Source/ai/PromptParser.h"
#include "../Source/presets/LibraryImport.h"
#include "../Source/presets/PresetManager.h"
#include "../Source/render/Guards.h"
#include "../Source/params/ParamTable.h"
#include <array>
#include <cstring>
#include <vector>

namespace vf::dataset
{
    constexpr int kNumRoleClasses = 8;
    inline const std::array<const char*, kNumRoleClasses>& roleClasses()
    {
        static const std::array<const char*, kNumRoleClasses> c { "bass", "lead", "pad", "pluck", "keys", "fx", "drum", "unknown" };
        return c;
    }
    constexpr int kUnknownRoleClass = kNumRoleClasses - 1;

    // A Role index (-1 = unknown) -> its class in roleClasses().
    inline int roleClassOf (int role)
    {
        if (role < 0 || role >= kNumRoles) return kUnknownRoleClass;
        switch ((Role) role)
        {
            case Role::Bass: case Role::Sub808: case Role::Reese: case Role::AcidBass: case Role::Growl:
            case Role::Rumble: case Role::LogDrum: case Role::OrganBass:                                return 0;
            case Role::Lead: case Role::SupersawLead: case Role::Hoover: case Role::VocalChop:          return 1;
            case Role::Pad: case Role::Drone:                                                           return 2;
            case Role::Pluck: case Role::Stab: case Role::Arp:                                          return 3;
            case Role::Keys: case Role::Bell:                                                           return 4;
            case Role::Atmos:                                                                           return 5;
            case Role::Kick: case Role::Snare: case Role::Clap: case Role::HiHat: case Role::Perc:      return 6;
            case Role::Count: break;
        }
        return kUnknownRoleClass;
    }

    // A row's last two labels: the role class, then the generator role (kNumRoles = unknown).
    inline void appendRoleLabels (std::vector<float>& labels, int role)
    {
        labels.push_back ((float) roleClassOf (role));
        labels.push_back ((float) (role >= 0 && role < kNumRoles ? role : kNumRoles));
    }

    struct PoolEntry
    {
        Patch patch;
        int role = -1;      // Role index, -1 = unknown
    };

    // One factory prompt's sounds after their guards, each with the role it was generated for.
    inline std::vector<PoolEntry> factoryEntries (const juce::String& prompt, uint32_t seed)
    {
        GenerateOptions options;
        options.seed = seed;
        std::vector<PoolEntry> out;
        for (auto& g : generator::generate (prompt::parse (prompt, false), options))
        {
            guards::run (g, 0);
            out.push_back ({ g.patch, (int) g.role });
        }
        return out;
    }

    // An imported preset's role: the category code of the preview it was analysed from, else -1 (also for Synth).
    inline int importedRole (const PresetData& d)
    {
        const auto preview = d.info.source.fromFirstOccurrenceOf ("audio preview of \"", false, false)
                                          .upToLastOccurrenceOf ("\"", false, false);
        if (preview.isEmpty()) return -1;
        libraryimport::Item item;
        libraryimport::classify (preview, item);
        return item.category == "Synth" ? -1 : item.roleHint;
    }

    // File: int32 count, int32 params, count x params float32; then "ROLE" and count int32 roles (-1 = unknown). Readers
    // from before ML-1 read the patches and ignore the rest; a file without the role block loads with every role unknown.
    constexpr char kRoleTag[4] = { 'R', 'O', 'L', 'E' };

    inline bool savePool (const juce::File& file, const std::vector<PoolEntry>& pool)
    {
        juce::MemoryOutputStream out;
        out.writeInt ((int) pool.size());
        out.writeInt (kNumParams);
        for (const auto& e : pool) out.write (e.patch.v.data(), sizeof (float) * (size_t) kNumParams);
        out.write (kRoleTag, sizeof (kRoleTag));
        for (const auto& e : pool) out.writeInt (e.role);
        return file.replaceWithData (out.getData(), out.getDataSize());
    }

    inline std::vector<PoolEntry> loadPool (const juce::File& file)
    {
        std::vector<PoolEntry> pool;
        juce::MemoryBlock data;
        if (! file.loadFileAsData (data) || data.getSize() < 8) return pool;
        const auto* ints = static_cast<const int32_t*> (data.getData());
        const int count = ints[0], params = ints[1];
        const size_t patchBytes = 8 + (size_t) count * (size_t) params * 4;
        if (count < 0 || params != kNumParams || data.getSize() < patchBytes) return pool;
        const auto* v = reinterpret_cast<const float*> (ints + 2);
        const auto* tail = static_cast<const char*> (data.getData()) + patchBytes;
        const bool hasRoles = data.getSize() >= patchBytes + sizeof (kRoleTag) + (size_t) count * 4
                           && std::memcmp (tail, kRoleTag, sizeof (kRoleTag)) == 0;
        for (int i = 0; i < count; ++i)
        {
            PoolEntry e;
            e.patch = Patch::defaults();
            std::copy_n (v + (size_t) i * (size_t) params, params, e.patch.v.begin());
            if (hasRoles)
                std::memcpy (&e.role, tail + sizeof (kRoleTag) + (size_t) i * 4, 4);
            pool.push_back (e);
        }
        return pool;
    }
}
