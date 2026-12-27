#pragma once

#include <functional>
#include <optional>

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

namespace soundsplice::app::updates
{
/**
    Help > Check for Updates: asks GitHub for the project's latest release,
    only when the user chooses it (nothing is checked on its own), and says
    whether it's newer than this build.

    This is the part to test without a network: reading a version, putting
    two in order, and making sense of GitHub's answer
    (tests/gui/UpdateCheckTests.cpp). Fetcher does the asking, on a thread of
    its own; MainComponent shows what comes back.

    JUCE has no HTTPS on Linux without curl, which the Linux build leaves out
    (JUCE_USE_CURL=0, so it needs no libcurl), so there the command opens the
    latest release's page instead - see canAskHere().
*/

/** A version as a tag gives it: "v0.9.0", "0.9.0", "0.9.0-beta.1". */
struct Version
{
    int          major = 0, minor = 0, patch = 0;
    juce::String preRelease; // what follows the hyphen; empty for a release

    juce::String toString() const
    {
        auto text = juce::String(major) + "." + juce::String(minor) + "." + juce::String(patch);
        return preRelease.isEmpty() ? text : text + "-" + preRelease;
    }
};

namespace detail
{
    inline bool allDigits(const juce::String& text)
    {
        return text.isNotEmpty() && text.containsOnly("0123456789");
    }

    /** One dot-separated part of a pre-release, by SemVer 2.0.0 section 11:
        numbers by value, below words, which go by their characters. */
    inline int compareIdentifier(const juce::String& a, const juce::String& b)
    {
        const bool numberA = allDigits(a), numberB = allDigits(b);
        if (numberA && numberB)
        {
            const auto valueA = a.getLargeIntValue(), valueB = b.getLargeIntValue();
            return valueA < valueB ? -1 : (valueA > valueB ? 1 : 0);
        }
        if (numberA != numberB)
            return numberA ? -1 : 1;
        const int order = a.compare(b);
        return order < 0 ? -1 : (order > 0 ? 1 : 0);
    }
} // namespace detail

/** @p text as a version, with or without its "v", its build metadata
    ("+...") ignored; nothing if it isn't one. "0.9" counts as 0.9.0. */
inline std::optional<Version> parseVersion(juce::String text)
{
    text = text.trim();
    if (text.startsWithIgnoreCase("v"))
        text = text.substring(1);
    text = text.upToFirstOccurrenceOf("+", false, false);

    const auto core = text.upToFirstOccurrenceOf("-", false, false);
    Version    version;
    version.preRelease = text.fromFirstOccurrenceOf("-", false, false);
    if (text.contains("-") && version.preRelease.isEmpty())
        return std::nullopt;

    const auto parts = juce::StringArray::fromTokens(core, ".", "");
    if (parts.size() < 2 || parts.size() > 3)
        return std::nullopt;
    for (const auto& part : parts)
        if (! detail::allDigits(part))
            return std::nullopt;

    version.major = parts[0].getIntValue();
    version.minor = parts[1].getIntValue();
    version.patch = parts.size() == 3 ? parts[2].getIntValue() : 0;
    return version;
}

/** Below zero if @p a comes before @p b, zero if they're the same, above if
    after - by SemVer's precedence, so 0.9.0-beta.1 comes before 0.9.0. */
inline int compare(const Version& a, const Version& b)
{
    const int numbersA[] { a.major, a.minor, a.patch };
    const int numbersB[] { b.major, b.minor, b.patch };
    for (int i = 0; i < 3; ++i)
        if (numbersA[i] != numbersB[i])
            return numbersA[i] < numbersB[i] ? -1 : 1;

    if (a.preRelease == b.preRelease)
        return 0;
    if (a.preRelease.isEmpty() || b.preRelease.isEmpty())
        return a.preRelease.isEmpty() ? 1 : -1;

    const auto partsA = juce::StringArray::fromTokens(a.preRelease, ".", "");
    const auto partsB = juce::StringArray::fromTokens(b.preRelease, ".", "");
    for (int i = 0; i < juce::jmin(partsA.size(), partsB.size()); ++i)
        if (const int order = detail::compareIdentifier(partsA[i], partsB[i]); order != 0)
            return order;
    return partsA.size() < partsB.size() ? -1 : (partsA.size() > partsB.size() ? 1 : 0);
}

/** A published release, as GitHub describes it. */
struct Release
{
    Version      version;
    juce::String tag;  // "v0.9.0"
    juce::String name; // its title, "SoundSplice 0.9.0"
    juce::URL    page; // where to read and download it
};

/** GitHub's answer to /releases/latest (its newest release that's neither a
    draft nor a pre-release); nothing if it isn't one, or names no version. */
inline std::optional<Release> parseLatest(const juce::String& json)
{
    const auto answer = juce::JSON::parse(json);
    if (! answer.isObject() || (bool) answer.getProperty("draft", false) || (bool) answer.getProperty("prerelease", false))
        return std::nullopt;

    Release release;
    release.tag = answer.getProperty("tag_name", {}).toString();
    const auto version = parseVersion(release.tag);
    const auto page    = answer.getProperty("html_url", {}).toString();
    if (! version.has_value() || ! page.startsWith("https://"))
        return std::nullopt;

    release.version = *version;
    release.name    = answer.getProperty("name", {}).toString();
    release.page    = juce::URL(page);
    return release;
}

/** What a check found. */
struct Outcome
{
    enum class Kind
    {
        Newer,    // a release after this build
        UpToDate, // none after it (this build may be ahead of every release)
        Failed,   // couldn't tell
    };

