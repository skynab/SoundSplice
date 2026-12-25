#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include "model/Song.h"
#include "model/TimeSelection.h"
#include "model/Warp.h"

namespace soundsplice::model
{
/**
    Edits on the arrangement itself, rather than inside one clip in the audio
    editor: split at the playhead, join clips, and duplicate a time selection.

    Like the time selection's edits (model/TimeSelection.h), every one is
    non-destructive, working through clip windows and source offsets.
*/
namespace arrangeedit
{
    /** Splits every clip on the tracks in @p trackIds that @p beat falls
        strictly inside into two that play back to back. Returns how many
        clips were split. */
    inline int splitClipsAt(Song& song, const std::vector<int>& trackIds, double beat)
    {
        int split = 0;

        for (auto& track : song.tracks)
        {
            if (std::find(trackIds.begin(), trackIds.end(), track.id) == trackIds.end()
                || ! rangeedit::appliesTo(track))
                continue;

            std::vector<Clip> clips;
            for (const auto& clip : track.clips)
            {
                const double start = clip.startBeats;
                const double end   = clip.startBeats + clip.lengthBeats;

                if (beat <= start + rangeedit::kEpsilonBeats || beat >= end - rangeedit::kEpsilonBeats)
                {
                    clips.push_back(clip);
                    continue;
                }

                const auto clock  = clockFor(song);
                auto       first  = rangeedit::pieceOf(clip, start, beat, clock);
                auto       second = rangeedit::pieceOf(clip, beat, end, clock);
                if (! first || ! second)
                {
                    clips.push_back(clip);
                    continue;
                }

                second->id = allocateId(song);
                clips.push_back(*first);
                clips.push_back(*second);
                ++split;
            }

            track.clips = std::move(clips);
        }

        return split;
    }

    /** Whether @p next carries straight on from @p clip: it starts where
        @p clip ends, plays the same file from where @p clip leaves off, and at
        the same gain, so the two sound exactly like one clip. */
    inline bool continues(const Clip& clip, const Clip& next, const BeatClock& clock)
    {
        if (! clock.valid())
            return false;

        const double end            = clip.startBeats + clip.lengthBeats;
        const double offsetAtEnd    = clip.sourceOffsetSeconds + clock.secondsBetween(clip.startBeats, end);
        constexpr double kSeconds   = 1.0e-6;

        return clip.audioFile == next.audioFile
            && std::abs(next.startBeats - end) <= 1.0e-6
            && std::abs(next.sourceOffsetSeconds - offsetAtEnd) <= kSeconds
            && clip.gainDb == next.gainDb;
    }

    /** Joins neighbouring audio clips that carry straight on from each other
        (see continues), on the tracks in @p trackIds, where the join falls in
        [@p fromBeats, @p toBeats]: the way to undo a split without undoing
        everything since. The joined clip keeps the first's fade-in and the
        last's fade-out. Clips that don't continue each other are left alone,
        since joining them would mean writing new audio. Returns how many
        joins were made. */
    inline int joinClips(Song& song, const std::vector<int>& trackIds, double fromBeats, double toBeats)
    {
        int joined = 0;

        for (auto& track : song.tracks)
        {
            if (std::find(trackIds.begin(), trackIds.end(), track.id) == trackIds.end()
                || ! rangeedit::appliesTo(track))
                continue;

            auto clips = track.clips;
            std::stable_sort(clips.begin(), clips.end(),
                             [](const Clip& a, const Clip& b) { return a.startBeats < b.startBeats; });

            std::vector<Clip> out;
            for (const auto& clip : clips)
            {
                if (! out.empty())
                {
                    auto&        previous = out.back();
                    const double joinAt   = previous.startBeats + previous.lengthBeats;

                    if (joinAt >= fromBeats - rangeedit::kEpsilonBeats && joinAt <= toBeats + rangeedit::kEpsilonBeats
                        && continues(previous, clip, clockFor(song)))
                    {
                        previous.lengthBeats     += clip.lengthBeats;
                        previous.fades.outSeconds = clip.fades.outSeconds;
                        previous.fades.outShape   = clip.fades.outShape;
                        ++joined;
                        continue;
                    }
                }

                out.push_back(clip);
            }

            if (joined > 0)
                track.clips = std::move(out);
        }

        return joined;
    }

