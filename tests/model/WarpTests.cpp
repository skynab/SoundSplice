#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <model/RazorEdits.h>
#include <model/Serialization.h>
#include <model/TimeSelection.h>
#include <model/Warp.h>

using Catch::Approx;
using namespace soundsplice::model;

namespace
{
    /** A 120 bpm song with a two-second loop at beat 4, played at 100 bpm. */
    Song loopSong(int& trackId, int& clipId)
    {
        Song song;
        song.bpm = 120.0;
        trackId  = addTrack(song, TrackType::Audio, "loop").id;
        Clip clip;
        clip.startBeats          = 4.0;
        clip.lengthBeats         = 4.0; // two seconds at 120
        clip.sourceOffsetSeconds = 0.5;
        clip.envelope.addPoint(1.0, 0.5f);
        clipId = addClip(song, trackId, clip)->id;
        return song;
    }

    /** A 120 bpm song that drops to 60 at beat 4, with an eight-beat loop
        at beat 0, played at 120 and warped: its file's beat b plays on the
        song's beat b. A volume point sits on the file's beat 5 (2.5 s in). */
    Song spanningSong(int& trackId, int& clipId)
    {
        Song song;
        song.bpm          = 120.0;
        song.tempoChanges = { { 4.0, 60.0, false } };
        trackId           = addTrack(song, TrackType::Audio, "loop").id;
        Clip clip;
        clip.audioFile   = "loop.wav";
        clip.startBeats  = 0.0;
        clip.lengthBeats = 8.0;
        clip.sourceBpm   = 120.0;
        clip.warp        = true;
        clip.envelope.addPoint(clockFor(song).secondsAt(5.0), 0.5f);
        clipId = addClip(song, trackId, clip)->id;
        return song;
    }

    /** Where in its file @p clip plays at the song's beat @p beat. */
    double fileAtBeat(const Song& song, const Clip& clip, double beat)
    {
        const auto clock = clockFor(song);
        return warpedit::curveFor(song, clip)
            .fileSeconds(clip.sourceOffsetSeconds + clock.secondsBetween(clip.startBeats, beat));
    }

    /** Where in its file @p clip's volume point plays. */
    double pointInFile(const Song& song, const Clip& clip)
    {
        return warpedit::curveFor(song, clip).fileSeconds(clip.envelope.points().front().seconds);
    }

    const Clip* clipStartingAt(const Song& song, double beat)
    {
        for (const auto& clip : song.tracks[0].clips)
            if (std::abs(clip.startBeats - beat) < 1.0e-9)
                return &clip;
        return nullptr;
    }
}

TEST_CASE("Warping a clip stretches it to the song's tempo, its audio the same stretch of file", "[model][warp]")
{
    int  trackId = 0, clipId = 0;
    auto song    = loopSong(trackId, clipId);

    REQUIRE_FALSE(warpedit::setWarp(song, trackId, clipId, true)); // no tempo to warp from yet
    REQUIRE(warpedit::setSourceTempo(song, trackId, clipId, 100.0));
    REQUIRE(warpedit::setWarp(song, trackId, clipId, true));

    // At 120 a 100 bpm loop plays 100/120 as long: its offset, curve and
    // window all shrink by that.
    const auto& clip = song.tracks[0].clips[0];
    REQUIRE(warpedit::factorFor(song, clip) == Approx(100.0 / 120.0));
    REQUIRE(clip.sourceOffsetSeconds == Approx(0.5 * 100.0 / 120.0));
    REQUIRE(clip.envelope.points()[0].seconds == Approx(100.0 / 120.0));
    REQUIRE(clip.lengthBeats == Approx(4.0 * 100.0 / 120.0));

    // Unwarping puts it back.
    REQUIRE(warpedit::setWarp(song, trackId, clipId, false));
    REQUIRE(song.tracks[0].clips[0].sourceOffsetSeconds == Approx(0.5));
    REQUIRE(song.tracks[0].clips[0].lengthBeats == Approx(4.0));
}

TEST_CASE("A warped clip stays on its beats when the tempo changes, restretched", "[model][warp]")
{
    int  trackId = 0, clipId = 0;
    auto song    = loopSong(trackId, clipId);
    warpedit::setSourceTempo(song, trackId, clipId, 100.0);
    warpedit::setWarp(song, trackId, clipId, true);
    const double beats  = song.tracks[0].clips[0].lengthBeats;
    const double offset = song.tracks[0].clips[0].sourceOffsetSeconds;

    // Down to 60: the loop now plays 100/60 as long as its file.
    tempoedit::setTempo(song, 0.0, 60.0);
    const auto& clip = song.tracks[0].clips[0];
    REQUIRE(clip.startBeats == 4.0);
    REQUIRE(clip.lengthBeats == Approx(beats));
    REQUIRE(warpedit::factorFor(song, clip) == Approx(100.0 / 60.0));
    REQUIRE(clip.sourceOffsetSeconds == Approx(offset * 120.0 / 60.0));
}

