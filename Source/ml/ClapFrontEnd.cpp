#include "ClapFrontEnd.h"
#include <juce_dsp/juce_dsp.h>
#include <CoreFoundation/CoreFoundation.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace vf::ml::clap
{

namespace
{
    constexpr int kFft = 1024, kHop = 480, kBins = kFft / 2 + 1;
    constexpr double kFMin = 50.0, kFMax = 14000.0;

    // Slaney's mel scale (librosa's default): linear under 1 kHz, logarithmic above.
    double hzToMel (double hz)
    {
        constexpr double minLogHz = 1000.0, minLogMel = 15.0;
        const double logStep = 27.0 / std::log (6.4);
        return hz >= minLogHz ? minLogMel + std::log (hz / minLogHz) * logStep : 3.0 * hz / 200.0;
    }

    double melToHz (double mel)
    {
        constexpr double minLogHz = 1000.0, minLogMel = 15.0;
        const double logStep = std::log (6.4) / 27.0;
        return mel >= minLogMel ? minLogHz * std::exp (logStep * (mel - minLogMel)) : 200.0 * mel / 3.0;
    }

    // Triangular filters on the FFT bins (0 .. 24 kHz in kBins steps) between kMels + 2 mel-spaced edges, each scaled
    // by 2 / its width in Hz (Slaney normalisation). Stored sparse: first bin and weights per filter.
    struct MelBank
    {
        std::array<int, kMels> first {};
        std::array<std::vector<float>, kMels> weights;

        MelBank()
        {
            std::array<double, kMels + 2> edges {};
            const double lo = hzToMel (kFMin), hi = hzToMel (kFMax);
            for (int i = 0; i < kMels + 2; ++i)
                edges[(size_t) i] = melToHz (lo + (hi - lo) * i / (kMels + 1));
            for (int m = 0; m < kMels; ++m)
            {
                const double left = edges[(size_t) m], centre = edges[(size_t) m + 1], right = edges[(size_t) m + 2];
                const double norm = 2.0 / (right - left);
                first[(size_t) m] = -1;
                for (int k = 0; k < kBins; ++k)
                {
                    const double f = (kSampleRate / 2.0) * k / (kBins - 1);
                    const double w = std::max (0.0, std::min ((f - left) / (centre - left), (right - f) / (right - centre)));
                    if (w <= 0.0)
                    {
                        if (first[(size_t) m] >= 0) break;
                        continue;
                    }
                    if (first[(size_t) m] < 0) first[(size_t) m] = k;
                    weights[(size_t) m].push_back ((float) (w * norm));
                }
                if (first[(size_t) m] < 0) first[(size_t) m] = 0;
            }
        }
    };

    const MelBank& melBank()
    {
        static const MelBank bank;
        return bank;
    }
}

std::vector<float> logMel (const float* mono, int numSamples)
{
    // 10 s: whole repeats of shorter audio, then zeros; longer audio cut.
    std::vector<float> wave ((size_t) kSamples, 0.0f);
    const int n = std::min (std::max (0, numSamples), kSamples);
    if (n > 0 && mono != nullptr)
    {
        const int repeats = numSamples >= kSamples ? 1 : kSamples / n;
        for (int r = 0; r < repeats; ++r)
            std::copy (mono, mono + n, wave.begin() + (ptrdiff_t) r * n);
    }

    // Centred frames: kFft / 2 samples of reflection on each side (numpy's "reflect": the edge sample is not repeated).
    constexpr int pad = kFft / 2;
    std::vector<float> padded ((size_t) kSamples + 2 * pad);
    std::copy (wave.begin(), wave.end(), padded.begin() + pad);
    for (int i = 0; i < pad; ++i)
    {
        padded[(size_t) i] = wave[(size_t) (pad - i)];
        padded[(size_t) (pad + kSamples + i)] = wave[(size_t) (kSamples - 2 - i)];
    }

    std::array<float, kFft> window {};
    for (int i = 0; i < kFft; ++i)
        window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / kFft));

    juce::dsp::FFT fft (10);
    std::vector<float> buffer ((size_t) kFft * 2);
    std::array<float, kBins> power {};
    const auto& bank = melBank();
    std::vector<float> out ((size_t) kFrames * kMels);
    for (int t = 0; t < kFrames; ++t)
    {
        const float* frame = padded.data() + (size_t) t * kHop;
        for (int i = 0; i < kFft; ++i)
            buffer[(size_t) i] = frame[i] * window[(size_t) i];
        std::fill (buffer.begin() + kFft, buffer.end(), 0.0f);
        fft.performRealOnlyForwardTransform (buffer.data(), true);
        for (int k = 0; k < kBins; ++k)
        {
            const double re = buffer[(size_t) (2 * k)], im = buffer[(size_t) (2 * k + 1)];
            power[(size_t) k] = (float) (re * re + im * im);
        }
        for (int m = 0; m < kMels; ++m)
        {
            double sum = 0.0;
            const auto& w = bank.weights[(size_t) m];
            const int k0 = bank.first[(size_t) m];
            for (size_t j = 0; j < w.size(); ++j)
                sum += (double) w[j] * power[(size_t) k0 + j];
            out[(size_t) t * kMels + (size_t) m] = (float) (10.0 * std::log10 (std::max (1.0e-10, sum)));
        }
    }
    return out;
}

