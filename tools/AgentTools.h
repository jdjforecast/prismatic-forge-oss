// LLM-01 (docs/superpowers/specs/2026-11-04-local-llm-builder-program.md §3): the command-line modes behind the local LLM
// agent's tools (tools/ml/forge_agent). Each is a thin wrapper around the plug-in's own code - the generator and its
// guards, the offline renderer, the prompt parser, MiniNotation, Source/theory - so the agent proposes and our code
// judges (D21). Tools only: nothing here is built into the plug-in, and the plug-in never calls the agent (D20).
//
//   --render <request.json> --out <file.wav>     a patch (a generated sound, a preset or a full patch) with the agent's
//                                                edits, loudness-matched as the plug-in does it, through the spectral guards
//                                                and the reference clip; rejects silent, clipped and non-finite patches
//   --measure <file.wav> [--clip reference|phrase] [--role bass]   features of a render (the A1 metrics plus sub / low-mid)
//   --parse <prompts.jsonl>                      the prompt parser on each {"text"} line
//   --compile-pattern <lines.jsonl>              MiniNotation (grammar 2 unless "grammar" says) on each {"text"} line
//   --check-theory <requests.jsonl>              key, roman-numeral progression, voice leading and notes on each line
//
// Every mode writes one JSON line per answer on stdout. Dev tool code: allocates freely.
#pragma once

#include "DatasetPool.h"
#include "ProMetrics.h"
#include "../Source/theory/MiniNotation.h"
#include "../Source/theory/Theory.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>

namespace vf::agent
{
    constexpr double kSampleRate = 48000.0;
    // A render peaking above this is clipped: inside the output's soft clip (from -0.92 dBFS) and above the plug-in's own
    // -1 dBFS ceiling (guards::kPeakMaxDb) by half a dB.
    constexpr float kClippedPeakDb = -0.5f;
    // A render quieter than this (integrated, gated) is silent, whatever the guard render says.
    constexpr float kSilentLufs = -70.0f;

    inline juce::var num (double v) { return std::isfinite (v) ? juce::var (v) : juce::var(); }

    inline void emit (const juce::var& v)
    {
        const auto out = juce::JSON::toString (v, true) + "\n";
        std::fwrite (out.toRawUTF8(), 1, out.getNumBytesAsUTF8(), stdout);
        std::fflush (stdout);
    }

