#pragma once

#include <atomic>
#include <vector>

#include "engine/AudioClipSlot.h"
#include "engine/ClipStream.h"
#include "engine/Interpolation.h"
#include "engine/Node.h"
#include "engine/TempoMap.h"
#include "rt/SpscRingBuffer.h"

namespace soundsplice::engine
{
/**
    Plays a track's audio clips, slaved to the transport: each clip plays only
    within its own [startBeats, startBeats + lengthBeats) window (silence
    outside every clip's window). A clip never loops within its window —
    once the file's samples run out it stays silent for the rest of that
    window. File/device sample-rate differences are corrected
    with linear interpolation.

    Clip-list hand-off is lock-free and allocation-free on the audio thread:
      - the message thread builds a whole new clip list and submits the
        pointer (see AudioEngine::setTrackAudioClips, which also caches
        decoded audio by file path so resubmitting doesn't mean re-decoding),
      - the audio thread swaps it in and returns the retired list through a
        second FIFO for the message thread to delete. The audio thread only
        ever reads a slot's ClipData through a raw pointer (never copies the
        shared_ptr), so it never touches the refcount — deletion, including
        of any ClipData a retired list was the last owner of, happens only on
        the message thread via collectRetiredClips().
*/
class AudioFilePlayerNode final : public Node
{
public:
    using ClipList = std::vector<AudioClipSlot>;

    ~AudioFilePlayerNode() override
    {
        collectRetiredClips();
        delete current_;

        ClipList* straggler = nullptr;
        while (inbox_.pop(straggler))
            delete straggler;
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        deviceSampleRate_ = sampleRate;

        // Where a clip with effects is rendered before its chain runs, so the
        // chain sees that clip alone. Sized here, never on the audio thread,
        // and for the widest mix there is.
        clipScratch_.setSize(speakers::kMaxMixChannels, juce::jmax(1, maxBlockSize));
    }

    /** Which of a stream's reader slots this player reports its position in
        (ClipStream::noteReading): distinct per player, so two tracks playing
        the same long file in different places both get read ahead of. */
    void setReaderIndex(int index) noexcept { readerIndex_ = index; }

    // ---- message thread ----
    /** Hands ownership of @p clips (a whole new clip list for this track) to the audio thread. */
    void submitClips(ClipList* clips)
    {
        if (! inbox_.push(clips))
            delete clips;
    }

    /** Convenience for the common single-clip case (e.g. the global preview
        player, which never needs more than one clip): plays once from
        @p clipStartBeats with no other window gating, into the mix by
        @p routes (by default onto the first two channels, see
        AudioClipSlot::routes). */
    void submitSingleClip(ClipData* clip, double clipStartBeats = 0.0, const ClipRoutes& routes = {})
    {
        auto* clips = new ClipList();
        clips->push_back({ std::shared_ptr<ClipData>(clip), clipStartBeats, 1.0e9 });
        clips->back().routes = routes;
        submitClips(clips);
    }

    /** Frees clips the audio thread has retired. Call periodically from the message thread. */
    void collectRetiredClips()
    {
        ClipList* retired = nullptr;
        while (reclaim_.pop(retired))
            delete retired;
    }

