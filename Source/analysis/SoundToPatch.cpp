#include "SoundToPatch.h"
#include "SoundMatcher.h"
#include "../params/ParamTable.h"
#include <algorithm>

namespace vf::soundtopatch
{

const std::vector<FilterType>& filters()
{
    static const std::vector<FilterType> list { FilterType::LP12, FilterType::LP24, FilterType::Ladder, FilterType::Diode,
                                                FilterType::BP, FilterType::HP };
    return list;
}

int filterClass (int filterType)
{
    const auto& list = filters();
    for (size_t i = 0; i < list.size(); ++i)
        if ((int) list[i] == filterType) return (int) i;
    return 1;
}

// Built without the model code (VF_WITH_ML=0): no model, so the matcher starts from its own guesses (no AI pack's path).
juce::File model (juce::String* error)
{
    if (error != nullptr) *error = "This build has no model code (VF_WITH_ML=0)";
    return {};
}

std::optional<Patch> guess (const juce::AudioBuffer<float>&, double, const juce::File&)
{
    return std::nullopt;
}

} // namespace vf::soundtopatch
