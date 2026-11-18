#include "DrumMachine.h"
#include "VibeEngine.h"

namespace vf
{

void DrumMachine::prepare (double sr) noexcept
{
    sampleRate = sr;
    reset();
}

void DrumMachine::reset() noexcept
{
    lastPpq = -1.0e12;
    lastRollPpq.fill (-1.0e12);
    lastLinePpq.fill (-1.0e12);
    expectedPpq = -1.0;
    nextBlockSample = -1;
    hitCount = 0;
    numOffs = 0;
    wasRunning = false;
    currentStep = -1;
}

double DrumMachine::stepBeats (const vibe::DrumLane& lane) noexcept
{
    return lane.rate >= 0 ? VibeEngine::rateToBeats (lane.rate) : 0.25;
}

void DrumMachine::flushOffs (EventList& midiOut, int numSamples, bool all) noexcept
{
    int kept = 0;
    for (int i = 0; i < numOffs; ++i)
    {
        const auto& o = offs[(size_t) i];
        const int64_t at = o.due - sampleClock;
        if (all || at < numSamples)
            midiOut.add (MidiEvent::noteOff (all ? 0 : (int) juce::jlimit<int64_t> (0, numSamples - 1, at), o.note, o.channel));
        else
            offs[(size_t) kept++] = o;
    }
    numOffs = kept;
}

void DrumMachine::process (const vibe::DrumLane& lane, float swing, const Transport& t, int numSamples, bool running,
                           EventList& midiOut, const vibe::Groove& groove, uint32_t seed, const vibe::Feel& feel) noexcept
{
    hitCount = 0;
    playedCount = 0;
    const double spb = t.samplesPerBeat();

    // Host loop / jump back: the steps before the new position may play again.
    if (expectedPpq >= 0.0 && t.ppqAtStart < expectedPpq - 1.0e-3)
    {
        lastPpq = -1.0e12;
        lastRollPpq.fill (-1.0e12);
        lastLinePpq.fill (-1.0e12);
    }
    expectedPpq = t.ppqAtStart + numSamples / spb;

    const bool active = lane.enabled && running;
    if (! active)
    {
        if (wasRunning)
        {
            flushOffs (midiOut, numSamples, true);
            currentStep = -1;
        }
        wasRunning = false;
        nextBlockSample = -1;
        sampleClock += numSamples;
        return;
    }
    wasRunning = true;

    const bool toKit = lane.output != vibe::DrumOutput::MidiOut;
    const bool toMidi = lane.output != vibe::DrumOutput::Kit;
    const double sb = stepBeats (lane);
    const double swingOffset = swing * 0.5 * sb;
    const double p0 = t.ppqAtStart;
    const int length = juce::jlimit (1, vibe::kMaxSteps, lane.length);
    const int64_t noteLength = (int64_t) std::max (1.0, 0.5 * sb * spb);

    flushOffs (midiOut, numSamples, false);
    const double halfSample = 0.5 / spb;
    const int64_t start = (int64_t) std::floor (p0 * spb + 0.5);
    const int64_t blockStart = nextBlockSample >= 0 && std::llabs (start - nextBlockSample) <= 2 ? nextBlockSample : start;
    nextBlockSample = blockStart + numSamples;
    // A step's time: swing delays odd steps; the groove (PF-052) and the human feel (PF-062) move it.
    auto stepTime = [&] (int64_t k)
    {
        return (double) k * sb + ((k & 1) != 0 ? swingOffset : 0.0) + vibe::stepOffsetBeats (groove, feel, k, sb, 100u, seed, t.bpm);
    };
    // Kit hits stay in time order (the processor plays them in order): grid, roll and line hits interleave.
    auto insert = [] (std::array<Hit, 128>& list, int& count, Hit h)
    {
        if (count >= (int) list.size())
            return;
        int pos = count++;
        while (pos > 0 && list[(size_t) pos - 1].sample > h.sample) { list[(size_t) pos] = list[(size_t) pos - 1]; --pos; }
        list[(size_t) pos] = h;
    };
    auto emit = [&] (int v, int vel, int sample)
    {
        const Hit h { sample, (uint8_t) v, (uint8_t) vel };
        insert (playedHits, playedCount, h);
        if (toKit)
            insert (hits, hitCount, h);
        if (toMidi && numOffs < (int) offs.size())
        {
            const int note = vibe::drumNote (v);
            midiOut.add (MidiEvent::noteOn (sample, note, (uint8_t) vel, lane.channel));
            offs[(size_t) numOffs++] = { sampleClock + sample + noteLength, (uint8_t) note, lane.channel };
        }
    };
    for (int64_t k = (int64_t) std::floor ((p0 - swingOffset) / sb) - 1;; ++k)
    {
        const double time = stepTime (k);
        // Whole samples of the ppq axis: a step on a block boundary belongs to exactly one block.
        int64_t at = (int64_t) std::floor (time * spb + 0.5) - blockStart;
        if (at >= numSamples) break;
        // Pushed ahead of its place (a negative shift, jitter or groove) into a block that did not play it - the first
        // after play or a loop jump: it plays at the block's start rather than never.
        if (at < 0 && time > lastPpq + halfSample)
            if (const int64_t nominal = (int64_t) std::floor (((double) k * sb + ((k & 1) != 0 ? swingOffset : 0.0)) * spb + 0.5) - blockStart;
                nominal >= 0 && nominal < numSamples)
                at = 0;
        const int step = (int) (((k % length) + length) % length);
        const auto g = vibe::grooveAt (groove, (double) k * sb, sb, t.bpm);
        auto plays = [&] (int v)                        // a row with a pattern line plays the line, not its grid (AL-06)
        {
            const int chance = lane.chance[(size_t) v][(size_t) step];   // SEQ-4: 100 (every set before it) rolls no dice
            return ! lane.lines[(size_t) v].active() && lane.vel[(size_t) v][(size_t) step] > 0
                && vibe::groovePlays (g.probability, k, 100u + (uint32_t) v, seed)
                && (chance >= 100 || VibeEngine::stepPlays ((float) chance / 100.0f, k, length, (uint32_t) (vibe::kLanes + v), seed));
        };
        auto velocity = [&] (int v, float scale)
        {
            const float jitter = feel.velocityJitter > 0.0f ? vibe::feelVelocity (feel, k, 100u + (uint32_t) v, seed) : 1.0f;
            return juce::jlimit (1, 127, (int) std::lround ((float) lane.vel[(size_t) v][(size_t) step] * g.velocity * jitter * scale));
        };
        if (at >= 0 && time > lastPpq + halfSample)
        {
            lastPpq = time;
            currentStep = step;
            for (int v = 0; v < vibe::kDrumVoices; ++v)
                if (plays (v))
                    emit (v, velocity (v, 1.0f), (int) at);
        }
        // Rolls (PF-062): the step's hit again, evenly up to the next step's real time (swing and groove included),
        // a touch softer. Each voice remembers its last roll hit, so each plays once, whichever block it falls in.
        int rolls = 0;
        for (int v = 0; v < vibe::kDrumVoices; ++v)
            rolls = std::max (rolls, (int) lane.roll[(size_t) v][(size_t) step]);
        if (rolls < 2)
            continue;
        const double next = stepTime (k + 1);
        for (int v = 0; v < vibe::kDrumVoices; ++v)
        {
            const int r = lane.roll[(size_t) v][(size_t) step];
            if (r < 2 || ! plays (v))
                continue;
            for (int j = 1; j < r; ++j)
            {
                const double sub = time + (next - time) * (double) j / (double) r;
                const int64_t subAt = (int64_t) std::floor (sub * spb + 0.5) - blockStart;
                if (subAt < 0 || subAt >= numSamples || sub <= lastRollPpq[(size_t) v] + halfSample)
                    continue;                                   // another block's, or played already
                lastRollPpq[(size_t) v] = sub;
                emit (v, velocity (v, vibe::kRollRepeat), (int) subAt);
            }
        }
    }
    // Pattern lines (AL-06): each hit at its exact beat in the line's period (no swing or groove: the line is the
    // timing), repeating every `cycles` bars. Each row remembers its last hit, so each plays once, whichever block.
    for (int row = 0; row < vibe::kDrumVoices; ++row)
    {
        const auto& line = lane.lines[(size_t) row];
        if (! line.active())
            continue;
        const double period = 4.0 * line.cycles;
        for (auto m = (int64_t) std::floor (p0 / period) - 1;; ++m)
        {
            const double base = (double) m * period;
            if ((int64_t) std::floor (base * spb + 0.5) - blockStart >= numSamples)
                break;
            for (int i = 0; i < line.count; ++i)
            {
                const auto& h = line.hits[(size_t) i];
                const double time = base + h.beat;
                const int64_t at = (int64_t) std::floor (time * spb + 0.5) - blockStart;
                if (at >= numSamples)
                    break;                                       // hits are in time order
                if (at < 0 || time <= lastLinePpq[(size_t) row] + halfSample)
                    continue;
                lastLinePpq[(size_t) row] = time;
                if (vibe::groovePlays (h.probability, m * vibe::kLineHits + i, 200u + (uint32_t) row, seed))
                    emit (h.voice >= 0 ? h.voice : row, h.velocity, (int) at);
            }
        }
    }

    // Offs that fall inside this block (short steps at slow block sizes).
    int kept = 0;
    for (int i = 0; i < numOffs; ++i)
    {
        const auto& o = offs[(size_t) i];
        const int64_t at = o.due - sampleClock;
        if (at < numSamples)
            midiOut.add (MidiEvent::noteOff ((int) juce::jlimit<int64_t> (0, numSamples - 1, at), o.note, o.channel));
        else
            offs[(size_t) kept++] = o;
    }
    numOffs = kept;
    sampleClock += numSamples;
}

} // namespace vf
