#pragma once

#include "ControllerProfile.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <atomic>
#include <optional>

namespace vf
{

// Lists the MIDI inputs (SPEC 13.1, PF-044) when the editor first opens and whenever the system's MIDI setup changes
// (JUCE's device-list connection, which wraps CoreMIDI's notification callback; MIDIRestart is never called). JUCE reads
// its device list on the message thread only, so the scan runs there: the first one sets up JUCE's CoreMIDI client and
// lists the endpoints, later ones read JUCE's cached list. The result - the largest keyboard recognised by name - is
// read from any thread; its name from the message thread.
class HardwareDetector
{
public:
    HardwareDetector();
    ~HardwareDetector();

    void start();                              // message thread; idempotent

    controller::Profile detected() const noexcept { return (controller::Profile) profile.load(); }
    const juce::String& deviceName() const noexcept { return name; }   // message thread; "" when none is recognised

    // Tests: what a device list would give (no CoreMIDI).
    static std::pair<controller::Profile, juce::String> classify (const juce::StringArray& deviceNames);

private:
    void scan();

    std::atomic<int> profile { 0 };
    juce::String name;
    std::optional<juce::MidiDeviceListConnection> connection;   // reset first in the destructor: no callback after it
};

} // namespace vf
