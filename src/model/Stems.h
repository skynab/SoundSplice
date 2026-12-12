#pragma once

#include <string>
#include <vector>

#include "model/Folders.h"
#include "model/Song.h"

namespace soundsplice::model
{
/**
    Stem separation's result in the song: a track per stem under the track
    that was separated, each with a copy of every one of its clips playing
    that stem instead, and the original muted, so the song sounds as it did
    until a stem is changed. Edit > Separate Stems makes the stem files
    (engine/StemSeparator.h); this is where they go.

    A stem file is the same length and rate as the file it came from, so a
    copied clip keeps everything that places and shapes it - its start,
    trim, gain, fades, volume curve, spectral edits, its own effects and its
    warp - and plays the same stretch of the stem. Takes and the transcript
    aren't copied: a stem has one take, and its words stay with the original.

    The new tracks start at unity, centred and without effects, as fresh
    tracks do, but go where the original went (its output, its folder) in
    its colour. Under a folder track they go after the folder's tracks, so
    they don't end up in it.
*/
namespace stems
{
    /** One separated file's stems, in the order of the stems' names. */
    struct FileStems
    {
        std::string              source;
        std::vector<std::string> stems;
    };

    /** Adds a track per stem named in @p names under track @p trackId, and
        mutes it. Clips of files not in @p files aren't copied. Returns the
        new tracks' ids, or none if there's no such track or nothing to copy. */
    inline std::vector<int> addStemTracks(Song& song, int trackId, const std::vector<std::string>& names,
                                          const std::vector<FileStems>& files)
    {
        int index = -1;
        for (int i = 0; i < (int) song.tracks.size(); ++i)
            if (song.tracks[(size_t) i].id == trackId)
                index = i;
        if (index < 0 || names.empty())
            return {};

        const Track original = song.tracks[(size_t) index];
        const auto  stemFile = [&files](const std::string& source, std::size_t stem) -> const std::string*
        {
            for (const auto& file : files)
                if (file.source == source && stem < file.stems.size())
                    return &file.stems[stem];
            return nullptr;
        };

        std::vector<Track> added;
        for (std::size_t s = 0; s < names.size(); ++s)
        {
            Track track;
            track.type           = TrackType::Audio;
            track.name           = original.name + " " + names[s];
            track.colour         = original.colour;
            track.outputBusId    = original.outputBusId;
            track.folderParentId = original.folderParentId;
            for (const auto& clip : original.clips)
                if (const auto* file = stemFile(clip.audioFile, s))
                {
                    Clip copy       = clip;
                    copy.audioFile  = *file;
                    copy.takes.clear();
                    copy.activeTake = 0;
                    copy.transcript.clear();
                    track.clips.push_back(std::move(copy));
                }
            if (track.clips.empty())
                return {};
            added.push_back(std::move(track));
        }

        std::vector<int> ids;
        for (auto& track : added)
        {
            track.id = allocateId(song);
            for (auto& clip : track.clips)
                clip.id = allocateId(song);
            ids.push_back(track.id);
        }

        // Past a folder's own tracks, at the top level beside it.
        const auto children = folderedit::childIndices(song, index);
        const int  after    = children.empty() ? index : children.back();
        song.tracks.insert(song.tracks.begin() + after + 1, added.begin(), added.end());
        song.tracks[(size_t) index].muted = true;
        return ids;
    }
}

} // namespace soundsplice::model
