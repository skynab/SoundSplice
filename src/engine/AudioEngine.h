#pragma once

#include <array>
#include <atomic>
#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include "rt/SpscRingBuffer.h"

#include "engine/ReferenceAB.h"
#include "engine/AudioClipSlot.h"
#include "engine/AudioFilePlayerNode.h"
#include "engine/AuditionPlayer.h"
#include "engine/Binaural.h"
#include "engine/AudioRecorder.h"
#include "engine/DelayEffect.h"
#include "engine/FilterEffect.h"
#include "engine/ReverbEffect.h"
#include "engine/EngineCommand.h"
#include "engine/TempoDetect.h"
#include "engine/MixerTrack.h"
#include "engine/Varispeed.h"
#include "engine/MasterBusNode.h"
#include "engine/MasteringProcessor.h"
#include "engine/Metronome.h"
#include "engine/PluginHost.h"
#include "engine/PluginNode.h"
#include "engine/RetroRecorder.h"
#include "engine/LatencyProbe.h"
#include "engine/Transport.h"
#include "engine/WarpCurve.h"

#include "model/Effects.h"

namespace soundsplice::engine
{
/** One audio clip to load onto a track: a file plus its
    [startBeats, startBeats + lengthBeats) window — the AudioEngine-facing
    equivalent of AudioClipSlot, taking a file instead of already-decoded data.
    See AudioEngine::setTrackAudioClips. */
struct AudioClipSpec
{
    juce::File file;
    double     startBeats  = 0.0;
    double     lengthBeats = 0.0;
    float      gainDb      = 0.0f;
    double     sourceOffsetSeconds = 0.0; // see model::Clip::sourceOffsetSeconds
    ClipFades  fades;                     // see model::Clip::fades
    ClipChannels channels = ClipChannels::Both; // see model::Clip::channels
    bool       ambisonic   = false;             // see model::Clip::ambisonic
    ClipEnvelope envelope;                      // see model::Clip::envelope

    /** The clip's own effects, one entry per slot in order, each carrying its
        kind (model::Clip::effects). With @c clipId, which names the clip across
        resubmissions so it keeps its chain - see AudioEngine::clipChains_. */
    int                            clipId = 0;
    std::vector<EffectParamValues> effects;

    /** A warped clip's stretch (model/Warp.h): its file laid along the
        song's tempo map from the beat its start falls on, pitch kept, so it
        follows every tempo it spans. Not warped for an ordinary clip. Its
        offset, fades and curve are already in the stretched time. */
    WarpCurve warp;

    /** Each slot's shape, in the same order as @c effects: its kind and, for
        a plugin, which one and its saved state, from which the chain is
        built. A slot without one here is built from its kind alone. */
    std::vector<EffectSlotSpec> slots;
};

/**
    The headless audio engine. It owns the audio device and is the device
    callback. Tracks live in a fixed pre-allocated pool, so the UI
    changes the "song" by activating slots and submitting clip lists — no
    real-time graph editing. The UI interacts only by posting commands, calling
    the thread-safe control methods (which use lock-free FIFOs / atomics), and
    reading published atomics.
*/
class AudioEngine final : public juce::AudioIODeviceCallback
{
public:
    // Tracks and buses together. Each costs its delay-compensation line
    // (MixerTrack::kMaxCompensation) and a mixer strip whether used or
    // not, and one ClipStream reader slot (see the static_assert).
    static constexpr int kMaxTracks = 32;

    /** @p openDevice false: no audio device is opened - for a
        headless render (soundsplice-cli), which only ever renders offline
        and must not take over the user's audio interface to do it. */
    explicit AudioEngine(bool openDevice = true);
    ~AudioEngine() override;

    juce::AudioDeviceManager& deviceManager() noexcept { return deviceManager_; }

    void postCommand(const EngineCommand& command) noexcept { commandQueue_.push(command); }

    /** Decode an audio file into RAM and hand it to the global preview player
        (used by the File > Import Audio quick-preview). Message thread. */
    bool loadAudioFile(const juce::File& file);

    /** Plays @p audio (recorded at @p sampleRate) once from its start, on its
        own clock rather than the song's, replacing any audition already
        playing. For previewing effects on a selection; never exported — see
        AuditionPlayer. More than two channels are folded down to stereo by
        the speakers @p layout gives them (engine/SpeakerLayout.h; the default
        for that many channels when it isn't theirs). Message thread. */
    void startAudition(const juce::AudioBuffer<float>& audio, double sampleRate,
                       const juce::AudioChannelSet& layout = {});
    void stopAudition();
    bool isAuditioning() const noexcept { return audition_.isPlaying(); }

    /** How far the audition has played, in samples of the buffer given to
        startAudition. */
    double auditionPositionSamples() const noexcept { return audition_.positionSamples(); }

    /** Loudness-matched A/B against a reference track (engine/ReferenceAB.h):
        monitoring only, never in an export. */
    ReferenceAB& reference() noexcept { return reference_; }

    /** Reads just @p file's header to get its duration — cheap (no sample
        decode), unlike loadAudioFile/setTrackAudioClips. Returns 0.0 if the
        file can't be read. Used to size a new clip to its actual duration
        rather than a fixed guess. Message thread. */
    double probeDurationSeconds(const juce::File& file);

    /** @p file has been written over: what's cached of it - decoded, streamed
        or stretched - is dropped, so the next clip on it reads the new audio.
        Tracks already playing it keep theirs until they're next synced.
        Message thread. */
    void forgetCachedAudio(const juce::File& file);

