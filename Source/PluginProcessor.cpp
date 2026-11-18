#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "dsp/Wavetables.h"
#include "dsp/drums/Kits.h"
#include "packs/Packs.h"
#include "render/OfflineRenderer.h"
#include "ai/StyleCatalog.h"
#include "presets/PresetManager.h"
#include "theory/LaneLocks.h"
#include <unordered_set>

using namespace vf;

namespace
{
    // 1 = VibeForge v1, 2 = Prismatic Forge (parameters with version hint 2 appended).
    constexpr int kStateVersion = 2;

    // No groove, for the drum lane while Vibe is off (built at load time: nothing initialises on the audio thread).
    const vibe::Groove kNoGroove;

    // Brings a saved state up to kStateVersion (SPEC 6). Parameters a state does not contain (appended
    // after it was saved) are written with their defaults, so an old set never inherits whatever this
    // instance happened to have. States from a newer build load what this build knows. The exceptions keep an
    // older set sounding as it was made: without an engine version it was made with engine 1; without a Quality it
    // ran at 1x (Draft) and rendered offline the same (SQ-11).
    void migrateState (juce::XmlElement& xml, int fromVersion)
    {
        juce::ignoreUnused (fromVersion);   // v1 -> v2 needs nothing beyond the defaults below
        std::unordered_set<juce::String> present;
        for (auto* e : xml.getChildWithTagNameIterator ("PARAM"))
            present.insert (e->getStringAttribute ("id"));
        for (const auto& s : paramTable())
            if (present.count (s.id) == 0)
            {
                auto* e = xml.createNewChildElement ("PARAM");
                e->setAttribute ("id", s.id);
                const double value = s.index == P::EngineVersion ? 1.0
                                   : s.index == P::Quality || s.index == P::QualityOfflineHq ? 0.0
                                   : s.index == P::ControllerZone ? 0.0      // their chords stay where they were made
                                   : (double) s.def;
                e->setAttribute ("value", value);
            }
    }
}

// A lane job's outcome (SEQ-3): the worker writes the sounds, then `done`; the message thread applies them.
struct VibeForgeProcessor::LaneJobResult
{
    std::atomic<bool> done { false }, cancel { false };
    std::vector<std::pair<int, vibe::LaneSound>> sounds;
    bool respectLocks = false;                       // Sounds for this vibe keeps the lanes locked meanwhile
};

VibeForgeProcessor::VibeForgeProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "VibeForge", createParameterLayout())   // state tag: never renamed (saved sets)
{
    for (const auto& s : paramTable())
    {
        const auto i = (size_t) idx (s.index);
        raw[i] = apvts.getRawParameterValue (s.id);
        params[i] = apvts.getParameter (s.id);
        continuous[i] = s.kind == Kind::Float;
        jassert (raw[i] != nullptr && params[i] != nullptr);
    }
    // New instances start with Squash auto gain on (DEF-01, 2026-10-19). Its declared default stays off, so a set
    // or preset without it (made before SQ-07) still loads with the fixed +3 dB it was made with; a restore overwrites this.
    params[(size_t) idx (P::SqAutoGain)]->setValueNotifyingHost (1.0f);

    // Build every lazily-initialised static off the audio thread (no allocation / guard locks later).
    (void) packs::current();                 // F-02: the first pack scan (small files), before a set asks for a pack kit
    packs::ensureChecked();                  // large files a dropped worker left unchecked
    PatchApplier::warm();
    morph::warm();
    (void) macroTargets (0);
    target = smoothed = effective = Patch::defaults();
    defaultPatch = editPre = Patch::defaults();
    for (int i = 0; i < kNumParams; ++i)
        if (vibe::isLaneSoundParam (i))
            laneSoundIdx[(size_t) numLaneSoundIdx++] = (int16_t) i;
    sumCeiling.prepare (44100.0);

    // Until prepareToPlay adds the voices' delay (updateLatency), the host is told the drive oversampler's.
    fx.prepare (44100.0, kSubBlock);
    setLatencySamples (fx.latencySamples());

    ai = std::make_unique<AiService> (AiService::Host {
        [this] { return getPatchFromParameters(); },
        [this] (const Patch& p, bool resetMacros)
        {
            soundFromAi = true;                  // AI results keep Morph on (the corners follow them)
            applyPatchInternal (p, resetMacros);
        },
        [this] (uint32_t seed, const juce::String& title)
        {
            if (title.startsWith ("Dice"))
            {
                rollDice (seed);
                return true;
            }
            if (samples == nullptr || samples->sample() == nullptr)
                return false;
            samples->match (seed);
            return true;
        },
        [this] (int key, int scale)
        {
            setParamFromUi (P::VibeKey, (float) key);
            if (scale >= 0) setParamFromUi (P::VibeScale, (float) scale);
        } });

    setSequencer (uiSeq);

    samples = std::make_unique<SampleService> (SampleService::Host {
        [this] (SampleDataPtr s) { setSample (std::move (s)); },
        [this] (const MatchResult& result, const SampleData& sample)
        {
            const auto percent = juce::String (matcher::similarityBand (result.matchPercent)) + " match, "
                               + juce::String (juce::roundToInt (result.matchPercent)) + "%";
            ai->addExternalResult ("Match: " + sample.name, matcher::makeVariants (result, sample),
                                   "Matched " + sample.name + " - " + result.description + " (" + percent
                                       + "). Synth / Layer / Grain variants; Reroll searches again.");
        },
        [this] (const loops::Result& r) { applyLoop (r); } });

    (void) juce::WeakReference<VibeForgeProcessor> (this);   // the shared master, made here (not on a host thread)
    startTimerHz (30);
}

VibeForgeProcessor::~VibeForgeProcessor()
{
    masterReference.clear();                         // pending restore callbacks find nothing from here on
    stopTimer();
    if (laneJob.result != nullptr)
        laneJob.result->cancel.store (true);         // a lane job still running stops at its next sound
    samples.reset();
    ai.reset();
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
        if (inGesture[i])
            params[i]->endChangeGesture();
}

void VibeForgeProcessor::releaseResources()
{
    sampleHandoff.collectGarbage();
    hardResetRequested.store (true);
}

void VibeForgeProcessor::reset()
{
    hardResetRequested.store (true);
}

void VibeForgeProcessor::hardReset() noexcept
{
    engine.reset();
    drums.reset();
    drumDelay.clear();
    drumSendTap = drumDryTap = {};
    fx.reset();
    for (auto& part : parts)
    {
        part.engine.reset();
        part.clearPending = part.clearPending || part.fxDirty;   // one per sub-block from the next block (I2)
        part.sounding.fill (0);
        part.quietSamples = 0;
        part.resting = false;
    }
    vibe.stop();                    // note-offs for anything still sent to MIDI out, then a clean slate
    stopFadeLeft = 0;
    activeEngine = -1;
    engineGain = 1.0f;
    sumCeiling.gain = 1.0f;
    smoothedValid = false;
}

void VibeForgeProcessor::handleTransportStop (OnStop mode) noexcept
{
    engine.stopAll (mode != OnStop::LetRing);
    for (auto& part : parts)
        part.engine.stopAll (mode != OnStop::LetRing);
    if (mode != OnStop::LetRing)
        drums.fadeAll (5.0f);                       // (the drum clock ends its own MIDI notes when it stops)
    vibe.stop();
    if (mode == OnStop::FadeVoicesClearFx)
    {
        // The whole output fades with the voices, then the effect tails are cleared (no click).
        stopFadeTotal = std::max (1, (int) std::lround (0.005 * transport.sampleRate));
        stopFadeLeft = stopFadeTotal;
    }
}

double VibeForgeProcessor::getTailLengthSeconds() const
{
    if (raw[(size_t) idx (P::GfxOn)]->load() >= 0.5f && raw[(size_t) idx (P::GfxFreeze)]->load() >= 0.5f)
        return 60.0;
    double tail = 1.0;
    if (raw[(size_t) idx (P::RevOn)]->load() >= 0.5f)
        tail = std::max (tail, (double) raw[(size_t) idx (P::RevDecay)]->load() * 1.2);
    if (raw[(size_t) idx (P::DlyOn)]->load() >= 0.5f)
    {
        const double fb = std::max (0.05, (double) raw[(size_t) idx (P::DlyFeedback)]->load());
        tail = std::max (tail, 4.0 * std::log (0.001) / std::log (fb) * 0.5);
    }
    return std::min (tail, 30.0);
}

void VibeForgeProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    (void) Wavetables::get();   // built once per process, never on the audio thread

    engine.prepare (sampleRate, samplesPerBlock);
    fx.prepare (sampleRate, kSubBlock);
    fxSettlePending = true;
    vibe.prepare (sampleRate);
    drumClock.prepare (sampleRate);
    drums.prepare (sampleRate);
    // Lane parts (SEQ-2): allocated here, idle until a lane has its own sound (the next block picks the sounds up again).
    for (int i = 0; i < vibe::kLanes; ++i)
    {
        auto& part = parts[(size_t) i];
        part.engine.prepare (sampleRate, samplesPerBlock);
        part.engine.setVoiceLimit (vibe::partVoiceLimit (i));
        part.fx.prepare (sampleRate, kSubBlock);
        part.live = false;
        part.fade = 0.0f;
        part.fxDirty = part.clearPending = false;          // prepare leaves the chain clean
        part.glideLeft = 0;
        part.sounding.fill (0);
        part.quietSamples = 0;
        part.resting = false;
    }
    sumCeiling.prepare (sampleRate);
    {
        // The voices' oversamplers (SQ-11): their delay at each Quality, for the latency the host is told. FIX-02: JUCE's
        // fractional figure (2x 3.14, 4x 4.43 host samples); the voices' own whole-sample waits come from measuredDelay.
        using OS = juce::dsp::Oversampling<float>;
        const OS two (2, 1, OS::filterHalfBandPolyphaseIIR, true, false), four (2, 2, OS::filterHalfBandPolyphaseIIR, true, false);
        voiceDelay[0] = 0.0f;
        // Standard (SQ-11b): below 88.2 kHz every note reaches the output with the 4x latency (2x notes wait for it).
        voiceDelay[1] = sampleRate < 88200.0 ? four.getLatencyInSamples() : two.getLatencyInSamples();
        voiceDelay[2] = four.getLatencyInSamples();
        effectsDelay = (float) fx.delaySamples();
        preparedOffline = isNonRealtime();
        // FIX-04: the drums' waits, rounded as updateLatency rounds (the dry drums sit exactly on the latency reported).
        for (size_t q = 0; q < 3; ++q)
        {
            const int send = (int) std::lround (voiceDelay[q].load());
            const int dry = (int) std::lround (effectsDelay.load() + voiceDelay[q].load());
            jassert (send >= 0 && dry >= send && dry <= vf::BusDelay::kMaxDelay);
            drumSendDelay[q] = std::clamp (send, 0, vf::BusDelay::kMaxDelay);
            drumDryDelay[q] = std::clamp (dry, 0, vf::BusDelay::kMaxDelay);
        }
        drumDelay.clear();
        drumSendTap = drumDryTap = {};
    }
    reportedQuality = -1;
    updateLatency();
    updateControllerProfile();

    transport.sampleRate = sampleRate;
    freePpq = 0.0;
    smoothedValid = false;
    loadMeasurer.reset (sampleRate, samplesPerBlock);
}

bool VibeForgeProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

//==============================================================================
void VibeForgeProcessor::updateTransport (int numSamples)
{
    transport.sampleRate = getSampleRate() > 0.0 ? getSampleRate() : 44100.0;
    bool playing = false;
    double ppq = 0.0;
    stopEdge = false;

    if (auto* ph = getPlayHead())
    {
        if (const auto pos = ph->getPosition())
        {
            const bool hostPlaying = pos->getIsPlaying();
            stopEdge = hostWasPlaying && ! hostPlaying;
            hostWasPlaying = hostPlaying;

            if (const auto bpm = pos->getBpm())
                transport.bpm = juce::jlimit (20.0, 999.0, *bpm);
            if (const auto sig = pos->getTimeSignature())
            {
                transport.timeSigNum = juce::jmax (1, sig->numerator);
                transport.timeSigDen = juce::jmax (1, sig->denominator);
            }
            if (const auto p = pos->getPpqPosition())
            {
                ppq = *p;
                playing = pos->getIsPlaying();
            }
        }
    }

    transport.playing = playing;
    if (playing)
        freePpq = ppq;
    transport.ppqAtStart = freePpq;
    freePpq += numSamples / transport.samplesPerBeat();
}

void VibeForgeProcessor::smoothTowardsTarget (int numSamples) noexcept
{
    if (! smoothedValid)
    {
        smoothed = target;
        smoothedValid = true;
        return;
    }

    const float coef = 1.0f - std::exp (-(float) numSamples / (0.012f * (float) transport.sampleRate));
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
    {
        if (continuous[i])
            smoothed.v[i] += (target.v[i] - smoothed.v[i]) * coef;
        else
            smoothed.v[i] = target.v[i];
    }
}

void VibeForgeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const juce::AudioProcessLoadMeasurer::ScopedTimer loadTimer (loadMeasurer, buffer.getNumSamples());
    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    if (numSamples == 0 || numChannels == 0)
        return;

    updateTransport (numSamples);
    engine.setOffline (isNonRealtime());             // SQ-11: HQ Offline
    if (resetSmoothingRequested.exchange (false))
    {
        smoothedValid = false;
        engineRelatch = true;
    }
    if (hardResetRequested.exchange (false))
        hardReset();

    // Lane sounds (SEQ-2) first: an Edit in SOUND stage (SEQ-3) must pair with the parameter values read after it. The
    // smoothing restarts when the stage changes (the parameters jumped to the lane's sound, or back to the main one).
    const auto* mix = laneMixHandoff.acquire();
    if (mix != nullptr)
        mixSeen.store (mix->publishSerial, std::memory_order_release);
    const int editLane = mix != nullptr ? mix->editLane : -1;
    const bool editLive = editLane >= 0 && mix->editLive;
    if (editLane != editLaneWas || editLive != editLiveWas)
    {
        smoothedValid = false;
        editLaneWas = editLane;
        editLiveWas = editLive;
    }

    // 1. Acquire every override decision BEFORE reading host values (no half-synced snapshots).
    applier.audioBeginBlock();
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
    {
        ctlActive[i] = control.seq[i].load (std::memory_order_acquire) != control.mirrored[i].load (std::memory_order_acquire);
        if (ctlActive[i])
            ctlValue[i] = control.value[i].load (std::memory_order_relaxed);
    }

    // 2. Target patch: host parameters < pending patch override < MIDI-learned CC values.
    const auto& table = paramTable();
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
        target.v[i] = table[i].clamp (raw[i]->load (std::memory_order_relaxed));
    applier.audioApplyOverride (target);
    applyControlSnapshot();
    padHits.count = 0;
    midiLearn.process (midi, target, control, &padHits, target.on (P::MpeOn));   // MPE: controls on channel 1 only

    // XY morph layer over the host values / pending patch / learned controls. When Morph turns off
    // the blend holds until the message thread has written it into the parameters (no jump).
    morphCorners = morphHandoff.acquire();
    {
        const bool on = target.on (P::MorphOn);
        if (on)
        {
            morphHold = false;
            morphX = target[P::MorphX];
            morphY = target[P::MorphY];
        }
        else if (morphWasOnAudio)
            morphHold = true;
        if (morphHold && morphRelease.exchange (false))
            morphHold = false;
        morphWasOnAudio = on;

        // Dice: the rising edge of the Dice parameter (pad, automation) asks the message thread.
        const bool dice = target.on (P::Dice);
        if (dice && ! diceWasDown)
            diceRequested.store (true);
        diceWasDown = dice;
    }
    applyMorph();

    // Printed pad pulses end after kPulseSeconds.
    for (int i = 0; i < motion::kNumScenes; ++i)
        if (padPulseEnd[(size_t) i] >= 0 && audioClock >= padPulseEnd[(size_t) i])
        {
            const int param = idx (P::SceneBuild) + i;
            control.write (param, 0.0f);
            target.v[(size_t) param] = 0.0f;
            padPulseEnd[(size_t) i] = -1;
        }

    // Controller pads mapped to scenes. Print on: the hit pulses the scene parameter (mirrored to the
    // host inside a gesture, so Live records the trigger); off: the scene just fires.
    for (int h = 0; h < padHits.count; ++h)
    {
        const int param = padHits.params[(size_t) h];
        if (param == idx (P::Dice))
        {
            diceRequested.store (true);         // rolled on the message thread
            continue;
        }
        if (param < idx (P::SceneBuild) || param > idx (P::SceneWashOut))
            continue;
        if (target.on (P::MotionPrint))
        {
            // Printed as a short pulse (mirrored to the host inside a gesture): the rising edge fires
            // now and on playback, and loop wraps / playback start never re-fire it.
            control.write (param, 1.0f);
            target.v[(size_t) param] = 1.0f;
            padPulseEnd[(size_t) (param - idx (P::SceneBuild))] = audioClock + (int64_t) (MotionEngine::kPulseSeconds * transport.sampleRate);
        }
        else
            motion.fire ((motion::Scene) (param - idx (P::SceneBuild)));
    }

    // 3. Shared sample data (handoff, never freed here).
    auto* holder = sampleHandoff.acquire();
    engine.setSample (holder != nullptr ? holder->data.get() : nullptr);

    // 4. Render in 64-sample sub-blocks: smoothing, macros, patch swaps and tempo-synced FX all
    //    move at sub-block rate; mono hosts use a fixed scratch for the right channel.
    float* left = buffer.getWritePointer (0);
    float* right = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;

    events.clear();
    events.addFrom (midi, [this] (const MidiEvent& e)
    {
        // Notes mapped to scene pads trigger scenes; the synth does not play them.
        return ! ((e.isNoteOn() || e.isNoteOff()) && midiLearn.consumesNote ((e.bytes[0] & 15) + 1, e.note()));
    });
    // The notes played on the keyboard (PF-044's rolling span; the on-screen keyboard and pads do not count), while
    // the editor is open: a player trying the plug-in, not a set playing its clips.
    for (int i = 0; editorOpen.load (std::memory_order_relaxed) && i < events.size(); ++i)
        if (events[i].isNoteOn())
        {
            const int n = events[i].note(), lo = spanLow.load (std::memory_order_relaxed), hi = spanHigh.load (std::memory_order_relaxed);
            if (lo < 0 || n < lo) spanLow.store (n, std::memory_order_relaxed);
            if (n > hi) spanHigh.store (n, std::memory_order_relaxed);
        }
    uiNotes.drainInto (events);

    // Host transport stop (playing -> stopped only): voices fade or release, lanes and Jam end.
    if (stopEdge)
        handleTransportStop ((OnStop) juce::jlimit (0, 2, target.choice (P::OnStop)));

    // Vibe mode: scale lock, one-finger chords, patterns and the sequencer turn the incoming notes
    // into what the synth plays.
    const auto* seqNow = seqHandoff.acquire();
    auto vibeSettings = VibeEngine::fromPatch (target);
    if (const int r = voicingRange.load (std::memory_order_relaxed), lo = r & 0xff, hi = (r >> 8) & 0xff; lo > 0 || hi < 127)
    {
        vibeSettings.voiceRange = { lo, hi };                 // the keyboard's zone (PF-044)
        vibeSettings.splitRange = { lo, hi };
    }
    // Lane sounds (SEQ-2): the lanes with their own part, the solo and where the keys play. Without any (every set before
    // SEQ-2) all of it is off and the notes take exactly the old path.
    if (mix != nullptr)
    {
        for (int i = 0; i < vibe::kLanes; ++i)
            if (mix->own[(size_t) i])
                vibeSettings.ownParts = (uint8_t) (vibeSettings.ownParts | (1u << i));
        vibeSettings.soloMask = mix->solo;
        vibeSettings.keysPart = mix->keysPart;
    }
    vibe.process (events, vibeEvents, vibeMidiOut, vibeSettings, transport, numSamples, seqNow, partEvents.data());
    int ev = 0;

    // A part comes alive with its lane's own sound; a new sound or the lane going back to the main one fades it (5 ms).
    bool partsLive = false;
    std::array<int, vibe::kLanes> partEv {};
    for (int i = 0; i < vibe::kLanes; ++i)
    {
        auto& part = parts[(size_t) i];
        if (! part.live && mix != nullptr && mix->own[(size_t) i])
        {
            part.patch = part.target = mix->patch[(size_t) i];
            part.version = mix->version[(size_t) i];
            part.serial = mix->serial[(size_t) i];
            part.glideLeft = 0;
            part.engine.reset();
            if (part.fxDirty || part.clearPending)          // normally clean: cleared when it went idle, or never played
                part.fx.reset();
            part.fxDirty = part.clearPending = false;
            part.fx.settle (part.patch);
            part.gainL = mix->gainL[(size_t) i];
            part.gainR = mix->gainR[(size_t) i];
            part.fade = 0.0f;
            part.sounding.fill (0);
            part.quietSamples = 0;
            part.resting = false;
            part.live = true;
        }
        else if (part.live && mix != nullptr && mix->own[(size_t) i] && mix->version[(size_t) i] == part.version
                 && mix->serial[(size_t) i] != part.serial && i != editLane)
        {
            // The same sound with its macros moved (SEQ-3 quick controls): it glides there (~100 ms), no fade. Not while the
            // lane is being edited in SOUND: then the part plays the parameters, and after Done it glides to the result.
            part.target = mix->patch[(size_t) i];
            part.serial = mix->serial[(size_t) i];
            part.glideLeft = juce::jmax (1, (int) std::ceil (0.1 * transport.sampleRate / kSubBlock));
        }
        partsLive = partsLive || part.live;
    }
    const bool drumsMuted = mix != nullptr && mix->solo != 0 && ((mix->solo >> vibe::kDrumsLane) & 1) == 0;
    int keyHit = 0;
    // The on-screen keyboard follows the parts' notes too, live or not (an off after a lane went back to main, review M2).
    for (int i = 0; i < vibe::kLanes; ++i)
        for (int k = 0; k < partEvents[(size_t) i].size(); ++k)
        {
            const auto& e = partEvents[(size_t) i][k];
            if (e.isNoteOn()) heldNotes.set (e.note(), true);
            else if (e.isNoteOff()) heldNotes.set (e.note(), false);
        }

    // Drum lane: steps on the host clock while the transport plays (or while Vibe grooves on held
    // keys / a Jam chord); kit hits go to the drum voices, General MIDI notes to MIDI out.
    drumMidiOut.clear();
    if (auto* kit = kitHandoff.acquire())
        drums.setKit (*kit);
    const vibe::DrumLane* drumLane = seqNow != nullptr ? &seqNow->drums : nullptr;
    if (drumLane != nullptr)
        // The groove and the human feel follow swing: they play with Vibe on (PF-052, PF-062).
        drumClock.process (*drumLane, vibeSettings.on ? vibeSettings.swing : 0.0f, transport, numSamples,
                           transport.playing || vibe.isGrooving(), drumMidiOut, vibeSettings.on ? seqNow->groove : kNoGroove, seqNow->seed,
                           vibeSettings.on ? vibeSettings.feel : vibe::Feel {});
    // Capture records the drum hits too (SEQ-4: "Capture: Selected lane" with Drums), as General MIDI notes a quarter step long.
    if (drumLane != nullptr && ! drumsMuted)
    {
        const double hitBeats = 0.25 * DrumMachine::stepBeats (*drumLane);
        for (int i = 0; i < drumClock.numPlayed(); ++i)
        {
            const auto& h = drumClock.played (i);
            vibe.captureHit (transport.ppqAtStart + h.sample / transport.samplesPerBeat(), vibe::drumNote (h.voice), h.velocity, hitBeats,
                             (int8_t) vibe::kLanes);
        }
    }
    int drumHit = 0;
    const float drumLevel = drumLane != nullptr ? drumLane->level : 0.0f;
    const float drumSend = drumLane != nullptr ? juce::jlimit (0.0f, 1.0f, drumLane->fxSend) : 0.0f;

    // Motion scenes: pads arm on their rising edge, scenes follow the host position.
    motion.beginBlock (target, transport, numSamples);
    uiPpq.store (transport.ppqAtStart, std::memory_order_relaxed);

    for (int start = 0; start < numSamples; start += kSubBlock)
    {
        const int len = juce::jmin (kSubBlock, numSamples - start);
        float* L = left + start;
        float* R = right != nullptr ? right + start : monoScratch.data();
        juce::FloatVectorOperations::clear (L, len);
        juce::FloatVectorOperations::clear (R, len);

        if (applier.audioBeginSubBlock (len, transport.sampleRate))
        {
            // Swap point: output gain is 0 here, so resetting state cannot click. While a lane is edited in SOUND (SEQ-3) the
            // sound arriving is that lane's: its part's effects start clean, the main sound's play on.
            applier.audioApplyOverride (target);
            applyControlSnapshot();
            applyMorph();
            if (editLane < 0)
                fx.reset();
            else if (editLive)
            {
                parts[(size_t) editLane].fx.reset();
                parts[(size_t) editLane].fxDirty = false;
            }
            smoothedValid = false;
            midiLearn.resetPickup();
        }

        smoothTowardsTarget (len);
        Transport sub = transport;
        sub.ppqAtStart = transport.ppqAt (start);

        // Macro lanes move the macros (which then drive many parameters), the rest move parameters. While a lane is edited
        // in SOUND the parameters hold its sound: the main sound plays the copy held when the edit began (SEQ-3).
        preMacro = smoothed;
        if (editLane >= 0)
            for (int n = 0; n < numLaneSoundIdx; ++n)
                preMacro.v[(size_t) laneSoundIdx[(size_t) n]] = mix->held.v[(size_t) laneSoundIdx[(size_t) n]];
        motion.apply (preMacro, target, sub.ppqAtStart, true);
        applyMacros (preMacro, effective);
        motion.apply (effective, target, sub.ppqAtStart, false);
        // Engine version (SQ-06): the voices and the effects play the latched engine; a new one takes over at the
        // silence of the output fade below (review 2026-10-07 I1: the voices used to switch before it, with a click).
        const int wantEngine = engineVersion (effective);
        if (activeEngine < 0) activeEngine = wantEngine;
        if (std::exchange (engineRelatch, false) && activeEngine >= 5 && wantEngine >= 5)
            // A state restored while playing (SEQ-3): engines 5 and 6 differ only in the lane parts' sum, so an engine-5 set
            // restored into a new instance (engine 6) takes its engine at once, as it did when new instances were on 5.
            activeEngine = wantEngine;
        effective[P::EngineVersion] = (float) activeEngine;
        engine.setMotionPitch (motion.pitchSemis());
        if (fxSettlePending)
        {
            // First block after prepare: the effects that are on start fully on, as in offline renders (nothing
            // sounds yet, so the click-free fade-in is not needed).
            fx.settle (effective);
            fxSettlePending = false;
        }

        int cursor = start;
        while (ev < vibeEvents.size() && vibeEvents[ev].sample < start + len)
        {
            const auto& e = vibeEvents[ev++];
            const int at = juce::jlimit (cursor, start + len, e.sample);
            if (at > cursor)
                engine.render (left + cursor, R + (cursor - start), at - cursor, effective, sub, cursor - start);
            engine.handleMidi (e.toMessage(), effective);
            if (e.isNoteOn()) heldNotes.set (e.note(), true);
            else if (e.isNoteOff()) heldNotes.set (e.note(), false);
            cursor = at;
        }
        if (cursor < start + len)
            engine.render (left + cursor, R + (cursor - start), start + len - cursor, effective, sub, cursor - start);

        // Lane parts (SEQ-2): each its own sound and effects, then its level and pan, into a bus added after the main
        // sound's patch fade (the motion gain and the transport-stop fade apply to it too).
        bool partsPlayed = false;                                             // a part rendered here (engine 6's ceiling)
        if (partsLive)
        {
            juce::FloatVectorOperations::clear (partBusL.data(), len);
            juce::FloatVectorOperations::clear (partBusR.data(), len);
            const float fadeStep = (float) len / (0.005f * (float) sub.sampleRate);
            const float glideCoef = 1.0f - std::exp (-(float) len / (0.012f * (float) sub.sampleRate));
            const bool restAllowed = activeEngine >= vibe::kLaneMixEngine;   // engine 6 (SEQ-2 M4)
            bool clearUsed = false;                                           // one effects clear per sub-block (I2)
            for (int i = 0; i < vibe::kLanes; ++i)
            {
                auto& part = parts[(size_t) i];
                if (! part.live)
                    continue;
                if (part.clearPending)
                {
                    if (clearUsed)
                        continue;                                             // silent until its turn (its notes wait)
                    part.fx.reset();
                    part.fxDirty = part.clearPending = false;
                    clearUsed = true;
                }
                const bool want = mix != nullptr && mix->own[(size_t) i];
                const bool current = want && mix->version[(size_t) i] == part.version;
                const auto& pe = partEvents[(size_t) i];
                auto& k = partEv[(size_t) i];
                const bool notes = k < pe.size() && pe[k].sample < start + len;
                const bool edited = editLive && i == editLane;
                if (part.resting)
                {
                    if (! notes && current && part.glideLeft == 0 && ! edited)
                        continue;                                             // resting: silent, nothing to play
                    part.resting = false;                                     // a note, a new sound, a glide or an edit
                    part.quietSamples = 0;
                }
                partsPlayed = true;
                const float f0 = part.fade;
                part.fade = current ? std::fmin (1.0f, part.fade + fadeStep) : std::fmax (0.0f, part.fade - fadeStep);
                if (edited)
                {
                    // Edit in SOUND (SEQ-3): the part plays the parameters - the lane-sound ones as smoothed, the rest as a
                    // lane sound has them - with their macros.
                    editPre = defaultPatch;
                    for (int n = 0; n < numLaneSoundIdx; ++n)
                        editPre.v[(size_t) laneSoundIdx[(size_t) n]] = smoothed.v[(size_t) laneSoundIdx[(size_t) n]];
                    applyMacros (editPre, part.patch);
                    part.target = part.patch;
                    part.glideLeft = 0;
                }
                else if (part.glideLeft > 0)
                {
                    // A quick control moved (SEQ-3): the same sound, glided as the main sound's parameters are (12 ms).
                    if (--part.glideLeft == 0)
                        part.patch = part.target;
                    else
                        for (size_t n = 0; n < (size_t) kNumParams; ++n)
                            part.patch.v[n] = continuous[n] ? part.patch.v[n] + (part.target.v[n] - part.patch.v[n]) * glideCoef
                                                            : part.target.v[n];
                }
                part.patch[P::Quality] = effective[P::Quality];               // the main sound's Quality
                part.patch[P::QualityOfflineHq] = effective[P::QualityOfflineHq];
                part.patch[P::MasterGain] = effective[P::MasterGain];         // and its Master Gain (review I3)
                part.engine.setOffline (isNonRealtime());
                part.engine.setMotionPitch (motion.pitchSemis());
                juce::FloatVectorOperations::clear (partL.data(), len);
                juce::FloatVectorOperations::clear (partR.data(), len);
                int pcur = start;
                while (k < pe.size() && pe[k].sample < start + len)
                {
                    const auto& e = pe[k++];
                    const int at = juce::jlimit (pcur, start + len, e.sample);
                    if (at > pcur)
                        part.engine.render (partL.data() + (pcur - start), partR.data() + (pcur - start), at - pcur, part.patch, sub, pcur - start);
                    part.engine.handleMidi (e.toMessage(), part.patch);
                    if (e.isNoteOn()) part.sounding[(size_t) e.note()] = (uint8_t) juce::jmax (1, (int) e.bytes[2]);
                    else if (e.isNoteOff()) part.sounding[(size_t) e.note()] = 0;
                    pcur = at;
                }
                if (pcur < start + len)
                    part.engine.render (partL.data() + (pcur - start), partR.data() + (pcur - start), start + len - pcur, part.patch, sub, pcur - start);
                part.fx.process (partL.data(), partR.data(), len, part.patch, sub);
                part.fxDirty = true;
                const float tl = want ? mix->gainL[(size_t) i] : part.gainL, tr = want ? mix->gainR[(size_t) i] : part.gainR;
                float l0 = part.gainL * f0, r0 = part.gainR * f0, l1 = tl * part.fade, r1 = tr * part.fade;
                if (edited)
                {
                    // A sound loading into the edited lane (preset, Generate) fades this part, not the main sound (SEQ-3).
                    const float a0 = applier.fadeStartGain(), a1 = applier.fadeEndGain();
                    l0 *= a0; r0 *= a0; l1 *= a1; r1 *= a1;
                }
                for (int j = 0; j < len; ++j)
                {
                    const float u = (float) (j + 1) / (float) len;
                    partBusL[(size_t) j] += partL[(size_t) j] * (l0 + (l1 - l0) * u);
                    partBusR[(size_t) j] += partR[(size_t) j] * (r0 + (r1 - r0) * u);
                }
                part.gainL = tl;
                part.gainR = tr;
                if (restAllowed)
                {
                    // Engine 6 (SEQ-2 M4): a second of silence - no notes, no voices, under -120 dB - and the part rests.
                    float peak = 0.0f;
                    for (int j = 0; j < len; ++j)
                        peak = std::fmax (peak, std::fmax (std::fabs (partL[(size_t) j]), std::fabs (partR[(size_t) j])));
                    const bool quiet = ! notes && current && ! edited && part.fade >= 1.0f && part.glideLeft == 0 && peak < 1.0e-6f
                                    && part.engine.activeVoiceCount() == 0;
                    part.quietSamples = quiet ? part.quietSamples + len : 0;
                    part.resting = part.quietSamples >= (int) sub.sampleRate;
                }
                if (part.fade <= 0.0f && ! current && ! clearUsed)
                {
                    // Faded out: the new sound starts clean, or the part rests (the lane plays the main sound again).
                    // Another part's clear in this sub-block: it waits (silent) for the next one.
                    part.engine.reset();
                    part.fx.reset();
                    part.fxDirty = false;
                    clearUsed = true;
                    if (want)
                    {
                        part.patch = part.target = mix->patch[(size_t) i];
                        part.version = mix->version[(size_t) i];
                        part.serial = mix->serial[(size_t) i];
                        part.glideLeft = 0;
                        part.fx.settle (part.patch);
                        // SEQ-2 M1: the lane's notes still held go on with the new sound (they were cut before).
                        for (int n = 0; n < 128; ++n)
                            if (part.sounding[(size_t) n] > 0)
                                part.engine.handleMidi (juce::MidiMessage::noteOn (1, n, part.sounding[(size_t) n]), part.patch);
                    }
                    else
                    {
                        part.live = false;
                        part.sounding.fill (0);
                    }
                }
            }
        }

        // Drum hits in this sub-block, sample-accurate; the send feeds the effects, the rest is added
        // after them (default send 0: the drums bypass the synth's effects). The keys play the kit when the drum lane
        // is selected (SEQ-2); a solo elsewhere silences the lane's own hits.
        juce::FloatVectorOperations::clear (drumL.data(), len);
        juce::FloatVectorOperations::clear (drumR.data(), len);
        {
            const auto& keyHits = partEvents[(size_t) vibe::kLanes];
            int dcur = start;
            for (;;)
            {
                const bool clockNext = drumHit < drumClock.numHits() && drumClock.hit (drumHit).sample < start + len;
                const bool keyNext = keyHit < keyHits.size() && keyHits[keyHit].sample < start + len;
                if (! clockNext && ! keyNext)
                    break;
                int at = 0, row = -1;
                float velocity = 0.0f;
                if (keyNext && (! clockNext || keyHits[keyHit].sample < drumClock.hit (drumHit).sample))
                {
                    const auto& e = keyHits[keyHit++];
                    row = e.isNoteOn() ? vibe::drumVoiceForNote (e.note()) : -1;
                    at = e.sample;
                    velocity = (float) e.bytes[2] / 127.0f;
                }
                else
                {
                    const auto& h = drumClock.hit (drumHit++);
                    row = drumsMuted ? -1 : h.voice;
                    at = h.sample;
                    velocity = (float) h.velocity / 127.0f;
                }
                if (row < 0)
                    continue;
                at = juce::jlimit (dcur, start + len, at);
                if (at > dcur)
                    drums.render (drumL.data() + (dcur - start), drumR.data() + (dcur - start), at - dcur);
                drums.trigger ((drums::Row) row, velocity);
                dcur = at;
            }
            if (dcur < start + len)
                drums.render (drumL.data() + (dcur - start), drumR.data() + (dcur - start), start + len - dcur);
        }
        // FIX-04: the drums wait for the voices, at the Quality a note starting now plays (the engine's rule: HQ for an
        // offline render with HQ Offline on). A Quality change fades the drums' wait over (BusDelay::kFade samples).
        {
            const auto q = (size_t) (isNonRealtime() && effective.on (P::QualityOfflineHq) ? 2 : std::clamp (effective.choice (P::Quality), 0, 2));
            drumDelay.push (drumL.data(), drumR.data(), len);
            drumDelay.read (drumSendTap, drumSendDelay[q], drumSendL.data(), drumSendR.data(), len);   // read always: the tap keeps time
            drumDelay.read (drumDryTap, drumDryDelay[q], drumL.data(), drumR.data(), len);
        }
        if (drumSend > 0.0f)
        {
            juce::FloatVectorOperations::addWithMultiply (L, drumSendL.data(), drumSend * drumLevel, len);
            juce::FloatVectorOperations::addWithMultiply (R, drumSendR.data(), drumSend * drumLevel, len);
        }

        // Engine version (SQ-06): a change fades the output out (5 ms), resets the effects at silence and fades back
        // in, so switching a set between engines does not click.
        const float engineStep = (float) len / (0.005f * (float) sub.sampleRate);
        const float engineGain0 = engineGain;
        engineGain = wantEngine != activeEngine ? std::fmax (0.0f, engineGain - engineStep) : std::fmin (1.0f, engineGain + engineStep);

        fx.process (L, R, len, effective, sub);

        if (engineGain0 < 1.0f || engineGain < 1.0f)
        {
            const float step = (engineGain - engineGain0) / (float) len;
            for (int i = 0; i < len; ++i)
            {
                const float g = engineGain0 + step * (float) (i + 1);
                L[i] *= g;
                R[i] *= g;
            }
        }
        if (engineGain <= 0.0f && wantEngine != activeEngine)
        {
            activeEngine = wantEngine;
            fx.reset();
        }

        // Motion output gain (tape stop fade), ramped across the sub-block.
        if (const float mg = motion.gainLinear(); mg < 0.9999f || lastMotionGain < 0.9999f)
        {
            const float step = (mg - lastMotionGain) / (float) len;
            for (int i = 0; i < len; ++i)
            {
                const float gm = lastMotionGain + step * (float) (i + 1);
                L[i] *= gm;
                R[i] *= gm;
                if (partsLive)
                {
                    partBusL[(size_t) i] *= gm;
                    partBusR[(size_t) i] *= gm;
                }
            }
            lastMotionGain = mg;
        }

        // Transport stop with "clear FX": the output fades with the voices, then the tails are cleared.
        if (stopFadeLeft > 0)
        {
            for (int i = 0; i < len; ++i)
            {
                const float g = (float) std::max (0, stopFadeLeft - i - 1) / (float) stopFadeTotal;
                L[i] *= g;
                R[i] *= g;
                if (partsLive)
                {
                    partBusL[(size_t) i] *= g;
                    partBusR[(size_t) i] *= g;
                }
            }
            stopFadeLeft -= len;
            if (stopFadeLeft <= 0)
            {
                stopFadeLeft = 0;
                fx.reset();
                for (auto& part : parts)                     // the parts' tails: cleared one per sub-block (I2)
                    part.clearPending = part.clearPending || part.fxDirty;
            }
        }

        // Patch-swap fade for this sub-block (a lane edited in SOUND takes it instead, SEQ-3).
        const float g0 = editLane < 0 ? applier.fadeStartGain() : 1.0f, g1 = editLane < 0 ? applier.fadeEndGain() : 1.0f;
        if (g0 < 1.0f || g1 < 1.0f)
        {
            const float step = (g1 - g0) / (float) len;
            for (int i = 0; i < len; ++i)
            {
                const float g = g0 + step * (float) (i + 1);
                L[i] *= g;
                R[i] *= g;
            }
        }

        if (partsLive)
        {
            juce::FloatVectorOperations::add (L, partBusL.data(), len);
            juce::FloatVectorOperations::add (R, partBusR.data(), len);
        }

        // Dry drums (not touched by a patch change or the motion scenes' gain), delayed above (FIX-04).
        if (drumSend < 1.0f)
        {
            juce::FloatVectorOperations::addWithMultiply (L, drumL.data(), (1.0f - drumSend) * drumLevel, len);
            juce::FloatVectorOperations::addWithMultiply (R, drumR.data(), (1.0f - drumSend) * drumLevel, len);
        }

        // Engine 6 (SEQ-3, SEQ-2 review M5): what this sub-block sums - the main sound, the lane parts and the drums - stays
        // under the ceiling each sound's own output keeps. The main sound alone plays as on engine 5 (its own output limits
        // it already); older engines sum as before. With nothing added any more, the ceiling only lets go.
        if (activeEngine >= vibe::kLaneMixEngine)
        {
            bool drumsSound = false;
            for (int i = 0; i < len && ! drumsSound; ++i)
                drumsSound = std::fabs (drumL[(size_t) i]) + std::fabs (drumR[(size_t) i]) > 0.0f;
            const bool summed = partsPlayed || (drumsSound && drumLevel > 0.0f);   // resting parts add nothing (review M5)
            if (summed || ! sumCeiling.idle())
                sumCeiling.process (L, R, len, summed);
        }

        scope.push (L, R, len);

        if (right == nullptr)
            for (int i = 0; i < len; ++i)
                L[i] = 0.5f * (L[i] + R[i]);
    }

    // Preview of a rendered clip (ear candy), mixed on top of the synth at -6 dB with 5 ms fades in and
    // out (a stop fades too), so it never clicks.
    if (auto* clip = previewHandoff.acquire(); clip != nullptr)
    {
        if (clip != previewCurrent) { previewCurrent = clip; previewPos = 0; }
        const int total = clip->audio.getNumSamples();
        const int fade = std::max (1, (int) (0.005 * getSampleRate()));
        if (previewStopRequested.exchange (false) && previewPos < total)
            previewEnd = std::min (total, previewPos + fade);           // fade out from here
        else if (previewPos == 0)
            previewEnd = total;
        const int end = std::min (total, previewEnd);
        const int n = std::min (end - previewPos, numSamples);
        for (int i = 0; i < n && previewPos + i < end; ++i)
        {
            const int pos = previewPos + i;
            const float g = 0.5f * std::min ({ 1.0f, (float) (pos + 1) / (float) fade, (float) (end - pos) / (float) fade });
            for (int ch = 0; ch < numChannels; ++ch)
                buffer.addSample (ch, i, g * clip->audio.getSample (std::min (ch, clip->audio.getNumChannels() - 1), pos));
        }
        previewPos += std::max (0, n);
        previewPlaying.store (previewPos < end, std::memory_order_relaxed);
    }
    else
    {
        previewCurrent = nullptr;
        previewPlaying.store (false, std::memory_order_relaxed);
    }

    // 5. Safety: never pass NaN/Inf to the host.
    float check = 0.0f;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const float* d = buffer.getReadPointer (ch);
        for (int i = 0; i < numSamples; ++i)
            check += d[i] * 0.0f;
    }
    if (! std::isfinite (check))
    {
        buffer.clear();
        engine.reset();
        fx.reset();
        drumDelay.clear();
        drumSendTap = drumDryTap = {};
        for (auto& part : parts)
        {
            part.engine.reset();
            if (part.fxDirty || part.clearPending)          // an emergency: cleared now (only the chains that played)
                part.fx.reset();
            part.fxDirty = part.clearPending = false;
        }
        smoothedValid = false;
    }

    // MIDI out: sequencer lanes routed to MIDI (on their channels), plus - with MIDI Out set to
    // Vibe Notes - everything the synth plays on channel 1. Live routes it with "MIDI From: Prismatic Forge".
    midi.clear();
    // (capped per block so the host's pre-sized MIDI buffer never has to grow on the audio thread;
    // note-offs are reserved in the budget first, so a busy block - a transport stop - never leaves
    // a note hanging on the receiving track)
    constexpr int kMaxMidiOutEvents = 200;
    const bool vibeNotesOut = target.choice (P::MidiOut) == 1;
    int midiOutCount = 0, offsLeft = 0;
    if (vibeNotesOut)
    {
        for (int i = 0; i < vibeEvents.size(); ++i)
            offsLeft += vibeEvents[i].isNoteOff() ? 1 : 0;
        for (int p = 0; p < vibe::kLanes; ++p)                 // the lanes' own parts play Vibe notes too (SEQ-2)
            for (int i = 0; i < partEvents[(size_t) p].size(); ++i)
                offsLeft += partEvents[(size_t) p][i].isNoteOff() ? 1 : 0;
    }
    for (int i = 0; i < vibeMidiOut.size(); ++i)
        offsLeft += vibeMidiOut[i].isNoteOff() ? 1 : 0;
    for (int i = 0; i < drumMidiOut.size(); ++i)
        offsLeft += drumMidiOut[i].isNoteOff() ? 1 : 0;
    auto send = [&] (const MidiEvent& e)
    {
        if (e.isNoteOff())
            --offsLeft;
        else if (midiOutCount + offsLeft >= kMaxMidiOutEvents)
            return;
        midi.addEvent (e.bytes, (int) e.size, e.sample);
        ++midiOutCount;
    };
    if (vibeNotesOut)
    {
        for (int i = 0; i < vibeEvents.size(); ++i)
            if (vibeEvents[i].isNoteOn() || vibeEvents[i].isNoteOff())
                send (vibeEvents[i]);
        for (int p = 0; p < vibe::kLanes; ++p)
            for (int i = 0; i < partEvents[(size_t) p].size(); ++i)
                if (partEvents[(size_t) p][i].isNoteOn() || partEvents[(size_t) p][i].isNoteOff())
                    send (partEvents[(size_t) p][i]);
    }
    for (int i = 0; i < vibeMidiOut.size(); ++i)
        send (vibeMidiOut[i]);
    for (int i = 0; i < drumMidiOut.size(); ++i)
        if (! (drumsMuted && drumMidiOut[i].isNoteOn()))          // a solo elsewhere: the drum lane's notes stay out
            send (drumMidiOut[i]);
    audioClock += numSamples;
}

