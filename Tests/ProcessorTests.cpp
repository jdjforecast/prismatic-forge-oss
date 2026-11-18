// Tests that drive the real VibeForgeProcessor::processBlock.
#include <juce_audio_processors/juce_audio_processors.h>
#include "TestHelpers.h"
#include "SetFixtures.h"
#include "PluginProcessor.h"
#include <CoreFoundation/CoreFoundation.h>
#include "ai/Archetypes.h"
#include "core/Morph.h"
#include "presets/PresetManager.h"
#include "analysis/SampleIO.h"
#include "render/OfflineRenderer.h"
#include "theory/Theory.h"

using namespace vf;
using namespace vftest;

class ProcessorTests final : public juce::UnitTest
{
public:
    ProcessorTests() : juce::UnitTest ("Processor", "M1") {}

    static void setParam (VibeForgeProcessor& p, P param, float real)
    {
        p.getParam (param)->setValueNotifyingHost (spec (param).normalise (real));
    }

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;

        beginTest ("engine version: new instances use the newest (6, SEQ-3); a set saved before it existed loads as 1, one saved "
                   "with 2 stays 2");
        {
            expect (spec (P::EngineVersion).id == "engine_version");
            expectEquals (spec (P::EngineVersion).versionHint, 2);
            expect (spec (P::EngineVersion).scope == Scope::Session);
            expect (! spec (P::EngineVersion).automatable);
            auto engineOf = [] (VibeForgeProcessor& proc)
            {
                return juce::roundToInt (proc.getApvts().getRawParameterValue ("engine_version")->load());
            };
            auto freshOwner = std::make_unique<VibeForgeProcessor>(); auto& fresh = *freshOwner;
            expectEquals (engineOf (fresh), 6);

            // An older set: the same state without the parameter.
            juce::MemoryBlock state;
            fresh.getStateInformation (state);
            auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
            expect (xml != nullptr);
            if (xml != nullptr)
            {
                for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
                    if (e->getStringAttribute ("id") == "engine_version") { xml->removeChildElement (e, true); break; }
                juce::MemoryBlock older;
                juce::AudioProcessor::copyXmlToBinary (*xml, older);
                auto reopenedOwner = std::make_unique<VibeForgeProcessor>(); auto& reopened = *reopenedOwner;
                reopened.setStateInformation (older.getData(), (int) older.getSize());
                expectEquals (engineOf (reopened), 1);

                // Saved again, it stays 1; a set saved with 6 stays 6, one saved with 2 stays 2.
                juce::MemoryBlock again;
                reopened.getStateInformation (again);
                auto thirdOwner = std::make_unique<VibeForgeProcessor>(); auto& third = *thirdOwner;
                third.setStateInformation (again.getData(), (int) again.getSize());
                expectEquals (engineOf (third), 1);
                auto fourthOwner = std::make_unique<VibeForgeProcessor>(); auto& fourth = *fourthOwner;
                fourth.setStateInformation (state.getData(), (int) state.getSize());
                expectEquals (engineOf (fourth), 6);
                auto twoOwner = std::make_unique<VibeForgeProcessor>(); auto& two = *twoOwner;
                two.getParam (P::EngineVersion)->setValueNotifyingHost (spec (P::EngineVersion).normalise (2.0f));
                juce::MemoryBlock saved2;
                two.getStateInformation (saved2);
                auto reopened2Owner = std::make_unique<VibeForgeProcessor>(); auto& reopened2 = *reopened2Owner;
                reopened2.setStateInformation (saved2.getData(), (int) saved2.getSize());
                expectEquals (engineOf (reopened2), 2);
            }
        }

