#pragma once

#include <algorithm>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include "model/Folders.h"
#include "model/Song.h"
#include "model/TempoChanges.h"

namespace soundsplice::model
{
/**
    Stem separation's result in the song: a track per stem under the track
    that was separated, each with a copy of every one of its clips playing
    that stem instead, and the original muted (unless asked not to), so the
    song sounds as it did until a stem is changed. Edit > Separate Stems
    makes the stem files (engine/StemSeparator.h); this is where they go.

    Only what the clips play is separated, with a margin either side to
    trim into: a two-minute clip of an hour-long recording is two minutes'
    work, not an hour's (separationRanges). A stem file then starts where
    its range does, so each copied clip is moved back onto it by that much -
    its offset, and the volume curve and spectral edits kept in seconds into
    the file - and plays the same audio. Everything else that places and
    shapes it is kept: start, length, gain, fades, its own effects and warp.
    A warped clip's file is separated whole, its times being in the
    stretched time. Takes and the transcript aren't copied: a stem has one
    take, and the words stay with the original.

    The new tracks start at unity, centred and without effects, as fresh
    tracks do, but go where the original went (its output, its folder) in
    its colour. Under a folder track they go after the folder's tracks, so
    they don't end up in it.
*/
namespace stems
{
    /** A stretch of one file to separate, in seconds into it. */
    struct Range
    {
        std::string source;
        double      startSeconds = 0.0;
        double      endSeconds   = 0.0;

        bool operator==(const Range&) const = default;
    };

    /** One separated range's stems, in the order of the stems' names, each a
        file that starts @c startSeconds into @c source. */
    struct FileStems
    {
        std::string              source;
        std::vector<std::string> stems;
        double                   startSeconds = 0.0;
        double                   endSeconds   = std::numeric_limits<double>::infinity();
    };

    /** The stretches of its files track @p trackId's clips play, each
        @p marginSeconds wider either side (within the file), and stretches
        less than @p joinSeconds apart joined into one. @p fileSeconds says how
        long a file is (0 for one that can't be read, which is left out). */
    inline std::vector<Range> separationRanges(const Song& song, int trackId,
                                               const std::function<double(const std::string&)>& fileSeconds,
                                               double marginSeconds = 2.0, double joinSeconds = 10.0)
    {
        const Track* track = findTrack(song, trackId);
        if (track == nullptr)
            return {};

        const auto        clock = clockFor(song);
        std::vector<Range> spans;
        std::vector<std::string> whole; // files a warped clip plays
        for (const auto& clip : track->clips)
            if (clip.warp && ! clip.audioFile.empty())
                whole.push_back(clip.audioFile);

        for (const auto& clip : track->clips)
        {
            if (clip.audioFile.empty())
                continue;
            const double length = fileSeconds(clip.audioFile);
            if (length <= 0.0)
                continue;
            Range span { clip.audioFile, 0.0, length };
            if (std::find(whole.begin(), whole.end(), clip.audioFile) == whole.end())
            {
                const double played = clock.secondsBetween(clip.startBeats, clip.startBeats + clip.lengthBeats);
                span.startSeconds   = std::clamp(clip.sourceOffsetSeconds - marginSeconds, 0.0, length);
                span.endSeconds     = std::clamp(clip.sourceOffsetSeconds + played + marginSeconds, span.startSeconds, length);
            }
            if (span.endSeconds > span.startSeconds)
                spans.push_back(span);
        }

        std::sort(spans.begin(), spans.end(), [](const Range& a, const Range& b)
        {
            return a.source != b.source ? a.source < b.source : a.startSeconds < b.startSeconds;
        });
        std::vector<Range> ranges;
        for (const auto& span : spans)
        {
            if (! ranges.empty() && ranges.back().source == span.source
                && span.startSeconds <= ranges.back().endSeconds + joinSeconds)
                ranges.back().endSeconds = std::max(ranges.back().endSeconds, span.endSeconds);
            else
                ranges.push_back(span);
        }
        return ranges;
    }

