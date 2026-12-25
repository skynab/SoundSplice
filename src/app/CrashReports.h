#pragma once

#include <juce_core/juce_core.h>

namespace soundsplice::app::crashreports
{
/**
    When the app crashes, a report of it is written beside the settings
    (app::crashReportsFolder) - what went wrong, where, the version and the
    system - and, on Windows, a minidump beside it for a debugger. Nothing is
    sent anywhere: the next launch says a report was saved and offers to show
    it, and Help > Crash Reports shows them after, to attach to an issue by
    hand.

    Only the app's own window process installs it. A plugin probe crashing is
    a scan doing its job (app/PluginProbe.h), and a render job's crash is
    already the render queue's to report.

    A crash is the system's (an access violation, a signal), an exception
    nothing caught, std::terminate, or, on Windows, abort(), which there
    would end the process without the crash handler hearing of it.

    The writing happens in the crash, so it does as little as it can, once:
    a second crash while writing (an abort from the first, say) is let go.

    On Windows the stack is walked from the thread's own state at the crash.
    Each frame is named where the program's .pdb is beside it, as in a
    developer's build. Where it isn't, as in a shipped build, the frame is
    given as "SoundSplice + 0x1a2b3c", which the release's .pdb that CI keeps
    names later, as it does the minidump.
*/

/** From now on, a crash writes a report into @p folder for a build of
    @p version; @p issuesUrl is where it says to report it. Clears all but the
    newest kKept reports first. */
void install(const juce::File& folder, const juce::String& version, const juce::String& issuesUrl);

inline constexpr int kKept = 10;

/** A report's text: @p what went wrong, @p backtrace where, and when. */
juce::String reportText(const juce::String& version, const juce::String& what, const juce::String& backtrace,
                        juce::Time when, const juce::String& issuesUrl);

/** @p backtrace, taken inside the crash handler, from where the crash was:
    the handler's own frames, and the system's that called it, left out. As
    it was if they can't be told apart. For macOS and Linux, where the
    handler's backtrace is all there is. */
juce::String fromTheCrash(const juce::String& backtrace);

/** A report's file name, "crash-2026-12-24-140311-042.txt": in the order they
    were written when sorted by name. */
juce::String reportName(juce::Time when);

/** The reports in @p folder, oldest first. */
juce::Array<juce::File> reports(const juce::File& folder);

/** The reports written since the user was last told of one, oldest first. */
juce::Array<juce::File> unseen(const juce::File& folder);

/** Notes that the user has been told of every report there is now. */
void markSeen(const juce::File& folder);

/** Deletes all but the newest @p keep reports, and the minidumps beside them. */
void prune(const juce::File& folder, int keep);

} // namespace soundsplice::app::crashreports
