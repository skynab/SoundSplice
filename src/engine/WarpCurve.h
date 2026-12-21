#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "engine/TempoMap.h"

namespace soundsplice::engine
{
/**
    Where a warped clip's file plays along the song (model/Warp.h). The file
    is laid on the song's beats from the beat its start falls on, one of the
    song's beats for each of its own at its source tempo. So it plays at
    whatever tempo the song has there, through every tempo change and ramp
    it spans.

    Its stretched time is the time the clip's offset, volume curve and takes'
    shifts measure: the song's seconds since that beat. A split or trim moves
    an offset by the seconds it cuts, so it stays on the audio there however
    the tempo moves under it. Under one tempo it is the file's own time
    times a factor, as warp always was.

    Each tempo is held within two octaves of the source's, as
    warpStretchFactor holds a stretch: past that the clip leaves the beat
    rather than stretching into nothing. A curve made by default isn't
    warped: its stretched time is the file's own.
*/
class WarpCurve
{
public:
    WarpCurve() = default;

    /** @p songMap (start first, as TempoMap takes it), the file's own tempo
        @p sourceBpm, and the beat @p anchorBeat its start falls on. */
    WarpCurve(const std::vector<TempoChange>& songMap, double sourceBpm, double anchorBeat)
        : sourceBpm_(sourceBpm > 0.0 ? sourceBpm : 0.0), anchorBeat_(anchorBeat)
    {
        if (! warped())
            return;

        auto held = songMap.empty() ? std::vector<TempoChange> { { 0.0, sourceBpm_, false } } : songMap;
        for (auto& change : held)
            change.bpm = std::clamp(change.bpm, sourceBpm_ / 4.0, sourceBpm_ * 4.0);
        tempo_.setSampleRate(1.0); // a "sample" a second: offsets are seconds
        tempo_.setTempoChanges(std::move(held));
        anchorSeconds_ = tempo_.sampleOffsetForPpq(anchorBeat_);
    }

    /** The curve of a clip starting at @p startBeats whose offset is
        @p offsetSeconds of its stretched time: its file starts that many of
        the song's seconds before it. */
    static WarpCurve forOffset(const std::vector<TempoChange>& songMap, double sourceBpm, double startBeats,
                               double offsetSeconds)
    {
        WarpCurve curve(songMap, sourceBpm, startBeats);
        if (curve.warped())
            curve = WarpCurve(songMap, sourceBpm,
                              curve.tempo_.ppqFromSampleOffset(curve.anchorSeconds_ - offsetSeconds));
        return curve;
    }

    /** The curve of a clip starting at @p startBeats that starts
        @p fileSeconds into its file. */
    static WarpCurve forFileAt(const std::vector<TempoChange>& songMap, double sourceBpm, double startBeats,
                               double fileSeconds)
    {
        return WarpCurve(songMap, sourceBpm, startBeats - fileSeconds * std::max(0.0, sourceBpm) / 60.0);
    }

    bool   warped() const noexcept { return sourceBpm_ > 0.0; }
    double sourceBpm() const noexcept { return sourceBpm_; }
    double anchorBeat() const noexcept { return anchorBeat_; }

    /** Where in the stretched time the moment @p fileSeconds into the file
        plays. */
    double stretchedSeconds(double fileSeconds) const noexcept
    {
        if (! warped())
            return fileSeconds;
        return tempo_.sampleOffsetForPpq(anchorBeat_ + fileSeconds * beatsPerSecond()) - anchorSeconds_;
    }

    /** Where in the file the moment @p stretchedSeconds into the stretched
        time is. */
    double fileSeconds(double stretchedSeconds) const noexcept
    {
        if (! warped())
            return stretchedSeconds;
        return (tempo_.ppqFromSampleOffset(anchorSeconds_ + stretchedSeconds) - anchorBeat_) / beatsPerSecond();
    }

    /**
        The song's tempo under the file's first @p fileLength seconds, in
        beats from where its start falls, start first. That is all its stretch
        depends on, so clips with the same profile share a stretch, and a
        tempo edit elsewhere in the song leaves it alone. A single entry when
        one tempo holds across the whole file. Empty when not warped.
    */
    std::vector<TempoChange> profile(double fileLength) const
    {
        if (! warped())
            return {};

        const auto&  changes = tempo_.tempoChanges();
        const double from    = anchorBeat_;
        const double to      = anchorBeat_ + std::max(0.0, fileLength) * beatsPerSecond();

        std::vector<TempoChange> all { { 0.0, tempo_.tempoAtBeat(from), false } };
        // Before beat 0 the start's tempo holds, so a ramp out of it begins
        // at beat 0 itself.
        if (from < 0.0 && to > 0.0)
            all.push_back({ -from, changes.front().bpm, false });
        for (size_t i = 1; i < changes.size(); ++i)
        {
            const auto& change = changes[i];
            if (change.beat <= from)
                continue;
            if (change.beat < to)
                all.push_back({ change.beat - from, change.bpm, change.ramp });
            else
            {
                // A ramp the file ends partway along still shapes it (not
                // one that starts after a file that ends before beat 0).
                if (change.ramp && changes[i - 1].beat < to)
                    all.push_back({ change.beat - from, change.bpm, true });
                break;
            }
        }

        // A change to the tempo already in force changes nothing, unless a
        // ramp starts from it.
        std::vector<TempoChange> kept { all.front() };
        for (size_t i = 1; i < all.size(); ++i)
        {
            const bool same     = std::abs(all[i].bpm - kept.back().bpm) < 1.0e-9;
            const bool rampNext = i + 1 < all.size() && all[i + 1].ramp;
            if (! same || rampNext)
                kept.push_back(all[i]);
        }
        return kept;
    }

    bool operator==(const WarpCurve& other) const noexcept
    {
        return sourceBpm_ == other.sourceBpm_ && anchorBeat_ == other.anchorBeat_
            && tempo_.tempoChanges() == other.tempo_.tempoChanges();
    }

private:
    double beatsPerSecond() const noexcept { return sourceBpm_ / 60.0; }

    double   sourceBpm_     = 0.0;
    double   anchorBeat_    = 0.0;
    double   anchorSeconds_ = 0.0;
    TempoMap tempo_;
};

namespace warpcurve
{
    /** Whether two profiles (WarpCurve::profile) stretch a file alike: the
        same tempos, ramps and beats, near enough that no one could hear the
        difference. Positions worked out afresh after an edit differ in their
        last digits, and that alone shouldn't cost a new stretch. */
    inline bool sameProfile(const std::vector<TempoChange>& a, const std::vector<TempoChange>& b) noexcept
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (std::abs(a[i].beat - b[i].beat) > 1.0e-6 || std::abs(a[i].bpm - b[i].bpm) > 1.0e-6 || a[i].ramp != b[i].ramp)
                return false;
        return true;
    }

    /** The seconds into its stretch the moment @p fileSeconds into a file
        of tempo @p sourceBpm plays at, under @p profile (as
        WarpCurve::profile gives it). */
    class ProfileClock
    {
    public:
        ProfileClock(const std::vector<TempoChange>& profile, double sourceBpm) : beatsPerSecond_(sourceBpm / 60.0)
        {
            tempo_.setSampleRate(1.0);
            tempo_.setTempoChanges(profile);
        }

        double stretchedSeconds(double fileSeconds) const noexcept
        {
            return tempo_.sampleOffsetForPpq(fileSeconds * beatsPerSecond_);
        }

    private:
        double   beatsPerSecond_ = 0.0;
        TempoMap tempo_;
    };
}

} // namespace soundsplice::engine
