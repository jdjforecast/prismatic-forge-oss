#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "ai/AiService.h"
#include "analysis/SampleService.h"
#include "presets/ImportService.h"
#include "theory/Jam.h"
#include "theory/SeqHistory.h"
#include "theory/VibeDescriber.h"
#include "theory/VibeEngine.h"
#include "motion/MotionEngine.h"
#include <deque>
#include "core/Handoff.h"
#include "core/Morph.h"
#include "core/PatchApplier.h"
#include "core/UiBridge.h"
#include "dsp/BusDelay.h"
#include "dsp/SampleData.h"
#include "dsp/SynthEngine.h"
#include "dsp/drums/DrumEngine.h"
#include "theory/DrumMachine.h"
#include "dsp/fx/FxChain.h"
#include "midi/HardwareDetector.h"
#include "midi/MidiLearn.h"
#include "params/Macros.h"

class VibeForgeProcessor final : public juce::AudioProcessor,
                                 private juce::Timer
{
public:
    VibeForgeProcessor();
    ~VibeForgeProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    // Hard clear of every voice and effect tail (done at the start of the next block, so a host that
    // calls this from another thread never races the audio thread).
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Prismatic Forge"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Init"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // ---- message-thread API used by the editor / AI ---------------------------------
    juce::AudioProcessorValueTreeState& getApvts() noexcept { return apvts; }
    vf::MidiLearn& getMidiLearn() noexcept { return midiLearn; }
    // Keyboard (PF-044, SPEC 13.1): the detector (the editor starts it), the profile in use and why.
    vf::HardwareDetector& getHardware() noexcept { return hardware; }
    vf::controller::Profile controllerProfile() const noexcept { return (vf::controller::Profile) activeProfile.load(); }
    vf::theory::SplitRange controllerRange() const noexcept { const int r = voicingRange.load(); return { r & 0xff, (r >> 8) & 0xff }; }
    std::pair<int, int> playedSpan() const noexcept { return { spanLow.load(), spanHigh.load() }; }
    void updateControllerProfile();                  // any thread (atomics): the timer, a restore and prepare call it
    void setEditorOpen (bool open) noexcept
    {
        editorOpen.store (open);
        if (! open)
            vibeUndo.endGesture();                   // a drag cut short by the window closing ends there (SEQ-1)
    }
    juce::RangedAudioParameter* getParam (vf::P p) const noexcept { return params[(size_t) vf::idx (p)]; }

    // The sound as heard: host parameters, or the XY morph point while Morph is on.
    vf::Patch getPatchFromParameters() const;
    // Queues a full patch (Sound/Fx scopes + macros). Generated sounds reset macros to 0.5;
    // presets keep the macro positions they were saved with. Applied click-free. A patch from
    // outside the AI results (preset, restore) switches Morph off first.
    void applyPatch (const vf::Patch& p, bool resetMacros = true);

    // ---- XY morph + dice (message thread) ---------------------------------------------------
    // Rolls four variations around the current sound (or the morph point) into A-D. keepCurrent:
    // A is the current sound itself (Morph starts from where you are).
    void rollDice (uint32_t seed = 0, bool keepCurrent = false);
    // The pad was touched: Morph switches on (if it was off) with the dot at (x, y).
    void startMorph (float x, float y);
    const vf::morph::Corners& getMorphCorners() const noexcept { return uiCorners; }
    bool hasMorphCorners() const noexcept { return uiCornersValid; }
    std::atomic<uint32_t> diceLocks { 0 };        // the prompt bar's section locks, for Dice

    void setSample (std::shared_ptr<const vf::SampleData> sample);
    std::shared_ptr<const vf::SampleData> getSample() const { return uiSample; }
    // A set's sample that couldn't be read and is kept (FIX-05): its name and file path as the set gave them, for the
    // sample panel (FIX-06); nullopt when there is none. Takes sampleStateLock: the panel reads it only when the count
    // below moves. Clearing the sample (setSample (nullptr)) drops it once no restore is pending.
    struct UnreadableSample { juce::String name, file; };
    std::optional<UnreadableSample> getUnreadableSample() const;
    uint32_t unreadableSampleChanges() const noexcept { return unreadableChanges.load(); }

    // The sound as the synth plays it, for offline renders of "your sound" (Ear Candy), message thread:
    // layered like processBlock - host values < a sound on its way in (queued, or fading in before its
    // values reach the parameters) < MIDI-learned controls < the morph point - plus the sample layer.
    struct HeardSound { vf::Patch patch; std::shared_ptr<const vf::SampleData> sample; };
    HeardSound soundAsHeard() const;

    vf::AiService& getAi() noexcept { return *ai; }
    vf::SampleService& getSamples() noexcept { return *samples; }
    vf::ImportService& getImporter() noexcept { return importer; }

    // Current preset shown in the header (message thread).
    juce::File currentPresetFile;
    juce::String currentPresetName { "Init" };
    juce::String restoredPrompt;          // prompt text saved in the Live set
    juce::String vibeText;                // last "describe the vibe" text (message thread, saved in the set)
    std::atomic<float> uiScale { 1.0f };  // editor window scale (saved in the set, SPEC 7.6)

    // ---- Vibe mode (message thread) -------------------------------------------------------------
    const vf::vibe::Sequencer& getSequencer() const noexcept { return uiSeq; }
    // F-02, message thread: pack content the set names that is not installed ("drum kit "x" (Classic plays
    // instead)"); and, after a pack scan, picking up the ones now installed.
    juce::StringArray missingPackContent() const;
    void resolveMissingPackContent();
    const vf::vibe::Pattern& getPattern (int lane = 0) const noexcept { return uiSeq.lanes[(size_t) juce::jlimit (0, vf::vibe::kLanes - 1, lane)]; }
    // Publishes to the audio thread. The Chords lane follows the Pattern Style parameter; styleApplied:
    // the parameter was set to lane 0's style at the same time (so the grid is not regenerated).
    void setSequencer (const vf::vibe::Sequencer& s, bool styleApplied = false);
    void setLanePattern (int lane, const vf::vibe::Pattern& p);
    // A single pattern with its chord track (Describe the vibe, older vibe snapshots): it becomes the
    // Chords lane and the shared chord track; the other lanes keep their settings.
    void loadVibePattern (const vf::vibe::Pattern& p);
    // A loop's groove and chords (AL-05): its hits become the drum lane and its micro-timing the "From loop" groove
    // (with its swing); its chords the chord track (one per bar) in its key. Vibe goes on (the pattern too when there
    // are chords) and Jam off. Returns what was applied.
    juce::String applyLoop (const vf::loops::Result& r);
    // Saved lanes were just loaded (set / vibe snapshot): Jam keeps them instead of re-planning for
    // the sound that loads with them.
    void holdJam()
    {
        jamSettleUntil.store (juce::Time::getMillisecondCounter() + 1500);
        noteRestoredJam();
    }
    // Jam mode: what it set up last (lanes, styles); the serial changes on every re-configuration.
    juce::String jamSummary() const { return jamText; }
    int jamSerial() const noexcept { return jamCount; }

    // ---- VIBE page: undo / redo and lane locks (SEQ-1, spec 2026-10-14 §4.4; message thread) ---------
    // The sequencer and the Vibe parameters as one state.
    vf::vibe::VibeState vibeState() const;
    // Publishes `s` as one undo step called `step` ("Edit Bass steps"); inside a gesture (a drag) the changes are one step.
    void editSequencer (const vf::vibe::Sequencer& s, const juce::String& step, bool styleApplied = false);
    // Records what changed since `before` (sequencer and Vibe parameters) as one step; returns its id (0: nothing changed).
    uint32_t recordVibeStep (const juce::String& step, const vf::vibe::VibeState& before);
    void beginVibeGesture() noexcept { vibeUndo.beginGesture(); }
    void endVibeGesture() noexcept { vibeUndo.endGesture(); }
    bool undoVibe();
    bool redoVibe();
    bool undoVibeStep (uint32_t id);                  // a toast's Undo: only while its step is still the newest
    const vf::vibe::History& vibeHistory() const noexcept { return vibeUndo; }
    // The Chords lane's style (the Pattern Style parameter) and its new grid together, as one step.
    void setChordsStyle (int style);
    // Set vibe: key, scale, chords, voicing, the pattern and the chord track from a description, as one step; locked
    // lanes stay (a locked Chords lane keeps the Pattern Style parameter too).
    vf::theory::VibeDescription applyVibeDescription (const juce::String& text);
    // A saved vibe (the browser): the Vibe parameters in `withVibe` and, when given, its lanes, as one step; locked lanes
    // and your locks stay.
    // `sounds` (SEQ-2): the lanes' sounds saved with it (a locked lane keeps its own; the solo and the keys stay).
    void loadVibe (const vf::Patch& withVibe, const vf::vibe::Sequencer* lanes, const juce::String& description,
                   const vf::vibe::LaneSounds* sounds = nullptr);
    // What the last lane-rewriting action did ("Jam changed Bass and Drums"), its undo step (0: it changed nothing) and a
    // serial that changes with every report (the editor shows it as a toast, with Undo when there is a step).
    struct LaneReport { juce::String text; uint32_t step = 0; int serial = 0; };
    const LaneReport& laneReport() const noexcept { return laneNote; }
    // ---- Lane sounds (SEQ-2, spec 2026-10-14 §4.2; message thread) --------------------------------------
    // Each melodic lane plays the main sound or its own part; solo; the lane the keys play. Saved in the set and in vibe
    // files; each change is one VIBE undo step. setLaneSounds publishes the whole state (undo, vibe files).
    const vf::vibe::LaneSounds& getLaneSounds() const noexcept { return uiLaneSounds; }
    void setLaneSound (int lane, const vf::vibe::LaneSound& sound, const juce::String& step = "Lane sound");
    void setLaneSolo (int laneOrDrums, bool on);
    void setKeysLane (int laneOrDrums);                // the lane selected on the VIBE page (kMainKeys: the main sound)
    void setLaneSounds (const vf::vibe::LaneSounds& s);
    // The lane's sound from the main one (the SOUND page as it is now): name, role and preset file come along.
    vf::vibe::LaneSound laneSoundFromMain() const;
    // ---- The Sound menu, quick controls and Edit in SOUND (SEQ-3, spec 2026-10-14 §4.3; message thread) ---------
    // A preset file as a lane's sound (Browse), on the set's engine; own = false when it cannot be read.
    vf::vibe::LaneSound laneSoundFromPreset (const juce::File& preset) const;
    // Sounds given to lanes in this session, newest first (the Sound menu's recent list; not saved with the set).
    const std::vector<vf::vibe::LaneSound>& recentLaneSounds() const noexcept { return recentSounds; }
    // Generate for a lane, on a worker: the prompt gets the lane's role word when it names no sound type; the first
    // variation becomes the lane's sound (one undo step). Sounds for this vibe: Bass, Arp and Free - when on, unlocked and
    // playing sound - each get a sound for their role and the vibe, one after another, as one undo step (the Chords lane
    // keeps the main sound). laneJobStatus: "Making bass..." while a job runs, empty when idle.
    void generateLaneSound (int lane, const juce::String& text);
    void makeSoundsForVibe (const juce::String& vibeDescription);
    juce::String laneJobStatus() const { return laneJob.status; }
    bool laneJobRunning() const noexcept { return laneJob.running; }
    // Edit in SOUND: the lane's sound goes into the parameters, so SOUND, MOD and FX show it and the prompt bar, presets
    // and host automation reach it; the main sound plays from a held copy meanwhile. Done (keep) gives the lane the
    // edited sound (one undo step), Cancel keeps the sound it had; both put the main sound's parameters back exactly.
    // Refused, with the reason, while Morph is on, a sound is loading or being made, another lane is being edited, or the
    // lane plays the main sound. The parameters change on the next timer tick (the audio thread holds the main sound first).
    bool beginLaneEdit (int lane, juce::String* whyNot = nullptr);
    bool endLaneEdit (bool keep, juce::String* whyNot = nullptr);
    int editingLane() const noexcept { return laneEdit.lane; }
    // The edited lane's sound as the parameters hold it now (its name, role and file as loaded or generated since).
    vf::vibe::LaneSound editedLaneSound() const;
    const vf::VibeEngine& getVibe() const noexcept { return vibe; }
    // Drum lane step playing now (UI playhead), -1 when idle.
    int getDrumStep() const noexcept { return drumClock.currentStep.load (std::memory_order_relaxed); }
    // The kit the drum lane plays (message thread; copied to the audio thread).
    void setDrumKit (const vf::drums::KitParams& kit);
    // The built-in kit the drum lane plays now (its own, or Auto's pick for its style; message thread).
    int currentDrumKit() const noexcept { return drumKitIndex; }
    // Notes the Vibe engine played (transformed), newest last; ppq is continuous across loops.
    const std::deque<vf::VibeEngine::CapturedNote>& getCaptured() const noexcept { return captured; }
    void clearCaptured() { captured.clear(); }
    // The chord most recently played (pitch-class mask + lowest note); serial changes on every new chord.
    vf::VibeEngine::PlayedChord lastPlayedChord() const noexcept { return lastChord; }
    int playedChordSerial() const noexcept { return chordSerial; }
    double currentBpm() const noexcept { return transport.bpm; }
    // The LFO displays' cursor (PF-047): where LFO 1 / 2 last read its shape (0..1) and its value.
    float lfoUiPhase (int which) const noexcept { return engine.getLfo (which).uiPhase.load (std::memory_order_relaxed); }
    float lfoUiValue (int which) const noexcept { return engine.getLfo (which).uiValue.load (std::memory_order_relaxed); }
    const vf::MotionEngine& getMotion() const noexcept { return motion; }
    // A scene pad hit (on-screen pad, Ideas). With Print on it goes through the scene parameter (inside
    // a gesture, so Live records the trigger); otherwise the scene fires without touching it.
    void triggerScene (vf::motion::Scene s);

    // Plays a rendered clip (ear candy) once through the plugin output; stopPreview() cuts it.
    void previewAudio (const juce::AudioBuffer<float>& audio);
    void stopPreview();
    bool isPreviewing() const noexcept { return previewPlaying.load(); }
    double currentPpq() const noexcept { return uiPpq.load (std::memory_order_relaxed); }

    // Measured share of the audio callback's time budget spent in processBlock (0..1; SPEC 7.5, 9.4).
    float getDspLoad() const { return (float) loadMeasurer.getLoadAsProportion(); }

    vf::UiNoteQueue& getUiNotes() noexcept { return uiNotes; }
    const vf::HeldNotes& getHeldNotes() const noexcept { return heldNotes; }
    const vf::ScopeBuffer& getScope() const noexcept { return scope; }

    static constexpr int kSubBlock = 64;

    // Runs the message-thread housekeeping once: the tests and the snapshot tool have no message loop to run the timer.
    void tickForTests() { timerCallback(); }
   #if VIBEFORGE_TESTS
    void publishCornersForTests (const vf::morph::Corners& c) { publishCorners (c); }
    bool partRestingForTests (int lane) const noexcept { return parts[(size_t) lane].resting; }
    // Runs the lane job (Generate, Sounds for this vibe) here: the worker and its message-thread step in one call.
    void runLaneJobForTests();
   #endif

private:
    void timerCallback() override;
    void updateTransport (int numSamples);
    void handleTransportStop (vf::OnStop mode) noexcept;   // audio thread, on the playing -> stopped edge
    void hardReset() noexcept;                             // audio thread
    void mirrorControlLayer();
    void smoothTowardsTarget (int numSamples) noexcept;
    void applyControlSnapshot() noexcept;
    void applyPatchInternal (const vf::Patch& p, bool resetMacros);
    void updateMorph();                            // timer: corners follow the AI results, commit on off
    void beginMorph (bool moveToSelected);
    void publishCorners (const vf::morph::Corners& c);
    void setParamFromUi (vf::P p, float real);
    void applyMorph() noexcept;                    // audio thread

    juce::AudioProcessorValueTreeState apvts;
    std::array<std::atomic<float>*, vf::kNumParams> raw {};
    std::array<juce::RangedAudioParameter*, vf::kNumParams> params {};
    std::array<bool, vf::kNumParams> continuous {};

    vf::SynthEngine engine;
    vf::FxChain fx;
    juce::AudioProcessLoadMeasurer loadMeasurer;
    vf::MidiLearn midiLearn;
    vf::HardwareDetector hardware;
    // PF-044: the notes played (audio thread writes), the profile and its voicing range (message thread writes).
    // Notes count only while the editor is open (the plug-in cannot tell a player from clip playback). Auto's result
    // is saved with the set and only ever widens, so a set renders the same later, with or without the keyboard.
    std::atomic<int> spanLow { -1 }, spanHigh { -1 }, activeProfile { 0 }, autoProfile { 0 }, savedAutoProfile { 0 };
    std::atomic<int> voicingRange { 127 << 8 };      // lo | hi << 8, one atomic so a block never sees half a change
    std::atomic<bool> editorOpen { false };          // set by the editor (PF-044: the played span counts then)
    vf::ControlLayer control;
    vf::PatchApplier applier;

    struct SampleHolder { std::shared_ptr<const vf::SampleData> data; };
    vf::Handoff<SampleHolder> sampleHandoff;
    std::shared_ptr<const vf::SampleData> uiSample;       // message thread copy

    std::unique_ptr<vf::AiService> ai;
    std::unique_ptr<vf::SampleService> samples;
    vf::ImportService importer;

    // Message-thread strings copied for getStateInformation, which some hosts call from other threads.
    juce::CriticalSection stateStringsLock;
    juce::String snapPrompt, snapPresetName, snapPresetFile, snapVibeText;
    std::optional<vf::morph::Corners> snapCorners;
    juce::String snapRole, snapGenre;                  // what the current sound is (Jam keeps it on reopen)
    vf::vibe::Sequencer snapSeq;

    // Embedded copy of the sample for the plugin state (FLAC, encoded lazily and cached). Keyed by a weak pointer, not
    // an address: a new sample allocated where a freed one was must not reuse its FLAC.
    juce::CriticalSection sampleStateLock;
    juce::MemoryBlock sampleFlac;
    std::weak_ptr<const vf::SampleData> sampleFlacFor;
    // A restore's sample until the message thread adopts it (engaged; null when the set had none): a host that restores
    // off the message thread and saves at once saves the set's sample, not the previous one (FIX-03). Under
    // sampleStateLock, with the restore it belongs to: only the latest restore's adoption lets go of it.
    std::optional<std::shared_ptr<const vf::SampleData>> restoredSample;
    uint32_t sampleRestores = 0;
    // The set's <Sample> as it came when nothing could be read from it (FLAC unreadable, file missing): saved back while
    // no sample is loaded, until the user loads or clears one or another set is restored (FIX-05). Under sampleStateLock.
    std::unique_ptr<juce::XmlElement> unreadableSample;
    // Moves when the user drops unreadableSample and when the newest restore's message-thread work has run (FIX-06): the
    // panel shows a restore's kept sample only once Clear can drop it.
    std::atomic<uint32_t> unreadableChanges { 0 };
    vf::UiNoteQueue uiNotes;
    vf::HeldNotes heldNotes;
    vf::ScopeBuffer scope;

    // Preview of rendered clips (lock-free handoff; the audio thread only reads)
    struct PreviewClip { juce::AudioBuffer<float> audio; };
    vf::Handoff<PreviewClip> previewHandoff;
    const PreviewClip* previewCurrent = nullptr;
    int previewPos = 0;
    std::atomic<bool> previewPlaying { false };
    std::atomic<bool> previewStopRequested { false };     // fade out (5 ms) instead of cutting
    int previewEnd = 0;

    // XY morph + dice
    vf::Handoff<vf::morph::Corners> morphHandoff;
    vf::morph::Corners uiCorners;                      // message thread (canonical, saved in the state)
    bool uiCornersValid = false;
    uint32_t morphSerial = 0;
    int morphSelected = -1;
    bool morphWasOn = false, morphSkipCommit = false, soundFromAi = false;
    uint32_t diceCount = 0;
    std::atomic<bool> diceRequested { false }, morphRelease { false };
    const vf::morph::Corners* morphCorners = nullptr;  // audio thread
    bool morphWasOnAudio = false, morphHold = false, diceWasDown = false;
    float morphX = 0.0f, morphY = 0.0f;

    // Motion scenes
    vf::MotionEngine motion;
    std::array<int64_t, vf::motion::kNumScenes> padPulseEnd { -1, -1, -1, -1, -1, -1 };   // audio thread
    std::array<double, vf::motion::kNumScenes> uiPulseEnd { -1, -1, -1, -1, -1, -1 };     // message thread (ms)
    int64_t audioClock = 0;
    vf::MidiLearn::Hits padHits;
    std::atomic<double> uiPpq { 0.0 };                 // host position for the UI
    float lastMotionGain = 1.0f;
    vf::Patch preMacro;

    // Drum lane (SPEC 10, PF-041): the step clock and the synthesized drum voices.
    vf::DrumMachine drumClock;
    vf::drums::DrumEngine drums;
    vf::Handoff<vf::drums::KitParams> kitHandoff;
    int drumKitIndex = -1;                                  // the kit last handed to the drum engine (message thread)
    int drumKitGeneration = -1;                             // ... from this pack snapshot (F-02)
    int packsGenerationSeen = -1;                           // the timer's last look at the pack snapshot
    vf::EventList drumMidiOut;
    std::array<float, kSubBlock> drumL {}, drumR {};
    // FIX-04: the drum bus waits for the voices, so a hit and a note played on the same sample come out together. The
    // part sent to the effects waits the voices' delay (the effects add theirs, as they do to the voices); the dry part the
    // voices' and the effects', which is the latency reported. Whole samples per Quality (Draft, Standard, HQ), set in
    // prepareToPlay; the line has a fixed size (nothing allocates).
    vf::BusDelay drumDelay;
    std::array<float, kSubBlock> drumSendL {}, drumSendR {};
    std::array<int, 3> drumSendDelay {}, drumDryDelay {};
    vf::BusDelay::Tap drumSendTap, drumDryTap;
    static_assert (kSubBlock <= vf::BusDelay::kMaxBlock, "a sub-block fits the drum delay line");

    // Vibe mode
    vf::VibeEngine vibe;
    vf::Handoff<vf::vibe::Sequencer> seqHandoff;
    vf::vibe::Sequencer uiSeq;                         // message thread (canonical, saved in the state)
    int lastPatStyle = -1;
    bool jamWasOn = false;
    // Jam's switch as the set / preset restored it: inside the settle window only a restored Jam is adopted as it was;
    // switching Jam on by hand there still sets it up (review 2026-10-06 minor 3).
    std::atomic<bool> jamRestoredOn { false };
    void noteRestoredJam() noexcept { jamRestoredOn.store (raw[(size_t) vf::idx (vf::P::VibeJam)]->load() >= 0.5f); }
    std::atomic<juce::uint32> jamSettleUntil { 0 };    // after a restore: adopt the saved lanes, don't re-plan
    vf::jam::Context lastJam;
    juce::String jamText;
    int jamCount = 0;
    void updateJam();
    vf::jam::Context jamContext() const;
    // VIBE undo (SEQ-1): the history, the last action's report, and putting a step's state back (Jam adopts it as is).
    vf::vibe::History vibeUndo;
    LaneReport laneNote;
    void reportLanes (const juce::String& text, uint32_t step);
    void restoreVibe (const vf::vibe::History::Restore& r);
    // Lane sounds (SEQ-2): the canonical state (message thread), its snapshot for saves from other threads, the
    // versions that tell a part its sound changed, and the audio thread's parts.
    vf::vibe::LaneSounds uiLaneSounds, snapLaneSounds;
    std::array<uint32_t, vf::vibe::kLanes> laneSoundVersions {};
    vf::Handoff<vf::vibe::LaneMix> laneMixHandoff;
    void publishLaneSounds();
    struct LanePart
    {
        vf::SynthEngine engine;
        vf::FxChain fx;
        vf::Patch patch;
        vf::Patch target;                              // where a glide goes (SEQ-3: the same sound with its macros moved)
        uint32_t version = 0, serial = 0;
        int glideLeft = 0;                             // sub-blocks left of that glide
        bool live = false;                             // has a sound (renders while live or fading)
        // Clearing an effects chain zeroes MBs of delay lines: only a chain that has played is cleared, at most one part
        // per sub-block; a part waiting for its clear stays silent (review I2).
        bool fxDirty = false, clearPending = false;
        float fade = 0.0f;                             // 0..1: fades over a sound change and out when the lane goes back to main
        float gainL = 0.0f, gainR = 0.0f;              // level and pan as last applied (ramped)
        // SEQ-2 M1: the notes sounding on the part (velocity, 0 = off), played again on the new sound after a fade-over.
        std::array<uint8_t, 128> sounding {};
        // Engine 6 (SEQ-2 M4): a part silent for a second - no voices, no notes, under -120 dB - rests until a note or a
        // new sound arrives.
        int quietSamples = 0;
        bool resting = false;
    };
    // On the heap (allocated with the processor, never on the audio thread): four engines and their event lists would
    // make the processor too big for a stack (tests build it there).
    struct LaneParts
    {
        std::array<LanePart, vf::vibe::kLanes> parts;
        std::array<vf::EventList, vf::vibe::kLanes + 1> events;   // each part's notes, then the kit's notes from the keys
        std::array<float, kSubBlock> l {}, r {}, busL {}, busR {};
    };
    std::unique_ptr<LaneParts> laneParts { std::make_unique<LaneParts>() };
    std::array<LanePart, vf::vibe::kLanes>& parts { laneParts->parts };
    std::array<vf::EventList, vf::vibe::kLanes + 1>& partEvents { laneParts->events };
    std::array<float, kSubBlock>& partL { laneParts->l };
    std::array<float, kSubBlock>& partR { laneParts->r };
    std::array<float, kSubBlock>& partBusL { laneParts->busL };
    std::array<float, kSubBlock>& partBusR { laneParts->busR };
    std::array<uint32_t, vf::vibe::kLanes> laneSoundSerials {};
    std::vector<vf::vibe::LaneSound> recentSounds;
    void noteRecent (const vf::vibe::LaneSound& s);

    // Edit in SOUND (SEQ-3), message thread: the lane whose sound is in the parameters, the main sound held meanwhile and
    // what to put back. Entering: the audio thread holds the main sound, the parameters still hold it too (the next tick
    // writes the lane's); Live: the lane's part plays the parameters; Leaving: the part keeps what it played, the next
    // tick puts the main sound's parameters back.
    struct LaneEdit
    {
        enum class Stage { Idle, Entering, Live, Leaving };
        int lane = -1;
        Stage stage = Stage::Idle;
        vf::Patch held;                                // the parameters (raw values) when the edit began
        vf::vibe::LaneSound before, result;            // the lane's sound then; Leaving: the one it gets
        bool keep = false;
        bool resultArriving = false;                   // Done while a sound was loading: the part fades over to it
        juce::String mainName, mainAiName, mainPrompt, laneAiName;
        juce::File mainFile;
        vf::Role mainRole = vf::Role::Lead;
        vf::Genre mainGenre = vf::Genre::Generic;
    };
    LaneEdit laneEdit;
    // What a save needs of it from any thread (under stateStringsLock): the main sound's parameters and the lane's sound
    // (fromParams: the parameters hold it now).
    struct EditSnap { int lane = -1; bool fromParams = false; vf::Patch held; vf::vibe::LaneSound sound; };
    EditSnap snapEdit;
    // The audio thread takes a published mix at the start of a block and says which (before it reads any parameter): an
    // edit stage writes parameters only once its mix is taken (or no audio runs: after a few ticks).
    uint32_t mixPublished = 0;
    std::atomic<uint32_t> mixSeen { 0 };
    int laneEditWait = 0;
    void stepLaneEdit();                               // timer: the edit's next stage
    void updateEditSnap();
    void writeLaneSoundParams (const vf::Patch& p);    // the lane-sound parameters, each to exactly its value

    // Lane jobs (Generate, Sounds for this vibe): one at a time, on the AI pool; the newest serial wins.
    struct LaneJobResult;
    struct LaneJob
    {
        juce::String status, step;
        bool running = false;
        int serial = 0;
        std::shared_ptr<LaneJobResult> result;
    };
    LaneJob laneJob;
    struct LaneJobItem
    {
        int lane = 0;
        juce::String prompt, summary;                  // summary: the lane's sound (a tweak changes it)
        vf::Patch current;
        bool hasSound = false;
        vf::Role role = vf::Role::Lead;                // the lane's kind of sound (a tweak keeps it)
        uint32_t seed = 1;
    };
    void startLaneJob (std::vector<LaneJobItem> items, const juce::String& step);
    void finishLaneJob (int serial);
    void cancelLaneJob();                              // a restore or a loaded vibe: what it makes would land on the wrong set

    std::deque<vf::VibeEngine::CapturedNote> captured;
    double captureOffset = 0.0, lastCapturedRaw = 0.0;
    vf::VibeEngine::PlayedChord lastChord;
    int chordSerial = 0;

    // audio thread state
    vf::EventList events, vibeEvents, vibeMidiOut;
    vf::Patch target, smoothed, effective;
    bool smoothedValid = false;
    vf::Transport transport;
    double freePpq = 0.0;
    // Transport stop (SPEC 7.4): only the playing -> stopped transition acts; no position info = no action.
    bool hostWasPlaying = false, stopEdge = false;
    int stopFadeLeft = 0, stopFadeTotal = 1;           // "clear FX" fade of the whole output (samples)
    int activeEngine = -1;                             // engine version the effects play (-1: take the parameter)
    float engineGain = 1.0f;                           // fade while the engine version changes
    bool engineRelatch = false;                        // a state was restored: the next sub-block may take its engine at once
    // Edit in SOUND (SEQ-3) on the audio thread: what the last block played (a change restarts the smoothing), the edited
    // lane's parameters before its macros, and the lane-sound parameters as a list.
    int editLaneWas = -1;
    bool editLiveWas = false;
    vf::Patch editPre, defaultPatch;
    std::array<int16_t, vf::kNumParams> laneSoundIdx {};
    int numLaneSoundIdx = 0;
    // Engine 6 (SEQ-3, SEQ-2 M5): the ceiling on the main sound plus the lane parts, as each sound's own output limits
    // itself (0.97, ~0.7 ms attack, 80 ms release, then a soft clip from 0.9).
    struct SumCeiling
    {
        float gain = 1.0f, attack = 1.0f, release = 1.0f;
        void prepare (double sampleRate) noexcept;
        // limit off (no part plays): the gain only returns to 1, then the ceiling stays out of the way.
        void process (float* left, float* right, int n, bool limit) noexcept;
        bool idle() const noexcept { return gain >= 1.0f; }
    };
    SumCeiling sumCeiling;
    std::atomic<bool> hardResetRequested { false };
    std::array<float, kSubBlock> monoScratch {};
    std::array<bool, vf::kNumParams> ctlActive {};
    std::array<float, vf::kNumParams> ctlValue {};
    std::atomic<bool> resetSmoothingRequested { false };
    bool fxSettlePending = false;                      // set in prepareToPlay, used by the next processBlock

    // message thread: queued patch waiting for the applier, gesture bookkeeping for CC mirroring
    std::optional<vf::Patch> queuedPatch;
    vf::Patch requestedPatch;                          // the applier's in-flight patch (while busy())
    std::array<double, vf::kNumParams> lastMoveMs {};
    std::array<bool, vf::kNumParams> inGesture {};

    // A restore from the host's thread hands its message-thread work over asynchronously: those callbacks hold a weak
    // reference (the host may delete the plug-in first), and while any is pending the timer leaves the state
    // snapshots alone (they already hold the restored values; the members do not yet).
    std::atomic<int> restoresInFlight { 0 };
    // Quality (SQ-11): the voices' half-band filters delay them by a few samples; reported with the effects' delay, the
    // two summed fractional and rounded once (FIX-02: rounded apart, HQ reported 8 for a measured 9.0).
    std::array<std::atomic<float>, 3> voiceDelay {};  // Draft, Standard, HQ (host-rate samples, fractional)
    std::atomic<float> effectsDelay { 0.0f };        // the drive oversampler's (fractional), set in prepareToPlay
    std::atomic<bool> preparedOffline { false };     // isNonRealtime() at prepareToPlay
    std::atomic<int> reportedQuality { -1 };         // the Quality whose delay is reported (HQ for an offline HQ render)
    void updateLatency();
    void adoptRestoredMorph (const std::optional<vf::morph::Corners>& corners);
    // Runs `work` on the message thread: now when this is it, else later if the processor still exists. Restores' work
    // runs in the order the restores came (FIX-05): one made on the message thread first runs what older restores queued
    // from other threads, so the newest restore lands last whichever thread each came from.
    void onMessageThread (std::function<void (VibeForgeProcessor&)> work);
    void runRestoreJobs();                           // message thread: the queued work, oldest first
    struct RestoreJob { uint64_t id = 0; std::function<void (VibeForgeProcessor&)> work; };
    juce::CriticalSection restoreJobsLock;
    std::deque<RestoreJob> restoreJobs;              // under restoreJobsLock, with restoreJobIds
    uint64_t restoreJobIds = 0;

    JUCE_DECLARE_WEAK_REFERENCEABLE (VibeForgeProcessor)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VibeForgeProcessor)
};
