#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "engine/WarpCurve.h"

using Catch::Approx;
using namespace soundsplice::engine;

namespace
{
    /** Seconds at @p beat under @p map, as the song plays it. */
    double secondsAt(const std::vector<TempoChange>& map, double beat)
    {
        TempoMap tempo;
        tempo.setSampleRate(1.0);
        tempo.setTempoChanges(map);
        return tempo.sampleOffsetForPpq(beat);
    }
}

TEST_CASE("A warped file plays each of its beats on the song's beat, through every tempo it spans", "[engine][warp]")
{
    // A 120 bpm file at beat 2 of a song that drops from 120 to 60 at beat 4
    // and ramps back up to 90 by beat 8.
    const std::vector<TempoChange> map { { 0.0, 120.0, false }, { 4.0, 60.0, false }, { 8.0, 90.0, true } };
    const WarpCurve curve(map, 120.0, 2.0);
    REQUIRE(curve.warped());

    // The file's beat b plays at the song's beat 2 + b: its stretched time is
    // the song's seconds since beat 2.
    for (double b = 0.0; b <= 10.0; b += 0.25)
    {
        INFO(b);
        const double file = b * 0.5;
        REQUIRE(curve.stretchedSeconds(file) == Approx(secondsAt(map, 2.0 + b) - secondsAt(map, 2.0)).margin(1.0e-9));
        REQUIRE(curve.fileSeconds(curve.stretchedSeconds(file)) == Approx(file).margin(1.0e-9));
    }

    // At 120 it plays as written. Up the ramp from 60 to 90 each of its beats
    // lasts 60 over the tempo there, summed: 8 ln(67.5 / 60) seconds for the
    // song's beat 5, 8 ln(75 / 67.5) for its 6.
    REQUIRE(curve.stretchedSeconds(1.0) == Approx(1.0));
    REQUIRE(curve.stretchedSeconds(1.5) - curve.stretchedSeconds(1.0) == Approx(8.0 * std::log(67.5 / 60.0)));
    REQUIRE(curve.stretchedSeconds(2.0) - curve.stretchedSeconds(1.5) == Approx(8.0 * std::log(75.0 / 67.5)));
}

TEST_CASE("A warped clip's curve is anchored where its offset puts its file's start", "[engine][warp]")
{
    const std::vector<TempoChange> map { { 0.0, 120.0, false }, { 4.0, 60.0, false } };

    // A clip at beat 6 (4 s in) whose offset is 3 s of stretched time: its
    // file starts 3 s of the song before it, at 1 s, beat 2 - so the clip
    // starts four of the file's beats in.
    const auto byOffset = WarpCurve::forOffset(map, 120.0, 6.0, 3.0);
    REQUIRE(byOffset.anchorBeat() == Approx(2.0));
    REQUIRE(byOffset.fileSeconds(3.0) == Approx(2.0));
    REQUIRE(byOffset.stretchedSeconds(2.0) == Approx(3.0));

    // The same clip found from where in its file it starts.
    const auto byFile = WarpCurve::forFileAt(map, 120.0, 6.0, 2.0);
    REQUIRE(byFile.anchorBeat() == Approx(2.0));
    REQUIRE(byFile.stretchedSeconds(2.0) == Approx(3.0));

    // Not warped, the stretched time is the file's own.
    const WarpCurve plain;
    REQUIRE_FALSE(plain.warped());
    REQUIRE(plain.stretchedSeconds(2.5) == 2.5);
    REQUIRE(plain.fileSeconds(2.5) == 2.5);
    REQUIRE(plain.profile(10.0).empty());
}

TEST_CASE("A warped file's profile is the tempo under it, and nothing else", "[engine][warp]")
{
    const std::vector<TempoChange> map { { 0.0, 120.0, false }, { 8.0, 60.0, false }, { 16.0, 90.0, false } };
    auto                           rampUp = map;
    rampUp[2].ramp                        = true; // from 60 at beat 8 up to 90 at beat 16

    SECTION("one tempo under the whole file is one entry")
    {
        const WarpCurve curve(map, 100.0, 1.0);
        const auto      profile = curve.profile(3.0); // 5 of the song's beats: to beat 6
        REQUIRE(profile.size() == 1);
        REQUIRE(profile[0] == TempoChange { 0.0, 120.0, false });
    }

    SECTION("a change under it, in beats from its start")
    {
        const WarpCurve curve(map, 120.0, 6.0);
        const auto      profile = curve.profile(2.0); // to beat 10
        REQUIRE(profile.size() == 2);
        REQUIRE(profile[0] == TempoChange { 0.0, 120.0, false });
        REQUIRE(profile[1].beat == Approx(2.0));
        REQUIRE(profile[1].bpm == 60.0);
    }

    SECTION("a ramp the file ends partway along still shapes it")
    {
        const WarpCurve curve(rampUp, 120.0, 10.0);
        const auto      profile = curve.profile(1.0); // beats 10 to 12, partway up the ramp
        REQUIRE(profile.size() == 2);
        REQUIRE(profile[0].bpm == Approx(67.5)); // a quarter of the way up
        REQUIRE_FALSE(profile[0].ramp);
        REQUIRE(profile[1].beat == Approx(6.0));
        REQUIRE(profile[1].bpm == 90.0);
        REQUIRE(profile[1].ramp);
    }

    SECTION("the same tempo under it elsewhere is the same profile, so the stretch is shared")
    {
        const WarpCurve early(map, 120.0, 6.0), late(map, 120.0, 6.0 + 1.0e-12);
        REQUIRE(warpcurve::sameProfile(early.profile(2.0), late.profile(2.0)));

        // A tempo edit past the file's end doesn't touch it.
        auto edited   = map;
        edited[2].bpm = 140.0;
        REQUIRE(warpcurve::sameProfile(WarpCurve(edited, 120.0, 6.0).profile(2.0), early.profile(2.0)));
        REQUIRE_FALSE(warpcurve::sameProfile(WarpCurve(map, 120.0, 7.0).profile(2.0), early.profile(2.0)));
    }

    SECTION("a file starting before the song does has the first tempo there")
    {
        const std::vector<TempoChange> ramped { { 0.0, 120.0, false }, { 4.0, 60.0, true } };
        const WarpCurve                curve(ramped, 120.0, -2.0);
        const auto                     profile = curve.profile(3.0); // beats -2 to 4
        REQUIRE(profile.size() == 3);
        REQUIRE(profile[0] == TempoChange { 0.0, 120.0, false });
        REQUIRE(profile[1] == TempoChange { 2.0, 120.0, false }); // where the ramp begins
        REQUIRE(profile[2] == TempoChange { 6.0, 60.0, true });

        const warpcurve::ProfileClock clock(profile, 120.0);
        for (double file : { 0.0, 0.5, 1.0, 2.0, 3.0 })
            REQUIRE(clock.stretchedSeconds(file) == Approx(curve.stretchedSeconds(file)).margin(1.0e-9));
    }
}

TEST_CASE("A warped file holds each tempo within two octaves of its own", "[engine][warp]")
{
    // As warpStretchFactor clamps a stretch: 400 bpm in a 20 bpm song plays
    // four times as long as its file, not twenty.
    const WarpCurve curve({ { 0.0, 20.0, false } }, 400.0, 0.0);
    REQUIRE(curve.stretchedSeconds(1.0) == Approx(4.0));
    REQUIRE(curve.profile(1.0).front().bpm == Approx(100.0));
}
