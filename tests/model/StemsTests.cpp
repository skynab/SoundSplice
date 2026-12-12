#include <catch2/catch_test_macros.hpp>

#include <model/Stems.h>

#include <cmath>
#include <limits>
#include <set>

using namespace soundsplice::model;

namespace
{
    const std::vector<std::string> kNames { "Drums", "Bass", "Other", "Vocals" };

    stems::FileStems stemsOf(const std::string& source)
    {
        return { source, { source + ".drums", source + ".bass", source + ".other", source + ".vocals" } };
    }

    /** A song track with two clips of one file - one trimmed, faded and
        louder, with takes and words - and one of another, then a second track. */
    Song song(int& trackId)
    {
        Song s;
        auto& track       = addTrack(s, TrackType::Audio, "Song");
        trackId           = track.id;
        track.colour      = 0xff336699;
        track.gainDb      = -6.0f;
        track.pan         = 0.5f;
        track.outputBusId = 0;

        Clip first;
        first.audioFile           = "song.wav";
        first.startBeats          = 4.0;
        first.lengthBeats         = 8.0;
        first.sourceOffsetSeconds = 1.5;
        first.gainDb              = 3.0f;
        first.fades.inSeconds     = 0.25;
        first.takes               = { { "song.wav", 0.0, "Take 1" }, { "other take.wav", 0.0, "Take 2" } };
        first.transcript          = { { "la", 0.0, 0.5 } };
        addClip(s, trackId, first);

        Clip second;
        second.audioFile  = "song.wav";
        second.startBeats = 16.0;
        addClip(s, trackId, second);

        Clip third;
        third.audioFile  = "loop.wav";
        third.startBeats = 32.0;
        addClip(s, trackId, third);

        addTrack(s, TrackType::Audio, "After");
        return s;
    }
}

TEST_CASE("Each stem gets a track under the original, which is muted", "[model][stems]")
{
    int  trackId = 0;
    auto s       = song(trackId);
    const auto before = s;

    const auto ids = stems::addStemTracks(s, trackId, kNames, { stemsOf("song.wav") });
    REQUIRE(ids.size() == 4);
    REQUIRE(s.tracks.size() == 6);
    REQUIRE(s.tracks[0].muted);
    REQUIRE(s.tracks[5].name == "After");

    std::set<int> seen;
    for (const auto& t : before.tracks)
    {
        seen.insert(t.id);
        for (const auto& c : t.clips)
            seen.insert(c.id);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        const auto& stem = s.tracks[k + 1];
        REQUIRE(stem.id == ids[k]);
        REQUIRE(stem.name == "Song " + kNames[k]);
        REQUIRE(stem.colour == 0xff336699u);
        REQUIRE(stem.gainDb == 0.0f); // a fresh track's fader
        REQUIRE(stem.pan == 0.0f);
        REQUIRE_FALSE(stem.muted);
        REQUIRE(seen.insert(stem.id).second);

        // The clips of the separated file, each where it was, as it was,
        // playing the stem; the other file's clip isn't copied.
        REQUIRE(stem.clips.size() == 2);
        const auto& original = before.tracks[0].clips[0];
        const auto& copy     = stem.clips[0];
        REQUIRE(seen.insert(copy.id).second);
        REQUIRE(seen.insert(stem.clips[1].id).second);
        REQUIRE(copy.audioFile == stemsOf("song.wav").stems[k]);
        REQUIRE(copy.startBeats == original.startBeats);
        REQUIRE(copy.lengthBeats == original.lengthBeats);
        REQUIRE(copy.sourceOffsetSeconds == original.sourceOffsetSeconds);
        REQUIRE(copy.gainDb == original.gainDb);
        REQUIRE(copy.fades == original.fades);
        REQUIRE(copy.takes.empty());
        REQUIRE(copy.transcript.empty());
        REQUIRE(stem.clips[1].startBeats == 16.0);
    }
    REQUIRE(s.nextId > before.nextId);

    // The original is untouched but for being muted.
    auto unmuted         = s.tracks[0];
    unmuted.muted        = false;
    REQUIRE(unmuted == before.tracks[0]);
}

