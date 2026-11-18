#include "SeqHistory.h"

namespace vf::vibe
{

const std::vector<P>& vibeParams()
{
    static const std::vector<P> ps = []
    {
        std::vector<P> v;
        for (const auto& s : paramTable())
            if (s.group == "vibe")
                v.push_back (s.index);
        return v;
    }();
    return ps;
}

namespace
{
    std::vector<bool> changedParams (const std::vector<float>& a, const std::vector<float>& b)
    {
        std::vector<bool> touch (std::max (a.size(), b.size()), false);
        for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
            touch[i] = std::abs (a[i] - b[i]) > 1.0e-6f;
        return touch;
    }
}

uint32_t History::record (const juce::String& name, const VibeState& before, const VibeState& after)
{
    if (before == after)
        return 0;
    redos.clear();
    if (gestureOpen && gestureStep != 0 && ! undos.empty() && undos.back().id == gestureStep && undos.back().name == name)
    {
        undos.back().paramsAfter = after.params;              // the drag goes on: still one step
        return topId();
    }
    undos.push_back ({ name, nextId++, compact (before.seq), before.params, after.params, before.sounds });
    while ((int) undos.size() > kMaxSteps)
        undos.pop_front();
    if (gestureOpen)
        gestureStep = undos.back().id;
    return topId();
}

std::optional<History::Restore> History::undo (const VibeState& current)
{
    if (undos.empty())
        return std::nullopt;
    auto step = std::move (undos.back());
    undos.pop_back();
    Restore r { { expand (step.seq), step.paramsBefore, step.sounds }, changedParams (step.paramsBefore, step.paramsAfter), step.name };
    step.seq = compact (current.seq);                        // redo gives back what was there when Undo was pressed
    step.sounds = current.sounds;
    redos.push_back (std::move (step));
    gestureStep = 0;
    return r;
}

std::optional<History::Restore> History::redo (const VibeState& current)
{
    if (redos.empty())
        return std::nullopt;
    auto step = std::move (redos.back());
    redos.pop_back();
    Restore r { { expand (step.seq), step.paramsAfter, step.sounds }, changedParams (step.paramsBefore, step.paramsAfter), step.name };
    step.seq = compact (current.seq);
    step.sounds = current.sounds;
    undos.push_back (std::move (step));
    gestureStep = 0;
    return r;
}

Sequencer History::compact (Sequencer s)
{
    for (auto& line : s.drums.lines)
        line = {};
    return s;
}

Sequencer History::expand (Sequencer s)
{
    // As sequencerFromXml: a line that does not compile (with its own grammar) keeps its text and the grid row plays.
    for (size_t v = 0; v < s.drums.lines.size(); ++v)
    {
        const auto compiled = compileLine (s.drums.lineText[v], s.drums.lineGrammar[v]);
        s.drums.lines[v] = compiled.ok ? compiled.line : CompiledLine {};
    }
    return s;
}

} // namespace vf::vibe
