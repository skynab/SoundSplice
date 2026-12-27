#include <catch2/catch_test_macros.hpp>

#include <set>

#include <juce_gui_basics/juce_gui_basics.h>

#include <app/LicencesDialog.h>
#include <app/Theme.h>
#include <app/ThirdPartyNotices.h>

using namespace soundsplice;

// Help > Third-Party Licences, and the notices it shows: the build's own
// THIRD-PARTY-NOTICES.txt (cmake/notices.cmake), embedded in the program.

namespace
{
    struct JuceFixture
    {
        juce::ScopedJuceInitialiser_GUI juce;
    };

    const juce::String rule    = juce::String::repeatedString("=", 78);
    const juce::String divider = juce::String::repeatedString("-", 78);

#if JUCE_LINUX
    constexpr bool onLinux = true; // where vo-aacenc is linked (cmake/voaacenc.cmake)
#else
    constexpr bool onLinux = false;
#endif
    constexpr bool withStems = SOUNDSPLICE_ONNXRUNTIME != 0;

    const notices::Notice* find(const notices::Notices& notices, const juce::String& name)
    {
        for (const auto& entry : notices.entries)
            if (entry.name == name)
                return &entry;
        return nullptr;
    }
}

TEST_CASE("The notices file reads as a preamble, then a component per block", "[gui][licences]")
{
    // Windows line endings, a component with no version and a key the reader
    // doesn't know, as a hand-edited copy might have.
    const auto file = juce::String("Notices for a test\r\n\r\nWhat comes first.\r\n\r\n\r\n")
                    + rule + "\r\nName: Alpha\r\nVersion: 1.2\r\nLicence: MIT\r\nUsed for: Testing\r\n"
                    + "Home page: https://example.com/alpha\r\n" + divider + "\r\nAlpha's licence.\r\n\r\nIts second part.\r\n\r\n\r\n"
                    + rule + "\r\nName: Beta\r\nLicence: ISC\r\nUsed for: Testing too\r\nShipped: always\r\n"
                    + "Home page: https://example.com/beta\r\n" + divider + "\r\nBeta's licence.\r\n";

    const auto notices = notices::parse(file);
    CHECK(notices.preamble == "Notices for a test\n\nWhat comes first.");
    REQUIRE(notices.entries.size() == 2);

    const auto& alpha = notices.entries[0];
    CHECK(alpha.name == "Alpha");
    CHECK(alpha.version == "1.2");
    CHECK(alpha.licence == "MIT");
    CHECK(alpha.usedFor == "Testing");
    CHECK(alpha.homePage == "https://example.com/alpha");
    CHECK(alpha.text == "Alpha's licence.\n\nIts second part.");

    const auto& beta = notices.entries[1];
    CHECK(beta.name == "Beta");
    CHECK(beta.version.isEmpty());
    CHECK(beta.licence == "ISC");
    CHECK(beta.text == "Beta's licence.");
}

TEST_CASE("This build's notices name everything it's built with, each with its licence in full", "[gui][licences]")
{
    const auto& notices = notices::thisBuild();

    // SoundSplice's own licence, and what JUCE's AGPLv3 makes of the program.
    CHECK(notices.preamble.contains("MIT"));
    CHECK(notices.preamble.contains("AGPLv3"));
    REQUIRE_FALSE(notices.entries.empty());
    CHECK(notices.entries.front().name == "SoundSplice");
    CHECK(notices.entries.front().licence == "MIT");
    CHECK(notices.entries.front().text.contains("Permission is hereby granted"));

    std::set<juce::String> names;
    for (const auto& entry : notices.entries)
    {
        INFO(entry.name);
        CHECK(entry.name.isNotEmpty());
        CHECK(entry.licence.isNotEmpty());
        CHECK(entry.usedFor.isNotEmpty());
        CHECK(entry.homePage.startsWith("http"));
        CHECK(entry.text.length() > 100); // the licence itself, not a pointer to one
        CHECK(names.insert(entry.name).second);
    }

    // What the programs link or carry (cmake/notices.cmake says where each is
    // from): a library added to the build without its notice fails here.
    for (const char* name : { "SoundSplice", "JUCE", "FLAC", "libvorbis", "zlib", "libpng", "IJG JPEG library",
                              "HarfBuzz", "SheenBidi", "VST3 SDK", "LV2", "lilv", "serd", "sord", "sratom", "CLAP",
                              "LAME", "libogg", "Opus", "opusfile", "WavPack", "Signalsmith Stretch",
                              "Signalsmith Linear", "Lua", "RNNoise", "whisper.cpp", "MIT KEMAR HRTF measurements" })
    {
        INFO(name);
        CHECK(names.count(name) == 1);
    }
    CHECK(names.count("ONNX Runtime") == (withStems ? 1u : 0u));
    CHECK(names.count("vo-aacenc") == (onLinux ? 1u : 0u));
    CHECK(names.size() == 27u + (withStems ? 1u : 0u) + (onLinux ? 1u : 0u));

    // The two copyleft licences, in full, with what they ask of the program.
    const auto* framework = find(notices, "JUCE");
    REQUIRE(framework != nullptr);
    CHECK(framework->licence == "AGPLv3");
    CHECK(framework->text.contains("GNU AFFERO GENERAL PUBLIC LICENSE"));
    CHECK(framework->text.contains("END OF TERMS AND CONDITIONS"));

    const auto* lame = find(notices, "LAME");
    REQUIRE(lame != nullptr);
    CHECK(lame->text.contains("GNU LIBRARY GENERAL PUBLIC LICENSE"));
    CHECK(lame->text.contains("build SoundSplice from its source")); // how to put a changed LAME in its place

    // A licence kept in a source file's comment, without the comment.
    const auto* lua = find(notices, "Lua");
    REQUIRE(lua != nullptr);
    CHECK(lua->text.startsWith("Copyright (C)"));
    CHECK_FALSE(lua->text.contains("* "));
}