    /** Replaces a track's whole audio-clip list, decoding any file not
        already cached (see decodeOrGetCached — decoded audio is cached by
        path, so calling this again with the same files, even on other
        tracks, never re-decodes them). Each clip plays only within its own
        [startBeats, startBeats + lengthBeats) window; give a single-clip
        track an effectively unbounded lengthBeats for the original "plays
        once from its start, no other gating" behaviour. Message thread. Returns false if any clip's
        file couldn't be read (the others still load). */
    bool setTrackAudioClips(int index, const std::vector<AudioClipSpec>& clips);

    /** A live change to one of a clip's effects, as a knob turns: applied to
        the chain it already has, with no resubmission. Message thread. */
    void setClipEffectParams(int clipId, int slotIndex, const EffectParamValues& values);

    /** The hosted plugin in slot @p slotIndex of clip @p clipId's own chain,
        or nullptr. Message thread, for its editor and its state. */
    PluginNode* clipPluginNode(int clipId, int slotIndex);

    /** True, once, after a clip-list submission rebuilt or dropped a clip
        chain holding a plugin: an editor open on one of those plugins is
        drawing something that's gone, and has to be closed. */
    bool takeClipPluginChainsChanged() noexcept { return std::exchange(clipPluginChainsChanged_, false); }

    /** The document now holds @p state for a plugin, taken from the running
        plugin itself: noted, so the next submission doesn't restore it onto
        the plugin it came from. A submission whose state differs from what
        was last noted or loaded restores it - that's how undo reaches a
        plugin. Message thread. */
    void notePluginState(int trackIndex, int slotIndex, const std::string& state);
    void noteClipPluginState(int clipId, int slotIndex, const std::string& state);

    // Metronome (thread-safe atomics). Summed in after the master chain, so
    // it never passes through the master effects or reaches the meter — and
    // the offline renderer has none at all, so it can't reach a bounce.
    void setMetronomeEnabled(bool enabled) { metronome_.setEnabled(enabled); }
    bool isMetronomeEnabled() const        { return metronome_.isEnabled(); }
    void setMetronomeLevel(float level)    { metronome_.setLevel(level); }

    /** Bars of count-in before a recording starts capturing (0 = none). The
        click sounds through the count-in whether or not the metronome is
        otherwise switched on. */
    void setCountInBars(int bars) { countInBars_ = juce::jmax(0, bars); }
    int  countInBars() const noexcept { return countInBars_; }

    // ---- recording (message thread) ----
    /** Arms the recorder. Returns false (and arms nothing) if the current
        audio device has no active input channels. Capturing only actually
        happens while the transport is playing, and only after any count-in
        (see setCountInBars) has elapsed. */
    // ---- what is actually connected (message thread) ----
    /** True if the open audio device actually has input channels — i.e. there
        is something to record audio *from*. Distinct from inputOpenError(),
        which says why opening one failed. */
    bool hasAudioInput() const;

    /**
        Re-opens the audio device asking for input again, and returns true if
        it now has some.

        Exists because the input is opened once at startup, and a permission
        granted *after* that is invisible until something re-asks: the app
        would keep reporting "no audio input" with the microphone switched on
        in System Settings, and the only advice that worked was to restart it.
        Called after a permission grant, so recording can start immediately.

        Falls back to output-only exactly as the constructor does if the input
        still cannot be opened — playback must never be the price of asking.
    */
    bool reopenAudioInput();

    /** Why the audio input could not be opened, or empty if it did.

        Non-empty means the app fell back to output only: playback works,
        recording does not. On macOS the usual cause is a denied microphone
        permission. */
    juce::String inputOpenError() const { return inputOpenError_; }

    /** Arms a take, streamed to @p destination as it is played. Returns false
        if there is no input device or the file could not be opened. */
    bool beginRecording(const juce::File& destination);

    /** True while a count-in is still running — the transport is rolling but
        nothing is being captured yet. */
    bool isCountingIn() const noexcept { return recorder_.leadInRemaining() > 0; }
    /** Stops capturing; the take becomes readable once isRecordingFinished(). */
    void stopRecording()
    {
        recorder_.disarm();
        for (auto& extra : extraRecorders_)
            extra.disarm();
    }

    /** True once every take - the main one and any extra - is finished. */
    bool isRecordingFinished() const noexcept
    {
        if (! recorder_.isFinished())
            return false;
        for (const auto& extra : extraRecorders_)
            if (! extra.isFinished())
                return false;
        return true;
    }

    // ---- extra takes, for recording several tracks at once ----
    /** How many tracks besides the main take can record at the same time. */
    static constexpr int kExtraTakes = kMaxTracks - 1;

    /** Arms extra take @p slot, alongside the main one: written to
        @p destination in @p format (its own inputs), with the same count-in
        and sound trigger. Call before beginRecording, which starts the
        transport. False if the file couldn't be opened. Message thread. */
    bool beginExtraRecording(int slot, const juce::File& destination, const AudioRecorder::Format& format,
                             bool joinNow = false);

    /** A track leaving a take that's running: only its recorder stops, and
        its take is collected with the rest when they're all finished. */
    void stopMainTake() { recorder_.disarm(); }
    void stopExtraTake(int slot)
    {
        if (slot >= 0 && slot < kExtraTakes)
            extraRecorders_[(size_t) slot].disarm();
    }
    bool isMainTakeArmed() const noexcept { return recorder_.isArmed(); }
    bool isExtraTakeArmed(int slot) const noexcept
    {
        return slot >= 0 && slot < kExtraTakes && extraRecorders_[(size_t) slot].isArmed();
    }

    juce::File finishExtraTake(int slot)
    {
        return slot >= 0 && slot < kExtraTakes ? extraRecorders_[(size_t) slot].finishTake() : juce::File {};
    }
    int64_t extraTakeStartSample(int slot) const noexcept
    {
        return slot >= 0 && slot < kExtraTakes ? extraRecorders_[(size_t) slot].startPlayheadSamples() : -1;
    }
    int64_t extraTakeDroppedSamples(int slot) const noexcept
    {
        return slot >= 0 && slot < kExtraTakes ? extraRecorders_[(size_t) slot].droppedSampleCount() : 0;
    }

