#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "engine/Fft.h"

namespace soundsplice::engine::spectral
{
/**
    Spectral editing: changing one band of frequencies over one stretch of
    time and leaving everything else, as Audacity's Spectral Delete and
    Audition's spectral selection and spot healing do. A cough over a
    sustained note, a phone's ring behind speech, one whistle in a field
    recording.

    The audio is taken apart into short overlapping windows, each window's
    bins inside the band are changed, and the windows are added back
    (weighted overlap-add with a Hann window both ways, at a quarter-window
    hop, which reconstructs the input exactly when nothing is changed). Only
    windows lying wholly inside [from, to) are changed, so nothing outside the
    selection moves at all, and the change fades in and out over the first and
    last window's length rather than starting with a click.

    JUCE-free, and tested headless.
*/

/** The window length used for a selection @p frames long: 2048, or shorter
    for a short selection, so a few windows still fit inside it. */
inline int windowFor(int frames)
{
    int size = 2048;
    while (size > 128 && size * 2 > frames)
        size /= 2;
    return size;
}

namespace detail
{
    inline std::vector<float> hann(int n)
    {
        std::vector<float> window((size_t) n);
        for (int i = 0; i < n; ++i)
            window[(size_t) i] = (float) (0.5 - 0.5 * std::cos(2.0 * fft::kPi * i / n)); // periodic
        return window;
    }

    /** How much of each bin of an @p n-point transform is inside the band:
        1 inside, 0 outside, a one-bin ramp at each edge so the band has no
        hard edge to ring. */
    inline std::vector<float> bandAmounts(int n, double sampleRate, double lowHz, double highHz)
    {
        const int          bins  = n / 2 + 1;
        const double       binHz = sampleRate / n;
        std::vector<float> amounts((size_t) bins);
        for (int k = 0; k < bins; ++k)
        {
            const double hz     = k * binHz;
            const double inside = std::min(hz - lowHz, highHz - hz) / binHz;
            amounts[(size_t) k] = (float) std::clamp(inside + 0.5, 0.0, 1.0);
        }
        return amounts;
    }

    /** The level of each bin over the windows lying wholly in [@p from, @p to)
        of @p samples, as a root mean square, which is right for a note and
        for noise alike (a plain mean reads noise a decibel low); empty if
        none fits. */
    inline std::vector<double> rmsMagnitudes(const std::vector<float>& samples, int from, int to, int n,
                                              const std::vector<float>& window)
    {
        const int           bins = n / 2 + 1;
        std::vector<double> sum((size_t) bins, 0.0);
        std::vector<float>  re((size_t) n), im((size_t) n);
        int                 count = 0;

        for (int start = from; start + n <= to; start += n / 4, ++count)
        {
            for (int i = 0; i < n; ++i)
            {
                re[(size_t) i] = samples[(size_t) (start + i)] * window[(size_t) i];
                im[(size_t) i] = 0.0f;
            }
            fft::transform(re, im, false);
            for (int k = 0; k < bins; ++k)
                sum[(size_t) k] += (double) re[(size_t) k] * re[(size_t) k] + (double) im[(size_t) k] * im[(size_t) k];
        }

        if (count == 0)
            return {};
        for (auto& value : sum)
            value = std::sqrt(value / count);
        return sum;
    }

    /** @p a to @p b at @p t (0 to 1), straight in decibels. */
    inline double decibelBlend(double a, double b, double t)
    {
        constexpr double floor = 1.0e-12;
        return std::exp((1.0 - t) * std::log(a + floor) + t * std::log(b + floor));
    }

    /** A seed for the random phase from the clean audio either side of
        [@p from, @p to), so each channel's noise is its own and the same
        edit always gives the same result. */
    inline std::uint32_t healSeed(const std::vector<float>& samples, int from, int to)
    {
        std::uint32_t seed = 0x9E3779B9u;
        for (const int at : { from - 1, to })
            if (at >= 0 && at < (int) samples.size())
            {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &samples[(size_t) at], sizeof(bits));
                seed = (seed ^ bits) * 0x01000193u;
            }
        return seed != 0 ? seed : 1u;
    }

