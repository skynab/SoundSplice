#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <juce_audio_formats/juce_audio_formats.h>

#include "engine/AudioEngine.h"
#include "engine/AudioExport.h"
#include "engine/SpeakerLayout.h"
#include "model/EffectParams.h"

#include <cmath>

// Tracks of their own channel count (model::Track::channels), as REAPER's
// are: a track's clips and effects as wide as it is, then into the mix
// speaker by speaker, and a stem of it as wide as it is.

using namespace soundsplice;
using Catch::Matchers::WithinAbs;
using S = juce::AudioChannelSet;

namespace
{
    struct JuceFixture
    {
        juce::ScopedJuceInitialiser_GUI juce;
    };

    constexpr double kRate = 48000.0;

    /** What channel @p ch of a test file holds: the same 220 Hz sine on
        every channel, each at its own level. */
    float levelOf(int ch) { return 0.06f * (float) (ch + 1); }

    /** A 4 s file of @p channels channels for @p layout's speakers. */
    juce::File writeChannels(const juce::File& file, int channels, const S& layout = {})
    {
        juce::AudioBuffer<float> audio(channels, (int) (kRate * 4.0));
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const auto v = (float) std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / kRate);
            for (int ch = 0; ch < channels; ++ch)
                audio.setSample(ch, i, levelOf(ch) * v);
        }
        engine::ExportOptions options;
        options.sampleRate    = kRate;
        options.bitsPerSample = 32;
        options.channelLayout = layout;
        REQUIRE(engine::writeAudioFile(file, audio, options));
        return file;
    }

    void playFile(engine::AudioEngine& engine, const juce::File& file, int track = 0, int clipId = 1)
    {
        engine::AudioClipSpec clip;
        clip.file        = file;
        clip.lengthBeats = 8.0;
        clip.clipId      = clipId;
        REQUIRE(engine.setTrackAudioClips(track, { clip }));
    }

    /** The mix, or with @p stem just that track, as a stem is rendered. */
    juce::AudioBuffer<float> render(engine::AudioEngine& engine, int stem = -1)
    {
        engine::AudioEngine::OfflineRenderOptions options;
        options.lengthBeats    = 8.0;
        options.sampleRate     = kRate;
        options.soloTrack      = stem;
        options.applyMasterBus = stem < 0;
        return engine.renderOffline(options);
    }

    float middlePeak(const juce::AudioBuffer<float>& buffer, int ch)
    {
        const int from = buffer.getNumSamples() / 4, count = buffer.getNumSamples() / 4;
        return buffer.getMagnitude(ch, from, count);
    }

    /** Amplify by @p db, as track @p track's only effect. */
    void amplify(engine::AudioEngine& engine, int track, float db)
    {
        auto slot           = model::makeEffectSlot(model::EffectKind::Amplify);
        slot.enabled        = true;
        slot.amplify.gainDb = db;
        engine::EffectSlotSpec shape;
        shape.kind = slot.kind;
        engine.setTrackEffectChain(track, { shape });
        engine.setTrackEffectSlotParams(track, 0, model::effectParamValues(slot));
    }
}

TEST_CASE("A mono track plays its clips as one channel, placed in the mix by its pan", "[gui][multichannel][trackchannels]")
{
    JuceFixture               fixture;
    const juce::TemporaryFile stereo(".wav");
    engine::AudioEngine       engine(false);
    playFile(engine, writeChannels(stereo.getFile(), 2));
    engine.setActiveTrackCount(1);

    // As wide as the mix: each side in its place.
    auto rendered = render(engine);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(levelOf(0), 0.003));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(levelOf(1), 0.003));

    // Mono: the two summed at half, in the middle of the pair.
    REQUIRE(engine.setTrackChannels(0, 1));
    CHECK(engine.trackLayout(0) == S::mono());
    playFile(engine, stereo.getFile()); // its clips are submitted again for the width
    const float mono = 0.5f * (levelOf(0) + levelOf(1));
    rendered         = render(engine);
    REQUIRE(rendered.getNumChannels() == 2);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(mono, 0.003));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(mono, 0.003));

    // Panned hard left, it's all on the left.
    engine.setTrackPan(0, -1.0f);
    rendered = render(engine);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(mono, 0.003));
    CHECK(middlePeak(rendered, 1) < 1.0e-4f);

    // Its stem is one channel.
    engine.setTrackPan(0, 0.0f);
    const auto stem = render(engine, 0);
    REQUIRE(stem.getNumChannels() == 1);
    CHECK_THAT(middlePeak(stem, 0), WithinAbs(mono, 0.003));

    // Back to the mix's width, it's as it was.
    REQUIRE(engine.setTrackChannels(0, 0));
    playFile(engine, stereo.getFile());
    rendered = render(engine);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(levelOf(0), 0.003));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(levelOf(1), 0.003));
    CHECK(render(engine, 0).getNumChannels() == 2);
}