    /** Sound-activated recording - see AudioRecorder::setSoundTrigger. */
    void setSoundTrigger(float thresholdGain, int64_t stopAfterSilenceSamples)
    {
        recorder_.setSoundTrigger(thresholdGain, stopAfterSilenceSamples);
    }
    bool isWaitingForSound() const noexcept { return recorder_.isWaitingForSound(); }
    bool recordingStoppedOnSilence() const noexcept { return recorder_.stoppedOnSilence(); }
    int64_t recordedSampleCount() const noexcept { return recorder_.recordedSampleCount(); }

    /** Samples lost because the disk could not keep up. Non-zero means the
        take has a gap in it — see AudioRecorder::droppedSampleCount. */
    int64_t recordedDroppedSamples() const noexcept { return recorder_.droppedSampleCount(); }

    /** Where the transport was when capture began, in samples, or -1. */
    int64_t recordedTakeStartSample() const noexcept { return recorder_.startPlayheadSamples(); }

    /** The main take's peaks recorded since last asked, appended to @p out,
        for drawing it as it's recorded. Message thread. */
    void takeLivePeaks(std::vector<AudioRecorder::LivePeak>& out) { recorder_.takeLivePeaks(out); }

    /** Channels the main take is written with, 1 or 2. */
    int recordedChannels() const noexcept { return recorder_.numChannels(); }

    /** How late a recording is against what was playing, as the device
        reports it: its input latency plus its output latency - the sound
        leaves late, is played along to, and comes back in late. 0 with no
        device open. Message thread. */
    int reportedRoundTripSamples();

    /** Measures the true round trip with a click through a loopback cable
        (see LatencyProbe). Message thread; the transport should be stopped. */
    void startLatencyMeasurement() { latencyProbe_.start(sampleRate_.load(std::memory_order_relaxed)); }
    bool isMeasuringLatency() const noexcept { return latencyProbe_.isRunning(); }

    /** The measured round trip in samples, LatencyProbe::kNoSignal if the
        click didn't come back, or LatencyProbe::kPending until it's done. */
    int measuredLatencySamples() const noexcept { return latencyProbe_.result(); }

    /** What takes are recorded as, and from which inputs. The input meter
        follows the same inputs. Message thread, between takes. */
    void setRecordFormat(const AudioRecorder::Format& format)
    {
        recorder_.setFormat(format);
        meterFirstInput_.store(juce::jmax(0, format.firstInput), std::memory_order_relaxed);
        meterChannels_.store(juce::jlimit(1, 2, format.channels), std::memory_order_relaxed);
    }

    /** The device's input channels by name, for choosing which to record. */
    juce::StringArray inputChannelNames();

    /** The loudest input sample on @p channel (0 or 1) since this was last
        asked, as a linear peak, and resets it: what the input meter shows.
        Message thread; the audio thread only raises it. */
    float takeInputPeak(int channel) noexcept
    {
        return channel >= 0 && channel < 2 ? inputPeak_[(size_t) channel].exchange(0.0f, std::memory_order_relaxed) : 0.0f;
    }

    /** Whether @p channel's input reached full scale since this was last
        asked - clipped, or about to - and resets it. */
    /** Keeps the last @p seconds of input while the transport plays, so a
        take nobody recorded can be saved afterwards (0 turns it off, and
        frees the room). Pauses the audio device while the room is made.
        Message thread. */
    void setRetroactiveSeconds(double seconds);
    double retroactiveSeconds() const noexcept { return retroSeconds_; }

    /** The input kept since playback last started or jumped (see
        RetroRecorder), and where it starts on the timeline in samples.
        False if nothing is kept. Message thread. */
    bool copyRecentInput(juce::AudioBuffer<float>& out, int64_t& startPlayhead) const;

    /** The loudest sample on device input @p channel since the last
        resetInputChannelPeaks(), for an armed track's meter: read every
        channel a frame needs, then reset once, so two tracks on one input
        both see it. Message thread. */
    float inputChannelPeak(int channel) const noexcept
    {
        return channel >= 0 && channel < kMeteredInputs ? channelPeak_[(size_t) channel].load(std::memory_order_relaxed) : 0.0f;
    }
    bool inputChannelClipped(int channel) const noexcept
    {
        return channel >= 0 && channel < kMeteredInputs && channelClipped_[(size_t) channel].load(std::memory_order_relaxed);
    }
    void resetInputChannelPeaks() noexcept
    {
        for (int ch = 0; ch < kMeteredInputs; ++ch)
        {
            channelPeak_[(size_t) ch].store(0.0f, std::memory_order_relaxed);
            channelClipped_[(size_t) ch].store(false, std::memory_order_relaxed);
        }
    }
    static constexpr int kMeteredInputs = 32;

    bool takeInputClipped(int channel) noexcept
    {
        return channel >= 0 && channel < 2 && inputClipped_[(size_t) channel].exchange(false, std::memory_order_relaxed);
    }

    /** Closes the take's file and returns it; empty if nothing was captured.
        Valid only after isRecordingFinished() is observed true. */
    juce::File finishRecordedTake() { return recorder_.finishTake(); }

    /** Dry input monitoring: input summed straight to the output, after the
        master bus. Off by default — monitoring a built-in microphone through
        speakers is a feedback loop. Message thread. */
    void setInputMonitoring(bool on) { inputMonitoring_.store(on, std::memory_order_relaxed); }
    bool isInputMonitoring() const noexcept { return inputMonitoring_.load(std::memory_order_relaxed); }
    void setInputMonitorGain(float gain) { inputMonitorGain_.store(gain, std::memory_order_relaxed); }

