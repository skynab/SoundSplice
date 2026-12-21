#pragma once

#include <array>
#include <atomic>
#include <cmath>

#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/AudioFilePlayerNode.h"
#include "engine/AutomationCurve.h"
#include "engine/ClipRouting.h"
#include "engine/EffectChain.h"
#include "engine/MixRouting.h"
#include "engine/ProcessContext.h"
#include "engine/SpeakerLayout.h"

namespace soundsplice::engine
{
/** Sets every automated effect parameter in @p chain to its value at
    @p beat. Audio thread, once per block before the chain runs: the values
    step per block rather than ramping across it, which at a normal block
    size is finer than any knob is turned. A curve whose slot now holds
    another kind of effect is skipped. */
inline void applyEffectAutomation(EffectChain& chain, const TrackAutomation& automation, double beat) noexcept
{
    for (const auto& lane : automation.effects)
    {
        auto* node = chain.nodeAt((size_t) lane.slot);
        if (node != nullptr && node->kind() == lane.kind && ! lane.curve.empty())
            node->setParam(lane.paramId, lane.curve.valueAt(beat, 0.0f));
    }
}

/** What a track needs to know of the mix it renders into (MixerTrack::
    prepare): how many channels, which meter bar each shows on, where each
    speaker is around the listener, which is the LFE, and an ambisonic mix's
    order. Its own struct rather than MixerTrack's: GCC and Clang won't take
    a nested one's member defaults in the enclosing class's default arguments. */
struct MixShape
{
    int                                                 channels = 2;
    std::array<std::uint8_t, speakers::kMaxMixChannels> sides { 1, 2, 3, 3, 3, 3, 3, 3 };
    std::array<float, speakers::kMaxMixChannels>        angles = speakers::ringAngles(juce::AudioChannelSet::stereo());
    int                                                 lfe = -1;
    int                                                 ambisonicOrder = 0;

    static MixShape of(const juce::AudioChannelSet& layout)
    {
        MixShape shape;
        shape.channels       = juce::jlimit(1, speakers::kMaxMixChannels, layout.size());
        shape.sides          = speakers::meterSides(layout);
        shape.angles         = speakers::ringAngles(layout);
        shape.lfe            = layout.getChannelIndexForType(juce::AudioChannelSet::LFE);
        shape.ambisonicOrder = juce::jmax(0, layout.getAmbisonicOrder());
        return shape;
    }
};

/**
    One mixer channel: an audio-clip player, or for a bus what reaches its
    input, through the track's effects and into its gain, pan, mute, solo and
    post-gain peak metering.

    Tracks live in a fixed, pre-allocated pool inside the engine, so
    activating/deactivating a track is just an atomic flag — there is no real-time
    graph surgery. To apply per-track gain the clips render into a scratch buffer
    which is then summed into the mix. The same render() is used by the live
    engine and the offline renderer, so the offline bounce genuinely exercises
    this path (gain included).

    Solo is resolved by the caller: it passes in whether *any* track in the pool
    is currently soloed (a single scan of atomics, done once per block), and this
    track goes silent if it's muted, or if some other track is soloed and this one
    isn't — the standard "solo overrides, mute always wins" behaviour.
*/
struct MixerTrack
{
    /** Where one block of this track goes (see renderRouted): its output -
        the master or a bus's input, or nowhere - and its sends, and whether
        mute and solo leave it audible, and how far to delay it. */
    struct Destinations
    {
        juce::AudioBuffer<float>*                                      output = nullptr;
        std::array<juce::AudioBuffer<float>*, mixrouting::kMaxSends>  sends {};
        std::array<float, mixrouting::kMaxSends>                       sendGains {};
        std::array<bool, mixrouting::kMaxSends>                        sendPreFader {};
        int                                                            sendCount = 0;
        bool                                                           audible   = true;
        int                                                            delay     = 0;

        // Sidechains: which effect slots listen to which buffers this block.
        std::array<int, mixrouting::kMaxKeys>                          keySlots {};
        std::array<const juce::AudioBuffer<float>*, mixrouting::kMaxKeys> keys {};
        int                                                            keyCount = 0;

        // Whether another track listens to this one: if so its output is kept
        // in keyOutput for them.
        bool                                                           keepKey = false;

        // A stem of a track of its own channel count: its own channels into
        // output, as they are, rather than mapped into the mix's.
        bool                                                           inPlace = false;

        // A track panned around rendered as an ADM object: its source, as it
        // leaves its fader, into objectOutput's channels from objectChannel,
        // in place of being panned into output. Its sends are as ever.
        juce::AudioBuffer<float>*                                      objectOutput  = nullptr;
        int                                                            objectChannel = 0;
    };