    /**
        What spectral repair knows of each bin as it walks the windows, a
        quarter-window apart: its last six clean windows, and, once it's
        painted, how it's rebuilt - carried on from a steady peak, given
        random phase, or left its own phase when there was nothing to learn
        from.

        A window just before the paint still reaches into it, so what's
        learnt is from the three windows that end before the painted one
        begins - the fourth, fifth and sixth back - and the phase is carried
        on from the fourth.
    */
    class HealTracker
    {
    public:
        static constexpr int kHistory = 6, kReach = 4; // kReach: hops in a window

        HealTracker(int bins, double turn, std::uint32_t seed) : bins_((size_t) bins), turn_(turn), seed_(seed) {}

        /** Bin @p k of the window in hand is clean, as @p re + i @p im. */
        void clean(int k, float re, float im)
        {
            auto& bin = bins_[(size_t) k];
            if (bin.painting)
            {
                bin.painting = false;
                bin.cleanRun = 0; // what it learnt before is out of date
            }
            for (int age = kHistory - 1; age > 0; --age)
            {
                bin.phase[(size_t) age]     = bin.phase[(size_t) (age - 1)];
                bin.magnitude[(size_t) age] = bin.magnitude[(size_t) (age - 1)];
            }
            bin.phase[0]     = std::atan2((double) im, (double) re);
            bin.magnitude[0] = std::hypot((double) re, (double) im);
            bin.cleanRun     = std::min(bin.cleanRun + 1, kHistory);
        }

        /** Decides how each bin painted in this window, and not the last, is
            rebuilt. */
        void startPainting(const std::vector<float>& amounts)
        {
            starting_.clear();
            for (size_t k = 0; k < bins_.size(); ++k)
                if (amounts[k] > 0.0f && ! bins_[k].painting)
                    starting_.push_back((int) k);
            for (const int k : starting_)
                decide(k);
            for (const int k : starting_)
                bins_[(size_t) k].painting = true;
        }

        /** The phase for painted bin @p k in this window, and the gain to
            make up its level with. False if it keeps its own. */
        bool paintedPhase(int k, double& angle, double& gain)
        {
            auto& bin = bins_[(size_t) k];
            switch (bin.mode)
            {
                case Mode::carry:
                    bin.carried += bin.advance;
                    angle = bin.carried;
                    gain  = 1.0;
                    return true;
                case Mode::random:
                    angle = randomPhase();
                    gain  = kRandomGain;
                    return true;
                case Mode::keep:
                default:
                    return false;
            }
        }

        // A random-phase window spreads a window's worth of level evenly
        // across itself, and is then windowed and overlap-added again, which
        // keeps (3/8) / 1.5 - a quarter - of the power, for Hann at a
        // quarter-window hop.
        static constexpr double kRandomGain = 2.0;

    private:
        enum class Mode { keep, carry, random };

        struct Bin
        {
            std::array<double, kHistory> phase {}, magnitude {}; // [0] the last window, [1] the one before...
            int    cleanRun = 0;
            bool   painting = false;
            Mode   mode     = Mode::keep;
            double carried = 0.0, advance = 0.0;
        };

        static double wrap(double radians)
        {
            return radians - 2.0 * fft::kPi * std::round(radians / (2.0 * fft::kPi));
        }

        /** How far bin @p k turned each hop, if it turned at the same rate
            over the three windows learnt from - a steady frequency. */
        bool steadyRate(int k, double& rate) const
        {
            const auto& bin = bins_[(size_t) k];
            if (bin.cleanRun < kHistory)
                return false;
            const auto&  p     = bin.phase;
            const double late  = wrap(p[kReach - 1] - p[kReach] - k * turn_);
            const double early = wrap(p[kReach] - p[kReach + 1] - k * turn_);
            rate = k * turn_ + late;
            return std::abs(wrap(late - early)) < 0.25;
        }

        /** How far over the floor a note's peak stands: about 9.5 dB, which
            noise reaches by chance about once in five hundred bins. */
        static constexpr double kStandOut = 3.0;

