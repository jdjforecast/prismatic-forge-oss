// Null test (SPEC 3, 14.6): loads the installed VST3 and AU builds of the plug-in, renders the same MIDI
// through both at 44.1 / 48 / 96 kHz and reports the largest difference in dBFS (must be below -120).
// Usage: VibeForgeNullTest [path.vst3] [path.component]      exit code 0 = pass
// Default: the installed "Prismatic Forge"; tools/verify.sh --exp passes "Prismatic Forge Exp" (EXP-03). It prints what it
// loaded: an AU comes from the system's registry by the codes in its Info.plist, not from the path given, so the test
// fails unless the AU binary that loaded is the one inside that path.
#include <juce_audio_utils/juce_audio_utils.h>
#include <mach-o/dyld.h>

namespace
{
    std::unique_ptr<juce::AudioPluginInstance> load (juce::AudioPluginFormat& format, const juce::String& path,
                                                     double sampleRate, int block, bool describe)
    {
        juce::OwnedArray<juce::PluginDescription> found;
        format.findAllTypesForFile (found, path);
        if (found.isEmpty())
        {
            std::printf ("no plug-in found in %s\n", path.toRawUTF8());
            return nullptr;
        }
        juce::String error;
        auto instance = format.createInstanceFromDescription (*found[0], sampleRate, block, error);
        if (instance == nullptr)
            std::printf ("could not load %s: %s\n", path.toRawUTF8(), error.toRawUTF8());
        else if (describe)
        {
            const auto d = instance->getPluginDescription();
            std::printf ("%s: %s %s, %s\n", format.getName().toRawUTF8(), d.name.toRawUTF8(), d.version.toRawUTF8(),
                         d.fileOrIdentifier.toRawUTF8());
        }
        return instance;
    }

    // A chord, a melody and a release tail through the default sound (reverb on).
    juce::AudioBuffer<float> render (juce::AudioPluginInstance& p, double sampleRate, int block, double seconds)
    {
        p.setPlayConfigDetails (0, 2, sampleRate, block);
        p.prepareToPlay (sampleRate, block);
        const int total = (int) (seconds * sampleRate);
        juce::AudioBuffer<float> out (2, total), buffer (2, block);
        juce::MidiBuffer midi;
        struct Note { double at; int note; bool on; };
        const Note notes[] { { 0.0, 48, true }, { 0.0, 55, true }, { 0.0, 60, true }, { 0.5, 64, true }, { 1.0, 64, false },
                             { 1.2, 67, true }, { 1.6, 67, false }, { 2.0, 48, false }, { 2.0, 55, false }, { 2.0, 60, false } };
        for (int pos = 0; pos < total; pos += block)
        {
            const int n = std::min (block, total - pos);
            midi.clear();
            for (const auto& e : notes)
            {
                const int at = (int) (e.at * sampleRate) - pos;
                if (at >= 0 && at < n)
                    midi.addEvent (e.on ? juce::MidiMessage::noteOn (1, e.note, (juce::uint8) 100)
                                        : juce::MidiMessage::noteOff (1, e.note), at);
            }
            buffer.setSize (2, n, false, false, true);
            buffer.clear();
            p.processBlock (buffer, midi);
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, pos, buffer, ch, 0, n);
        }
        p.releaseResources();
        return out;
    }

    // The binary dyld loaded from inside `bundle` (its Contents/MacOS), or "" when none came from there.
    juce::String imageInside (const juce::String& bundle)
    {
        const auto macos = juce::File (bundle).getChildFile ("Contents/MacOS").getFullPathName() + "/";
        for (uint32_t i = 0; i < _dyld_image_count(); ++i)
            if (const char* name = _dyld_get_image_name (i); name != nullptr && juce::String (name).startsWith (macos))
                return juce::String (name);
        return {};
    }
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    const juce::String vst3Path = argc > 1 ? juce::String (argv[1])
                                           : home.getChildFile ("Library/Audio/Plug-Ins/VST3/Prismatic Forge.vst3").getFullPathName();
    const juce::String auPath = argc > 2 ? juce::String (argv[2])
                                         : home.getChildFile ("Library/Audio/Plug-Ins/Components/Prismatic Forge.component").getFullPathName();

    juce::VST3PluginFormat vst3;
    juce::AudioUnitPluginFormat au;
    bool ok = true, first = true;
    for (const double sr : { 44100.0, 48000.0, 96000.0 })
    {
        constexpr int block = 512;
        auto a = load (vst3, vst3Path, sr, block, first);
        auto b = load (au, auPath, sr, block, first);
        if (a == nullptr || b == nullptr)
            return 2;
        if (first)
        {
            // A bundle that is not the installed one with its codes (a build folder's, say) would quietly test another build.
            for (const auto& bundle : { vst3Path, auPath })
            {
                const auto image = imageInside (bundle);
                if (image.isEmpty())
                {
                    std::printf ("no binary from %s loaded: an AU loads by its codes from the system's registry, so the one "
                                 "tested would be another build\n", bundle.toRawUTF8());
                    return 2;
                }
                std::printf ("binary: %s\n", image.toRawUTF8());
            }
            first = false;
        }
        const auto ra = render (*a, sr, block, 4.0), rb = render (*b, sr, block, 4.0);
        float maxDiff = 0.0f, peak = 0.0f;
        bool finite = true;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < ra.getNumSamples(); ++i)
            {
                const float x = ra.getSample (ch, i), y = rb.getSample (ch, i);
                finite = finite && std::isfinite (x) && std::isfinite (y);
                maxDiff = std::max (maxDiff, std::abs (x - y));
                peak = std::max (peak, std::abs (x));
            }
        const double diffDb = maxDiff > 0.0f ? 20.0 * std::log10 (maxDiff) : -999.0;
        const bool pass = finite && peak > 1.0e-3f && diffDb < -120.0;
        std::printf ("%6.1f kHz: peak %.3f, max |VST3 - AU| = %s dBFS %s\n", sr / 1000.0, peak,
                     maxDiff > 0.0f ? juce::String (diffDb, 1).toRawUTF8() : "-inf", pass ? "PASS" : "FAIL");
        ok = ok && pass;
    }
    return ok ? 0 : 1;
}
