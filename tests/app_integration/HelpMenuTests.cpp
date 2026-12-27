#include <catch2/catch_test_macros.hpp>

#include <vector>

#include "AppFixture.h"
#include "CommandTable.h"

using namespace soundsplice;
using T = MainComponentTestAccess;

// The Help menu: the release notes, reporting a problem, the crash reports,
// checking for an update, the third-party licences and About, as commands like
// any other. A headless app - these tests, a render from the command line -
// never goes to the network or the browser.

TEST_CASE("The Help menu comes last, with its six commands", "[app][help]")
{
    AppFixture app;

    const auto names = T::menuBarNames(*app);
    REQUIRE(names[names.size() - 1] == "Help");

    const auto       help = T::menu(*app, names.size() - 1); // the iterator only refers to it
    std::vector<int> ids;
    for (juce::PopupMenu::MenuItemIterator item(help); item.next();)
        if (item.getItem().commandManager != nullptr)
            ids.push_back(item.getItem().itemID);

    CHECK(ids == std::vector<int> { commands::releaseNotes, commands::reportProblem, commands::crashReports,
                                    commands::checkForUpdates, commands::thirdPartyLicences, commands::aboutApp });
    for (const int id : ids)
    {
        INFO(commands::find(id)->name);
        // Crash Reports only once there's one to show (CrashReportTests.cpp).
        CHECK(T::active(*app, id) == (id != commands::crashReports));
    }
}

TEST_CASE("Checking for updates in a headless app asks nothing", "[app][help]")
{
    AppFixture app;

    REQUIRE(T::run(*app, commands::checkForUpdates));
    CHECK_FALSE(T::checkingForUpdates(*app));
    CHECK(T::active(*app, commands::checkForUpdates));

    // And About and Third-Party Licences, in windows, aren't shown either.
    REQUIRE(T::run(*app, commands::aboutApp));
    REQUIRE(T::run(*app, commands::thirdPartyLicences));
    CHECK(juce::TopLevelWindow::getNumTopLevelWindows() == 0);
}
