#include "CrashReports.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <exception>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <dbghelp.h>
 #ifdef _MSC_VER
  #pragma comment(lib, "dbghelp.lib")
 #endif
#else
 #include <csignal>
#endif

namespace soundsplice::app::crashreports
{
namespace
{
    constexpr const char* kSeenFile = "seen.txt";

    // What install() was given, for the crash to find. Set once, before any
    // crash it's for.
    struct Installed
    {
        juce::File   folder;
        juce::String version, issuesUrl;
    };

    Installed& installed()
    {
        static Installed settings;
        return settings;
    }

    std::atomic<bool> writing { false };

   #if JUCE_WINDOWS
    juce::String describe(const EXCEPTION_POINTERS* pointers)
    {
        if (pointers == nullptr || pointers->ExceptionRecord == nullptr)
            return "an unknown error";

        const auto& record = *pointers->ExceptionRecord;
        const auto  where  = " at 0x" + juce::String::toHexString((juce::pointer_sized_int) record.ExceptionAddress);
        switch (record.ExceptionCode)
        {
            case EXCEPTION_ACCESS_VIOLATION:
                if (record.NumberParameters >= 2)
                    return juce::String("an access violation ")
                         + (record.ExceptionInformation[0] == 1 ? "writing" : record.ExceptionInformation[0] == 8 ? "executing" : "reading")
                         + " address 0x" + juce::String::toHexString((juce::pointer_sized_int) record.ExceptionInformation[1]) + where;
                return "an access violation" + where;
            case EXCEPTION_STACK_OVERFLOW:         return "a stack overflow" + where;
            case EXCEPTION_INT_DIVIDE_BY_ZERO:     return "an integer division by zero" + where;
            case EXCEPTION_ILLEGAL_INSTRUCTION:    return "an illegal instruction" + where;
            case EXCEPTION_PRIV_INSTRUCTION:       return "a privileged instruction" + where;
            case EXCEPTION_IN_PAGE_ERROR:          return "a page that couldn't be read in" + where;
            case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:  return "an array index out of bounds" + where;
            case EXCEPTION_DATATYPE_MISALIGNMENT:  return "misaligned data" + where;
            case 0xE06D7363:                       return "an uncaught C++ exception" + where; // MSVC's own code for a throw
            default:
                return "exception 0x" + juce::String::toHexString((juce::int64) record.ExceptionCode).paddedLeft('0', 8) + where;
        }
    }

    /** A minidump of the whole process at the crash, for a debugger with the
        build's .pdb. Small: the threads' stacks and what they point at. */
    void writeMinidump(const juce::File& to, EXCEPTION_POINTERS* pointers)
    {
        const HANDLE file = CreateFileW(to.getFullPathName().toWideCharPointer(), GENERIC_WRITE, 0, nullptr,
                                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return;

        MINIDUMP_EXCEPTION_INFORMATION exception { GetCurrentThreadId(), pointers, FALSE };
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                          (MINIDUMP_TYPE) (MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory),
                          pointers != nullptr ? &exception : nullptr, nullptr, nullptr);
        CloseHandle(file);
    }
   #else
    juce::String describe(int signal)
    {
        switch (signal)
        {
            case SIGSEGV: return "a segmentation fault (SIGSEGV)";
            case SIGBUS:  return "a bus error (SIGBUS)";
            case SIGFPE:  return "an arithmetic error (SIGFPE)";
            case SIGILL:  return "an illegal instruction (SIGILL)";
            case SIGABRT: return "an abort (SIGABRT)";
           #ifdef SIGSYS
            case SIGSYS:  return "a bad system call (SIGSYS)";
           #endif
            default:      return "signal " + juce::String(signal);
        }
    }
   #endif

    /** Writes the report, once: a crash in the writing is let go. */
    void write(const juce::String& what, [[maybe_unused]] void* platformInfo)
    {
        if (writing.exchange(true))
            return;

        const auto& settings = installed();
        if (! settings.folder.createDirectory())
            return;

        const auto when = juce::Time::getCurrentTime();
        const auto file = settings.folder.getChildFile(reportName(when)).getNonexistentSibling();
       #if JUCE_WINDOWS
        writeMinidump(file.withFileExtension("dmp"), static_cast<EXCEPTION_POINTERS*>(platformInfo));
       #endif
        file.replaceWithText(reportText(settings.version, what, fromTheCrash(juce::SystemStats::getStackBacktrace()), when,
                                        settings.issuesUrl));
    }

