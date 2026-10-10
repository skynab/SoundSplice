#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#include "engine/SequencerMath.h"
#include "model/BeatClock.h"
#include "model/Clip.h"

namespace soundsplice
{
/**
    The arithmetic of an audio clip's window onto its file.

    An audio clip plays [sourceOffsetSeconds, sourceOffsetSeconds + its length)
    of its file, so trimming, splitting and slipping a clip are changes to
    those two numbers and its start — the file itself is never rewritten.
    That makes these the edits every other one builds on, and each has an
    edge that is easy to get subtly wrong (a split whose halves don't abut, a
    left trim that reveals audio from before the file began), hence JUCE-free
    and tested on their own rather than worked out inline at each call site.

    Seconds into the file and beats on the timeline meet here: the offset is
    in seconds because the audio underneath is real time, while the clip's
    start and length stay in beats like every other clip's.
*/

/** The shortest a clip may be trimmed to, in beats. A floor rather than a
    real minimum — callers with a coarser idea of "too short" apply their own. */
inline constexpr double kMinTrimmedClipBeats = 0.25;

/** A range of sample indices into a file, [start, end). */
struct SampleWindow
{
    int start = 0;
    int end   = 0;

    int  length() const { return end - start; }
    bool isEmpty() const { return end <= start; }
};

/** The seconds of audio @p clip actually plays: its length, cut short where
    the file runs out after its offset. */
inline double clipAudibleSeconds(const model::Clip& clip, double fileSeconds, const model::BeatClock& clock)
{
    if (! clock.valid())
        return 0.0;

    const double available = fileSeconds - clip.sourceOffsetSeconds;
    return std::max(0.0, std::min(available, clock.secondsBetween(clip.startBeats, clip.startBeats + clip.lengthBeats)));
}

/** Which samples of a @p fileLengthSamples-long file @p clip plays. Empty if
    the offset is past the end of the file. */
inline SampleWindow clipSampleWindow(const model::Clip& clip, int fileLengthSamples, double sampleRate,
                                     const model::BeatClock& clock)
{
    if (sampleRate <= 0.0 || ! clock.valid() || fileLengthSamples <= 0)
        return {};

    const auto offset = (std::int64_t) std::llround(clip.sourceOffsetSeconds * sampleRate);
    const auto wanted = (std::int64_t) std::llround(
        clock.secondsBetween(clip.startBeats, clip.startBeats + clip.lengthBeats) * sampleRate);

    const auto start = std::clamp<std::int64_t>(offset, 0, fileLengthSamples);
    const auto end   = std::clamp<std::int64_t>(start + std::max<std::int64_t>(0, wanted), start,
                                                fileLengthSamples);
    return { (int) start, (int) end };
}

/** A copy of the samples inside @p window. */
inline std::vector<float> windowSamples(const std::vector<float>& file, SampleWindow window)
{
    const int size  = (int) file.size();
    const int start = std::clamp(window.start, 0, size);
    const int end   = std::clamp(window.end, start, size);
    return std::vector<float>(file.begin() + start, file.begin() + end);
}

/** @p file with @p window replaced by @p replacement, which may be a
    different length. What's either side of the window is kept as it was, so
    a destructive edit to a trimmed clip leaves the audio it hides intact and
    its offset still pointing at the same place. */
inline std::vector<float> spliceWindow(const std::vector<float>& file, SampleWindow window,
                                       const std::vector<float>& replacement)
{
    const int size  = (int) file.size();
    const int start = std::clamp(window.start, 0, size);
    const int end   = std::clamp(window.end, start, size);

    std::vector<float> out;
    out.reserve((size_t) (size - (end - start)) + replacement.size());
    out.insert(out.end(), file.begin(), file.begin() + start);
    out.insert(out.end(), replacement.begin(), replacement.end());
    out.insert(out.end(), file.begin() + end, file.end());
    return out;
}

/** @p clip as it is once the audio it plays has been written to a file of
    its own, from the start of its window: the same clip on the timeline,
    with its window now at the start of that file and everything kept in
    seconds into the file - its volume curve, spectral edits and transcript
    - moved back by the old offset to stay on the audio it was over. What
    lay before the window goes; a volume curve keeps the level it had at
    the window's start there. Its takes went with the old file, so it has
    none. The caller sets the new file. */
inline model::Clip rebasedToWindowStart(const model::Clip& clip)
{
    model::Clip out = clip;
    const double offset = clip.sourceOffsetSeconds;
    out.sourceOffsetSeconds = 0.0;
    out.takes.clear();
    out.activeTake = 0;
    if (offset <= 0.0)
        return out;

    out.envelope.clear();
    if (! clip.envelope.isEmpty())
    {
        bool before = false;
        for (const auto& point : clip.envelope.points())
            before = before || point.seconds < offset;
        if (before)
            out.envelope.addPoint(0.0, clip.envelope.gainAt(offset));
        for (const auto& point : clip.envelope.points())
            if (point.seconds >= offset)
                out.envelope.addPoint(point.seconds - offset, point.gain);
    }

    out.spectralEdits.clear();
    for (auto region : clip.spectralEdits)
    {
        if (region.endSeconds <= offset)
            continue;
        region.startSeconds = std::max(0.0, region.startSeconds - offset);
        region.endSeconds  -= offset;
        out.spectralEdits.push_back(region);
    }

    out.transcript.clear();
    for (auto word : clip.transcript)
    {
        if (word.end <= offset)
            continue;
        word.start = std::max(0.0, word.start - offset);
        word.end  -= offset;
        out.transcript.push_back(word);
    }
    return out;
}

/** @p clip cut down to [fromSeconds, toSeconds), measured from the clip's
    start. The kept audio stays where it was on the timeline: the clip's start
    moves forward to meet it rather than the audio jumping back. */
inline model::Clip trimClipToRange(const model::Clip& clip, double fromSeconds, double toSeconds,
                                   const model::BeatClock& clock)
{
    model::Clip out = clip;
    if (! clock.valid())
        return out;

    const double from = std::max(0.0, fromSeconds);
    const double to   = std::max(from, toSeconds);

    out.startBeats          = clip.startBeats + clock.beatsAfter(clip.startBeats, from);
    out.lengthBeats         = std::max(0.0, clock.beatsAfter(out.startBeats, to - from));
    out.sourceOffsetSeconds = clip.sourceOffsetSeconds + from;
    return out;
}

/** @p clip split at @p atSeconds from its start into two clips that play the
    same file back to back. The second keeps the first's id; the caller gives
    it a new one when adding it. Callers refuse a split at either edge.

    The clip's fade-in stays on the first half and its fade-out on the second.
    Neither half fades at the cut, where the two still join seamlessly. */
inline std::pair<model::Clip, model::Clip> splitClipAt(const model::Clip& clip, double atSeconds,
                                                       const model::BeatClock& clock)
{
    const double atBeats = clock.valid() ? clock.beatsAfter(clip.startBeats, std::max(0.0, atSeconds)) : 0.0;

    model::Clip first      = clip;
    first.lengthBeats      = atBeats;
    first.fades.outSeconds = 0.0;

    model::Clip second         = clip;
    second.startBeats          = clip.startBeats + atBeats;
    second.lengthBeats         = clip.lengthBeats - atBeats;
    second.sourceOffsetSeconds = clip.sourceOffsetSeconds + atSeconds;
    second.fades.inSeconds     = 0.0;

    return { first, second };
}

/** @p clip with its left edge moved to @p newStartBeats and its audio left
    where it was on the timeline, as dragging the edge does.

    Clamped three ways: not before beat zero, not so far left that the clip
    would start before its file's first sample (there is no audio there to
    reveal), and not so far right that less than @p minLengthBeats remains. */
inline model::Clip trimClipStart(const model::Clip& clip, double newStartBeats, const model::BeatClock& clock,
                                 double minLengthBeats)
{
    model::Clip out = clip;
    if (! clock.valid())
        return out;

    // Where the file's first sample sits on the timeline.
    const double earliest = std::max(0.0, clip.startBeats + clock.beatsAfter(clip.startBeats, -clip.sourceOffsetSeconds));
    const double latest   = clip.startBeats + clip.lengthBeats - std::max(0.0, minLengthBeats);

    // A clip already shorter than the minimum can't move its start at all.
    if (latest < earliest)
        return out;

    const double start = std::clamp(newStartBeats, earliest, latest);
    const double delta = start - clip.startBeats;

    out.startBeats          = start;
    out.lengthBeats         = clip.lengthBeats - delta;
    out.sourceOffsetSeconds = std::max(0.0, clip.sourceOffsetSeconds + clock.secondsBetween(clip.startBeats, start));
    return out;
}

/** @p clip with its audio slid @p deltaSeconds later inside its edges, as
    slip-editing does: the clip stays where it is and shows an earlier part of
    its file (or, for a negative delta, a later one).

    Clamped so the clip never shows audio from before the file's first sample,
    nor from past its last, where there is none. A clip already running past
    the end of its file can still slip back towards the audio, but not further
    out. @p fileSeconds of zero or less means the length isn't known yet (the
    file is still being scanned), and only the start is enforced. */
inline model::Clip slipClip(const model::Clip& clip, double deltaSeconds, double fileSeconds,
                            const model::BeatClock& clock)
{
    model::Clip out = clip;
    if (! clock.valid())
        return out;

    const double clipSeconds = clock.secondsBetween(clip.startBeats, clip.startBeats + clip.lengthBeats);
    const double latest      = fileSeconds > 0.0 ? std::max(clip.sourceOffsetSeconds, fileSeconds - clipSeconds)
                                                 : std::numeric_limits<double>::max();

    out.sourceOffsetSeconds = std::clamp(clip.sourceOffsetSeconds - deltaSeconds, 0.0, latest);
    return out;
}

} // namespace soundsplice