void VibeForgeProcessor::SumCeiling::prepare (double sampleRate) noexcept
{
    attack = 1.0f - std::exp (-1.0f / (0.0007f * (float) sampleRate));
    release = 1.0f - std::exp (-1.0f / (0.08f * (float) sampleRate));
    gain = 1.0f;
}

void VibeForgeProcessor::SumCeiling::process (float* left, float* right, int n, bool limit) noexcept
{
    // As Output does it for one sound: a fast limiter to 0.97, then a soft clip from 0.9 catches the first overs.
    constexpr float ceiling = 0.97f;
    auto softClip = [] (float x) noexcept
    {
        const float a = std::fabs (x);
        if (a <= 0.9f) return x;
        const float y = 0.9f + 0.09f * std::tanh ((a - 0.9f) / 0.09f);
        return x < 0.0f ? -y : y;
    };
    for (int i = 0; i < n; ++i)
    {
        const float peak = limit ? std::fmax (std::fabs (left[i]), std::fabs (right[i])) : 0.0f;
        const float needed = peak > ceiling ? ceiling / peak : 1.0f;
        gain = needed < gain ? gain + (needed - gain) * attack : gain + (1.0f - gain) * release;
        if (gain > 0.99999f)
            gain = 1.0f;                                     // back to 1: the ceiling stays out of the way
        left[i] *= gain;
        right[i] *= gain;
        if (limit)
        {
            left[i] = softClip (left[i]);
            right[i] = softClip (right[i]);
        }
    }
}