    AudioFilePlayerNode      audioPlayer;

    // This track's insert chain, applied to its own output before the fader.
    // Owned by the audio thread and replaced whole; see setEffectChain.
    EffectChain*                     effectChain_ = nullptr;
    rt::SpscRingBuffer<EffectChain*> effectChainInbox_   { 8 };
    rt::SpscRingBuffer<EffectChain*> effectChainReclaim_ { 16 };
    std::atomic<bool>        active      { false };
    std::atomic<bool>        muted       { false };
    std::atomic<bool>        solo        { false };

    std::atomic<float>       gainDb      { 0.0f };
    std::atomic<float>       pan         { 0.0f }; // -1 = hard left, 0 = centre, +1 = hard right

    // The pair of the mix's channels pan moves the track between: the front
    // left and right, or in a mix wider than stereo the pair its speakers
    // are (TrackSpeakers). -1 for a track on one speaker, which pan leaves.
    std::atomic<int>         panFirst    { 0 };
    std::atomic<int>         panSecond   { 1 };

    // Panned around a surround mix (TrackSpeakers::Panned): the track's
    // audio is a mono or stereo source in scratch's first channels, placed
    // after its fader at panAngle degrees on the mix's ring of speakers
    // (0 ahead, negative left, 180 behind), a stereo one's two channels
    // panWidth degrees apart, with panLfe of it sent to the LFE as well.
    // Pan, which balances a pair, doesn't apply.
    std::atomic<bool>        surroundPanned { false };
    std::atomic<bool>        pannedMono     { false };
    std::atomic<float>       panAngle       { 0.0f };
    std::atomic<float>       panWidth       { 60.0f };
    std::atomic<float>       panLfe         { 0.0f };
    std::atomic<float>       panElevation   { 0.0f }; // degrees up, in an ambisonic mix: it has height

    // Routing (engine/MixRouting.h), set from the message thread: whether
    // this is a bus, which track its output feeds (-1: the master), and its
    // sends. A bus mixes what reaches busInput into its own chain and fader.
    std::atomic<bool>        isBus       { false };
    std::atomic<int>         outputBus   { -1 };
    std::array<std::atomic<int>, mixrouting::kMaxSends>   sendBus {};
    std::array<std::atomic<float>, mixrouting::kMaxSends> sendGain {};     // linear
    std::array<std::atomic<bool>, mixrouting::kMaxSends>  sendPreFader {};
    std::atomic<int>         sendCount   { 0 };
    juce::AudioBuffer<float> busInput;

    // Sidechains: effect slot keySlot[k] listens to track keySource[k].
    std::array<std::atomic<int>, mixrouting::kMaxKeys> keySlot {};
    std::array<std::atomic<int>, mixrouting::kMaxKeys> keySource {};
    std::atomic<int>         keyCount    { 0 };
    juce::AudioBuffer<float> keyOutput; // this block's output, for tracks keyed from it
    juce::AudioBuffer<float> scratch;

    std::atomic<float>       channelPeak_[2] {};

    // How many channels the track renders (the mix's), and which of the
    // meter's two bars each shows on (speakers::meterSides). Set while the
    // audio thread is stopped, in prepare.
    int                                                 channels_   = 2;
    std::array<std::uint8_t, speakers::kMaxMixChannels> meterSides_ { 1, 2, 3, 3, 3, 3, 3, 3 };
    std::array<float, speakers::kMaxMixChannels>        ringAngles_ = speakers::ringAngles(juce::AudioChannelSet::stereo());
    int                                                 lfeChannel_ = -1;
    int                                                 ambisonicOrder_ = 0; // an ambisonic mix's, or 0
    int                                                 mixChannels_ = 2;    // the mix's, as wide as the key is

    // A track of its own channel count (model::Track::channels): how its
    // channels reach the mix's - its output, its sends and its key - speaker
    // by speaker (routeClip). Null for a track as wide as the mix, which goes
    // in place. Handed over like the automation; the audio thread's own.
    ClipRoutes*                     routes_ = nullptr;
    rt::SpscRingBuffer<ClipRoutes*> routesInbox_   { 8 };
    rt::SpscRingBuffer<ClipRoutes*> routesReclaim_ { 16 };

    TrackAutomation*                     automation_ = nullptr; // audio-thread owned

