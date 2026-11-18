// Builds VibeForge presets from a folder of audio previews or samples (see presets/LibraryImport.h).
// Usage: VibeForgeImporter <folder> [--seconds 3] [--limit N] [--name <folder name>] [--all]
//        VibeForgeImporter --relevel <preset folder>   (re-run loudness matching)
//   --all   also try categories the synth can't imitate well (drums, guitars, strings, vocals...)
#include "../Source/presets/LibraryImport.h"
#include <juce_events/juce_events.h>

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    if (argc < 2)
    {
        std::printf ("usage: VibeForgeImporter <folder> [--seconds 3] [--limit N] [--name <folder name>] [--out dir] [--all]\n");
        return 1;
    }
    if (juce::String (argv[1]) == "--relevel" && argc > 2)
    {
        const juce::File dir (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String (argv[2])));
        const int n = vf::libraryimport::relevel (dir, [] (int done, int total)
        {
            if (done % 100 == 0 || done == total) { std::printf ("[%d/%d]\n", done, total); std::fflush (stdout); }
        });
        std::printf ("re-levelled %d presets\n", n);
        return 0;
    }

    const juce::File folder (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String (argv[1])));
    vf::libraryimport::Options options;
    juce::File evaluateDir;
    for (int i = 2; i < argc; ++i)
    {
        const juce::String a (argv[i]);
        const juce::String next = i + 1 < argc ? juce::String (argv[i + 1]) : juce::String();
        if (a == "--seconds") { options.secondsPerItem = next.getDoubleValue(); ++i; }
        else if (a == "--limit") { options.limit = next.getIntValue(); ++i; }
        else if (a == "--name") { options.folderName = next; ++i; }
        else if (a == "--all") options.skipUnsuited = false;
        else if (a == "--auto-mode") options.previewsAsPhrases = false;
        else if (a == "--evaluate") { evaluateDir = juce::File::getCurrentWorkingDirectory().getChildFile (next); ++i; }
        else if (a == "--out") { options.outputOverride = juce::File::getCurrentWorkingDirectory().getChildFile (next); ++i; }
    }
    if (! folder.isDirectory())
    {
        std::printf ("not a folder: %s\n", folder.getFullPathName().toRawUTF8());
        return 1;
    }

    if (evaluateDir != juce::File())
    {
        const float mean = vf::libraryimport::evaluate (folder, evaluateDir, options);
        std::printf ("mean similarity: %.1f %%\n", mean);
        return 0;
    }

    const auto items = vf::libraryimport::scan (folder, options);
    std::printf ("%d item(s) to analyse -> %s  (%.1f s each, about %d min)\n", (int) items.size(),
                 vf::libraryimport::outputDir (folder, options).getFullPathName().toRawUTF8(),
                 options.secondsPerItem, (int) (items.size() * (options.secondsPerItem + 0.3) / 60.0 + 0.5));
    std::fflush (stdout);

    const double t0 = juce::Time::getMillisecondCounterHiRes();
    int lastDone = -1;
    const auto result = vf::libraryimport::run (folder, options, [&] (const vf::libraryimport::Progress& p)
    {
        if (p.done == lastDone) return;
        lastDone = p.done;
        const double elapsed = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
        std::printf ("[%4d/%d] %6.0fs  written %d  skipped %d  %s\n", p.done, p.total, elapsed, p.written, p.skipped,
                     p.current.toRawUTF8());
        std::fflush (stdout);
    });
    std::printf ("done: %d written, %d skipped (already imported or unreadable), %.0f s\n", result.written, result.skipped,
                 (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0);
    return 0;
}
