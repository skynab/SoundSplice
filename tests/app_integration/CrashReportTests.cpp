#include <catch2/catch_test_macros.hpp>

#include "AppFixture.h"
#include "CommandTable.h"
#include "CrashReports.h"
#include "SettingsLocation.h"

using namespace soundsplice;
using T = MainComponentTestAccess;

// Help > Crash Reports, in the whole app: there once a crash has left a
// report beside the settings, and showing them counts as being told.

TEST_CASE("Help > Crash Reports is there once a crash has left a report", "[app][crash]")
{
    AppFixture app;
    const auto folder = app::crashReportsFolder();

    // The sandbox's, beside its settings - never the user's.
    REQUIRE(folder.isAChildOf(app.folder));
    CHECK_FALSE(T::active(*app, commands::crashReports));

    REQUIRE(folder.createDirectory());
    folder.getChildFile(app::crashreports::reportName(juce::Time::getCurrentTime())).replaceWithText("report");
    CHECK(T::active(*app, commands::crashReports));
    CHECK(app::crashreports::unseen(folder).size() == 1);

    REQUIRE(T::run(*app, commands::crashReports));
    CHECK(app::crashreports::unseen(folder).isEmpty());
    CHECK(T::active(*app, commands::crashReports));
}