    // Delay compensation (see compensate): a ring of the track's recent
    // output, and how far behind it the track is being played.
    juce::AudioBuffer<float> compensation_;
    int                      compensationWrite_ = 0;
    int                      compensationDelay_ = 0;
    bool                     compensationStale_ = false;
    rt::SpscRingBuffer<TrackAutomation*> automationInbox_   { 8 };  // message -> audio
    rt::SpscRingBuffer<TrackAutomation*> automationReclaim_ { 16 }; // audio -> message

    ~MixerTrack()
    {
        collectRetiredAutomation();
        delete automation_;

        TrackAutomation* straggler = nullptr;
        while (automationInbox_.pop(straggler))
            delete straggler;

        collectRetiredEffectChain();
        delete effectChain_;

        EffectChain* chainStraggler = nullptr;
        while (effectChainInbox_.pop(chainStraggler))
            delete chainStraggler;

        collectRetiredRoutes();
        delete routes_;
        ClipRoutes* routesStraggler = nullptr;
        while (routesInbox_.pop(routesStraggler))
            delete routesStraggler;
    }

    /** Hands the audio thread how this track's channels reach the mix's, or
        null for in place: a track as wide as the mix. */
    void setRoutes(ClipRoutes* routes)
    {
        if (! routesInbox_.push(routes))
            delete routes;
    }

    void collectRetiredRoutes()
    {
        ClipRoutes* retired = nullptr;
        while (routesReclaim_.pop(retired))
            delete retired;
    }

    /** As setRoutes, at once: only while the audio thread isn't running, as
        when tracks are prepared. Whatever was on its way is dropped. */
    void setRoutesNow(ClipRoutes* routes)
    {
        ClipRoutes* pending = nullptr;
        while (routesInbox_.pop(pending))
            delete pending;
        collectRetiredRoutes();
        delete routes_;
        routes_ = routes;
    }

    /** Whether the track has a channel count of its own, other than the
        mix's (set in prepare). */
    bool ownLayout() const noexcept { return channels_ != mixChannels_; }

    /** Hands ownership of a rebuilt chain to the audio thread. Structural
        changes only — parameters are set on the live nodes' atomics. */
    void setEffectChain(EffectChain* chain)
    {
        if (! effectChainInbox_.push(chain))
            delete chain;
    }

    void collectRetiredEffectChain()
    {
        EffectChain* retired = nullptr;
        while (effectChainReclaim_.pop(retired))
            delete retired;
    }

    // ---- message thread ----
    /** Hands ownership of @p curves (this track's whole automation set) to the
        audio thread. nullptr clears automation. */
    void setAutomation(TrackAutomation* curves)
    {
        if (! automationInbox_.push(curves))
            delete curves;
    }

    /** Frees automation the audio thread has retired. Call periodically from
        the message thread (see AudioEngine::pump). */
    void collectRetiredAutomation()
    {
        TrackAutomation* retired = nullptr;
        while (automationReclaim_.pop(retired))
            delete retired;
    }

    /** For a track of @p shape (stereo by default): every buffer the track
        renders through is that wide, but for its key, which is as wide as
        the mix - @p mixChannels, or the track's own if 0. A track of its own
        channel count is mapped into the mix's (setRoutes). */
    void prepare(double sampleRate, int blockSize, const MixShape& shape = {}, int mixChannels = 0)
    {
        channels_   = juce::jlimit(1, speakers::kMaxMixChannels, shape.channels);
        meterSides_ = shape.sides;
        ringAngles_ = shape.angles;
        lfeChannel_ = shape.lfe;
        ambisonicOrder_ = shape.ambisonicOrder;
        mixChannels_    = mixChannels > 0 ? juce::jlimit(1, speakers::kMaxMixChannels, mixChannels) : channels_;

        audioPlayer.prepare(sampleRate, blockSize);
        scratch.setSize(channels_, juce::jmax(1, blockSize));
        busInput.setSize(channels_, juce::jmax(1, blockSize));
        busInput.clear();
        keyOutput.setSize(mixChannels_, juce::jmax(1, blockSize));
        keyOutput.clear();
        compensation_.setSize(channels_, kMaxCompensation);
        compensation_.clear();
        compensationWrite_ = 0;
        compensationDelay_ = 0;
    }

    /** The most delay compensation a track can apply, in samples: about 0.7 s
        at 48 kHz, far more than any sane plugin reports. A chain later than
        this is aligned as far as it can be. */
    static constexpr int kMaxCompensation = 1 << 15;

    /** How late this track's effects make it, in samples. Audio thread,
        before render(): the engine takes the latest of these and delays every
        other track to match. Picks up a newly submitted chain first, so the
        figure is for the chain that's about to play. */
    int chainLatency() noexcept
    {
        adoptIncomingChain();
        return effectChain_ != nullptr ? effectChain_->latencySamples() : 0;
    }