void VibeForgeProcessor::applyControlSnapshot() noexcept
{
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
        if (ctlActive[i])
            target.v[i] = ctlValue[i];
}

//==============================================================================
Patch VibeForgeProcessor::getPatchFromParameters() const
{
    Patch p;
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
        p.v[i] = raw[i]->load();
    if (uiCornersValid && p.on (P::MorphOn))
        morph::blend (uiCorners, p[P::MorphX], p[P::MorphY], p);
    return p;
}

VibeForgeProcessor::HeardSound VibeForgeProcessor::soundAsHeard() const
{
    JUCE_ASSERT_MESSAGE_THREAD
    Patch p;
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
        p.v[i] = paramTable()[i].clamp (raw[i]->load());

    // A sound on its way in plays from the next few ms on; the parameters get its values ~45 ms later.
    const Patch* incoming = queuedPatch.has_value() ? &*queuedPatch : (applier.busy() ? &requestedPatch : nullptr);
    if (incoming != nullptr)
        for (size_t i = 0; i < (size_t) kNumParams; ++i)
            if (PatchApplier::isOverridden ((P) i))
                p.v[i] = incoming->v[i];

    // MIDI-learned controls the audio thread already plays but the parameters don't mirror yet.
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
        if (control.seq[i].load (std::memory_order_acquire) != control.mirrored[i].load (std::memory_order_acquire))
            p.v[i] = control.value[i].load (std::memory_order_relaxed);

    if (uiCornersValid && p.on (P::MorphOn))
        morph::blend (uiCorners, p[P::MorphX], p[P::MorphY], p);
    return { p, getSample() };
}

void VibeForgeProcessor::applyPatch (const Patch& p, bool resetMacros)
{
    // A preset / restored sound replaces what Morph plays: switch it off without keeping the blend.
    if (raw[(size_t) idx (P::MorphOn)]->load() >= 0.5f)
    {
        morphSkipCommit = true;
        morphRelease.store (true);
        setParamFromUi (P::MorphOn, 0.0f);
    }
    soundFromAi = false;
    uiCornersValid = false;                  // the corners belong to the previous sound
    applyPatchInternal (p, resetMacros);
}

void VibeForgeProcessor::applyMorph() noexcept
{
    if (morphCorners != nullptr && (morphWasOnAudio || morphHold))
        morph::blend (*morphCorners, morphX, morphY, target);
}

void VibeForgeProcessor::setParamFromUi (P p, float real)
{
    auto* prm = params[(size_t) idx (p)];
    const float norm = paramTable()[(size_t) idx (p)].normalise (real);
    if (std::abs (prm->getValue() - norm) < 1.0e-6f)
        return;
    prm->beginChangeGesture();
    prm->setValueNotifyingHost (norm);
    prm->endChangeGesture();
}

void VibeForgeProcessor::publishCorners (const morph::Corners& c)
{
    uiCorners = c;
    uiCornersValid = true;
    morphHandoff.publish (std::make_unique<morph::Corners> (c));
    const juce::ScopedLock sl (stateStringsLock);
    snapCorners = c;
}

void VibeForgeProcessor::rollDice (uint32_t seed, bool keepCurrent)
{
    const Patch current = getPatchFromParameters();          // includes the morph point
    const float amount = raw[(size_t) idx (P::DiceAmount)]->load();
    const uint32_t locks = diceLocks.load();
    const Role role = ai->soundRole();
    const Genre genre = ai->soundGenre();
    const juce::String base = ai->currentSoundName().isNotEmpty() ? ai->currentSoundName() : currentPresetName;
    const uint32_t s = seed != 0 ? seed : (++diceCount) * 7919u + (uint32_t) juce::Time::getMillisecondCounter();

    AiService::pool().addJob ([weak = juce::WeakReference<AiService> (ai.get()), current, amount, locks, role, genre, base, s, keepCurrent]
    {
        const float amounts[4] { keepCurrent ? 0.0f : amount * 0.6f, amount, amount, std::min (1.0f, amount * 1.6f) };
        std::vector<GeneratedPatch> variants;
        for (int k = 0; k < 4; ++k)
        {
            GeneratedPatch g;
            g.patch = morph::dice (current, amounts[k], s + (uint32_t) k * 104729u, locks);
            if (amounts[k] > 0.0f)
                offline::matchLoudness (g.patch, role);
            g.name = base;
            g.label = juce::String::charToString ((juce::juce_wchar) ('A' + k));
            g.summary = amounts[k] > 0.0f ? "dice " + juce::String (juce::roundToInt (amounts[k] * 100.0f)) + "%" : juce::String ("where you are");
            g.role = role;
            g.genre = genre;
            g.seed = s + (uint32_t) k;
            variants.push_back (std::move (g));
        }
        juce::MessageManager::callAsync ([weak, rolled = std::move (variants), base, amount, keepCurrent]() mutable
        {
            if (auto* a = weak.get())
                a->addExternalResult ("Dice: " + base, std::move (rolled),
                                      (keepCurrent ? "Morph corners around " : "Dice: four variations of ") + base
                                          + " (" + juce::String (juce::roundToInt (amount * 100.0f)) + "%). Click A-D, morph between them, "
                                          "or Reroll for another roll.");
        });
    });
}

void VibeForgeProcessor::updateMorph()
{
    if (diceRequested.exchange (false))
        rollDice();

    const bool on = raw[(size_t) idx (P::MorphOn)]->load() >= 0.5f;
    const auto serial = ai->currentSerial();
    const int selected = ai->selected();
    auto moveTo = [this] (int corner)
    {
        const auto [x, y] = morph::cornerPosition (juce::jlimit (0, 3, corner));
        setParamFromUi (P::MorphX, x);
        setParamFromUi (P::MorphY, y);
    };
    auto cornersFromVariants = [this]
    {
        const auto& v = ai->variants();
        morph::Corners c;
        for (size_t k = 0; k < 4; ++k)
            c.p[k] = v[std::min (k, v.size() - 1)].patch;
        publishCorners (c);
    };

    if (on && ! morphWasOn)
        beginMorph (true);
    else if (on && serial != morphSerial && ! ai->variants().empty())
    {
        cornersFromVariants();                  // new variations (generate, dice, match, Back / Forward)
        moveTo (selected);
        morphSerial = serial;
        morphSelected = selected;
    }
    else if (on && selected != morphSelected)
    {
        moveTo (selected);                      // a chip click jumps to that corner
        morphSelected = selected;
    }
    else if (! on && morphWasOn)
    {
        // Keep the sound: write the blend to the parameters, then let the audio thread drop it.
        if (! morphSkipCommit && uiCornersValid)
        {
            Patch p = getPatchFromParameters();
            morph::blend (uiCorners, raw[(size_t) idx (P::MorphX)]->load(), raw[(size_t) idx (P::MorphY)]->load(), p);
            for (const auto& spec : paramTable())
                if (spec.scope == Scope::Sound || spec.scope == Scope::Fx)
                    params[(size_t) idx (spec.index)]->setValueNotifyingHost (spec.normalise (p[spec.index]));
        }
        morphSkipCommit = false;
        morphRelease.store (true);
    }
    morphWasOn = on;
}

void VibeForgeProcessor::beginMorph (bool moveToSelected)
{
    // Start from where you are: the current variations, the corners saved with the set, or
    // (for a preset / restored sound) three dice rolls around it with A = the sound itself.
    const auto serial = ai->currentSerial();
    const int selected = ai->selected();
    if (soundFromAi && serial != 0 && ! ai->variants().empty())
    {
        const auto& v = ai->variants();
        morph::Corners c;
        for (size_t k = 0; k < 4; ++k)
            c.p[k] = v[std::min (k, v.size() - 1)].patch;
        publishCorners (c);
        if (moveToSelected)
        {
            const auto [x, y] = morph::cornerPosition (juce::jlimit (0, 3, selected));
            setParamFromUi (P::MorphX, x);
            setParamFromUi (P::MorphY, y);
        }
    }
    else if (! uiCornersValid)
    {
        morph::Corners c;
        c.p.fill (getPatchFromParameters());
        publishCorners (c);
        rollDice (0, true);
    }
    morphSerial = serial;
    morphSelected = selected;
    morphWasOn = true;
}

void VibeForgeProcessor::startMorph (float x, float y)
{
    if (laneEdit.lane >= 0)
        return;                                        // the corners are the main sound's; a lane sound is open in SOUND
    setParamFromUi (P::MorphX, juce::jlimit (0.0f, 1.0f, x));
    setParamFromUi (P::MorphY, juce::jlimit (0.0f, 1.0f, y));
    if (raw[(size_t) idx (P::MorphOn)]->load() < 0.5f)
    {
        setParamFromUi (P::MorphOn, 1.0f);
        beginMorph (false);
    }
}

void VibeForgeProcessor::applyPatchInternal (const Patch& p, bool resetMacros)
{
    Patch patch = p;
    if (resetMacros)
        for (int m = 0; m < kNumMacros; ++m)
            patch[P::MacroEnergy + m] = 0.5f;
    patch.clampAll();

    if (applier.request (patch))
        requestedPatch = patch;
    else
        queuedPatch = patch;     // latest wins; retried from the timer
}

void VibeForgeProcessor::setSample (std::shared_ptr<const SampleData> sample)
{
    {
        const juce::ScopedLock sl (sampleStateLock);
        uiSample = sample;
        // A sample loaded or cleared replaces a set's unreadable one (FIX-05). A restore's handover runs while the newest
        // restore's sample is still held (restoredSample engaged), so it keeps that set's.
        if (! restoredSample.has_value() && unreadableSample != nullptr)
        {
            unreadableSample.reset();
            ++unreadableChanges;
        }
    }
    if (sample == nullptr)
        sampleHandoff.requestClear();
    else
        sampleHandoff.publish (std::make_unique<SampleHolder> (SampleHolder { std::move (sample) }));
}

std::optional<VibeForgeProcessor::UnreadableSample> VibeForgeProcessor::getUnreadableSample() const
{
    const juce::ScopedLock sl (sampleStateLock);
    if (unreadableSample == nullptr)
        return std::nullopt;
    return UnreadableSample { unreadableSample->getStringAttribute ("name"), unreadableSample->getStringAttribute ("file") };
}

void VibeForgeProcessor::setDrumKit (const drums::KitParams& kit)
{
    kitHandoff.publish (std::make_unique<drums::KitParams> (kit));
}

void VibeForgeProcessor::previewAudio (const juce::AudioBuffer<float>& audio)
{
    previewStopRequested.store (false);
    auto clip = std::make_unique<PreviewClip>();
    clip->audio = audio;
    previewHandoff.publish (std::move (clip));
}

