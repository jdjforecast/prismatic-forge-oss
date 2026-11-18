#pragma once

#include <algorithm>
#include <array>

namespace vf
{
// FIX-04: a short stereo delay line read at whole-sample taps, so the drum bus waits for the voices' oversampling and
// the drive's. Fixed capacity: nothing allocates, on any thread. push() a sub-block, then read() it back through each
// tap. A tap whose delay changes fades from the old delay to the new one over kFade samples, carried across sub-blocks
// (review: a 1-sample host block fades as smoothly as a 64-sample one), so a Quality change while a hit rings does not
// click; a change during a fade restarts it from the delay it was heading for.
class BusDelay
{
public:
    static constexpr int kCapacity = 128;                  // a power of two
    static constexpr int kMaxBlock = 64;                   // the longest sub-block push() takes
    static constexpr int kMaxDelay = kCapacity - kMaxBlock;
    static constexpr int kFade = 64;

    struct Tap
    {
        int delay = -1;                                    // -1: not read yet (the first read takes its delay at once)
        int from = 0, fadeLeft = 0;
    };

    void clear() noexcept
    {
        bufL.fill (0.0f);
        bufR.fill (0.0f);
        write = 0;
    }

    void push (const float* left, const float* right, int n) noexcept
    {
        n = std::clamp (n, 0, kMaxBlock);
        for (int i = 0; i < n; ++i)
        {
            bufL[(size_t) write] = left[i];
            bufR[(size_t) write] = right[i];
            write = (write + 1) & kMask;
        }
    }

    // The n samples just pushed, through `tap`, now heading for `delay`, into (left, right). The output may be the
    // buffers just pushed: everything read is in the line already.
    void read (Tap& tap, int delay, float* left, float* right, int n) const noexcept
    {
        n = std::clamp (n, 0, kMaxBlock);
        delay = std::clamp (delay, 0, kMaxDelay);
        if (tap.delay < 0)
            tap = { delay, delay, 0 };
        else if (delay != tap.delay)
            tap = { delay, tap.delay, kFade };
        const int first = write - n;
        for (int i = 0; i < n; ++i)
        {
            const auto b = (size_t) ((first + i - tap.delay) & kMask);
            if (tap.fadeLeft <= 0)
            {
                left[i] = bufL[b];
                right[i] = bufR[b];
                continue;
            }
            const float t = 1.0f - (float) --tap.fadeLeft / (float) kFade;
            const auto a = (size_t) ((first + i - tap.from) & kMask);
            left[i] = bufL[a] + t * (bufL[b] - bufL[a]);
            right[i] = bufR[a] + t * (bufR[b] - bufR[a]);
        }
    }

private:
    static constexpr int kMask = kCapacity - 1;
    static_assert ((kCapacity & kMask) == 0, "the capacity is a power of two");
    std::array<float, kCapacity> bufL {}, bufR {};
    int write = 0;
};
} // namespace vf