TEST_CASE("Stems stay out of a folder track's own tracks, and in the folder of a track in one", "[model][stems]")
{
    // Folder, with Song and Bass in it, then After.
    int  trackId = 0;
    auto s       = song(trackId);
    const Track folder   = addTrack(s, TrackType::Audio, "Folder");
    const int   folderId = folder.id;
    s.tracks.insert(s.tracks.begin(), folder);
    s.tracks.pop_back();
    s.tracks[1].folderParentId = folderId; // Song
    s.tracks.insert(s.tracks.begin() + 2, Track {});
    s.tracks[2].id             = allocateId(s);
    s.tracks[2].name           = "Bass";
    s.tracks[2].folderParentId = folderId;
    REQUIRE(folderedit::childIndices(s, 0) == std::vector<int> { 1, 2 });

    // A track in the folder: its stems are in it too, straight after it,
    // and the folder keeps the tracks it had.
    auto inFolder = s;
    REQUIRE(stems::addStemTracks(inFolder, trackId, kNames, { stemsOf("song.wav") }).size() == 4);
    REQUIRE(inFolder.tracks[2].name == "Song Drums");
    REQUIRE(folderedit::childIndices(inFolder, 0) == std::vector<int> { 1, 2, 3, 4, 5, 6 });

    // The folder track itself: its stems go after its tracks, at the top level.
    Clip clip;
    clip.audioFile = "folder.wav";
    addClip(s, folderId, clip);
    REQUIRE(stems::addStemTracks(s, folderId, kNames, { stemsOf("folder.wav") }).size() == 4);
    REQUIRE(s.tracks[3].name == "Folder Drums");
    REQUIRE(s.tracks[3].folderParentId == 0);
    REQUIRE(folderedit::childIndices(s, 0) == std::vector<int> { 1, 2 });
    REQUIRE(s.tracks[0].muted);
    REQUIRE_FALSE(s.tracks[1].muted); // muting a folder here is the folder's alone
}

TEST_CASE("Only the stretches the clips play are separated, with room either side", "[model][stems]")
{
    // 120 bpm: half a second a beat. An hour-long file and a short one.
    Song s;
    s.bpm         = 120.0;
    const int id  = addTrack(s, TrackType::Audio, "Long").id;
    const auto seconds = [](const std::string& file) { return file == "hour.wav" ? 3600.0 : file == "short.wav" ? 5.0 : 0.0; };
    const auto clipOf  = [](const std::string& file, double offset, double lengthSeconds)
    {
        Clip c;
        c.audioFile           = file;
        c.sourceOffsetSeconds = offset;
        c.lengthBeats         = lengthSeconds * 2.0;
        return c;
    };

    addClip(s, id, clipOf("hour.wav", 600.0, 60.0));  // ten minutes in
    addClip(s, id, clipOf("hour.wav", 665.0, 10.0));  // close after it: joined
    addClip(s, id, clipOf("hour.wav", 3000.0, 30.0)); // far on: a range of its own
    addClip(s, id, clipOf("short.wav", 1.0, 3.5));    // runs out at the end of the file
    addClip(s, id, clipOf("gone.wav", 0.0, 3.0));     // can't be read: left out

    using stems::Range;
    REQUIRE(stems::separationRanges(s, id, seconds) == std::vector<Range> {
        { "hour.wav", 598.0, 677.0 },
        { "hour.wav", 2998.0, 3032.0 },
        { "short.wav", 0.0, 5.0 },
    });

    // A warped clip's file is separated whole.
    s.tracks[0].clips[2].warp = true;
    REQUIRE(stems::separationRanges(s, id, seconds).front() == Range { "hour.wav", 0.0, 3600.0 });
    REQUIRE(stems::separationRanges(s, id + 999, seconds).empty());
}