//==============================================================================
namespace
{
    // Unicode classes of GPT-2's pre-tokenizer: \p{L} (letters), \p{N} (numbers), \s (white space).
    enum class Cls { Letter, Number, Space, Other };

    Cls classify (juce::juce_wchar c)
    {
        if (c < 0x80)
        {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return Cls::Letter;
            if (c >= '0' && c <= '9') return Cls::Number;
            if (c == ' ' || (c >= 0x09 && c <= 0x0d)) return Cls::Space;
            return Cls::Other;
        }
        if (c == 0x85 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029
            || c == 0x202f || c == 0x205f || c == 0x3000)
            return Cls::Space;
        if (c < 0x100)                                    // Latin-1 Supplement
        {
            if (c == 0xaa || c == 0xb5 || c == 0xba || (c >= 0xc0 && c != 0xd7 && c != 0xf7)) return Cls::Letter;
            if (c == 0xb2 || c == 0xb3 || c == 0xb9 || (c >= 0xbc && c <= 0xbe)) return Cls::Number;
            return Cls::Other;
        }
        static const CFCharacterSetRef letters = CFCharacterSetGetPredefined (kCFCharacterSetLetter);
        static const CFCharacterSetRef marks = CFCharacterSetGetPredefined (kCFCharacterSetNonBase);
        static const CFCharacterSetRef digits = CFCharacterSetGetPredefined (kCFCharacterSetDecimalDigit);
        if (CFCharacterSetIsLongCharacterMember (letters, (UTF32Char) c) && ! CFCharacterSetIsLongCharacterMember (marks, (UTF32Char) c))
            return Cls::Letter;
        if (CFCharacterSetIsLongCharacterMember (digits, (UTF32Char) c))
            return Cls::Number;
        return Cls::Other;
    }

    // GPT-2's pre-tokenizer: 's|'t|'re|'ve|'m|'ll|'d| ?\p{L}+| ?\p{N}+| ?[^\s\p{L}\p{N}]+|\s+(?!\S)|\s+
    std::vector<juce::String> preTokenize (const juce::String& text)
    {
        std::vector<juce::juce_wchar> c;
        for (auto p = text.getCharPointer(); ! p.isEmpty();)
            c.push_back (p.getAndAdvance());
        std::vector<Cls> k;
        for (auto ch : c) k.push_back (classify (ch));
        const size_t n = c.size();
        std::vector<juce::String> out;
        auto emit = [&] (size_t from, size_t to)
        {
            juce::String s;
            for (size_t i = from; i < to; ++i) s += juce::String::charToString (c[i]);
            out.push_back (s);
        };
        auto runOf = [&] (size_t from, Cls cls) { size_t j = from; while (j < n && k[j] == cls) ++j; return j; };

        for (size_t i = 0; i < n;)
        {
            if (c[i] == '\'' && i + 1 < n)
            {
                const juce::juce_wchar a = c[i + 1], b = i + 2 < n ? c[i + 2] : 0;
                size_t len = 0;
                if (a == 's' || a == 't' || a == 'm' || a == 'd') len = 2;
                else if ((a == 'r' && b == 'e') || (a == 'v' && b == 'e') || (a == 'l' && b == 'l')) len = 3;
                if (len > 0) { emit (i, i + len); i += len; continue; }
            }
            // " ?" before a letter, number or symbol run: the space joins the run.
            const size_t s = c[i] == ' ' && i + 1 < n && k[i + 1] != Cls::Space ? i + 1 : i;
            if (k[s] == Cls::Letter || k[s] == Cls::Number || k[s] == Cls::Other)
            {
                const size_t j = runOf (s, k[s]);
                emit (i, j);
                i = j;
                continue;
            }
            // White space: the run, less its last character when a non-space follows (it joins the next token).
            const size_t j = runOf (i, Cls::Space);
            const size_t end = j < n && j - i > 1 ? j - 1 : j;
            emit (i, end);
            i = end;
        }
        return out;
    }
}

