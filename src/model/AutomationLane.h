#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "engine/AutomationShape.h"

namespace soundsplice::model
{
using engine::CurveShape;

struct AutomationPoint
{
    double     beat  = 0.0;
    float      value = 0.0f;
    CurveShape shape = CurveShape::Linear; // of the segment from here to the next point

    bool operator==(const AutomationPoint&) const = default;
};

/**
    A parameter automation lane: breakpoints of (beat, value), kept sorted by
    beat, with linear interpolation between them. Values before the first point
    hold the first value; after the last, the last. JUCE-free and unit-tested.
*/
class AutomationLane
{
public:
    void clear() { points_.clear(); }
    bool empty() const { return points_.empty(); }

    const std::vector<AutomationPoint>& points() const { return points_; }

    /** Adds a point, keeping the lane sorted; replaces the value (and
        shape) at a coincident beat. */
    void addPoint(double beat, float value, CurveShape shape = CurveShape::Linear)
    {
        auto it = std::lower_bound(points_.begin(), points_.end(), beat,
                                   [](const AutomationPoint& p, double b) { return p.beat < b; });

        if (it != points_.end() && std::abs(it->beat - beat) < 1.0e-9)
        {
            it->value = value;
            it->shape = shape;
        }
        else
            points_.insert(it, AutomationPoint { beat, value, shape });
    }

    /** Sets the shape of the segment starting at point @p index. */
    void setShape(int index, CurveShape shape)
    {
        if (index >= 0 && index < (int) points_.size())
            points_[(size_t) index].shape = shape;
    }

    /** Interpolated value at @p beat; @p fallback when the lane is empty. */
    float valueAt(double beat, float fallback = 0.0f) const
    {
        if (points_.empty())
            return fallback;
        if (beat <= points_.front().beat)
            return points_.front().value;
        if (beat >= points_.back().beat)
            return points_.back().value;

        auto hi = std::lower_bound(points_.begin(), points_.end(), beat,
                                   [](const AutomationPoint& p, double b) { return p.beat < b; });
        const AutomationPoint& upper = *hi;
        const AutomationPoint& lower = *(hi - 1);

        const double span = upper.beat - lower.beat;
        if (span <= 0.0)
            return lower.value;

        const double t = engine::shapedFraction(lower.shape, (beat - lower.beat) / span);
        return (float) (lower.value + (upper.value - lower.value) * t);
    }

    /** valueAt for a lane of angles in degrees (a surround panner's), turning
        the shorter way round between points as the engine plays it
        (engine::AutomationCurve::angleAt): from 170 to -170 through 180. The
        angle may be past 180 either way, the same direction less a whole
        turn. */
    float angleAt(double beat, float fallback = 0.0f) const
    {
        if (points_.empty())
            return fallback;
        if (beat <= points_.front().beat)
            return points_.front().value;
        if (beat >= points_.back().beat)
            return points_.back().value;

        auto hi = std::lower_bound(points_.begin(), points_.end(), beat,
                                   [](const AutomationPoint& p, double b) { return p.beat < b; });
        const AutomationPoint& upper = *hi;
        const AutomationPoint& lower = *(hi - 1);

        const double span = upper.beat - lower.beat;
        if (span <= 0.0)
            return lower.value;

        const double turn = engine::shortestTurn(lower.value, upper.value);
        return (float) (lower.value + turn * engine::shapedFraction(lower.shape, (beat - lower.beat) / span));
    }

    /**
        The index of the point nearest @p beat within @p tolerance, or -1.

        Exists because until now a lane could only ever *gain* points: fader
        automation wrote them and nothing could find one again, so a mistake
        was only fixable by clearing the whole lane. Editing needs to identify
        the point under the cursor first.
    */
    int indexNear(double beat, double tolerance) const
    {
        int    best         = -1;
        double bestDistance = tolerance;

        for (int i = 0; i < (int) points_.size(); ++i)
        {
            const double distance = std::abs(points_[(size_t) i].beat - beat);
            if (distance <= bestDistance)
            {
                bestDistance = distance;
                best         = i;
            }
        }

        return best;
    }

    /** Removes the point at @p index; out of range is a no-op. */
    void removePointAt(int index)
    {
        if (index >= 0 && index < (int) points_.size())
            points_.erase(points_.begin() + index);
    }

    /**
        Moves the point at @p index to (@p beat, @p value), keeping the lane
        sorted.

        Returns the point's new index, which is not necessarily the old one:
        dragging a point past its neighbour reorders the lane, and a caller
        tracking "the point I am dragging" has to be told where it went. Sorted
        order is not optional — valueAt binary-searches it.
    */
    int movePoint(int index, double beat, float value)
    {
        if (index < 0 || index >= (int) points_.size())
            return -1;

        const AutomationPoint moved { std::max(0.0, beat), value, points_[(size_t) index].shape };

        points_.erase(points_.begin() + index);

        auto it = std::lower_bound(points_.begin(), points_.end(), moved.beat,
                                   [](const AutomationPoint& p, double b) { return p.beat < b; });

        const int newIndex = (int) std::distance(points_.begin(), it);
        points_.insert(it, moved);
        return newIndex;
    }

    /** Multiplies every point's beat by @p factor, which must be positive so
        the lane stays sorted. How a lane on an audio track follows its audio
        to a new tempo — see model::retimeAudioForTempoChange. */
    void scaleBeats(double factor)
    {
        if (! (factor > 0.0))
            return;

        for (auto& point : points_)
            point.beat *= factor;
    }

    /** Moves every point's beat through @p move, which must never reverse
        two beats' order, so the lane stays sorted. How a lane on an audio
        track follows its audio through a change to the tempo map - see
        model::tempoedit::retimeAudio. */
    template <typename Move>
    void mapBeats(Move move)
    {
        for (auto& point : points_)
            point.beat = move(point.beat);
    }

    bool operator==(const AutomationLane&) const = default;

private:
    std::vector<AutomationPoint> points_; // sorted by beat
};

} // namespace soundsplice::model
