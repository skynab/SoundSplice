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

namespace detail
{
    /** Two channels at the model's rate, frames [@p first, @p end) of the
        whole, into @p left and @p right, which it sizes; silence outside
        the file. False if they can't be had. */
    using ModelSource = std::function<bool(std::int64_t first, std::int64_t end, std::vector<float>& left, std::vector<float>& right)>;

    /** The overlap-add over a file of @p frames at the model's rate, giving
        the finished stems of any stretch of it asked for: the network on
        every stretch that covers it, each weighted by its triangle, the
        weights divided out. Stretches asked for in order, as a file is
        worked through a block at a time; the last few the network ran on
        are kept, so the one across a block's edge runs once. Every sample
        comes out as it would from the whole file at once: the same
        stretches, the same weights, added in the same order. */
    class OverlapAdd
    {
    public:
        OverlapAdd(std::int64_t frames, int segment, ModelSource source, Runner run, std::function<bool(double)> progress)
            : frames_(frames), segment_(segment), stride_(std::max<std::int64_t>(1, (std::int64_t) (0.75 * segment))),
              weights_(segmentWeights(segment)), source_(std::move(source)), run_(std::move(run)), progress_(std::move(progress))
        {
            stretches_ = frames_ <= 0 ? 0 : (frames_ + stride_ - 1) / stride_;
        }

        std::int64_t stretches() const noexcept { return stretches_; }
        std::size_t  stemCount() const noexcept { return stemCount_; }

        /** The stems of frames [@p first, @p end), each two channels, into
            @p out. False, with why in @p error, if the network fails or
            progress says to stop ("Stopped"). */
        bool stems(std::int64_t first, std::int64_t end, std::vector<Channels>& out, std::string& error)
        {
            first = std::max<std::int64_t>(first, 0);
            end   = std::min(end, frames_);
            const auto count = (std::size_t) std::max<std::int64_t>(0, end - first);
            std::vector<float> total(count, 0.0f);
            out.clear();

            // Every stretch that reaches into [first, end), in order.
            const auto from = std::max<std::int64_t>(0, (first - segment_) / stride_);
            for (std::int64_t n = from; n < stretches_ && n * stride_ < end; ++n)
            {
                const auto offset = n * stride_;
                const int  length = (int) std::min<std::int64_t>(segment_, frames_ - offset);
                if (offset + length <= first)
                    continue;

                const std::vector<float>* output = stretch(n, error);
                if (output == nullptr)
                    return false;
                if (out.empty())
                    out.assign(stemCount_, Channels(2, std::vector<float>(count, 0.0f)));

                const int  shift   = (segment_ - length) / 2;
                const auto perStem = (std::size_t) segment_ * 2;
                const auto lo      = std::max<std::int64_t>(first, offset);
                const auto hi      = std::min<std::int64_t>(end, offset + length);
                for (std::size_t s = 0; s < stemCount_; ++s)
                    for (std::size_t ch = 0; ch < 2; ++ch)
                    {
                        const float* source = output->data() + s * perStem + ch * (std::size_t) segment_ + (std::size_t) shift;
                        float*       target = out[s][ch].data();
                        for (auto at = lo; at < hi; ++at)
                            target[at - first] += weights_[(std::size_t) (at - offset)] * source[at - offset];
                    }
                for (auto at = lo; at < hi; ++at)
                    total[(std::size_t) (at - first)] += weights_[(std::size_t) (at - offset)];
            }

            for (auto& stem : out)
                for (auto& channel : stem)
                    for (std::size_t i = 0; i < count; ++i)
                        channel[i] /= total[i];
            return true;
        }

