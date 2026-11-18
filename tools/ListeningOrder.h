// LISTEN-01: which sound plays as A in each pair of a blind listening pack (~/Music/VibeForge/Listening/<pack>). Tools
// and tests only: never part of the plug-in. Every blind A / B pack writer in tools/SQ.cpp takes its order from here.
//
// A3's listening note could not rule out an order effect (B picked every time a difference was heard), and a coin per pair
// can put today's sound on the same letter in most pairs (A3's pack: "finished" was A in 5 of 8). So the order is balanced
// within each pack: today's sound is A in half of the pairs and B in the other half (an odd pack's extra pair goes to
// whichever letter the seed picks), and which pairs get which is shuffled by the seed. Always picking one letter then
// scores half, as chance does.
//
// Reproducible: the same seed gives the same pack on any machine. The shuffle is Fisher-Yates on std::mt19937's raw output
// (fixed by the standard); std::shuffle and the std distributions are implementation-defined, so they are not used.
// The default seed is the pack's name and the date it is written (a rewritten pack gets a new layout); VibeForgeSQ --seed N
// reproduces any pack, whose README names its seed. A pack already on disk is kept unless --replace-pack.
// The key file (.key.csv) keeps its format: "pair,A,B,..." with the sound each letter plays; scoring reads it as before.
#pragma once

#include <juce_core/juce_core.h>
#include <cstdint>
#include <optional>
#include <random>
#include <vector>

namespace vf::listening
{
    // Where a pack is written: ~/Music/VibeForge/Listening/<pack>, or <VF_LISTENING_DIR>/<pack> when that is set, so a
    // check run can write its packs elsewhere and leave the packs being listened to untouched (JUCE finds the home
    // folder with NSHomeDirectory, which ignores $HOME).
    inline juce::File packFolder (const juce::String& pack)
    {
        const auto dir = juce::SystemStats::getEnvironmentVariable ("VF_LISTENING_DIR", {});
        const auto root = dir.isNotEmpty() ? juce::File (dir)
                                           : juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Music/VibeForge/Listening");
        return root.getChildFile (pack);
    }

    // VibeForgeSQ --seed N / --replace-pack, read by every pack writer.
    struct PackOptions { std::optional<uint32_t> seed; bool replace = false; };
    inline PackOptions& options() { static PackOptions o; return o; }

    // The default seed: FNV-1a of the pack's name and the date it is written, so a pack rewritten on another day has a new
    // layout and one sitting's key does not teach the next (the same golden prompts recur). --seed N reproduces any pack:
    // its README names its seed.
    inline uint32_t seedFor (const juce::String& pack, const juce::String& isoDate)
    {
        uint32_t h = 2166136261u;
        const auto text = pack + " " + isoDate;     // kept alive while its bytes are read
        for (const char* c = text.toRawUTF8(); *c != 0; ++c)
            h = (h ^ (uint32_t) (unsigned char) *c) * 16777619u;
        return h;
    }
    inline uint32_t packSeed (const juce::String& pack)
    {
        return options().seed ? *options().seed : seedFor (pack, juce::Time::getCurrentTime().formatted ("%Y-%m-%d"));
    }

    // A folder that already holds a pack (a .key.csv or any .wav) is kept unless --replace-pack: answers taken from it are
    // scored against its own key, and the sitting page names its files.
    inline bool mayWrite (const juce::File& folder)
    {
        if (options().replace || ! folder.isDirectory()) return true;
        return ! folder.getChildFile (".key.csv").exists() && folder.findChildFiles (juce::File::findFiles, false, "*.wav").isEmpty();
    }
    inline juce::String keptMessage (const juce::File& folder)
    {
        return "pack kept: " + folder.getFullPathName() + " already holds a pack (answers taken from it refer to its files and key); "
               "--replace-pack replaces it, VF_LISTENING_DIR=<dir> writes elsewhere";
    }

    // todayIsA[i]: pair i + 1 plays today's sound (the one the change is measured against) as A, the other sound as B.
    inline std::vector<bool> todayIsA (int pairs, uint32_t seed)
    {
        std::vector<bool> order;
        if (pairs <= 0) return order;
        std::mt19937 rng (seed);
        const int half = pairs / 2;
        const bool extraIsA = pairs % 2 == 1 && (rng() & 1u) != 0;
        order.assign ((size_t) pairs, false);
        for (int i = 0; i < half + (extraIsA ? 1 : 0); ++i) order[(size_t) i] = true;
        for (int i = pairs - 1; i > 0; --i)
        {
            const auto j = (size_t) (rng() % (uint32_t) (i + 1));   // modulo bias < 40 / 2^32 for packs this size
            const bool tmp = order[(size_t) i];
            order[(size_t) i] = order[j];
            order[j] = tmp;
        }
        return order;
    }

    // A pack some of whose pairs are not scored (B3: a pair whose two sounds are identical is marked Same): balanced over
    // the scored pairs only; an unscored pair plays today's sound as A.
    inline std::vector<bool> todayIsAScored (const std::vector<bool>& unscored, uint32_t seed)
    {
        int scored = 0;
        for (const bool u : unscored) scored += u ? 0 : 1;
        const auto order = todayIsA (scored, seed);
        std::vector<bool> all;
        size_t next = 0;
        for (const bool u : unscored) all.push_back (u ? true : (bool) order[next++]);
        return all;
    }
    inline std::vector<bool> scoredOnly (const std::vector<bool>& order, const std::vector<bool>& unscored)
    {
        std::vector<bool> kept;
        for (size_t i = 0; i < order.size() && i < unscored.size(); ++i)
            if (! unscored[i]) kept.push_back (order[i]);
        return kept;
    }

    // The sentence every pack's README carries: the order is randomized and balanced, with the real counts and the seed.
    inline juce::String orderNote (const std::vector<bool>& todayIsA, uint32_t seed, const juce::String& todayName)
    {
        int asA = 0;
        for (const bool a : todayIsA) asA += a ? 1 : 0;
        const int total = (int) todayIsA.size();
        return "The A / B order is randomized and balanced (LISTEN-01): \"" + todayName + "\" is A in " + juce::String (asA)
             + " of the " + juce::String (total) + " pairs and B in the other " + juce::String (total - asA)
             + ", shuffled (seed " + juce::String ((juce::int64) seed) + "), so always picking the same letter scores no "
               "better than chance. Pick by ear, not by letter.\n";
    }
}
