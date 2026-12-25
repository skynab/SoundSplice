#include <catch2/catch_test_macros.hpp>

#include <juce_core/juce_core.h>

#include <app/CrashReports.h>

#if ! JUCE_WINDOWS
 #include <string>
 #include <signal.h>
 #include <spawn.h>
 #include <sys/wait.h>
 #include <unistd.h>

extern char** environ;
#endif

using namespace soundsplice::app;

// Crash reports: what one says, how they're named, kept and told of, and -
// in a program of the tests' own that crashes (tests/crash/CrashProbe.cpp) -
// that a real crash writes one.

namespace
{
    struct TempFolder
    {
        juce::File folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("soundsplice-crash-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()));
        TempFolder() { folder.createDirectory(); }
        ~TempFolder() { folder.deleteRecursively(); }
    };

    juce::File writeReport(const juce::File& folder, juce::Time when, bool withDump = false)
    {
        const auto file = folder.getChildFile(crashreports::reportName(when));
        file.replaceWithText("report");
        if (withDump)
            file.withFileExtension("dmp").replaceWithText("dump");
        return file;
    }

    juce::StringArray namesOf(const juce::Array<juce::File>& files)
    {
        juce::StringArray names;
        for (const auto& file : files)
            names.add(file.getFileName());
        return names;
    }

    /** Runs the probe to crash @p how, writing into @p folder; its exit code,
        or where a signal ended it, 128 and the signal's number, as a shell says. */
    juce::uint32 runProbe(const juce::File& folder, const juce::String& how)
    {
        const auto probePath = juce::File(SOUNDSPLICE_CRASH_PROBE).getFullPathName();
       #if JUCE_WINDOWS
        juce::ChildProcess probe;
        REQUIRE(probe.start(juce::StringArray { probePath, folder.getFullPathName(), how }));
        REQUIRE(probe.waitForProcessToFinish(30000));
        return probe.getExitCode();
       #else
        // Not juce::ChildProcess: it says 0 for a process a signal ended, and
        // a crash ends the probe by one (JUCE's handler kills it once the
        // report is written).
        std::string program = probePath.toStdString(), where = folder.getFullPathName().toStdString(),
                    what = how.toStdString();
        char* arguments[] = { program.data(), where.data(), what.data(), nullptr };
        pid_t pid = 0;
        REQUIRE(posix_spawn(&pid, program.c_str(), nullptr, nullptr, arguments, environ) == 0);

        int status = 0;
        const auto giveUpAt = juce::Time::getMillisecondCounter() + 30000;
        for (;;)
        {
            const auto ended = waitpid(pid, &status, WNOHANG);
            REQUIRE(ended >= 0);
            if (ended == pid)
                break;
            if (juce::Time::getMillisecondCounter() > giveUpAt)
            {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
                FAIL("The probe didn't finish within 30 seconds");
            }
            juce::Thread::sleep(10);
        }
        return static_cast<juce::uint32>(WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status));
       #endif
    }
} // namespace

TEST_CASE("A crash report says what happened, to which build, and that it wasn't sent", "[gui][crash]")
{
    const auto text = crashreports::reportText("0.9.0", "an access violation reading address 0x0", "0: crashInTheProbe\n1: main\n",
                                               juce::Time(2026, 11, 24, 14, 3, 11), "https://github.com/skynab/SoundSplice/issues/new");

    CHECK(text.contains("SoundSplice 0.9.0 stopped with an access violation reading address 0x0."));
    CHECK(text.contains("0: crashInTheProbe\n1: main"));
    CHECK(text.contains("24 Dec 2026"));
    CHECK(text.contains(juce::SystemStats::getOperatingSystemName()));
    CHECK(text.contains("hasn't been sent anywhere"));
    CHECK(text.contains("https://github.com/skynab/SoundSplice/issues/new"));
}

TEST_CASE("A report's backtrace starts where the crash was, not in its handler", "[gui][crash]")
{
    // As Windows gives it, taken in the handler.
    CHECK(crashreports::fromTheCrash("0: app: juce::SystemStats::getStackBacktrace + 0x80\n"
                                     "1: app: soundsplice::app::crashreports::`anonymous namespace'::write + 0x122\n"
                                     "2: app: juce::handleCrash + 0xa\n"
                                     "3: UnhandledExceptionFilter + 0x1e7\n"
                                     "4: KiUserExceptionDispatcher + 0x2e\n"
                                     "5: app: soundsplice::Clip::draw + 0x12\n"
                                     "6: app: main + 0x40\n")
          == "5: app: soundsplice::Clip::draw + 0x12\n6: app: main + 0x40");

    // As glibc gives it, with the kernel's signal frame.
    CHECK(crashreports::fromTheCrash("0: ./app(_ZN4juce11SystemStats17getStackBacktraceEv+0x2c)\n"
                                     "1: ./app(_ZN11soundsplice3app12crashreports5writeEv+0x50)\n"
                                     "2: ./app(_ZN4juceL11handleCrashEi+0x10)\n"
                                     "3: /lib/x86_64-linux-gnu/libc.so.6(__restore_rt+0x0)\n"
                                     "4: ./app(_ZN11soundsplice4Clip4drawEv+0x12)\n")
          == "4: ./app(_ZN11soundsplice4Clip4drawEv+0x12)");

    // Nothing to tell apart: as it came.
    CHECK(crashreports::fromTheCrash("0: a\n1: b\n") == "0: a\n1: b");
}