        /** The median level of the eight bins either side of @p k and it. */
        double floorAround(int k)
        {
            levels_.clear();
            for (int j = std::max(0, k - 8); j <= std::min((int) bins_.size() - 1, k + 8); ++j)
                levels_.push_back(bins_[(size_t) j].magnitude[kReach - 1]);
            const auto middle = levels_.begin() + (std::ptrdiff_t) (levels_.size() / 2);
            std::nth_element(levels_.begin(), middle, levels_.end());
            return *middle;
        }

        void decide(int k)
        {
            auto& bin = bins_[(size_t) k];
            if (bin.cleanRun < kHistory)
            {
                bin.mode = Mode::keep;
                return;
            }

            // The loudest steady peak within two bins - a Hann window's main
            // lobe - standing well out of the floor around it is a note this
            // bin is part of. (Overlapping windows make plenty of noise look
            // steady; it's standing out that tells a note.) Bins painted since
            // before this window have nothing current to offer.
            const int last = (int) bins_.size() - 1;
            int       peak = -1;
            double    rate = 0.0;
            auto      level = [this](int p) { return bins_[(size_t) p].magnitude[kReach - 1]; };
            for (int p = std::max(1, k - 2); p <= std::min(last - 1, k + 2); ++p)
            {
                double r = 0.0;
                if (! bins_[(size_t) p].painting && level(p) > 1.0e-9 && level(p) >= level(p - 1) && level(p) >= level(p + 1)
                    && (peak < 0 || level(p) > level(peak)) && level(p) >= kStandOut * floorAround(p) && steadyRate(p, r))
                {
                    peak = p;
                    rate = r;
                }
            }

            if (peak >= 0)
            {
                // At the window learnt from, kReach hops back; the first
                // painted window adds one more.
                bin.mode    = Mode::carry;
                bin.carried = bin.phase[kReach - 1] + (kReach - 1) * rate;
                bin.advance = rate;
            }
            else
                bin.mode = Mode::random;
        }

        double randomPhase()
        {
            seed_ ^= seed_ << 13;
            seed_ ^= seed_ >> 17;
            seed_ ^= seed_ << 5;
            return (double) seed_ / 4294967296.0 * 2.0 * fft::kPi;
        }

        std::vector<Bin> bins_;
        std::vector<int>    starting_;
        std::vector<double> levels_;
        double           turn_;
        std::uint32_t    seed_;
    };
}

/**
    The frame-by-frame machinery the edits share: every window wholly inside
    [@p from, @p to) is transformed and handed to @p edit, which changes bins
    0..n/2 of it in place (the mirror half is filled in after), as
    edit(frame, frames, re, im, bandAmounts). Everything else is reconstructed
    as it was. False, changing nothing, if the selection is too short to hold
    a window.
*/
template <typename EditFrame>
bool editBand(std::vector<float>& samples, int from, int to, double sampleRate, double lowHz, double highHz,
              EditFrame&& edit)
{
    const int size = (int) samples.size();
    from = std::clamp(from, 0, size);
    to   = std::clamp(to, from, size);

    const int n   = windowFor(to - from);
    const int hop = n / 4;
    if (to - from < n || sampleRate <= 0.0 || highHz <= lowHz)
        return false;

    const auto window  = detail::hann(n);
    const auto amounts = detail::bandAmounts(n, sampleRate, lowHz, highHz);
    const int  bins    = n / 2 + 1;
    const int  frames  = (to - from - n) / hop + 1; // those wholly inside

    // Windows over the whole of [from, to), starting a window early and
    // ending one late so every sample in the range is covered by the same
    // number of windows; only those wholly inside the range are changed.
    std::vector<double> output((size_t) (to - from), 0.0);
    std::vector<double> weight((size_t) (to - from), 0.0);
    std::vector<float>  re((size_t) n), im((size_t) n);

    for (int start = from - n; start <= to; start += hop)
    {
        for (int i = 0; i < n; ++i)
        {
            const int at = start + i;
            re[(size_t) i] = at >= 0 && at < size ? samples[(size_t) at] * window[(size_t) i] : 0.0f;
            im[(size_t) i] = 0.0f;
        }

        if (start >= from && start + n <= to)
        {
            fft::transform(re, im, false);
            edit((start - from) / hop, frames, re, im, amounts);
            for (int k = 1; k < bins && k < n - k; ++k)
            {
                re[(size_t) (n - k)] = re[(size_t) k];
                im[(size_t) (n - k)] = -im[(size_t) k];
            }
            fft::transform(re, im, true);
        }

        for (int i = 0; i < n; ++i)
        {
            const int at = start + i;
            if (at < from || at >= to)
                continue;
            output[(size_t) (at - from)] += (double) re[(size_t) i] * window[(size_t) i];
            weight[(size_t) (at - from)] += (double) window[(size_t) i] * window[(size_t) i];
        }
    }

    for (int i = 0; i < to - from; ++i)
        if (weight[(size_t) i] > 1.0e-9)
            samples[(size_t) (from + i)] = (float) (output[(size_t) i] / weight[(size_t) i]);

    return true;
}

