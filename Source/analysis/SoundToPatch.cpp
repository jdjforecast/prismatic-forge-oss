#include "SoundToPatch.h"
#include "SoundMatcher.h"
#include "../ml/Features.h"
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

juce::File model (juce::String* error)
{
    return ml::modelInPack ("ai", "models/sound_to_patch.mlmodelc", error);
}

Patch fromOutputs (const ml::Features& outputs)
{
    Patch base = Patch::defaults();
    matcher::stripTimeFx (base);
    const auto params = outputs.find ("params"), table = outputs.find ("table"), filter = outputs.find ("filter");
    if (table != outputs.end() && ! table->second.data.empty())
    {
        const auto& t = table->second.data;
        base[P::ATable] = (float) std::min ((int) (std::max_element (t.begin(), t.end()) - t.begin()), (int) spec (P::ATable).choices.size() - 1);
    }
    if (filter != outputs.end() && ! filter->second.data.empty())
    {
        const auto& f = filter->second.data;
        const auto k = (size_t) (std::max_element (f.begin(), f.end()) - f.begin());
        base[P::FltType] = (float) filters()[std::min (k, filters().size() - 1)];
    }
    if (params == outputs.end() || (int) params->second.data.size() < matcher::searchDimensions())
        return base;
    std::vector<float> x (params->second.data.begin(), params->second.data.begin() + matcher::searchDimensions());
    return matcher::fromSearchVector (base, x);
}

std::optional<Patch> guess (const juce::AudioBuffer<float>& audio, double sampleRate, const juce::File& modelDir)
{
    if (! modelDir.isDirectory() || audio.getNumSamples() == 0)
        return std::nullopt;
    ml::Tensor t { { 1, 2, ml::soundToPatchSpec().bins, ml::kSoundToPatchFrames }, ml::soundToPatchFeatures (audio, sampleRate) };
    const auto r = ml::ModelHost::shared().predictNow ({ modelDir, ml::ComputeUnits::All }, { { { "mel", t } } });
    if (! r.ok || r.outputs.empty())
        return std::nullopt;
    return fromOutputs (r.outputs[0]);
}

} // namespace vf::soundtopatch