    /** Unity-centre linear pan law — see the note in render().
        Public for anything that has to undo a pan, as Make Stereo Track does. */
    static float panGainFor(int channel, float panPosition) noexcept
    {
        const float p = juce::jlimit(-1.0f, 1.0f, panPosition);
        if (channel == 0) return p <= 0.0f ? 1.0f : 1.0f - p;
        if (channel == 1) return p >= 0.0f ? 1.0f : 1.0f + p;
        return 1.0f;
    }

    /** panGainFor, for channel @p channel of the mix, panning between
        @p first and @p second rather than the first two channels: the pair
        a track's speakers are (MixerTrack::panFirst). Every other channel,
        and every channel of a track on one speaker (-1), is left at unity. */
    static float panGainBetween(int channel, int first, int second, float panPosition) noexcept
    {
        if (first < 0 || second < 0 || first == second)
            return 1.0f;
        if (channel == first)  return panGainFor(0, panPosition);
        if (channel == second) return panGainFor(1, panPosition);
        return 1.0f;
    }

private:
    // Automation lookups. Each returns nullptr when that parameter isn't
    // automated, which is what makes the track fall back to its static value.
    const AutomationCurve* automationGain() const noexcept
    {
        return (automation_ != nullptr && ! automation_->gain.empty()) ? &automation_->gain : nullptr;
    }
    const AutomationCurve* automationPan() const noexcept
    {
        return (automation_ != nullptr && ! automation_->pan.empty()) ? &automation_->pan : nullptr;
    }
    const AutomationCurve* automationAngle() const noexcept
    {
        return (automation_ != nullptr && ! automation_->angle.empty()) ? &automation_->angle : nullptr;
    }

    // A surround-panned track's gains: from each of its source channels into
    // each channel of the mix.
    using Panning = std::array<std::array<float, speakers::kMaxMixChannels>, 2>;

    /** The panner's gains for a source at @p angle degrees, @p width apart
        if stereo, sending @p lfe of itself to the LFE. Narrower than the
        front pair (60 degrees), a stereo source's two channels are turned
        down towards half, so that at no width at all they're (L + R) / 2 at
        one point rather than both at full on it. */
    void pannerGains(float angle, float width, bool mono, float lfe, float elevation, Panning& gains) const noexcept
    {
        // On speakers, between the two either side; in ambisonics, encoded
        // at that direction, height and all.
        const auto place = [this, elevation](float at, std::array<float, speakers::kMaxMixChannels>& into)
        {
            if (ambisonicOrder_ > 0)
                speakers::ambisonicGains(ambisonicOrder_, at, elevation, into);
            else
                speakers::panGains(ringAngles_, channels_, at, into);
        };

        if (mono)
        {
            place(angle, gains[0]);
            gains[1].fill(0.0f);
        }
        else
        {
            place(angle - 0.5f * width, gains[0]);
            place(angle + 0.5f * width, gains[1]);
            const float narrowed = width >= 60.0f ? 1.0f : 0.5f + 0.5f * width / 60.0f;
            for (auto& source : gains)
                for (auto& gain : source)
                    gain *= narrowed;
        }

        if (lfe > 0.0f && lfeChannel_ >= 0 && lfeChannel_ < speakers::kMaxMixChannels)
        {
            gains[0][(size_t) lfeChannel_] += mono ? lfe : 0.5f * lfe;
            if (! mono)
                gains[1][(size_t) lfeChannel_] += 0.5f * lfe;
        }
    }