/** Scales the bins between @p lowHz and @p highHz by @p gain over samples
    [@p from, @p to) of @p samples: Spectral Delete at 0, Spectral Gain
    otherwise. */
inline bool scaleBand(std::vector<float>& samples, int from, int to, double sampleRate, double lowHz, double highHz,
                      float gain)
{
    return editBand(samples, from, to, sampleRate, lowHz, highHz,
                    [gain](int, int, std::vector<float>& re, std::vector<float>& im, const std::vector<float>& amounts)
                    {
                        for (size_t k = 0; k < amounts.size(); ++k)
                        {
                            const float binGain = 1.0f + (gain - 1.0f) * amounts[k];
                            re[k] *= binGain;
                            im[k] *= binGain;
                        }
                    });
}

/** Scales each bin over samples [@p from, @p to) by @p gain as far as
    @p maskAt(the window's middle as a sample index into @p samples, the bin's
    frequency in Hz) says, from 0 (left alone) to 1 (fully): Spectral Delete
    and Spectral Gain for a painted or lassoed shape. */
template <typename MaskAt>
bool scaleMask(std::vector<float>& samples, int from, int to, double sampleRate, float gain, MaskAt&& maskAt)
{
    const int size = (int) samples.size();
    from = std::clamp(from, 0, size);
    to   = std::clamp(to, from, size);

    const int    n     = windowFor(to - from);
    const double binHz = sampleRate / n;
    const int    hop   = n / 4;

    return editBand(samples, from, to, sampleRate, 0.0, sampleRate,
                    [&](int frame, int, std::vector<float>& re, std::vector<float>& im, const std::vector<float>& bins)
                    {
                        const double centre = (double) from + (double) frame * hop + n * 0.5;
                        for (size_t k = 0; k < bins.size(); ++k)
                        {
                            const float amount = std::min(1.0f, (float) maskAt(centre, (double) k * binHz));
                            if (amount <= 0.0f)
                                continue;
                            const float binGain = 1.0f + (gain - 1.0f) * amount;
                            re[k] *= binGain;
                            im[k] *= binGain;
                        }
                    });
}

/** Scales every bin over samples [@p from, @p to) by @p gainAt(its frequency
    in Hz), a linear gain: the shared step for shaped spectral edits. */
template <typename GainAt>
bool scaleByCurve(std::vector<float>& samples, int from, int to, double sampleRate, GainAt&& gainAt)
{
    std::vector<float> gains;
    return editBand(samples, from, to, sampleRate, 0.0, sampleRate,
                    [&](int, int, std::vector<float>& re, std::vector<float>& im, const std::vector<float>& amounts)
                    {
                        if (gains.empty())
                        {
                            const int n = (int) re.size();
                            gains.resize(amounts.size());
                            for (size_t k = 0; k < gains.size(); ++k)
                                gains[k] = (float) gainAt((double) k * sampleRate / n);
                        }
                        for (size_t k = 0; k < gains.size(); ++k)
                        {
                            re[k] *= gains[k];
                            im[k] *= gains[k];
                        }
                    });
}

