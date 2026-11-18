#include "HardwareDetector.h"

namespace vf
{

HardwareDetector::HardwareDetector() = default;

HardwareDetector::~HardwareDetector()
{
    connection.reset();                        // unregisters the change callback before the members it uses go
}

void HardwareDetector::start()
{
    JUCE_ASSERT_MESSAGE_THREAD
    if (connection.has_value())
        return;
    connection.emplace (juce::MidiDeviceListConnection::make ([this] { scan(); }));
    scan();
}

std::pair<controller::Profile, juce::String> HardwareDetector::classify (const juce::StringArray& deviceNames)
{
    auto best = controller::Profile::Unknown;
    juce::String found;
    for (const auto& n : deviceNames)
    {
        const auto p = controller::fromDeviceName (n);
        if (controller::keysOf (p) > controller::keysOf (best))
        {
            best = p;
            found = n;
        }
    }
    return { best, found };
}

void HardwareDetector::scan()
{
    juce::StringArray names;
    for (const auto& d : juce::MidiInput::getAvailableDevices())
        names.add (d.name);
    const auto [p, n] = classify (names);
    name = n;
    profile.store ((int) p);
}

} // namespace vf
