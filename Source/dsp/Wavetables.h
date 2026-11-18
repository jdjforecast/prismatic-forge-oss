#pragma once

#include <algorithm>
#include <array>
#include <vector>

namespace vf
{

// Band-limited, mip-mapped wavetables generated once at first use (thread-safe static init).
// 6 table sets x 8 frames x 37 mip levels (+ wrap guards: one before, three after each, for Hermite reads).
// SQ-02: four levels per octave, from 512 harmonics down to a sine; every level holds at least four samples per period
// of its top harmonic (4096-sample frames for the top octave, 2048 below), where a 4-point Hermite read leaves its
// images 93 dB down. Reads are Hermite within a frame, linear between frames and between two neighbouring levels
// (mipBlend), so a glide never steps at a level boundary; at four levels per octave the content is always complete up
// to 18.5 kHz at 44.1 kHz.
class Wavetables
{
public:
    static constexpr int kSize = 2048;            // samples per frame (levels up to 256 harmonics)
    static constexpr int kLargeSize = 4096;       // the top octave (up to 512 harmonics)
    static constexpr int kFrames = 8;
    static constexpr int kTopHarmonics = 512;     // mip 0
    static constexpr int kMipsPerOctave = 4;
    static constexpr int kMips = 9 * kMipsPerOctave + 1;   // mip m keeps harmonics 1 .. harmonics (m): 512 .. 1
    static constexpr int kNumTables = 6;          // matches choices::tables()
    static constexpr int kGuards = 4;             // [-1] and [size .. size + 2]

    static const Wavetables& get();

    // The highest harmonic mip m keeps: 512 x 2^(-m / 4), rounded down.
    static int harmonics (int mip) noexcept;
    // Samples per frame at mip m (kLargeSize or kSize).
    static int frameSize (int mip) noexcept { return harmonics (mip) > kSize / 8 ? kLargeSize : kSize; }

    // Sample 0 of a frame; [-1] and [size .. size + 2] wrap around.
    const float* frame (int table, int frameIndex, int mip) const noexcept
    {
        return data.data() + (size_t) (table * kFrames + frameIndex) * (size_t) perFrame + (size_t) offsets[(size_t) mip] + 1;
    }

    // The brightest mip whose aliases (if any) fold above 18 kHz.
    static int mipForFrequency (double f0, double sampleRate) noexcept;

    // The two mips to blend for f0: `mip` (the brightest safe one) faded towards mip + 1 by `fade` (0..1) as f0 rises,
    // reaching mip + 1 exactly where it becomes the brightest safe one: continuous in f0.
    static void mipBlend (double f0, double sampleRate, int& mip, float& fade) noexcept;

    // Reads one table at one position and level blend: set up once per sub-block (the frames, levels and weights do
    // not change inside it), then read per sample. Hermite within a frame, linear between frames and between mip and
    // mip + 1; the Hermite read is linear in its four samples, so frames and levels are blended on the samples first
    // and the curve is evaluated once.
    struct Reader
    {
        const float* a0 = nullptr;                // frame f0 at mip (and f1, mip + 1 when blended)
        const float* a1 = nullptr;
        const float* b0 = nullptr;
        const float* b1 = nullptr;
        float fr = 0.0f, fade = 0.0f;
        double size = kSize, sizeB = kSize;
        bool frames = false, levels = false, sizesDiffer = false;

        // The read, one mode at a time (SQ-12): the oscillator picks the mode once per chunk, so the per-sample read has
        // no branches. Each is exactly read()'s arithmetic for that mode.
        enum class Mode { Plain, Frames, Levels, Both, Split };
        Mode mode() const noexcept
        {
            return sizesDiffer ? Mode::Split : ! levels && ! frames ? Mode::Plain : ! levels ? Mode::Frames : ! frames ? Mode::Levels : Mode::Both;
        }
        template <Mode M>
        inline float readAs (double phase) const noexcept
        {
            if constexpr (M == Mode::Split)
            {
                const float a = readLevel (a0, a1, size, phase);
                return a + fade * (readLevel (b0, b1, sizeB, phase) - a);
            }
            else
            {
                const double x = phase * size;
                const int i = (int) x;
                const float t = (float) (x - i);
                const float* p0 = a0 + i;
                if constexpr (M == Mode::Plain)
                    return hermite (p0, 0, t);
                else
                {
                    float v[4];
                    if constexpr (M == Mode::Frames)
                    {
                        const float* p1 = a1 + i;
                        for (int j = 0; j < 4; ++j) v[j] = p0[j - 1] + fr * (p1[j - 1] - p0[j - 1]);
                    }
                    else if constexpr (M == Mode::Levels)
                    {
                        const float* q0 = b0 + i;
                        for (int j = 0; j < 4; ++j) v[j] = p0[j - 1] + fade * (q0[j - 1] - p0[j - 1]);
                    }
                    else
                    {
                        const float* p1 = a1 + i;
                        const float* q0 = b0 + i;
                        const float* q1 = b1 + i;
                        for (int j = 0; j < 4; ++j)
                        {
                            const float a = p0[j - 1] + fr * (p1[j - 1] - p0[j - 1]);
                            const float b = q0[j - 1] + fr * (q1[j - 1] - q0[j - 1]);
                            v[j] = a + fade * (b - a);
                        }
                    }
                    return hermite (v + 1, 0, t);
                }
            }
        }