    Kind                   kind = Kind::Failed;
    std::optional<Release> latest;  // when GitHub's answer was read
    juce::String           problem; // when Failed: why, in a sentence
};

/** Makes sense of GitHub's answer - its HTTP status, 0 if it never came,
    and its body - for a build of version @p running. */
inline Outcome judge(const juce::String& running, int status, const juce::String& body)
{
    Outcome outcome;
    if (status == 0)
        outcome.problem = "GitHub couldn't be reached. Check the internet connection and try again.";
    else if (status == 404)
        outcome.problem = "There's no release on GitHub yet.";
    else if (status == 403 || status == 429)
        outcome.problem = "GitHub is limiting how often it's asked from this address. Try again in a while.";
    else if (status != 200)
        outcome.problem = "GitHub answered with an error (HTTP " + juce::String(status) + "). Try again later.";
    else if (outcome.latest = parseLatest(body); ! outcome.latest.has_value())
        outcome.problem = "GitHub's answer couldn't be read.";
    else if (const auto current = parseVersion(running); ! current.has_value())
        outcome.problem = "This build's version (" + running + ") can't be compared with a release's.";
    else
        outcome.kind = compare(outcome.latest->version, *current) > 0 ? Outcome::Kind::Newer : Outcome::Kind::UpToDate;
    return outcome;
}

/** What to tell the user about @p outcome, for a build of version @p running. */
struct Message
{
    juce::String title, text;
    bool         offerDownload = false; // a button to open the release's page
};

inline Message describe(const Outcome& outcome, const juce::String& running)
{
    switch (outcome.kind)
    {
        case Outcome::Kind::Newer:
            return { "An Update Is Available",
                     "SoundSplice " + outcome.latest->version.toString() + " is out. This is " + running + ".",
                     true };

        case Outcome::Kind::UpToDate:
        {
            const auto latest = outcome.latest->version.toString();
            const auto current = parseVersion(running);
            if (current.has_value() && compare(*current, outcome.latest->version) > 0)
                return { "SoundSplice Is Up to Date", "This is " + running + ", ahead of the latest release, " + latest + "." };
            return { "SoundSplice Is Up to Date", "This is " + running + ", the latest release." };
        }

        case Outcome::Kind::Failed:
            break;
    }
    return { "Couldn't Check for Updates", outcome.problem };
}

/** Where the project's releases are asked about, for its home page
    (project(HOMEPAGE_URL), "https://github.com/owner/name"). */
inline juce::URL latestReleaseApi(const juce::String& homepage)
{
    const auto repository = homepage.fromFirstOccurrenceOf("github.com/", false, true).trimCharactersAtEnd("/");
    return juce::URL("https://api.github.com/repos/" + repository + "/releases/latest");
}

/** The latest release's page on the project's site. */
inline juce::URL latestReleasePage(const juce::String& homepage)
{
    return juce::URL(homepage.trimCharactersAtEnd("/") + "/releases/latest");
}

/** Whether this build can ask GitHub itself, over HTTPS. */
constexpr bool canAskHere()
{
#if JUCE_LINUX && ! JUCE_USE_CURL
    return false;
#else
    return true;
#endif
}

/**
    Asks once, on a thread of its own, and hands the answer to the message
    thread. Destroying it stops the asking, so a window closed mid-check
    doesn't wait out the timeout or hear back.
*/
class Fetcher : private juce::Thread
{
public:
    using Done = std::function<void(int status, juce::String body)>;

    Fetcher() : juce::Thread("Update check") {}
    ~Fetcher() override { cancel(); }

    /** Whether a check is under way. */
    bool busy() const { return isThreadRunning(); }

    /** Asks @p url with @p headers, then calls @p done on the message thread
        - unless cancelled first. Ignored while a check is under way. */
    void fetch(const juce::URL& url, const juce::String& headers, Done done)
    {
        if (busy())
            return;
        url_     = url;
        headers_ = headers;
        done_    = std::move(done);
        startThread();
    }

    void cancel()
    {
        signalThreadShouldExit();
        {
            const juce::ScopedLock lock(streamLock_);
            if (stream_ != nullptr)
                stream_->cancel();
        }
        stopThread(kTimeoutMs + 2000);
    }

private:
    static constexpr int kTimeoutMs = 10000;

    void run() override
    {
        int          status = 0;
        juce::String body;
        {
            juce::WebInputStream stream(url_, false);
            stream.withExtraHeaders(headers_).withConnectionTimeout(kTimeoutMs).withNumRedirectsToFollow(3);
            {
                const juce::ScopedLock lock(streamLock_);
                if (threadShouldExit())
                    return;
                stream_ = &stream;
            }
            if (stream.connect(nullptr))
            {
                status = stream.getStatusCode();
                body   = stream.readEntireStreamAsString();
            }
            const juce::ScopedLock lock(streamLock_);
            stream_ = nullptr;
        }

        if (threadShouldExit())
            return;
        juce::MessageManager::callAsync([done = done_, status, body] { done(status, body); });
    }

    juce::URL             url_;
    juce::String          headers_;
    Done                  done_;
    juce::CriticalSection streamLock_;
    juce::WebInputStream* stream_ = nullptr;
};

} // namespace soundsplice::app::updates
