#pragma once

#include "LibraryImport.h"
#include <juce_events/juce_events.h>

namespace vf
{

// Runs a library import on a background thread (processor-owned, survives the editor closing).
// Public functions: message thread only.
class ImportService final : public juce::ChangeBroadcaster, private juce::Thread
{
public:
    ImportService() : juce::Thread ("Prismatic Forge Import") {}
    ~ImportService() override { cancelFlag = true; stopThread (15000); }

    void start (const juce::File& folder, libraryimport::Options options = {});
    void cancel() { cancelFlag = true; }
    bool isRunning() const noexcept { return running.load(); }
    libraryimport::Progress progress() const;
    juce::String message() const noexcept { return lastMessage; }   // result of the last import

private:
    void run() override;

    juce::File folder;
    libraryimport::Options options;
    std::atomic<bool> cancelFlag { false }, running { false };
    juce::SpinLock lock;
    libraryimport::Progress current;
    juce::String lastMessage;

    JUCE_DECLARE_WEAK_REFERENCEABLE (ImportService)
};

} // namespace vf
