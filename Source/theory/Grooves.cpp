#include "Grooves.h"
#include "../packs/Packs.h"
#include <VibeForgeData.h>
#include <algorithm>
#include <cmath>

namespace vf::vibe
{

namespace
{
    bool inRange (const juce::var& v, double lo, double hi, double& out)
    {
        if (! (v.isDouble() || v.isInt() || v.isInt64()))
            return false;
        out = (double) v;
        return std::isfinite (out) && out >= lo && out <= hi;
    }

    uint32_t mix (uint32_t x) noexcept
    {
        x ^= x >> 16; x *= 0x7feb352du;
        x ^= x >> 15; x *= 0x846ca68bu;
        x ^= x >> 16;
        return x;
    }
}

std::optional<GrooveFile> parseGroove (const juce::String& json, juce::String* error)
{
    auto fail = [error] (const juce::String& why) -> std::optional<GrooveFile>
    {
        if (error != nullptr) *error = why;
        return std::nullopt;
    };
    juce::var root;
    if (const auto result = juce::JSON::parse (json, root); result.failed())
        return fail ("not JSON: " + result.getErrorMessage());
    if (! root.isObject())
        return fail ("not a JSON object");
    if ((int) root["schemaVersion"] != 1)
        return fail ("schemaVersion must be 1");

    GrooveFile f;
    f.id = root["grooveId"].toString();
    f.name = root.hasProperty ("name") ? root["name"].toString() : f.id;
    if (f.id.length() < 3 || f.id.length() > 40 || ! f.id.containsOnly ("abcdefghijklmnopqrstuvwxyz0123456789_"))
        return fail ("grooveId must be 3-40 characters a-z, 0-9 or _");
    if (const auto ts = root["timeSignature"]; ! ts.isVoid() && ts.toString() != "4/4")
        return fail ("timeSignature must be 4/4");
    auto& g = f.groove;
    if (const auto sw = root["swingPercent"]; ! sw.isVoid())
    {
        double s = 0.0;
        if (! inRange (sw, 50.0, 75.0, s))
            return fail ("swingPercent must be 50..75");
        g.swing = (float) ((s - 50.0) / 25.0);
    }
    const auto* steps = root["steps"].getArray();
    if (steps == nullptr)
        return fail ("steps is missing");
    if (steps->size() > kGrooveSteps)
        return fail ("more than 64 steps");
    int last = -1;
    for (const auto& st : *steps)
    {
        double index = 0, velocity = 0, offset = 0, probability = 1;
        if (! inRange (st["index"], 0, kGrooveSteps - 1, index) || std::abs (index - std::floor (index)) > 1.0e-9)
            return fail ("a step's index must be a whole number 0..63");
        if (! inRange (st["velocity"], 0, 1, velocity))
            return fail ("step " + juce::String ((int) index) + ": velocity must be 0..1");
        if (! st["microTimingMs"].isVoid() && ! inRange (st["microTimingMs"], -25, 25, offset))
            return fail ("step " + juce::String ((int) index) + ": microTimingMs must be -25..25");
        if (! st["probability"].isVoid() && ! inRange (st["probability"], 0, 1, probability))
            return fail ("step " + juce::String ((int) index) + ": probability must be 0..1");
        const auto i = (size_t) index;
        g.velocity[i] = (float) velocity;
        g.offsetMs[i] = (float) offset;
        g.probability[i] = (float) probability;
        last = std::max (last, (int) index);
    }
    g.length = last < 0 ? 16 : 16 * (last / 16 + 1);        // whole bars of 16ths
    return f;
}

juce::String grooveToJson (const GrooveFile& file)
{
    const auto& g = file.groove;
    auto* root = new juce::DynamicObject();
    const juce::var keep (root);
    root->setProperty ("schemaVersion", 1);
    root->setProperty ("grooveId", file.id);
    root->setProperty ("name", file.name);
    root->setProperty ("timeSignature", "4/4");
    if (g.swing >= 0.0f)
        root->setProperty ("swingPercent", std::round ((50.0 + 25.0 * juce::jlimit (0.0, 1.0, (double) g.swing)) * 100.0) / 100.0);
    juce::Array<juce::var> steps;
    for (int i = 0; i < juce::jlimit (16, kGrooveSteps, g.length); ++i)
    {
        auto* st = new juce::DynamicObject();
        st->setProperty ("index", i);
        st->setProperty ("velocity", std::round (juce::jlimit (0.0, 1.0, (double) g.velocity[(size_t) i]) * 1000.0) / 1000.0);
        st->setProperty ("microTimingMs", std::round (juce::jlimit (-25.0, 25.0, (double) g.offsetMs[(size_t) i]) * 100.0) / 100.0);
        st->setProperty ("probability", std::round (juce::jlimit (0.0, 1.0, (double) g.probability[(size_t) i]) * 1000.0) / 1000.0);
        steps.add (juce::var (st));
    }
    root->setProperty ("steps", steps);
    return juce::JSON::toString (keep, true);
}

const std::vector<GrooveFile>& builtInGrooves()
{
    static const std::vector<GrooveFile> grooves = []
    {
        std::vector<std::pair<juce::String, juce::String>> files;
        for (int i = 0; i < VibeForgeData::namedResourceListSize; ++i)
        {
            const juce::String file (VibeForgeData::getNamedResourceOriginalFilename (VibeForgeData::namedResourceList[i]));
            if (! file.startsWith ("groove_") || ! file.endsWith (".json"))
                continue;
            int size = 0;
            if (const auto* data = VibeForgeData::getNamedResource (VibeForgeData::namedResourceList[i], size))
                files.push_back ({ file, juce::String::fromUTF8 (data, size) });
        }
        std::sort (files.begin(), files.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<GrooveFile> out;
        for (const auto& [file, json] : files)
            if (auto g = parseGroove (json))
                out.push_back (std::move (*g));
            else
                jassertfalse;                            // a built-in groove must load: tests list the reason
        return out;
    }();
    return grooves;
}

int findBuiltInGroove (const juce::String& id)
{
    const auto& all = builtInGrooves();
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == id)
            return (int) i;
    return -1;
}

const std::vector<GrooveFile>& grooves()
{
    return packs::current().grooves;
}

int findGroove (const juce::String& id)
{
    const auto& all = grooves();
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == id)
            return (int) i;
    return -1;
}