    // ---- multi-track control (message thread) ----
    int  maxTracks() const noexcept { return kMaxTracks; }
    void setActiveTrackCount(int count);
    void setTrackMuted(int index, bool muted);
    void setTrackSolo(int index, bool solo);

    /** Whether track @p index currently produces sound in the mix: active, not
        muted, and either soloed or with nothing else soloed.

        The rule itself lives in MixerTrack::render — "solo overrides, mute
        always wins" — and this reports the same answer from the same atomics
        rather than restating it. Anything deciding *which* tracks to export as
        stems needs exactly this, and a second copy of the rule would be one
        more thing to drift. */
    bool trackContributesToMix(int index) const noexcept;
    void setTrackGainDb(int index, float gainDb);
    void setTrackPan(int index, float pan);

    /** How many channels the Multitrack mix has (model::Song::mixChannels):
        2 for stereo, up to 8 for 7.1, the speakers speakers::defaultLayout
        gives that many. Every track, bus and the master renders that wide,
        and renderOffline returns that many channels; the device hears the
        mix folded down to stereo (ITU-R BS.775) unless it has as many
        outputs. Changing it suspends the device for a moment and prepares
        everything again, and drops the clips' effect chains: every track's
        clips have to be submitted again after it (setTrackAudioClips), for
        their routes into the new mix as well. True if it changed: every
        effect chain was built again, so any plugin editor open on one has
        to close. Message thread. */
    bool setMixChannels(int channels);

    /** setMixChannels for any mix layout there is: a mix format's speakers
        (speakers::mixLayoutFor), or ambisonics of the first to third order
        (AmbiX: ACN order, SN3D), in which every track is encoded at a
        direction - its speakers', or its panner's - and the device hears
        it decoded to stereo. Anything else is stereo. */
    bool setMixLayout(const juce::AudioChannelSet& layout);

    /** Whether a mix wider than stereo - and a file of more than two
        channels played in the Waveform editor - is heard binaurally, for
        headphones (engine/Binaural.h), rather than folded down for two
        speakers. Only what's heard: an export is as it was. */
    void setBinauralMonitoring(bool on) noexcept { binauralMonitoring_.store(on, std::memory_order_relaxed); }
    bool binauralMonitoring() const noexcept { return binauralMonitoring_.load(std::memory_order_relaxed); }

    /** Which head that's heard with (binaural::Head): MIT's measured KEMAR,
        the default, or Brown and Duda's model. The renderer is made again
        for it, with the callback out. Message thread. */
    void setBinauralHead(binaural::Head head);
    binaural::Head binauralHead() const noexcept { return binauralHead_; }
    int  mixChannels() const noexcept { return mixChannels_; }
    const juce::AudioChannelSet& mixLayout() const noexcept { return mixLayout_; }

    /** Which speakers track @p index's mono and stereo clips play on in a
        mix wider than stereo (model::Track::speakers), and so which pair its
        pan moves it between. Reaches its clips at their next submission
        (setTrackAudioClips). True if the track's effect chain was built
        again for it - becoming panned or no longer, its effects work on
        another width - so a plugin editor open on it has to close. Message
        thread. */
    bool setTrackSpeakers(int index, TrackSpeakers speakers);

    /** Gives track @p index a channel count of its own (model::Track::
        channels): 0 for as wide as the mix, else 1, 2 or a mix format's 4
        to 8. Its clips and effects are that wide, it reaches the mix speaker
        by speaker, and a stem of it is that wide. A track panned around is as
        wide as the mix whatever this says; buses always are, so the app gives
        them 0. Reaches its clips at their next submission. True if its effect
        chain was built again, so a plugin editor open on it has to close.
        Message thread. */
    bool setTrackChannels(int index, int channels);

    /** The speakers track @p index renders on: its own channel count's, or
        the mix's. */
    juce::AudioChannelSet trackLayout(int index) const;

    /** What renderOffline of @p soloTrack comes out as: a stem of a track of
        its own channel count is that track's speakers, anything else the
        mix's. */
    juce::AudioChannelSet renderLayout(int soloTrack) const;

    /** A track a render with OfflineRenderOptions::objects puts after the
        mix, and how many channels its source is: one, or a stereo pair. */
    struct ObjectTrack
    {
        int track    = 0;
        int channels = 1;

        bool operator==(const ObjectTrack&) const = default;
    };

    /** The tracks that render as objects, in the order their channels come
        after the mix: each panned around a surround or ambisonic mix,
        sounding, and going straight to the master rather than a bus.
        Message thread. */
    std::vector<ObjectTrack> objectTracks() const;

    /** Where a track panned around a surround mix (TrackSpeakers::Panned)
        is: @p angleDegrees around the listener (0 ahead, negative left, 180
        behind), a stereo source's two channels @p widthDegrees apart (0-180),
        @p lfe (0-1) of it sent to the LFE, and in an ambisonic mix,
        @p elevationDegrees up (-90 to 90). Message thread. */
    void setTrackSurroundPan(int index, float angleDegrees, float widthDegrees, float lfe, float elevationDegrees = 0.0f);

    /** One send from a track to a bus (engine/MixRouting.h), by indices. */
    struct SendSpec
    {
        int   bus      = -1;
        float gainDb   = 0.0f;
        bool  preFader = false;
    };

    /** Track @p index's routing: whether it's a bus, which bus its output
        feeds (-1 for the master), and its sends (at most
        mixrouting::kMaxSends). Message thread. */
    void setTrackRouting(int index, bool isBus, int outputBus, const std::vector<SendSpec>& sends);

    /** Track @p index's sidechains: effect slot @c first listens to track
        @c second (at most mixrouting::kMaxKeys). Message thread. */
    void setTrackSidechains(int index, const std::vector<std::pair<int, int>>& slotAndSource);

