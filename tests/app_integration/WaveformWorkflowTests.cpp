#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "AppFixture.h"
#include "CommandTable.h"

using namespace soundsplice;
using T = MainComponentTestAccess;

namespace
{
    const model::Track* waveformTrack(MainComponent& app)
    {
        for (const auto& track : T::history(app).current().tracks)
            if (track.waveformOnly)
                return &track;
        return nullptr;
    }

    int waveformTrackCount(MainComponent& app)
    {
        int count = 0;
        for (const auto& track : T::history(app).current().tracks)
            count += track.waveformOnly ? 1 : 0;
        return count;
    }

    /** How many tracks the Multitrack timeline gives a lane. */
    int lanesShown(MainComponent& app)
    {
        auto&       view = T::arrangement(app);
        const float top  = view.rulerHeightForTesting();
        const float lane = view.laneHeightForTesting();
        int         rows = 0;
        while (view.trackAtYForTesting(top + lane * ((float) rows + 0.5f)) >= 0)
            ++rows;
        return rows;
    }

    bool engineHearsAnyTrack(MainComponent& app)
    {
        for (int i = 0; i < (int) T::history(app).current().tracks.size(); ++i)
            if (T::engine(app).trackContributesToMix(i))
                return true;
        return false;
    }
}

TEST_CASE("A file opened in the Waveform editor isn't on the Multitrack timeline", "[app][waveform]")
{
    AppFixture app;
    const auto lanesBefore = lanesShown(*app);
    T::workspace(*app, layouts::Workspace::AudioEditing);

    const auto file = app.writeTone("take", 2.0);
    T::open(*app, file);

    const auto* track = waveformTrack(*app);
    REQUIRE(track != nullptr);
    REQUIRE(track->waveformSource == file.getFullPathName().toStdString());
    REQUIRE(T::selectedClip(*app) != nullptr); // it's what the editor shows
    REQUIRE(T::editor(*app).file() == file);

    T::workspace(*app, layouts::Workspace::MusicCreation);
    REQUIRE(lanesShown(*app) == lanesBefore);
    REQUIRE(T::selectedClip(*app) == nullptr); // Multitrack has no lane to select it on
}

TEST_CASE("The Waveform editor hears only its file, and Multitrack only the arrangement", "[app][waveform]")
{
    AppFixture app;

    // A clip in the arrangement, imported in Multitrack...
    T::open(*app, app.writeTone("song", 2.0));
    const int sessionTrack = T::selectedTrack(*app);
    REQUIRE_FALSE(T::history(*app).current().tracks[(size_t) sessionTrack].waveformOnly);

    // ...and a file opened in the Waveform editor.
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));

    SECTION("in Waveform the song engine is silent, and play plays the file")
    {
        REQUIRE_FALSE(engineHearsAnyTrack(*app));

        T::play(*app);
        REQUIRE(T::filePlayback(*app).active);
        REQUIRE(T::engine(*app).isAuditioning());
        REQUIRE_FALSE(T::engine(*app).isPlaying());

        T::play(*app); // pause
        REQUIRE_FALSE(T::filePlayback(*app).active);
    }

    SECTION("in Multitrack the arrangement plays, without the Waveform file")
    {
        T::play(*app);
        T::workspace(*app, layouts::Workspace::MusicCreation);
        REQUIRE_FALSE(T::filePlayback(*app).active); // switching stops it

        const auto& tracks = T::history(*app).current().tracks;
        for (int i = 0; i < (int) tracks.size(); ++i)
            if (tracks[(size_t) i].waveformOnly)
                REQUIRE_FALSE(T::engine(*app).trackContributesToMix(i));
        REQUIRE(T::engine(*app).trackContributesToMix(sessionTrack));
    }
}

TEST_CASE("A Waveform edit changes the open file, not Multitrack's time selection", "[app][waveform]")
{
    AppFixture app;

    T::open(*app, app.writeTone("song", 2.0));
    const int  sessionTrack = T::selectedTrack(*app);
    const auto sessionClip  = T::history(*app).current().tracks[(size_t) sessionTrack].clips.front();
    T::setTimeSelection(*app, { 0.0, 2.0, { T::history(*app).current().tracks[(size_t) sessionTrack].id } });

    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));
    const auto before = *T::selectedClip(*app);

    T::editor(*app).selectRange({ 0.5, 1.0 });
    REQUIRE(T::run(*app, commands::deleteAudio));

    // The arrangement's clip is as it was; the file lost half a second.
    REQUIRE(T::history(*app).current().tracks[(size_t) sessionTrack].clips.front() == sessionClip);
    const auto* after = T::selectedClip(*app);
    REQUIRE(after != nullptr);
    REQUIRE_FALSE(*after == before);
    REQUIRE(std::abs(AppFixture::secondsIn(juce::File(juce::String::fromUTF8(after->audioFile.c_str()))) - 1.5) < 0.01);
}

