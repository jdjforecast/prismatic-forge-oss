#include "ImportService.h"

namespace vf
{

void ImportService::start (const juce::File& source, libraryimport::Options opts)
{
    if (running.load())
        return;
    stopThread (1000);
    folder = source;
    options = opts;
    cancelFlag = false;
    running = true;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        current = {};
        current.total = (int) libraryimport::scan (folder, options).size();
    }
    lastMessage.clear();
    startThread (juce::Thread::Priority::low);
    sendChangeMessage();
}

libraryimport::Progress ImportService::progress() const
{
    const juce::SpinLock::ScopedLockType sl (lock);
    return current;
}

void ImportService::run()
{
    const auto result = libraryimport::run (folder, options, [this] (const libraryimport::Progress& p)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        current = p;
    }, &cancelFlag);

    const auto outName = libraryimport::outputDir (folder, options).getRelativePathFrom (presets::rootDir());
    const bool stopped = cancelFlag.load();
    juce::MessageManager::callAsync ([weak = juce::WeakReference<ImportService> (this), result, outName, stopped]
    {
        if (auto* self = weak.get())
        {
            self->lastMessage = juce::String (stopped ? "Import stopped: " : "Import finished: ") + juce::String (result.written)
                              + " new presets in " + outName
                              + (result.skipped > 0 ? " (" + juce::String (result.skipped) + " already there or unreadable)" : juce::String());
            self->running = false;
            self->sendChangeMessage();
        }
    });
}

} // namespace vf