    /** Replaces the whole tempo map (engine::TempoMap::setTempoChanges):
        built here on the message thread and installed by the audio thread at
        the start of its next block, without allocating there. */
    void setTempoChanges(const std::vector<TempoChange>& changes);

    /** The tempo of @p file's performance (engine/TempoDetect.h), from the
        file as it is on disk. Message thread; decodes the whole file. */
    TempoEstimate detectFileTempo(const juce::File& file);

    /** Replaces a track's automation curves. Sample-accurate: the track
        ramps them across each block itself rather than the UI poking a
        value in every 33ms. Pass nullptr-equivalent (an empty set) to
        clear. Message thread. */
    void setTrackAutomation(int index, const TrackAutomation& curves);

    /** Replaces a track's insert chain with nodes of these kinds, in order.
        Structural only: rebuilding allocates (on this thread) and resets every
        tail in the chain, so parameter changes must go through the setters
        below instead. A no-op when the structure already matches, which is
        what keeps an unrelated document edit from glitching a delay tail. */
    /** Returns true if the chain was actually rebuilt — which destroys the
        old nodes, hosted plugins included. The caller must close anything
        pointing at them first (see MainComponent::closePluginEditors): an
        editor outliving its processor is a crash, not a glitch. */
    bool setTrackEffectChain(int index, const std::vector<EffectSlotSpec>& slots);

    /** The plugin host, for the UI's browser and scan. Message thread. */
    PluginHost& pluginHost() noexcept { return pluginHost_; }

    /** Applies one chain slot's parameters, addressed by position. Safe from
        the message thread: these are atomics inside nodes it built and still
        holds a pointer to. Addressed by index rather than by kind so a chain
        with two filters is editable at all. */
    void setTrackEffectSlotParams(int index, int slotIndex, const EffectParamValues& values);

    /** The latest any active track's effects make it, in samples: what every
        track is delayed to line up with. Audio thread, or with the device
        suspended. */
    int latestTrackLatency() noexcept;

    /** The routing as it stands, for this block: one node per track. */
    void snapshotRouting(std::array<mixrouting::Node, kMaxTracks>& nodes) noexcept;

    /** One parameter of one slot, by id, if that slot is still @p kind.
        For a parameter being written while its lane is set aside, which the
        slot's static values leave out. */
    void setTrackEffectParam(int index, int slotIndex, EffectKind kind, const std::string& paramId, float value);

    /** A hosted plugin in a track's chain, for opening its editor. nullptr if
        that slot isn't a plugin (or the chain is a rebuild behind). Message
        thread. */
    PluginNode* trackPluginNode(int index, int slotIndex);

    // The master bus's insert chain, after every track and before the
    // mastering rack: built, handed over and set as a track's chain is (see
    // setTrackEffectChain and the setters after it). Message thread.
    bool        setMasterEffectChain(const std::vector<EffectSlotSpec>& slots);
    void        setMasterEffectSlotParams(int slotIndex, const EffectParamValues& values);
    void        noteMasterPluginState(int slotIndex, const std::string& state);
    PluginNode* masterPluginNode(int slotIndex);

    /** Housekeeping to run periodically on the message thread (frees retired clips and chains). */
    void pump() noexcept;

    /** Re-opens the output device the system currently considers default,
        if that isn't the one already open. Returns the device's name when it
        switched, or an empty string when nothing needed doing.

        This exists because JUCE opens a device *by name* and then keeps it.
        initialiseWithDefaultDevices() picks the default that was current at
        launch, so plugging in headphones afterwards changes the system
        default while the app carries on holding the built-in speakers —
        which is heard as the app ignoring the headphones entirely.

        Message thread only: it closes and re-opens the audio device. */
    juce::String followSystemDefaultOutput();

    /** The system's current default output device name, or empty if that
        can't be determined. */
    juce::String systemDefaultOutputName();


    /** Renders @p lengthBeats of the project starting at @p startBeats, offline
        and faster than real time, through **the same processBlock() the device
        callback uses**.

        That sharing is the whole point rather than an optimisation. The old
        export re-implemented the signal path by hand and had silently drifted
        from it: it omitted audio clips entirely, every clip after the first,
        every per-track effect chain, and the master EQ. Any export built as a
        second copy of the mixer will drift again the next time either side
        changes; one that calls the mixer cannot.

        Message thread only, and it **suspends the audio device for its
        duration** — the engine's mixer state is single-writer by design, so
        rendering while the device thread is also in processBlock() would be a
        data race. Playback stops for the length of the render and the
        transport is restored afterwards.

        Deliberately excludes the metronome, matching what you'd want exported
        and what the device callback already keeps outside the master bus.

        A struct rather than a growing list of positional arguments: rendering
        a stem differs from rendering the mix in two more ways, and five
        anonymous values at a call site is where transposition bugs live. */
    struct OfflineRenderOptions
    {
        double startBeats  = 0.0;
        double lengthBeats = 0.0;

        /** Renders at this rate instead of the device's; 0 means the device's.
            The whole engine is re-prepared for it, so the effects and
            any hosted plugins all run natively at the export rate rather than
            the mix being resampled afterwards — which is both simpler and
            better, since the only resampler here is the linear one in
            AudioEdits: fine for placing a clip, not fine for a master. */
        double sampleRate = 0.0;

        int blockSize = 512;

        /** Renders only this track, for a stem; -1 renders the whole mix.

            The track still decides for itself whether it sounds — mute, solo
            and gain all apply exactly as they do live, because this only
            changes *which* tracks are asked to render, not what they do when
            asked. */
        int soloTrack = -1;

        /** Whether the master bus runs: the master filter, delay, reverb, EQ,
            the mastering rack and the master gain.

            False for stems. Running the mastering rack's limiter on each stem
            separately would limit the material once per stem and leave the set
            summing to something quite unlike the mix — stems are pre-master by
            definition, and the master file is where that processing belongs. */
        bool applyMasterBus = true;

