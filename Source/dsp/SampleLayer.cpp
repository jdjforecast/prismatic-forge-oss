#include "SampleLayer.h"
#include <cmath>

namespace vf
{

void SampleLayer::start (const SampleData* data, const Settings& s, uint32_t seed) noexcept
{
    rng = FastRandom (seed);
    finished = false;
    samplesToNextGrain = 0.0;
    for (auto& g : grains)
        g.active = false;

    playPos = data != nullptr ? (double) s.start * (double) data->length() : 0.0;
}

void SampleLayer::spawnGrain (const SampleData& data, const Settings& s) noexcept
{
    Grain* slot = nullptr;
    for (auto& g : grains)
        if (! g.active) { slot = &g; break; }
    if (slot == nullptr)
        return;

    const double len = (double) data.length();
    const double rateScale = data.sampleRate / sampleRate;
    const double pitchJitter = s.pitchRand > 0.0f ? std::exp2 ((double) (rng.bipolar() * s.pitchRand) / 12.0) : 1.0;
    const bool reversed = rng.uniform() < s.reverse;

    slot->active = true;
    slot->age = 0;
    slot->length = std::max (8, (int) (s.grainSizeMs * 0.001 * sampleRate));
    slot->step = s.pitchRatio * pitchJitter * rateScale * (reversed ? -1.0 : 1.0);

    double centre = ((double) s.grainPos + (double) (rng.bipolar() * s.spray) * 0.25) * len;
    const double span = std::abs (slot->step) * slot->length;
    centre = std::fmin (std::fmax (centre, reversed ? span : 0.0), std::fmax (0.0, len - (reversed ? 1.0 : span) - 1.0));
    slot->pos = centre;

    const float pan = rng.bipolar() * s.spray;
    const float angle = (pan + 1.0f) * 0.25f * 3.14159265f;
    slot->panL = std::cos (angle);
    slot->panR = std::sin (angle);
}

void SampleLayer::render (const SampleData* data, const Settings& s, float* left, float* right, int n,
                          float gainStart, float gainEnd) noexcept
{
    if (data == nullptr || data->length() < 16 || (gainStart <= 0.0f && gainEnd <= 0.0f))
        return;

    const float gStep = (gainEnd - gainStart) / (float) n;
    const bool stereo = data->channels() > 1;

    if (! s.granular)
    {
        if (finished)
            return;

        const double step = s.pitchRatio * data->sampleRate / sampleRate;
        const double len = (double) data->length() - 2.0;
        const double loopStart = (double) s.start * len;

        for (int i = 0; i < n; ++i)
        {
            if (playPos >= len)
            {
                if (s.loop && len - loopStart > 64.0)
                    playPos = loopStart + std::fmod (playPos - len, len - loopStart);
                else { finished = true; return; }
            }
            const float g = gainStart + gStep * (float) i;
            const float l = data->read (0, playPos);
            const float r = stereo ? data->read (1, playPos) : l;
            left[i] += l * g;
            right[i] += r * g;
            playPos += step;
        }
        return;
    }

    // Granular
    const double interval = sampleRate / std::fmax (0.5f, s.grainDensity);
    const float overlap = s.grainDensity * s.grainSizeMs * 0.001f;
    const float norm = 1.0f / std::sqrt (std::fmax (1.0f, overlap));

    for (int i = 0; i < n; ++i)
    {
        samplesToNextGrain -= 1.0;
        if (samplesToNextGrain <= 0.0)
        {
            spawnGrain (*data, s);
            samplesToNextGrain += interval * (0.75 + 0.5 * rng.uniform());
        }

        float l = 0.0f, r = 0.0f;
        for (auto& g : grains)
        {
            if (! g.active)
                continue;
            const float w = 0.5f - 0.5f * std::cos (6.2831853f * (float) g.age / (float) g.length);
            const float sl = data->read (0, g.pos);
            const float sr = stereo ? data->read (1, g.pos) : sl;
            l += sl * w * g.panL;
            r += sr * w * g.panR;
            g.pos += g.step;
            if (++g.age >= g.length)
                g.active = false;
        }

        const float gain = (gainStart + gStep * (float) i) * norm * 1.41f;
        left[i] += l * gain;
        right[i] += r * gain;
    }
}

} // namespace vf
