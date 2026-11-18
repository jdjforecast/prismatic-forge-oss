#include "SynthEngine.h"
#include <algorithm>

namespace vf
{

void SynthEngine::prepare (double sr, int)
{
    sampleRate = sr;
    for (size_t i = 0; i < voices.size(); ++i)
    {
        voices[i].prepare (sr);
        voices[i].setSlot ((int) i);              // A2: each voice slot is its own "voice card"
    }
    lfo1.prepare (sr, 0x1234u);
    lfo2.prepare (sr, 0x9876u);
    reset();
}

void SynthEngine::reset() noexcept
{
    for (auto& v : voices)
        v.hardStop();
    numHeld = 0;
    lastNote = -1;
    sustainDown = false;
    bendSemis = bendNormalised = 0.0f;
    mpe.reset();
    lfo1.reset();
    lfo2.reset();
}

void SynthEngine::allNotesOff() noexcept
{
    for (auto& v : voices)
        if (v.isActive())
            v.release();
    numHeld = 0;
}

void SynthEngine::stopAll (bool fast) noexcept
{
    for (auto& v : voices)
    {
        if (! v.isActive())
            continue;
        v.sustained = false;
        if (fast)
            v.kill (5.0f);                       // transport stop: 5 ms (SPEC 7.4)
        else if (! v.isReleased())
            v.release();
    }
    numHeld = 0;
    sustainDown = false;
}

int SynthEngine::activeVoiceCount() const noexcept
{
    int c = 0;
    for (const auto& v : voices)
        if (v.isActive())
            ++c;
    return c;
}

VoiceContext SynthEngine::makeContext (const Patch& patch) const noexcept
{
    VoiceContext ctx;
    ctx.patch = &patch;
    ctx.sample = sample;
    ctx.lfo1 = lfo1Value;
    ctx.lfo2 = lfo2Value;
    ctx.modWheel = modWheel;
    ctx.aftertouch = aftertouch;
    ctx.bendSemis = bendSemis + motionSemis;
    ctx.oversample = oversampleFor (patch);
    ctx.alignTo4x = ctx.oversample == 2 && patch.choice (P::Quality) == 1 && standardIs4x() && ! (offline && patch.on (P::QualityOfflineHq));
    ctx.mpe = mpeOn ? &mpe : nullptr;
    return ctx;
}

int SynthEngine::oversampleFor (const Patch& patch) const noexcept
{
    // Quality (SQ-11): Draft 1x, Standard 2x, HQ 4x; HQ for an offline render when HQ Offline is on. SQ-11b: Standard
    // runs the analog-prototype filters (LP24, HP, Notch, Ladder, Diode, Scream) at 4x below 88.2 kHz, where 2x leaves
    // their curve up to 1.2 dB off near the cutoff (bilinear warping).
    static constexpr int factors[3] { 1, 2, 4 };
    if (offline && patch.on (P::QualityOfflineHq))
        return 4;
    const int quality = std::clamp (patch.choice (P::Quality), 0, 2);
    if (quality == 1 && standardIs4x() && (analogPrototype (patch.choice (P::FltType))
                                            || (patch.on (P::Flt2On) && analogPrototype (patch.choice (P::Flt2Type)))))
        return 4;
    return factors[quality];
}

bool SynthEngine::analogPrototype (int filterType) noexcept
{
    switch ((FilterType) filterType)
    {
        case FilterType::LP24: case FilterType::HP: case FilterType::Notch:
        case FilterType::Ladder: case FilterType::Diode: case FilterType::Scream:
            return true;
        case FilterType::LP12: case FilterType::BP: case FilterType::Formant: case FilterType::Comb:
            break;
    }
    return false;
}

Voice* SynthEngine::allocateVoice() noexcept
{
    int audible = 0;
    for (const auto& v : voices)
        if (v.isActive() && ! v.isKilling())
            ++audible;

    if (audible >= voiceLimit)
    {
        // Steal: oldest released voice first, otherwise the oldest voice.
        Voice* victim = nullptr;
        for (auto& v : voices)
            if (v.isActive() && ! v.isKilling() && v.isReleased() && (victim == nullptr || v.getOrder() < victim->getOrder()))
                victim = &v;
        if (victim == nullptr)
            for (auto& v : voices)
                if (v.isActive() && ! v.isKilling() && (victim == nullptr || v.getOrder() < victim->getOrder()))
                    victim = &v;
        if (victim != nullptr)
            victim->kill();
    }

    for (auto& v : voices)
        if (! v.isActive())
            return &v;

    // Pool exhausted: hard-reuse the quietest fading voice.
    Voice* quietest = &voices[0];
    for (auto& v : voices)
        if (v.getLevel() < quietest->getLevel())
            quietest = &v;
    quietest->hardStop();
    return quietest;
}

void SynthEngine::removeHeld (int note, int memberChannel) noexcept
{
    int w = 0;
    for (int r = 0; r < numHeld; ++r)
        if (held[(size_t) r] != note || (mpeOn && heldChannel[(size_t) r] != memberChannel))
        {
            held[(size_t) w] = held[(size_t) r];
            heldChannel[(size_t) w++] = heldChannel[(size_t) r];
        }
    numHeld = w;
}

bool SynthEngine::stackAllowed (const Patch& patch) const noexcept
{
    // A2: Unison Stack x2 doubles a note's oscillator voices while the sounding notes stay inside the CPU ceiling of
    // 16 notes x 7 unison x 2 oscillators: stacked notes give up their stack (they start at x1), never a note.
    if (engineVersion (patch) < 5 || patch.choice (P::UnisonStack) != 1)
        return false;
    int load = 0;
    for (const auto& v : voices)
        load += v.oscVoices();
    const int add = std::min (Oscillator::kMaxVoices, (int) patch[P::AUnison] * 2)
                  + (patch.on (P::BOn) ? std::min (Oscillator::kMaxVoices, (int) patch[P::BUnison] * 2) : 0);
    return load + add <= voiceLimit * Oscillator::kMaxUnison * 2;
}

void SynthEngine::noteOn (int note, float velocity, const Patch& patch, int memberChannel) noexcept
{
    readMpe (patch);
    const auto mode = (VoiceMode) patch.choice (P::VoiceMode);
    auto ctx = makeContext (patch);
    ctx.stackUnison = stackAllowed (patch);

    if (mode == VoiceMode::Poly)
    {
        // The same pitch again releases the one playing - on the same channel only with MPE (two fingers may share it).
        for (auto& v : voices)
            if (v.isActive() && ! v.isReleased() && v.getNote() == note && (! mpeOn || v.getChannel() == memberChannel))
                v.release();

        if (auto* v = allocateVoice())
        {
            v->setChannel (memberChannel);
            v->start (note, velocity, -1.0f, ++counter, ctx, seedCounter++ * 2654435761u);
            v->setStartInstant (instant);
            // A chord: every note that starts on this sample shares its transient (review 2026-10-13 I2).
            int together = 0;
            for (const auto& u : voices)
                together += u.isActive() && u.getStartInstant() == instant ? 1 : 0;
            for (auto& u : voices)
                if (u.isActive() && u.getStartInstant() == instant)
                    u.setTransientGroup (together);
        }
        lastNote = note;
        return;
    }

    // Mono / legato
    removeHeld (note, memberChannel);
    if (numHeld < (int) held.size())
    {
        heldChannel[(size_t) numHeld] = memberChannel;
        held[(size_t) numHeld++] = note;
    }

    Voice* mono = nullptr;
    for (auto& v : voices)
        if (v.isActive() && ! v.isKilling() && (mono == nullptr || v.getOrder() > mono->getOrder()))
            mono = &v;

    if (mono != nullptr && ! mono->isReleased())
    {
        mono->setChannel (memberChannel);                // the mono voice follows the latest finger's expression
        mono->changeNote (note, velocity, mode == VoiceMode::Mono, ctx);
    }
    else
    {
        for (auto& v : voices)
            if (v.isActive())
                v.kill();
        // Mono always glides from the last note; Legato glides only between overlapping notes
        // (303 / 808 slide behaviour), so a detached note starts at its own pitch.
        const float glideFrom = (mode == VoiceMode::Mono && lastNote >= 0) ? (float) lastNote : -1.0f;
        if (auto* v = allocateVoice())
        {
            v->setChannel (memberChannel);
            v->start (note, velocity, glideFrom, ++counter, ctx, seedCounter++ * 2654435761u);
        }
    }
    lastNote = note;
}

void SynthEngine::noteOff (int note, const Patch& patch, int memberChannel) noexcept
{
    readMpe (patch);
    const auto mode = (VoiceMode) patch.choice (P::VoiceMode);

    if (mode == VoiceMode::Poly)
    {
        // With MPE off any channel matches, so a note started with MPE on still ends after it is switched off.
        for (auto& v : voices)
            if (v.isActive() && ! v.isReleased() && v.getNote() == note && (! mpeOn || v.getChannel() == memberChannel))
            {
                if (sustainDown) v.sustained = true;
                else v.release();
            }
        return;
    }

    removeHeld (note, memberChannel);
    for (auto& v : voices)
    {
        if (! v.isActive() || v.isReleased() || v.isKilling() || v.getNote() != note
            || (mpeOn && v.getChannel() != memberChannel))
            continue;

        if (numHeld > 0)
        {
            v.setChannel (heldChannel[(size_t) numHeld - 1]);   // back to the held finger's own expression
            v.changeNote (held[(size_t) numHeld - 1], 0.8f, false, makeContext (patch));
        }
        else if (sustainDown)
            v.sustained = true;
        else
            v.release();
    }
}

void SynthEngine::readMpe (const Patch& patch) noexcept
{
    mpeOn = patch.on (P::MpeOn);
    static constexpr float ranges[5] { 2.0f, 12.0f, 24.0f, 48.0f, 96.0f };
    mpe.bendRange = ranges[std::clamp (patch.choice (P::MpeBendRange), 0, 4)];
}

void SynthEngine::handleMidi (const juce::MidiMessage& m, const Patch& patch) noexcept
{
    // MPE (PF-045, SPEC 13.2): lower zone. Channel 1 is the master (bend, pressure and controllers for every note);
    // channels 2-16 are members, one finger each: their bend, pressure and CC 74 belong to the notes on them.
    readMpe (patch);
    const int member = mpeOn && m.getChannel() >= 2 ? m.getChannel() - 1 : 0;

    if (m.isNoteOn())
    {
        noteOn (m.getNoteNumber(), m.getFloatVelocity(), patch, member);
        if (patch.on (P::Lfo1Retrig)) lfo1.retrigger();
        if (patch.on (P::Lfo2Retrig)) lfo2.retrigger();
    }
    else if (m.isNoteOff())
    {
        noteOff (m.getNoteNumber(), patch, member);
        if (member > 0)
        {
            bool sounding = false;                       // the finger lifts: its pressure goes (the next note sends its own)
            for (const auto& v : voices)
                sounding = sounding || (v.isActive() && ! v.isReleased() && v.getChannel() == member);
            if (! sounding)
                mpe.pressure[(size_t) member] = 0.0f;
        }
        else if (activeVoiceCount() == 0 || numHeld == 0)
            aftertouch = 0.0f;
    }
    else if (m.isPitchWheel())
    {
        const float bend = (float) (m.getPitchWheelValue() - 8192) / 8192.0f;
        if (member > 0) mpe.bend[(size_t) member] = bend;
        else bendNormalised = bend;
    }
    else if (m.isChannelPressure())
    {
        const float pressure = (float) m.getChannelPressureValue() / 127.0f;
        if (member > 0) mpe.pressure[(size_t) member] = pressure;
        else aftertouch = pressure;
    }
    else if (member > 0 && m.isController() && m.getControllerNumber() == 74)
        mpe.timbre[(size_t) member] = (float) m.getControllerValue() / 127.0f;
    else if (m.isAftertouch())
        aftertouch = (float) m.getAfterTouchValue() / 127.0f;   // latest poly pressure wins (not a running max)
    else if (m.isController())
    {
        const int cc = m.getControllerNumber();
        if (cc == 1)
            modWheel = (float) m.getControllerValue() / 127.0f;
        else if (cc == 64)
        {
            sustainDown = m.getControllerValue() >= 64;
            if (! sustainDown)
                for (auto& v : voices)
                    if (v.isActive() && v.sustained)
                    {
                        v.sustained = false;
                        v.release();
                    }
        }
        else if (cc == 120)
            reset();
        else if (cc == 123)
            allNotesOff();
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
        allNotesOff();
}

void SynthEngine::render (float* left, float* right, int numSamples, const Patch& patch, const Transport& transport, int blockOffset) noexcept
{
    if (numSamples > 0)
        ++instant;
    bendSemis = bendNormalised * patch[P::BendRange];
    readMpe (patch);

    int pos = 0;
    while (pos < numSamples)
    {
        const int n = std::min (Voice::kChunk, numSamples - pos);

        lfo1Value = lfo1.tick (n, transport, blockOffset + pos, (LfoShape) patch.choice (P::Lfo1Shape), patch.on (P::Lfo1Sync),
                               patch[P::Lfo1Rate], patch.choice (P::Lfo1Div), patch[P::Lfo1Phase] / 360.0f, patch[P::Lfo1Smooth]);
        lfo2Value = lfo2.tick (n, transport, blockOffset + pos, (LfoShape) patch.choice (P::Lfo2Shape), patch.on (P::Lfo2Sync),
                               patch[P::Lfo2Rate], patch.choice (P::Lfo2Div), patch[P::Lfo2Phase] / 360.0f, patch[P::Lfo2Smooth]);

        const auto ctx = makeContext (patch);
        for (auto& v : voices)
            if (v.isActive())
                v.render (left + pos, right + pos, n, ctx);

        pos += n;
    }
}

void SynthEngine::process (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, const Patch& patch, const Transport& transport) noexcept
{
    const int numSamples = buffer.getNumSamples();
    buffer.clear();
    if (buffer.getNumChannels() == 0)
        return;

    float* left = buffer.getWritePointer (0);
    float* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

    // Mono output: render right into a scratch-free path by reusing left twice is not possible,
    // so for mono we render stereo into left+left and halve at the end.
    float* r = right != nullptr ? right : left;

    int cursor = 0;
    for (const auto meta : midi)
    {
        const int at = std::clamp (meta.samplePosition, 0, numSamples);
        if (at > cursor)
        {
            render (left + cursor, r + cursor, at - cursor, patch, transport, cursor);
            cursor = at;
        }
        handleMidi (meta.getMessage(), patch);
    }

    if (cursor < numSamples)
        render (left + cursor, r + cursor, numSamples - cursor, patch, transport, cursor);

    if (right == nullptr)
        buffer.applyGain (0.5f);
}

} // namespace vf