        /** For a mix: the tracks panned around that go straight to the master
            (objectTracks) left out of it and put after it instead, each its
            source as it leaves its fader - one channel or two - as ADM objects
            carry them. They skip the master bus; their sends still feed the
            buses. Nothing changes when no track is one. */
        bool objects = false;

        /** Called periodically from whichever thread is rendering, with
            progress in 0..1. Return false to cancel.

            Cancelling still restores the engine - the device callback comes
            back, the transport is put back, and everything is re-prepared for
            the device's rate - and renderOffline then returns an **empty**
            buffer. Empty rather than partial on purpose: a caller that wrote
            whatever it got back would otherwise produce a truncated file and
            report success. */
        std::function<bool (double)> onProgress;
    };

    juce::AudioBuffer<float> renderOffline(const OfflineRenderOptions& options);

    juce::String loadedClipName() const             { return loadedClipName_; }
    double       loadedClipSeconds() const noexcept { return loadedClipSeconds_; }

    // ---- lock-free UI readouts ----
    bool    isPlaying() const noexcept       { return transport_.playingForUI(); }

    /** Play-at-speed: how fast the song plays, 1 being normal, kept to
        Varispeed's range. Pitch follows, as on tape. Ignored while recording
        or counting in, where what's heard must be what's captured. Any thread. */
    void   setPlaySpeed(double speed) noexcept { playSpeed_.store(Varispeed::clampSpeed(speed), std::memory_order_relaxed); }
    double playSpeed() const noexcept          { return playSpeed_.load(std::memory_order_relaxed); }
    int64_t playheadSamples() const noexcept { return transport_.playheadForUI(); }
    double  sampleRate() const noexcept      { return sampleRate_.load(std::memory_order_relaxed); }
    float   masterPeak(int channel) const noexcept { return master_.peak(channel); }
    LiveLoudness masterLoudness() const noexcept { return master_.loudness(); }
    void    resetMasterLoudness() noexcept { master_.resetLoudness(); }
    double  masterCorrelation() const noexcept { return master_.correlation(); }
    void    masterScope(std::vector<std::pair<float, float>>& out) const { master_.scope(out); }
    /** Gain reduction the mastering rack's limiter is applying, in dB. */
    float   masteringReductionDb() const noexcept { return mastering_.currentReductionDb(); }

    /** The whole mastering rack in one call — it's a single settings struct
        on the document, so pushing it field-by-field would just be more ways
        to forget one. Message thread; every setter underneath is an atomic. */
    void setMastering(const model::MasteringSettings& s)
    {
        mastering_.setEnabled(s.enabled);
        mastering_.setLowShelf(s.lowShelfHz, s.lowShelfDb);
        mastering_.setPeak(s.peakHz, s.peakDb, s.peakQ);
        mastering_.setHighShelf(s.highShelfHz, s.highShelfDb);
        mastering_.setExciter(s.exciterAmount, s.exciterCrossoverHz);
        mastering_.setWidth(s.width);
        mastering_.setReverb(s.reverbAmount, s.reverbRoomSize);
        mastering_.setMaximizer(s.maximizerInputDb, s.maximizerCeilingDb, s.maximizerReleaseMs);
        mastering_.setOutputGainDb(s.outputGainDb);
    }
    float   trackPeak(int index, int channel) const noexcept
    {
        return (index >= 0 && index < kMaxTracks) ? tracks_[(size_t) index].peak(channel) : 0.0f;
    }

    // ---- juce::AudioIODeviceCallback ----
    void audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                          int numInputChannels,
                                          float* const* outputChannelData,
                                          int numOutputChannels,
                                          int numSamples,
                                          const juce::AudioIODeviceCallbackContext& context) override;
    /** Dry input straight to the output, ramped. Called from the device
        callback after processBlock — see the comment there. */
    void mixInputMonitoring(juce::AudioBuffer<float>& output,
                            const float* const* inputChannelData,
                            int numInputChannels, int numSamples) noexcept;

    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

private:
    void drainCommandQueue() noexcept;

    /** One block of the mixer: tracks, file player, master chain,
        transport advance. Shared verbatim by the device callback and
        renderOffline() so an export cannot drift from what's heard — see
        renderOffline's comment for why that sharing is the design and not a
        convenience.

        The metronome is deliberately *not* here: it sits outside the
        master bus so it stays off the meter and out of exports. */
    /** @p soloTrack renders only that track (-1 = all), and @p applyMasterBus
        runs the master chain. Both defaulted, so the device callback's call is
        unchanged — this exists for offline stem rendering. */
    void processBlock(juce::AudioBuffer<float>& output, const ProcessContext& context,
                      int soloTrack = -1, bool applyMasterBus = true) noexcept;

    /** Prepares every node for @p sampleRate / @p blockSize. Called on device
        start, and again either side of an offline render — re-preparing
        resets every delay line and reverb tail, so a render starts from
        silence rather than inheriting whatever was ringing when it began,
        and playback afterwards doesn't inherit the render's tails either. */
    void prepareAll(double sampleRate, int blockSize);

    /** Decodes @p file fully into RAM. Returns nullptr if it can't be read. Message thread. */
    std::unique_ptr<ClipData> decodeAudioFile(const juce::File& file);

    /** Clips at least this long play from disk (engine/ClipStream.h) rather
        than being decoded into RAM. Below it a whole decode is small, and
        plays with no chance of a gap after a jump. */
    static constexpr double kStreamClipsFromSeconds = 60.0;

    /** @p file as a stream if it's at least kStreamClipsFromSeconds long, or
        nullptr (too short, or unreadable). Message thread. */
    std::shared_ptr<ClipData> openStreamedClip(const juce::File& file);

