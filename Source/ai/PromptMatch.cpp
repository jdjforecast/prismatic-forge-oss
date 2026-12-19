#include "PromptMatch.h"
#include "StyleCatalog.h"
#include "../render/Guards.h"
#include "../render/OfflineRenderer.h"
#include <cmath>
#include <cstring>
#include <mutex>

namespace vf::match
{

namespace
{
    double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }


    // What CLAP should hear for each sound type, in its own (English, everyday) words.
    const char* soundWords (Role r)
    {
        switch (r)
        {
            case Role::Bass:         return "synth bass";
            case Role::Sub808:       return "808 bass";
            case Role::Reese:        return "reese bass";
            case Role::AcidBass:     return "acid bass line";
            case Role::Hoover:       return "hoover synth";
            case Role::Growl:        return "growl bass";
            case Role::Rumble:       return "rumble bass";
            case Role::LogDrum:      return "log drum";
            case Role::OrganBass:    return "organ bass";
            case Role::Lead:         return "synth lead";
            case Role::SupersawLead: return "supersaw lead";
            case Role::Pad:          return "synth pad";
            case Role::Pluck:        return "synth pluck";
            case Role::Stab:         return "chord stab";
            case Role::Keys:         return "electric piano keys";
            case Role::Bell:         return "bell";
            case Role::Arp:          return "arpeggiated synth";
            case Role::Atmos:        return "ambient atmosphere";
            case Role::VocalChop:    return "vocal chop";
            case Role::Drone:        return "drone";
            case Role::Kick:         return "kick drum";
            case Role::Snare:        return "snare drum";
            case Role::Clap:         return "hand clap";
            case Role::HiHat:        return "hi-hat";
            case Role::Perc:         return "percussion";
            case Role::Count:        break;
        }
        return "synth";
    }

    std::vector<std::pair<int, float>> strongest (std::vector<std::pair<int, float>> v, size_t n)
    {
        std::stable_sort (v.begin(), v.end(), [] (auto& a, auto& b) { return a.second > b.second; });
        if (v.size() > n) v.resize (n);
        return v;
    }

}

juce::String describe (const SoundIntent& in)
{
    juce::StringArray words;
    auto add = [&words] (const juce::String& phrase)
    {
        for (const auto& w : juce::StringArray::fromTokens (phrase.toLowerCase(), " ", ""))
            if (w.isNotEmpty() && ! words.contains (w))
                words.add (w);
    };

    // The strongest specified dimensions (as SoundIntent::summary), then the flags, moods, style and genre.
    std::vector<std::pair<float, int>> strength;
    for (int d = 0; d < kNumDims; ++d)
        if (in.dimWeight[(size_t) d] > 0.2f)
            strength.push_back ({ std::abs (in.dim[(size_t) d] - 0.5f) * in.dimWeight[(size_t) d], d });
    std::stable_sort (strength.begin(), strength.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < std::min<size_t> (3, strength.size()); ++i)
        if (strength[i].first >= 0.05f)
        {
            const auto adj = dimAdjectives ((Dim) strength[i].second);
            add (in.dim[(size_t) strength[i].second] >= 0.5f ? adj.second : adj.first);
        }
    if (in.flag[(size_t) Flag::AcidResonance] > 0.5f) add ("squelchy acid");
    if (in.flag[(size_t) Flag::Glide] > 0.5f) add ("gliding");
    if (in.flag[(size_t) Flag::Vocal] > 0.5f) add ("vocal");

    const auto& cat = StyleCatalog::get();
    for (const auto& [m, w] : strongest (in.moods, 2))
        if (m >= 0 && m < (int) cat.moods().size())
            add (cat.moods()[(size_t) m].display);
    // A style's name (D1: style names, never an artist's).
    for (const auto& [r, w] : strongest (in.references, 1))
        if (r >= 0 && r < (int) cat.references().size())
            add (cat.references()[(size_t) r].display);
    if (in.hasGenreEvidence && in.topGenre() != Genre::Generic)
        add (genreInfo()[(size_t) in.topGenre()].display);
    add (soundWords (in.topRole()));
    if (in.flag[(size_t) Flag::PitchDrop] > 0.5f) add ("with a pitch drop");
    return words.joinIntoString (" ");
}

PromptText textFor (const SoundIntent& in, const juce::String& typed)
{
    // CLAP handles negation badly (it hears "distorted" in "not too distorted"): a prompt that negates something is
    // judged by the description alone, which says it the other way round ("clean", "dry"), like a Spanish one.
    const auto words = juce::StringArray::fromTokens (typed.toLowerCase(), " ,.;:!?-", "");
    const bool negates = std::any_of (in.negated.begin(), in.negated.end(), [] (bool b) { return b; })
                      || std::any_of (words.begin(), words.end(), [] (const juce::String& w)
                                      { return w == "no" || w == "not" || w == "without" || w == "non" || w == "never"; })
                      || typed.containsIgnoreCase ("n't");
    // A listed artist name reaches CLAP as its style's name (ML-4, D1).
    PromptText t { describe (in), in.spanish || negates ? juce::String() : prompt::withoutArtists (typed).trim() };
    if (t.typed.equalsIgnoreCase (t.described))
        t.typed.clear();
    return t;
}

//==============================================================================
// Built without the model code (VF_WITH_ML=0): no CLAP, so there is never a judge and the generator's sounds stay as it
// makes them without one (the no-AI-pack path).
struct Judge::Pending {};

std::unique_ptr<Judge> Judge::make (const ParsedPrompt&, const juce::String&, float, const std::atomic<bool>*)
{
    return nullptr;
}

std::optional<std::array<float, 512>> Judge::textEmbedding (const SoundIntent&) { return std::nullopt; }
void Judge::embed (std::vector<GeneratedPatch*>&, bool) { juce::ignoreUnused (engine); }   // set by make() only
void Judge::score (std::vector<GeneratedPatch>&) {}
void Judge::finish (std::vector<GeneratedPatch>&) {}

Judge::Timing Judge::timing() const
{
    return costs;
}

double Judge::remaining() const
{
    return std::max (0.0, deadline - nowMs());
}

bool Judge::over() const
{
    return expired || (cancel != nullptr && cancel->load()) || nowMs() > deadline;
}

} // namespace vf::match