TEST_CASE("Crash reports are named in the order they were written", "[gui][crash]")
{
    const juce::Time first(2026, 11, 24, 9, 5, 7, 42);
    CHECK(crashreports::reportName(first) == "crash-2026-12-24-090507-042.txt");

    juce::StringArray names;
    for (const auto& when : { first, first + juce::RelativeTime::milliseconds(1), first + juce::RelativeTime::seconds(1),
                              first + juce::RelativeTime::hours(5), first + juce::RelativeTime::days(10) })
        names.add(crashreports::reportName(when));
    auto sorted = names;
    sorted.sort(false);
    CHECK(sorted == names);
}

TEST_CASE("Reports not yet told of are found, told of once, and the oldest cleared", "[gui][crash]")
{
    TempFolder temp;
    const auto& folder = temp.folder;
    const juce::Time start(2026, 11, 24, 9, 0, 0);

    CHECK(crashreports::reports(folder).isEmpty());
    CHECK(crashreports::unseen(folder).isEmpty());
    crashreports::markSeen(folder); // nothing to note
    CHECK(crashreports::unseen(folder).isEmpty());

    const auto a = writeReport(folder, start + juce::RelativeTime::minutes(2), true);
    const auto b = writeReport(folder, start + juce::RelativeTime::minutes(1));
    folder.getChildFile("not-a-report.txt").replaceWithText("x");

    CHECK(namesOf(crashreports::reports(folder)) == juce::StringArray { b.getFileName(), a.getFileName() });
    CHECK(namesOf(crashreports::unseen(folder)) == juce::StringArray { b.getFileName(), a.getFileName() });

    crashreports::markSeen(folder);
    CHECK(crashreports::unseen(folder).isEmpty());
    CHECK(crashreports::reports(folder).size() == 2);

    const auto c = writeReport(folder, start + juce::RelativeTime::minutes(3));
    CHECK(namesOf(crashreports::unseen(folder)) == juce::StringArray { c.getFileName() });

    // Keeping two: the oldest goes; keeping one, the next, with its dump.
    crashreports::prune(folder, 2);
    CHECK_FALSE(b.existsAsFile());
    CHECK(a.existsAsFile());
    crashreports::prune(folder, 1);
    CHECK_FALSE(a.existsAsFile());
    CHECK_FALSE(a.withFileExtension("dmp").existsAsFile());
    CHECK(namesOf(crashreports::reports(folder)) == juce::StringArray { c.getFileName() });
    CHECK(folder.getChildFile("not-a-report.txt").existsAsFile());
}

TEST_CASE("A program that crashes leaves a report of it", "[gui][crash]")
{
    TempFolder temp;

    SECTION("An access violation")
    {
        CHECK(runProbe(temp.folder, "access") != 0);
        const auto found = crashreports::reports(temp.folder);
        REQUIRE(found.size() == 1);

        // Written with the system's line endings, so read without them.
        const auto text = found[0].loadFileAsString().replace("\r\n", "\n");
        INFO(text);
        CHECK(text.contains("SoundSplice 0.0.0-probe stopped with"));
       #if JUCE_WINDOWS
        CHECK(text.contains("an access violation writing address 0x0 "));
        // Where it crashed, first.
        CHECK(text.fromFirstOccurrenceOf("Where (the most recent call first):\n", false, false).contains("crashInTheProbe"));
        CHECK_FALSE(text.contains("handleCrash"));
        // And a minidump beside it, for a debugger.
        const auto dump = found[0].withFileExtension("dmp");
        REQUIRE(dump.existsAsFile());
        CHECK(dump.getSize() > 1024);
        juce::MemoryBlock bytes;
        REQUIRE(dump.loadFileAsData(bytes));
        CHECK(juce::String(static_cast<const char*>(bytes.getData()), 4) == "MDMP");
       #else
        CHECK(text.contains("SIGSEGV"));
       #endif
        CHECK(text.contains("https://example.com/issues/new"));
        CHECK(crashreports::unseen(temp.folder).size() == 1);
    }

    SECTION("An exception nothing caught")
    {
        CHECK(runProbe(temp.folder, "throw") != 0);
        const auto found = crashreports::reports(temp.folder);
        REQUIRE(found.size() == 1);
        INFO(found[0].loadFileAsString());
        CHECK(found[0].loadFileAsString().contains("an uncaught"));
    }

    SECTION("std::terminate")
    {
        CHECK(runProbe(temp.folder, "terminate") == 3); // the handler's own exit, not the system's crash
        const auto found = crashreports::reports(temp.folder);
        REQUIRE(found.size() == 1);
        const auto text = found[0].loadFileAsString().replace("\r\n", "\n");
        INFO(text);
        CHECK(text.contains("stopped with std::terminate."));
       #if JUCE_WINDOWS
        // Walked from the handler itself, so through what called terminate.
        CHECK(text.fromFirstOccurrenceOf("Where (the most recent call first):\n", false, false).contains("terminateInTheProbe"));
        CHECK(found[0].withFileExtension("dmp").existsAsFile());
       #endif
    }

    // MSVC keeps a terminate handler per thread, so on Windows this comes
    // through abort() instead.
    SECTION("std::terminate on another thread")
    {
        CHECK(runProbe(temp.folder, "terminate-thread") == 3);
        const auto found = crashreports::reports(temp.folder);
        REQUIRE(found.size() == 1);
        const auto text = found[0].loadFileAsString().replace("\r\n", "\n");
        INFO(text);
        CHECK(text.contains("SoundSplice 0.0.0-probe stopped with"));
       #if JUCE_WINDOWS
        CHECK(text.contains("an abort"));
        CHECK(text.fromFirstOccurrenceOf("Where (the most recent call first):\n", false, false).contains("terminateInTheProbe"));
       #else
        CHECK(text.contains("std::terminate"));
       #endif
    }

    SECTION("A program that ends well leaves none")
    {
        CHECK(runProbe(temp.folder, "none") == 0);
        CHECK(crashreports::reports(temp.folder).isEmpty());
    }
}