    /** A clip ready to play — streamed if long, decoded if not — cached by
        absolute path, so repeated calls (even from different tracks) reuse
        the same ClipData instead of re-reading the file. Message thread only;
        the cache is never touched from the audio thread. */
    std::shared_ptr<ClipData> decodeOrGetCached(const juce::File& file);

    juce::AudioDeviceManager          deviceManager_;
    juce::AudioFormatManager          formatManager_;
    rt::SpscRingBuffer<EngineCommand> commandQueue_ { 1024 };

    // Loads long clips' audio from disk ahead of where they play. Declared
    // before the tracks and the decode cache, which hold the streams, so it
    // is torn down after them.
    juce::TimeSliceThread streamThread_ { "SoundSpliceClipStreams" };
    ClipStreamer          streamer_ { streamThread_ };

    std::array<MixerTrack, kMaxTracks> tracks_;

    AudioFilePlayerNode filePlayer_;
    ReferenceAB         reference_;
    AuditionPlayer      audition_;
    ChainHandoff        masterChain_; // see setMasterEffectChain
    MasteringProcessor  mastering_;
    MasterBusNode       master_;
    Transport           transport_;

    std::atomic<double> sampleRate_ { 0.0 };

    juce::String  inputOpenError_;

    AudioRecorder recorder_;
    std::array<AudioRecorder, kMaxTracks - 1> extraRecorders_; // see beginExtraRecording

    // Drains the recorder's FIFO to disk. Started once and left running: it
    // idles when nothing is recording, and starting a thread at the moment the
    // user hits record is exactly when not to be doing it.
    juce::TimeSliceThread recordWriterThread_ { "SoundSpliceRecordWriter" };

    std::atomic<bool>  inputMonitoring_  { false };
    std::atomic<float> inputMonitorGain_ { 1.0f };
    float              monitorGainRamp_  = 0.0f; // audio thread only; see the callback
    Metronome     metronome_;
    int           countInBars_ = 0; // message thread only; read when arming

    /** The count-in for a take about to be armed, in samples, from the tempo
        in force where it will start. Message thread. */
    int64_t countInLeadInSamples() const;

    /** Rebuilds and submits a track's chain from chainStructure_. Message
        thread. Also called when the device (re)starts, since a chain must be
        prepared for the sample rate it will actually run at - @p rate when
        given (prepareAll's, which for an offline render isn't the device's),
        otherwise the device's. */
    void rebuildTrackEffectChain(int index, double rate = 0.0);

    // Message-thread view of each track's chain: the structure it was built
    // from, and a pointer to the chain last submitted. The pointer is how
    // parameter setters reach live nodes — safe because the newest chain is
    // never the one being reclaimed.
    std::array<std::vector<EffectSlotSpec>, kMaxTracks> chainStructure_;

    // And each slot's settings as last set, so a rebuild can give them back.
    // A rebuild makes fresh nodes from chainStructure_, which is only the
    // chain's shape: without these every effect came back at its defaults.
    // That mattered most in renderOffline, whose prepareAll rebuilds every
    // chain just before rendering - an export ran each track's effects at
    // their defaults rather than as set, until the next edit happened to
    // resend them, which an export never waits for.
    std::array<std::vector<EffectParamValues>, kMaxTracks> chainParams_;

    // The same for the master chain.
    std::vector<EffectSlotSpec>    masterChainStructure_;
    std::vector<EffectParamValues> masterChainParams_;
    EffectChain*                   submittedMasterChain_ = nullptr;
    void                           rebuildMasterEffectChain(double rate = 0.0);

    /** Each clip's effect chain, by clip id: kept across clip-list
        resubmissions, so an unrelated edit doesn't rebuild a clip's effects
        and cut their tails, and rebuilt only when the kinds in it change.
        Message thread; the audio thread sees a chain only through the slot
        that shares it. */
    struct ClipChain
    {
        int                          track = -1;
        std::vector<EffectSlotSpec>  shape;
        std::shared_ptr<EffectChain> chain;

        bool hasPlugin() const
        {
            return std::any_of(shape.begin(), shape.end(),
                               [](const EffectSlotSpec& s) { return s.kind == EffectKind::Plugin; });
        }
    };
    bool clipPluginChainsChanged_ = false;

    // What a sidechain listens to when its source hasn't rendered this block
    // (it's muted, left out of a stem, or caught in a loop): silence.
    juce::AudioBuffer<float> silentKey_;

    /** @p file decoded and stretched along @p warp, pitch kept, for a warped
        clip: made once per file and stretch and cached, since stretching a
        file is far too slow to repeat on every edit. What it depends on is
        the tempo under the file (WarpCurve::profile), so moving a clip or
        changing the tempo elsewhere reuses it. One tempo throughout that
        stretches by (almost) 1 is the file as decoded. */
    std::shared_ptr<ClipData> warpedOrGetCached(const juce::File& file, const WarpCurve& warp);

    struct WarpedClip
    {
        double                    stretch = 1.0;  // under one tempo; 0 under several
        double                    sourceBpm = 0.0; // under several, with their profile
        std::vector<TempoChange>  profile;
        std::shared_ptr<ClipData> data;
    };
    std::map<juce::String, std::vector<WarpedClip>> warpCache_; // by path, a few stretches each
    std::map<juce::String, double>                  warpFileSeconds_; // by path: how long a warped file is

    // Tempo maps on their way to the audio thread, and back to be freed.
    rt::SpscRingBuffer<TempoMap*> tempoInbox_   { 8 };
    rt::SpscRingBuffer<TempoMap*> tempoReclaim_ { 16 };
    void installIncomingTempoMap() noexcept;

    /** One slot's node: a built-in, or the plugin it names, loaded here on
        the message thread with its saved state (a plugin missing on this
        machine passes audio through, keeping later slots in place). */
    std::unique_ptr<EffectProcessor> makeSlotNode(const EffectSlotSpec& spec);
    std::map<int, ClipChain> clipChains_;

