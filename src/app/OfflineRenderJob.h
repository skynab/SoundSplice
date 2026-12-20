#pragma once

#include <functional>
#include <memory>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

namespace soundsplice::app
{
/**
    Runs a long render on a background thread behind a progress window.

    Offline rendering used to happen on the message thread, which froze the app
    for the whole export - no progress, no cancel, and on a long project no way
    to tell it apart from a hang. Stem export made that up to eight renders back
    to back.

    Moving the loop off the message thread is safe because
    AudioEngine::renderOffline already suspends the audio device for its
    duration: the mixer has exactly one writer by design, and this moves which
    thread holds that writership rather than adding a second one. **The caller
    is still responsible for keeping the message thread out of the engine while
    a job runs** - see MainComponent's offlineRenderInProgress_, and note that
    its timer frees retired audio objects on every tick.

    Deliberately generic rather than export-shaped: it knows about progress and
    cancellation, not about files or formats.

    The window works as JUCE's ThreadWithProgressWindow's does: put into a
    modal state *without* a modal loop, so this needs no
    JUCE_MODAL_LOOPS_PERMITTED (which the app target does not define), and
    watched by a timer that hears when the thread stops or Cancel is pressed.
    It isn't a ThreadWithProgressWindow because that makes its window however
    it's run, and a headless app (the tests' harness, `SoundSplice --render`)
    makes none: there's nobody to see it, and on Linux with no window manager
    making one ends the process, with an X error Xlib exits on
    (setShowsWindow).
*/
class OfflineRenderJob final : public juce::Thread, private juce::Timer
{
public:
    /** Runs on the background thread. */
    using Work = std::function<void (OfflineRenderJob&)>;

    /** Starts the job and shows its window. Ownership is returned to the
        caller so it can be stopped on shutdown - quitting mid-export must not
        leave a thread running in an engine that is being torn down.

        @p onFinished runs on the message thread, with whether the user
        cancelled. */
    static std::unique_ptr<OfflineRenderJob> launch(const juce::String& title,
                                                    Work work,
                                                    std::function<void (bool cancelled)> onFinished)
    {
        auto job = std::unique_ptr<OfflineRenderJob>(
            new OfflineRenderJob(title, std::move(work), std::move(onFinished)));
        job->start();
        return job;
    }

    /** Whether jobs launched from now on have a window. MainComponent turns
        it off when it's headless. */
    static void setShowsWindow(bool shows) { showsWindow() = shows; }

    ~OfflineRenderJob() override
    {
        stopTimer();
        stopThread(kStopTimeoutMs);
    }

    /** Background thread: true once the user has pressed Cancel, or the job is
        being stopped. Work should return promptly when this goes true. */
    bool shouldAbort() const { return threadShouldExit(); }

    /** Background thread: reports progress in 0..1 and what is happening. */
    void report(double fraction, const juce::String& what)
    {
        progress_ = juce::jlimit(0.0, 1.0, fraction);
        const juce::ScopedLock lock(messageLock_);
        message_ = what;
    }

    void run() override
    {
        if (work_)
            work_(*this);
    }

private:
    static constexpr int kStopTimeoutMs = 10000; // as long as ThreadWithProgressWindow waits

    OfflineRenderJob(const juce::String& title, Work work, std::function<void (bool)> onFinished)
        : juce::Thread("SoundSplice render job"),
          work_(std::move(work)),
          onFinished_(std::move(onFinished))
    {
        if (! showsWindow())
            return;

        // A progress bar and Cancel, as ThreadWithProgressWindow builds them.
        window_.reset(juce::LookAndFeel::getDefaultLookAndFeel().createAlertWindow(
            title, {}, TRANS("Cancel"), {}, {}, juce::MessageBoxIconType::NoIcon, 1, nullptr));
        window_->setEscapeKeyCancels(false);
        window_->addProgressBarComponent(progress_);
    }

    static bool& showsWindow()
    {
        static bool shows = true;
        return shows;
    }

    void start()
    {
        startThread();
        startTimer(window_ != nullptr ? 100 : 20);
        if (window_ != nullptr)
        {
            showMessage();
            window_->enterModalState();
        }
    }

    void showMessage()
    {
        const juce::ScopedLock lock(messageLock_);
        window_->setMessage(message_);
    }

    /** Done once the thread has stopped, or cancelled once Cancel has
        dismissed the window while it still runs. */
    void timerCallback() override
    {
        const bool running   = isThreadRunning();
        const bool dismissed = window_ != nullptr && ! window_->isCurrentlyModal(false);
        if (running && ! dismissed)
        {
            if (window_ != nullptr)
                showMessage();
            return;
        }

        stopTimer();
        stopThread(kStopTimeoutMs);
        if (window_ != nullptr)
        {
            window_->exitModalState(1);
            window_->setVisible(false);
        }

        // Posted rather than run inline: the owner's completion handler is very
        // likely to release this job, and deleting an object from inside its
        // own callback is a good way to crash on the way out of it.
        if (auto finished = std::move(onFinished_))
            juce::MessageManager::callAsync([finished, cancelled = running] { finished(cancelled); });
    }

    Work                               work_;
    std::function<void (bool)>         onFinished_;
    double                             progress_ = 0.0; // the window's bar reads it
    juce::CriticalSection              messageLock_;
    juce::String                       message_;
    std::unique_ptr<juce::AlertWindow> window_; // after progress_, which it refers to
};

} // namespace soundsplice::app