/** Where @p hz sits across [@p lowHz, @p highHz] by octave, 0 to 1 (clamped). */
inline double octavePosition(double hz, double lowHz, double highHz)
{
    if (hz <= lowHz || highHz <= lowHz || lowHz <= 0.0)
        return hz <= lowHz ? 0.0 : 1.0;
    return std::clamp(std::log(hz / lowHz) / std::log(highHz / lowHz), 0.0, 1.0);
}

/** Spectral EQ, Audacity's spectral parametric EQ: a bell across the band by
    octave, @p gainDb at its middle (the band's geometric centre) and none at
    its edges. */
inline bool bellBand(std::vector<float>& samples, int from, int to, double sampleRate, double lowHz, double highHz,
                     float gainDb)
{
    if (highHz <= lowHz)
        return false;

    const double low = std::max(lowHz, 1.0);
    return scaleByCurve(samples, from, to, sampleRate, [low, highHz, gainDb](double hz)
    {
        if (hz <= low || hz >= highHz)
            return 1.0;
        const double shape = 0.5 - 0.5 * std::cos(2.0 * fft::kPi * octavePosition(hz, low, highHz));
        return std::pow(10.0, gainDb * shape / 20.0);
    });
}

/** Spectral shelf, Audacity's spectral shelves: @p gainDb reached across the
    band by octave and held beyond it, above the band for a high shelf and
    below it for a low one. */
inline bool shelfBand(std::vector<float>& samples, int from, int to, double sampleRate, double lowHz, double highHz,
                      float gainDb, bool highShelf)
{
    if (highHz <= lowHz)
        return false;

    const double low = std::max(lowHz, 1.0);
    return scaleByCurve(samples, from, to, sampleRate, [low, highHz, gainDb, highShelf](double hz)
    {
        const double across = octavePosition(hz, low, highHz);
        const double shape  = 0.5 - 0.5 * std::cos(fft::kPi * (highShelf ? across : 1.0 - across));
        return std::pow(10.0, gainDb * shape / 20.0);
    });
}

/**
    Spectral repair, the spot-healing of Audition and Audacity's spectral
    tools: the band over [@p from, @p to) is rebuilt from what the same
    frequencies do just before and just after it, so a cough over a held note
    is replaced by the note going on. Each bin's level is drawn across the
    gap from its average over the @p contextFrames before to its average over
    those after (either alone if only one side has audio), a held note
    carried on through it and the rest filled with new texture (healMask).

    @p samples must hold that context either side of the selection. False,
    changing nothing, if the selection is too short or there's no context.
*/
template <typename MaskAt>
bool healMask(std::vector<float>& samples, int from, int to, double sampleRate, int contextFrames, MaskAt&& maskAt);

inline bool healBand(std::vector<float>& samples, int from, int to, double sampleRate, double lowHz, double highHz,
                     int contextFrames)
{
    if (highHz <= lowHz || sampleRate <= 0.0)
        return false;

    // The box: every window, and each bin by how far it's inside the band,
    // with a one-bin ramp at each edge.
    const double binHz = sampleRate / windowFor(std::clamp(to, 0, (int) samples.size()) - std::max(from, 0));
    return healMask(samples, from, to, sampleRate, contextFrames, [lowHz, highHz, binHz](double, double hz)
    {
        return (float) std::clamp(std::min(hz - lowHz, highHz - hz) / binHz + 0.5, 0.0, 1.0);
    });
}

