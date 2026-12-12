#include <catch2/catch_test_macros.hpp>

#include <model/Stems.h>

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