void VibeForgeProcessor::stopPreview()
{
    previewStopRequested.store (true);                      // the audio thread fades it out
}

void VibeForgeProcessor::triggerScene (motion::Scene s)
{
    const auto p = motion::triggerParam (s);
    if (raw[(size_t) idx (P::MotionPrint)]->load() >= 0.5f)
    {
        // A pulse: up now, back down in the timer after kPulseSeconds (one gesture).
        auto* prm = params[(size_t) idx (p)];
        const auto i = (size_t) s;
        if (uiPulseEnd[i] < 0.0)
            prm->beginChangeGesture();
        prm->setValueNotifyingHost (1.0f);
        uiPulseEnd[i] = juce::Time::getMillisecondCounterHiRes() + MotionEngine::kPulseSeconds * 1000.0;
    }
    else
        motion.fire (s);
}

juce::StringArray VibeForgeProcessor::missingPackContent() const
{
    juce::StringArray out;
    if (uiSeq.drums.missingKit.isNotEmpty()) out.add ("drum kit \"" + uiSeq.drums.missingKit + "\" (Classic plays instead)");
    if (uiSeq.missingGroove.isNotEmpty()) out.add ("groove \"" + uiSeq.missingGroove + "\" (plays without a groove)");
    return out;
}

void VibeForgeProcessor::resolveMissingPackContent()
{
    auto s = uiSeq;
    bool changed = false;
    if (s.drums.missingKit.isNotEmpty())
        if (const int k = drums::findKit (s.drums.missingKit); k >= 0)
        {
            s.drums.kit = (int16_t) k;
            s.drums.missingKit = {};
            changed = true;
        }
    if (s.missingGroove.isNotEmpty() && s.grooveIndex == -1)
        if (const int g = vibe::findGroove (s.missingGroove); g >= 0)
        {
            s.grooveIndex = (int16_t) g;
            s.groove = vibe::grooves()[(size_t) g].groove;
            s.missingGroove = {};
            changed = true;
        }
    if (changed)
        setSequencer (s);
}

void VibeForgeProcessor::setSequencer (const vibe::Sequencer& s, bool styleApplied)
{
    if (styleApplied)
        lastPatStyle = s.lanes[0].style;
    uiSeq = s;
    seqHandoff.publish (std::make_unique<vibe::Sequencer> (s));
    // The drum lane's kit (PF-042): its own, or Auto = the style's.
    const auto& snap = packs::current();
    const auto& kits = snap.kits;
    const int kit = s.drums.kit >= 0 && s.drums.kit < (int) kits.size() ? s.drums.kit : drums::autoKitFor (s.drums.style);
    // Again when a pack scan changed the kits: an edited pack kit keeps its index but not its sound.
    if ((kit != drumKitIndex || snap.generation != drumKitGeneration) && kit >= 0 && kit < (int) kits.size())
    {
        drumKitIndex = kit;
        drumKitGeneration = snap.generation;
        setDrumKit (kits[(size_t) kit].params);
    }
}

juce::String VibeForgeProcessor::applyLoop (const loops::Result& r)
{
    if (! r.ok)
        return r.error;
    const auto before = vibeState();
    auto s = uiSeq;
    const bool drumsFound = r.hasDrums && r.drums.enabled;
    if (drumsFound)
    {
        // The pattern replaces the grid (and any rolls or pattern lines); the lane keeps its kit, level, send and outputs.
        auto& d = s.drums;
        d.enabled = true;
        d.edited = true;
        d.length = r.drums.length;
        d.rate = -1;                                     // read on the 16th grid
        d.vel = r.drums.vel;
        d.roll = {};
        d.chance = vibe::drumRowsOf (100);
        for (auto& text : d.lineText) text.clear();
        d.lines = {};
        s.loopGroove = r.groove;
        s.grooveIndex = vibe::kLoopGroove;
        s.groove = r.groove;
        s.missingGroove = {};
    }
    if (r.hasChords)
    {
        s.numSlots = juce::jlimit (1, vibe::kMaxSlots, (int) r.chords.size());
        s.slotBeats = 4.0f;                              // one chord per bar
        s.slots = r.slots;
    }
    const auto m = vibe::mergeKeepingLocks (uiSeq, s);   // a locked drum lane stays; the groove and chord track are shared
    setParamFromUi (P::VibeJam, 0.0f);                   // the loop sets the groove, not Jam
    setSequencer (m.seq);
    setParamFromUi (P::VibeOn, 1.0f);                    // the groove and swing play with Vibe on
    if (drumsFound)
        setParamFromUi (P::PatSwing, r.swing);
    if (r.hasChords)
    {
        setParamFromUi (P::VibeKey, (float) r.key);
        setParamFromUi (P::VibeScale, (float) r.scale);
        setParamFromUi (P::PatSource, 1.0f);             // Chord Track
        setParamFromUi (P::PatOn, 1.0f);
    }
    const auto step = recordVibeStep ("Extract groove and chords", before);
    reportLanes (vibe::describeChange ("Extract", m) + ": " + r.summary, step);   // the toast with Undo (SAMPLE shows no other)
    return r.summary;
}

void VibeForgeProcessor::updateControllerProfile()
{
    // Any thread (atomics only). An offline render keeps the profile it started with.
    if (isNonRealtime())
        return;
    const auto played = controller::fromSpan (spanLow.load(), spanHigh.load());
    const auto known = controller::wider ((controller::Profile) savedAutoProfile.load(), hardware.detected());
    const auto resolved = controller::effective (0, known, played);
    autoProfile.store ((int) resolved);
    const bool fit = raw[(size_t) idx (P::ControllerZone)]->load() > 0.5f;
    const auto profile = fit ? controller::effective ((int) std::lround (raw[(size_t) idx (P::ControllerKeys)]->load()), known, played)
                             : controller::Profile::Unknown;
    const auto range = controller::voicingRange (profile);
    activeProfile.store ((int) profile);
    voicingRange.store (range.lo | range.hi << 8);
}

void VibeForgeProcessor::updateLatency()
{
    // The effects' delay plus the voices' at the Quality they play: HQ when the host renders offline with HQ Offline on.
    // Offline as prepareToPlay saw it (the VST3 / AU wrappers set it before), so a host that only flags offline per block
    // never sees the latency move mid-render. Summed fractional, rounded once (FIX-02). Message thread / prepare: hosts
    // take latency changes from there.
    const bool offlineHq = preparedOffline.load() && raw[(size_t) idx (P::QualityOfflineHq)]->load() >= 0.5f;
    const int quality = offlineHq ? 2 : juce::jlimit (0, 2, (int) std::lround (raw[(size_t) idx (P::Quality)]->load()));
    if (reportedQuality.exchange (quality) == quality)
        return;
    setLatencySamples ((int) std::lround (effectsDelay.load() + voiceDelay[(size_t) quality].load()));
}

void VibeForgeProcessor::adoptRestoredMorph (const std::optional<morph::Corners>& restoredCorners)
{
    if (restoredCorners.has_value())
        publishCorners (*restoredCorners);
    else
    {
        uiCornersValid = false;
        morphHandoff.requestClear();
        const juce::ScopedLock sl (stateStringsLock);
        snapCorners.reset();
    }
    morphWasOn = raw[(size_t) idx (P::MorphOn)]->load() >= 0.5f;
    morphSkipCommit = false;
    morphSerial = ai->currentSerial();
    morphSelected = ai->selected();
    soundFromAi = false;
    if (! morphWasOn)
        morphRelease.store (true);       // a hold from before the restore ends now
}

void VibeForgeProcessor::onMessageThread (std::function<void (VibeForgeProcessor&)> work)
{
    if (juce::MessageManager::existsAndIsCurrentThread())
    {
        runRestoreJobs();                            // an older restore's queued work first: this newer one lands last
        work (*this);
        return;
    }
    uint64_t id;
    {
        const juce::ScopedLock sl (restoreJobsLock);
        id = ++restoreJobIds;
        restoreJobs.push_back ({ id, std::move (work) });
        ++restoresInFlight;
    }
    const bool posted = juce::MessageManager::callAsync ([weak = juce::WeakReference<VibeForgeProcessor> (this)]
    {
        if (auto* self = weak.get())
            self->runRestoreJobs();
    });
    if (! posted)
    {
        // The message thread is going away: this work never runs (the snapshots stay live).
        const juce::ScopedLock sl (restoreJobsLock);
        if (const auto it = std::find_if (restoreJobs.begin(), restoreJobs.end(), [id] (const RestoreJob& j) { return j.id == id; });
            it != restoreJobs.end())
        {
            restoreJobs.erase (it);
            --restoresInFlight;
        }
    }
}

void VibeForgeProcessor::runRestoreJobs()
{
    for (;;)
    {
        RestoreJob job;
        {
            const juce::ScopedLock sl (restoreJobsLock);
            if (restoreJobs.empty())
                return;
            job = std::move (restoreJobs.front());
            restoreJobs.pop_front();
        }
        job.work (*this);
        --restoresInFlight;
    }
}

void VibeForgeProcessor::setLanePattern (int lane, const vibe::Pattern& p)
{
    auto s = uiSeq;
    s.lanes[(size_t) juce::jlimit (0, vibe::kLanes - 1, lane)] = p;
    setSequencer (s);
}

//==============================================================================
// VIBE undo / redo and lane locks (SEQ-1)
vibe::VibeState VibeForgeProcessor::vibeState() const
{
    vibe::VibeState v;
    v.seq = uiSeq;
    const auto& ps = vibe::vibeParams();
    v.params.reserve (ps.size());
    for (auto p : ps)
        v.params.push_back (raw[(size_t) idx (p)]->load());
    // The lanes' sounds are part of a step; the solo and the selected lane (the keys) are not, as in a mixer (SEQ-2).
    v.sounds = uiLaneSounds;
    v.sounds.solo = {};
    v.sounds.keys = vibe::kMainKeys;
    return v;
}

void VibeForgeProcessor::editSequencer (const vibe::Sequencer& s, const juce::String& step, bool styleApplied)
{
    const auto before = vibeState();
    setSequencer (s, styleApplied);
    recordVibeStep (step, before);
}

uint32_t VibeForgeProcessor::recordVibeStep (const juce::String& step, const vibe::VibeState& before)
{
    return vibeUndo.record (step, before, vibeState());
}

void VibeForgeProcessor::restoreVibe (const vibe::History::Restore& r)
{
    // Only the parameters the step changed (a knob turned since stays), then the lanes: the restored Chords grid wins over
    // the style parameter (they were set together).
    const auto& ps = vibe::vibeParams();
    for (size_t i = 0; i < ps.size() && i < r.touch.size() && i < r.state.params.size(); ++i)
        if (r.touch[i])
            setParamFromUi (ps[i], r.state.params[i]);
    setSequencer (r.state.seq, true);
    auto sounds = r.state.sounds;
    sounds.solo = uiLaneSounds.solo;
    sounds.keys = uiLaneSounds.keys;
    setLaneSounds (sounds);
    // Jam takes the restored lanes as they are: it plans again only when the sound, genre or tempo changes next.
    jamWasOn = raw[(size_t) idx (P::VibeJam)]->load() >= 0.5f;
    lastJam = jamContext();
    resolveMissingPackContent();                     // a kit or groove installed since the step was taken
}

//==============================================================================
// Lane sounds (SEQ-2, spec 2026-10-14 §4.2)
void VibeForgeProcessor::publishLaneSounds()
{
    auto mix = std::make_unique<vibe::LaneMix> (vibe::makeMix (uiLaneSounds, laneSoundVersions, laneSoundSerials));
    if (laneEdit.lane >= 0)
    {
        mix->editLane = (int8_t) laneEdit.lane;
        mix->editLive = laneEdit.stage == LaneEdit::Stage::Live;
        mix->held = laneEdit.held;
    }
    mix->publishSerial = ++mixPublished;
    laneMixHandoff.publish (std::move (mix));
    const juce::ScopedLock sl (stateStringsLock);
    snapLaneSounds = uiLaneSounds;
}

void VibeForgeProcessor::setLaneSounds (const vibe::LaneSounds& in)
{
    auto s = in;
    // The lane being edited in SOUND keeps its sound until Done or Cancel: the parameters hold it (SEQ-3). Its level and
    // pan still move (review I3).
    if (laneEdit.lane >= 0)
    {
        auto& l = s.lanes[(size_t) laneEdit.lane];
        const auto& held = uiLaneSounds.lanes[(size_t) laneEdit.lane];
        l.own = held.own;
        l.patch = held.patch;
        l.name = held.name;
        l.role = held.role;
        l.presetFile = held.presetFile;
    }
    // A part fades over to a new sound: its version changes with the sound, not with level, pan, a name or (SEQ-3) its
    // macros alone - then its serial changes and the part glides there.
    for (size_t i = 0; i < (size_t) vibe::kLanes; ++i)
    {
        const auto& a = s.lanes[i];
        const auto& b = uiLaneSounds.lanes[i];
        const bool patchChanged = a.own && a.patch.v != b.patch.v;
        if (a.own != b.own || (patchChanged && ! vibe::differsInMacrosOnly (a.patch, b.patch)))
            ++laneSoundVersions[i];
        if (a.own != b.own || patchChanged)
            ++laneSoundSerials[i];
    }
    uiLaneSounds = s;
    publishLaneSounds();
}

void VibeForgeProcessor::setLaneSound (int lane, const vibe::LaneSound& sound, const juce::String& step)
{
    lane = juce::jlimit (0, vibe::kLanes - 1, lane);
    const auto before = vibeState();
    auto s = uiLaneSounds;
    auto& l = s.lanes[(size_t) lane];
    const auto old = l;
    l = sound;
    l.patch = sound.own ? vibe::laneSoundPatch (sound.patch) : Patch::defaults();
    l.level = juce::jlimit (0.0f, 2.0f, l.level);
    l.pan = juce::jlimit (-1.0f, 1.0f, l.pan);
    if (l.own && lane != laneEdit.lane && (! old.own || (l.patch.v != old.patch.v && ! vibe::differsInMacrosOnly (l.patch, old.patch))))
        noteRecent (l);                                // a new sound, not a quick control (SEQ-3's recent list)
    setLaneSounds (s);
    recordVibeStep (step, before);
}

void VibeForgeProcessor::noteRecent (const vibe::LaneSound& s)
{
    recentSounds.erase (std::remove_if (recentSounds.begin(), recentSounds.end(),
                                        [&s] (const vibe::LaneSound& r) { return r.name == s.name && r.patch.v == s.patch.v; }),
                        recentSounds.end());
    recentSounds.insert (recentSounds.begin(), s);
    if (recentSounds.size() > 6)
        recentSounds.resize (6);
}