    // The input meter's readings, raised by the audio thread each block and
    // taken (and reset) by the UI: see takeInputPeak.
    std::array<std::atomic<float>, 2> inputPeak_ {};
    std::array<std::atomic<bool>, 2>  inputClipped_ {};
    std::array<std::atomic<float>, 32> channelPeak_ {};    // per device input: see inputChannelPeak
    std::array<std::atomic<bool>, 32>  channelClipped_ {};
    std::atomic<int>                  meterFirstInput_ { 0 };
    std::atomic<int>                  meterChannels_ { 2 };

    RetroRecorder retro_;
    LatencyProbe  latencyProbe_;
    double        retroSeconds_ = 0.0;
    void meterInput(const float* const* inputChannelData, int numInputChannels, int numSamples) noexcept;

    std::shared_ptr<EffectChain> clipChainFor(int trackIndex, const AudioClipSpec& spec);
    PluginHost                                         pluginHost_;
    std::array<EffectChain*, kMaxTracks>                submittedChain_ {};
    int                                                 currentBlockSize_ = 512;

    // Play-at-speed (see setPlaySpeed and renderAtSpeed). The buffers are
    // sized in prepareAll; the audio thread only reads and writes them.
    std::atomic<double>      playSpeed_ { 1.0 };
    Varispeed                varispeed_;
    juce::AudioBuffer<float> varispeedScratch_;
    bool                     varispeedActive_ = false; // audio thread only

    /** Renders the song at playSpeed_ into @p output, through varispeed_.
        Audio thread. */
    void renderAtSpeed(juce::AudioBuffer<float>& output, double speed, int numSamples) noexcept;

    // The mix's width and speakers (see setMixChannels). Changed only with
    // the device callback removed, so the audio thread reads them plainly.
    int                   mixChannels_ = 2;
    juce::AudioChannelSet mixLayout_   = juce::AudioChannelSet::stereo();

    // What the mix is worked out into for it: the groups a built-in effect
    // runs on (speakers::channelGroups), how each channel folds down to a
    // stereo device, and which meter bar it shows on.
    std::vector<std::pair<int, int>>                            mixGroups_ { { 0, 2 } };
    std::array<speakers::StereoGain, speakers::kMaxMixChannels> foldGains_ {};

    // Where a mix wider than the device is rendered before it's folded
    // down: sized in prepareAll, generously, since a device may hand over
    // more than the block it promised.
    juce::AudioBuffer<float> mixScratch_;

    // Heard on headphones instead (setBinauralMonitoring): the renderer,
    // prepared for the mix in prepareAll, and the ears' buffer for a block
    // played at speed. binauralWasOn_ is the audio thread's, to start the
    // renderer from silence when it's switched on.
    std::atomic<bool>        binauralMonitoring_ { false };
    binaural::Head           binauralHead_ = binaural::Head::Measured; // the message thread's
    BinauralRenderer         binaural_;
    juce::AudioBuffer<float> binauralScratch_;
    bool                     binauralWasOn_ = false;

    /** The mix as the device hears it, into its first two channels: the
        ears' hearing of it, or folded down. Audio thread. */
    void mixForDevice(const juce::AudioBuffer<float>& mix, juce::AudioBuffer<float>& device, int numSamples) noexcept;

    std::array<TrackSpeakers, kMaxTracks> trackSpeakers_ {};
    std::array<int, kMaxTracks>           trackChannels_ {}; // setTrackChannels's: 0 as the mix

    // Rendering objects (OfflineRenderOptions::objects): where each track's
    // channels start in objectBlock_ (-1 for one that isn't an object), set
    // only while a render has the callback out.
    std::array<int, kMaxTracks> objectChannel_ = [] { std::array<int, kMaxTracks> a {}; a.fill(-1); return a; }();
    juce::AudioBuffer<float>    objectBlock_;
    std::array<std::pair<int, int>, kMaxTracks> routesKey_ {};  // what each track's routes were made for

    /** Whether track @p index is panned around the mix: on Panned, in a
        mix wider than stereo. */
    bool isPanned(int index) const noexcept;

    /** Sets track @p index's pan pair from its speakers in this mix. */
    void updatePanPair(int index) noexcept;

    /** Hands track @p index how its channels reach the mix's: none for a
        track as wide as it, which goes in place. Only when that's changed,
        through its queue; or with @p now, at once, which is only for while
        the audio thread isn't running (when tracks are prepared). */
    void pushTrackRoutes(int index, bool now = false);

    /** Prepares track @p index for the channel count trackLayout now gives
        it, with the callback out: its chain and its clips' built again. */
    void setTrackChannelsNow(int index);

    /** Adds @p mix folded down (foldGains_) into @p device's first two
        channels. Audio thread. */
    void foldForDevice(const juce::AudioBuffer<float>& mix, juce::AudioBuffer<float>& device,
                       int numSamples) const noexcept;

    /** Folds @p block down into its own first two channels. Audio thread. */
    void foldInPlace(juce::AudioBuffer<float>& block, int numSamples) const noexcept;

    /** makeSlotNode for a chain of @p groups (speakers::channelGroups): a
        built-in made wide (WideNode) for more than one. */
    std::unique_ptr<EffectProcessor> makeChainNode(const EffectSlotSpec& spec,
                                                   const std::vector<std::pair<int, int>>& groups);

    juce::String loadedClipName_;
    double       loadedClipSeconds_ = 0.0;

    // Decoded-audio cache, keyed by absolute path (message thread only) — see
    // decodeOrGetCached.

    std::map<juce::String, std::shared_ptr<ClipData>> audioDecodeCache_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioEngine)
};

} // namespace soundsplice::engine