        beginTest ("new instances start with Fit chords and Squash auto gain on (DEF-01); sets saved by main with them off, older "
                   "sets and presets without them load off");
        {
            auto onOff = [] (VibeForgeProcessor& proc, P p) { return proc.getPatchFromParameters()[p] > 0.5f; };
            auto freshOwner = std::make_unique<VibeForgeProcessor>(); auto& fresh = *freshOwner;
            expect (onOff (fresh, P::ControllerZone), "a new instance: Fit chords on");
            expect (onOff (fresh, P::SqAutoGain), "a new instance: Squash auto gain on");
            // Declared defaults unchanged (param golden): what a set or preset without them loads.
            expect (spec (P::ControllerZone).def > 0.5f && spec (P::SqAutoGain).def < 0.5f);

            // Saved and reopened, a new instance's set keeps both on.
            juce::MemoryBlock state;
            fresh.getStateInformation (state);
            auto reopenedOwner = std::make_unique<VibeForgeProcessor>(); auto& reopened = *reopenedOwner;
            reopened.setStateInformation (state.getData(), (int) state.getSize());
            expect (onOff (reopened, P::ControllerZone) && onOff (reopened, P::SqAutoGain), "a new set reopened: both on");

            // A set saved by main before DEF-01 (b525e53) with both off loads with both off.
            juce::MemoryBlock saved;
            juce::String error;
            const auto fixture = juce::File (VIBEFORGE_FIXTURES_DIR).getChildFile ("defaults/main_b525e53_fit_off_auto_gain_off.state");
            expect (sets::loadState (fixture, saved, error), error);
            auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
            expect (xml != nullptr);
            int savedOff = 0;
            if (xml != nullptr)
                for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
                    if (e->getStringAttribute ("id") == "controller_zone" || e->getStringAttribute ("id") == "sq_auto_gain")
                        savedOff += e->getDoubleAttribute ("value", -1.0) == 0.0 ? 1 : 0;
            expectEquals (savedOff, 2, "the fixture saves both, off");
            auto oldOwner = std::make_unique<VibeForgeProcessor>(); auto& old = *oldOwner;
            old.setStateInformation (saved.getData(), (int) saved.getSize());
            expect (! onOff (old, P::ControllerZone), "main's set: Fit chords off, as saved");
            expect (! onOff (old, P::SqAutoGain), "main's set: Squash auto gain off, as saved");

            // A set saved before both existed (neither in the state) loads with both off.
            if (xml != nullptr)
            {
                for (int i = xml->getNumChildElements(); --i >= 0;)
                    if (auto* e = xml->getChildElement (i); e->hasTagName ("PARAM")
                            && (e->getStringAttribute ("id") == "controller_zone" || e->getStringAttribute ("id") == "sq_auto_gain"))
                        xml->removeChildElement (e, true);
                juce::MemoryBlock older;
                juce::AudioProcessor::copyXmlToBinary (*xml, older);
                auto olderOwner = std::make_unique<VibeForgeProcessor>(); auto& olderSet = *olderOwner;
                olderSet.setStateInformation (older.getData(), (int) older.getSize());
                expect (! onOff (olderSet, P::ControllerZone) && ! onOff (olderSet, P::SqAutoGain), "an older set: both off");
            }

            // A preset without auto gain (saved before SQ-07) applied to a new instance: off, as it was made.
            auto presetXml = juce::parseXML ("<VibeForgePreset name=\"Old\"><Params><P id=\"sq_on\" v=\"1\"/></Params></VibeForgePreset>");
            const auto preset = presetXml != nullptr ? presets::fromXml (*presetXml) : std::nullopt;
            expect (preset.has_value());
            if (preset.has_value())
            {
                fresh.prepareToPlay (48000.0, 512);
                fresh.applyPatch (preset->patch);
                juce::AudioBuffer<float> buffer (2, 512);
                juce::MidiBuffer midi;
                for (int b = 0; b < 40; ++b) { buffer.clear(); fresh.processBlock (buffer, midi); }
                const auto heard = fresh.soundAsHeard().patch;
                expect (heard[P::SqOn] > 0.5f && heard[P::SqAutoGain] < 0.5f, "an old preset: Squash on, auto gain off");
                fresh.releaseResources();
            }
        }