    // ---- audio thread ----
    void process(juce::AudioBuffer<float>& buffer, const ProcessContext& context) override
    {
        ClipList* incoming = nullptr;
        while (inbox_.pop(incoming))
        {
            if (current_ != nullptr)
                reclaim_.push(current_); // rare drop-on-full leaks until dtor — acceptable here
            current_ = incoming;
        }

        if (current_ == nullptr || current_->empty() || ! context.transport.playing
            || deviceSampleRate_ <= 0.0 || context.transport.bpm <= 0.0)
            return;

        const int    numSamples      = context.numSamples;
        const double blockStartBeats = context.transport.ppqPosition;
        const double blockEndBeats   = context.transport.ppqAtBlockEnd;

        if (blockEndBeats <= blockStartBeats)
            return;

        // Samples per beat *for this block*, taken from the block's own musical
        // span. An audio clip is anchored at a musical start but its audio
        // advances in real time, so this is only used to place the start — the
        // read position below stays in samples, which is what stops a tempo
        // change from stretching the audio.
        const double samplesPerBeat = (double) numSamples / (blockEndBeats - blockStartBeats);

        // Every clip whose window overlaps this block plays, mixed: clips that
        // overlap on a track are how a crossfade sounds, each fading as the
        // other comes in.
        for (const auto& slot : *current_)
        {
            if (slot.clipData == nullptr)
                continue;

            // Where the clip is, in samples from the block's start: it's
            // placed in beats but plays in real time, so its start and end are
            // found through the tempo map - a tempo change before or during it
            // moves where it is, not how fast it plays. Without a map (a
            // hand-built context), this block's own tempo stands in.
            double startedSamplesAgo = 0.0, windowSamples = 0.0;
            if (const auto* map = context.transport.tempoMap)
            {
                const double startSample = map->sampleOffsetForPpq(slot.startBeats);
                startedSamplesAgo = (double) context.transport.playheadSamples - startSample;
                windowSamples     = map->sampleOffsetForPpq(slot.startBeats + slot.lengthBeats) - startSample;
            }
            else
            {
                startedSamplesAgo = (blockStartBeats - slot.startBeats) * samplesPerBeat;
                windowSamples     = slot.lengthBeats * samplesPerBeat;
            }

            auto* effects = slot.effects.get();

            if (effects == nullptr || effects->empty() || numSamples > clipScratch_.getNumSamples())
            {
                if (startedSamplesAgo + numSamples > 0.0 && startedSamplesAgo < windowSamples)
                    renderSlot(slot, startedSamplesAgo, windowSamples, buffer, context);
                continue;
            }

            // A clip with its own effects. It's read as far ahead as its
            // chain delays it, so what comes out lines up with where the
            // clip is; and the chain keeps running for a while after the
            // clip ends, so a reverb or echo rings out rather than stopping
            // dead at the clip's edge.
            const double latency  = (double) effects->latencySamples();
            const double tail     = kClipEffectTailSeconds * deviceSampleRate_;
            const double readAgo  = startedSamplesAgo + latency;
            const bool   reading  = readAgo + numSamples > 0.0 && readAgo < windowSamples;
            const bool   ringing  = readAgo >= windowSamples && startedSamplesAgo < windowSamples + tail;
            if (! reading && ! ringing)
                continue;

            // The clip alone, through its own chain, then into the track.
            const int channels = juce::jmin(buffer.getNumChannels(), clipScratch_.getNumChannels());
            juce::AudioBuffer<float> clipAudio(clipScratch_.getArrayOfWritePointers(), channels, numSamples);
            clipAudio.clear();
            if (reading)
                renderSlot(slot, readAgo, windowSamples, clipAudio, context);
            effects->setBpm(context.transport.bpm);
            effects->process(clipAudio);
            for (int ch = 0; ch < channels; ++ch)
                buffer.addFrom(ch, 0, clipAudio, ch, 0, numSamples);
        }
    }

private:
    /** Adds @p activeSlot's audio to @p buffer, @p localStart samples into
        its window at the block's start (negative when it starts during the
        block), the window being @p windowSamples long. Sample-accurate at
        both ends: nothing before its start or past the end of its window is
        heard. */
    void renderSlot(const AudioClipSlot& activeSlot, double localStart, double windowSamples,
                    juce::AudioBuffer<float>& buffer, const ProcessContext& context) noexcept
    {
        const int   numSamples = context.numSamples;
        const auto* clip       = activeSlot.clipData.get();

        // Per-clip trim (model::Clip::gainDb), already linear — see
        // AudioClipSlot::gain.
        const float clipGain = activeSlot.gain;

        const double ratio      = clip->sourceSampleRate > 0.0
                                      ? clip->sourceSampleRate / deviceSampleRate_
                                      : 1.0;
        const int    length     = clip->lengthSamples;
        const int    fileChans  = clip->numChannels;

        // Which of the file's channels each output takes, and how much
        // (AudioClipSlot::routes); without routes, the clip's channel rule
        // onto the first two.
        const auto&  routes     = activeSlot.routes;
        const int    outChans   = juce::jmin(buffer.getNumChannels(), routes.valid ? routes.outputs : 2);
        const int    lastChan   = juce::jmax(0, fileChans - 1);

        // Read position in source samples: the clip's offset into its file
        // (AudioClipSlot::sourceOffsetSeconds) plus how far into the clip
        // this block starts.
        double position = (activeSlot.sourceOffsetSeconds * deviceSampleRate_ + localStart) * ratio;

        // Clip fades, as a gain envelope over the clip's audible length: its
        // window, cut short where the file runs out — a fade-out has to end
        // where the audio does to be heard at all. Worked out from this
        // block's own tempo, the same way the window itself is tested above.
        const double sourceRate       = deviceSampleRate_ * ratio;
        const double windowSeconds    = windowSamples / deviceSampleRate_;
        const double fileSeconds      = (double) length / sourceRate - activeSlot.sourceOffsetSeconds;
        const double clipSeconds      = juce::jmax(0.0, juce::jmin(windowSeconds, fileSeconds));
        const auto   fades            = fittedFades(activeSlot.fades, clipSeconds);
        const bool   fading           = ! fades.isNone();
        const double secondsPerSample = 1.0 / deviceSampleRate_;
        double       secondsIntoClip  = localStart * secondsPerSample;

        // The clip's volume curve, at a read position in source samples: the
        // curve is kept in file time (see ClipEnvelope). Unity with no curve.
        const auto envelopeGainAt = [&activeSlot, sourceRate](double sourcePosition) noexcept
        {
            return activeSlot.envelope.isEmpty() ? 1.0f : activeSlot.envelope.gainAt(sourcePosition / sourceRate);
        };

        // A long clip plays from disk: the same loop, reading through the
        // stream's loaded pages. Live, a page that isn't loaded yet is heard
        // as silence rather than waited for; offline, it's loaded on the spot.
        if (auto* stream = clip->stream.get())
        {
            stream->noteReading(readerIndex_, (std::int64_t) juce::jmax(0.0, position), context.streamEpoch);
            ClipStream::Cursor cursor(*stream, context.offline);

            for (int i = 0; i < numSamples; ++i)
            {
                if (position >= 0.0 && position < (double) length && secondsIntoClip >= 0.0 && secondsIntoClip < clipSeconds)
                {
                    const float gain = fading ? clipGain * envelopeGainAt(position) * clipFadeGain(fades, secondsIntoClip, clipSeconds)
                                              : clipGain * envelopeGainAt(position);

                    for (int ch = 0; ch < outChans; ++ch)
                    {
                        float sample = 0.0f;
                        if (! routes.valid)
                            sample = cursor.sampleLinear(sourceChannelFor(activeSlot.channels, ch, fileChans), position, length);
                        else if (routes.count[(size_t) ch] == 0)
                            continue;
                        else
                            for (int t = 0; t < routes.count[(size_t) ch]; ++t)
                            {
                                const auto& term = routes.terms[(size_t) ch][(size_t) t];
                                sample += term.gain * cursor.sampleLinear(juce::jmin(term.source, lastChan), position, length);
                            }
                        buffer.getWritePointer(ch)[i] += gain * sample;
                    }
                }

                position        += ratio;
                secondsIntoClip += secondsPerSample;
            }
            return;
        }

        for (int i = 0; i < numSamples; ++i)
        {
            // Not before the clip starts, either: a block it starts in begins
            // before it, where a trimmed clip's file still has audio.
            if (position >= 0.0 && position < (double) length && secondsIntoClip >= 0.0 && secondsIntoClip < clipSeconds)
            {
                const float gain = fading ? clipGain * envelopeGainAt(position) * clipFadeGain(fades, secondsIntoClip, clipSeconds)
                                          : clipGain * envelopeGainAt(position);

                for (int ch = 0; ch < outChans; ++ch)
                {
                    float sample = 0.0f;
                    if (! routes.valid)
                        sample = sampleLinear(clip->audio.getReadPointer(sourceChannelFor(activeSlot.channels, ch, fileChans)),
                                              length, position);
                    else if (routes.count[(size_t) ch] == 0)
                        continue;
                    else
                        for (int t = 0; t < routes.count[(size_t) ch]; ++t)
                        {
                            const auto& term = routes.terms[(size_t) ch][(size_t) t];
                            sample += term.gain * sampleLinear(clip->audio.getReadPointer(juce::jmin(term.source, lastChan)),
                                                               length, position);
                        }
                    buffer.getWritePointer(ch)[i] += gain * sample;
                }
            }

            position        += ratio;
            secondsIntoClip += secondsPerSample;
        }
    }

    /** How long a clip's own effects keep running after it ends, for their
        tails: long enough for a hall reverb. */
    static constexpr double kClipEffectTailSeconds = 8.0;

    double    deviceSampleRate_ = 0.0;
    int       readerIndex_      = 0;
    juce::AudioBuffer<float> clipScratch_;
    ClipList* current_          = nullptr; // audio-thread owned

    rt::SpscRingBuffer<ClipList*> inbox_   { 16 }; // message -> audio
    rt::SpscRingBuffer<ClipList*> reclaim_ { 32 }; // audio -> message
};

} // namespace soundsplice::engine
