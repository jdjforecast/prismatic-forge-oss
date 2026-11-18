#include "SampleIO.h"
#include "AudioFeatures.h"

namespace vf::sampleio
{

namespace
{
    juce::AudioFormatManager& formats()
    {
        // Registered once; AudioFormatManager is safe to use from several threads for reading.
        struct Formats
        {
            Formats() { manager.registerBasicFormats(); }
            juce::AudioFormatManager manager;
        };
        static Formats formats;
        return formats.manager;
    }

    std::shared_ptr<SampleData> finish (juce::AudioBuffer<float> buffer, double sampleRate, const juce::String& name,
                                        const juce::File& file)
    {
        auto data = std::make_shared<SampleData>();
        data->name = name;
        data->file = file;
        data->sampleRate = sampleRate;

        const int channels = juce::jlimit (1, 2, buffer.getNumChannels());
        const int length = std::min (buffer.getNumSamples(), (int) (kMaxSeconds * sampleRate));
        data->buffer.setSize (channels, std::max (1, length));
        for (int ch = 0; ch < channels; ++ch)
            data->buffer.copyFrom (ch, 0, buffer, ch, 0, length);

        const float peak = data->buffer.getMagnitude (0, data->buffer.getNumSamples());
        if (peak > 1.0e-6f)
            data->buffer.applyGain (juce::Decibels::decibelsToGain (-1.0f) / peak);
        return data;
    }
}

juce::String wildcard()
{
    return "*.wav;*.wave;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.m4a;*.caf";
}

bool isSupported (const juce::File& file)
{
    return file.existsAsFile() && file.hasFileExtension ("wav;wave;aif;aiff;flac;ogg;mp3;m4a;caf");
}

SampleDataPtr load (const juce::File& file, juce::String& error)
{
    if (! file.existsAsFile())
    {
        error = "File not found: " + file.getFileName();
        return nullptr;
    }
    std::unique_ptr<juce::AudioFormatReader> reader (formats().createReaderFor (file));
    if (reader == nullptr)
    {
        error = "Unsupported or damaged audio file: " + file.getFileName();
        return nullptr;
    }
    if (reader->sampleRate < 8000.0 || reader->lengthInSamples < 64)
    {
        error = "Audio file is empty or has an unusual sample rate";
        return nullptr;
    }
    const int channels = (int) juce::jlimit (1u, 2u, reader->numChannels);
    const auto length = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) (kMaxSeconds * reader->sampleRate));
    juce::AudioBuffer<float> buffer (channels, length);
    if (! reader->read (&buffer, 0, length, 0, true, channels > 1))
    {
        error = "Could not read " + file.getFileName();
        return nullptr;
    }
    return finish (std::move (buffer), reader->sampleRate, file.getFileNameWithoutExtension(), file);
}

SampleDataPtr fromBuffer (juce::AudioBuffer<float> buffer, double sampleRate, const juce::String& name, const juce::File& file)
{
    if (buffer.getNumSamples() < 64 || buffer.getNumChannels() == 0 || sampleRate < 8000.0)
        return nullptr;
    return finish (std::move (buffer), sampleRate, name, file);
}

juce::MemoryBlock encodeFlac (const SampleData& sample)
{
    juce::MemoryBlock block;
    const juce::AudioBuffer<float>* source = &sample.buffer;
    double rate = sample.sampleRate;
    juce::AudioBuffer<float> resampled;
    if (rate > kMaxStoredRate)
    {
        resampled = features::resample (sample.buffer, rate, kMaxStoredRate);
        source = &resampled;
        rate = kMaxStoredRate;
    }

    juce::FlacAudioFormat flac;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (block, false);
    auto writer = flac.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                    .withSampleRate (juce::roundToInt (rate))
                                                    .withNumChannels (source->getNumChannels())
                                                    .withBitsPerSample (24)
                                                    .withQualityOptionIndex (5));
    if (writer == nullptr)
        return {};
    writer->writeFromAudioSampleBuffer (*source, 0, source->getNumSamples());
    writer.reset();   // flushes into the block
    return block;
}

SampleDataPtr decodeFlac (const juce::MemoryBlock& flacData, const juce::String& name, const juce::File& file)
{
    if (flacData.isEmpty())
        return nullptr;
    juce::FlacAudioFormat flac;
    std::unique_ptr<juce::AudioFormatReader> reader (flac.createReaderFor (new juce::MemoryInputStream (flacData, false), true));
    if (reader == nullptr || reader->lengthInSamples < 64)
        return nullptr;
    const int channels = (int) juce::jlimit (1u, 2u, reader->numChannels);
    const int length = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) (kMaxSeconds * reader->sampleRate));
    juce::AudioBuffer<float> buffer (channels, length);
    reader->read (&buffer, 0, length, 0, true, channels > 1);

    auto data = std::make_shared<SampleData>();
    data->buffer = std::move (buffer);   // already normalised when it was first loaded
    data->sampleRate = reader->sampleRate;
    data->name = name;
    data->file = file;
    data->embeddedFlac = flacData;
    return data;
}

} // namespace vf::sampleio
