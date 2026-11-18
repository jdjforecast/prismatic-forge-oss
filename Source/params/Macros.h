#pragma once

#include "Patch.h"

namespace vf
{

// The 8 macros never change stored parameters; they bend an "effective" copy of the patch.
// At 0.5 a macro is neutral (the patch sounds exactly as generated). Towards 0 / 1 each target
// moves piecewise-linearly from its current value to a musical extreme.
struct MacroTarget
{
    P param;
    float low;          // value at macro = 0
    float high;         // value at macro = 1
    bool logScale = false;
    P enableSwitch = P::Count;   // effect switch forced on when the macro pushes past neutral
};

const std::vector<MacroTarget>& macroTargets (int macroIndex);   // 0..7 (Energy..Texture)

// out = base with all macros applied. Safe on the audio thread (no allocation).
void applyMacros (const Patch& base, Patch& out) noexcept;

} // namespace vf
