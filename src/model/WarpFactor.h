#pragma once

#include <utility>
#include <vector>

#include "engine/TempoDetect.h"
#include "engine/TempoMap.h"
#include "engine/WarpCurve.h"
#include "model/Clip.h"

namespace soundsplice::model
{
/** The arithmetic of warp (see model/Warp.h), apart from it so the tempo
    edits (model/TempoChanges.h), which restretch warped clips, can use it. */
namespace warpedit
{
    /** Where @p clip's file plays along the song under the tempo map @p map
        (engine::WarpCurve): anchored where its offset puts the file's start.
        Not warped for a clip that isn't, or whose tempo isn't known. */
    inline engine::WarpCurve curveUnder(const std::vector<engine::TempoChange>& map, const Clip& clip)
    {
        if (! clip.warp || clip.sourceBpm <= 0.0)
            return {};
        return engine::WarpCurve::forOffset(map, clip.sourceBpm, clip.startBeats, clip.sourceOffsetSeconds);
    }

    /** How many times as long as its file @p clip plays where it starts,
        under the tempo map @p map: 1 for a clip that isn't warped or whose
        tempo isn't known. */
    inline double factorUnder(const std::vector<engine::TempoChange>& map, const Clip& clip)
    {
        if (! clip.warp || clip.sourceBpm <= 0.0)
            return 1.0;

        engine::TempoMap tempo;
        tempo.setTempoChanges(map);
        return engine::warpStretchFactor(clip.sourceBpm, tempo.tempoAtBeat(clip.startBeats), true);
    }

    /** What a clip's stretched time depends on: the tempo map, whether it's
        warped and from what tempo, and where it starts. */
    struct WarpState
    {
        std::vector<engine::TempoChange> map;
        bool                             warp       = false;
        double                           sourceBpm  = 0.0;
        double                           startBeats = 0.0;
    };

    inline WarpState stateOf(const std::vector<engine::TempoChange>& map, const Clip& clip)
    {
        return { map, clip.warp, clip.sourceBpm, clip.startBeats };
    }

    /** The curve of a clip in @p state whose start is @p fileSeconds into
        its file. */
    inline engine::WarpCurve curveAt(const WarpState& state, double fileSeconds)
    {
        if (! state.warp || state.sourceBpm <= 0.0)
            return {};
        return engine::WarpCurve::forFileAt(state.map, state.sourceBpm, state.startBeats, fileSeconds);
    }

    /** The curve of a clip in @p state whose offset is @p offsetSeconds of
        its stretched time. */
    inline engine::WarpCurve curveFor(const WarpState& state, double offsetSeconds)
    {
        if (! state.warp || state.sourceBpm <= 0.0)
            return {};
        return engine::WarpCurve::forOffset(state.map, state.sourceBpm, state.startBeats, offsetSeconds);
    }

    /**
        Moves everything @p clip measures in its stretched time - its offset,
        its volume curve, its takes' shifts - from where @p before put them
        to where @p after does, each kept on the same moment of its file. The
        tempo changed under it, it was moved, it was warped or unwarped, or
        its source tempo changed: whatever it is, the audio stays the audio.
        @p clip's own fields aren't read for the states: pass them.
    */
    inline void keepAudio(Clip& clip, const WarpState& before, const WarpState& after)
    {
        const auto   from      = curveFor(before, clip.sourceOffsetSeconds);
        const double fileStart = from.fileSeconds(clip.sourceOffsetSeconds);
        const auto   to        = curveAt(after, fileStart);
        const double offset    = to.stretchedSeconds(fileStart);

        engine::ClipEnvelope envelope;
        for (const auto& point : clip.envelope.points())
            envelope.addPoint(to.stretchedSeconds(from.fileSeconds(point.seconds)), point.gain);
        clip.envelope = std::move(envelope);

        // Each take is its own file, placed against the active one by its
        // shift: where the clip starts in it is worked out on a curve of its own.
        const double activeShift = clip.takes.empty() ? 0.0 : clip.takes[(size_t) clip.activeTake].shiftSeconds;
        for (auto& take : clip.takes)
        {
            const double was      = clip.sourceOffsetSeconds + take.shiftSeconds - activeShift;
            const double takeFile = curveFor(before, was).fileSeconds(was);
            take.shiftSeconds     = curveAt(after, takeFile).stretchedSeconds(takeFile) - offset + activeShift;
        }

        clip.sourceOffsetSeconds = offset;
    }
}

} // namespace soundsplice::model