    private:
        /** The network's answer for stretch @p n: kept from before, or run. */
        const std::vector<float>* stretch(std::int64_t n, std::string& error)
        {
            for (const auto& kept : kept_)
                if (kept.first == n)
                    return &kept.second;

            if (progress_ && ! progress_((double) n / (double) stretches_))
            {
                error = "Stopped";
                return nullptr;
            }

            // A stretch shorter than a segment (the last) sits in the middle
            // of the one the model hears, the audio before it filling the rest.
            const auto offset = n * stride_;
            const int  length = (int) std::min<std::int64_t>(segment_, frames_ - offset);
            const auto from   = offset - (segment_ - length) / 2;
            std::vector<float> left, right;
            if (! source_(from, from + segment_, left, right))
            {
                error = "Could not read the audio to separate";
                return nullptr;
            }
            input_.resize((std::size_t) segment_ * 2);
            std::copy(left.begin(), left.end(), input_.begin());
            std::copy(right.begin(), right.end(), input_.begin() + segment_);

            std::vector<float> output;
            if (! run_(input_, output, error))
            {
                if (error.empty())
                    error = "The model failed";
                return nullptr;
            }
            const auto perStem = (std::size_t) segment_ * 2;
            if (output.empty() || output.size() % perStem != 0)
            {
                error = "The model gave " + std::to_string(output.size()) + " values, not stems of two channels of "
                      + std::to_string(segment_) + " frames";
                return nullptr;
            }
            const auto stems = output.size() / perStem;
            if (stemCount_ == 0)
                stemCount_ = stems;
            else if (stems != stemCount_)
            {
                error = "The model gave a different number of stems from one stretch to the next";
                return nullptr;
            }

            if (kept_.size() == 3)
                kept_.erase(kept_.begin());
            kept_.emplace_back(n, std::move(output));
            return &kept_.back().second;
        }

        std::int64_t                                           frames_;
        int                                                    segment_;
        std::int64_t                                           stride_, stretches_ = 0;
        std::vector<float>                                     weights_, input_;
        ModelSource                                            source_;
        Runner                                                 run_;
        std::function<bool(double)>                            progress_;
        std::size_t                                            stemCount_ = 0;
        std::vector<std::pair<std::int64_t, std::vector<float>>> kept_;
    };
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

    const detail::ModelSource source = [&left, &right, frames](std::int64_t first, std::int64_t end, std::vector<float>& l,
                                                              std::vector<float>& r)
    {
        l.assign((std::size_t) (end - first), 0.0f);
        r.assign((std::size_t) (end - first), 0.0f);
        for (auto at = std::max<std::int64_t>(first, 0); at < std::min(end, frames); ++at)
        {
            l[(std::size_t) (at - first)] = left[(std::size_t) at];
            r[(std::size_t) (at - first)] = right[(std::size_t) at];
        }
        return true;
    };
    detail::OverlapAdd overlap(frames, segment, source, run, progress);
    if (! overlap.stems(0, frames, result.stems, result.error))
        return result;
    if (progress)
        progress(1.0);
    result.ok = true;
    return result;
}

/** Where separateStream's audio comes from: @p count frames from frame
    @p first of the input, planar, into @p out (as many channels as it
    has; it sizes them). False if they can't be read. */
using Source = std::function<bool(std::int64_t first, int count, Channels& out)>;

/** Where the stems go, a block at a time and in order: each stem's
    channels (as many as the input, up to two), every one the block's
    length. False to stop. */
using Sink = std::function<bool(const std::vector<Channels>& stems)>;

struct Streamed
{
    bool        ok = false;
    std::string error;
    std::size_t stems = 0; // how many the model gave
};

/** Separates @p frames of @p channels at @p sampleRate, read from @p source
    and given to @p sink a block at a time, so a file of any length takes
    the memory of about @p blockStretches stretches (16 is a minute and a
    half). What comes out is what separating it whole would give: the
    scaling is measured over the whole file first, the overlap-add is the
    same, and the resampling either way is computed from the audio around
    each block. Each stem has the input's length, rate and channels - a mono
    file gives mono stems, more than two channels the first two's - so it
    lines up sample for sample with the audio it came from. */
