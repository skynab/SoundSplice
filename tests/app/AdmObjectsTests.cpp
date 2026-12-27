#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <app/AdmObjects.h>

using namespace soundsplice;
using namespace soundsplice::app::admobjects;
using Catch::Approx;

namespace
{
    /** A 5.1 song at 120 with one track panned around at @p angle. */
    model::Song pannedSong(float angle, float width = 60.0f)
    {
        model::Song song;
        song.bpm         = 120.0;
        song.mixChannels = 6;
        model::addTrack(song, model::TrackType::Audio, "Voice");
        auto& track         = song.tracks.back();
        track.speakers      = 5; // panned around
        track.surroundAngle = angle;
        track.surroundWidth = width;
        return song;
    }
}

TEST_CASE("The panner's degrees are ADM's the other way round", "[app][adm][objects]")
{
    CHECK(azimuthFor(-30.0) == Approx(30.0)); // to the left
    CHECK(azimuthFor(110.0) == Approx(-110.0));
    CHECK(azimuthFor(180.0) == Approx(180.0));
    CHECK(azimuthFor(-190.0) == Approx(-170.0));
    CHECK(angleFor(azimuthFor(75.0)) == Approx(75.0));
}

TEST_CASE("A still track is one block, where its panner has it", "[app][adm][objects]")
{
    const auto song    = pannedSong(-45.0f);
    const auto objects = objectsFor(song, { { 0, 1 } }, 0.0, 8.0); // 4 s
    REQUIRE(objects.size() == 1);
    CHECK(objects[0].name == "Voice");
    REQUIRE(objects[0].channels.size() == 1);
    REQUIRE(objects[0].channels[0].size() == 1);
    const auto& block = objects[0].channels[0][0];
    CHECK(block.start == 0.0);
    CHECK(block.duration == Approx(4.0));
    CHECK(block.azimuth == Approx(45.0));
    CHECK(block.elevation == 0.0);

    // A stereo source: its two channels half its width either side.
    const auto stereo = objectsFor(pannedSong(0.0f, 90.0f), { { 0, 2 } }, 0.0, 8.0);
    REQUIRE(stereo[0].channels.size() == 2);
    CHECK(stereo[0].channels[0][0].azimuth == Approx(45.0));
    CHECK(stereo[0].channels[1][0].azimuth == Approx(-45.0));
}

TEST_CASE("A moving track is a block every so often, ending where it's got to", "[app][adm][objects]")
{
    // From ahead at 0 s to 90 right at 2 s (beat 4), then still.
    auto song = pannedSong(0.0f);
    auto& lane = song.tracks[0].laneFor(model::TrackParam::SurroundAngle);
    lane.addPoint(0.0, 0.0f);
    lane.addPoint(4.0, 90.0f);

    const auto objects = objectsFor(song, { { 0, 1 } }, 0.0, 8.0, 0.5);
    const auto& blocks = objects[0].channels[0];
    // A moment where it starts, four on the way, then one held from 2 s to 4 s.
    REQUIRE(blocks.size() == 6);
    CHECK(blocks[0].start == 0.0);
    CHECK(blocks[0].duration == Approx(1.0e-5));
    CHECK(blocks[0].azimuth == Approx(0.0));
    CHECK(blocks[1].start == Approx(1.0e-5));
    CHECK(blocks[1].start + blocks[1].duration == Approx(0.5));
    CHECK(blocks[1].azimuth == Approx(-22.5));
    CHECK(blocks[4].azimuth == Approx(-90.0));
    CHECK(blocks[5].start == Approx(2.0));
    CHECK(blocks[5].duration == Approx(2.0));
    CHECK(blocks[5].azimuth == Approx(-90.0));

    // Starting at beat 2 (1 s in), the blocks are from there.
    const auto later = objectsFor(song, { { 0, 1 } }, 2.0, 2.0, 0.5);
    REQUIRE(later[0].channels[0].size() == 3);
    CHECK(later[0].channels[0][0].azimuth == Approx(-45.0));
    CHECK(later[0].channels[0][1].azimuth == Approx(-67.5));
    CHECK(later[0].channels[0][2].azimuth == Approx(-90.0));
}

TEST_CASE("An imported object puts its track where it is, and moves it as it moves", "[app][adm][objects]")
{
    auto song = pannedSong(0.0f);
    auto& lane = song.tracks[0].laneFor(model::TrackParam::SurroundAngle);
    lane.addPoint(0.0, -30.0f);
    lane.addPoint(4.0, 60.0f);
    const auto objects = objectsFor(song, { { 0, 1 } }, 0.0, 8.0, 0.25);

    // Back as a placement: the angle every quarter second, on the beats.
    const auto placement = placementOf(song, objects[0], 0.0);
    CHECK(placement.angle == Approx(-30.0));
    REQUIRE(placement.angles.size() >= 9);
    CHECK(placement.angles.front().first == 0.0);
    for (const auto& [beat, angle] : placement.angles)
    {
        INFO(beat);
        if (beat >= 0.5 && beat <= 4.0)
            CHECK(angle == Approx(-30.0 + 90.0 * beat / 4.0).margin(1.0e-3));
    }

    // A still stereo object: its middle and its width.
    const auto stereo = placementOf(song, objectsFor(pannedSong(100.0f, 40.0f), { { 0, 2 } }, 0.0, 8.0)[0], 0.0);
    CHECK(stereo.angle == Approx(100.0));
    CHECK(stereo.width == Approx(40.0));
    CHECK(stereo.angles.empty());

    // Across the back, the shorter way.
    const auto back = placementOf(song, objectsFor(pannedSong(180.0f, 40.0f), { { 0, 2 } }, 0.0, 8.0)[0], 0.0);
    CHECK(std::abs(back.angle) == Approx(180.0));
    CHECK(back.width == Approx(40.0));
}
