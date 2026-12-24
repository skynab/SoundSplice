#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace soundsplice::engine::kemar
{
/**
    MIT's measurements of a KEMAR dummy head's ears (Bill Gardner and Keith
    Martin, MIT Media Lab, 1994; https://sound.media.mit.edu/resources/KEMAR/),
    the diffuse-field equalised set, as tools/hrtf/kemar_to_table.py makes it
    into KemarHrtf.cpp. Provided without any usage restrictions; its authors
    ask to be cited.

    368 directions from 40 degrees below to straight up, every 10 degrees of
    elevation and every 5 to 9 of azimuth, each the left ear's and the right
    ear's response to a sound from there: 128 taps at 44.1 kHz. Only the
    right half was measured; a sound to the left is one to the right with
    the ears the other way round.
*/
inline constexpr int    kTaps       = 128;
inline constexpr int    kDirections = 368;
inline constexpr double kSampleRate = 44100.0;

/** One elevation's measurements: its directions are kAzimuths[first] on,
    count of them, from 0 (ahead) to 180 (behind), to the right. */
struct Elevation
{
    int degrees = 0;
    int first   = 0;
    int count   = 0;
};

extern const std::array<Elevation, 14>                              kElevations;
extern const std::array<std::int16_t, kDirections>                  kAzimuths;
extern const float                                                  kScale; // a tap's value, as a float, at the level the table was made for
extern const std::array<std::int16_t, kDirections * 2 * kTaps>      kResponses;

/** The measurement nearest a direction: which, and whether its ears swap. */
struct Nearest
{
    int   index     = 0;
    bool  mirrored  = false; // the sound is to the left: each ear is the other's
    float azimuth   = 0.0f;  // where it was measured, ours (negative to the left)
    float elevation = 0.0f;
};

/** The measurement nearest a sound from @p azimuth degrees (ours: 0 ahead,
    negative to the left) and @p elevation up, round the sphere. */
inline Nearest nearest(float azimuth, float elevation)
{
    constexpr double toRadians = 3.14159265358979323846 / 180.0;
    double           az        = std::fmod((double) azimuth, 360.0);
    if (az > 180.0)
        az -= 360.0;
    if (az < -180.0)
        az += 360.0;
    const bool   left = az < 0.0;
    const double a = std::abs(az) * toRadians, e = (double) elevation * toRadians;
    const double x = std::cos(e) * std::cos(a), y = std::cos(e) * std::sin(a), z = std::sin(e);

    Nearest best;
    double  closest = -2.0;
    for (const auto& level : kElevations)
        for (int i = level.first; i < level.first + level.count; ++i)
        {
            const double ma = kAzimuths[(std::size_t) i] * toRadians, me = level.degrees * toRadians;
            const double c  = x * std::cos(me) * std::cos(ma) + y * std::cos(me) * std::sin(ma) + z * std::sin(me);
            if (c > closest)
            {
                closest = c;
                best    = { i, left, (float) (left ? -kAzimuths[(std::size_t) i] : kAzimuths[(std::size_t) i]),
                            (float) level.degrees };
            }
        }
    return best;
}

/** Ear @p ear's response (0 the left, 1 the right) for @p direction: kTaps
    values, each times kScale. Mirrored, it's the other ear's. */
inline const std::int16_t* response(const Nearest& direction, int ear)
{
    const int stored = direction.mirrored ? 1 - ear : ear;
    return kResponses.data() + ((std::size_t) direction.index * 2 + (std::size_t) stored) * kTaps;
}

} // namespace soundsplice::engine::kemar
