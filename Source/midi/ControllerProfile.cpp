#include "ControllerProfile.h"
#include <algorithm>

namespace vf::controller
{

int keysOf (Profile p) noexcept
{
    switch (p)
    {
        case Profile::Keys25: return 25;
        case Profile::Keys37: return 37;
        case Profile::Keys49: return 49;
        case Profile::Keys61: return 61;
        case Profile::Keys88: return 88;
        case Profile::Unknown: break;
    }
    return 0;
}

juce::String nameOf (Profile p)
{
    return p == Profile::Unknown ? juce::String ("unknown keyboard") : juce::String (keysOf (p)) + " keys";
}

Profile fromDeviceName (const juce::String& name)
{
    const auto n = name.toLowerCase();
    bool known = false;
    for (const char* family : { "mpk", "launchkey", "microkey", "keystep", "minilab", "komplete kontrol", "kontrol" })
        known = known || n.contains (family);
    if (! known)
        return Profile::Unknown;

    // A key count in the name wins ("Launchkey 25", "KeyStep 37", "Komplete Kontrol A25 / M32 / S61", "microKEY-37").
    for (int i = 0; i < n.length(); ++i)
    {
        if (! juce::CharacterFunctions::isDigit (n[i]) || (i > 0 && juce::CharacterFunctions::isDigit (n[i - 1])))
            continue;
        int count = n.substring (i).getIntValue();
        if (count > 200 && count < 300)
            count -= 200;                                 // MPK225 / 249 / 261
        switch (count)
        {
            case 25: return Profile::Keys25;
            case 32: case 37: return Profile::Keys37;
            case 49: return Profile::Keys49;
            case 61: return Profile::Keys61;
            case 73: case 76: case 88: return Profile::Keys88;
            default: break;
        }
    }
    // Otherwise the family: 37-key compact boards, then the 25-key ones, then the larger lines.
    for (const char* mid : { "mpk mini plus", "keystep pro" })
        if (n.contains (mid))
            return Profile::Keys37;
    for (const char* compact : { "mpk mini", "launchkey mini", "microkey", "keystep", "minilab" })
        if (n.contains (compact))
            return Profile::Keys25;
    for (const char* larger : { "launchkey", "komplete kontrol", "kontrol" })
        if (n.contains (larger))
            return Profile::Keys49;
    return Profile::Unknown;
}

Profile fromSpan (int lowest, int highest) noexcept
{
    if (lowest < 0 || highest < lowest)
        return Profile::Unknown;
    const int span = highest - lowest;                    // 25 keys cover two octaves (24 semitones), ...
    return span <= 24 ? Profile::Keys25 : span <= 36 ? Profile::Keys37 : span <= 48 ? Profile::Keys49
         : span <= 60 ? Profile::Keys61 : Profile::Keys88;
}

Profile wider (Profile a, Profile b) noexcept
{
    return keysOf (b) > keysOf (a) ? b : a;
}

Profile effective (int overrideChoice, Profile detected, Profile played) noexcept
{
    static constexpr Profile chosen[6] { Profile::Unknown, Profile::Keys25, Profile::Keys37, Profile::Keys49, Profile::Keys61, Profile::Keys88 };
    if (overrideChoice >= 1 && overrideChoice <= 5)
        return chosen[overrideChoice];
    // The played span widens a detected keyboard. With no device recognised it only ever widens to the wide range (49
    // keys and up): a few octaves played say nothing about how small the keyboard is.
    if (detected == Profile::Unknown)
        return keysOf (played) >= 49 ? played : Profile::Unknown;
    return keysOf (played) > keysOf (detected) ? played : detected;
}

theory::SplitRange voicingRange (Profile p) noexcept
{
    switch (p)
    {
        case Profile::Keys25: return { 48, 72 };
        case Profile::Keys37: return { 48, 76 };
        case Profile::Keys49: case Profile::Keys61: case Profile::Keys88: return { 24, 84 };
        case Profile::Unknown: break;
    }
    return { 0, 127 };
}

int foldInto (int* notes, int count, theory::SplitRange range) noexcept
{
    const int lo = std::clamp (range.lo, 0, 127), hi = std::clamp (std::max (range.hi, range.lo), 0, 127);
    int kept = 0;
    for (int i = 0; i < count; ++i)
    {
        int n = notes[i];
        while (n < lo) n += 12;
        while (n > hi && n - 12 >= 0) n -= 12;
        if (n < lo) n += 12;                               // a range under an octave: just above its bottom
        n = std::clamp (n, 0, 127);
        bool duplicate = false;
        for (int j = 0; j < kept; ++j) duplicate = duplicate || notes[j] == n;
        if (! duplicate)
            notes[kept++] = n;
    }
    std::sort (notes, notes + kept);
    return kept;
}

} // namespace vf::controller