    /** renderRouted's end for a track panned around a surround mix: its
        source placed by the panner (pannerGains) and the fader, each ramped
        from the block's start to its end. Pre-fader sends get it placed but
        not faded; the meters show the source, its left on the left bar. */
    void renderPanned(const Destinations& to, int numSamples, float gainStart, float gainEnd,
                      double beatAtStart, double beatAtEnd) noexcept
    {
        const bool  mono   = pannedMono.load(std::memory_order_relaxed);
        const float width  = juce::jlimit(0.0f, 180.0f, panWidth.load(std::memory_order_relaxed));
        const float lfe    = juce::jlimit(0.0f, 1.0f, panLfe.load(std::memory_order_relaxed));
        const float angle  = panAngle.load(std::memory_order_relaxed);
        const float height = juce::jlimit(-90.0f, 90.0f, panElevation.load(std::memory_order_relaxed));
        const auto* curve  = automationAngle();

        Panning from {}, to_ {};
        // The angle the shorter way round between its points (angleAt).
        pannerGains(curve != nullptr ? curve->angleAt(beatAtStart, angle) : angle, width, mono, lfe, height, from);
        pannerGains(curve != nullptr ? curve->angleAt(beatAtEnd, angle) : angle, width, mono, lfe, height, to_);

        const int sources = juce::jmin(mono ? 1 : 2, scratch.getNumChannels());
        const auto addPanned = [&](juce::AudioBuffer<float>& target, float startGain, float endGain)
        {
            for (int s = 0; s < sources; ++s)
                for (int o = 0; o < juce::jmin(channels_, target.getNumChannels()); ++o)
                {
                    const float a = startGain * from[(size_t) s][(size_t) o];
                    const float b = endGain * to_[(size_t) s][(size_t) o];
                    if (a == 0.0f && b == 0.0f)
                        continue;
                    if (a == b)
                        target.addFrom(o, 0, scratch, s, 0, numSamples, a);
                    else
                        target.addFromWithRamp(o, 0, scratch.getReadPointer(s), numSamples, a, b);
                }
        };

        for (int s = 0; s < to.sendCount; ++s)
            if (auto* target = to.sends[(size_t) s]; target != nullptr && to.sendPreFader[(size_t) s])
                addPanned(*target, to.sendGains[(size_t) s], to.sendGains[(size_t) s]);

        if (to.objectOutput != nullptr)
        {
            // As an object: its source, faded, where the object's channels are.
            for (int s = 0; s < sources; ++s)
                if (const int ch = to.objectChannel + s; ch >= 0 && ch < to.objectOutput->getNumChannels())
                {
                    if (gainStart == gainEnd)
                        to.objectOutput->addFrom(ch, 0, scratch, s, 0, numSamples, gainStart);
                    else
                        to.objectOutput->addFromWithRamp(ch, 0, scratch.getReadPointer(s), numSamples, gainStart, gainEnd);
                }
        }
        else if (to.output != nullptr)
            addPanned(*to.output, gainStart, gainEnd);

        if (to.keepKey)
        {
            for (int ch = 0; ch < keyOutput.getNumChannels(); ++ch)
                keyOutput.clear(ch, 0, numSamples);
            addPanned(keyOutput, gainStart, gainEnd);
        }

        for (int s = 0; s < to.sendCount; ++s)
            if (auto* target = to.sends[(size_t) s]; target != nullptr && ! to.sendPreFader[(size_t) s])
                addPanned(*target, gainStart * to.sendGains[(size_t) s], gainEnd * to.sendGains[(size_t) s]);

        const float peakGain = std::max(std::abs(gainStart), std::abs(gainEnd));
        for (int side = 0; side < 2; ++side)
        {
            const int    source = juce::jmin(side, sources - 1);
            float        peak   = 0.0f;
            const float* data   = scratch.getReadPointer(source);
            for (int i = 0; i < numSamples; ++i)
                peak = std::max(peak, std::abs(data[i]) * peakGain);
            channelPeak_[side].store(peak, std::memory_order_relaxed);
        }
    }