void VibeForgeProcessor::setLaneSolo (int laneOrDrums, bool on)
{
    auto s = uiLaneSounds;
    s.solo[(size_t) juce::jlimit (0, vibe::kDrumsLane, laneOrDrums)] = on;
    if (s.solo != uiLaneSounds.solo)
        setLaneSounds (s);
}

void VibeForgeProcessor::setKeysLane (int laneOrDrums)
{
    auto s = uiLaneSounds;
    s.keys = juce::jlimit (vibe::kMainKeys, vibe::kDrumsLane, laneOrDrums);
    if (s.keys != uiLaneSounds.keys)
        setLaneSounds (s);
}

vibe::LaneSound VibeForgeProcessor::laneSoundFromMain() const
{
    vibe::LaneSound l;
    l.own = true;
    if (laneEdit.lane >= 0)
    {
        // A lane is being edited in SOUND: the main sound is the one held meanwhile (SEQ-3).
        l.patch = vibe::laneSoundPatch (laneEdit.held);
        l.name = laneEdit.mainName;
        l.presetFile = laneEdit.mainFile.getFullPathName();
        l.role = roleInfo()[(size_t) laneEdit.mainRole].key;
        return l;
    }
    l.patch = vibe::laneSoundPatch (soundAsHeard().patch);    // what you hear: a sound still fading in, learned controls (M7)
    l.name = currentPresetName;
    l.presetFile = currentPresetFile.getFullPathName();
    l.role = roleInfo()[(size_t) ai->soundRole()].key;
    return l;
}

//==============================================================================
// The Sound menu, quick controls and Edit in SOUND (SEQ-3, spec 2026-10-14 §4.3)
namespace
{
    // The engine a new lane sound plays on: the set's (as the browser previews and the generator do).
    float setEngine (const Patch& mainSound) { return mainSound[P::EngineVersion]; }
}

vibe::LaneSound VibeForgeProcessor::laneSoundFromPreset (const juce::File& file) const
{
    vibe::LaneSound l;
    const auto d = presets::load (file);
    if (! d.has_value())
        return l;
    auto p = d->patch;
    p[P::EngineVersion] = laneEdit.lane >= 0 ? setEngine (laneEdit.held) : raw[(size_t) idx (P::EngineVersion)]->load();
    l.own = true;
    l.patch = vibe::laneSoundPatch (p);
    l.name = d->info.name;
    l.role = d->info.role;
    l.presetFile = file.getFullPathName();
    return l;
}

void VibeForgeProcessor::startLaneJob (std::vector<LaneJobItem> items, const juce::String& step)
{
    if (items.empty() || laneJob.running)
        return;
    const int serial = ++laneJob.serial;
    auto result = std::make_shared<LaneJobResult>();
    result->respectLocks = step == "Sounds for this vibe";
    laneJob.running = true;
    laneJob.step = step;
    laneJob.result = result;
    laneJob.status = "Making " + vibe::laneSlotName (items.front().lane).toLowerCase() + "...";
    AiService::pool().addJob ([weak = juce::WeakReference<VibeForgeProcessor> (this), jobItems = std::move (items), result, serial]
    {
        for (size_t n = 0; n < jobItems.size() && ! result->cancel.load(); ++n)
        {
            const auto& it = jobItems[n];
            if (n > 0)
                juce::MessageManager::callAsync ([weak, serial, lane = it.lane]
                {
                    if (auto* self = weak.get(); self != nullptr && self->laneJob.serial == serial && self->laneJob.running)
                        self->laneJob.status = "Making " + vibe::laneSlotName (lane).toLowerCase() + "...";
                });
            AiService::Request req;
            req.prompt = it.prompt;
            req.current = it.current;
            req.hasCurrentSound = it.hasSound;
            req.currentSummary = it.summary;
            req.currentRole = it.role;                      // "darker" on the Bass lane tweaks a bass (review I4)
            req.seed = it.seed;
            const auto r = AiService::run (req, &result->cancel);
            if (r.variants.empty())
                continue;
            const auto& g = r.variants.front();
            auto p = g.patch;
            p[P::EngineVersion] = it.current[P::EngineVersion];
            for (int m = 0; m < kNumMacros; ++m)            // a new sound starts with its macros centred (as on SOUND); a
                p[P::MacroEnergy + m] = r.tweak ? it.current[P::MacroEnergy + m] : 0.5f;   // tweak keeps the lane's
            vibe::LaneSound l;
            l.own = true;
            l.patch = vibe::laneSoundPatch (p);
            l.name = g.name;
            l.role = roleInfo()[(size_t) g.role].key;
            result->sounds.push_back ({ it.lane, std::move (l) });
        }
        result->done.store (true, std::memory_order_release);
        juce::MessageManager::callAsync ([weak, serial]
        {
            if (auto* self = weak.get())
                self->finishLaneJob (serial);
        });
    });
}

void VibeForgeProcessor::cancelLaneJob()
{
    if (! laneJob.running)
        return;
    if (laneJob.result != nullptr)
        laneJob.result->cancel.store (true);
    ++laneJob.serial;                                  // its message-thread step finds a newer serial and does nothing
    laneJob.running = false;
    laneJob.status = {};
    laneJob.result = nullptr;
}

void VibeForgeProcessor::finishLaneJob (int serial)
{
    if (serial != laneJob.serial || ! laneJob.running || laneJob.result == nullptr || ! laneJob.result->done.load (std::memory_order_acquire))
        return;
    const auto result = laneJob.result;
    const auto step = laneJob.step;
    laneJob.running = false;
    laneJob.status = {};
    laneJob.result = nullptr;

    // One undo step for all of it. Sounds for this vibe keeps a lane locked meanwhile; Generate is your own edit (a lock
    // does not block it). The lanes keep their level and pan.
    const auto before = vibeState();
    auto s = uiLaneSounds;
    juce::StringArray made, kept;
    for (const auto& [lane, sound] : result->sounds)
    {
        const auto name = vibe::laneSlotName (lane);
        if ((result->respectLocks && uiSeq.locked[(size_t) lane]) || lane == laneEdit.lane)
        {
            kept.add (name);
            continue;
        }
        auto l = sound;
        l.level = s.lanes[(size_t) lane].level;
        l.pan = s.lanes[(size_t) lane].pan;
        s.lanes[(size_t) lane] = l;
        noteRecent (l);
        made.add (name + " (" + l.name + ")");
    }
    setLaneSounds (s);
    const auto id = recordVibeStep (step, before);
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    juce::String text = step + ": " + (made.isEmpty() ? juce::String ("no new sound") : made.joinIntoString (", "));
    if (! kept.isEmpty())
        text << dot << "kept " << kept.joinIntoString (", ");
    reportLanes (text, id);
}

void VibeForgeProcessor::generateLaneSound (int lane, const juce::String& text)
{
    lane = juce::jlimit (0, vibe::kLanes - 1, lane);
    const auto& l = uiLaneSounds.lanes[(size_t) lane];
    LaneJobItem it;
    it.lane = lane;
    it.hasSound = l.own;                                       // "darker" tweaks the lane's own sound
    it.prompt = vibe::lanePrompt (lane, text, l.own);
    it.summary = l.own ? l.name : juce::String();
    const int role = StyleCatalog::roleIndex (l.own && l.role.isNotEmpty() ? l.role : vibe::laneRoleWord (lane));
    it.role = role >= 0 ? (Role) role : Role::Lead;
    it.current = l.own ? l.patch : Patch::defaults();
    it.current[P::EngineVersion] = laneEdit.lane >= 0 ? setEngine (laneEdit.held) : raw[(size_t) idx (P::EngineVersion)]->load();
    it.seed = (uint32_t) it.prompt.hashCode() * 2654435761u + juce::Time::getMillisecondCounter();   // another one each time
    startLaneJob ({ it }, vibe::laneSlotName (lane) + " sound");
}

void VibeForgeProcessor::makeSoundsForVibe (const juce::String& description)
{
    std::vector<LaneJobItem> items;
    const float engineNow = laneEdit.lane >= 0 ? setEngine (laneEdit.held) : raw[(size_t) idx (P::EngineVersion)]->load();
    for (int lane = 1; lane < vibe::kLanes; ++lane)           // Bass, Arp and Free: the Chords lane keeps the main sound
    {
        const auto& ls = uiSeq.settings[(size_t) lane];
        if (! ls.enabled || ls.output == vibe::LaneOutput::MidiOut || uiSeq.locked[(size_t) lane] || lane == laneEdit.lane)
            continue;
        LaneJobItem it;
        it.lane = lane;
        it.prompt = vibe::lanePrompt (lane, description, false);
        const int role = StyleCatalog::roleIndex (vibe::laneRoleWord (lane));
        it.role = role >= 0 ? (Role) role : Role::Lead;
        it.current = Patch::defaults();
        it.current[P::EngineVersion] = engineNow;
        // Another set of sounds on each press (review M9).
        it.seed = (uint32_t) it.prompt.hashCode() * 2654435761u + juce::Time::getMillisecondCounter() + (uint32_t) lane;
        items.push_back (std::move (it));
    }
    startLaneJob (std::move (items), "Sounds for this vibe");
}

#if VIBEFORGE_TESTS
void VibeForgeProcessor::runLaneJobForTests()
{
    if (laneJob.result == nullptr)
        return;
    const auto until = juce::Time::getMillisecondCounter() + 120000;
    while (! laneJob.result->done.load() && juce::Time::getMillisecondCounter() < until)
        juce::Thread::sleep (2);
    finishLaneJob (laneJob.serial);                    // the worker's message-thread step (no message loop runs in tests)
}
#endif

void VibeForgeProcessor::updateEditSnap()
{
    EditSnap e;
    if (laneEdit.lane >= 0)
    {
        e.lane = laneEdit.lane;
        e.held = laneEdit.held;
        e.fromParams = laneEdit.stage == LaneEdit::Stage::Live;
        e.sound = laneEdit.stage == LaneEdit::Stage::Leaving ? laneEdit.result
                : laneEdit.stage == LaneEdit::Stage::Live ? editedLaneSound() : laneEdit.before;
    }
    const juce::ScopedLock sl (stateStringsLock);
    snapEdit = e;
}

void VibeForgeProcessor::writeLaneSoundParams (const Patch& p)
{
    // Each to exactly its value: the normalised value whose round trip lands on it (a float normalised and back can move
    // a step), so Done and Cancel leave the main sound bit-equal (SEQ-3). The host ignores a change of a step or less: such
    // a parameter is moved away first.
    for (int n = 0; n < numLaneSoundIdx; ++n)
    {
        const auto i = (size_t) laneSoundIdx[(size_t) n];
        const float want = p.v[i];
        if (juce::exactlyEqual (raw[i]->load(), want))
            continue;
        auto* prm = params[i];
        auto lands = [prm] (float norm) { return prm->convertFrom0to1 (prm->convertTo0to1 (prm->convertFrom0to1 (norm))); };
        float norm = prm->convertTo0to1 (want), up = norm, down = norm;
        for (int s = 0; s < 8 && ! juce::exactlyEqual (lands (norm), want); ++s)
        {
            up = std::nextafter (up, 2.0f);
            down = std::nextafter (down, -1.0f);
            if (juce::exactlyEqual (lands (up), want)) norm = up;
            else if (juce::exactlyEqual (lands (down), want)) norm = down;
        }
        prm->setValueNotifyingHost (norm);
        if (! juce::exactlyEqual (raw[i]->load(), want))
        {
            prm->setValueNotifyingHost (norm < 0.5f ? 1.0f : 0.0f);
            prm->setValueNotifyingHost (norm);
        }
    }
}

vibe::LaneSound VibeForgeProcessor::editedLaneSound() const
{
    if (laneEdit.lane < 0)
        return {};
    if (laneEdit.stage == LaneEdit::Stage::Entering)
        return laneEdit.before;                                // the parameters do not hold it yet
    if (laneEdit.stage == LaneEdit::Stage::Leaving)
        return laneEdit.result;
    auto l = uiLaneSounds.lanes[(size_t) laneEdit.lane];       // its level and pan as they are now
    l.own = true;
    l.patch = vibe::laneSoundPatch (soundAsHeard().patch);     // a sound still loading into it included
    // A preset or a generated sound loaded since: its name, role and file.
    if (ai->currentSoundName() != laneEdit.laneAiName)
    {
        l.name = ai->currentSoundName();
        l.role = roleInfo()[(size_t) ai->soundRole()].key;
        l.presetFile = currentPresetName == l.name ? currentPresetFile.getFullPathName() : juce::String();
    }
    return l;
}

bool VibeForgeProcessor::beginLaneEdit (int lane, juce::String* whyNot)
{
    auto refuse = [whyNot] (const juce::String& why) { if (whyNot != nullptr) *whyNot = why; return false; };
    if (lane < 0 || lane >= vibe::kLanes)
        return refuse ("Only the Chords, Bass, Arp and Free lanes have sounds to edit in SOUND");
    const auto name = vibe::laneSlotName (lane);
    if (laneEdit.lane >= 0)
        return refuse ("The " + vibe::laneSlotName (laneEdit.lane) + " sound is open in SOUND - Done or Cancel first");
    if (! uiLaneSounds.lanes[(size_t) lane].own)
        return refuse (name + " plays the main sound: edit it on the SOUND page, or give the lane its own sound first");
    if (raw[(size_t) idx (P::MorphOn)]->load() >= 0.5f)
        return refuse ("Switch Morph off first: SOUND is playing a blend of the morph corners");
    if (applier.busy() || queuedPatch.has_value() || ai->isBusy())
        return refuse ("A sound is still loading - try again in a moment");

    // The main sound is held first: the audio thread plays this copy from its next block. The next timer tick puts the
    // lane's sound into the parameters (stepLaneEdit).
    laneEdit = {};
    laneEdit.lane = lane;
    laneEdit.stage = LaneEdit::Stage::Entering;
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
        laneEdit.held.v[i] = raw[i]->load();
    laneEdit.before = uiLaneSounds.lanes[(size_t) lane];
    laneEdit.mainName = currentPresetName;
    laneEdit.mainFile = currentPresetFile;
    laneEdit.mainAiName = ai->currentSoundName();
    laneEdit.mainPrompt = ai->lastPrompt();
    laneEdit.mainRole = ai->soundRole();
    laneEdit.mainGenre = ai->soundGenre();
    laneEditWait = 0;
    publishLaneSounds();
    updateEditSnap();
    return true;
}