bool Tokenizer::load (const juce::File& vocabJson, const juce::File& mergesTxt, juce::String* error)
{
    auto fail = [&] (const juce::String& why) { if (error != nullptr) *error = why; vocab.clear(); ranks.clear(); return false; };

    // GPT-2's byte -> printable character table.
    {
        int extra = 0;
        for (int b = 0; b < 256; ++b)
        {
            const bool printable = (b >= 33 && b <= 126) || (b >= 161 && b <= 172) || (b >= 174 && b <= 255);
            const juce::juce_wchar u = printable ? (juce::juce_wchar) b : (juce::juce_wchar) (256 + extra++);
            byteToUnicode[b] = juce::String::charToString (u).toStdString();
        }
    }

    // vocab.json is one flat object {"token": id, ...}; read directly (juce::JSON's objects search their keys linearly,
    // which is quadratic for 50 k entries).
    vocab.clear();
    {
        juce::MemoryBlock block;
        if (! vocabJson.loadFileAsData (block))
            return fail ("vocab.json could not be read");
        const auto* p = static_cast<const char*> (block.getData());
        const auto* end = p + block.getSize();
        auto hex = [] (char h) { return h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1; };
        while (p < end)
        {
            while (p < end && *p != '"') ++p;
            if (p >= end) break;
            ++p;
            std::string key;
            while (p < end && *p != '"')
            {
                if (*p == '\\' && p + 1 < end)
                {
                    const char e = *++p;
                    if (e == 'u' && p + 4 < end)
                    {
                        uint32_t cp = 0;
                        for (int d = 1; d <= 4; ++d) cp = cp * 16 + (uint32_t) std::max (0, hex (p[d]));
                        p += 4;
                        if (cp >= 0xd800 && cp < 0xdc00 && p + 6 < end && p[1] == '\\' && p[2] == 'u')   // surrogate pair
                        {
                            uint32_t lo = 0;
                            for (int d = 3; d <= 6; ++d) lo = lo * 16 + (uint32_t) std::max (0, hex (p[d]));
                            cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                            p += 6;
                        }
                        key += juce::String::charToString ((juce::juce_wchar) cp).toStdString();
                    }
                    else
                        key += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : e;
                    ++p;
                }
                else
                    key += *p++;
            }
            ++p;
            while (p < end && *p != ':') ++p;
            ++p;
            while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
            int id = 0;
            bool digits = false;
            while (p < end && *p >= '0' && *p <= '9') { id = id * 10 + (*p++ - '0'); digits = true; }
            if (! digits)
                return fail ("vocab.json is not a token -> id table");
            vocab[key] = id;
        }
    }

    juce::StringArray lines;
    lines.addLines (mergesTxt.loadFileAsString());
    ranks.clear();
    ranks.reserve ((size_t) lines.size());
    int rank = 0;
    for (const auto& line : lines)
    {
        if (line.startsWith ("#version") || line.trim().isEmpty())
            continue;
        ranks[line.toStdString()] = rank++;
    }
    if (vocab.size() < 1000 || ranks.size() < 1000)
        return fail ("the tokenizer files look incomplete");
    return true;
}

std::vector<std::string> Tokenizer::bpe (const std::string& word) const
{
    // Symbols: the word's UTF-8 characters.
    std::vector<std::string> parts;
    for (size_t i = 0; i < word.size();)
    {
        const auto lead = (unsigned char) word[i];
        const size_t len = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        parts.push_back (word.substr (i, len));
        i += len;
    }
    while (parts.size() > 1)
    {
        int best = std::numeric_limits<int>::max();
        size_t at = 0;
        for (size_t i = 0; i + 1 < parts.size(); ++i)
            if (const auto it = ranks.find (parts[i] + " " + parts[i + 1]); it != ranks.end() && it->second < best)
            {
                best = it->second;
                at = i;
            }
        if (best == std::numeric_limits<int>::max())
            break;
        // Merge every occurrence of that pair, left to right.
        const std::string left = parts[at], right = parts[at + 1];
        std::vector<std::string> merged;
        for (size_t i = 0; i < parts.size();)
        {
            if (i + 1 < parts.size() && parts[i] == left && parts[i + 1] == right)
            {
                merged.push_back (left + right);
                i += 2;
            }
            else
                merged.push_back (parts[i++]);
        }
        parts = std::move (merged);
    }
    return parts;
}

std::vector<int> Tokenizer::encode (const juce::String& text, int maxLength) const
{
    std::vector<int> ids { kBos };
    const size_t room = (size_t) std::max (0, maxLength - 2);
    for (const auto& token : preTokenize (text))
    {
        std::string mapped;
        const char* utf8 = token.toRawUTF8();
        for (size_t i = 0, len = token.getNumBytesAsUTF8(); i < len; ++i)
            mapped += byteToUnicode[(unsigned char) utf8[i]];
        for (const auto& piece : bpe (mapped))
        {
            if (ids.size() - 1 >= room)
                break;
            const auto it = vocab.find (piece);
            ids.push_back (it != vocab.end() ? it->second : 3);    // <unk>: unreachable with a byte-level vocabulary
        }
    }
    ids.push_back (kEos);
    return ids;
}

void padIds (const std::vector<int>& ids, std::vector<float>& inputIds, std::vector<float>& attentionMask)
{
    inputIds.assign ((size_t) kTextLength, (float) Tokenizer::kPad);
    attentionMask.assign ((size_t) kTextLength, 0.0f);
    for (size_t i = 0; i < ids.size() && i < (size_t) kTextLength; ++i)
    {
        inputIds[i] = (float) ids[i];
        attentionMask[i] = 1.0f;
    }
}

} // namespace vf::ml::clap