GrooveStep grooveAt (const Groove& groove, double stepTime, double stepBeats, double bpm) noexcept
{
    GrooveStep s;
    if (! groove.active() || ! std::isfinite (stepTime))
        return s;
    const auto sixteenth = (int64_t) std::floor (stepTime * 4.0 + 0.5);
    const auto i = (size_t) (((sixteenth % groove.length) + groove.length) % groove.length);
    s.velocity = groove.velocity[i];
    s.probability = groove.probability[i];
    const double limit = 0.45 * stepBeats;                 // steps never change places
    s.offsetBeats = juce::jlimit (-limit, limit, (double) groove.offsetMs[i] * 0.001 * bpm / 60.0);
    return s;
}

namespace
{
    // -1 .. 1, deterministic per (step, lane, seed, salt).
    float signedNoise (int64_t step, uint32_t lane, uint32_t seed, uint32_t salt) noexcept
    {
        const auto h = mix ((uint32_t) step * 0x9e3779b9u ^ mix (lane * 0x85ebca6bu + seed * 0xc2b2ae35u + salt));
        return (float) (h & 0xffffff) / 8388607.5f - 1.0f;
    }
}

double feelOffsetBeats (const Feel& feel, int64_t step, uint32_t lane, uint32_t seed, double bpm) noexcept
{
    const double ms = (double) feel.shiftMs + 12.0 * (double) feel.timingJitter * (double) signedNoise (step, lane, seed, 0x165667b1u);
    return ms * 0.001 * bpm / 60.0;
}

float feelVelocity (const Feel& feel, int64_t step, uint32_t lane, uint32_t seed) noexcept
{
    return 1.0f + 0.3f * feel.velocityJitter * signedNoise (step, lane, seed, 0x27d4eb2fu);
}

double stepOffsetBeats (const Groove& groove, const Feel& feel, int64_t step, double stepBeats, uint32_t lane, uint32_t seed,
                        double bpm) noexcept
{
    const double limit = 0.45 * stepBeats;
    const double offset = grooveAt (groove, (double) step * stepBeats, stepBeats, bpm).offsetBeats
                        + (feel.active() ? feelOffsetBeats (feel, step, lane, seed, bpm) : 0.0);
    return juce::jlimit (-limit, limit, offset);
}

bool groovePlays (float probability, int64_t step, uint32_t lane, uint32_t seed) noexcept
{
    if (probability >= 1.0f) return true;
    if (probability <= 0.0f) return false;
    const auto h = mix ((uint32_t) step * 0x9e3779b9u ^ mix (lane * 0x85ebca6bu + seed * 0xc2b2ae35u + 0x27d4eb2fu));
    return (float) (h & 0xffffff) / 16777215.0f < probability;
}

} // namespace vf::vibe