        beginTest ("engine version (SQ-06): a set on engine 1 stays there when a generated or preset patch is applied");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.prepareToPlay (48000.0, 512);
            proc.getParam (P::EngineVersion)->setValueNotifyingHost (spec (P::EngineVersion).normalise (1.0f));
            auto patch = Patch::defaults();                 // carries engine 2 (like every generated or preset patch)
            patch[P::FltCutoff] = 900.0f;
            proc.applyPatch (patch);
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            for (int b = 0; b < 40; ++b) { buffer.clear(); proc.processBlock (buffer, midi); }
            expectEquals (juce::roundToInt (proc.getApvts().getRawParameterValue ("engine_version")->load()), 1);
            const auto heard = proc.soundAsHeard().patch;   // host parameters follow on a UI timer; the sound is already there
            expect (std::abs (heard[P::FltCutoff] - 900.0f) < 1.0f, "the patch was applied: cutoff " + juce::String (heard[P::FltCutoff]));
            expectEquals (engineVersion (heard), 1);
        }

        beginTest ("first processBlock does not allocate (macros, applier, learn, FX all active)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            setParam (proc, P::MacroEnergy, 0.9f);
            setParam (proc, P::MacroSpace, 0.8f);
            setParam (proc, P::DrvOn, 1.0f);
            setParam (proc, P::FltType, (float) FilterType::Comb);      // comb lines live in the voices
            setParam (proc, P::Flt2On, 1.0f);
            setParam (proc, P::FltRouting, (float) FilterRouting::Parallel);
            setParam (proc, P::RevType, (float) ReverbType::Shimmer);
            setParam (proc, P::DlyOn, 1.0f);
            setParam (proc, P::DlyMode, (float) DelayMode::Reverse);
            // The FX section's additions (review 2026-10-13): Squash Auto gain, Dimension, the transient layer, and the engine 4
            // reverb with Size moving every block (its prime lengths recomputed).
            setParam (proc, P::SqOn, 1.0f);
            setParam (proc, P::SqAutoGain, 1.0f);
            setParam (proc, P::DimOn, 1.0f);
            setParam (proc, P::TrOn, 1.0f);
            setParam (proc, P::TrType, (float) TransientLayer::Type::MetalTick);
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            midi.ensureSize (256);
            long allocations = 0;
            {
                ScopedAllocCount counter;
                for (int block = 0; block < 50; ++block)
                {
                    midi.clear();
                    if (block == 0)
                        for (int n : { 60, 64, 67 }) midi.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), 0);
                    if (block == 3) midi.addEvent (juce::MidiMessage::controllerEvent (1, 70, 64), 10);
                    setParam (proc, P::RevSize, 0.2f + 0.012f * (float) block);
                    proc.processBlock (buffer, midi);
                }
                allocations = counter.count();
            }
            expectEquals ((int) allocations, 0);
        }

        beginTest ("patch apply is click-free at 64 / 512 / 1024 / 4096 sample blocks");
        for (int block : { 64, 512, 1024, 4096 })
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, block);
            proc.prepareToPlay (48000.0, block);

            // loud sustained sound
            setParam (proc, P::AmpS, 1.0f);
            setParam (proc, P::FltCutoff, 20000.0f);
            setParam (proc, P::RevOn, 0.0f);
            juce::AudioBuffer<float> buffer (2, block);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 127), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 55, (juce::uint8) 127), 0);
            for (int b = 0; b < 48000 / block + 1; ++b) { proc.processBlock (buffer, midi); midi.clear(); }

            Patch other = proc.getPatchFromParameters();
            other[P::ATable] = 5.0f;          // Growl
            other[P::APos] = 1.0f;
            other[P::AUnison] = 7.0f;
            other[P::FltType] = (float) FilterType::HP;
            other[P::DrvOn] = 1.0f;
            other[P::DrvAmt] = 1.0f;
            proc.applyPatch (other);

            float maxStep = 0.0f, prev = 0.0f;
            bool first = true;
            for (int b = 0; b < 48000 / block + 2; ++b)
            {
                proc.processBlock (buffer, midi);
                const float* l = buffer.getReadPointer (0);
                for (int i = 0; i < block; ++i)
                {
                    if (! first) maxStep = std::max (maxStep, std::abs (l[i] - prev));
                    prev = l[i];
                    first = false;
                }
            }
            expect (maxStep < 0.25f, "block " + juce::String (block) + " max step " + juce::String (maxStep));
        }

        beginTest ("scene pads from a controller: the pad note is not played; Print off fires without writing, Print on too");
        {
            for (float print : { 0.0f, 1.0f })
            {
                auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
                proc.setPlayConfigDetails (0, 2, 48000.0, 512);
                proc.prepareToPlay (48000.0, 512);
                setParam (proc, P::MotionPrint, print);
                proc.getMidiLearn().arm (P::SceneBuild, CcMode::PadMomentary);
                juce::AudioBuffer<float> buffer (2, 512);
                juce::MidiBuffer midi;
                proc.processBlock (buffer, midi);
                float peak = 0.0f;
                for (int b = 0; b < 20; ++b)
                {
                    midi.clear();
                    if (b == 1) midi.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 110), 0);
                    if (b == 5) midi.addEvent (juce::MidiMessage::noteOff (10, 36), 0);
                    proc.processBlock (buffer, midi);
                    peak = std::max (peak, buffer.getMagnitude (0, 512));
                    expect (! proc.getHeldNotes().isOn (36));
                }
                expectEquals (proc.getMidiLearn().noteForParam (P::SceneBuild), 36);
                expect (peak < 1.0e-4f, "the pad note is not played by the synth: " + juce::String (peak));
                expect (proc.getMotion().status[(size_t) motion::Scene::Build].state.load() != (int) MotionEngine::State::Idle,
                        "the scene fired (print " + juce::String (print) + ")");
                if (print < 0.5f)
                    expect (proc.getPatchFromParameters()[P::SceneBuild] < 0.5f, "Print off: nothing written to the parameter");
            }
        }

        beginTest ("ear candy renders what you hear: every melodic sound, macros, both sample routes, morph, a sound fading in (PF-017)");
        {
            constexpr double sr = 48000.0;
            constexpr int block = 512;
            struct Head final : juce::AudioPlayHead
            {
                double ppq = 0.0;
                juce::Optional<PositionInfo> getPosition() const override
                {
                    PositionInfo info;
                    info.setIsPlaying (true);                 // the offline render plays from bar 1 at 120 BPM
                    info.setBpm (120.0);
                    info.setPpqPosition (ppq);
                    info.setTimeSignature (TimeSignature { 4, 4 });
                    return info;
                }
            };
            auto layer = [&]
            {
                juce::AudioBuffer<float> b (1, (int) sr);
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    const double t = i / sr;
                    b.setSample (0, i, (float) (0.5 * std::exp (-3.0 * t) * std::sin (2.0 * juce::MathConstants<double>::pi * 261.63 * t)
                                               + 0.2 * std::sin (2.0 * juce::MathConstants<double>::pi * 523.25 * t)));
                }
                return sampleio::fromBuffer (std::move (b), sr, "layer");
            }();
            auto writeParams = [] (VibeForgeProcessor& proc, const Patch& patch)
            {
                for (size_t i = 0; i < (size_t) kNumParams; ++i)
                    proc.getParam ((P) i)->setValueNotifyingHost (paramTable()[i].normalise (patch.v[i]));
            };
            // Plays C4 for 1 s at velocity 100 through processBlock (2.5 s) and renders what Ear Candy would render from
            // soundAsHeard() - the call EarCandyPanel::makeRequest makes. Returns the null in dB re the live peak.
            auto nullAgainstLive = [&] (VibeForgeProcessor& proc, Head& head, float& peakOut)
            {
                const int total = (int) (2.5 * sr), noteOff = (int) (1.0 * sr);
                const auto heard = proc.soundAsHeard();     // before playing: what the render would start from
                juce::AudioBuffer<float> buffer (2, block), live (2, total);
                juce::MidiBuffer midi;
                for (int pos = 0; pos < total; pos += block)
                {
                    const int n = std::min (block, total - pos);
                    midi.clear();
                    if (pos == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
                    if (noteOff >= pos && noteOff < pos + n) midi.addEvent (juce::MidiMessage::noteOff (1, 60), noteOff - pos);
                    juce::AudioBuffer<float> chunk (buffer.getArrayOfWritePointers(), 2, n);
                    chunk.clear();
                    proc.processBlock (chunk, midi);
                    head.ppq += n / sr * 2.0;
                    for (int ch = 0; ch < 2; ++ch) live.copyFrom (ch, pos, chunk, ch, 0, n);
                }
                RenderSpec spec;
                spec.sampleRate = sr;
                spec.seconds = 2.5;
                spec.notes.push_back ({ 0.0, 1.0, 60, 100.0f / 127.0f });
                const auto rendered = offline::render (heard.patch, spec, heard.sample.get());
                float peak = 0.0f, diff = 0.0f;
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < total; ++i)
                    {
                        peak = std::max (peak, std::abs (live.getSample (ch, i)));
                        diff = std::max (diff, std::abs (live.getSample (ch, i) - rendered.getSample (ch, i)));
                    }
                peakOut = peak;
                return juce::Decibels::gainToDecibels (diff / std::max (peak, 1.0e-9f), -200.0f);
            };
            // The sound is set up first and then the host prepares the plugin (a project opening): its effects are on.
            auto makeRig = [&] (VibeForgeProcessor& proc, Head& head)
            {
                proc.setPlayHead (&head);
                proc.setPlayConfigDetails (0, 2, sr, block);
            };
            auto prepare = [&] (VibeForgeProcessor& proc) { proc.prepareToPlay (sr, block); };
            const std::pair<P, float> macros[] { { P::MacroEnergy, 0.85f }, { P::MacroTone, 0.2f }, { P::MacroSpace, 0.75f },
                                                 { P::MacroMovement, 0.7f }, { P::MacroGrit, 0.6f }, { P::MacroLength, 0.3f },
                                                 { P::MacroTexture, 0.65f } };

            // Every melodic sound with its own effects, macros away from the middle and a sample layer on either route
            // (Filter + Amp, the default, and Direct): Ear Candy used to reset the macros and drop the layer (review m12).
            float worst = -200.0f;
            juce::String worstName;
            for (int r = 0; r < kNumRoles; ++r)
            {
                if (isDrumRole ((Role) r)) continue;
                for (float route : { 0.0f, 1.0f })
                {
                    auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
                    Head head;
                    makeRig (proc, head);
                    writeParams (proc, archetypes::forRole ((Role) r));
                    for (auto [id, v] : macros) setParam (proc, id, v);
                    proc.setSample (layer);
                    setParam (proc, P::SmpLevel, 0.6f);
                    setParam (proc, P::SmpRoute, route);
                    setParam (proc, P::SmpRoot, 60.0f);
                    prepare (proc);
                    float peak = 0.0f;
                    const float nullDb = nullAgainstLive (proc, head, peak);
                    const auto what = juce::String (roleInfo()[(size_t) r].display) + (route > 0.5f ? " (direct layer)" : " (layer through filter)");
                    expect (peak > 0.01f, what + ": silent");
                    expect (nullDb < -60.0f, what + " null " + juce::String (nullDb, 1) + " dB");
                    if (nullDb > worst) { worst = nullDb; worstName = what; }
                }
            }
            logMessage ("worst null over the melodic sounds: " + juce::String (worst, 1) + " dB (" + worstName + ")");

            // Morph on: the audio thread blends its own copy of the corners, Ear Candy the message thread's.
            {
                auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
                Head head;
                makeRig (proc, head);
                morph::Corners corners;
                const Role cornerRoles[] { Role::Pad, Role::Pluck, Role::Lead, Role::Keys };
                for (int k = 0; k < 4; ++k) corners.p[(size_t) k] = archetypes::forRole (cornerRoles[k]);
                writeParams (proc, corners.p[0]);
                proc.publishCornersForTests (corners);
                setParam (proc, P::MorphOn, 1.0f);
                setParam (proc, P::MorphX, 0.3f);
                setParam (proc, P::MorphY, 0.7f);
                prepare (proc);
                float peak = 0.0f;
                const float nullDb = nullAgainstLive (proc, head, peak);
                logMessage ("morph at (0.3, 0.7): null " + juce::String (nullDb, 1) + " dB");
                expect (peak > 0.01f && nullDb < -60.0f, "morph null " + juce::String (nullDb, 1) + " dB");
            }

            // A sound fading in: the parameters still hold the old sound until the timer syncs them (~45 ms), but
            // Ear Candy renders the new one, which is what plays. (No reverb: its line modulation runs free, so the
            // pre-roll shifts it whatever is rendered.)
            {
                auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
                Head head;
                makeRig (proc, head);
                auto dry = [] (Role r) { auto q = archetypes::forRole (r); q[P::RevOn] = 0.0f; return q; };
                writeParams (proc, dry (Role::Pad));
                prepare (proc);
                const Patch pluck = dry (Role::Pluck);
                proc.applyPatch (pluck, false);
                juce::AudioBuffer<float> buffer (2, block);
                juce::MidiBuffer midi;
                for (int b = 0; b < 8; ++b) { buffer.clear(); proc.processBlock (buffer, midi); head.ppq += block / sr * 2.0; }
                expect (std::abs (proc.getPatchFromParameters()[P::AmpS] - pluck[P::AmpS]) > 0.01f, "the parameters are expected to lag here");
                expectEquals (proc.soundAsHeard().patch[P::AmpS], pluck[P::AmpS]);
                head.ppq = 0.0;
                float peak = 0.0f;
                const float nullDb = nullAgainstLive (proc, head, peak);
                logMessage ("sound fading in: null " + juce::String (nullDb, 1) + " dB");
                expect (peak > 0.01f && nullDb < -60.0f, "fading-in null " + juce::String (nullDb, 1) + " dB");
            }
        }

        beginTest ("a key named in a sound prompt sets VIBE Key / Scale and shows with the tempo (GEN-06)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            setParam (proc, P::VibeKey, 0.0f);
            setParam (proc, P::VibeScale, 0.0f);
            AiService::Request rq;
            rq.prompt = "bajo reggaeton en la menor 95 bpm";
            rq.normaliseLoudness = false;
            auto result = AiService::run (rq);
            expect (result.understanding.contains ("A minor") && result.understanding.contains ("95 BPM"), result.understanding);
            proc.getAi().deliverForTests (std::move (result), rq.prompt);
            expectEquals (juce::roundToInt (proc.getPatchFromParameters()[P::VibeKey]), 9);
            expectEquals (juce::roundToInt (proc.getPatchFromParameters()[P::VibeScale]), (int) theory::Scale::Minor);

            // No key named: VIBE keeps its key.
            rq.prompt = "dark techno bass";
            proc.getAi().deliverForTests (AiService::run (rq), rq.prompt);
            expectEquals (juce::roundToInt (proc.getPatchFromParameters()[P::VibeKey]), 9);

            // A reroll of a keyed prompt keeps a key the user changed after it.
            setParam (proc, P::VibeKey, 2.0f);
            rq.prompt = "bajo reggaeton en la menor 95 bpm";
            rq.reroll = true;
            proc.getAi().deliverForTests (AiService::run (rq), rq.prompt);
            expectEquals (juce::roundToInt (proc.getPatchFromParameters()[P::VibeKey]), 2);
        }

        beginTest ("state round-trip keeps parameters and MIDI learn map");
        {
            auto aOwner = std::make_unique<VibeForgeProcessor>(); auto& a = *aOwner;
            setParam (a, P::FltCutoff, 777.0f);
            setParam (a, P::VibeKey, 3.0f);
            a.getMidiLearn().arm (P::RevMix);
            juce::MidiBuffer mb;
            mb.addEvent (juce::MidiMessage::controllerEvent (1, 33, 64), 0);
            a.setPlayConfigDetails (0, 2, 48000.0, 256);
            a.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            a.processBlock (buffer, mb);

            juce::MemoryBlock state;
            a.getStateInformation (state);

            auto bOwner = std::make_unique<VibeForgeProcessor>(); auto& b = *bOwner;
            b.setStateInformation (state.getData(), (int) state.getSize());
            expectWithinAbsoluteError (b.getPatchFromParameters()[P::FltCutoff], 777.0f, 1.0f);
            expectEquals ((int) b.getPatchFromParameters()[P::VibeKey], 3);
            expectEquals (b.getMidiLearn().ccForParam (P::RevMix), 33);
        }

        beginTest ("state round-trip keeps what the sound is (role, genre) for Jam (review I5)");
        {
            auto aOwner = std::make_unique<VibeForgeProcessor>(); auto& a = *aOwner;
            a.getAi().noteSoundLoaded ("Deep Bass", "Deep Bass", Role::Bass, {}, Genre::DeepHouse);
            a.tickForTests();                                     // snapshots for getStateInformation
            juce::MemoryBlock state;
            a.getStateInformation (state);
            auto extraOf = [] (const juce::MemoryBlock& m)
            {
                auto xml = juce::AudioProcessor::getXmlFromBinary (m.getData(), (int) m.getSize());
                auto* e = xml != nullptr ? xml->getChildByName ("Extra") : nullptr;
                return e != nullptr ? std::make_pair (e->getStringAttribute ("role"), e->getStringAttribute ("genre"))
                                    : std::make_pair (juce::String(), juce::String());
            };
            const auto saved = extraOf (state);
            expectEquals (saved.first, juce::String (roleInfo()[(size_t) Role::Bass].key));
            expectEquals (saved.second, juce::String (genreInfo()[(size_t) Genre::DeepHouse].key));

            auto bOwner = std::make_unique<VibeForgeProcessor>(); auto& b = *bOwner;
            b.setStateInformation (state.getData(), (int) state.getSize());
            juce::MemoryBlock again;
            b.getStateInformation (again);
            expect (extraOf (again) == saved, "restored role / genre are kept");
        }

        beginTest ("a restore from the host's thread: the state reads back at once, and a plug-in deleted before the "
                   "message thread catches up is never touched (SQ-05 verify: pluginval AU heap corruption)");
        {
            // The message queue is a CFRunLoop source on macOS: run it a moment to deliver the queued work.
            auto pump = [] { for (int i = 0; i < 10; ++i) CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.005, false); };
            auto aOwner = std::make_unique<VibeForgeProcessor>(); auto& a = *aOwner;
            a.currentPresetName = "Restored Name";
            a.vibeText = "late night drive";
            auto seq = a.getSequencer();
            seq.drums.enabled = true;
            seq.drums.vel[0][3] = 99;
            a.setSequencer (seq);
            a.tickForTests();
            juce::MemoryBlock state;
            a.getStateInformation (state);

            auto restoreOnAnotherThread = [&state] (VibeForgeProcessor& target)
            {
                struct Restorer final : juce::Thread
                {
                    Restorer (VibeForgeProcessor& t, const juce::MemoryBlock& m) : juce::Thread ("restore"), target (t), data (m) {}
                    void run() override { target.setStateInformation (data.getData(), (int) data.getSize()); }
                    VibeForgeProcessor& target;
                    const juce::MemoryBlock& data;
                } restorer (target, state);
                restorer.startThread();
                restorer.waitForThreadToExit (10000);
            };
            {
                auto bOwner = std::make_unique<VibeForgeProcessor>(); auto& b = *bOwner;
                restoreOnAnotherThread (b);
                b.tickForTests();                                 // the timer runs before the queued work: no clobbering
                juce::MemoryBlock again;
                b.getStateInformation (again);
                auto xml = juce::AudioProcessor::getXmlFromBinary (again.getData(), (int) again.getSize());
                auto* extra = xml != nullptr ? xml->getChildByName ("Extra") : nullptr;
                expect (extra != nullptr && extra->getStringAttribute ("presetName") == "Restored Name"
                        && extra->getStringAttribute ("vibeText") == "late night drive", "restored strings read back at once");
                auto* sq = xml != nullptr ? xml->getChildByName ("Sequencer") : nullptr;
                expect (sq != nullptr && vibe::sequencerFromXml (*sq).drums.vel[0][3] == 99, "restored grid reads back at once");
                pump();
                expect (b.currentPresetName == "Restored Name" && b.getSequencer().drums.vel[0][3] == 99, "then the members follow");
            }
            for (int i = 0; i < 8; ++i)
            {
                auto c = std::make_unique<VibeForgeProcessor>();
                restoreOnAnotherThread (*c);
                c.reset();                                        // deleted with its restore work still queued
            }
            pump();
            expect (true, "queued restore work after deletion did nothing");
        }

        beginTest ("a restored set with Jam on and the pattern off stays that way (pluginval state restoration)");
        {
            auto aOwner = std::make_unique<VibeForgeProcessor>(); auto& a = *aOwner;
            setParam (a, P::VibeJam, 1.0f);
            a.tickForTests();                                     // Jam switches Vibe, the pattern and chords on
            expect (a.getPatchFromParameters()[P::PatOn] > 0.5f);
            setParam (a, P::PatOn, 0.0f);                         // the user turns the pattern off, Jam stays on
            a.tickForTests();
            juce::MemoryBlock state;
            a.getStateInformation (state);

            auto bOwner = std::make_unique<VibeForgeProcessor>(); auto& b = *bOwner;
            b.setStateInformation (state.getData(), (int) state.getSize());
            for (int i = 0; i < 3; ++i)
                b.tickForTests();
            expect (b.getPatchFromParameters()[P::VibeJam] > 0.5f && b.getPatchFromParameters()[P::PatOn] < 0.5f,
                    "Jam must not switch the restored pattern back on");
        }

        beginTest ("Jam switched on by hand right after a restore still sets up Vibe and the pattern (review 2026-10-06)");
        {
            auto aOwner = std::make_unique<VibeForgeProcessor>(); auto& a = *aOwner;
            juce::MemoryBlock state;
            a.getStateInformation (state);                        // Jam off, the pattern off

            auto bOwner = std::make_unique<VibeForgeProcessor>(); auto& b = *bOwner;
            b.setStateInformation (state.getData(), (int) state.getSize());
            b.tickForTests();
            setParam (b, P::VibeJam, 1.0f);                       // inside the restore's settle window
            b.tickForTests();
            expect (b.getPatchFromParameters()[P::VibeOn] > 0.5f && b.getPatchFromParameters()[P::PatOn] > 0.5f,
                    "Jam turned on by hand configures Vibe and the pattern");
        }

        beginTest ("CPU budget: 8 voices x 7 unison x 2 osc + FX at 48 kHz / 128 < 15% of a core");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, 128);
            proc.prepareToPlay (48000.0, 128);
            for (auto [p, v] : std::initializer_list<std::pair<P, float>> {
                     { P::AUnison, 7 }, { P::BOn, 1 }, { P::BUnison, 7 }, { P::FmAmount, 0.3f }, { P::DrvOn, 1 }, { P::SqOn, 1 },
                     { P::MfxOn, 1 }, { P::GfxOn, 1 }, { P::DlyOn, 1 }, { P::RevOn, 1 }, { P::PumpOn, 1 }, { P::AmpS, 1 } })
                setParam (proc, p, v);
            juce::AudioBuffer<float> buffer (2, 128);
            juce::MidiBuffer midi;
            for (int n = 0; n < 8; ++n)
                midi.addEvent (juce::MidiMessage::noteOn (1, 48 + n * 3, (juce::uint8) 100), 0);
            proc.processBlock (buffer, midi);
            midi.clear();

            const int blocks = 48000 * 3 / 128;      // 3 s of audio
            const auto t0 = juce::Time::getHighResolutionTicks();
            for (int b = 0; b < blocks; ++b)
                proc.processBlock (buffer, midi);
            const double seconds = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
            const double cpu = seconds / 3.0 * 100.0;
            logMessage ("CPU: " + juce::String (cpu, 2) + " %");
            expect (cpu < 15.0, "CPU " + juce::String (cpu, 2) + " %");
        }

        beginTest ("M7 CPU budget: 16 voices (Vibe chords) x 7 unison x 2 osc, granular sample layer, motion scene + all FX < 30% of a core");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, 128);
            proc.prepareToPlay (48000.0, 128);
            for (auto [p, v] : std::initializer_list<std::pair<P, float>> {
                     { P::AUnison, 7 }, { P::BOn, 1 }, { P::BUnison, 7 }, { P::FmAmount, 0.3f }, { P::DrvOn, 1 }, { P::SqOn, 1 },
                     { P::MfxOn, 1 }, { P::GfxOn, 1 }, { P::DlyOn, 1 }, { P::RevOn, 1 }, { P::PumpOn, 1 }, { P::AmpS, 1 },
                     { P::VibeOn, 1 }, { P::VibeChords, 1 }, { P::VibeVoicing, 1 }, { P::PatOn, 0 },
                     { P::SmpLevel, 0.5f }, { P::SmpMode, 1 }, { P::GrDensity, 40.0f },
                     { P::SceneBuild, 1 }, { P::SceneLength, 4 } })
                setParam (proc, p, v);
            // A granular sample layer on every voice.
            {
                juce::AudioBuffer<float> noise (2, 48000);
                juce::Random rng (3);
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < 48000; ++i) noise.setSample (ch, i, rng.nextFloat() * 0.4f - 0.2f);
                proc.setSample (sampleio::fromBuffer (noise, 48000.0, "noise"));
            }
            juce::AudioBuffer<float> buffer (2, 128);
            juce::MidiBuffer midi;
            // 4 keys x 4-note chords (7th voicing), held = 16 sustained voices.
            for (int n : { 48, 53, 57, 60 })
                midi.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), 0);
            proc.processBlock (buffer, midi);
            midi.clear();

            const int blocks = 48000 * 3 / 128;      // 3 s of audio
            const auto t0 = juce::Time::getHighResolutionTicks();
            for (int b = 0; b < blocks; ++b)
                proc.processBlock (buffer, midi);
            const double seconds = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
            const double cpu = seconds / 3.0 * 100.0;
            logMessage ("CPU (full load): " + juce::String (cpu, 2) + " %");
            expect (cpu < 30.0, "CPU " + juce::String (cpu, 2) + " %");
            expect (buffer.getMagnitude (0, buffer.getNumSamples()) > 0.0f, "it is actually playing");
        }
    }
};

static ProcessorTests processorTests;