TEST_CASE("Delete with nothing selected in the Waveform editor leaves the file be", "[app][waveform]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));
    const auto tracks = T::history(*app).current().tracks.size();

    // Delete Audio has nothing to delete, and clips and tracks are Multitrack's.
    REQUIRE_FALSE(T::run(*app, commands::deleteAudio));
    REQUIRE_FALSE(T::run(*app, commands::deleteSelectedClip));
    REQUIRE_FALSE(T::run(*app, commands::deleteTrack));
    REQUIRE(T::history(*app).current().tracks.size() == tracks);
    REQUIRE(waveformTrack(*app)->clips.size() == 1);
}

TEST_CASE("Save writes the edits into the file, and undoing it brings the old audio back", "[app][waveform][save]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = app.writeTone("take", 2.0);
    T::open(*app, file);
    REQUIRE_FALSE(T::modified(*app, *waveformTrack(*app)));

    T::editor(*app).selectRange({ 0.5, 1.0 });
    REQUIRE(T::run(*app, commands::deleteAudio));
    REQUIRE(T::modified(*app, *waveformTrack(*app)));

    T::save(*app);

    // On disk: the edit. In the editor: that file, unchanged since the save.
    REQUIRE(std::abs(AppFixture::secondsIn(file) - 1.5) < 0.01);
    REQUIRE(T::selectedClip(*app)->audioFile == file.getFullPathName().toStdString());
    REQUIRE(T::selectedClip(*app)->sourceOffsetSeconds == 0.0);
    REQUIRE_FALSE(T::modified(*app, *waveformTrack(*app)));

    // The file as it was is kept, for the undo.
    const auto kept = T::editsFolder(*app).findChildFiles(juce::File::findFiles, true, "*before save*");
    REQUIRE(kept.size() == 1);
    REQUIRE(std::abs(AppFixture::secondsIn(kept.getFirst()) - 2.0) < 0.01);

    REQUIRE(T::run(*app, commands::undo));
    const auto* undone = T::selectedClip(*app);
    REQUIRE(undone != nullptr);
    REQUIRE(undone->audioFile != file.getFullPathName().toStdString());
    REQUIRE(std::abs(AppFixture::secondsIn(juce::File(juce::String::fromUTF8(undone->audioFile.c_str()))) - 1.5) < 0.01);

    REQUIRE(T::run(*app, commands::undo)); // and the delete
    const auto* original = T::selectedClip(*app);
    REQUIRE(std::abs(AppFixture::secondsIn(juce::File(juce::String::fromUTF8(original->audioFile.c_str()))) - 2.0) < 0.01);
}

TEST_CASE("Closing a Waveform file removes it, and undo brings it back to Open Files", "[app][waveform]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));
    const int clipId = T::selectedClip(*app)->id;

    T::closeFile(*app, clipId);
    REQUIRE(waveformTrackCount(*app) == 0);
    REQUIRE(T::openFilesPane(*app).entries().empty());

    REQUIRE(T::run(*app, commands::undo));
    T::refreshOpenFiles(*app);
    REQUIRE(waveformTrackCount(*app) == 1);
    REQUIRE(T::openFilesPane(*app).entries().size() == 1);
    REQUIRE(T::openFilesPane(*app).entries().front().clipId == clipId);
}

TEST_CASE("Add to Multitrack puts a copy of the file on the timeline", "[app][waveform]")
{
    AppFixture app;
    const auto lanesBefore = lanesShown(*app);
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = app.writeTone("take", 2.0);
    T::open(*app, file);
    const int clipId = T::selectedClip(*app)->id;

    T::addToMultitrack(*app, clipId);

    // It goes to Multitrack to show it, and the Waveform file is still open.
    REQUIRE(lanesShown(*app) == lanesBefore + 1);
    REQUIRE(waveformTrackCount(*app) == 1);
    const auto* shown = T::selectedClip(*app);
    REQUIRE(shown != nullptr);
    REQUIRE(shown->id != clipId);
    REQUIRE(shown->audioFile == file.getFullPathName().toStdString());
}

TEST_CASE("Opening a file that's already open in the Waveform editor shows it", "[app][waveform]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto first  = app.writeTone("first", 1.0);
    const auto second = app.writeTone("second", 1.0);
    T::open(*app, first);
    const int firstId = T::selectedClip(*app)->id;
    T::open(*app, second);
    REQUIRE(T::selectedClip(*app)->id != firstId);

    T::open(*app, first);
    REQUIRE(waveformTrackCount(*app) == 2);
    REQUIRE(T::selectedClip(*app)->id == firstId);
}
