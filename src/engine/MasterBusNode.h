#pragma once

#include <atomic>
#include <cmath>

#include "engine/Loudness.h"
#include "engine/Node.h"
#include "engine/SpeakerLayout.h"
#include "engine/StereoScope.h"

namespace soundsplice::engine
{
/**
    The master bus: applies a smoothed output gain and measures per-channel peak
    for the meters, loudness (engine/Loudness.h) for the loudness meter, and
    the two channels' correlation and recent samples for the stereo scope.
    Readings are published into atomics that the UI reads on a timer
    (continuous level readout → atomics, not the command FIFO).

    Loudness is measured only on what reaches the device: an offline render
    runs through here too, and an export shouldn't count as listening.

    A mix wider than stereo (setLayout) is metered on two bars, each channel
    on the side it's heard on, and measured for loudness on every channel
    with BS.1770's weights; the scope and correlation stay on the front pair.
*/
class MasterBusNode final : public Node
{
public:
    /** The mix's speakers. Message thread, before prepare, with the audio
        thread stopped. */
    void setLayout(const juce::AudioChannelSet& layout)
    {
        meterSides_       = speakers::meterSides(layout);
        loudnessChannels_ = layout.size() > 2 ? juce::jmin(layout.size(), speakers::kMaxMixChannels) : 2;
        loudnessWeights_  = layout.size() > 2 ? speakers::loudnessWeights(layout) : std::vector<double> {};
    }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        gain_.reset(sampleRate, 0.02);
        correlationMeter_.prepare(sampleRate);

        // Every export re-prepares the engine, twice; only a new rate (or a
        // new mix format) should throw away the integrated loudness measured
        // so far.
        if (! loudness_.isPrepared() || loudness_.sampleRate() != sampleRate
            || loudness_.channels() != loudnessChannels_)
        {
            loudness_.prepare(sampleRate, loudnessChannels_);
            loudness_.setChannelWeights(loudnessWeights_);
            publishLoudness(true);
        }
    }

    /** Asks the audio thread to start the loudness measurement afresh. */
    void resetLoudness() noexcept { loudnessResetRequested_.store(true, std::memory_order_relaxed); }

    /** Read by the UI thread. */
    LiveLoudness loudness() const noexcept
    {
        LiveLoudness out;
        out.momentaryLufs   = momentary_.load(std::memory_order_relaxed);
        out.shortTermLufs   = shortTerm_.load(std::memory_order_relaxed);
        out.integratedLufs  = integrated_.load(std::memory_order_relaxed);
        out.loudnessRangeLu = range_.load(std::memory_order_relaxed);
        out.truePeakDb      = truePeak_.load(std::memory_order_relaxed);
        return out;
    }

    void setGainDb(float db) noexcept { gainDb_ = db; }

    /** Read by the UI thread: -1 to +1 (see engine/StereoScope.h). */
    double correlation() const noexcept { return correlation_.load(std::memory_order_relaxed); }

    /** Read by the UI thread: the recent sample pairs, oldest first. */
    void scope(std::vector<std::pair<float, float>>& out) const { scope_.copy(out); }

    /** Read by the UI thread. */
    float peak(int channel) const noexcept
    {
        return (channel >= 0 && channel < 2)
            ? channelPeak_[channel].load(std::memory_order_relaxed)
            : 0.0f;
    }

    void process(juce::AudioBuffer<float>& buffer, const ProcessContext& context) override
    {
        gain_.setTargetValue(juce::Decibels::decibelsToGain(gainDb_));

        const int numSamples  = buffer.getNumSamples();
        const int numChannels = buffer.getNumChannels();

        for (int i = 0; i < numSamples; ++i)
        {
            const float g = gain_.getNextValue();
            for (int ch = 0; ch < numChannels; ++ch)
                buffer.getWritePointer(ch)[i] *= g;
        }

        float peaks[2] { 0.0f, 0.0f };
        for (int ch = 0; ch < numChannels && ch < speakers::kMaxMixChannels; ++ch)
        {
            float peak = 0.0f;
            const float* data = buffer.getReadPointer(ch);
            for (int i = 0; i < numSamples; ++i)
                peak = std::max(peak, std::abs(data[i]));

            const auto side = meterSides_[(size_t) ch];
            if (side & 1) peaks[0] = std::max(peaks[0], peak);
            if (side & 2) peaks[1] = std::max(peaks[1], peak);
        }
        for (int ch = 0; ch < juce::jmin(numChannels, 2); ++ch)
            channelPeak_[ch].store(peaks[ch], std::memory_order_relaxed);

        if (! context.offline && numChannels > 0 && loudness_.isPrepared())
        {
            const bool reset = loudnessResetRequested_.exchange(false, std::memory_order_relaxed);
            if (reset)
                loudness_.reset();

            const float* channels[2] { buffer.getReadPointer(0), buffer.getReadPointer(juce::jmin(1, numChannels - 1)) };
            const auto   hops = loudness_.hopCount();
            if (loudnessChannels_ > 2)
                loudness_.process(buffer.getArrayOfReadPointers(), juce::jmin(numChannels, loudnessChannels_), numSamples);
            else
                loudness_.process(channels, 2, numSamples);
            publishLoudness(reset || loudness_.hopCount() != hops);

            correlationMeter_.process(channels[0], channels[1], numSamples);
            correlation_.store(correlationMeter_.correlation(), std::memory_order_relaxed);
            scope_.push(channels[0], channels[1], numSamples);
        }
    }

private:
    /** The integrated loudness and range take a pass over their histograms,
        so they're only worked out again when another 100 ms has gone by. */
    void publishLoudness(bool includingIntegrated) noexcept
    {
        momentary_.store(loudness_.momentaryLufs(), std::memory_order_relaxed);
        shortTerm_.store(loudness_.shortTermLufs(), std::memory_order_relaxed);
        truePeak_.store(loudness_.truePeakDb(), std::memory_order_relaxed);
        if (includingIntegrated)
        {
            integrated_.store(loudness_.integratedLufs(), std::memory_order_relaxed);
            range_.store(loudness_.loudnessRangeLu(), std::memory_order_relaxed);
        }
    }

    LoudnessMeter       loudness_;
    std::atomic<bool>   loudnessResetRequested_ { false };
    std::atomic<double> momentary_ { LoudnessMeter::kSilence };
    std::atomic<double> shortTerm_ { LoudnessMeter::kSilence };
    std::atomic<double> integrated_ { LoudnessMeter::kSilence };
    std::atomic<double> range_ { 0.0 };
    std::atomic<double> truePeak_ { LoudnessMeter::kSilence };

    PhaseCorrelation    correlationMeter_;
    std::atomic<double> correlation_ { 0.0 };
    ScopeRing           scope_;

    float gainDb_ = 0.0f;
    juce::LinearSmoothedValue<float> gain_ { 1.0f };
    std::atomic<float> channelPeak_[2] {};

    // The mix's speakers, from setLayout.
    std::array<std::uint8_t, speakers::kMaxMixChannels> meterSides_ { 1, 2, 3, 3, 3, 3, 3, 3 };
    int                                                 loudnessChannels_ = 2;
    std::vector<double>                                 loudnessWeights_;
};

} // namespace soundsplice::engine