    /** renderRouted's end for a track of its own channel count: each of the
        mix's channels takes what routes_ sends it of the track's, at the
        fader and pan, pan balancing the pair of the mix the track's speakers
        are (panFirst), into the output, the sends and the key. A stem of it
        (inPlace) is the track's own channels as they are, a stereo one
        balanced by pan. The meters show the track's own channels. */
    void renderMapped(const Destinations& to, int numSamples, float gainStart, float gainEnd,
                      float panStart, float panEnd) noexcept
    {
        const auto& routes = *routes_;
        const int   pairA  = panFirst.load(std::memory_order_relaxed);
        const int   pairB  = panSecond.load(std::memory_order_relaxed);

        // Into @p target, every mix channel's share of the track's, at the
        // fader's ramp times @p scale, panned if @p withPan.
        const auto addMapped = [&](juce::AudioBuffer<float>& target, float start, float end, bool withPan)
        {
            for (int o = 0; o < juce::jmin(routes.outputs, target.getNumChannels()); ++o)
            {
                const float atStart = start * (withPan ? panGainBetween(o, pairA, pairB, panStart) : 1.0f);
                const float atEnd   = end * (withPan ? panGainBetween(o, pairA, pairB, panEnd) : 1.0f);
                for (int t = 0; t < routes.count[(size_t) o]; ++t)
                {
                    const auto& term = routes.terms[(size_t) o][(size_t) t];
                    if (term.source < 0 || term.source >= scratch.getNumChannels())
                        continue;
                    const float a = atStart * term.gain, b = atEnd * term.gain;
                    if (a == b)
                        target.addFrom(o, 0, scratch, term.source, 0, numSamples, a);
                    else
                        target.addFromWithRamp(o, 0, scratch.getReadPointer(term.source), numSamples, a, b);
                }
            }
        };

        if (to.inPlace)
        {
            if (to.output != nullptr)
                for (int ch = 0; ch < juce::jmin(channels_, to.output->getNumChannels()); ++ch)
                {
                    const float a = gainStart * (channels_ == 2 ? panGainFor(ch, panStart) : 1.0f);
                    const float b = gainEnd * (channels_ == 2 ? panGainFor(ch, panEnd) : 1.0f);
                    if (a == b)
                        to.output->addFrom(ch, 0, scratch, ch, 0, numSamples, a);
                    else
                        to.output->addFromWithRamp(ch, 0, scratch.getReadPointer(ch), numSamples, a, b);
                }
        }
        else
        {
            // Pre-fader sends: what the effects made, at the send's level.
            for (int s = 0; s < to.sendCount; ++s)
                if (auto* target = to.sends[(size_t) s]; target != nullptr && to.sendPreFader[(size_t) s])
                    addMapped(*target, to.sendGains[(size_t) s], to.sendGains[(size_t) s], false);

            if (to.output != nullptr)
                addMapped(*to.output, gainStart, gainEnd, true);

            for (int s = 0; s < to.sendCount; ++s)
                if (auto* target = to.sends[(size_t) s]; target != nullptr && ! to.sendPreFader[(size_t) s])
                    addMapped(*target, gainStart * to.sendGains[(size_t) s], gainEnd * to.sendGains[(size_t) s], true);
        }

        if (to.keepKey)
        {
            keyOutput.clear(0, numSamples);
            addMapped(keyOutput, gainStart, gainEnd, true);
        }

        const float peakGain = std::max(std::abs(gainStart), std::abs(gainEnd));
        float       peaks[2] { 0.0f, 0.0f };
        for (int ch = 0; ch < scratch.getNumChannels(); ++ch)
        {
            float        peak = 0.0f;
            const float* data = scratch.getReadPointer(ch);
            for (int i = 0; i < numSamples; ++i)
                peak = std::max(peak, std::abs(data[i]) * peakGain);
            const auto side = ch < speakers::kMaxMixChannels ? meterSides_[(size_t) ch] : 3;
            if (side & 1) peaks[0] = std::max(peaks[0], peak);
            if (side & 2) peaks[1] = std::max(peaks[1], peak);
        }
        channelPeak_[0].store(peaks[0], std::memory_order_relaxed);
        channelPeak_[1].store(peaks[1], std::memory_order_relaxed);
    }

    static float decibelsAt(const AutomationCurve* curve, double beat, float staticDb)
    {
        return juce::Decibels::decibelsToGain(curve != nullptr ? curve->valueAt(beat, staticDb) : staticDb);
    }

    void adoptIncomingChain() noexcept
    {
        EffectChain* incomingChain = nullptr;
        while (effectChainInbox_.pop(incomingChain))
        {
            if (effectChain_ != nullptr)
                effectChainReclaim_.push(effectChain_);
            effectChain_ = incomingChain;
        }
    }

    /** Delays the first @p numSamples of scratch by @p delay samples, through
        a ring prepared in advance. Always written, so a delay that changes
        finds the track's recent audio already there; cleared once when that
        audio is stale (after the track was silent), rather than letting a
        moment from before the silence play. */
    void compensate(int numSamples, int delay) noexcept
    {
        const int size = compensation_.getNumSamples();
        if (size <= 0)
            return;

        delay = juce::jlimit(0, size - 1, delay);
        if (compensationStale_ || delay != compensationDelay_)
        {
            if (compensationStale_)
                compensation_.clear();
            compensationStale_ = false;
            compensationDelay_ = delay;
        }

        const int channels = juce::jmin(scratch.getNumChannels(), compensation_.getNumChannels());
        int       write    = compensationWrite_;
        for (int ch = 0; ch < channels; ++ch)
        {
            auto* line    = compensation_.getWritePointer(ch);
            auto* samples = scratch.getWritePointer(ch);
            write         = compensationWrite_;
            for (int i = 0; i < numSamples; ++i)
            {
                line[write] = samples[i];
                if (delay > 0)
                {
                    int read = write - delay;
                    if (read < 0)
                        read += size;
                    samples[i] = line[read];
                }
                if (++write == size)
                    write = 0;
            }
        }
        compensationWrite_ = write;
    }