TEST_CASE("A stereo track in a 5.1 mix runs its effects on its pair, then goes to its speakers", "[gui][multichannel][trackchannels]")
{
    JuceFixture               fixture;
    const juce::TemporaryFile stereo(".wav");
    engine::AudioEngine       engine(false);
    engine.setMixChannels(6);

    REQUIRE(engine.setTrackChannels(0, 2));
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Surround);
    amplify(engine, 0, -6.0f);
    playFile(engine, writeChannels(stereo.getFile(), 2));
    engine.setActiveTrackCount(1);
    CHECK(engine.trackLayout(0) == S::stereo());

    // Turned down by its effect on its own two channels, on Ls and Rs.
    const float down     = juce::Decibels::decibelsToGain(-6.0f);
    auto        rendered = render(engine);
    REQUIRE(rendered.getNumChannels() == 6);
    for (int ch : { 0, 1, 2, 3 })
        CHECK(middlePeak(rendered, ch) < 1.0e-4f);
    CHECK_THAT(middlePeak(rendered, 4), WithinAbs(levelOf(0) * down, 0.003));
    CHECK_THAT(middlePeak(rendered, 5), WithinAbs(levelOf(1) * down, 0.003));

    // Its speakers moved, at once: to the front pair.
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Front);
    rendered = render(engine);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(levelOf(0) * down, 0.003));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(levelOf(1) * down, 0.003));
    CHECK(middlePeak(rendered, 4) < 1.0e-4f);

    // Through a bus as wide as the mix, and a send to another, pre-fader:
    // each gets it on the track's speakers.
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Surround);
    engine.setTrackRouting(0, false, 1, { { 2, 0.0f, true } });
    engine.setTrackRouting(1, true, -1, {});
    engine.setTrackRouting(2, true, -1, {});
    engine.setTrackAudioClips(1, {});
    engine.setTrackAudioClips(2, {});
    engine.setTrackGainDb(0, -60.0f); // the send is before the fader: still there
    engine.setActiveTrackCount(3);
    rendered = render(engine);
    CHECK_THAT(middlePeak(rendered, 4), WithinAbs(levelOf(0) * down, 0.004));
    CHECK_THAT(middlePeak(rendered, 5), WithinAbs(levelOf(1) * down, 0.004));
    CHECK(middlePeak(rendered, 0) < 1.0e-4f);

    // A stem of it is its pair, as it leaves its fader.
    engine.setTrackGainDb(0, 0.0f);
    const auto stem = render(engine, 0);
    REQUIRE(stem.getNumChannels() == 2);
    CHECK_THAT(middlePeak(stem, 0), WithinAbs(levelOf(0) * down, 0.003));
    CHECK_THAT(middlePeak(stem, 1), WithinAbs(levelOf(1) * down, 0.003));
}

TEST_CASE("A 5.1 track in a stereo mix is folded down into it, and its stem is 5.1", "[gui][multichannel][trackchannels]")
{
    JuceFixture               fixture;
    const juce::TemporaryFile surround(".wav");
    engine::AudioEngine       engine(false);
    const auto                fivePointOne = S::create5point1();

    REQUIRE(engine.setTrackChannels(0, 6));
    amplify(engine, 0, -6.0f);
    playFile(engine, writeChannels(surround.getFile(), 6, fivePointOne));
    engine.setActiveTrackCount(1);
    CHECK(engine.trackLayout(0) == fivePointOne);
    CHECK(engine.renderLayout(0) == fivePointOne);
    CHECK(engine.renderLayout(-1) == S::stereo());

    // The mix: each speaker folded down as BS.775 has it, after the
    // effect has turned all six down.
    const float down   = juce::Decibels::decibelsToGain(-6.0f);
    const auto  folded = engine::speakers::stereoFoldDown(fivePointOne);
    float       left = 0.0f, right = 0.0f;
    for (int ch = 0; ch < 6; ++ch)
    {
        left += levelOf(ch) * folded[(size_t) ch].left;
        right += levelOf(ch) * folded[(size_t) ch].right;
    }
    const auto rendered = render(engine);
    REQUIRE(rendered.getNumChannels() == 2);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(left * down, 0.004));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(right * down, 0.004));

    // Its stem: all six, in place.
    const auto stem = render(engine, 0);
    REQUIRE(stem.getNumChannels() == 6);
    for (int ch = 0; ch < 6; ++ch)
    {
        INFO(ch);
        CHECK_THAT(middlePeak(stem, ch), WithinAbs(levelOf(ch) * down, 0.003));
    }
}

TEST_CASE("A track panned around is as wide as the mix, whatever its channel count", "[gui][multichannel][trackchannels]")
{
    JuceFixture         fixture;
    engine::AudioEngine engine(false);
    engine.setMixChannels(6);

    REQUIRE(engine.setTrackChannels(0, 2));
    CHECK(engine.trackLayout(0) == S::stereo());
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Panned);
    CHECK(engine.trackLayout(0) == S::create5point1());
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Front);
    CHECK(engine.trackLayout(0) == S::stereo());

    // A count that isn't a track's is the mix's; the mix's own is no change.
    CHECK_FALSE(engine.setTrackChannels(1, 3));
    CHECK(engine.trackLayout(1) == S::create5point1());
    CHECK_FALSE(engine.setTrackChannels(1, 6));
    CHECK(engine.trackLayout(1) == S::create5point1());
}
