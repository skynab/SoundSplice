#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "engine/Resample.h"

namespace soundsplice::engine::stemsplit
{
/**
    Music source separation's plumbing, apart from the network itself: how a
    whole file is cut into the stretches a Demucs-type model takes, how its
    answers are put back together, and the trip to and from the rate it was
    trained at. engine/StemSeparator.cpp runs the network with ONNX Runtime;
    the tests run this with stand-ins, so it needs no model.

    It follows Demucs's own apply_model. Stretches of the model's segment
    start every three quarters of one, so each overlaps the next by a
    quarter; each is read with the audio around it, silence only past the
    file's ends; and each is weighted by a triangle, highest in its middle,
    with the weights divided out, so every sample is the weighted mean of the
    stretches that heard it and no join is a seam. The whole file is scaled
    to zero mean and unit deviation first, as Demucs's separate does, and the
    stems scaled back after. No random time shifts: the same file always
    gives the same stems.
*/

/** The rate HTDemucs and its kin hear at. */
inline constexpr double kModelRate = 44100.0;

/** HTDemucs's segment: 7.8 seconds at 44.1 kHz. */
inline constexpr int kDefaultSegment = 343980;

/** Planar audio: a vector per channel, all the same length. */
using Channels = std::vector<std::vector<float>>;

/** The network, on one stretch: @p input is two channels of the segment's
    frames, planar (all of the left, then all of the right); @p output, which
    it sizes, gets every stem's two channels, planar, stem after stem.
    Returns false, with why in @p error, if it fails. */
using Runner = std::function<bool(const std::vector<float>& input, std::vector<float>& output, std::string& error)>;

struct Separated
{
    bool                  ok = false;
    std::string           error;
    std::vector<Channels> stems; // each two channels, the input's length
};

/** Where the stretches of a file of @p frames start: every three quarters of
    a @p segment from 0 while inside it. */
inline std::vector<std::int64_t> segmentStarts(std::int64_t frames, int segment)
{
    std::vector<std::int64_t> starts;
    const auto stride = std::max<std::int64_t>(1, (std::int64_t) (0.75 * segment));
    for (std::int64_t at = 0; at < frames; at += stride)
        starts.push_back(at);
    return starts;
}

/** Demucs's triangle over a segment: rising from near 0 to 1 at its middle
    and back down, never quite reaching 0, so every sample has some weight. */
inline std::vector<float> segmentWeights(int segment)
{
    std::vector<float> weights((std::size_t) std::max(segment, 0));
    const int    half = segment / 2;
    const double top  = (double) std::max(half, segment - half);
    for (int i = 0; i < segment; ++i)
        weights[(std::size_t) i] = (float) ((i < half ? i + 1 : segment - i) / top);
    return weights;
}

/** Separates two channels at the model's rate, as they are (no scaling):
    the stretches, the network on each, and the weighted overlap-add.
    @p progress is told 0-1 and returns false to stop. */
inline Separated separateStereo(const std::vector<float>& left, const std::vector<float>& right, int segment, const Runner& run,
                                const std::function<bool(double)>& progress = {})
{
    Separated result;
    const auto frames = (std::int64_t) std::min(left.size(), right.size());
    if (frames == 0 || segment <= 0)
    {
        result.error = "Nothing to separate";
        return result;
    }

    const auto starts  = segmentStarts(frames, segment);
    const auto weights = segmentWeights(segment);
    std::vector<float> total((std::size_t) frames, 0.0f); // the weights each sample got
    std::vector<float> input((std::size_t) segment * 2), output;
    const auto         perStem = (std::size_t) segment * 2;

    for (std::size_t n = 0; n < starts.size(); ++n)
    {
        if (progress && ! progress((double) n / (double) starts.size()))
        {
            result.error = "Stopped";
            return result;
        }

        // A stretch shorter than a segment (the last) sits in the middle of
        // the one the model hears, the audio before it filling the rest.
        const auto offset = starts[n];
        const int  length = (int) std::min<std::int64_t>(segment, frames - offset);
        const int  shift  = (segment - length) / 2;
        const auto from   = offset - shift;
        for (int i = 0; i < segment; ++i)
        {
            const auto at     = from + i;
            const bool inside = at >= 0 && at < frames;
            input[(std::size_t) i]           = inside ? left[(std::size_t) at] : 0.0f;
            input[(std::size_t) (segment + i)] = inside ? right[(std::size_t) at] : 0.0f;
        }

        std::string error;
        if (! run(input, output, error))
        {
            result.error = error.empty() ? "The model failed" : error;
            return result;
        }
        if (output.empty() || output.size() % perStem != 0)
        {
            result.error = "The model gave " + std::to_string(output.size()) + " values, not stems of two channels of "
                         + std::to_string(segment) + " frames";
            return result;
        }

        const auto stems = output.size() / perStem;
        if (result.stems.empty())
            result.stems.assign(stems, Channels(2, std::vector<float>((std::size_t) frames, 0.0f)));
        else if (result.stems.size() != stems)
        {
            result.error = "The model gave a different number of stems from one stretch to the next";
            return result;
        }

        for (std::size_t s = 0; s < stems; ++s)
            for (std::size_t ch = 0; ch < 2; ++ch)
            {
                const float* source = output.data() + s * perStem + ch * (std::size_t) segment + (std::size_t) shift;
                float*       target = result.stems[s][ch].data() + offset;
                for (int i = 0; i < length; ++i)
                    target[i] += weights[(std::size_t) i] * source[i];
            }
        for (int i = 0; i < length; ++i)
            total[(std::size_t) (offset + i)] += weights[(std::size_t) i];
    }

    for (auto& stem : result.stems)
        for (auto& channel : stem)
            for (std::size_t i = 0; i < channel.size(); ++i)
                channel[i] /= total[i];

    if (progress)
        progress(1.0);
    result.ok = true;
    return result;
}

/** Separates @p audio (one or more channels at @p sampleRate) into stems,
    each the same length, rate and channel count as it - a mono file gives
    mono stems, more than two channels the first two's - so a stem lines up
    sample for sample with the audio it came from. */
inline Separated separate(const Channels& audio, double sampleRate, int segment, const Runner& run,
                          const std::function<bool(double)>& progress = {})
{
    Separated result;
    if (audio.empty() || audio[0].empty() || sampleRate <= 0.0)
    {
        result.error = "Nothing to separate";
        return result;
    }
    const auto frames = audio[0].size();
    const bool mono   = audio.size() == 1;

    // Two channels at the model's rate: mono heard as both.
    std::vector<float> left  = audio[0];
    std::vector<float> right = mono ? audio[0] : audio[1];
    const bool resample = std::abs(sampleRate - kModelRate) > 0.5;
    if (resample)
    {
        const Resampler toModel(sampleRate, kModelRate);
        left  = toModel.processAll(left);
        right = toModel.processAll(right);
    }

    // Zero mean and unit deviation over the whole file, measured on the two
    // channels' mean, as Demucs's separate does. The mean comes back shared
    // among the stems, so they still add up to the original.
    double sum = 0.0, squares = 0.0;
    for (std::size_t i = 0; i < left.size(); ++i)
    {
        const double m = 0.5 * ((double) left[i] + (double) right[i]);
        sum += m;
        squares += m * m;
    }
    const double count     = (double) left.size();
    const double mean      = sum / count;
    const double deviation = std::sqrt(std::max(0.0, squares / count - mean * mean));
    const double scale     = deviation > 1.0e-8 ? deviation : 1.0;
    for (std::size_t i = 0; i < left.size(); ++i)
    {
        left[i]  = (float) (((double) left[i] - mean) / scale);
        right[i] = (float) (((double) right[i] - mean) / scale);
    }

    result = separateStereo(left, right, segment, run, progress);
    if (! result.ok)
        return result;

    const double share = mean / (double) result.stems.size();
    const Resampler fromModel(kModelRate, sampleRate);
    for (auto& stem : result.stems)
    {
        for (auto& channel : stem)
        {
            for (auto& sample : channel)
                sample = (float) ((double) sample * scale + share);
            if (resample)
                channel = fromModel.processAll(channel);
            channel.resize(frames, 0.0f);
        }
        if (mono)
        {
            for (std::size_t i = 0; i < frames; ++i)
                stem[0][i] = 0.5f * (stem[0][i] + stem[1][i]);
            stem.resize(1);
        }
    }
    return result;
}

/** Folds every stem but the vocals into one, "Instrumental": karaoke, a
    remix's bed, music out from under speech. Leaves @p stems and @p names
    alone, and returns false, when no stem is called "Vocals" or there's
    nothing else to fold. */
inline bool vocalsAndInstrumental(std::vector<Channels>& stems, std::vector<std::string>& names)
{
    const auto vocals = std::find(names.begin(), names.end(), "Vocals");
    if (vocals == names.end() || stems.size() != names.size() || stems.size() < 2)
        return false;

    const auto keep = (std::size_t) (vocals - names.begin());
    Channels   instrumental;
    for (std::size_t s = 0; s < stems.size(); ++s)
    {
        if (s == keep)
            continue;
        if (instrumental.empty())
            instrumental = stems[s];
        else
            for (std::size_t ch = 0; ch < instrumental.size() && ch < stems[s].size(); ++ch)
                for (std::size_t i = 0; i < instrumental[ch].size() && i < stems[s][ch].size(); ++i)
                    instrumental[ch][i] += stems[s][ch][i];
    }
    std::vector<Channels> two;
    two.push_back(std::move(stems[keep]));
    two.push_back(std::move(instrumental));
    stems = std::move(two);
    names = { "Vocals", "Instrumental" };
    return true;
}

/** What to call a model's stems, in its output's order: what the model
    says (@p declared, a list like "drums,bass,other,vocals" from its
    metadata) when it names as many as it gives, otherwise HTDemucs's order
    for four (and six, with guitar and piano), otherwise numbers. */
inline std::vector<std::string> stemNames(int count, const std::string& declared = {})
{
    std::vector<std::string> names;
    std::string              word;
    const auto flush = [&]
    {
        if (! word.empty())
        {
            word[0] = (char) std::toupper((unsigned char) word[0]);
            names.push_back(word);
            word.clear();
        }
    };
    for (const char c : declared)
    {
        if (std::isalnum((unsigned char) c) || c == '_' || c == '-')
            word += (char) std::tolower((unsigned char) c);
        else
            flush();
    }
    flush();
    if ((int) names.size() == count)
        return names;

    if (count == 4)
        return { "Drums", "Bass", "Other", "Vocals" };
    if (count == 6)
        return { "Drums", "Bass", "Other", "Vocals", "Guitar", "Piano" };
    names.clear();
    for (int i = 0; i < count; ++i)
        names.push_back("Stem " + std::to_string(i + 1));
    return names;
}

} // namespace soundsplice::engine::stemsplit