    /** Crossfades neighbouring audio clips on the tracks in @p trackIds
        wherever one ends and the next begins (or they already overlap) inside
        [@p fromBeats, @p toBeats]: the first is lengthened and the second
        started earlier, from the audio each has beyond its edge, so they
        overlap across the range, and each fades over the overlap. As much of
        the range as both clips have audio for is used; @p fileSeconds gives a
        file's length. Pieces of one recording that carry straight on from each
        other fade linearly, which keeps their sum level; anything else fades
        at equal power. Returns how many crossfades were made. */
    inline int crossfadeClips(Song& song, const std::vector<int>& trackIds, double fromBeats, double toBeats,
                              const std::function<double(const std::string&)>& fileSeconds)
    {
        const auto clock = clockFor(song);
        if (! clock.valid() || toBeats <= fromBeats)
            return 0;

        constexpr double kEpsilon   = rangeedit::kEpsilonBeats;
        int              made       = 0;

        for (auto& track : song.tracks)
        {
            if (std::find(trackIds.begin(), trackIds.end(), track.id) == trackIds.end()
                || track.type != TrackType::Audio)
                continue;

            // In timeline order, by index: the clips stay where they are in
            // the track's list, which is what the selection refers to them by.
            std::vector<size_t> order(track.clips.size());
            for (size_t i = 0; i < order.size(); ++i)
                order[i] = i;
            std::stable_sort(order.begin(), order.end(), [&track](size_t a, size_t b)
            {
                return track.clips[a].startBeats < track.clips[b].startBeats;
            });

            for (size_t i = 0; i + 1 < order.size(); ++i)
            {
                auto& first  = track.clips[order[i]];
                auto& second = track.clips[order[i + 1]];

                const double firstEnd = first.startBeats + first.lengthBeats;
                const double seam     = std::min(firstEnd, second.startBeats);

                // Touching or overlapping, with where they meet in the range.
                if (second.startBeats > firstEnd + kEpsilon || seam < fromBeats - kEpsilon
                    || std::max(firstEnd, second.startBeats) > toBeats + kEpsilon)
                    continue;

                const bool carriesOn = continues(first, second, clock);

                // How far each can reach: the first to the end of its audio,
                // the second back to the start of its file.
                const double firstAudioEnd  = clock.beatAfter(first.startBeats,
                                                              fileSeconds(first.audioFile) - first.sourceOffsetSeconds);
                const double secondEarliest = clock.beatAfter(second.startBeats, -second.sourceOffsetSeconds);
                const double secondEnd      = second.startBeats + second.lengthBeats;

                const double from = std::max({ fromBeats, secondEarliest, first.startBeats });
                const double to   = std::min({ toBeats, firstAudioEnd, secondEnd });
                if (to - from <= kEpsilon)
                    continue;

                const double moveBack = second.startBeats - from;
                second.sourceOffsetSeconds = std::max(0.0, second.sourceOffsetSeconds - clock.secondsBetween(from, second.startBeats));
                second.lengthBeats        += moveBack;
                second.startBeats          = from;
                first.lengthBeats          = std::max(first.lengthBeats, to - first.startBeats);

                const double seconds = clock.secondsBetween(from, to);
                const auto   shape   = carriesOn ? engine::FadeShape::Linear : engine::FadeShape::EqualPower;
                first.fades.outSeconds  = seconds;
                first.fades.outShape    = shape;
                second.fades.inSeconds  = seconds;
                second.fades.inShape    = shape;
                ++made;
            }
        }

        return made;
    }

    /** REAPER's automatic crossfades, for the audio track at @p trackIndex:
        wherever one clip overlaps the next, the first fades out and the
        second fades in across the overlap, at equal power. Fades made this way
        before are cleared first, so an overlap that's gone takes its fades
        with it; a fade drawn by hand is left as it is and never replaced. A
        clip lying wholly inside another isn't crossfaded. Returns how many
        crossfades there are. */
    inline int applyAutoCrossfades(Song& song, int trackIndex)
    {
        const auto clock = clockFor(song);
        if (trackIndex < 0 || trackIndex >= (int) song.tracks.size() || ! clock.valid())
            return 0;
        auto& track = song.tracks[(size_t) trackIndex];
        if (track.type != TrackType::Audio)
            return 0;

        for (auto& clip : track.clips)
        {
            if (clip.autoFadeIn)
                clip.fades.inSeconds = 0.0;
            if (clip.autoFadeOut)
                clip.fades.outSeconds = 0.0;
            clip.autoFadeIn = clip.autoFadeOut = false;
        }

        std::vector<size_t> order;
        for (size_t i = 0; i < track.clips.size(); ++i)
            order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&track](size_t a, size_t b)
                         { return track.clips[a].startBeats < track.clips[b].startBeats; });