/**
    Spectral repair of any shape, for the healing brush: as healBand, but how
    much of each window's bin is rebuilt is @p maskAt(the window's middle as a
    sample index into @p samples, the bin's frequency in Hz), from 0 (left as
    it is) to 1 (rebuilt). Where the mask is 0 throughout, nothing changes.

    What's rebuilt is made anew rather than turned down, so no trace of the
    cough is left under it:

    - each bin's level is drawn across the gap from its level before to its
      level after in decibels, as a fade is heard, rather than straight;
    - a held note goes on through the gap: a bin at or beside a steady peak
      in the clean audio just before it carries its phase on at the rate the
      peak was turning (a phase vocoder, the peak's neighbours locked to it),
      so the note joins up with itself rather than with the cough;
    - everything else - noise, room, breath - gets fresh random phase, made
      up for the level that overlapping random windows lose, so the gap is
      filled with more of the same texture at the same level.

    A bin without six clean windows before it to learn from (a stroke at
    the very start of the audio) keeps the phase it had, as it always did.
*/
template <typename MaskAt>
bool healMask(std::vector<float>& samples, int from, int to, double sampleRate, int contextFrames, MaskAt&& maskAt)
{
    const int size = (int) samples.size();
    from = std::clamp(from, 0, size);
    to   = std::clamp(to, from, size);

    const int  n      = windowFor(to - from);
    const auto window = detail::hann(n);
    const auto before = detail::rmsMagnitudes(samples, std::max(0, from - contextFrames), from, n, window);
    const auto after  = detail::rmsMagnitudes(samples, to, std::min(size, to + contextFrames), n, window);
    if (before.empty() && after.empty())
        return false;

    const double binHz = sampleRate / n;
    const int    hop   = n / 4;
    const int    bins  = n / 2 + 1;
    const double turn  = 2.0 * fft::kPi * hop / n; // how far bin k's own frequency turns in a hop: k * turn

    detail::HealTracker tracker(bins, turn, detail::healSeed(samples, from, to));

    // The windows before the selection's first, on the same hops, so a box
    // can carry on what came before it.
    constexpr int history = detail::HealTracker::kHistory;
    if (from - history * hop >= 0 && from - hop + n <= size)
    {
        std::vector<float> re((size_t) n), im((size_t) n);
        for (int start = from - history * hop; start < from; start += hop)
        {
            for (int i = 0; i < n; ++i)
            {
                re[(size_t) i] = samples[(size_t) (start + i)] * window[(size_t) i];
                im[(size_t) i] = 0.0f;
            }
            fft::transform(re, im, false);
            for (int k = 0; k < bins; ++k)
                tracker.clean(k, re[(size_t) k], im[(size_t) k]);
        }
    }

    std::vector<float> amounts((size_t) bins);
    return editBand(samples, from, to, sampleRate, 0.0, sampleRate,
                    [&](int frame, int frames, std::vector<float>& re, std::vector<float>& im, const std::vector<float>&)
                    {
                        const double t      = frames > 1 ? (double) frame / (double) (frames - 1) : 0.5;
                        const double centre = (double) from + (double) frame * hop + n * 0.5;

                        for (int k = 0; k < bins; ++k)
                            amounts[(size_t) k] = std::clamp((float) maskAt(centre, (double) k * binHz), 0.0f, 1.0f);

                        // Clean bins teach the tracker first, so a bin that's
                        // painted from this window on can lock to a clean
                        // peak beside it.
                        for (int k = 0; k < bins; ++k)
                            if (amounts[(size_t) k] <= 0.0f)
                                tracker.clean(k, re[(size_t) k], im[(size_t) k]);
                        tracker.startPainting(amounts);

                        for (int k = 0; k < bins; ++k)
                        {
                            const float amount = amounts[(size_t) k];
                            if (amount <= 0.0f)
                                continue;

                            const double target = before.empty() ? after[(size_t) k]
                                                : after.empty()  ? before[(size_t) k]
                                                                 : detail::decibelBlend(before[(size_t) k], after[(size_t) k], t);
                            double angle = 0.0, gain = 1.0;
                            if (! tracker.paintedPhase(k, angle, gain))
                            {
                                // Nothing to carry on: the old way, its own phase kept.
                                const double current = std::hypot((double) re[(size_t) k], (double) im[(size_t) k]);
                                angle = current > 1.0e-12 ? std::atan2((double) im[(size_t) k], (double) re[(size_t) k]) : 0.0;
                            }
                            const double rebuiltRe = target * gain * std::cos(angle);
                            const double rebuiltIm = target * gain * std::sin(angle);
                            re[(size_t) k] = (float) (re[(size_t) k] * (1.0 - amount) + rebuiltRe * amount);
                            im[(size_t) k] = (float) (im[(size_t) k] * (1.0 - amount) + rebuiltIm * amount);
                        }
                    });
}

} // namespace soundsplice::engine::spectral