TEST_CASE("Warp round-trips", "[model][warp][io]")
{
    int  trackId = 0, clipId = 0;
    auto song    = loopSong(trackId, clipId);
    warpedit::setSourceTempo(song, trackId, clipId, 97.5);
    warpedit::setWarp(song, trackId, clipId, true);

    Song restored;
    REQUIRE(deserialize(serialize(song), restored));
    REQUIRE(restored == song);
    REQUIRE(restored.tracks[0].clips[0].warp);
    REQUIRE(restored.tracks[0].clips[0].sourceBpm == 97.5);
}

TEST_CASE("A warped clip follows every tempo it spans, not only the first", "[model][warp][tempo]")
{
    int  trackId = 0, clipId = 0;
    auto song    = spanningSong(trackId, clipId);

    // Each of the file's beats on the song's, through the drop to 60: it
    // used to play the whole loop at 120, the tempo where it starts.
    for (double beat = 0.0; beat <= 8.0; beat += 0.5)
    {
        INFO(beat);
        REQUIRE(fileAtBeat(song, song.tracks[0].clips[0], beat) == Approx(beat * 0.5).margin(1.0e-9));
    }

    // And through a ramp down to it.
    REQUIRE(tempoedit::toggleRamp(song, 4.0));
    const auto& clip = song.tracks[0].clips[0];
    REQUIRE(clip.startBeats == 0.0);
    REQUIRE(clip.lengthBeats == Approx(8.0));
    for (double beat = 0.0; beat <= 8.0; beat += 0.5)
    {
        INFO(beat);
        REQUIRE(fileAtBeat(song, clip, beat) == Approx(beat * 0.5).margin(1.0e-9));
    }
    REQUIRE(pointInFile(song, clip) == Approx(2.5));
}

TEST_CASE("A tempo edit under a warped clip keeps it on its beats, and its curve on its audio", "[model][warp][tempo]")
{
    int  trackId = 0, clipId = 0;
    auto song    = spanningSong(trackId, clipId);

    REQUIRE(tempoedit::setTempo(song, 4.0, 90.0));
    const auto& clip = song.tracks[0].clips[0];
    REQUIRE(clip.startBeats == 0.0);
    REQUIRE(clip.lengthBeats == Approx(8.0));
    REQUIRE(fileAtBeat(song, clip, 6.0) == Approx(3.0));
    REQUIRE(pointInFile(song, clip) == Approx(2.5));
    REQUIRE(clip.envelope.points().front().seconds == Approx(2.0 + 60.0 / 90.0)); // beat 5, at 90 now

    REQUIRE(tempoedit::moveChange(song, 4.0, 6.0));
    REQUIRE(fileAtBeat(song, clip, 7.0) == Approx(3.5));
    REQUIRE(pointInFile(song, clip) == Approx(2.5));

    REQUIRE(tempoedit::removeChange(song, 6.0));
    REQUIRE(fileAtBeat(song, clip, 7.0) == Approx(3.5));
    REQUIRE(clip.envelope.points().front().seconds == Approx(2.5));
}

TEST_CASE("A piece of a warped clip after a tempo change starts on the audio there", "[model][warp][tempo]")
{
    int        trackId = 0, clipId = 0;
    const auto song    = spanningSong(trackId, clipId);
    const auto clock   = clockFor(song);
    const auto& whole  = song.tracks[0].clips[0];

    // Split at beat 6: the second piece's offset is the seconds before it,
    // and that is where the file's beat 6 is.
    const auto first  = rangeedit::pieceOf(whole, 0.0, 6.0, clock);
    const auto second = rangeedit::pieceOf(whole, 6.0, 8.0, clock);
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(fileAtBeat(song, *first, 5.0) == Approx(2.5));
    REQUIRE(fileAtBeat(song, *second, 6.0) == Approx(3.0));
    REQUIRE(fileAtBeat(song, *second, 7.5) == Approx(3.75));
}

