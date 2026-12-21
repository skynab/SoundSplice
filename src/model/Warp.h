#pragma once

#include <algorithm>
#include <vector>

#include "model/Song.h"
#include "model/TempoChanges.h"
#include "model/WarpFactor.h"

namespace soundsplice::model
{
/**
    Warp: an audio clip that follows the song's tempo. A warped clip keeps
    its place in beats, like a MIDI part, and its file is laid on the song's
    beats, a beat of the song for each of its own at its source tempo
    (Clip::sourceBpm, which tempo detection or the user gives it), its audio
    stretched to fit, pitch kept. So a loop at 100 bpm plays at 120 in a 120
    bpm song, slows down through a ritardando, and jumps with a tempo change
    halfway through it (engine::WarpCurve).

    A warped clip's offset into its file, its volume curve and its takes'
    shifts are in the stretched time, the time it plays in: the song's
    seconds since the moment its file's start would play. That's what every
    edit to a clip already measures, so none of them has to know about warp:
    a split after a tempo change adds the seconds it cuts to the offset, and
    lands on the audio there. Only what reads the file itself - drawing its
    waveform, editing its samples - maps back to the file's own time, through
    the curve.

    What the stretched time doesn't follow by itself is the tempo moving under
    the clip, or the clip moving under the tempo: a tempo edit
    (model/TempoChanges.h) and a move (moveClip here) restretch it, keeping
    each of its times on its audio (keepAudio).
*/
namespace warpedit
{
    /** Where @p clip's file plays along @p song (engine::WarpCurve). */
    inline engine::WarpCurve curveFor(const Song& song, const Clip& clip)
    {
        if (! clip.warp || clip.sourceBpm <= 0.0)
            return {}; // drawn for every clip: an ordinary one needs no map
        return curveUnder(tempoedit::mapFor(song), clip);
    }

    /** How many times as long as its file @p clip plays where it starts. */
    inline double factorFor(const Song& song, const Clip& clip)
    {
        return factorUnder(tempoedit::mapFor(song), clip);
    }

    /** Puts @p clip at beat @p toBeats on @p song's timeline, warped or not.
        A warped clip that moves to another tempo is restretched to it,
        keeping the audio at its start, its curve and its takes on what they
        were on. */
    inline void moveClip(const Song& song, Clip& clip, double toBeats)
    {
        if (clip.warp && clip.sourceBpm > 0.0 && ! song.tempoChanges.empty())
        {
            const auto map   = tempoedit::mapFor(song);
            auto       after = stateOf(map, clip);
            after.startBeats = toBeats;
            keepAudio(clip, stateOf(map, clip), after);
        }
        clip.startBeats = toBeats;
    }

    /** As moveClip, for a clip that was at @p fromBeats and is to keep the
        audio it had there: a copy pasted or a piece moved elsewhere, its
        own startBeats only relative to where it's going. */
    inline void moveClipFrom(const Song& song, Clip& clip, double fromBeats, double toBeats)
    {
        clip.startBeats = fromBeats;
        moveClip(song, clip, toBeats);
    }

    inline Clip* findClip(Song& song, int trackId, int clipId)
    {
        auto* track = findTrack(song, trackId);
        if (track == nullptr)
            return nullptr;
        const auto it = std::find_if(track->clips.begin(), track->clips.end(), [clipId](const Clip& c) { return c.id == clipId; });
        return it != track->clips.end() ? &*it : nullptr;
    }

    inline const Clip* findClip(const Song& song, int trackId, int clipId)
    {
        return findClip(const_cast<Song&>(song), trackId, clipId);
    }

    /**
        Warps clip @p clipId (or stops warping it). Its audio stays the same
        stretch of its file: the window grows or shrinks to the time that
        stretch now plays for, and what's measured in stretched time is kept
        on its audio (keepAudio). False if it isn't an audio clip, or warping is asked
        for without a source tempo to warp from.
    */
    inline bool setWarp(Song& song, int trackId, int clipId, bool warp)
    {
        auto* clip = findClip(song, trackId, clipId);
        if (clip == nullptr || (warp && clip->sourceBpm <= 0.0) || clip->warp == warp)
            return false;

        // Where in its file the window ends, worked out before, and found
        // again after: the window grows or shrinks to the time it now plays.
        const auto   map     = tempoedit::mapFor(song);
        const auto   clock   = clockFor(song);
        const auto   before    = stateOf(map, *clip);
        const auto   was       = curveFor(before, clip->sourceOffsetSeconds);
        const double seconds   = clock.secondsBetween(clip->startBeats, clip->startBeats + clip->lengthBeats);
        const double fileStart = was.fileSeconds(clip->sourceOffsetSeconds);
        const double fileEnd   = was.fileSeconds(clip->sourceOffsetSeconds + seconds);

        auto after = before;
        after.warp = warp;
        keepAudio(*clip, before, after);
        clip->warp = warp;

        const double end  = curveAt(after, fileStart).stretchedSeconds(fileEnd);
        clip->lengthBeats = std::max(0.0, clock.beatsAfter(clip->startBeats, end - clip->sourceOffsetSeconds));
        return true;
    }

    /** Gives clip @p clipId its source tempo. A warped clip is restretched to
        it, keeping its length in beats - the point of warping. */
    inline bool setSourceTempo(Song& song, int trackId, int clipId, double bpm)
    {
        auto* clip = findClip(song, trackId, clipId);
        if (clip == nullptr || ! (bpm > 0.0))
            return false;

        const auto map    = tempoedit::mapFor(song);
        auto       after  = stateOf(map, *clip);
        after.sourceBpm   = bpm;
        keepAudio(*clip, stateOf(map, *clip), after);
        clip->sourceBpm = bpm;
        return true;
    }
}

} // namespace soundsplice::model
