#include "CrashReports.h"

#include <algorithm>
#include <atomic>
#include <csignal>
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

   #if defined(_M_X64) || defined(_M_ARM64)
    /** One frame of a backtrace: "module: function + offset" where the
        module's symbols were found, "module + offset" from the module's start
        where they weren't - a shipped build has no .pdb beside it, and the
        offset is what the build's .pdb is asked about later. */
    juce::String describeFrame(HANDLE process, DWORD64 pc, bool isReturnAddress)
    {
        // A return address is the instruction after the call. The call itself
        // is in the calling function even when it was that function's last.
        const auto lookup = isReturnAddress ? pc - 1 : pc;

        IMAGEHLP_MODULEW64 module {};
        module.SizeOfStruct = sizeof(module);
        if (! SymGetModuleInfoW64(process, lookup, &module))
            return "0x" + juce::String::toHexString((juce::int64) pc);
        const juce::String moduleName(module.ModuleName);

        alignas(SYMBOL_INFOW) unsigned char storage[sizeof(SYMBOL_INFOW) + 256 * sizeof(wchar_t)] {};
        auto* symbol = reinterpret_cast<SYMBOL_INFOW*>(storage);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFOW);
        symbol->MaxNameLen   = 255;
        DWORD64 displacement = 0;
        if (SymFromAddrW(process, lookup, &displacement, symbol))
            return moduleName + ": " + juce::String(symbol->Name) + " + 0x"
                 + juce::String::toHexString((juce::int64) (pc - symbol->Address));

        return moduleName + " + 0x" + juce::String::toHexString((juce::int64) (pc - module.BaseOfImage));
    }

    /** Where the crash was: the stack walked from @p at, the thread's state
        at the crash, so nothing of the handler's own is in it. Symbols are
        looked for beside the program only, where a developer's build keeps
        its .pdb - never on a symbol server, from inside a crash. */
    juce::String backtraceFrom(const CONTEXT& at)
    {
        const auto process = GetCurrentProcess();
        const auto folder  = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory().getFullPathName();
        SymSetOptions(SymGetOptions() | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
        if (! SymInitializeW(process, folder.toWideCharPointer(), TRUE))
            SymSetSearchPathW(process, folder.toWideCharPointer()); // already initialised, by JUCE say

        CONTEXT context = at; // StackWalk64 moves it frame by frame
        STACKFRAME64 frame {};
       #if defined(_M_X64)
        constexpr DWORD machine = IMAGE_FILE_MACHINE_AMD64;
        frame.AddrPC.Offset    = context.Rip;
        frame.AddrStack.Offset = context.Rsp;
        frame.AddrFrame.Offset = context.Rbp;
       #else
        constexpr DWORD machine = IMAGE_FILE_MACHINE_ARM64;
        frame.AddrPC.Offset    = context.Pc;
        frame.AddrStack.Offset = context.Sp;
        frame.AddrFrame.Offset = context.Fp;
       #endif
        frame.AddrPC.Mode = frame.AddrStack.Mode = frame.AddrFrame.Mode = AddrModeFlat;

        juce::String result;
        for (int i = 0; i < 100; ++i)
        {
            if (! StackWalk64(machine, process, GetCurrentThread(), &frame, &context, nullptr,
                              SymFunctionTableAccess64, SymGetModuleBase64, nullptr)
                || frame.AddrPC.Offset == 0)
                break;
            result << i << ": " << describeFrame(process, frame.AddrPC.Offset, i > 0) << "\n";
        }
        return result;
    }
   #else
    juce::String backtraceFrom(const CONTEXT&)
    {
        return fromTheCrash(juce::SystemStats::getStackBacktrace());
    }
   #endif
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

    /** Writes the report, once: a crash in the writing is let go. On Windows,
        @p pointers are the crash's, for the minidump, and @p context the
        thread's state to walk the stack from. */
    void write(const juce::String& what, [[maybe_unused]] void* pointers, [[maybe_unused]] const void* context)
    {
        if (writing.exchange(true))
            return;

        const auto& settings = installed();
        if (! settings.folder.createDirectory())
            return;

        const auto when = juce::Time::getCurrentTime();
        const auto file = settings.folder.getChildFile(reportName(when)).getNonexistentSibling();
       #if JUCE_WINDOWS
        writeMinidump(file.withFileExtension("dmp"), static_cast<EXCEPTION_POINTERS*>(pointers));
        const auto backtrace = context != nullptr ? backtraceFrom(*static_cast<const CONTEXT*>(context))
                                                  : fromTheCrash(juce::SystemStats::getStackBacktrace());
       #else
        const auto backtrace = fromTheCrash(juce::SystemStats::getStackBacktrace());
       #endif
        file.replaceWithText(reportText(settings.version, what, backtrace, when, settings.issuesUrl));
    }

    void onCrash(void* platformInfo)
    {
       #if JUCE_WINDOWS
        const auto* pointers = static_cast<EXCEPTION_POINTERS*>(platformInfo);
        write(describe(pointers), platformInfo, pointers != nullptr ? pointers->ContextRecord : nullptr);
       #else
        write(describe((int) (juce::pointer_sized_int) platformInfo), nullptr, nullptr);
       #endif
    }

    /** The exception being thrown when the program was ended, if there was
        one; @p otherwise if not. */
    juce::String uncaught(const juce::String& otherwise)
    {
        if (const auto exception = std::current_exception())
        {
            try
            {
                std::rethrow_exception(exception);
            }
            catch (const std::exception& e)
            {
                return "an uncaught exception: " + juce::String(e.what());
            }
            catch (...)
            {
                return "an uncaught exception";
            }
        }
        return otherwise;
    }

    /** An exception nothing caught, or a noexcept one thrown through: said,
        and the process ended without the system's own crash dialog. */
    [[noreturn]] void onTerminate()
    {
       #if JUCE_WINDOWS
        CONTEXT context {};
        RtlCaptureContext(&context); // the stack from here: this frame, then whatever called terminate
        write(uncaught("std::terminate"), nullptr, &context);
       #else
        write(uncaught("std::terminate"), nullptr, nullptr);
       #endif
        std::_Exit(3);
    }

   #if JUCE_WINDOWS
    /** abort(), on Windows, where it would end the process without reaching
        the crash handler. That includes std::terminate on any thread but the
        one install() was called on: MSVC keeps a terminate handler per
        thread, and the default one aborts. */
    void onAbort(int)
    {
        CONTEXT context {};
        RtlCaptureContext(&context);
        write(uncaught("an abort (std::terminate, or abort())"), nullptr, &context);
        std::_Exit(3);
    }
   #endif
} // namespace

void install(const juce::File& folder, const juce::String& version, const juce::String& issuesUrl)
{
    installed() = { folder, version, issuesUrl };
    prune(folder, kKept);
    juce::SystemStats::setApplicationCrashHandler(onCrash);
    std::set_terminate(onTerminate);
   #if JUCE_WINDOWS
    std::signal(SIGABRT, onAbort); // the whole process's, unlike the terminate handler
   #endif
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
