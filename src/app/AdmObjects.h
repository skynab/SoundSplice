#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "engine/Adm.h"
#include "engine/AutomationCurve.h"
#include "model/Song.h"
#include "model/TempoChanges.h"

namespace soundsplice::app::admobjects
{
/**
    The tracks panned around a surround or ambisonic mix as ADM objects
    (ITU-R BS.2076): what an export writes of them, and what an import of a
    file with objects makes of each. An object is where its track's surround
    panner has it - a mono source at its angle, a stereo one's two channels
    at its angle less and plus half its width, and in an ambisonic mix at
    its height - every so often along its angle's automation, a block (ADM's
    audioBlockFormat) each, ending where the angle has got to, as ADM moves
    an object from one block's position to the next.
*/

/** A track that renders as an object (engine::AudioEngine::objectTracks):
    its index, and how many channels its source is. */
struct ObjectTrack
{
    int track    = 0;
    int channels = 1;
};

/** The panner's degrees (0 ahead, negative to the left) as ADM's azimuth
    (positive to the left), -180 to 180. ADM's back to the panner's is the
    same turn. */
inline double azimuthFor(double angle)
{
    double azimuth = std::fmod(-angle, 360.0);
    if (azimuth > 180.0)
        azimuth -= 360.0;
    if (azimuth <= -180.0)
        azimuth += 360.0;
    return azimuth;
}

inline double angleFor(double azimuth) { return azimuthFor(azimuth); }

/** @p degrees as -180 to 180. */
inline double wrapped(double degrees)
{
    const double w = -azimuthFor(degrees); // -180 to just under 180
    return w <= -180.0 ? w + 360.0 : w;
}

/** @p track's angle automation as the engine reads it (the shorter way
    round between points). */
inline engine::AutomationCurve angleCurveOf(const model::Track& track)
{
    engine::AutomationCurve curve;
    if (const auto* lane = track.lane(model::TrackParam::SurroundAngle))
    {
        for (const auto& point : lane->points())
            curve.addPoint(point.beat, point.value, point.shape);
        curve.sortPoints();
    }
    return curve;
}

/**
    Each of @p tracks of @p song as an object, for an export of the
    @p lengthBeats from @p startBeats: named for its track, and where it is
    every @p step seconds - or one block throughout, for a track whose angle
    isn't automated. Blocks that would be where the last one was are joined
    to it.
*/
inline std::vector<engine::adm::Object> objectsFor(const model::Song& song, const std::vector<ObjectTrack>& tracks,
                                                   double startBeats, double lengthBeats, double step = 0.1)
{
    const auto   clock   = model::clockFor(song);
    const double from    = clock.secondsAt(startBeats);
    const double seconds = std::max(0.0, clock.secondsBetween(startBeats, startBeats + lengthBeats));

    std::vector<engine::adm::Object> objects;
    for (const auto& entry : tracks)
    {
        if (entry.track < 0 || entry.track >= (int) song.tracks.size())
            continue;
        const auto&  track     = song.tracks[(std::size_t) entry.track];
        const auto   curve     = angleCurveOf(track);
        const double elevation = song.mixAmbisonicOrder > 0 ? track.surroundElevation : 0.0;
        const int    channels  = entry.channels > 1 ? 2 : 1;
        const double width     = channels > 1 ? std::clamp((double) track.surroundWidth, 0.0, 180.0) : 0.0;

        engine::adm::Object object;
        object.name = track.name.empty() ? "Track " + std::to_string(entry.track + 1) : track.name;
        object.channels.resize((std::size_t) channels);

        const auto angleAt = [&](double t) { return (double) curve.angleAt(clock.beatAt(from + t), track.surroundAngle); };

        // A block where the last one was carries it on, if that one held
        // still; after one that moved, it's a block of its own, or the move
        // would be spread over both.
        const auto addBlock = [&](double start, double duration, double angle)
        {
            for (int c = 0; c < channels; ++c)
            {
                const double offset = channels > 1 ? (c == 0 ? -0.5 : 0.5) * width : 0.0;
                auto&        blocks = object.channels[(std::size_t) c];
                const double az     = azimuthFor(angle + offset);
                const bool   same   = ! blocks.empty() && std::abs(blocks.back().azimuth - az) < 1.0e-4;
                const bool   still  = blocks.size() < 2 || std::abs(blocks[blocks.size() - 2].azimuth - blocks.back().azimuth) < 1.0e-4;
                if (same && still)
                {
                    blocks.back().duration = start + duration - blocks.back().start;
                    continue;
                }
                blocks.push_back({ start, duration, az, elevation, 1.0 });
            }
        };

        if (curve.empty() || seconds <= 0.0)
            addBlock(0.0, seconds, track.surroundAngle);
        else
        {
            // ADM moves an object over each block to where the block has it,
            // and puts it at the first block's place at once: so a moment's
            // block first, where it starts, then one each step to where it's
            // got to.
            constexpr double kLead = 1.0e-5; // ADM's times are to this
            addBlock(0.0, kLead, angleAt(0.0));
            const int count = std::max(1, (int) std::ceil(seconds / step - 1.0e-9));
            for (int k = 0; k < count; ++k)
            {
                const double start = k == 0 ? kLead : k * step;
                const double end   = std::min(seconds, (k + 1) * step);
                if (end > start)
                    addBlock(start, end - start, angleAt(end));
            }
        }
        objects.push_back(std::move(object));
    }
    return objects;
}

/** Where an imported object puts its track's panner: its angle, and for a
    stereo source the width between its channels, from its first block;
    and its angle's automation, a point where each block starts and ends,
    when it moves. In beats from @p startBeats in @p song. */
struct Placement
{
    float                                     angle = 0.0f;
    float                                     width = 60.0f;
    float                                     elevation = 0.0f;
    std::vector<std::pair<double, float>>     angles; // (beat, degrees); empty when it stays put
};

inline Placement placementOf(const model::Song& song, const engine::adm::Object& object, double startBeats)
{
    Placement placement;
    if (object.channels.empty() || object.channels.front().empty())
        return placement;

    // A stereo object's angle is between its two channels', its width how
    // far apart they are; a mono one's is its channel's.
    const auto angleOfBlock = [&object](std::size_t b)
    {
        const auto& first = object.channels.front();
        const auto& block = first[std::min(b, first.size() - 1)];
        if (object.channels.size() < 2 || object.channels[1].empty())
            return std::pair { angleFor(block.azimuth), 0.0 };
        const auto&  second = object.channels[1][std::min(b, object.channels[1].size() - 1)];
        const double a      = angleFor(block.azimuth);
        const double turn   = wrapped(angleFor(second.azimuth) - a);
        return std::pair { wrapped(a + 0.5 * turn), std::abs(turn) };
    };

    const auto [angle, width] = angleOfBlock(0);
    placement.angle           = (float) angle;
    placement.width           = object.channels.size() > 1 ? (float) width : 60.0f;
    placement.elevation       = (float) object.channels.front().front().elevation;

    const auto& blocks = object.channels.front();
    bool        moves  = false;
    for (std::size_t b = 1; b < blocks.size() && ! moves; ++b)
        moves = std::abs(angleOfBlock(b).first - angle) > 1.0e-3;
    if (! moves)
        return placement;

    const auto   clock = model::clockFor(song);
    const double from  = clock.secondsAt(startBeats);
    for (std::size_t b = 0; b < blocks.size(); ++b)
    {
        const double at = angleOfBlock(b).first;
        if (b == 0)
            placement.angles.emplace_back(clock.beatAt(from + blocks[b].start), (float) at);
        const double end = blocks[b].start + blocks[b].duration;
        if (blocks[b].duration > 0.0)
            placement.angles.emplace_back(clock.beatAt(from + end), (float) at);
    }
    return placement;
}

} // namespace soundsplice::app::admobjects