TEST_CASE("A warped clip moved to another tempo keeps the audio it starts on", "[model][warp][tempo]")
{
    int  trackId = 0, clipId = 0;
    auto song    = spanningSong(trackId, clipId);
    auto piece   = *rangeedit::pieceOf(song.tracks[0].clips[0], 6.0, 8.0, clockFor(song));

    SECTION("dragged")
    {
        warpedit::moveClip(song, piece, 1.0);
        REQUIRE(piece.startBeats == 1.0);
        REQUIRE(fileAtBeat(song, piece, 1.0) == Approx(3.0));
        REQUIRE(fileAtBeat(song, piece, 2.0) == Approx(3.5));
    }

    SECTION("copied and pasted, the clips after it moving along")
    {
        const auto clipboard = rangeedit::copyRange(song, { 6.0, 8.0, { trackId } });
        REQUIRE(rangeedit::insertClipboard(song, { trackId }, clipboard, 1.0));

        const auto* pasted = clipStartingAt(song, 1.0);
        REQUIRE(pasted != nullptr);
        REQUIRE(fileAtBeat(song, *pasted, 1.0) == Approx(3.0));

        // The loop's own audio from beat 1 on was put after the paste, two
        // beats later: across the drop to 60 it's still on its beats.
        const auto* after = clipStartingAt(song, 3.0);
        REQUIRE(after != nullptr);
        REQUIRE(fileAtBeat(song, *after, 3.0) == Approx(0.5));
        REQUIRE(fileAtBeat(song, *after, 6.0) == Approx(2.0));
    }

    SECTION("in a razor area")
    {
        const auto areas = razoredit::addArea(song, {}, { trackId, 6.0, 8.0 });
        razoredit::moveAreas(song, areas, -5.0, 0);

        const auto* moved = clipStartingAt(song, 1.0);
        REQUIRE(moved != nullptr);
        REQUIRE(fileAtBeat(song, *moved, 1.0) == Approx(3.0));
    }
}

TEST_CASE("Warping a clip that spans a tempo change lays its file on the beats, and unwarping puts it back", "[model][warp][tempo]")
{
    // At beat 2, half a second into its file, playing it to 3.5 s: a beat
    // at 120, then 2 s at 60.
    Song song;
    song.bpm          = 120.0;
    song.tempoChanges = { { 4.0, 60.0, false } };
    const int trackId = addTrack(song, TrackType::Audio, "loop").id;
    Clip      clip;
    clip.audioFile           = "loop.wav";
    clip.startBeats          = 2.0;
    clip.lengthBeats         = 4.0;
    clip.sourceOffsetSeconds = 0.5;
    clip.sourceBpm           = 120.0;
    clip.envelope.addPoint(3.0, 0.5f);
    const int clipId = addClip(song, trackId, clip)->id;

    REQUIRE(warpedit::setWarp(song, trackId, clipId, true));
    const auto& warped = song.tracks[0].clips[0];
    REQUIRE(warped.startBeats == 2.0);
    REQUIRE(warped.lengthBeats == Approx(6.0)); // three seconds of a 120 bpm file
    REQUIRE(fileAtBeat(song, warped, 2.0) == Approx(0.5));
    REQUIRE(fileAtBeat(song, warped, 8.0) == Approx(3.5));
    REQUIRE(pointInFile(song, warped) == Approx(3.0));

    REQUIRE(warpedit::setWarp(song, trackId, clipId, false));
    const auto& plain = song.tracks[0].clips[0];
    REQUIRE(plain.sourceOffsetSeconds == Approx(0.5));
    REQUIRE(plain.lengthBeats == Approx(4.0));
    REQUIRE(plain.envelope.points().front().seconds == Approx(3.0));
}

TEST_CASE("A warped clip given another source tempo keeps its start and its beats", "[model][warp][tempo]")
{
    int  trackId = 0, clipId = 0;
    auto song    = spanningSong(trackId, clipId);

    // At 60 its file has a beat a second, each still on one of the song's.
    REQUIRE(warpedit::setSourceTempo(song, trackId, clipId, 60.0));
    const auto& clip = song.tracks[0].clips[0];
    REQUIRE(clip.lengthBeats == Approx(8.0));
    REQUIRE(fileAtBeat(song, clip, 0.0) == Approx(0.0));
    REQUIRE(fileAtBeat(song, clip, 6.0) == Approx(6.0));
    REQUIRE(pointInFile(song, clip) == Approx(2.5));
}

TEST_CASE("A warped clip's takes stay on their own audio through a tempo edit", "[model][warp][tempo]")
{
    int  trackId = 0, clipId = 0;
    auto song    = spanningSong(trackId, clipId);
    auto& clip   = song.tracks[0].clips[0];
    clip.takes   = { { "loop.wav", 0.0, "A" }, { "other.wav", 0.5, "B" } };

    // Take B starts half a second, a beat, further into its file.
    REQUIRE(tempoedit::setTempo(song, 0.0, 60.0));
    REQUIRE(clip.takes[0].shiftSeconds == Approx(0.0));
    REQUIRE(clip.takes[1].shiftSeconds == Approx(1.0)); // a beat at 60
}