bool VibeForgeProcessor::endLaneEdit (bool keep, juce::String* whyNot)
{
    auto refuse = [whyNot] (const juce::String& why) { if (whyNot != nullptr) *whyNot = why; return false; };
    if (laneEdit.lane < 0 || laneEdit.stage == LaneEdit::Stage::Leaving)
        return refuse ("No lane sound is open in SOUND");
    if (ai->isBusy())
        return refuse ("A sound is being made for the " + vibe::laneSlotName (laneEdit.lane) + " lane - Done or Cancel when it is in");
    if (laneEdit.stage == LaneEdit::Stage::Entering)
    {
        laneEdit = {};                                         // the parameters were not written yet: nothing to put back
        publishLaneSounds();
        updateEditSnap();
        return true;
    }
    laneEdit.keep = keep;
    laneEdit.result = keep ? editedLaneSound() : laneEdit.before;
    // What the lane gets includes a sound still on its way in (above); it must not land on the main sound after this. The
    // part has not played it yet: it fades over to it rather than gliding from another sound (review M3).
    laneEdit.resultArriving = keep && (applier.busy() || queuedPatch.has_value());
    queuedPatch.reset();
    applier.cancel();
    laneEdit.stage = LaneEdit::Stage::Leaving;                 // the part keeps what it plays; the next tick puts main back
    laneEditWait = 0;
    publishLaneSounds();
    updateEditSnap();
    return true;
}

void VibeForgeProcessor::stepLaneEdit()
{
    if (laneEdit.stage != LaneEdit::Stage::Entering && laneEdit.stage != LaneEdit::Stage::Leaving)
        return;
    if (restoresInFlight.load() > 0)
        return;                                        // a restored state ends the edit itself: nothing may overwrite it
    // Parameters change only once the audio thread plays the held main sound (or none runs: a few ticks without it).
    if (mixSeen.load (std::memory_order_acquire) != mixPublished && ++laneEditWait < 8)
        return;
    const int lane = laneEdit.lane;
    if (laneEdit.stage == LaneEdit::Stage::Entering)
    {
        // SOUND, MOD and FX show the lane's sound now; the prompt bar, presets and Reroll work on it, Jam waits.
        const auto& l = laneEdit.before;
        writeLaneSoundParams (l.patch);
        currentPresetName = l.name.isNotEmpty() ? l.name : juce::String ("Own sound");
        currentPresetFile = juce::File (l.presetFile);
        const int role = StyleCatalog::roleIndex (l.role.isNotEmpty() ? l.role : vibe::laneRoleWord (lane));
        ai->noteSoundLoaded (currentPresetName, currentPresetName, role >= 0 ? (Role) role : Role::Lead, {}, laneEdit.mainGenre);
        laneEdit.laneAiName = ai->currentSoundName();
        laneEdit.stage = LaneEdit::Stage::Live;
        publishLaneSounds();
        updateEditSnap();
        return;
    }

    // Leaving: the main sound's parameters back exactly, its name and what the AI knows of it; then the lane gets the
    // edited sound (Done: one undo step; its part glides there from what it played) or its old one again (Cancel: a fade).
    // A learned control moved just now reaches the parameters first, so it is the lane's, not the main sound's (review M4).
    mirrorControlLayer();
    if (raw[(size_t) idx (P::MorphOn)]->load() >= 0.5f)
    {
        morphSkipCommit = true;                                // Morph switched on while editing: off, nothing kept
        morphRelease.store (true);
        setParamFromUi (P::MorphOn, 0.0f);
    }
    writeLaneSoundParams (laneEdit.held);
    currentPresetName = laneEdit.mainName;
    currentPresetFile = laneEdit.mainFile;
    // The AI's sound takes the header's name (a sound saved under a new name keeps it and its file: the editor follows the
    // AI's name when it changes); a fresh instance's stays empty.
    const auto aiName = laneEdit.mainAiName.isNotEmpty() ? laneEdit.mainName : juce::String();
    ai->noteSoundLoaded (aiName, aiName, laneEdit.mainRole, laneEdit.mainPrompt, laneEdit.mainGenre);
    const auto e = laneEdit;
    const auto before = vibeState();
    laneEdit = {};
    auto result = e.result;                            // the lane's level and pan as they are now (they moved freely)
    result.level = uiLaneSounds.lanes[(size_t) lane].level;
    result.pan = uiLaneSounds.lanes[(size_t) lane].pan;
    uiLaneSounds.lanes[(size_t) lane] = result;
    ++laneSoundSerials[(size_t) lane];
    if (! e.keep || e.resultArriving)
        ++laneSoundVersions[(size_t) lane];
    publishLaneSounds();
    updateEditSnap();
    if (e.keep)
    {
        noteRecent (e.result);
        recordVibeStep ("Edit " + vibe::laneSlotName (lane) + " sound", before);
    }
    jamWasOn = raw[(size_t) idx (P::VibeJam)]->load() >= 0.5f;   // Jam takes up from here, with the main sound
    lastJam = jamContext();
}

bool VibeForgeProcessor::undoVibe()
{
    if (laneEdit.lane >= 0)
        return false;                                  // a lane sound is open in SOUND: Done or Cancel first (SEQ-3)
    const auto r = vibeUndo.undo (vibeState());
    if (! r.has_value())
        return false;
    restoreVibe (*r);
    return true;
}

bool VibeForgeProcessor::redoVibe()
{
    if (laneEdit.lane >= 0)
        return false;
    const auto r = vibeUndo.redo (vibeState());
    if (! r.has_value())
        return false;
    restoreVibe (*r);
    return true;
}

bool VibeForgeProcessor::undoVibeStep (uint32_t id)
{
    return id != 0 && vibeUndo.topId() == id && undoVibe();
}

void VibeForgeProcessor::reportLanes (const juce::String& text, uint32_t step)
{
    laneNote.text = text;
    laneNote.step = step;
    ++laneNote.serial;
}

void VibeForgeProcessor::setChordsStyle (int style)
{
    const auto before = vibeState();
    style = juce::jlimit (0, vibe::numStyles() - 1, style);
    setParamFromUi (P::PatStyle, (float) style);
    auto s = uiSeq;
    s.lanes[0] = vibe::makeStyle (style);           // now, not on the next timer tick: the step holds the new grid
    setSequencer (s, true);
    recordVibeStep ("Chords style", before);
}

theory::VibeDescription VibeForgeProcessor::applyVibeDescription (const juce::String& text)
{
    const auto d = theory::describeVibe (text, (uint32_t) text.hashCode());
    const auto before = vibeState();
    const bool chordsLocked = uiSeq.locked[0];
    setParamFromUi (P::VibeOn, 1.0f);
    setParamFromUi (P::VibeKey, (float) d.key);
    setParamFromUi (P::VibeScale, (float) (int) d.scale);
    setParamFromUi (P::VibeChords, (float) d.chordMode);
    setParamFromUi (P::VibeVoicing, (float) (int) d.voicing);
    if (d.patternStyle >= 0)
    {
        if (! chordsLocked)                          // the style parameter would regenerate a locked Chords lane
            setParamFromUi (P::PatStyle, (float) d.patternStyle);
        setParamFromUi (P::PatRate, (float) d.rate);
        setParamFromUi (P::PatSwing, d.swing);
        setParamFromUi (P::PatSource, (float) d.source);
        setParamFromUi (P::PatOn, 1.0f);
    }
    // The pattern becomes the Chords lane and its chord track the shared one (as loadVibePattern), unless locked.
    auto incoming = uiSeq;
    incoming.lanes[0] = d.pattern;
    incoming.numSlots = d.pattern.numSlots;
    incoming.slotBeats = d.pattern.slotBeats;
    incoming.slots = d.pattern.slots;
    incoming.seed = d.pattern.seed;
    const auto m = vibe::mergeKeepingLocks (uiSeq, incoming);
    setSequencer (m.seq, true);
    vibeText = text;
    const auto step = recordVibeStep ("Set vibe", before);
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    reportLanes (vibe::describeChange ("Set vibe", m)
                 + (d.patternStyle >= 0 ? juce::String (" - hold a key to hear it")
                                        : " - white keys play the chords of " + d.summary.upToFirstOccurrenceOf (dot, false, false)),
                 step);
    return d;
}

void VibeForgeProcessor::loadVibe (const Patch& withVibe, const vibe::Sequencer* lanes, const juce::String& description,
                                   const vibe::LaneSounds* sounds)
{
    cancelLaneJob();                                 // sounds still being made belong to the vibe before (SEQ-3 review I1)
    const auto before = vibeState();
    const bool chordsLocked = uiSeq.locked[0];
    for (auto p : vibe::vibeParams())
        if (! (p == P::PatStyle && chordsLocked))    // the style parameter would regenerate a locked Chords lane
            setParamFromUi (p, withVibe[p]);
    std::optional<vibe::Merge> m;
    if (lanes != nullptr)
    {
        m = vibe::mergeKeepingLocks (uiSeq, *lanes);
        setSequencer (m->seq, true);
        holdJam();                                   // the sound loading with it must not make Jam re-plan them
    }
    if (sounds != nullptr)
    {
        auto merged = uiLaneSounds;
        for (size_t i = 0; i < (size_t) vibe::kLanes; ++i)
            if (! uiSeq.locked[i])
                merged.lanes[i] = sounds->lanes[i];
        setLaneSounds (merged);
    }
    if (description.isNotEmpty())
        vibeText = description;
    const auto step = recordVibeStep ("Load vibe", before);
    if (m.has_value())
        reportLanes (vibe::describeChange ("Load vibe", *m), step);
}

jam::Context VibeForgeProcessor::jamContext() const
{
    return { ai->soundRole(), ai->soundGenre(), transport.bpm, raw[(size_t) idx (P::AmpA)]->load(),
             (int) raw[(size_t) idx (P::PatRate)]->load() };
}

void VibeForgeProcessor::loadVibePattern (const vibe::Pattern& p)
{
    auto s = uiSeq;
    s.lanes[0] = p;
    s.numSlots = p.numSlots;
    s.slotBeats = p.slotBeats;
    s.slots = p.slots;
    s.seed = p.seed;
    setSequencer (s, true);
}

void VibeForgeProcessor::updateJam()
{
    const bool on = raw[(size_t) idx (P::VibeJam)]->load() >= 0.5f;
    if (! on)
    {
        jamWasOn = false;
        return;
    }
    const bool switchedOn = ! jamWasOn;
    const auto ctx = jamContext();
    if (juce::Time::getMillisecondCounter() < jamSettleUntil.load() && (jamWasOn || jamRestoredOn.load()))
    {
        // A set / preset was just restored (its sound and tempo arrive asynchronously): keep the lanes and the Vibe /
        // pattern switches it was saved with (a set with Jam on and the pattern off stays that way), and only start
        // following changes after that.
        jamWasOn = true;
        lastJam = ctx;
        return;
    }

    auto setParam = [this] (P id, float v)
    {
        if (std::abs (raw[(size_t) idx (id)]->load() - v) > 1.0e-4f)
            params[(size_t) idx (id)]->setValueNotifyingHost (paramTable()[(size_t) idx (id)].normalise (v));
    };
    if (! jamWasOn)
    {
        // Jam needs Vibe, the pattern and one-finger chords; held keys drive it.
        setParam (P::VibeOn, 1.0f);
        setParam (P::PatOn, 1.0f);
        setParam (P::PatSource, 0.0f);
        if (raw[(size_t) idx (P::VibeChords)]->load() < 0.5f)
            setParam (P::VibeChords, 2.0f);
    }
    if (jamWasOn && ctx == lastJam)
        return;
    jamWasOn = true;
    lastJam = ctx;

    // What Jam plans is one undo step (its switch-on settings above stay: Jam is still on after an undo); locked lanes stay.
    const auto before = vibeState();
    auto planned = uiSeq;
    const auto result = jam::configure (planned, ctx);
    if (switchedOn)
        planned.drums.enabled = true;              // Jam is a small groovebox: its drums start with it
    const auto m = vibe::mergeKeepingLocks (uiSeq, planned);
    lastPatStyle = m.seq.lanes[0].style;           // the Chords lane follows the style parameter
    setParam (P::PatStyle, (float) m.seq.lanes[0].style);
    setSequencer (m.seq, true);
    jamText = result.summary;
    if (std::any_of (m.kept.begin(), m.kept.end(), [] (bool k) { return k; }))
    {
        juce::StringArray kept;
        for (int slot = 0; slot < vibe::kLaneSlots; ++slot)
            if (m.kept[(size_t) slot])
                kept.add (vibe::laneSlotName (slot));
        jamText << juce::String::fromUTF8 (" \xc2\xb7 locked: ") << kept.joinIntoString (", ");
    }
    ++jamCount;
    const auto step = recordVibeStep ("Jam", before);
    if (m.changed != vibe::LaneMask {} || m.kept != vibe::LaneMask {} || m.chordTrack)
        reportLanes (vibe::describeChange ("Jam", m), step);
}

void VibeForgeProcessor::mirrorControlLayer()
{
    const double now = juce::Time::getMillisecondCounterHiRes();

    for (size_t i = 0; i < (size_t) kNumParams; ++i)
    {
        const auto s = control.seq[i].load (std::memory_order_acquire);
        if (s != control.mirrored[i].load (std::memory_order_relaxed))
        {
            if (! inGesture[i])
            {
                params[i]->beginChangeGesture();
                inGesture[i] = true;
            }
            params[i]->setValueNotifyingHost (paramTable()[i].normalise (control.value[i].load (std::memory_order_relaxed)));
            control.mirrored[i].store (s, std::memory_order_release);
            lastMoveMs[i] = now;
        }
        else if (inGesture[i] && now - lastMoveMs[i] > 300.0)
        {
            params[i]->endChangeGesture();
            inGesture[i] = false;
        }
    }
}

