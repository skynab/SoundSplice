#pragma once

#include <cmath>
#include <functional>
#include <limits>
#include <vector>

#include "model/BeatClock.h"

namespace soundsplice::app
{
/**
    Where a dragged clip edge lands: pulled onto a nearby "magnet" (a marker,
    the playhead, another clip's edge) when one is close enough, onto the grid
    otherwise, or left exactly where it was dropped.

    Magnets win over the grid because they are specific: lining a clip up with
    the end of the one before it, or with a marker, is a deliberate target,
    where the grid is a general tidiness. The tolerance is given in beats but
    chosen from a distance in pixels, so how close counts as "close" stays the
    same on screen at any zoom.

    JUCE-free so the rules are tested headless.
*/

/** The grid, as where it puts a position (in beats): on its nearest line.
    Empty is no grid. */
using SnapGrid = std::function<double(double beat)>;

/** Lines every @p unitBeats beats: the bars-and-beats grid. */
inline SnapGrid beatGrid(double unitBeats)
{
    if (unitBeats <= 0.0)
        return {};
    return [unitBeats](double beat) { return std::round(beat / unitBeats) * unitBeats; };
}

/** Lines every @p unitSeconds seconds from the start, through @p clock's
    tempo map: after a tempo change a second is a different number of beats,
    so the lines are where the seconds grid draws them, not a fixed number of
    beats apart. */
inline SnapGrid secondsGrid(const model::BeatClock& clock, double unitSeconds)
{
    if (unitSeconds <= 0.0)
        return {};
    return [clock, unitSeconds](double beat)
    {
        return clock.beatAt(std::round(clock.secondsAt(beat) / unitSeconds) * unitSeconds);
    };
}

/** @p beat snapped: to the nearest of @p magnets within @p toleranceBeats,
    else onto @p grid if there is one, else unchanged. */
inline double snapPosition(double beat, const std::vector<double>& magnets, double toleranceBeats, const SnapGrid& grid)
{
    double best         = beat;
    double bestDistance = std::numeric_limits<double>::max();

    for (double magnet : magnets)
    {
        const double distance = std::abs(magnet - beat);
        if (distance <= toleranceBeats && distance < bestDistance)
        {
            best         = magnet;
            bestDistance = distance;
        }
    }

    if (bestDistance <= toleranceBeats)
        return best;

    return grid ? grid(beat) : beat;
}

/** The same, with a grid every @p gridUnitBeats beats if @p grid is on. */
inline double snapPosition(double beat, const std::vector<double>& magnets, double toleranceBeats, bool grid,
                           double gridUnitBeats)
{
    return snapPosition(beat, magnets, toleranceBeats, grid ? beatGrid(gridUnitBeats) : SnapGrid {});
}

/** Where a span @p lengthBeats long, being moved so it would start at
    @p startBeats, should start: whichever of its start or its end is nearer a
    magnet within @p toleranceBeats is put on it, so a clip can be butted up
    against something from either side. With no magnet close, its start goes
    onto @p grid if there is one. */
inline double snapSpanStart(double startBeats, double lengthBeats, const std::vector<double>& magnets,
                            double toleranceBeats, const SnapGrid& grid)
{
    const double endBeats     = startBeats + lengthBeats;
    double       snapped      = startBeats;
    double       bestDistance = std::numeric_limits<double>::max();

    for (double magnet : magnets)
    {
        const double fromStart = std::abs(magnet - startBeats);
        if (fromStart <= toleranceBeats && fromStart < bestDistance)
        {
            snapped      = magnet;
            bestDistance = fromStart;
        }

        const double fromEnd = std::abs(magnet - endBeats);
        if (fromEnd <= toleranceBeats && fromEnd < bestDistance)
        {
            snapped      = magnet - lengthBeats;
            bestDistance = fromEnd;
        }
    }

    if (bestDistance <= toleranceBeats)
        return snapped;

    return grid ? grid(startBeats) : startBeats;
}

/** The same, with a grid every @p gridUnitBeats beats if @p grid is on. */
inline double snapSpanStart(double startBeats, double lengthBeats, const std::vector<double>& magnets,
                            double toleranceBeats, bool grid, double gridUnitBeats)
{
    return snapSpanStart(startBeats, lengthBeats, magnets, toleranceBeats, grid ? beatGrid(gridUnitBeats) : SnapGrid {});
}

} // namespace soundsplice::app
