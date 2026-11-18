#pragma once

#include "../params/Patch.h"
#include <juce_events/juce_events.h>
#include <atomic>

namespace vf
{

// Applies a complete Patch atomically (no torn parameter states, no clicks):
//  1. message thread: request (patch) -> SPSC slot carrying its own sequence number
//  2. audio thread (per 64-sample sub-block): fade out ~12 ms; at the next sub-block boundary
//     (gain already 0) swap the Sound/Fx/macro values in as an override, ack, fade back in
//  3. message thread: after the ack, writes the same values to the host parameters, marks synced
//  4. audio thread: drops the override at the start of a block once synced (host values now match)
class PatchApplier
{
public:
    static bool isOverridden (P p) noexcept { return overrideMask()[(size_t) idx (p)]; }
    static void warm() noexcept { (void) overrideMask(); }   // build statics off the audio thread

    // ---- message thread -------------------------------------------------------------
    // Returns false if an apply is still in flight (caller retries later with the newest patch).
    bool request (const Patch& p)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        if (busy())
            return false;
        int s1, n1, s2, n2;
        fifo.prepareToWrite (1, s1, n1, s2, n2);
        if (n1 == 0)
            return false;
        const auto seq = requestedSeq.load() + 1;
        slots[(size_t) s1] = { p, seq };
        requestedSeq.store (seq, std::memory_order_release);   // before publishing the slot
        fifo.finishedWrite (1);
        return true;
    }

    // Call from a message-thread timer. Invokes syncHost(patch) once per acknowledged apply.
    template <typename SyncFn>
    void messageTick (SyncFn&& syncHost)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        const auto acked = ackSeq.load (std::memory_order_acquire);
        if (acked != syncedSeq.load() && acked == requestedSeq.load())
        {
            syncHost (applied);                 // audio will not touch 'applied' until the next request
            syncedSeq.store (acked, std::memory_order_release);
        }
    }

    // Abandon any in-flight apply (e.g. the host restored a whole state).
    void cancel()
    {
        JUCE_ASSERT_MESSAGE_THREAD
        cancelRequested.store (true, std::memory_order_release);
        syncedSeq.store (requestedSeq.load(), std::memory_order_release);
    }

    bool busy() const noexcept { return requestedSeq.load() != syncedSeq.load(); }

    // ---- audio thread ---------------------------------------------------------------
    // Once per host block, BEFORE reading host parameter values: drops the override when synced.
    void audioBeginBlock() noexcept
    {
        if (cancelRequested.exchange (false, std::memory_order_acq_rel))
        {
            drainFifo();
            overrideActive = false;
            if (state != State::Idle)
                state = State::FadingIn;
        }

        if (overrideActive && state == State::Idle
            && syncedSeq.load (std::memory_order_acquire) == appliedSeq)
            overrideActive = false;
    }

    // Once per sub-block. Returns true when the swap happened at the start of this sub-block
    // (the caller re-applies the override, snaps smoothing and resets DSP state; gain is 0 here).
    bool audioBeginSubBlock (int numSamples, double sampleRate) noexcept
    {
        bool swapped = false;
        const float step = (float) numSamples / (float) (0.012 * sampleRate);
        fadeStart = fade;

        switch (state)
        {
            case State::Idle:
                if (fifo.getNumReady() > 0)
                {
                    drainFifo();          // keeps only the newest slot in `incoming`
                    state = State::FadingOut;
                    fade = std::fmax (0.0f, fade - step);
                    if (fade <= 0.0f) state = State::SwapPending;
                }
                break;

            case State::FadingOut:
                fade = std::fmax (0.0f, fade - step);
                if (fade <= 0.0f) state = State::SwapPending;
                break;

            case State::SwapPending:
                applied = incoming.patch;
                appliedSeq = incoming.seq;
                overrideActive = true;
                ackSeq.store (appliedSeq, std::memory_order_release);
                swapped = true;
                fadeStart = 0.0f;
                fade = std::fmin (1.0f, step);
                state = fade >= 1.0f ? State::Idle : State::FadingIn;
                break;

            case State::FadingIn:
                fade = std::fmin (1.0f, fade + step);
                if (fade >= 1.0f) state = State::Idle;
                break;
        }
        return swapped;
    }

    void audioApplyOverride (Patch& target) const noexcept
    {
        if (! overrideActive)
            return;
        const auto& mask = overrideMask();
        for (size_t i = 0; i < (size_t) kNumParams; ++i)
            if (mask[i])
                target.v[i] = applied.v[i];
    }

    float fadeStartGain() const noexcept { return fadeStart; }
    float fadeEndGain() const noexcept   { return fade; }
    bool isOverrideActive() const noexcept { return overrideActive; }

private:
    struct Slot { Patch patch; uint32_t seq = 0; };
    enum class State { Idle, FadingOut, SwapPending, FadingIn };

    void drainFifo() noexcept
    {
        int s1, n1, s2, n2;
        fifo.prepareToRead (fifo.getNumReady(), s1, n1, s2, n2);
        if (n1 + n2 > 0)
            incoming = slots[(size_t) (n2 > 0 ? s2 + n2 - 1 : s1 + n1 - 1)];
        fifo.finishedRead (n1 + n2);
    }

    static const std::array<bool, kNumParams>& overrideMask()
    {
        static const std::array<bool, kNumParams> mask = []
        {
            std::array<bool, kNumParams> m {};
            for (int i = 0; i < kNumParams; ++i)
            {
                const auto p = (P) i;
                const auto& s = spec (p);
                const bool macro = i >= idx (P::MacroEnergy) && i <= idx (P::MacroTexture);
                m[(size_t) i] = s.scope == Scope::Sound || s.scope == Scope::Fx || macro;
            }
            return m;
        }();
        return mask;
    }

    juce::AbstractFifo fifo { 4 };
    std::array<Slot, 4> slots {};
    std::atomic<uint32_t> requestedSeq { 0 }, ackSeq { 0 }, syncedSeq { 0 };
    std::atomic<bool> cancelRequested { false };

    // audio-thread state
    State state = State::Idle;
    Slot incoming;
    Patch applied;
    uint32_t appliedSeq = 0;
    bool overrideActive = false;
    float fade = 1.0f, fadeStart = 1.0f;
};

} // namespace vf