    void onCrash(void* platformInfo)
    {
       #if JUCE_WINDOWS
        write(describe(static_cast<EXCEPTION_POINTERS*>(platformInfo)), platformInfo);
       #else
        write(describe((int) (juce::pointer_sized_int) platformInfo), nullptr);
       #endif
    }

    /** An exception nothing caught, or a noexcept one thrown through: said,
        and the process ended without the system's own crash dialog. */
    [[noreturn]] void onTerminate()
    {
        juce::String what = "std::terminate";
        if (const auto exception = std::current_exception())
        {
            try
            {
                std::rethrow_exception(exception);
            }
            catch (const std::exception& e)
            {
                what = "an uncaught exception: " + juce::String(e.what());
            }
            catch (...)
            {
                what = "an uncaught exception";
            }
        }
        write(what, nullptr);
        std::_Exit(3);
    }
} // namespace

void install(const juce::File& folder, const juce::String& version, const juce::String& issuesUrl)
{
    installed() = { folder, version, issuesUrl };
    prune(folder, kKept);
    juce::SystemStats::setApplicationCrashHandler(onCrash);
    std::set_terminate(onTerminate);
}

juce::String reportText(const juce::String& version, const juce::String& what, const juce::String& backtrace,
                        juce::Time when, const juce::String& issuesUrl)
{
    juce::String text;
    text << "SoundSplice crash report\n\n"
         << "SoundSplice " << version << " stopped with " << what << ".\n"
         << "When: " << when.toString(true, true, true, true) << "\n"
         << "System: " << juce::SystemStats::getOperatingSystemName()
         << (juce::SystemStats::isOperatingSystem64Bit() ? " (64-bit)" : "") << ", "
         << juce::SystemStats::getCpuModel().trim() << ", " << juce::SystemStats::getNumCpus() << " cores, "
         << juce::SystemStats::getMemorySizeInMegabytes() << " MB\n\n"
         << "Where (the most recent call first):\n"
         << backtrace.trimEnd() << "\n\n"
         << "This report was saved on this computer and hasn't been sent anywhere.\n"
         << "To help fix the problem, attach it to a new issue at " << issuesUrl << "\n";
   #if JUCE_WINDOWS
    text << "with the .dmp file of the same name beside it, which a developer can open in a debugger.\n";
   #endif
    return text;
}

juce::String fromTheCrash(const juce::String& backtrace)
{
    const auto lines = juce::StringArray::fromLines(backtrace.trimEnd());

    // Windows: everything above the dispatcher that called the handler.
    for (int i = lines.size() - 1; i >= 0; --i)
        if (lines[i].contains("KiUserExceptionDispatcher"))
            return lines.joinIntoString("\n", i + 1);

    // Elsewhere: the handler's own frames, from the top.
    int first = 0;
    while (first < lines.size()
           && (lines[first].contains("getStackBacktrace") || lines[first].contains("crashreports") || lines[first].contains("handleCrash")))
        ++first;
    // And the kernel's signal frame below them, where there's a name for it.
    if (first > 0 && first < lines.size()
        && (lines[first].contains("_sigtramp") || lines[first].contains("__restore_rt") || lines[first].contains("killpg")))
        ++first;
    return first < lines.size() ? lines.joinIntoString("\n", first) : backtrace.trimEnd();
}

juce::String reportName(juce::Time when)
{
    return when.formatted("crash-%Y-%m-%d-%H%M%S-") + juce::String(when.getMilliseconds()).paddedLeft('0', 3) + ".txt";
}

juce::Array<juce::File> reports(const juce::File& folder)
{
    auto found = folder.findChildFiles(juce::File::findFiles, false, "crash-*.txt");
    std::sort(found.begin(), found.end(), [](const juce::File& a, const juce::File& b) { return a.getFileName() < b.getFileName(); });
    return found;
}

juce::Array<juce::File> unseen(const juce::File& folder)
{
    const auto seen = folder.getChildFile(kSeenFile).loadFileAsString().trim();
    juce::Array<juce::File> result;
    for (const auto& report : reports(folder))
        if (report.getFileName() > seen)
            result.add(report);
    return result;
}

void markSeen(const juce::File& folder)
{
    if (const auto all = reports(folder); ! all.isEmpty())
        folder.getChildFile(kSeenFile).replaceWithText(all.getLast().getFileName());
}

void prune(const juce::File& folder, int keep)
{
    const auto all = reports(folder);
    for (int i = 0; i < all.size() - keep; ++i)
    {
        all[i].withFileExtension("dmp").deleteFile();
        all[i].deleteFile();
    }
}

} // namespace soundsplice::app::crashreports