        int made = 0;
        for (size_t i = 0; i + 1 < order.size(); ++i)
        {
            auto&        first    = track.clips[order[i]];
            auto&        second   = track.clips[order[i + 1]];
            const double firstEnd = first.startBeats + first.lengthBeats;
            const double overlap  = firstEnd - second.startBeats;
            if (overlap <= rangeedit::kEpsilonBeats || second.startBeats + second.lengthBeats <= firstEnd)
                continue;

            const double seconds = clock.secondsBetween(second.startBeats, firstEnd);
            if (first.fades.outSeconds <= 0.0)
            {
                first.fades.outSeconds = seconds;
                first.fades.outShape   = engine::FadeShape::EqualPower;
                first.autoFadeOut      = true;
            }
            if (second.fades.inSeconds <= 0.0)
            {
                second.fades.inSeconds = seconds;
                second.fades.inShape   = engine::FadeShape::EqualPower;
                second.autoFadeIn      = true;
            }
            ++made;
        }
        return made;
    }

    /** Puts a copy of what @p selection covers straight after it on the same
        tracks, pushing later clips along. Returns the selection over the copy,
        or an empty one if there was nothing to duplicate. */
    inline TimeSelection duplicateRange(Song& song, const TimeSelection& selection)
    {
        if (selection.isEmpty() || ! rangeedit::anyTrackApplies(song, selection))
            return {};

        const auto clipboard = rangeedit::copyRange(song, selection);
        if (! rangeedit::insertClipboard(song, selection.trackIds, clipboard, selection.endBeats))
            return {};

        return { selection.endBeats, selection.endBeats + selection.lengthBeats(), selection.trackIds };
    }
    /** @p regions (in beats, any order) sorted and joined where they overlap
        or lie within @p mergeBeats of each other: the pauses too short to be
        worth acting on go, and what's left doesn't overlap. */
    inline std::vector<std::pair<double, double>> mergeRegions(std::vector<std::pair<double, double>> regions,
                                                               double mergeBeats)
    {
        std::sort(regions.begin(), regions.end());

        std::vector<std::pair<double, double>> merged;
        for (const auto& region : regions)
        {
            if (region.second <= region.first)
                continue;

            if (! merged.empty() && region.first <= merged.back().second + std::max(0.0, mergeBeats))
                merged.back().second = std::max(merged.back().second, region.second);
            else
                merged.push_back(region);
        }
        return merged;
    }

    /** Auto Duck: writes a volume curve onto every audio clip of @p trackIds
        that dips to @p duckGain wherever @p sounds (in beats, sorted and not
        overlapping) are, fading down over @p fadeSeconds before each and back
        up after it. The curve is kept in the clip's own file time, so it stays
        on its audio through a trim or a split, and it replaces whatever curve
        the clip had. Clips no sound reaches keep their curve. Returns how many
        clips were ducked. */
    inline int duckClips(Song& song, const std::vector<int>& trackIds,
                         const std::vector<std::pair<double, double>>& sounds, float duckGain, double fadeSeconds)
    {
        const auto clock = clockFor(song);
        if (! clock.valid() || sounds.empty())
            return 0;

        const double fade           = std::max(0.0, fadeSeconds);
        int          ducked         = 0;

        for (auto& track : song.tracks)
        {
            if (std::find(trackIds.begin(), trackIds.end(), track.id) == trackIds.end()
                || track.type != TrackType::Audio)
                continue;

            for (auto& clip : track.clips)
            {

                const double clipEnd = clip.startBeats + clip.lengthBeats;

                // Beats on the timeline to seconds into the clip's file.
                const auto fileSecondsAt = [&clip, &clock](double beat)
                {
                    return clip.sourceOffsetSeconds + clock.secondsBetween(clip.startBeats, beat);
                };

                engine::ClipEnvelope envelope;
                bool                 reached = false;

                for (const auto& [from, to] : sounds)
                {
                    if (to <= clip.startBeats || from >= clipEnd)
                        continue;

                    reached = true;
                    envelope.addPoint(fileSecondsAt(from) - fade, 1.0f);
                    envelope.addPoint(fileSecondsAt(from), duckGain);
                    envelope.addPoint(fileSecondsAt(to), duckGain);
                    envelope.addPoint(fileSecondsAt(to) + fade, 1.0f);
                }

                if (reached)
                {
                    clip.envelope = std::move(envelope);
                    ++ducked;
                }
            }
        }

        return ducked;
    }

    /** Audacity's Crossfade Tracks, as a handoff: across [@p fromBeats,
        @p toBeats] the audio clips of @p outTrackId fade out and those of
        @p inTrackId fade in, at equal power (cosine and sine, for unrelated
        material) or equal gain (for the same material on both), as volume
        curves on the clips, so the file is untouched and the fade can be
        redrawn. The outgoing clips stay silent after the fade and the incoming
        ones before it, which is the point of a handoff; any curve they already
        had is kept where they still play and multiplied through the fade.
        Returns how many clips were shaped. */
    inline int crossfadeTracks(Song& song, int outTrackId, int inTrackId, double fromBeats, double toBeats,
                               bool equalPower)
    {
        const auto clock = clockFor(song);
        if (! clock.valid() || toBeats <= fromBeats || outTrackId == inTrackId)
            return 0;

        constexpr int kSteps        = 16;
        int           shaped        = 0;

        for (auto& track : song.tracks)
        {
            const bool out = track.id == outTrackId;
            if ((! out && track.id != inTrackId) || track.type != TrackType::Audio)
                continue;

            for (auto& clip : track.clips)
            {
                const double clipEnd = clip.startBeats + clip.lengthBeats;
                if (clipEnd <= fromBeats || clip.startBeats >= toBeats)
                    continue;

                const auto fileSecondsAt = [&clip, &clock](double beat)
                { return clip.sourceOffsetSeconds + clock.secondsBetween(clip.startBeats, beat); };
                const double from = fileSecondsAt(fromBeats), to = fileSecondsAt(toBeats);

                // What was there, kept where the clip still plays.
                const auto            before = clip.envelope;
                engine::ClipEnvelope  shapedEnvelope;
                for (const auto& point : before.points())
                    if (out ? point.seconds < from : point.seconds > to)
                        shapedEnvelope.addPoint(point.seconds, point.gain);

                for (int step = 0; step <= kSteps; ++step)
                {
                    const double t       = (double) step / kSteps;
                    const double seconds = from + (to - from) * t;
                    const double rising  = equalPower ? std::sin(t * 1.5707963267948966) : t;
                    const double falling = equalPower ? std::cos(t * 1.5707963267948966) : 1.0 - t;
                    const double fade    = out ? falling : rising;
                    if (seconds >= 0.0)
                        shapedEnvelope.addPoint(seconds, (float) (fade * before.gainAt(seconds)));
                }

                clip.envelope = std::move(shapedEnvelope);
                ++shaped;
            }
        }
        return shaped;
    }

    /** Every stretch of [@p fromBeats, @p toBeats) none of @p sounds covers
        (intervals in beats, in any order, overlapping or not) that lasts at
        least @p minBeats, in order. */
    inline std::vector<std::pair<double, double>> gapsBetween(std::vector<std::pair<double, double>> sounds,
                                                              double fromBeats, double toBeats, double minBeats)
    {
        std::sort(sounds.begin(), sounds.end());

        std::vector<std::pair<double, double>> gaps;
        const auto add = [&](double from, double to)
        {
            from = std::max(from, fromBeats);
            to   = std::min(to, toBeats);
            if (to - from >= std::max(minBeats, rangeedit::kEpsilonBeats))
                gaps.emplace_back(from, to);
        };

        double cursor = fromBeats;
        for (const auto& [from, to] : sounds)
        {
            if (from > cursor)
                add(cursor, from);
            cursor = std::max(cursor, to);
        }
        add(cursor, toBeats);
        return gaps;
    }

    /** Truncate Silence's edit: each of @p silences (in order, not
        overlapping) longer than @p keepBeats loses its middle, so that much
        is left, half from each end, and everything after closes up, on the
        tracks in @p trackIds. Returns how many beats were taken out. */
    inline double truncateSilences(Song& song, const std::vector<int>& trackIds,
                                   const std::vector<std::pair<double, double>>& silences, double keepBeats)
    {
        double removed = 0.0;
        keepBeats      = std::max(0.0, keepBeats);

        // From the last back, so each cut leaves the earlier ones where they were.
        for (auto it = silences.rbegin(); it != silences.rend(); ++it)
        {
            const double length = it->second - it->first;
            if (length - keepBeats <= rangeedit::kEpsilonBeats)
                continue;

            TimeSelection cut;
            cut.startBeats = it->first + keepBeats * 0.5;
            cut.endBeats   = it->second - keepBeats * 0.5;
            cut.trackIds   = trackIds;
            rangeedit::removeRange(song, cut, true);
            removed += cut.endBeats - cut.startBeats;
        }
        return removed;
    }

    /** Repeat, as Audacity's: @p times copies of what @p selection covers put
        straight after it, one after another, pushing what follows along.
        Returns the selection over all the copies, or an empty one if there was
        nothing to repeat. */
    inline TimeSelection repeatRange(Song& song, const TimeSelection& selection, int times)
    {
        if (selection.isEmpty() || times < 1 || ! rangeedit::anyTrackApplies(song, selection))
            return {};

        const auto clipboard = rangeedit::copyRange(song, selection);
        for (int i = 0; i < times; ++i)
            if (! rangeedit::insertClipboard(song, selection.trackIds, clipboard, selection.endBeats))
                return {};

        return { selection.endBeats, selection.endBeats + selection.lengthBeats() * times, selection.trackIds };
    }

    /** Splits clip @p clipId on track @p trackId around @p silences (seconds
        from the clip's start, in order and not overlapping), leaving the
        silent parts out: the clip becomes the sounding pieces between them,
        each still playing what it played, where it played it. A clip that is
        silent throughout is removed. The first piece keeps the clip's id.
        Returns how many pieces are left, or -1 if there's no such audio clip. */
    inline int detachAtSilences(Song& song, int trackId, int clipId,
                                const std::vector<std::pair<double, double>>& silences)
    {
        auto* track = findTrack(song, trackId);
        const auto clock = clockFor(song);
        if (track == nullptr || ! rangeedit::appliesTo(*track) || ! clock.valid())
            return -1;

        const auto found = std::find_if(track->clips.begin(), track->clips.end(),
                                        [clipId](const Clip& c) { return c.id == clipId; });
        if (found == track->clips.end())
            return -1;

        const Clip   clip          = *found;
        const double start         = clip.startBeats;
        const double end           = clip.startBeats + clip.lengthBeats;

        std::vector<Clip> pieces;
        double            cursor = start;

        for (const auto& [fromSeconds, toSeconds] : silences)
        {
            const double from = std::clamp(clock.beatAfter(start, fromSeconds), start, end);
            const double to   = std::clamp(clock.beatAfter(start, toSeconds), start, end);
            if (to <= from)
                continue;

            if (auto piece = rangeedit::pieceOf(clip, cursor, from, clock))
                pieces.push_back(*piece);
            cursor = std::max(cursor, to);
        }

        if (auto piece = rangeedit::pieceOf(clip, cursor, end, clock))
            pieces.push_back(*piece);

        if (pieces.size() == 1 && pieces[0] == clip)
            return 1; // nothing silent enough to take out

        for (size_t i = 1; i < pieces.size(); ++i)
            pieces[i].id = allocateId(song);

        const auto at = track->clips.erase(found);
        track->clips.insert(at, pieces.begin(), pieces.end());
        return (int) pieces.size();
    }

    /** Close Gaps (REAPER's "remove spaces between items"): on each audio
        track in @p trackIds, the empty time between one clip and the next is
        taken out where it falls inside [@p fromBeats, @p toBeats], each clip
        after it moving back by that much, and everything after it on the track
        with it. Clips keep their order, the first stays where it is, and clips
        that overlap keep their overlap. A warped clip is restretched to the
        tempo it lands on. Returns how many gaps were closed. */
    inline int closeGaps(Song& song, const std::vector<int>& trackIds, double fromBeats, double toBeats)
    {
        int closed = 0;

        for (auto& track : song.tracks)
        {
            if (std::find(trackIds.begin(), trackIds.end(), track.id) == trackIds.end()
                || ! rangeedit::appliesTo(track) || track.clips.size() < 2)
                continue;

            // In timeline order, by index: the clips stay where they are in
            // the track's list, which is what the selection refers to them by.
            std::vector<size_t> order(track.clips.size());
            std::iota(order.begin(), order.end(), size_t { 0 });
            std::stable_sort(order.begin(), order.end(), [&track](size_t a, size_t b)
                             { return track.clips[a].startBeats < track.clips[b].startBeats; });

            std::vector<double> to(track.clips.size());
            double reach = 0.0; // where the clips so far end, as they were
            double shift = 0.0; // how far back everything from here on goes
            for (size_t n = 0; n < order.size(); ++n)
            {
                const auto& clip = track.clips[order[n]];
                if (n > 0)
                {
                    const double gapFrom = std::max(reach, fromBeats);
                    const double gapTo   = std::min(clip.startBeats, toBeats);
                    if (gapTo - gapFrom > rangeedit::kEpsilonBeats)
                    {
                        shift += gapTo - gapFrom;
                        ++closed;
                    }
                }
                const double end = clip.startBeats + clip.lengthBeats;
                reach            = n == 0 ? end : std::max(reach, end);
                to[order[n]]     = clip.startBeats - shift;
            }

            for (size_t i = 0; i < track.clips.size(); ++i)
                if (std::abs(to[i] - track.clips[i].startBeats) > rangeedit::kEpsilonBeats)
                    warpedit::moveClip(song, track.clips[i], to[i]);
        }

        return closed;
    }

    /** Moves the clips with the ids in @p clipIds together, as one: each
        @p deltaBeats along, and @p deltaTracks tracks down the list (up when
        negative). They keep their ids, so a selection of them still holds.
        The move along stops where the earliest of them would pass the start;
        the move across is made only if every one of them lands on an audio
        track, and otherwise they stay on their own tracks. A warped clip is
        restretched to the tempo it lands on. Returns whether anything moved. */
    inline bool moveClips(Song& song, const std::vector<int>& clipIds, double deltaBeats, int deltaTracks)
    {
        struct Found { size_t track; size_t clip; };
        std::vector<Found> found;
        double             earliest = 0.0;
        for (size_t t = 0; t < song.tracks.size(); ++t)
        {
            const auto& track = song.tracks[t];
            if (track.waveformOnly)
                continue; // not on the arrangement
            for (size_t c = 0; c < track.clips.size(); ++c)
                if (std::find(clipIds.begin(), clipIds.end(), track.clips[c].id) != clipIds.end())
                {
                    earliest = found.empty() ? track.clips[c].startBeats : std::min(earliest, track.clips[c].startBeats);
                    found.push_back({ t, c });
                }
        }
        if (found.empty())
            return false;

        const double delta = std::max(deltaBeats, -earliest);
        for (const auto& at : found)
        {
            const int to = (int) at.track + deltaTracks;
            if (to < 0 || to >= (int) song.tracks.size() || song.tracks[(size_t) to].type != TrackType::Audio
                || song.tracks[(size_t) to].waveformOnly)
            {
                deltaTracks = 0;
                break;
            }
        }
        if (std::abs(delta) <= rangeedit::kEpsilonBeats && deltaTracks == 0)
            return false;

        if (deltaTracks == 0)
        {
            for (const auto& at : found)
            {
                auto& clip = song.tracks[at.track].clips[at.clip];
                warpedit::moveClip(song, clip, clip.startBeats + delta);
            }
            return true;
        }

        // Across: taken off their tracks first, so a clip landing on a track
        // another is leaving isn't mistaken for one still to move.
        std::vector<std::pair<size_t, Clip>> moving;
        for (const auto& at : found)
            moving.emplace_back((size_t) ((int) at.track + deltaTracks), song.tracks[at.track].clips[at.clip]);
        for (auto& track : song.tracks)
            std::erase_if(track.clips, [&clipIds](const Clip& clip)
                          { return std::find(clipIds.begin(), clipIds.end(), clip.id) != clipIds.end(); });
        for (auto& [to, clip] : moving)
        {
            warpedit::moveClip(song, clip, clip.startBeats + delta);
            song.tracks[to].clips.push_back(std::move(clip));
        }
        return true;
    }

    /** Removes the clips with the ids in @p clipIds from the arrangement.
        Returns how many were removed. */
    inline int removeClips(Song& song, const std::vector<int>& clipIds)
    {
        int removed = 0;
        for (auto& track : song.tracks)
        {
            if (track.waveformOnly)
                continue; // the Waveform editor's file, not an arrangement clip
            removed += (int) std::erase_if(track.clips, [&clipIds](const Clip& clip)
                                           { return std::find(clipIds.begin(), clipIds.end(), clip.id) != clipIds.end(); });
        }
        return removed;
    }
} // namespace arrangeedit

} // namespace soundsplice::model