    /** @p clip moved onto a file that starts @p seconds into the one it
        plays: its offset, and what it keeps in seconds into the file (its
        volume curve and spectral edits), moved back by as much. A volume
        curve keeps, at the new file's start, the level it had there. */
    inline Clip rebased(const Clip& clip, double seconds)
    {
        Clip out = clip;
        if (seconds <= 0.0)
            return out;
        out.sourceOffsetSeconds = std::max(0.0, clip.sourceOffsetSeconds - seconds);

        out.envelope.clear();
        if (! clip.envelope.isEmpty())
        {
            bool before = false;
            for (const auto& point : clip.envelope.points())
                before = before || point.seconds < seconds;
            if (before)
                out.envelope.addPoint(0.0, clip.envelope.gainAt(seconds));
            for (const auto& point : clip.envelope.points())
                if (point.seconds >= seconds)
                    out.envelope.addPoint(point.seconds - seconds, point.gain);
        }

        out.spectralEdits.clear();
        for (auto region : clip.spectralEdits)
        {
            if (region.endSeconds <= seconds)
                continue;
            region.startSeconds = std::max(0.0, region.startSeconds - seconds);
            region.endSeconds -= seconds;
            out.spectralEdits.push_back(region);
        }
        return out;
    }

    /** Adds a track per stem named in @p names under track @p trackId and,
        with @p muteOriginal, mutes it. A clip is copied onto the stems of the
        range of its file its offset is in; clips of files not separated
        aren't. Returns the new tracks' ids, or none if there's no such track
        or nothing to copy. */
    inline std::vector<int> addStemTracks(Song& song, int trackId, const std::vector<std::string>& names,
                                          const std::vector<FileStems>& files, bool muteOriginal = true)
    {
        int index = -1;
        for (int i = 0; i < (int) song.tracks.size(); ++i)
            if (song.tracks[(size_t) i].id == trackId)
                index = i;
        if (index < 0 || names.empty())
            return {};

        const Track original = song.tracks[(size_t) index];
        const auto  rangeFor = [&files](const Clip& clip) -> const FileStems*
        {
            constexpr double slack = 1.0e-6;
            for (const auto& file : files)
                if (file.source == clip.audioFile && clip.sourceOffsetSeconds >= file.startSeconds - slack
                    && clip.sourceOffsetSeconds < file.endSeconds)
                    return &file;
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
                if (const auto* file = rangeFor(clip); file != nullptr && s < file->stems.size())
                {
                    Clip copy       = rebased(clip, file->startSeconds);
                    copy.audioFile  = file->stems[s];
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
        if (muteOriginal)
            song.tracks[(size_t) index].muted = true;
        return ids;
    }

    /** For a file open in the Waveform editor (@p trackId, a waveformOnly
        track): each of @p files' stems opened there as a file of its own,
        a waveformOnly track named for the stem that plays all of it, after
        the other open files. The open file is left as it was. Returns the
        new tracks' ids, or none if there's no such file or nothing to open. */
    inline std::vector<int> addStemFiles(Song& song, int trackId, const std::vector<std::string>& names, const FileStems& files)
    {
        const auto at = std::find_if(song.tracks.begin(), song.tracks.end(), [trackId](const Track& t) { return t.id == trackId; });
        const double seconds = files.endSeconds - files.startSeconds;
        if (at == song.tracks.end() || ! at->waveformOnly || names.empty() || files.stems.size() != names.size()
            || ! (seconds > 0.0) || seconds == std::numeric_limits<double>::infinity())
            return {};

        const std::string base  = at->name; // before adding tracks moves it
        const double      beats = clockFor(song).beatsAfter(0.0, seconds);
        std::vector<int>  ids;
        for (std::size_t s = 0; s < names.size(); ++s)
        {
            addTrack(song, TrackType::Audio, base + " " + names[s]);
            auto& track          = song.tracks.back();
            track.waveformOnly   = true;
            track.waveformSource = files.stems[s];

            Clip clip;
            clip.id          = allocateId(song);
            clip.lengthBeats = beats;
            clip.audioFile   = files.stems[s];
            track.clips.push_back(clip);
            ids.push_back(track.id);
        }
        return ids;
    }
}

} // namespace soundsplice::model