TEST_CASE("A clip is moved onto stems that start part way into its file", "[model][stems]")
{
    int  trackId = 0;
    auto s       = song(trackId);
    auto& first  = s.tracks[0].clips[0]; // 1.5 s into song.wav
    first.envelope.addPoint(0.5, 0.25f);
    first.envelope.addPoint(2.0, 1.0f);
    first.envelope.addPoint(3.0, 0.5f);
    first.spectralEdits.push_back({ 0.2, 0.8, 100.0, 200.0, -12.0f }); // before the range: dropped
    first.spectralEdits.push_back({ 2.5, 3.5, 100.0, 200.0, -12.0f });
    const auto before = first;

    // Stems of song.wav from 1 s to 30 s, and of loop.wav whole.
    auto ranged       = stemsOf("song.wav");
    ranged.startSeconds = 1.0;
    ranged.endSeconds   = 30.0;
    REQUIRE(stems::addStemTracks(s, trackId, kNames, { ranged, stemsOf("loop.wav") }, false).size() == 4);
    REQUIRE_FALSE(s.tracks[0].muted); // asked not to

    const auto& copy = s.tracks[1].clips[0];
    REQUIRE(copy.sourceOffsetSeconds == 0.5);
    // The curve from the stems' start on, and the level it had there.
    REQUIRE(copy.envelope.points().size() == 3);
    REQUIRE(copy.envelope.points()[0].seconds == 0.0);
    for (const double at : { 0.0, 0.25, 1.0, 1.5, 2.0 })
        REQUIRE(std::abs(copy.envelope.gainAt(at) - before.envelope.gainAt(at + 1.0)) < 1e-6f);
    REQUIRE(copy.spectralEdits.size() == 1);
    REQUIRE(copy.spectralEdits[0].startSeconds == 1.5);
    REQUIRE(copy.spectralEdits[0].endSeconds == 2.5);

    // The clip of song.wav from its start is before the range, so isn't
    // copied; loop.wav's is, from the whole file's stems.
    REQUIRE(s.tracks[1].clips.size() == 2);
    REQUIRE(s.tracks[1].clips[1].audioFile == "loop.wav.drums");
    REQUIRE(s.tracks[1].clips[1].sourceOffsetSeconds == 0.0);
}

TEST_CASE("Nothing to separate changes nothing", "[model][stems]")
{
    int  trackId = 0;
    auto s       = song(trackId);
    const auto before = s;
    REQUIRE(stems::addStemTracks(s, trackId + 999, kNames, { stemsOf("song.wav") }).empty()); // no such track
    REQUIRE(stems::addStemTracks(s, trackId, kNames, { stemsOf("elsewhere.wav") }).empty());  // none of its files
    REQUIRE(stems::addStemTracks(s, trackId, {}, { stemsOf("song.wav") }).empty());
    REQUIRE(s == before);
}

TEST_CASE("A file open in the Waveform editor gets a file per stem, opened there", "[model][stems]")
{
    Song s;
    s.bpm = 120.0;
    addTrack(s, TrackType::Audio, "Song");
    auto& open          = addTrack(s, TrackType::Audio, "Interview");
    const int openId    = open.id;
    open.waveformOnly   = true;
    open.waveformSource = "interview.wav";
    Clip clip;
    clip.audioFile = "interview.wav";
    addClip(s, openId, clip);
    const auto before = s;

    stems::FileStems files { "interview.wav", { "a.wav", "b.wav", "c.wav", "d.wav" }, 0.0, 3.0 };
    const auto added = stems::addStemFiles(s, openId, kNames, files);
    REQUIRE(added.size() == 4);
    REQUIRE(s.tracks.size() == before.tracks.size() + 4);
    for (size_t k = 0; k < 4; ++k)
    {
        const auto& track = s.tracks[before.tracks.size() + k];
        CHECK(track.id == added[k]);
        CHECK(track.name == "Interview " + kNames[k]);
        CHECK(track.waveformOnly);
        CHECK(track.waveformSource == files.stems[k]);
        REQUIRE(track.clips.size() == 1);
        CHECK(track.clips[0].audioFile == files.stems[k]);
        CHECK(track.clips[0].startBeats == 0.0);
        CHECK(std::abs(track.clips[0].lengthBeats - 6.0) < 1e-9); // three seconds at 120
    }
    CHECK(s.tracks[1] == before.tracks[1]); // the open file is as it was

    // Not for a Multitrack track, a missing one, or a mismatch.
    auto other = before;
    CHECK(stems::addStemFiles(other, other.tracks[0].id, kNames, files).empty());
    CHECK(stems::addStemFiles(other, openId + 999, kNames, files).empty());
    CHECK(stems::addStemFiles(other, openId, { "Vocals" }, files).empty());
    files.endSeconds = std::numeric_limits<double>::infinity();
    CHECK(stems::addStemFiles(other, openId, kNames, files).empty());
    CHECK(other == before);
}