    inline juce::var error (const juce::String& message)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("ok", false);
        o->setProperty ("error", message);
        return juce::var (o);
    }

    inline juce::Array<juce::var> jsonLines (const juce::File& file)
    {
        juce::StringArray lines;
        file.readLines (lines);
        juce::Array<juce::var> out;
        for (const auto& line : lines)
            if (line.trim().isNotEmpty())
                out.add (juce::JSON::parse (line));
        return out;
    }

    inline juce::File vfHome() { return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Music/VibeForge"); }

    //==========================================================================
    // The A1 reference clip (~/Music/VibeForge/References/reference_clip.mid), as tools/SQ.cpp's pro rows play it.
    struct ReferenceClip { pro::Clip clip; RenderSpec spec; bool ok = false; };

    inline ReferenceClip referenceClip()
    {
        ReferenceClip r;
        juce::MidiFile midi;
        juce::FileInputStream in (vfHome().getChildFile ("References/reference_clip.mid"));
        if (! in.openedOk() || ! midi.readFrom (in) || midi.getNumTracks() == 0)
            return r;
        midi.convertTimestampTicksToSeconds();
        std::vector<pro::Note> notes;
        for (int t = 0; t < midi.getNumTracks(); ++t)
        {
            const auto* track = midi.getTrack (t);
            for (int e = 0; e < track->getNumEvents(); ++e)
                if (const auto* ev = track->getEventPointer (e); ev->message.isNoteOn() && ev->noteOffObject != nullptr)
                    notes.push_back ({ ev->message.getTimeStamp(), ev->noteOffObject->message.getTimeStamp() - ev->message.getTimeStamp(),
                                       ev->message.getNoteNumber(), ev->message.getFloatVelocity() });
        }
        r.clip = pro::clipFrom (notes, 28.0);
        r.spec.sampleRate = kSampleRate;
        r.spec.seconds = r.clip.seconds;
        r.spec.bpm = 120.0;
        for (const auto& n : notes) r.spec.notes.push_back ({ n.start, n.length, n.note, n.velocity });
        r.ok = ! notes.empty();
        return r;
    }

    //==========================================================================
    // Measures shared by --render and --measure.
    struct Audio { bool finite = true; float peakDb = -100.0f, lufs = -100.0f; };

    inline Audio inspect (const juce::AudioBuffer<float>& b, double sr)
    {
        Audio a;
        float peak = 0.0f;
        for (int c = 0; c < b.getNumChannels(); ++c)
        {
            const float* x = b.getReadPointer (c);
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                if (! std::isfinite (x[i])) { a.finite = false; continue; }
                peak = std::max (peak, std::abs (x[i]));
            }
        }
        a.peakDb = juce::Decibels::gainToDecibels (peak, -100.0f);
        a.lufs = a.finite ? pro::integratedLufs (b, sr) : -100.0f;
        return a;
    }

    // Sub (30-80 Hz) and low-mid (80-250 Hz) energy against the full band (20 Hz-20 kHz), and the spectral centroid, over
    // the frames of [from, to) that carry sound (pro::midSide; 2.9 Hz bins, so the sub band has 17 of them).
    struct Balance { double subDb = -100.0, lowMidDb = -100.0, centroidHz = 0.0; };

    inline Balance balance (const juce::AudioBuffer<float>& b, double sr, double from, double to)
    {
        constexpr int order = 14;
        const auto ms = pro::midSide (b, sr, from, to, order);
        Balance out;
        const double all = pro::bandSum (ms.all, sr, order, 20.0, 20000.0);
        if (all <= 1.0e-20) return out;
        out.subDb = pro::db (pro::bandSum (ms.all, sr, order, 30.0, 80.0) / all);
        out.lowMidDb = pro::db (pro::bandSum (ms.all, sr, order, 80.0, 250.0) / all);
        const double binHz = sr / (double) (1 << order);
        double num0 = 0.0, den = 0.0;
        for (size_t i = (size_t) (20.0 / binHz); i < ms.all.size() && (double) i * binHz <= 20000.0; ++i)
        {
            num0 += ms.all[i] * (double) i * binHz;
            den += ms.all[i];
        }
        out.centroidHz = den > 0.0 ? num0 / den : 0.0;
        return out;
    }

    // The features of a loudness-matched buffer, as the agent's measure tool returns them.
    inline juce::var features (juce::AudioBuffer<float> b, double sr, const ReferenceClip* ref, const juce::String& role)
    {
        auto* o = new juce::DynamicObject();
        const auto a = inspect (b, sr);
        o->setProperty ("ok", a.finite);
        o->setProperty ("finite", a.finite);
        o->setProperty ("lufs", num (a.lufs));
        o->setProperty ("peak_db", num (a.peakDb));
        if (! a.finite)
        {
            o->setProperty ("error", "non-finite samples (NaN / Inf)");
            return juce::var (o);
        }
        pro::matchLoudness (b, sr);       // every feature below is measured at -18 LUFS
        const double end = ref != nullptr ? ref->clip.activeEnd : (double) b.getNumSamples() / sr;
        const auto bal = balance (b, sr, 0.0, end);
        o->setProperty ("sub_db", num (bal.subDb));
        o->setProperty ("low_mid_db", num (bal.lowMidDb));
        o->setProperty ("centroid_hz", num (bal.centroidHz));
        pro::Clip clip;
        if (ref != nullptr) clip = ref->clip;
        else clip.activeEnd = clip.seconds = end;
        const auto v = pro::measure (b, sr, clip, role.isEmpty() ? juce::String ("bass") : role);
        const auto& info = pro::metricInfo();
        auto roleNote = [] (int k) { return k == pro::Flatness || k == pro::Partials || k >= pro::Variation; };
        for (int k = 0; k < pro::NumMetrics; ++k)
            if (std::isfinite (v[(size_t) k]) && ((ref != nullptr && role.isNotEmpty()) || ! roleNote (k)))
                o->setProperty (juce::String (info[(size_t) k].key) + (juce::String (info[(size_t) k].unit).isEmpty() ? "" : "_" + juce::String (info[(size_t) k].unit).replace ("/", "_").toLowerCase()),
                                v[(size_t) k]);
        return juce::var (o);
    }

    // False when the file could not be opened or written (the render is then refused, never reported as made).
    inline bool writeFloatWav (const juce::File& file, const juce::AudioBuffer<float>& audio, double sr)
    {
        file.deleteFile();
        auto fileStream = std::make_unique<juce::FileOutputStream> (file);
        if (! fileStream->openedOk()) return false;
        std::unique_ptr<juce::OutputStream> stream = std::move (fileStream);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (sr).withNumChannels (2).withBitsPerSample (32));
        if (writer == nullptr) return false;
        const bool written = writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
        writer.reset();                                  // flushes and closes the file
        return written && file.getSize() > 0;
    }

    inline juce::Array<juce::var> guardNames (uint32_t bits)
    {
        juce::Array<juce::var> out;
        for (int g = 0; g < guards::kNumGuards; ++g)
            if ((bits & guards::bit ((guards::Guard) g)) != 0)
                out.add (guards::name ((guards::Guard) g));
        return out;
    }

    inline int roleFromKey (const juce::String& key)
    {
        for (int r = 0; r < kNumRoles; ++r)
            if (key.equalsIgnoreCase (roleInfo()[(size_t) r].key)) return r;
        return -1;
    }

    //==========================================================================
    // --render. The request (JSON):
    //   "base":     {"prompt": text, "seed": n, "variant": 0..3}   the generator's sound (its guards run, as SQ's A1 rows)
    //             | {"preset": file.vfpreset, "role": key}          a saved preset
    //             | {"patch": {param id: value, ...}, "role": key}  the defaults with these values
    //   "set":      {param id: value}   real units (Hz, dB, 0..1; choices as their index, switches 0 / 1)
    //   "add":      {param id: delta}   added to the value
    //   "allow":    [param ids]         when given, an edit of any other parameter refuses the request
    //   "loudness": "match" (default: offline::matchLoudness then guards::limitPeak, as every generated sound gets) | "as_is"
    //   "seconds":  0 (default: the A1 reference clip, 28 s) | n (the role's phrase, n seconds)
    //   "test_inject": "nan" | "silence" | "clip"   self-test only: corrupts both renders after rendering
    // Edits are checked before anything renders: an unknown, refused or non-finite value refuses the request.
    inline int render (const juce::File& requestFile, const juce::File& out)
    {
        const auto request = juce::JSON::parse (requestFile);
        if (! request.isObject()) { emit (error ("unreadable request (not a JSON object; NaN is not JSON)")); return 1; }

        // The base sound.
        GeneratedPatch g;
        uint32_t baseFailing = 0;
        const auto base = request["base"];
        if (base.hasProperty ("prompt"))
        {
            GenerateOptions options;
            options.seed = (uint32_t) (juce::int64) base.getProperty ("seed", 1);
            auto made = generator::generate (prompt::parse (base["prompt"].toString(), false), options);
            const int variant = (int) base.getProperty ("variant", 0);
            if (variant < 0 || variant >= (int) made.size()) { emit (error ("no variant " + juce::String (variant))); return 1; }
            g = made[(size_t) variant];
            guards::run (g, 0);
            baseFailing = g.guardsFailing;
        }
        else if (base.hasProperty ("preset") || base.hasProperty ("patch"))
        {
            const int role = roleFromKey (base.getProperty ("role", "bass").toString());
            if (role < 0) { emit (error ("unknown role " + base["role"].toString())); return 1; }
            g.role = (Role) role;
            g.patch = Patch::defaults();
            if (base.hasProperty ("preset"))
            {
                const auto data = presets::load (juce::File::getCurrentWorkingDirectory().getChildFile (base["preset"].toString()));
                if (! data) { emit (error ("cannot load preset " + base["preset"].toString())); return 1; }
                g.patch = data->patch;
            }
            else if (auto* values = base["patch"].getDynamicObject())
                for (const auto& p : values->getProperties())
                    if (const int i = findParamIndex (p.name.toString()); i >= 0 && (p.value.isDouble() || p.value.isInt() || p.value.isBool()))
                        g.patch.v[(size_t) i] = spec ((P) i).clamp ((float) (double) p.value);
        }
        else { emit (error ("the request has no base (prompt, preset or patch)")); return 1; }

        // The edits.
        // "allow" given (even empty): only those parameters may change; left out: any parameter may.
        juce::StringArray allow, unknown, refused, notNumbers, clamped;
        const bool allowAll = request["allow"].getArray() == nullptr;
        if (auto* list = request["allow"].getArray())
            for (const auto& a : *list) allow.add (a.toString());
        Patch p = g.patch;
        auto* applied = new juce::DynamicObject();
        auto edit = [&] (const juce::var& map, bool relative)
        {
            if (auto* values = map.getDynamicObject())
                for (const auto& kv : values->getProperties())
                {
                    const auto id = kv.name.toString();
                    const int i = findParamIndex (id);
                    if (i < 0) { unknown.add (id); continue; }
                    if (! allowAll && ! allow.contains (id)) { refused.add (id); continue; }
                    const bool number = kv.value.isDouble() || kv.value.isInt() || kv.value.isInt64() || kv.value.isBool();
                    const double v = number ? (double) kv.value : std::numeric_limits<double>::quiet_NaN();
                    if (! std::isfinite (v)) { notNumbers.add (id); continue; }
                    const auto& s = spec ((P) i);
                    double target = relative ? (double) p.v[(size_t) i] + v : v;
                    target = std::clamp (target, -1.0e9, 1.0e9);     // in float range before the cast (s.clamp then limits it)
                    if (s.kind != Kind::Float) target = std::round (target);
                    const float real = s.clamp ((float) target);
                    if (std::abs ((double) real - target) > 1.0e-4 * std::max (1.0, std::abs (target))) clamped.add (id);
                    p.v[(size_t) i] = real;
                    applied->setProperty (id, real);
                }
        };
        edit (request["set"], false);
        edit (request["add"], true);
        juce::StringArray notMaps;                         // "set" / "add" given but not objects: refused, never ignored
        for (const char* key : { "set", "add" })
            if (const auto& m = request[key]; ! m.isVoid() && ! m.isUndefined() && m.getDynamicObject() == nullptr)
                notMaps.add (key);

        auto* o = new juce::DynamicObject();
        auto* edits = new juce::DynamicObject();
        edits->setProperty ("applied", juce::var (applied));
        edits->setProperty ("clamped", clamped);
        edits->setProperty ("unknown", unknown);
        edits->setProperty ("not_allowed", refused);
        edits->setProperty ("not_finite_numbers", notNumbers);
        o->setProperty ("edits", juce::var (edits));
        auto* values = new juce::DynamicObject();          // the allowed parameters after the edits, before loudness
        for (const auto& id : allow)
            if (const int i = findParamIndex (id); i >= 0) values->setProperty (id, p.v[(size_t) i]);
        o->setProperty ("values", juce::var (values));
        o->setProperty ("role", roleInfo()[(size_t) g.role].key);
        o->setProperty ("name", g.name);
        juce::StringArray rejected;
        if (! unknown.isEmpty()) rejected.add ("unknown parameter");
        if (! refused.isEmpty()) rejected.add ("parameter not allowed in this task");
        if (! notNumbers.isEmpty()) rejected.add ("non-finite or non-numeric value");
        if (! notMaps.isEmpty()) rejected.add ("\"" + notMaps.joinIntoString ("\", \"") + "\" must be an object of parameter id -> number");
        auto finishOutput = [&] (bool ok)
        {
            o->setProperty ("ok", ok);
            o->setProperty ("rejected", rejected);
            emit (juce::var (o));
            return ok ? 0 : 3;
        };
        if (! rejected.isEmpty())
            return finishOutput (false);

        // Loudness, as the plug-in does it for a generated sound.
        g.patch = p;
        if (request.getProperty ("loudness", "match").toString() == "match")
        {
            g.guardPeakDb = std::numeric_limits<float>::quiet_NaN();     // the base's guard peak no longer applies: render
            offline::matchLoudness (g.patch, g.role);
            guards::limitPeak (g);
        }
        o->setProperty ("patch_level_db", num (g.patch[P::PatchLevel]));

        const auto inject = request.getProperty ("test_inject", "").toString();
        auto corrupt = [&inject] (juce::AudioBuffer<float>& b)
        {
            if (inject == "nan") b.setSample (0, b.getNumSamples() / 2, std::numeric_limits<float>::quiet_NaN());
            else if (inject == "silence") b.clear();
            else if (inject == "clip") b.applyGain (8.0f);
        };
        if (inject.isNotEmpty()) o->setProperty ("test_inject", inject);

        // The spectral guards on the role's test phrase (no fixes: the edit is judged as made).
        const auto testSpec = guards::testSpec (g.role, kSampleRate);
        auto testAudio = offline::render (g.patch, testSpec);
        corrupt (testAudio);
        const auto m = guards::measure (testAudio, testSpec);
        const auto applicable = guards::applicable (g.role, g.intent, g.character);
        const auto failing = guards::failing (m, g.role, applicable);
        auto* gd = new juce::DynamicObject();
        gd->setProperty ("applicable", guardNames (applicable));
        gd->setProperty ("failing", guardNames (failing));
        gd->setProperty ("base_failing", guardNames (baseFailing & applicable));
        gd->setProperty ("new_failing", guardNames (failing & ~baseFailing));
        auto* gm = new juce::DynamicObject();
        gm->setProperty ("finite", m.finite);
        gm->setProperty ("note_rms_db", num (m.noteRmsDb));
        gm->setProperty ("peak_db", num (m.peakDb));
        gm->setProperty ("mud_db", num (m.mudDb));
        gm->setProperty ("side_low_db", num (m.sideLowDb));
        gm->setProperty ("centroid_hz", num (m.centroidHz));
        gm->setProperty ("attack_ms", num (1000.0 * std::pow (10.0, (double) m.logAttack)));
        gm->setProperty ("onset_ms", num (1000.0 * std::pow (10.0, (double) m.logOnset)));
        gm->setProperty ("decay_ms", num (1000.0 * std::pow (10.0, (double) m.logDecay)));
        gd->setProperty ("measures", juce::var (gm));
        o->setProperty ("guards", juce::var (gd));

        // The clip the features are measured on.
        const double seconds = (double) request.getProperty ("seconds", 0.0);
        RenderSpec spec;
        if (seconds > 0.0)
        {
            spec = offline::phraseFor (g.role, kSampleRate);
            spec.seconds = std::min (seconds, 30.0);
            o->setProperty ("clip", "phrase");
        }
        else
        {
            const auto ref = referenceClip();
            if (! ref.ok) { rejected.add ("no reference clip (~/Music/VibeForge/References/reference_clip.mid)"); return finishOutput (false); }
            spec = ref.spec;
            o->setProperty ("clip", "reference");
        }
        auto audio = offline::render (g.patch, spec);
        corrupt (audio);
        const auto a = inspect (audio, kSampleRate);
        o->setProperty ("seconds", spec.seconds);
        o->setProperty ("peak_db", num (a.peakDb));
        o->setProperty ("lufs", num (a.lufs));
        if (! a.finite || ! m.finite) rejected.add ("non-finite audio (NaN / Inf)");
        if (a.finite && m.finite && ((failing & guards::bit (guards::Guard::Silence)) != 0 || a.lufs < kSilentLufs)) rejected.add ("silent");
        if (a.finite && a.peakDb > kClippedPeakDb) rejected.add ("clipped");
        if (! rejected.isEmpty())
            return finishOutput (false);

        pro::matchLoudness (audio, kSampleRate);       // the file the agent's other tools read is at -18 LUFS
        if (! writeFloatWav (out, audio, kSampleRate))
        {
            out.deleteFile();
            rejected.add ("the WAV could not be written");
            return finishOutput (false);
        }
        o->setProperty ("wav", out.getFullPathName());
        o->setProperty ("wav_lufs", pro::kTargetLufs);
        return finishOutput (true);
    }

    //==========================================================================
    // --measure
    inline int measure (const juce::File& wav, const juce::String& clipKind, const juce::String& role)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (wav));
        if (reader == nullptr) { emit (error ("cannot read " + wav.getFullPathName())); return 1; }
        juce::AudioBuffer<float> b (2, (int) reader->lengthInSamples);
        b.clear();
        reader->read (&b, 0, b.getNumSamples(), 0, true, reader->numChannels > 1);
        std::optional<ReferenceClip> ref;
        if (clipKind == "reference")
        {
            ref = referenceClip();
            if (! ref->ok) { emit (error ("no reference clip (~/Music/VibeForge/References/reference_clip.mid)")); return 1; }
        }
        auto v = features (b, reader->sampleRate, ref ? &*ref : nullptr, role);
        v.getDynamicObject()->setProperty ("clip", ref ? "reference" : "phrase");
        v.getDynamicObject()->setProperty ("seconds", (double) b.getNumSamples() / reader->sampleRate);
        emit (v);
        return (bool) v["ok"] ? 0 : 3;
    }

    //==========================================================================
    // --parse
    inline bool sameIntent (const SoundIntent& a, const SoundIntent& b)
    {
        auto close = [] (const auto& x, const auto& y)
        {
            for (size_t i = 0; i < x.size(); ++i) if (std::abs ((double) x[i] - (double) y[i]) > 1.0e-6) return false;
            return true;
        };
        return close (a.role, b.role) && close (a.genre, b.genre) && close (a.dim, b.dim) && close (a.dimWeight, b.dimWeight)
            && close (a.flag, b.flag) && a.negated == b.negated && a.moods == b.moods && a.references == b.references
            && a.wantsKit == b.wantsKit && a.waveShape == b.waveShape && a.kind == b.kind && a.tweakDim == b.tweakDim;
    }

    inline bool sameParse (const ParsedPrompt& a, const ParsedPrompt& b)
    {
        if (a.sounds.size() != b.sounds.size() || a.multi != b.multi || a.kit != b.kit || a.tweak != b.tweak
            || a.key != b.key || a.scale != b.scale || a.bpm != b.bpm)
            return false;
        for (size_t i = 0; i < a.sounds.size(); ++i)
            if (! sameIntent (a.sounds[i], b.sounds[i])) return false;
        return true;
    }

    inline juce::var intentJson (const SoundIntent& in)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("summary", in.summary());
        o->setProperty ("label", in.label);
        o->setProperty ("role", roleInfo()[(size_t) in.topRole()].key);
        o->setProperty ("role_confidence", in.roleConfidence);
        o->setProperty ("role_fallback", ! in.hasRoleEvidence);
        o->setProperty ("genre", genreInfo()[(size_t) in.topGenre()].key);
        o->setProperty ("genre_confidence", in.genreConfidence);
        o->setProperty ("genre_fallback", ! in.hasGenreEvidence);
        auto* dims = new juce::DynamicObject();
        for (int d = 0; d < kNumDims; ++d)
            if (in.dimWeight[(size_t) d] > 0.0f)
                dims->setProperty (dimInfo()[(size_t) d].key, num (std::round (in.dim[(size_t) d] * 100.0) / 100.0));
        o->setProperty ("dims", juce::var (dims));
        juce::Array<juce::var> flags;
        for (int f = 0; f < kNumFlags; ++f)
            if (in.flag[(size_t) f] >= 0.5f) flags.add (flagInfo()[(size_t) f].key);
        o->setProperty ("flags", flags);
        o->setProperty ("tweak", in.kind == SoundIntent::Kind::Tweak);
        o->setProperty ("spanish", in.spanish);
        return juce::var (o);
    }

    inline int parse (const juce::File& file)
    {
        if (! file.existsAsFile()) { emit (error ("no such file: " + file.getFullPathName())); return 1; }
        for (const auto& line : jsonLines (file))
        {
            if (! line.hasProperty ("text")) continue;
            const auto text = line["text"].toString();
            const bool current = (bool) line.getProperty ("current", false);
            const auto parsed = prompt::parse (text, current);
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", line["id"]);
            o->setProperty ("ok", true);
            juce::Array<juce::var> sounds;
            for (const auto& s : parsed.sounds) sounds.add (intentJson (s));
            o->setProperty ("sounds", sounds);
            o->setProperty ("multi", parsed.multi);
            o->setProperty ("kit", parsed.kit);
            o->setProperty ("tweak", parsed.tweak);
            o->setProperty ("key", parsed.key >= 0 ? juce::var (theory::noteName (parsed.key)) : juce::var());
            o->setProperty ("scale", parsed.scale >= 0 ? juce::var (theory::scaleInfo ((theory::Scale) parsed.scale).name) : juce::var());
            o->setProperty ("bpm", parsed.bpm);
            o->setProperty ("artist", prompt::findArtist (text));
            o->setProperty ("shown", prompt::withoutArtists (text));
            // Words the parse ignores: dropping one (a whitespace-separated word of the text) leaves prompt::parse's
            // result unchanged - every sound's intent, the key, scale, BPM and the multi / kit / tweak flags.
            auto words = juce::StringArray::fromTokens (text, " \t", "\"");
            words.removeEmptyStrings();
            juce::Array<juce::var> unused;
            for (int i = 0; i < words.size(); ++i)
            {
                auto rest = words;
                rest.remove (i);
                if (sameParse (parsed, prompt::parse (rest.joinIntoString (" "), current)))
                    unused.add (words[i]);
            }
            o->setProperty ("unused_words", unused);
            emit (juce::var (o));
        }
        return 0;
    }

    //==========================================================================
    // --compile-pattern
    inline int compilePattern (const juce::File& file)
    {
        if (! file.existsAsFile()) { emit (error ("no such file: " + file.getFullPathName())); return 1; }
        for (const auto& line : jsonLines (file))
        {
            if (! line.hasProperty ("text")) continue;
            const int grammar = (int) line.getProperty ("grammar", vibe::kLineGrammar);
            const auto r = vibe::compileLine (line["text"].toString(), grammar);
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", line["id"]);
            o->setProperty ("ok", r.ok);
            o->setProperty ("grammar", grammar);
            if (! r.ok)
            {
                o->setProperty ("error", r.error);
                o->setProperty ("column", r.column);
            }
            o->setProperty ("cycles", r.line.cycles);
            o->setProperty ("count", r.line.count);
            juce::Array<juce::var> hits;
            for (int i = 0; i < r.line.count; ++i)
            {
                const auto& h = r.line.hits[(size_t) i];
                auto* hit = new juce::DynamicObject();
                hit->setProperty ("beat", h.beat);
                hit->setProperty ("voice", (int) h.voice);
                hit->setProperty ("note", (int) h.note);
                hit->setProperty ("velocity", (int) h.velocity);
                hit->setProperty ("probability", h.probability);
                hits.add (juce::var (hit));
            }
            o->setProperty ("hits", hits);
            emit (juce::var (o));
        }
        return 0;
    }

    //==========================================================================
    // --check-theory. A line: {"key": "A minor", "progression": ["i", "VI", "III", "VII"], "voicing": "Triad",
    // "base_note": 60, "max_move": 7, "notes": [57, 60, ...]}. Numerals are matched against the names the plug-in writes
    // itself (theory::Chord::roman: the key's own chords on its degrees, then any major / minor / diminished chord named
    // against the major scale: bVII, #iv°); a trailing 7 asks for the seventh. Fails with reasons: no key, an unknown
    // numeral, a voice moving more than max_move semitones between neighbouring chords (theory::voice picks the closest
    // inversion, as the plug-in does), notes outside the key.
    inline int checkTheory (const juce::File& file)
    {
        if (! file.existsAsFile()) { emit (error ("no such file: " + file.getFullPathName())); return 1; }
        for (const auto& line : jsonLines (file))
        {
            if (! line.isObject()) continue;
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", line["id"]);
            juce::StringArray reasons;
            int key = 0;
            theory::Scale scale = theory::Scale::Major;
            const bool keyOk = theory::parseKey (line["key"].toString(), key, scale);
            if (! keyOk) reasons.add ("no key in \"" + line["key"].toString() + "\"");
            else
            {
                o->setProperty ("key", theory::noteName (key));
                o->setProperty ("scale", theory::scaleInfo (scale).name);
            }
            auto voicing = theory::Voicing::Triad;
            const auto voicingName = line.getProperty ("voicing", "Triad").toString();
            if (const int vi = choices::voicings().indexOf (voicingName, true); vi >= 0) voicing = (theory::Voicing) vi;
            else reasons.add ("unknown voicing \"" + voicingName + "\" (" + choices::voicings().joinIntoString (", ") + ")");
            const int baseNote = (int) line.getProperty ("base_note", 60);
            const int maxMove = (int) line.getProperty ("max_move", 7);

            juce::Array<juce::var> chords;
            int largest = 0;
            std::vector<int> previous;
            if (keyOk)
            {
                std::vector<theory::Chord> candidates;
                for (int d = 0; d < 7; ++d) candidates.push_back (theory::diatonicChord (key, scale, d));
                for (int r = 0; r < 12; ++r)
                    for (int q = 0; q < 3; ++q)
                        candidates.push_back (theory::makeChord (r, q > 0, q == 2));
                if (auto* list = line["progression"].getArray())
                    for (const auto& n : *list)
                    {
                        auto numeral = n.toString().trim();
                        bool seventh = false;
                        if (numeral.endsWith ("7")) { seventh = true; numeral = numeral.dropLastCharacters (1); }
                        for (const char* d : { "dim", "o" })
                            if (numeral.endsWith (d)) numeral = numeral.dropLastCharacters ((int) std::strlen (d)) + juce::String::fromUTF8 ("\xc2\xb0");
                        const theory::Chord* found = nullptr;
                        for (const auto& c : candidates)
                            if (c.roman (key, scale) == numeral) { found = &c; break; }
                        auto* cj = new juce::DynamicObject();
                        cj->setProperty ("numeral", n.toString());
                        if (found == nullptr)
                        {
                            reasons.add ("unknown numeral \"" + n.toString() + "\" in " + theory::noteName (key) + " " + theory::scaleInfo (scale).name);
                            chords.add (juce::var (cj));
                            continue;
                        }
                        const auto c = *found;
                        const auto v = seventh && voicing == theory::Voicing::Triad ? theory::Voicing::Seventh : voicing;
                        int out[8];
                        const int count = theory::voice (c, v, baseNote, previous.empty() ? nullptr : previous.data(), (int) previous.size(), out, 8);
                        std::vector<int> notes (out, out + count);
                        int move = 0;
                        if (! previous.empty())
                            for (int x : notes)
                            {
                                int nearest = 128;
                                for (int y : previous) nearest = std::min (nearest, std::abs (x - y));
                                move = std::max (move, nearest);
                            }
                        largest = std::max (largest, move);
                        if (move > maxMove)
                            reasons.add ("a voice moves " + juce::String (move) + " semitones into " + n.toString() + " (limit " + juce::String (maxMove) + ")");
                        bool diatonic = false;
                        for (int d = 0; d < 7; ++d) diatonic = diatonic || theory::diatonicChord (key, scale, d) == *found;
                        cj->setProperty ("name", c.nameIn (key, scale, seventh));
                        cj->setProperty ("diatonic", diatonic);
                        juce::Array<juce::var> nj;
                        for (int x : notes) nj.add (x);
                        cj->setProperty ("notes", nj);
                        cj->setProperty ("move", move);
                        chords.add (juce::var (cj));
                        previous = notes;
                    }
                juce::Array<juce::var> outside, notMidi;
                if (auto* notes = line["notes"].getArray())
                    for (const auto& x : *notes)
                    {
                        // MIDI note numbers only: anything else is reported, never cast (a string would read as 0).
                        const bool whole = x.isInt() || x.isInt64() || (x.isDouble() && std::isfinite ((double) x)
                                                                         && std::floor ((double) x) == (double) x);
                        const double n = whole ? (double) x : -1.0;
                        if (! whole || n < 0.0 || n > 127.0) { notMidi.add (x); continue; }
                        if (! theory::inScale ((int) n, key, scale)) outside.add (x);
                    }
                if (! notMidi.isEmpty()) reasons.add (juce::String (notMidi.size()) + " value(s) in notes are not MIDI note numbers (0-127)");
                if (! outside.isEmpty()) reasons.add (juce::String (outside.size()) + " note(s) outside the key");
                o->setProperty ("out_of_key", outside);
            }
            o->setProperty ("chords", chords);
            o->setProperty ("largest_move", largest);
            o->setProperty ("ok", reasons.isEmpty());
            o->setProperty ("reasons", reasons);
            emit (juce::var (o));
        }
        return 0;
    }
}