        // phase in [0, 1). The same as readAs<mode()> (one copy of the arithmetic, review 2026-10-13 M7).
        inline float read (double phase) const noexcept
        {
            switch (mode())
            {
                case Mode::Plain:  return readAs<Mode::Plain> (phase);
                case Mode::Frames: return readAs<Mode::Frames> (phase);
                case Mode::Levels: return readAs<Mode::Levels> (phase);
                case Mode::Both:   return readAs<Mode::Both> (phase);
                case Mode::Split:  return readAs<Mode::Split> (phase);
            }
            return 0.0f;
        }

    private:
        inline float readLevel (const float* f0, const float* f1, double n, double phase) const noexcept
        {
            const double x = phase * n;
            const int i = (int) x;
            const float t = (float) (x - i);
            const float sa = hermite (f0, i, t);
            return frames ? sa + fr * (hermite (f1, i, t) - sa) : sa;
        }
    };

    // The tables before SQ-02, for engines 1 and 2 (sets saved before engine 3 keep their sound): 11 octave levels of
    // 2048 samples, mip m keeps harmonics 1 .. 1024 >> m, read with linear interpolation, no level blend.
    static constexpr int kLegacyMips = 11, kLegacyStride = kSize + 1, kLegacyHarmonics = 1024;
    static int legacyMipFor (double f0, double sampleRate) noexcept;

    struct LegacyReader
    {
        const float* a0 = nullptr;
        const float* a1 = nullptr;
        float fr = 0.0f;

        inline float read (double phase) const noexcept
        {
            const double x = phase * kSize;
            const int i = std::min ((int) x, kSize - 1);   // a phase rounded up to 1.0 stays in the frame
            const float t = (float) (x - i);
            const float sa = a0[i] + t * (a0[i + 1] - a0[i]);
            if (fr <= 0.0f)
                return sa;
            const float sb = a1[i] + t * (a1[i + 1] - a1[i]);
            return sa + fr * (sb - sa);
        }
    };

    LegacyReader legacyReader (int table, float position, int mip) const noexcept
    {
        LegacyReader r;
        const float fp = position * (kFrames - 1);
        const int f0 = std::clamp ((int) fp, 0, kFrames - 1);
        const int f1 = f0 < kFrames - 1 ? f0 + 1 : f0;
        r.fr = f1 == f0 ? 0.0f : fp - (float) f0;
        const int m = std::clamp (mip, 0, kLegacyMips - 1);
        r.a0 = legacy.data() + ((size_t) ((table * kFrames + f0) * kLegacyMips + m)) * kLegacyStride;
        r.a1 = legacy.data() + ((size_t) ((table * kFrames + f1) * kLegacyMips + m)) * kLegacyStride;
        return r;
    }

    Reader reader (int table, float position, int mip, float fade) const noexcept
    {
        Reader r;
        const float fp = position * (kFrames - 1);
        const int f0 = std::clamp ((int) fp, 0, kFrames - 1);
        const int f1 = f0 < kFrames - 1 ? f0 + 1 : f0;
        r.fr = f1 == f0 ? 0.0f : fp - (float) f0;
        r.frames = r.fr > 0.0f;
        r.levels = fade > 0.0f && mip < kMips - 1;
        r.fade = fade;
        r.a0 = frame (table, f0, mip);
        r.a1 = frame (table, f1, mip);
        r.size = sizes[(size_t) mip];
        if (r.levels)
        {
            r.b0 = frame (table, f0, mip + 1);
            r.b1 = frame (table, f1, mip + 1);
            r.sizeB = sizes[(size_t) mip + 1];
            r.sizesDiffer = sizes[(size_t) mip + 1] != sizes[(size_t) mip];
        }
        return r;
    }

    // One sample (tests, the UI): a reader for one read.
    float read (int table, float position, int mip, float fade, double phase) const noexcept
    {
        return reader (table, position, mip, fade).read (phase);
    }

private:
    Wavetables();

    // 4-point, 3rd-order Hermite (Catmull-Rom) between a[i] and a[i + 1].
    static inline float hermite (const float* a, int i, float t) noexcept
    {
        const float ym1 = a[i - 1], y0 = a[i], y1 = a[i + 1], y2 = a[i + 2];
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return ((c3 * t + c2) * t + c1) * t + y0;
    }

    std::vector<float> data;
    std::vector<float> legacy;                    // engines 1 and 2
    std::array<int, kMips> sizes {}, offsets {};  // per mip, within a frame's block of levels
    int perFrame = 0;                             // floats per frame (all its levels, guards included)
};

} // namespace vf