void VibeForgeProcessor::timerCallback()
{
    sampleHandoff.collectGarbage();

    // A pack scan (in this instance or another): kits / grooves the set was missing may be installed now, and an
    // edited pack kit plays its new sound.
    if (const int generation = packs::current().generation; generation != packsGenerationSeen)
    {
        packsGenerationSeen = generation;
        resolveMissingPackContent();
        if (drumKitGeneration != generation)
            setSequencer (uiSeq);
    }

    seqHandoff.collectGarbage();
    laneMixHandoff.collectGarbage();
    previewHandoff.collectGarbage();
    kitHandoff.collectGarbage();

    // A new pattern style (menu or automation) regenerates the Chords lane grid.
    if (const int style = (int) raw[(size_t) idx (P::PatStyle)]->load(); style != lastPatStyle)
    {
        if (lastPatStyle >= 0)
            setLanePattern (0, vibe::makeStyle (style));
        lastPatStyle = style;
    }

    // Edit in SOUND (SEQ-3): its next stage; while it is open the sound in the parameters is a lane's, so Jam waits.
    stepLaneEdit();
    if (laneEdit.stage == LaneEdit::Stage::Live && restoresInFlight.load() == 0)
        updateEditSnap();                              // a save meanwhile names what the lane has now (not over a restore)

    // Jam mode follows the sound (role, genre) and the tempo.
    if (laneEdit.lane < 0)
        updateJam();

    updateLatency();                                 // Quality changed (SQ-11)
    updateControllerProfile();                       // PF-044

    // XY morph corners and dice.
    updateMorph();

    // Printed scene pulses from the on-screen pads end here.
    for (size_t i = 0; i < uiPulseEnd.size(); ++i)
        if (uiPulseEnd[i] >= 0.0 && juce::Time::getMillisecondCounterHiRes() >= uiPulseEnd[i])
        {
            auto* prm = params[(size_t) idx (motion::triggerParam ((motion::Scene) i))];
            prm->setValueNotifyingHost (0.0f);
            prm->endChangeGesture();
            uiPulseEnd[i] = -1.0;
        }

    // Vibe feedback: chords for the next-chord guide, notes for Capture.
    for (VibeEngine::PlayedChord c; vibe.popPlayedChord (c);)
    {
        lastChord = c;
        ++chordSerial;
    }
    {
        VibeEngine::CapturedNote buf[256];
        for (int n; (n = vibe.popCaptured (buf, 256)) > 0;)
            for (int i = 0; i < n; ++i)
            {
                auto note = buf[i];
                // Host loop / jump back: keep one continuous timeline.
                if (note.ppq < lastCapturedRaw - 0.5)
                    captureOffset += lastCapturedRaw - note.ppq;
                lastCapturedRaw = note.ppq;
                note.ppq += captureOffset;
                captured.push_back (note);
            }
        // Keep the last 64 bars (plenty for Capture 4 / 8 / 16).
        while (! captured.empty() && captured.back().ppq - captured.front().ppq > 256.0)
            captured.pop_front();
    }

    if (restoresInFlight.load() == 0)
    {
        // Strings for getStateInformation (cheap copies; JUCE strings are reference counted). Not while a restore's
        // message-thread work is still queued: the snapshots hold the restored values, the members the old ones.
        // While a lane is edited in SOUND these describe the main sound held meanwhile (SEQ-3).
        const bool editing = laneEdit.lane >= 0;
        const juce::ScopedLock sl (stateStringsLock);
        snapPrompt = editing ? laneEdit.mainPrompt : ai->lastPrompt();
        snapPresetName = editing ? laneEdit.mainName : currentPresetName;
        snapPresetFile = (editing ? laneEdit.mainFile : currentPresetFile).getFullPathName();
        snapRole = roleInfo()[(size_t) (editing ? laneEdit.mainRole : ai->soundRole())].key;
        snapGenre = genreInfo()[(size_t) (editing ? laneEdit.mainGenre : ai->soundGenre())].key;
        snapSeq = uiSeq;
        snapVibeText = vibeText;
    }

    applier.messageTick ([this] (const Patch& applied)
    {
        for (size_t i = 0; i < (size_t) kNumParams; ++i)
            if (PatchApplier::isOverridden ((P) i))
                params[i]->setValueNotifyingHost (paramTable()[i].normalise (applied.v[i]));
    });

    if (queuedPatch.has_value() && applier.request (*queuedPatch))
    {
        requestedPatch = *queuedPatch;
        queuedPatch.reset();
    }

    mirrorControlLayer();
}

//==============================================================================
juce::AudioProcessorEditor* VibeForgeProcessor::createEditor()
{
    return new VibeForgeEditor (*this);
}

void VibeForgeProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
    {
        xml->setAttribute ("vfStateVersion", kStateVersion);
        xml->addChildElement (midiLearn.toXml().release());
        auto* extra = xml->createNewChildElement ("Extra");
        {
            const juce::ScopedLock sl (stateStringsLock);
            extra->setAttribute ("prompt", snapPrompt);
            extra->setAttribute ("presetName", snapPresetName);
            extra->setAttribute ("presetFile", snapPresetFile);
            extra->setAttribute ("vibeText", snapVibeText);
            extra->setAttribute ("role", snapRole);
            extra->setAttribute ("genre", snapGenre);
        }
        extra->setAttribute ("uiScale", (double) uiScale.load());
        extra->setAttribute ("keyboardProfile", autoProfile.load());   // what Auto found (PF-044): kept with the set
        {
            // The sample travels with the Live set (lossless FLAC), so projects open anywhere. One restored from a set
            // goes back as it came, so it stays bit-exact however often the set is saved (FIX-01). A restore the message
            // thread has not adopted yet wins: its sample is the set's (FIX-03).
            const juce::ScopedLock sl (sampleStateLock);
            if (const auto sample = restoredSample.value_or (uiSample); sample != nullptr)
            {
                const juce::MemoryBlock* flac = &sample->embeddedFlac;
                if (flac->isEmpty())
                {
                    if (sampleFlacFor.lock() != sample)
                    {
                        sampleFlac = sampleio::encodeFlac (*sample);
                        sampleFlacFor = sample;
                    }
                    flac = &sampleFlac;
                }
                auto* smp = xml->createNewChildElement ("Sample");
                smp->setAttribute ("name", sample->name);
                smp->setAttribute ("file", sample->file.getFullPathName());
                if (! flac->isEmpty())
                    smp->addTextElement (flac->toBase64Encoding());
            }
            else if (unreadableSample != nullptr)
            {
                xml->addChildElement (new juce::XmlElement (*unreadableSample));   // nothing could be read: as it came (FIX-05)
            }
        }
        {
            const juce::ScopedLock sl (stateStringsLock);
            if (snapCorners.has_value())
                xml->addChildElement (morph::toXml (*snapCorners).release());
        }
        // The live grid on the message thread, unless a restore's work is still queued (then the snapshot is newer).
        // The lanes' sounds (SEQ-2), only when not the default: a set without any saves exactly as before.
        vibe::LaneSounds sounds;
        if (juce::MessageManager::existsAndIsCurrentThread() && restoresInFlight.load() == 0)
        {
            xml->addChildElement (vibe::toXml (uiSeq).release());
            sounds = uiLaneSounds;
        }
        else
        {
            const juce::ScopedLock sl (stateStringsLock);
            xml->addChildElement (vibe::toXml (snapSeq).release());
            sounds = snapLaneSounds;
        }
        // Edit in SOUND (SEQ-3): the set keeps the main sound as the main sound (the parameters it held) and the edited
        // sound in its lane; it reopens out of edit mode.
        EditSnap edit;
        {
            const juce::ScopedLock sl (stateStringsLock);
            edit = snapEdit;
        }
        if (edit.lane >= 0)
        {
            for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
                if (const int k = findParamIndex (e->getStringAttribute ("id")); vibe::isLaneSoundParam (k))
                    e->setAttribute ("value", (double) edit.held.v[(size_t) k]);
            auto lane = edit.sound;
            if (edit.fromParams)
            {
                Patch p;
                for (size_t i = 0; i < (size_t) kNumParams; ++i)
                    p.v[i] = paramTable()[i].clamp (raw[i]->load());
                lane.patch = vibe::laneSoundPatch (p);
            }
            sounds.lanes[(size_t) edit.lane] = lane;
        }
        if (! sounds.isDefault())
            xml->addChildElement (vibe::toXml (sounds).release());
        copyXmlToBinary (*xml, destData);
    }
}

void VibeForgeProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr)
        return;
    holdJam();                                       // the restored switches win over Jam's own (any thread)

    if (auto* ml = xml->getChildByName ("MidiLearn"))
    {
        midiLearn.fromXml (*ml);
        xml->removeChildElement (ml, true);
    }
    {
        // Embedded sample first; fall back to the original file if the data is missing.
        SampleDataPtr restored;
        std::unique_ptr<juce::XmlElement> unreadable;
        bool hadSample = false;
        if (auto* smp = xml->getChildByName ("Sample"))
        {
            hadSample = true;
            const auto name = smp->getStringAttribute ("name");
            const juce::File file (smp->getStringAttribute ("file"));
            juce::MemoryBlock flac;
            if (flac.fromBase64Encoding (smp->getAllSubText().trim()))
                restored = sampleio::decodeFlac (flac, name, file);
            if (restored == nullptr && file.existsAsFile())
            {
                juce::String error;
                restored = sampleio::load (file, error);
            }
            if (restored == nullptr)
                unreadable = std::make_unique<juce::XmlElement> (*smp);   // saved back as it came (FIX-05)
            xml->removeChildElement (smp, true);
        }
        // The set's sample is the one saved from now on, also before the message thread adopts it (FIX-03).
        uint32_t restore;
        {
            const juce::ScopedLock sl (sampleStateLock);
            restore = ++sampleRestores;
            restoredSample = restored;               // null when the set had none (or it could not be read)
            unreadableSample = std::move (unreadable);
        }
        onMessageThread ([restored, hadSample, restore] (VibeForgeProcessor& self)
        {
            if (self.samples != nullptr && (hadSample || self.samples->sample() != nullptr))
                self.samples->adopt (restored);
            const juce::ScopedLock sl (self.sampleStateLock);
            if (self.sampleRestores == restore)
            {
                self.restoredSample.reset();         // uiSample holds it now; a later restore still queued keeps its own
                ++self.unreadableChanges;            // the sample panel re-reads the kept sample now that Clear can drop it (FIX-06)
            }
        });
    }

    // Sets saved before lanes existed have a single <Pattern>; it becomes the Chords lane.
    auto* seqXml = xml->getChildByName ("Sequencer");
    if (seqXml == nullptr)
        seqXml = xml->getChildByName ("Pattern");
    if (seqXml != nullptr)
    {
        const auto restored = vibe::sequencerFromXml (*seqXml);   // a pack kit / groove not installed is kept by id (F-02)
        xml->removeChildElement (seqXml, true);
        {
            const juce::ScopedLock sl (stateStringsLock);
            snapSeq = restored;                      // a save right after the restore keeps it
        }
        onMessageThread ([restored] (VibeForgeProcessor& self)
        {
            self.setSequencer (restored, true);      // the restored grid wins over the style parameter
            self.holdJam();
            self.vibeUndo.clear();                   // its steps belonged to the state before (SEQ-1)
        });
    }
    // The lanes' sounds (SEQ-2); a set saved before them: every lane on the main sound, the keys on it too. Handed to the
    // message thread after the parameters are restored (below): a lane edited in SOUND ends then, and until then the main
    // sound keeps playing its held copy, never the lane's parameters (SEQ-3 review M2).
    vibe::LaneSounds restoredSounds;
    if (auto* ls = xml->getChildByName ("LaneSounds"))
    {
        restoredSounds = vibe::laneSoundsFromXml (*ls);
        xml->removeChildElement (ls, true);
    }
    {
        const juce::ScopedLock sl (stateStringsLock);
        snapLaneSounds = restoredSounds;
        snapEdit = {};                               // a save before the message thread ends the edit: as restored
    }

    if (auto* extra = xml->getChildByName ("Extra"))
    {
        // The message thread owns these strings (the UI and the timer read them): read into locals here, publish the
        // snapshots now, and set the members over there.
        const auto name = extra->getStringAttribute ("presetName", "Init");
        const juce::File file (extra->getStringAttribute ("presetFile"));
        const auto prompt = extra->getStringAttribute ("prompt");
        const auto text = extra->getStringAttribute ("vibeText");
        uiScale.store ((float) juce::jlimit (0.75, 2.0, extra->getDoubleAttribute ("uiScale", 1.0)));
        savedAutoProfile.store (juce::jlimit (0, 5, extra->getIntAttribute ("keyboardProfile", 0)));
        // What the sound is (Jam plans from it). Sets saved before this was stored: ask the preset file.
        juce::String roleKey = extra->getStringAttribute ("role"), genreKey = extra->getStringAttribute ("genre");
        if (roleKey.isEmpty() && file.existsAsFile())
            if (const auto d = presets::load (file))
            {
                roleKey = d->info.role;
                genreKey = d->info.genre;
            }
        const int roleIndex = StyleCatalog::roleIndex (roleKey), genreIndex = StyleCatalog::genreIndex (genreKey);
        const Role role = roleIndex >= 0 ? (Role) roleIndex : Role::Lead;
        const Genre genre = genreIndex >= 0 ? (Genre) genreIndex : Genre::Generic;
        {
            const juce::ScopedLock sl (stateStringsLock);
            snapPrompt = prompt;
            snapPresetName = name;
            snapPresetFile = file.getFullPathName();
            snapVibeText = text;
            snapRole = roleInfo()[(size_t) role].key;
            snapGenre = genreInfo()[(size_t) genre].key;
        }
        // The restored sound is "current": tweaks apply to it, Reroll varies its prompt, and Jam keeps
        // planning for what it is (review I5: it used to become a Lead).
        onMessageThread ([name, file, prompt, text, role, genre] (VibeForgeProcessor& self)
        {
            self.currentPresetName = name;
            self.currentPresetFile = file;
            self.restoredPrompt = prompt;
            self.vibeText = text;
            if (self.ai != nullptr)
                self.ai->noteSoundLoaded (name, name, role, prompt, genre);
        });
        xml->removeChildElement (extra, true);
    }

    // XY morph corners saved with the set.
    std::optional<morph::Corners> restoredCorners;
    if (auto* mx = xml->getChildByName ("Morph"))
    {
        restoredCorners = morph::fromXml (*mx, Patch::defaults());
        xml->removeChildElement (mx, true);
    }
    {
        const juce::ScopedLock sl (stateStringsLock);
        snapCorners = restoredCorners;               // a save before the message thread adopts them keeps the set's (FIX-05)
    }

    // A restored state wins over any generated patch still in flight.
    applier.cancel();
    queuedPatch.reset();

    if (xml->hasTagName (apvts.state.getType()))
    {
        migrateState (*xml, xml->getIntAttribute ("vfStateVersion", 1));
        apvts.replaceState (juce::ValueTree::fromXml (*xml));
    }
    onMessageThread ([sounds = restoredSounds] (VibeForgeProcessor& self)
    {
        // A lane edited in SOUND ends without putting anything back: the restored parameters are the main sound. Sounds
        // still being made for lanes belong to the set before (SEQ-3 review I1).
        self.laneEdit = {};
        self.updateEditSnap();
        self.cancelLaneJob();
        self.setLaneSounds (sounds);
    });
    noteRestoredJam();
    motion.resync();                                 // restored pad values are not hits

    // Morph resumes with the restored corners; a blend from before the restore is never committed.
    onMessageThread ([restoredCorners] (VibeForgeProcessor& self) { self.adoptRestoredMorph (restoredCorners); });

    midiLearn.resetPickup();
    resetSmoothingRequested.store (true);
    updateControllerProfile();                       // the restored keyboard applies from the first block
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VibeForgeProcessor();
}
