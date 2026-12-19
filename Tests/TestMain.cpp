#include <juce_events/juce_events.h>
#include "packs/Packs.h"
#include "SetFixtures.h"

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;

    // Tests never read the user's packs, expansions or styles.user.json (F-02): an empty folder that does not exist.
    const auto none = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-tests-no-packs");
    vf::packs::setFolders ({ none.getChildFile ("Packs"), none.getChildFile ("Expansions"),
                             none.getChildFile ("styles.user.json"), none.getChildFile (".pack-hashes.json") });

   #if ! VF_HEADLESS
    // EXP-02's tool modes (--make-sets, --render-set, --diff-set): Tests/SetFixtures.h. They need the processor.
    if (const int code = vftest::sets::runTool (argc, argv); code >= 0)
        return code;
   #endif

    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);

    if (argc > 1)
        runner.runTestsInCategory (argv[1]);
    else
        runner.runAllTests();

    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        if (const auto* r = runner.getResult (i))
            failures += r->failures;

    std::printf ("\n=== %d test group(s), %d failure(s) ===\n", runner.getNumResults(), failures);
    return failures == 0 ? 0 : 1;
}
