#include "SampleService.h"
#include "../theory/MidiExport.h"
#include "../ai/PatchEdit.h"
#include "../ai/PatchGenerator.h"
#include "../render/OfflineRenderer.h"

namespace vf
{

SampleService::SampleService (Host h) : juce::Thread ("Prismatic Forge Sample"), host (std::move (h)) {}

SampleService::~SampleService()
{
    cancelFlag = true;
    stopThread (10000);
}

void SampleService::startJob (std::function<void()> newJob, State state)
{
    cancelFlag = true;
    stopThread (10000);
    cancelFlag = false;
    job = std::move (newJob);
    errorText.clear();
    currentState = state;
    {
        const juce::SpinLock::ScopedLockType sl (progressLock);
        currentProgress = {};
    }
    startThread (juce::Thread::Priority::low);
    sendChangeMessage();
}

void SampleService::run()
{
    if (job)
        job();
}

MatchProgress SampleService::progress() const
{
    const juce::SpinLock::ScopedLockType sl (progressLock);
    return currentProgress;
}

void SampleService::setCurrent (SampleDataPtr sample, bool notifyHost)
{
    heard.clear();                                  // the notes were the previous sample's (B2)
    notesText.clear();
    current = std::move (sample);
    matchPercent = -1.0f;
    loopText.clear();
    if (current != nullptr)
    {
        analysis = features::analyse (current->buffer, current->sampleRate, 2.0);
        role = matcher::guessRole (analysis);
        summaryText = analysis.envelope.empty() ? juce::String ("silent") : matcher::describe (analysis, role);
    }
    else
    {
        analysis = {};
        summaryText.clear();
    }
    if (notifyHost && host.setSample)
        host.setSample (current);
}

void SampleService::loadFile (const juce::File& file)
{
    juce::WeakReference<SampleService> weak (this);
    startJob ([weak, file, this]
    {
        juce::String error;
        auto loaded = sampleio::load (file, error);
        const bool dropped = threadShouldExit() || cancelFlag.load();
        juce::MessageManager::callAsync ([weak, loaded, error, dropped]
        {
            auto* self = weak.get();
            if (self == nullptr || dropped)
                return;
            self->currentState = State::Idle;
            if (loaded != nullptr)
                self->setCurrent (loaded, true);
            else
                self->errorText = error;
            self->sendChangeMessage();
        });
    }, State::Loading);
}

void SampleService::adopt (SampleDataPtr sample)
{
    cancel();
    setCurrent (std::move (sample), true);
    sendChangeMessage();
}

void SampleService::clear()
{
    adopt (nullptr);
}

void SampleService::match (uint32_t seed)
{
    if (current == nullptr)
        return;
    auto sample = current;
    auto opts = options;
    opts.seed = seed;
    juce::WeakReference<SampleService> weak (this);
    startJob ([weak, sample, opts, this]
    {
        auto found = matcher::match (sample->buffer, sample->sampleRate, opts, [this] (const MatchProgress& p)
        {
            const juce::SpinLock::ScopedLockType sl (progressLock);
            currentProgress = p;
        }, &cancelFlag);
        // A superseded job (new sample / new match) is dropped; an explicit cancel still
        // delivers the best patch found so far.
        const bool superseded = threadShouldExit();
        juce::MessageManager::callAsync ([weak, sample, result = std::move (found), superseded]
        {
            auto* self = weak.get();
            if (self == nullptr || superseded)
                return;
            self->currentState = State::Idle;
            if (self->current == sample && ! result.target.envelope.empty())
            {
                self->matchPercent = result.matchPercent;
                if (self->host.matched)
                    self->host.matched (result, *sample);
            }
            else if (result.target.envelope.empty())
                self->errorText = "Nothing to match - the sample is silent";
            self->sendChangeMessage();
        });
    }, State::Matching);
}

void SampleService::extractLoop (double hostBpm)
{
    if (current == nullptr)
        return;
    auto sample = current;
    juce::WeakReference<SampleService> weak (this);
    startJob ([weak, sample, hostBpm, this]
    {
        // B2: with the AI pack, the chords come from the notes (93 % of the bars on the reference loops, 60 % from chroma).
        std::vector<loops::HeardNote> notes;
        if (const auto model = ml::transcribe::basicPitchModel(); model.isDirectory())
        {
            std::vector<float> mono ((size_t) sample->length(), 0.0f);
            for (int ch = 0; ch < sample->channels(); ++ch)
                for (int i = 0; i < sample->length(); ++i)
                    mono[(size_t) i] += sample->buffer.getSample (ch, i) / (float) sample->channels();
            const auto heardNotes = ml::transcribe::transcribe (mono.data(), (int) mono.size(), sample->sampleRate, model,
                                                                ml::transcribe::Options::forChords(), &cancelFlag);
            for (const auto& n : heardNotes.notes)
                notes.push_back ({ n.start, n.end, n.pitch, n.amplitude });
        }
        auto found = loops::analyse (*sample, hostBpm, &cancelFlag, notes.empty() ? nullptr : &notes);
        // A superseded job (new sample / match) is dropped; a stopped one only goes idle.
        const bool superseded = threadShouldExit(), stopped = cancelFlag.load();
        juce::MessageManager::callAsync ([weak, sample, result = std::move (found), superseded, stopped]
        {
            auto* self = weak.get();
            if (self == nullptr || superseded)
                return;
            self->currentState = State::Idle;
            if (! stopped && self->current == sample)
            {
                if (result.ok)
                {
                    self->loopText = result.summary;
                    ++self->loopsExtracted;
                    if (self->host.extracted)
                        self->host.extracted (result);
                }
                else
                    self->errorText = "No groove or chords: " + result.error;
            }
            self->sendChangeMessage();
        });
    }, State::Extracting);
}

bool SampleService::extractNotes()
{
    if (current == nullptr)
        return false;
    const auto model = ml::transcribe::basicPitchModel();
    if (! model.isDirectory())
        return false;
    auto sample = current;
    juce::WeakReference<SampleService> weak (this);
    startJob ([weak, sample, model, this]
    {
        std::vector<float> mono ((size_t) sample->length(), 0.0f);
        for (int ch = 0; ch < sample->channels(); ++ch)
            for (int i = 0; i < sample->length(); ++i)
                mono[(size_t) i] += sample->buffer.getSample (ch, i) / (float) sample->channels();
        auto result = ml::transcribe::transcribe (mono.data(), (int) mono.size(), sample->sampleRate, model, {}, &cancelFlag);
        const bool superseded = threadShouldExit(), stopped = cancelFlag.load();
        juce::MessageManager::callAsync ([weak, sample, r = std::move (result), superseded, stopped]
        {
            auto* self = weak.get();
            if (self == nullptr || superseded)
                return;
            self->currentState = State::Idle;
            if (! stopped && self->current == sample)
            {
                if (r.ok && ! r.notes.empty())
                {
                    self->heard = r.notes;
                    int lo = 127, hi = 0;
                    for (const auto& n : r.notes) { lo = std::min (lo, n.pitch); hi = std::max (hi, n.pitch); }
                    self->notesText = juce::String ((int) r.notes.size()) + " notes, " + juce::MidiMessage::getMidiNoteName (lo, true, true, 3)
                                    + " to " + juce::MidiMessage::getMidiNoteName (hi, true, true, 3);
                    ++self->notesExtracted;
                }
                else
                    self->errorText = r.ok ? juce::String ("No notes heard") : "No notes: " + r.error;
            }
            self->sendChangeMessage();
        });
    }, State::Transcribing);
    return true;
}

juce::File SampleService::writeNotesMidi (double bpm) const
{
    if (heard.empty())
        return {};
    const double beatsPerSecond = bpm / 60.0;
    std::vector<midiexport::NoteEvent> events;
    for (const auto& n : heard)
        events.push_back ({ n.start * beatsPerSecond, std::max (0.05, (n.end - n.start) * beatsPerSecond), n.pitch,
                            juce::jlimit (1, 127, (int) std::lround (127.0 * n.amplitude)) });
    return midiexport::write (events, bpm, "notes " + (current != nullptr ? current->name : juce::String()));
}

void SampleService::cancel()
{
    // Stops a load / match: a match still delivers its best result so far.
    cancelFlag = true;
}

//==============================================================================
std::vector<GeneratedPatch> matcher::makeVariants (const MatchResult& result, const SampleData& sample)
{
    using namespace edit;
    const auto& f = result.target;
    const bool drum = isDrumRole (result.role);
    const bool pitched = f.f0 > 0.0f && f.pitchConfidence > 0.55f && ! f.polyphonic;
    const int root = pitched ? juce::jlimit (0, 127, (int) std::lround (f.midiNote)) : 60;
    const juce::String percent = juce::String (juce::roundToInt (result.matchPercent)) + "% match";
    const juce::String baseName = sample.name.isNotEmpty() ? sample.name : juce::String ("Sample");

    auto make = [&] (const juce::String& label, const juce::String& suffix, const juce::String& what)
    {
        GeneratedPatch g;
        g.patch = result.patch;
        g.patch[P::SmpLevel] = 0.0f;
        g.label = label;
        g.name = baseName + " " + suffix;
        g.summary = result.description + juce::String::fromUTF8 (" \xc2\xb7 ") + what;
        g.role = result.role;
        g.seed = (uint32_t) sample.name.hashCode();
        return g;
    };

    // The synth is loudness-matched to the target; sit the sample just under it.
    const float sampleDb = offline::loudnessDb (sample.buffer, sample.sampleRate);
    const float layerGain = juce::jlimit (0.05f, 1.0f, juce::Decibels::decibelsToGain (offline::kTargetLoudness - 2.0f - sampleDb));

    std::vector<GeneratedPatch> out;
    out.push_back (make ("Synth", "Synth", "synth only, " + percent));

    auto layer = make ("Layer", "Layer", "synth + sample, " + percent);
    set (layer.patch, P::SmpMode, 0.0f);
    set (layer.patch, P::SmpRoute, 1.0f);        // the sample as recorded, the synth adds body
    set (layer.patch, P::SmpLevel, layerGain);
    set (layer.patch, P::SmpRoot, (float) root);
    set (layer.patch, P::SmpTune, 0.0f);
    set (layer.patch, P::SmpStart, 0.0f);
    set (layer.patch, P::SmpLoop, (! drum && f.sustain > 0.5f && f.duration > 1.0f) ? 1.0f : 0.0f);
    out.push_back (layer);

    if (! isPercussiveRole (result.role))
    {
        // Grains from the steady part, just after the attack (a drum or bell has none: PF-015).
        const float length = (float) (sample.length() / sample.sampleRate);
        const float peakTime = f.envelope.empty() ? 0.0f
            : (float) (std::max_element (f.envelope.begin(), f.envelope.end()) - f.envelope.begin()) * f.hopSeconds();
        auto grain = make ("Grain", "Texture", "synth + granular sample");
        set (grain.patch, P::SmpMode, 1.0f);
        set (grain.patch, P::SmpRoute, 0.0f);    // grains go through the synth filter / envelope
        set (grain.patch, P::SmpLevel, juce::jlimit (0.05f, 1.0f, layerGain * 1.4f));
        set (grain.patch, P::SmpRoot, (float) root);
        set (grain.patch, P::GrPos, juce::jlimit (0.02f, 0.9f, (peakTime + 0.15f) / std::max (0.2f, length)));
        set (grain.patch, P::GrSize, 110.0f);
        set (grain.patch, P::GrDensity, 26.0f);
        set (grain.patch, P::GrSpray, 0.12f);
        set (grain.patch, P::GrPitchRand, 0.0f);
        set (grain.patch, P::AmpA, std::max (grain.patch[P::AmpA], 0.02f));
        set (grain.patch, P::AmpR, std::max (grain.patch[P::AmpR], 0.6f));
        reverb (grain.patch, 0.22f, 0.6f, 2.5f);
        out.push_back (grain);
    }
    return out;
}

} // namespace vf