TEST_CASE("Third-Party Licences lists every component, and shows the chosen one's licence", "[gui][licences]")
{
    JuceFixture fixture;

    const auto&    notices = notices::thisBuild();
    LicencesDialog dialog(notices);

    REQUIRE(dialog.rows() == (int) notices.entries.size());
    CHECK(dialog.getWidth() > 0);
    CHECK(dialog.getHeight() > 0);

    // The first, SoundSplice, is shown to start with.
    CHECK(dialog.chosen() == 0);
    CHECK(dialog.cellText(0, LicencesDialog::kName) == "SoundSplice");
    CHECK(dialog.cellText(0, LicencesDialog::kLicence) == "MIT");
    CHECK(dialog.shownHeading().startsWith("SoundSplice "));
    CHECK(dialog.shownText() == notices.entries[0].text);

    int juceRow = -1;
    for (int row = 0; row < dialog.rows(); ++row)
        if (dialog.cellText(row, LicencesDialog::kName) == "JUCE")
            juceRow = row;
    REQUIRE(juceRow > 0);

    CHECK(dialog.cellText(juceRow, LicencesDialog::kVersion) == notices.entries[(size_t) juceRow].version);
    CHECK(dialog.cellText(juceRow, LicencesDialog::kUsedFor) == notices.entries[(size_t) juceRow].usedFor);

    dialog.choose(juceRow);
    CHECK(dialog.chosen() == juceRow);
    CHECK(dialog.shownHeading() == "JUCE " + notices.entries[(size_t) juceRow].version + ": AGPLv3");
    CHECK(dialog.shownText().contains("GNU AFFERO GENERAL PUBLIC LICENSE"));
    CHECK(dialog.shownHomePage().toString(false) == "https://juce.com");

    // Out of the list: nothing shown, rather than the last one.
    CHECK(dialog.cellText(dialog.rows(), LicencesDialog::kName).isEmpty());
}

// Hidden ([.licences-snapshot]), as DesignSnapshots.cpp is: renders the window, its
// licence chosen, to SOUNDSPLICE_SNAPSHOTS (an existing folder) as
// licences-<row>.png, for a look without driving the app by hand.
TEST_CASE("Third-Party Licences snapshot", "[.licences-snapshot]")
{
    JuceFixture    fixture;
    AppLookAndFeel look;
    juce::LookAndFeel::setDefaultLookAndFeel(&look);

    const juce::File folder(juce::SystemStats::getEnvironmentVariable("SOUNDSPLICE_SNAPSHOTS", {}));
    REQUIRE(folder.isDirectory());

    {
        // On the window's own background, as DialogWindow draws it.
        struct Window final : public juce::Component
        {
            LicencesDialog dialog { notices::thisBuild() };
            Window()
            {
                addAndMakeVisible(dialog);
                setSize(dialog.getWidth(), dialog.getHeight());
            }
            void paint(juce::Graphics& g) override { g.fillAll(findColour(juce::ResizableWindow::backgroundColourId)); }
            void resized() override { dialog.setBounds(getLocalBounds()); }
        } window;

        for (const int row : { 0, 1 })
        {
            window.dialog.choose(row);
            const auto image = window.createComponentSnapshot(window.getLocalBounds(), true, 1.0f);
            const auto file  = folder.getChildFile("licences-" + juce::String(row) + ".png");
            file.deleteFile();
            juce::FileOutputStream out(file);
            REQUIRE(out.openedOk());
            REQUIRE(juce::PNGImageFormat().writeImageToStream(image, out));
        }
    }
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
}
