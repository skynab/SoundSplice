#include <catch2/catch_test_macros.hpp>

#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include <app/UpdateCheck.h>

using namespace soundsplice::app::updates;

// Help > Check for Updates without the network: reading versions as tags give
// them, putting them in SemVer's order, and making sense of what GitHub's
// /releases/latest answers.

namespace
{
    Version v(const char* text)
    {
        const auto version = parseVersion(text);
        REQUIRE(version.has_value());
        return *version;
    }

    juce::String latestJson(const juce::String& tag, bool prerelease = false, bool draft = false)
    {
        return R"({"tag_name":")" + tag + R"(","name":"SoundSplice )" + tag.substring(1)
             + R"(","html_url":"https://github.com/skynab/SoundSplice/releases/tag/)" + tag
             + R"(","draft":)" + (draft ? "true" : "false") + R"(,"prerelease":)" + (prerelease ? "true" : "false")
             + R"(,"assets":[]})";
    }
} // namespace

TEST_CASE("A version is read as a tag gives it", "[gui][updates]")
{
    CHECK(v("v0.9.0").toString() == "0.9.0");
    CHECK(v("0.9.0").toString() == "0.9.0");
    CHECK(v("  V1.10.3 ").toString() == "1.10.3");
    CHECK(v("0.9").toString() == "0.9.0");
    CHECK(v("v0.9.0-beta.1").preRelease == "beta.1");
    CHECK(v("1.0.0+build.7").toString() == "1.0.0");
    CHECK(v("1.0.0-rc.1+build.7").toString() == "1.0.0-rc.1");

    for (const char* notOne : { "", "v", "dev-1a2b3c4", "1", "1.2.3.4", "1.x.0", "1.2.3-", "latest" })
    {
        INFO(notOne);
        CHECK_FALSE(parseVersion(notOne).has_value());
    }
}

TEST_CASE("Versions go in SemVer's order", "[gui][updates]")
{
    // Each before the next, as SemVer 2.0.0's own example has them.
    const char* inOrder[] { "0.8.0",         "0.8.1",       "0.9.0-alpha",  "0.9.0-alpha.1", "0.9.0-alpha.beta",
                            "0.9.0-beta",    "0.9.0-beta.2", "0.9.0-beta.11", "0.9.0-rc.1",   "0.9.0",
                            "0.10.0",        "1.0.0" };
    for (size_t i = 0; i + 1 < std::size(inOrder); ++i)
    {
        INFO(inOrder[i] << " < " << inOrder[i + 1]);
        CHECK(compare(v(inOrder[i]), v(inOrder[i + 1])) < 0);
        CHECK(compare(v(inOrder[i + 1]), v(inOrder[i])) > 0);
    }
    CHECK(compare(v("v0.9.0"), v("0.9.0")) == 0);
    CHECK(compare(v("0.9"), v("0.9.0")) == 0);
}

