#include "DrumEngine.h"

namespace vf::drums
{

void DrumEngine::prepare (double sr) noexcept
{
    sampleRate = sr;
    for (auto& v : voices)
        v.prepare (sr);
    counter = 0;
}

void DrumEngine::reset() noexcept
{
    for (auto& v : voices)
        v.stop();
}

void DrumEngine::trigger (Row row, float velocity) noexcept
{
    for (auto& v : voices)
    {
        if (! v.isActive())
            continue;
        if (v.getRow() == row || (row == Row::ClosedHat && v.getRow() == Row::OpenHat))
            v.choke();
    }

    DrumVoice* target = nullptr;
    for (auto& v : voices)
        if (! v.isActive()) { target = &v; break; }
    if (target == nullptr)
        for (auto& v : voices)
            if (target == nullptr || v.getOrder() < target->getOrder())
                target = &v;                                   // steal the oldest

    seed = seed * 1664525u + 1013904223u;
    target->start (row, kit, velocity, ++counter, seed);
}

void DrumEngine::render (float* left, float* right, int n) noexcept
{
    for (auto& v : voices)
        if (v.isActive())
            v.render (left, right, n);
}

void DrumEngine::fadeAll (float ms) noexcept
{
    for (auto& v : voices)
        v.fade (ms);
}

int DrumEngine::activeVoices() const noexcept
{
    int c = 0;
    for (const auto& v : voices)
        c += v.isActive() ? 1 : 0;
    return c;
}

} // namespace vf::drums
