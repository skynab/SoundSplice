#include <catch2/catch_test_macros.hpp>

#include "AppFixture.h"
#include "CommandTable.h"

using namespace soundsplice;
using T = MainComponentTestAccess;

namespace
{
    /** A transcribed clip on the first track, a second into the timeline. */
    void addTalk(AppFixture& app)
    {
        auto song = T::history(*app).current();
        const double beatsPerSecond = song.bpm / 60.0;
        model::Clip clip;
        clip.id          = model::allocateId(song);
        clip.audioFile   = app.writeTone("talk", 5.0).getFullPathName().toStdString();
        clip.startBeats  = 1.0 * beatsPerSecond;
        clip.lengthBeats = 5.0 * beatsPerSecond;
        clip.transcript  = { { "Hello", 0.0, 0.4 }, { "there.", 0.4, 0.9 }, { "Bye.", 3.0, 3.5 } };
        song.tracks.front().clips.push_back(clip);
        T::history(*app).reset(song);
        T::selectTrack(*app, 0);
    }
}

TEST_CASE("Export Transcript is only offered for a track with words", "[app][transcript]")
{
    AppFixture app;
    T::selectTrack(*app, 0);
    CHECK_FALSE(T::active(*app, commands::exportTranscript));

    addTalk(app);
    CHECK(T::active(*app, commands::exportTranscript));
}

TEST_CASE("A track's transcript exports as captions on the timeline's clock", "[app][transcript]")
{
    AppFixture app;
    addTalk(app);

    const auto srt = app.folder.getChildFile("talk.srt");
    REQUIRE(T::writeTranscript(*app, srt));
    CHECK(srt.loadFileAsString() == "1\n00:00:01,000 --> 00:00:02,000\nHello there.\n\n"
                                    "2\n00:00:04,000 --> 00:00:05,000\nBye.\n\n");

    const auto vtt = app.folder.getChildFile("talk.vtt");
    REQUIRE(T::writeTranscript(*app, vtt));
    CHECK(vtt.loadFileAsString().startsWith("WEBVTT\n\n00:00:01.000 --> 00:00:02.000\nHello there.\n"));

    const auto txt = app.folder.getChildFile("talk.txt");
    REQUIRE(T::writeTranscript(*app, txt));
    CHECK(txt.loadFileAsString() == "[0:01] Hello there.\n\n[0:04] Bye.\n");
}
