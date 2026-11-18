#pragma once

#include <juce_core/juce_core.h>
#include <string>
#include <unordered_map>
#include <vector>

// B3: the C++ front ends of the LAION-CLAP models in the AI pack (tools/ml/convert_clap.py). Plain C++, no Core ML:
// the log-mel the audio encoder reads and the RoBERTa tokenizer the text encoder reads, each matched to the reference
// implementation (Hugging Face transformers' ClapFeatureExtractor and RobertaTokenizer, Apache-2.0) by golden files in
// Tests/fixtures/ml. Worker threads only (they allocate).
namespace vf::ml::clap
{

constexpr double kSampleRate = 48000.0;
constexpr int kSamples = 480000;          // 10 s
constexpr int kFrames = 1001;             // 1 + kSamples / hop
constexpr int kMels = 64;
constexpr int kTextLength = 77;           // LAION-CLAP's text length: <s>, up to 75 tokens, </s>, <pad>s

// The audio encoder's input: (kFrames x kMels, frame-major) log-mel in dB of mono 48 kHz audio. Shorter audio is
// repeated (whole copies) and zero-padded to 10 s, longer audio is cut to its first 10 s ("rand_trunc" picks a random
// 10 s; we keep it deterministic). Periodic Hann window of 1024, hop 480, centred frames (reflect padding), power
// spectrum, 64 Slaney mel filters from 50 Hz to 14 kHz (Slaney area normalisation), 10 log10 (max (1e-10, mel)).
std::vector<float> logMel (const float* mono, int numSamples);

// RoBERTa's byte-level BPE (GPT-2's pre-tokenizer and byte mapping), from the pack's vocab.json and merges.txt.
class Tokenizer
{
public:
    bool load (const juce::File& vocabJson, const juce::File& mergesTxt, juce::String* error = nullptr);
    bool loaded() const noexcept { return ! vocab.empty(); }

    // <s> + the text's tokens (cut to fit) + </s>, without padding.
    std::vector<int> encode (const juce::String& text, int maxLength = kTextLength) const;

    static constexpr int kBos = 0, kPad = 1, kEos = 2;

private:
    std::vector<std::string> bpe (const std::string& mappedWord) const;

    std::unordered_map<std::string, int> vocab;
    std::unordered_map<std::string, int> ranks;     // "left right" -> merge rank
    std::string byteToUnicode[256];                 // GPT-2's printable stand-in for each byte, as UTF-8
};

// The text encoder's inputs for some ids: padded with <pad> to kTextLength, and the attention mask (1 = token).
void padIds (const std::vector<int>& ids, std::vector<float>& inputIds, std::vector<float>& attentionMask);

} // namespace vf::ml::clap