inline Streamed separateStream(const Source& source, std::int64_t frames, int channels, double sampleRate, int segment,
                               const Runner& run, const Sink& sink, const std::function<bool(double)>& progress = {},
                               int blockStretches = 16)
{
    Streamed result;
    if (frames <= 0 || channels <= 0 || sampleRate <= 0.0 || segment <= 0)
    {
        result.error = "Nothing to separate";
        return result;
    }
    const bool         mono        = channels == 1;
    const bool         resample    = std::abs(sampleRate - kModelRate) > 0.5;
    const Resampler    toModel(sampleRate, kModelRate), fromModel(kModelRate, sampleRate);
    const std::int64_t modelFrames = resample ? toModel.outputLength(frames) : frames;
    const std::int64_t backFrames  = resample ? fromModel.outputLength(modelFrames) : frames; // the rest is silence

    // Two channels at the model's rate, as they are: mono heard as both.
    std::string readError;
    const auto  modelAudio = [&](std::int64_t first, std::int64_t end, std::vector<float>& left, std::vector<float>& right)
    {
        const auto count = (std::size_t) std::max<std::int64_t>(0, end - first);
        left.assign(count, 0.0f);
        right.assign(count, 0.0f);
        std::int64_t inFirst = first, inEnd = end;
        if (resample)
            toModel.inputRangeFor(first, (int) count, inFirst, inEnd);
        inFirst = std::max<std::int64_t>(inFirst, 0);
        inEnd   = std::min(inEnd, frames);
        if (inEnd <= inFirst || count == 0)
            return true;

        Channels in;
        if (! source(inFirst, (int) (inEnd - inFirst), in) || in.empty())
            return false;
        const auto& l = in[0];
        const auto& r = in.size() > 1 ? in[1] : in[0];
        const auto  held = (std::int64_t) std::min(l.size(), r.size());
        if (resample)
        {
            toModel.process(l.data(), inFirst, (int) held, frames, first, (int) count, left.data());
            toModel.process(r.data(), inFirst, (int) held, frames, first, (int) count, right.data());
            for (std::size_t i = 0; i < count; ++i) // past the file's ends is silence, not the filter's ringing
                if (const auto at = first + (std::int64_t) i; at < 0 || at >= modelFrames)
                    left[i] = right[i] = 0.0f;
        }
        else
            for (auto at = inFirst; at < inFirst + held; ++at)
                if (at >= first && at < end)
                {
                    left[(std::size_t) (at - first)]  = l[(std::size_t) (at - inFirst)];
                    right[(std::size_t) (at - first)] = r[(std::size_t) (at - inFirst)];
                }
        return true;
    };

    // A block at a time, cut at the stretches' starts.
    const auto blockModel = std::max<std::int64_t>(1, (std::int64_t) std::max(1, blockStretches)
                                                          * std::max<std::int64_t>(1, (std::int64_t) (0.75 * segment)));

    // Zero mean and unit deviation over the whole file, measured on the two
    // channels' mean, as Demucs's separate does: a first pass, a block at a
    // time. The mean comes back shared among the stems, so they still add
    // up to the original.
    double sum = 0.0, squares = 0.0;
    {
        std::vector<float> left, right;
        for (std::int64_t at = 0; at < modelFrames; at += blockModel)
        {
            if (! modelAudio(at, std::min(modelFrames, at + blockModel), left, right))
            {
                result.error = "Could not read the audio to separate";
                return result;
            }
            for (std::size_t i = 0; i < left.size(); ++i)
            {
                const double m = 0.5 * ((double) left[i] + (double) right[i]);
                sum += m;
                squares += m * m;
            }
        }
    }
    const double count     = (double) modelFrames;
    const double mean      = sum / count;
    const double deviation = std::sqrt(std::max(0.0, squares / count - mean * mean));
    const double scale     = deviation > 1.0e-8 ? deviation : 1.0;

    // What the network hears: scaled, and silence (not scaled silence) past
    // the file's ends.
    const detail::ModelSource scaled = [&](std::int64_t first, std::int64_t end, std::vector<float>& left, std::vector<float>& right)
    {
        if (! modelAudio(first, end, left, right))
            return false;
        for (auto at = std::max<std::int64_t>(first, 0); at < std::min(end, modelFrames); ++at)
        {
            const auto i = (std::size_t) (at - first);
            left[i]  = (float) (((double) left[i] - mean) / scale);
            right[i] = (float) (((double) right[i] - mean) / scale);
        }
        return true;
    };
    detail::OverlapAdd overlap(modelFrames, segment, scaled, run, progress);

    std::vector<Channels> modelStems, block;
    for (std::int64_t modelAt = 0, outAt = 0; outAt < frames; modelAt += blockModel)
    {
        const auto modelEnd = std::min(modelFrames, modelAt + blockModel);
        const auto outEnd   = modelEnd >= modelFrames ? frames
                                                      : std::min(frames, resample ? (std::int64_t) std::llround((double) modelEnd / fromModel.ratio()) : modelEnd);
        const int  outCount = (int) (outEnd - outAt);
        if (outCount <= 0)
            continue;

        // The model frames the block's samples are made from.
        std::int64_t needFirst = outAt, needEnd = outEnd;
        if (resample)
            fromModel.inputRangeFor(outAt, outCount, needFirst, needEnd);
        needFirst = std::max<std::int64_t>(needFirst, 0);
        needEnd   = std::min(needEnd, modelFrames);
        if (! overlap.stems(needFirst, needEnd, modelStems, result.error))
            return result;

        const double share = mean / (double) std::max<std::size_t>(1, overlap.stemCount());
        block.assign(modelStems.size(), Channels());
        for (std::size_t s = 0; s < modelStems.size(); ++s)
        {
            auto& stem = block[s];
            stem.assign(2, std::vector<float>((std::size_t) outCount, 0.0f));
            for (std::size_t ch = 0; ch < 2; ++ch)
            {
                auto& model = modelStems[s][ch];
                for (auto& sample : model)
                    sample = (float) ((double) sample * scale + share);
                if (resample)
                {
                    const int made = (int) std::max<std::int64_t>(0, std::min(outEnd, backFrames) - outAt);
                    fromModel.process(model.data(), needFirst, (int) model.size(), modelFrames, outAt, made, stem[ch].data());
                }
                else
                    std::copy(model.begin(), model.begin() + outCount, stem[ch].begin());
            }
            if (mono)
            {
                for (int i = 0; i < outCount; ++i)
                    stem[0][(std::size_t) i] = 0.5f * (stem[0][(std::size_t) i] + stem[1][(std::size_t) i]);
                stem.resize(1);
            }
        }
        if (! sink(block))
        {
            result.error = "Stopped";
            return result;
        }
        outAt = outEnd;
    }

    if (progress)
        progress(1.0);
    result.stems = overlap.stemCount();
    result.ok    = true;
    return result;
}

