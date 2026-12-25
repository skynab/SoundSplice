#include <exception>
#include <stdexcept>
#include <thread>

#include <juce_core/juce_core.h>

#include <app/CrashReports.h>

// soundsplice_crash_probe <folder> <how>: installs the crash reports, writing
// into <folder>, then does as <how> says - "access" writes through a null
// pointer, "throw" throws what nothing catches, "terminate" calls
// std::terminate (as a noexcept function that throws does), "terminate-thread"
// does so on a thread of its own, "none" just ends.
// For tests/gui/CrashReportsTests.cpp: a crash has to happen in a process of
// its own.

#if defined(_MSC_VER)
 #define PROBE_NOINLINE __declspec(noinline)
#else
 #define PROBE_NOINLINE __attribute__((noinline))
#endif

namespace
{
    PROBE_NOINLINE void crashInTheProbe()
    {
        volatile int* nowhere = nullptr;
        *nowhere = 1;
    }

    PROBE_NOINLINE void terminateInTheProbe()
    {
        std::terminate();
    }
} // namespace

int main(int argc, char* argv[])
{
    if (argc < 3)
        return 2;

    soundsplice::app::crashreports::install(juce::File(juce::String::fromUTF8(argv[1])), "0.0.0-probe",
                                            "https://example.com/issues/new");

    const juce::String how(argv[2]);
    if (how == "access")
        crashInTheProbe();
    if (how == "throw")
        throw std::runtime_error("the probe's own");
    if (how == "terminate")
        terminateInTheProbe();
    if (how == "terminate-thread")
        std::thread(terminateInTheProbe).join();
    return 0;
}