    static double beatsPerBlock(const ProcessContext& context) noexcept
    {
        if (context.sampleRate <= 0.0 || context.transport.bpm <= 0.0)
            return 0.0;
        return (double) context.numSamples * context.transport.bpm / (60.0 * context.sampleRate);
    }

public:
    /** Read by the UI thread for the mixer strip's meter. */
    float peak(int channel) const noexcept
    {
        return (channel >= 0 && channel < 2)
            ? channelPeak_[channel].load(std::memory_order_relaxed)
            : 0.0f;
    }

    /** Audio thread: render this track (post-gain) additively into @p mix,
        delayed so it lands as late as @p alignToLatency - the latest any
        track's effects make it - and so lines up with every other track.
        Unrouted: the offline renderer and the tests' way in. */
    void render(juce::AudioBuffer<float>& mix, const ProcessContext& context, bool anySoloActive,
                int alignToLatency = 0)
    {
        Destinations to;
        to.output  = &mix;
        to.audible = ! anySoloActive || solo.load(std::memory_order_relaxed);
        to.delay   = alignToLatency - chainLatency();
        renderRouted(context, to);
    }

    /** Audio thread: render this track into @p to's output and sends - the
        master, or the inputs of the buses it feeds. A bus starts from what
        has reached its busInput. */
    void renderRouted(const ProcessContext& context, const Destinations& to)
    {
        TrackAutomation* incoming = nullptr;
        while (automationInbox_.pop(incoming))
        {
            if (automation_ != nullptr)
                automationReclaim_.push(automation_); // rare drop-on-full leaks until dtor
            automation_ = incoming;
        }

        ClipRoutes* incomingRoutes = nullptr;
        while (routesInbox_.pop(incomingRoutes))
        {
            if (routes_ != nullptr)
                routesReclaim_.push(routes_);
            routes_ = incomingRoutes;
        }

        const bool audible = ! muted.load(std::memory_order_relaxed) && to.audible;

        if (! audible)
        {
            channelPeak_[0].store(0.0f, std::memory_order_relaxed);
            channelPeak_[1].store(0.0f, std::memory_order_relaxed);
            compensationStale_ = true; // what it holds is from before the silence
            if (to.keepKey)
                keyOutput.clear(); // a muted key ducks nothing
            return;
        }

        const int numSamples = context.numSamples;

        // No reallocation: scratch was prepared to the maximum block size.
        scratch.setSize(channels_, juce::jmax(1, numSamples), false, false, true);
        scratch.clear();
        audioPlayer.process(scratch, context); // adds in
        if (isBus.load(std::memory_order_relaxed))
            for (int ch = 0; ch < juce::jmin(scratch.getNumChannels(), busInput.getNumChannels()); ++ch)
                scratch.addFrom(ch, 0, busInput, ch, 0, juce::jmin(numSamples, busInput.getNumSamples()));

        // Inserts run on the summed track output, before gain — so lowering
        // the fader doesn't change the effect.
        adoptIncomingChain();

        if (effectChain_ != nullptr)
        {
            // Pushed every block rather than only on rebuild, like the rest
            // of this chain's live parameters — a tempo change mid-playback
            // reaches a wobble immediately instead of waiting for the next
            // structural rebuild.
            effectChain_->setBpm(context.transport.bpm);
            if (automation_ != nullptr)
                applyEffectAutomation(*effectChain_, *automation_, context.transport.ppqPosition);

            effectChain_->clearSidechains();
            for (int k = 0; k < to.keyCount; ++k)
                effectChain_->setSidechainInput((size_t) to.keySlots[(size_t) k], to.keys[(size_t) k]);
            effectChain_->process(scratch);
            effectChain_->clearSidechains(); // the keys are only lent for this block
        }

        compensate(numSamples, to.delay);

        // A track panned around a surround mix places its source after the
        // fader, sends and all (renderPanned).
        const bool panned = channels_ > 2 && surroundPanned.load(std::memory_order_relaxed);

        // One of its own channel count is mapped into the mix's (renderMapped).
        if (routes_ != nullptr && ! panned)
        {
            const double startBeat = context.transport.ppqPosition;
            const double endBeat   = startBeat + beatsPerBlock(context);
            const float  dB        = gainDb.load(std::memory_order_relaxed);
            const float  centre    = pan.load(std::memory_order_relaxed);
            const auto*  panCurve  = automationPan();
            renderMapped(to, numSamples, decibelsAt(automationGain(), startBeat, dB), decibelsAt(automationGain(), endBeat, dB),
                         panCurve != nullptr ? panCurve->valueAt(startBeat, centre) : centre,
                         panCurve != nullptr ? panCurve->valueAt(endBeat, centre) : centre);
            return;
        }

        // Pre-fader sends: what the effects made, at the send's level.
        for (int s = 0; s < to.sendCount && ! panned; ++s)
            if (auto* target = to.sends[(size_t) s]; target != nullptr && to.sendPreFader[(size_t) s])
                for (int ch = 0; ch < juce::jmin(target->getNumChannels(), scratch.getNumChannels()); ++ch)
                    target->addFrom(ch, 0, scratch, ch, 0, numSamples, to.sendGains[(size_t) s]);

        const float staticGainDb = gainDb.load(std::memory_order_relaxed);
        const float staticPan    = pan.load(std::memory_order_relaxed);

        // Automation is evaluated at both ends of the block and ramped across
        // it, rather than held at one value per block. Within a straight
        // segment that ramp *is* the curve, so a fade is smooth to the sample;
        // only a breakpoint landing mid-block is approximated, and then by at
        // most one block. This is what the message thread can't do — it only
        // gets to set a value every ~33ms, which steps audibly on a fast move.
        const double beatAtStart = context.transport.ppqPosition;
        const double beatAtEnd   = beatAtStart + beatsPerBlock(context);

        const float gainStart = decibelsAt(automationGain(), beatAtStart, staticGainDb);
        const float gainEnd   = decibelsAt(automationGain(), beatAtEnd, staticGainDb);
        const float panStart  = automationPan() != nullptr ? automationPan()->valueAt(beatAtStart, staticPan) : staticPan;
        const float panEnd    = automationPan() != nullptr ? automationPan()->valueAt(beatAtEnd, staticPan) : staticPan;

        if (panned)
        {
            renderPanned(to, numSamples, gainStart, gainEnd, beatAtStart, beatAtEnd);
            return;
        }

        const int channels  = scratch.getNumChannels();
        const int panPairA  = panFirst.load(std::memory_order_relaxed);
        const int panPairB  = panSecond.load(std::memory_order_relaxed);
        float     peaks[2] { 0.0f, 0.0f };

        // Into @p target from @p ch, at the fader's ramp times @p scale.
        const auto addFaded = [&](juce::AudioBuffer<float>& target, int ch, float start, float end, float scale)
        {
            if (ch >= target.getNumChannels())
                return;
            if (start == end)
                target.addFrom(ch, 0, scratch, ch, 0, numSamples, start * scale);
            else
                target.addFromWithRamp(ch, 0, scratch.getReadPointer(ch), numSamples, start * scale, end * scale);
        };

        for (int ch = 0; ch < channels; ++ch)
        {
            // A linear pan law with a unity centre: at pan 0 both sides stay at 1.0, so a centred track sums
            // bit-identically to how it did before panning existed. An
            // equal-power law would drop every centred track to ~0.707.
            const float channelGainStart = gainStart * panGainBetween(ch, panPairA, panPairB, panStart);
            const float channelGainEnd   = gainEnd   * panGainBetween(ch, panPairA, panPairB, panEnd);

            if (to.output != nullptr)
                addFaded(*to.output, ch, channelGainStart, channelGainEnd, 1.0f);

            if (to.keepKey)
            {
                keyOutput.clear(ch, 0, numSamples);
                addFaded(keyOutput, ch, channelGainStart, channelGainEnd, 1.0f);
            }

            // Post-fader sends: the track as the fader and pan leave it.
            for (int s = 0; s < to.sendCount; ++s)
                if (auto* target = to.sends[(size_t) s]; target != nullptr && ! to.sendPreFader[(size_t) s])
                    addFaded(*target, ch, channelGainStart, channelGainEnd, to.sendGains[(size_t) s]);

            // Metered against the loudest end of the ramp, so a peak can't
            // hide inside a fade. In a mix wider than stereo each channel
            // shows on the bar of the side it's heard on (meterSides_).
            const float peakGain = std::max(std::abs(channelGainStart), std::abs(channelGainEnd));
            float       peak     = 0.0f;
            const float* data    = scratch.getReadPointer(ch);
            for (int i = 0; i < numSamples; ++i)
                peak = std::max(peak, std::abs(data[i]) * peakGain);

            const auto side = ch < speakers::kMaxMixChannels ? meterSides_[(size_t) ch] : 3;
            if (side & 1) peaks[0] = std::max(peaks[0], peak);
            if (side & 2) peaks[1] = std::max(peaks[1], peak);
        }

        channelPeak_[0].store(peaks[0], std::memory_order_relaxed);
        channelPeak_[1].store(peaks[1], std::memory_order_relaxed);
    }
};

} // namespace soundsplice::engine