/** Separates @p audio (one or more channels at @p sampleRate) into stems
    held in memory, as separateStream does a block at a time. */
inline Separated separate(const Channels& audio, double sampleRate, int segment, const Runner& run,
                          const std::function<bool(double)>& progress = {})
{
    Separated result;
    if (audio.empty() || audio[0].empty() || sampleRate <= 0.0)
    {
        result.error = "Nothing to separate";
        return result;
    }
    const auto   frames   = (std::int64_t) audio[0].size();
    const Source source   = [&audio](std::int64_t first, int count, Channels& out)
    {
        out.assign(audio.size(), std::vector<float>((std::size_t) count, 0.0f));
        for (std::size_t ch = 0; ch < audio.size(); ++ch)
            for (int i = 0; i < count; ++i)
                if (const auto at = first + i; at >= 0 && at < (std::int64_t) audio[ch].size())
                    out[ch][(std::size_t) i] = audio[ch][(std::size_t) at];
        return true;
    };
    const Sink sink = [&result](const std::vector<Channels>& block)
    {
        if (result.stems.empty())
            result.stems.assign(block.size(), Channels(block.empty() ? 0 : block[0].size()));
        for (std::size_t s = 0; s < block.size(); ++s)
            for (std::size_t ch = 0; ch < block[s].size(); ++ch)
                result.stems[s][ch].insert(result.stems[s][ch].end(), block[s][ch].begin(), block[s][ch].end());
        return true;
    };
    const auto streamed = separateStream(source, frames, (int) audio.size(), sampleRate, segment, run, sink, progress);
    result.ok    = streamed.ok;
    result.error = streamed.error;
    if (! result.ok)
        result.stems.clear();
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
