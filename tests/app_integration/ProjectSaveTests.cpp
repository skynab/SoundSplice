#include <catch2/catch_test_macros.hpp>

#include "AppFixture.h"
#include "ProjectMedia.h"
#include "model/Serialization.h"

using namespace soundsplice;
using T = MainComponentTestAccess;

TEST_CASE("Saving a project keeps every take's audio, not only the one playing", "[app][project]")
{
    // A clip plays one of its takes; the others are kept to switch to. All
    // of them are the project's audio: saving stores them relative to the
    // project and never sweeps them away as unused.
    AppFixture app;
    const auto project = app.folder.getChildFile("song.splice");
    const auto audio   = app::media::audioFolderFor(project);
    audio.createDirectory();
    const auto take1 = audio.getChildFile("take1.wav");
    const auto take2 = audio.getChildFile("take2.wav");
    REQUIRE(app.writeTone("t1", 1.0).moveFileTo(take1));
    REQUIRE(app.writeTone("t2", 1.0).moveFileTo(take2));

    auto song = T::history(*app).current();
    model::Clip clip;
    clip.id         = model::allocateId(song);
    clip.audioFile  = app::media::pathOf(take1);
    clip.takes      = { { app::media::pathOf(take1), 0.0, "Take 1" }, { app::media::pathOf(take2), 0.0, "Take 2" } };
    clip.activeTake = 0;
    song.tracks.front().clips.push_back(clip);
    T::history(*app).reset(song);
    T::setProjectFile(*app, project);

    REQUIRE(T::saveProjectTo(*app, project));

    REQUIRE(take1.existsAsFile());
    REQUIRE(take2.existsAsFile()); // not in the trash

    // Stored relative to the project, so it moves with it.
    model::Song saved;
    REQUIRE(model::deserialize(project.loadFileAsString().toStdString(), saved));
    const auto& takes = saved.tracks.front().clips.front().takes;
    REQUIRE(takes.size() == 2);
    REQUIRE(takes[1].audioFile == "song Audio/take2.wav");
}

TEST_CASE("Saving a project collects a take's audio from outside into its folder", "[app][project]")
{
    AppFixture app;
    const auto project = app.folder.getChildFile("song.splice");
    // Takes recorded before the project was saved, in the recordings folder.
    const auto recordings = app.folder.getChildFile("Recordings");
    const auto scratch    = recordings.getChildFile("scratch take.wav");
    const auto active     = recordings.getChildFile("active take.wav");
    REQUIRE(app.writeTone("s", 1.0).moveFileTo(scratch));
    REQUIRE(app.writeTone("a", 1.0).moveFileTo(active));

    // Recordings are scratch audio until saved: kept outside the project, so
    // collected into it on save, as a clip's file is.
    auto song = T::history(*app).current();
    model::Clip clip;
    clip.id         = model::allocateId(song);
    clip.audioFile  = app::media::pathOf(active);
    clip.takes      = { { app::media::pathOf(active), 0.0, "Take 1" }, { app::media::pathOf(scratch), 0.0, "Take 2" } };
    song.tracks.front().clips.push_back(clip);
    T::history(*app).reset(song);

    REQUIRE(T::saveProjectTo(*app, project));

    const auto& saved = T::history(*app).current().tracks.front().clips.front();
    for (const auto& take : saved.takes)
        REQUIRE(app::media::fileFromPath(take.audioFile).isAChildOf(app::media::audioFolderFor(project)));
    // The playing take is still the first take's file.
    REQUIRE(saved.audioFile == saved.takes[(size_t) saved.activeTake].audioFile);
}