TEST_CASE("GitHub's latest release is read from its answer", "[gui][updates]")
{
    const auto release = parseLatest(latestJson("v0.9.0"));
    REQUIRE(release.has_value());
    CHECK(release->tag == "v0.9.0");
    CHECK(release->name == "SoundSplice 0.9.0");
    CHECK(release->version.toString() == "0.9.0");
    CHECK(release->page.toString(false) == "https://github.com/skynab/SoundSplice/releases/tag/v0.9.0");

    // Not a release to offer: a draft, a pre-release, or nothing usable.
    CHECK_FALSE(parseLatest(latestJson("v0.9.0", true)).has_value());
    CHECK_FALSE(parseLatest(latestJson("v0.9.0", false, true)).has_value());
    CHECK_FALSE(parseLatest(latestJson("nightly")).has_value());
    CHECK_FALSE(parseLatest(R"({"tag_name":"v0.9.0","html_url":"http://example.com/"})").has_value());
    CHECK_FALSE(parseLatest(R"({"message":"Not Found"})").has_value());
    CHECK_FALSE(parseLatest("<html>").has_value());
    CHECK_FALSE(parseLatest("").has_value());
}

TEST_CASE("A check says whether there's a newer release, or why it couldn't tell", "[gui][updates]")
{
    SECTION("A newer release is offered, with its page")
    {
        const auto outcome = judge("0.8.0", 200, latestJson("v0.9.0"));
        REQUIRE(outcome.kind == Outcome::Kind::Newer);
        const auto message = describe(outcome, "0.8.0");
        CHECK(message.offerDownload);
        CHECK(message.text.contains("0.9.0"));
        CHECK(message.text.contains("0.8.0"));
    }

    SECTION("The same release is up to date, and so is a build ahead of every release")
    {
        CHECK(judge("0.9.0", 200, latestJson("v0.9.0")).kind == Outcome::Kind::UpToDate);
        CHECK_FALSE(describe(judge("0.9.0", 200, latestJson("v0.9.0")), "0.9.0").offerDownload);

        const auto ahead = judge("1.0.0", 200, latestJson("v0.9.0"));
        CHECK(ahead.kind == Outcome::Kind::UpToDate);
        CHECK(describe(ahead, "1.0.0").text.contains("ahead"));

        // A pre-release build is behind the release it leads to.
        CHECK(judge("0.9.0-beta.1", 200, latestJson("v0.9.0")).kind == Outcome::Kind::Newer);
    }

    SECTION("Failing says why, and offers nothing")
    {
        for (const auto& [status, body] : std::vector<std::pair<int, juce::String>> {
                 { 0, {} }, { 404, R"({"message":"Not Found"})" }, { 403, "{}" }, { 429, "{}" },
                 { 500, "{}" }, { 200, "<html>" } })
        {
            INFO(status);
            const auto outcome = judge("0.8.0", status, body);
            CHECK(outcome.kind == Outcome::Kind::Failed);
            CHECK(outcome.problem.isNotEmpty());
            const auto message = describe(outcome, "0.8.0");
            CHECK_FALSE(message.offerDownload);
            CHECK(message.text == outcome.problem);
        }
        CHECK(judge("0.8.0", 404, {}).problem.contains("no release"));
        CHECK(judge("dev", 200, latestJson("v0.9.0")).kind == Outcome::Kind::Failed);
    }
}

TEST_CASE("The update check asks the project's own repository", "[gui][updates]")
{
    CHECK(latestReleaseApi("https://github.com/skynab/SoundSplice").toString(false)
          == "https://api.github.com/repos/skynab/SoundSplice/releases/latest");
    CHECK(latestReleaseApi("https://github.com/skynab/SoundSplice/").toString(false)
          == "https://api.github.com/repos/skynab/SoundSplice/releases/latest");
    CHECK(latestReleasePage("https://github.com/skynab/SoundSplice").toString(false)
          == "https://github.com/skynab/SoundSplice/releases/latest");
}

TEST_CASE("An update check that can't connect answers that it couldn't", "[gui][updates]")
{
    juce::ScopedJuceInitialiser_GUI juce;

    // A port that was just free: nothing listens there now.
    int port = 0;
    {
        juce::StreamingSocket probe;
        REQUIRE(probe.createListener(0, "127.0.0.1"));
        port = probe.getBoundPort();
    }

    std::optional<int> status;
    Fetcher            fetcher;
    fetcher.fetch(juce::URL("http://127.0.0.1:" + juce::String(port) + "/releases/latest"), {},
                  [&](int answer, juce::String) { status = answer; });
    for (int i = 0; i < 100 && ! status.has_value(); ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);

    REQUIRE(status.has_value());
    CHECK(*status == 0);
    CHECK(judge("0.8.0", *status, {}).problem.contains("couldn't be reached"));
}

TEST_CASE("An update check stopped while it waits ends at once, and never answers", "[gui][updates]")
{
    juce::ScopedJuceInitialiser_GUI juce;

    // A server that takes the connection and never replies, so the check is
    // still waiting - for up to its ten-second timeout - when it's stopped.
    juce::StreamingSocket server;
    REQUIRE(server.createListener(0, "127.0.0.1"));

    bool answered = false;
    {
        Fetcher fetcher;
        fetcher.fetch(juce::URL("http://127.0.0.1:" + juce::String(server.getBoundPort()) + "/releases/latest"), {},
                      [&](int, juce::String) { answered = true; });
        juce::Thread::sleep(300);
        REQUIRE(fetcher.busy());

        const auto started = juce::Time::getMillisecondCounterHiRes();
        fetcher.cancel();
        CHECK(juce::Time::getMillisecondCounterHiRes() - started < 3000.0);
        CHECK_FALSE(fetcher.busy());
    }
    juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
    CHECK_FALSE(answered);
}

// Hidden ("[.network]"): asks GitHub itself, so it's run by hand -
// soundsplice_gui_tests "[.network]" - not in CI, where the network and
// GitHub's rate limit aren't ours to count on.
TEST_CASE("GitHub's real answer is read, and 0.8.0 compared with it", "[.network][updates]")
{
    juce::ScopedJuceInitialiser_GUI juce;

    std::optional<std::pair<int, juce::String>> answer;
    Fetcher                                     fetcher;
    fetcher.fetch(latestReleaseApi("https://github.com/skynab/SoundSplice"),
                  "Accept: application/vnd.github+json\r\nUser-Agent: SoundSplice/0.8.0",
                  [&](int status, juce::String body) { answer.emplace(status, body); });
    for (int i = 0; i < 300 && ! answer.has_value(); ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);

    REQUIRE(answer.has_value());
    INFO(answer->second.substring(0, 300));
    REQUIRE(answer->first == 200);
    const auto outcome = judge("0.8.0", answer->first, answer->second);
    REQUIRE(outcome.latest.has_value());
    CHECK(outcome.kind != Outcome::Kind::Failed);
    CHECK(compare(outcome.latest->version, v("0.8.0")) >= 0);
    UNSCOPED_INFO("latest: " << outcome.latest->tag << " at " << outcome.latest->page.toString(false));
    CHECK(describe(outcome, "0.8.0").text.isNotEmpty());
}
