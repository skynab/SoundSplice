#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <juce_audio_formats/juce_audio_formats.h>

#include "engine/Adm.h"
#include "engine/AudioEngine.h"
#include "engine/AudioExport.h"
#include "engine/Binaural.h"
#include "engine/KemarHrtf.h"
#include "engine/ClipRouting.h"
#include "engine/ExportLoudness.h"
#include "engine/SpeakerLayout.h"
#include "model/EffectParams.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>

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
        every channel, each at its own level, so a channel that turns up
        somewhere else says which it was. */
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

    /** Track @p track playing @p file for 8 beats (4 s at 120). */
    void playFile(engine::AudioEngine& engine, const juce::File& file, int track = 0, int clipId = 1)
    {
        engine::AudioClipSpec clip;
        clip.file        = file;
        clip.lengthBeats = 8.0;
        clip.clipId      = clipId;
        REQUIRE(engine.setTrackAudioClips(track, { clip }));
    }

    juce::AudioBuffer<float> render(engine::AudioEngine& engine)
    {
        engine::AudioEngine::OfflineRenderOptions options;
        options.lengthBeats = 8.0;
        options.sampleRate  = kRate;
        return engine.renderOffline(options);
    }

    /** Channel @p ch's loudest sample in the middle of @p buffer. */
    float middlePeak(const juce::AudioBuffer<float>& buffer, int ch)
    {
        const int from = buffer.getNumSamples() / 4, count = buffer.getNumSamples() / 4;
        return buffer.getMagnitude(ch, from, count);
    }

    /** Gain of clip channel @p source into mix channel @p output. */
    float gainOf(const engine::ClipRoutes& routes, int output, int source)
    {
        for (int t = 0; t < routes.count[(size_t) output]; ++t)
            if (routes.terms[(size_t) output][(size_t) t].source == source)
                return routes.terms[(size_t) output][(size_t) t].gain;
        return 0.0f;
    }

    int termsInto(const engine::ClipRoutes& routes, int output) { return routes.count[(size_t) output]; }

    const S fivePointOne = S::create5point1();
    const S sevenPointOne = engine::speakers::defaultLayout(8); // L R C LFE Ls Rs Lss Rss

    /** An audio device that isn't one: two outputs, called by hand. */
    struct FakeDevice final : juce::AudioIODevice
    {
        FakeDevice() : juce::AudioIODevice("Fake", "Fake") {}
        juce::StringArray getOutputChannelNames() override { return { "L", "R" }; }
        juce::StringArray getInputChannelNames() override { return {}; }
        juce::Array<double> getAvailableSampleRates() override { return { kRate }; }
        juce::Array<int> getAvailableBufferSizes() override { return { 512 }; }
        int getDefaultBufferSize() override { return 512; }
        juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
        void close() override {}
        bool isOpen() override { return true; }
        void start(juce::AudioIODeviceCallback*) override {}
        void stop() override {}
        bool isPlaying() override { return true; }
        juce::String getLastError() override { return {}; }
        int getCurrentBufferSizeSamples() override { return 512; }
        double getCurrentSampleRate() override { return kRate; }
        int getCurrentBitDepth() override { return 24; }
        juce::BigInteger getActiveOutputChannels() const override { return 3; }
        juce::BigInteger getActiveInputChannels() const override { return 0; }
        int getOutputLatencyInSamples() override { return 0; }
        int getInputLatencyInSamples() override { return 0; }
    };
}

TEST_CASE("A mono or stereo clip plays on the track's speakers", "[gui][multichannel]")
{
    using engine::ClipChannels;
    using engine::TrackSpeakers;

    // In a stereo mix, exactly as it always has: every speaker choice is the
    // front pair there.
    for (auto speakers : { TrackSpeakers::Front, TrackSpeakers::Centre, TrackSpeakers::Surround })
    {
        const auto stereo = engine::routeClip(S::stereo(), S::stereo(), ClipChannels::Both, speakers);
        CHECK(gainOf(stereo, 0, 0) == 1.0f);
        CHECK(gainOf(stereo, 1, 1) == 1.0f);
        CHECK(termsInto(stereo, 0) == 1);
        CHECK(termsInto(stereo, 1) == 1);
    }
    const auto swapped = engine::routeClip(S::stereo(), S::stereo(), ClipChannels::Swapped, TrackSpeakers::Front);
    CHECK(gainOf(swapped, 0, 1) == 1.0f);
    CHECK(gainOf(swapped, 1, 0) == 1.0f);
    const auto mono = engine::routeClip(S::mono(), S::stereo(), ClipChannels::Both, TrackSpeakers::Front);
    CHECK(gainOf(mono, 0, 0) == 1.0f);
    CHECK(gainOf(mono, 1, 0) == 1.0f);

    // In 5.1: on its pair, or both channels at half on one speaker.
    const auto surround = engine::routeClip(S::stereo(), fivePointOne, ClipChannels::Both, TrackSpeakers::Surround);
    CHECK(gainOf(surround, 4, 0) == 1.0f);
    CHECK(gainOf(surround, 5, 1) == 1.0f);
    CHECK(termsInto(surround, 0) == 0);
    CHECK(termsInto(surround, 1) == 0);

    const auto centre = engine::routeClip(S::stereo(), fivePointOne, ClipChannels::Both, TrackSpeakers::Centre);
    CHECK(gainOf(centre, 2, 0) == 0.5f);
    CHECK(gainOf(centre, 2, 1) == 0.5f);
    for (int ch : { 0, 1, 3, 4, 5 })
        CHECK(termsInto(centre, ch) == 0);

    const auto monoCentre = engine::routeClip(S::mono(), fivePointOne, ClipChannels::Both, TrackSpeakers::Centre);
    CHECK(gainOf(monoCentre, 2, 0) == 1.0f);
    CHECK(termsInto(monoCentre, 2) == 1);

    const auto lfe = engine::routeClip(S::mono(), fivePointOne, ClipChannels::Both, TrackSpeakers::Lfe);
    CHECK(gainOf(lfe, 3, 0) == 1.0f);

    // A speaker the mix hasn't got: the side pair falls back to the
    // surrounds, the centre of a quad mix to the front.
    const auto side = engine::routeClip(S::stereo(), fivePointOne, ClipChannels::Both, TrackSpeakers::Side);
    CHECK(gainOf(side, 4, 0) == 1.0f);
    CHECK(gainOf(side, 5, 1) == 1.0f);
    const auto quadCentre = engine::routeClip(S::stereo(), S::quadraphonic(), ClipChannels::Both, TrackSpeakers::Centre);
    CHECK(gainOf(quadCentre, 0, 0) == 1.0f);
    CHECK(gainOf(quadCentre, 1, 1) == 1.0f);
    CHECK_FALSE(engine::mixHasSpeakers(fivePointOne, TrackSpeakers::Side));
    CHECK(engine::mixHasSpeakers(sevenPointOne, TrackSpeakers::Side));
    CHECK_FALSE(engine::mixHasSpeakers(S::quadraphonic(), TrackSpeakers::Centre));
}

TEST_CASE("A wider clip goes to the mix's speakers", "[gui][multichannel]")
{
    using engine::ClipChannels;
    using engine::TrackSpeakers;

    // Into a stereo mix: folded down, the centre and surrounds at -3 dB and
    // the LFE left out.
    const auto folded = engine::routeClip(fivePointOne, S::stereo(), ClipChannels::Both, TrackSpeakers::Front);
    CHECK(gainOf(folded, 0, 0) == 1.0f);
    CHECK(gainOf(folded, 1, 1) == 1.0f);
    CHECK_THAT(gainOf(folded, 0, 2), WithinAbs(0.7071, 1.0e-4));
    CHECK_THAT(gainOf(folded, 1, 2), WithinAbs(0.7071, 1.0e-4));
    CHECK(gainOf(folded, 0, 3) == 0.0f);
    CHECK(gainOf(folded, 1, 3) == 0.0f);
    CHECK_THAT(gainOf(folded, 0, 4), WithinAbs(0.7071, 1.0e-4));
    CHECK_THAT(gainOf(folded, 1, 5), WithinAbs(0.7071, 1.0e-4));

    // Into a mix of its own speakers: in place, whatever the track's speakers.
    const auto inPlace = engine::routeClip(fivePointOne, fivePointOne, ClipChannels::Both, TrackSpeakers::Centre);
    for (int ch = 0; ch < 6; ++ch)
    {
        CHECK(gainOf(inPlace, ch, ch) == 1.0f);
        CHECK(termsInto(inPlace, ch) == 1);
    }

    // 5.1 into 7.1: each to its own speaker, the side pair left empty.
    const auto wider = engine::routeClip(fivePointOne, sevenPointOne, ClipChannels::Both, TrackSpeakers::Front);
    for (int ch = 0; ch < 6; ++ch)
        CHECK(gainOf(wider, ch, ch) == 1.0f);
    CHECK(termsInto(wider, 6) == 0);
    CHECK(termsInto(wider, 7) == 0);

    // 7.1 into 5.1: the side pair to the surrounds, nearest it.
    const auto narrower = engine::routeClip(sevenPointOne, fivePointOne, ClipChannels::Both, TrackSpeakers::Front);
    CHECK(gainOf(narrower, 4, 4) == 1.0f);
    CHECK(gainOf(narrower, 4, 6) == 1.0f);
    CHECK(gainOf(narrower, 5, 7) == 1.0f);

    // JUCE's own 7.1, rear speakers rather than side ones, into a WAV 7.1.
    const auto rear = engine::routeClip(S::create7point1(), sevenPointOne, ClipChannels::Both, TrackSpeakers::Front);
    REQUIRE(S::create7point1().getChannelIndexForType(S::leftSurroundRear) == 6);
    CHECK(gainOf(rear, 6, 6) == 1.0f);
    CHECK(gainOf(rear, 7, 7) == 1.0f);

    // Channels for no speaker: channel for channel, as far as the mix goes.
    const auto numbered = engine::routeClip(S::discreteChannels(8), fivePointOne, ClipChannels::Both, TrackSpeakers::Front);
    for (int ch = 0; ch < 6; ++ch)
    {
        CHECK(gainOf(numbered, ch, ch) == 1.0f);
        CHECK(termsInto(numbered, ch) == 1);
    }

    // A channel rule other than both, on a wide clip: its first two, as a
    // stereo clip's.
    const auto leftOnly = engine::routeClip(fivePointOne, fivePointOne, ClipChannels::LeftOnly, TrackSpeakers::Front);
    CHECK(gainOf(leftOnly, 0, 0) == 1.0f);
    CHECK(gainOf(leftOnly, 1, 0) == 1.0f);
    CHECK(termsInto(leftOnly, 2) == 0);
}

TEST_CASE("An effect works on a surround mix's speakers in their groups", "[gui][multichannel]")
{
    using Groups = std::vector<std::pair<int, int>>;
    CHECK(engine::speakers::channelGroups(S::stereo()) == Groups { { 0, 2 } });
    CHECK(engine::speakers::channelGroups(fivePointOne) == Groups { { 0, 2 }, { 2, 1 }, { 3, 1 }, { 4, 2 } });
    CHECK(engine::speakers::channelGroups(sevenPointOne) == Groups { { 0, 2 }, { 2, 1 }, { 3, 1 }, { 4, 2 }, { 6, 2 } });
    CHECK(engine::speakers::channelGroups(engine::speakers::defaultLayout(5)) == Groups { { 0, 2 }, { 2, 1 }, { 3, 2 } });
    CHECK(engine::speakers::channelGroups(S::discreteChannels(5)) == Groups { { 0, 2 }, { 2, 2 }, { 4, 1 } });

    // Amplify, made wide, reaches all six; a chain built for two only ever
    // hands its nodes two.
    JuceFixture fixture;
    auto        node = engine::makeBuiltInNode(engine::EffectKind::Amplify, engine::speakers::channelGroups(fivePointOne));
    REQUIRE(node != nullptr);
    REQUIRE(dynamic_cast<engine::WideNode*>(node.get()) != nullptr);
    node->prepare(kRate, 64);
    node->setEnabled(true);
    REQUIRE(node->setParam("gain", 6.0f));

    engine::EffectChain wide;
    wide.setWidth(6);
    wide.add(std::move(node));

    // A few blocks, for Amplify's gain to glide to where it's set.
    juce::AudioBuffer<float> block(6, 64);
    const auto run = [&block](engine::EffectChain& chain)
    {
        for (int b = 0; b < 40; ++b)
        {
            for (int ch = 0; ch < 6; ++ch)
                juce::FloatVectorOperations::fill(block.getWritePointer(ch), 0.25f, 64);
            chain.process(block);
        }
    };
    run(wide);
    for (int ch = 0; ch < 6; ++ch)
        CHECK_THAT(block.getSample(ch, 32), WithinAbs(0.25 * juce::Decibels::decibelsToGain(6.0), 1.0e-3));

    engine::EffectChain narrow;
    auto                single = engine::makeBuiltInNode(engine::EffectKind::Amplify);
    single->prepare(kRate, 64);
    single->setEnabled(true);
    single->setParam("gain", 6.0f);
    narrow.add(std::move(single));
    run(narrow);
    CHECK(block.getSample(0, 32) > 0.4f);
    CHECK(block.getSample(1, 32) > 0.4f);
    for (int ch = 2; ch < 6; ++ch)
        CHECK(block.getSample(ch, 32) == 0.25f);
}

TEST_CASE("A 5.1 mix renders every channel in its place", "[gui][multichannel]")
{
    JuceFixture              fixture;
    const juce::TemporaryFile temp(".wav");
    engine::AudioEngine      engine(false);
    engine.setMixChannels(6);
    REQUIRE(engine.mixLayout() == fivePointOne);

    playFile(engine, writeChannels(temp.getFile(), 6, fivePointOne));
    engine.setActiveTrackCount(1);

    const auto rendered = render(engine);
    REQUIRE(rendered.getNumChannels() == 6);
    for (int ch = 0; ch < 6; ++ch)
    {
        INFO(ch);
        CHECK_THAT(middlePeak(rendered, ch), WithinAbs(levelOf(ch), 0.003));
    }

    // Its effects on all six, a group at a time: Amplify at -12 dB.
    auto amplify           = model::makeEffectSlot(model::EffectKind::Amplify);
    amplify.enabled        = true;
    amplify.amplify.gainDb = -12.0f;
    engine::EffectSlotSpec shape;
    shape.kind = amplify.kind;
    engine.setTrackEffectChain(0, { shape });
    engine.setTrackEffectSlotParams(0, 0, model::effectParamValues(amplify));

    const auto quieter = render(engine);
    for (int ch = 0; ch < 6; ++ch)
    {
        INFO(ch);
        CHECK_THAT(middlePeak(quieter, ch), WithinAbs(levelOf(ch) * juce::Decibels::decibelsToGain(-12.0f), 0.003));
    }
}

TEST_CASE("A stereo mix hears a 5.1 clip folded down", "[gui][multichannel]")
{
    JuceFixture              fixture;
    const juce::TemporaryFile temp(".wav");
    engine::AudioEngine      engine(false);
    playFile(engine, writeChannels(temp.getFile(), 6, fivePointOne));
    engine.setActiveTrackCount(1);

    const auto rendered = render(engine);
    REQUIRE(rendered.getNumChannels() == 2);

    // One sine on every channel, so the levels add: L with C and Ls at
    // -3 dB, R with C and Rs; nothing of the LFE.
    const float half = 0.70710678f;
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(levelOf(0) + half * (levelOf(2) + levelOf(4)), 0.004));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(levelOf(1) + half * (levelOf(2) + levelOf(5)), 0.004));
}

TEST_CASE("A track's speakers, its pan and a bus in a 5.1 mix", "[gui][multichannel]")
{
    JuceFixture              fixture;
    const juce::TemporaryFile mono(".wav"), stereo(".wav");
    engine::AudioEngine      engine(false);
    engine.setMixChannels(6);

    // Dialogue in the centre, ambience in the surrounds.
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Centre);
    engine.setTrackSpeakers(1, engine::TrackSpeakers::Surround);
    playFile(engine, writeChannels(mono.getFile(), 1), 0, 1);
    playFile(engine, writeChannels(stereo.getFile(), 2), 1, 2);
    engine.setActiveTrackCount(2);

    auto rendered = render(engine);
    REQUIRE(rendered.getNumChannels() == 6);
    CHECK(middlePeak(rendered, 0) < 1.0e-4f);
    CHECK(middlePeak(rendered, 1) < 1.0e-4f);
    CHECK_THAT(middlePeak(rendered, 2), WithinAbs(levelOf(0), 0.003));
    CHECK(middlePeak(rendered, 3) < 1.0e-4f);
    CHECK_THAT(middlePeak(rendered, 4), WithinAbs(levelOf(0), 0.003));
    CHECK_THAT(middlePeak(rendered, 5), WithinAbs(levelOf(1), 0.003));

    // Pan moves a track between its own pair: hard left on the surrounds
    // leaves Rs empty; the centre, one speaker, it leaves alone.
    engine.setTrackPan(1, -1.0f);
    engine.setTrackPan(0, 1.0f);
    rendered = render(engine);
    CHECK_THAT(middlePeak(rendered, 4), WithinAbs(levelOf(0), 0.003));
    CHECK(middlePeak(rendered, 5) < 1.0e-4f);
    CHECK_THAT(middlePeak(rendered, 2), WithinAbs(levelOf(0), 0.003));
    engine.setTrackPan(0, 0.0f);
    engine.setTrackPan(1, 0.0f);

    // Both into a bus, which turns them down: as wide as the mix, so the
    // centre and the surrounds come through it in their places.
    engine.setTrackRouting(0, false, 2, {});
    engine.setTrackRouting(1, false, 2, {});
    engine.setTrackRouting(2, true, -1, {});
    engine.setTrackAudioClips(2, {});
    auto amplify           = model::makeEffectSlot(model::EffectKind::Amplify);
    amplify.enabled        = true;
    amplify.amplify.gainDb = -6.0f;
    engine::EffectSlotSpec shape;
    shape.kind = amplify.kind;
    engine.setTrackEffectChain(2, { shape });
    engine.setTrackEffectSlotParams(2, 0, model::effectParamValues(amplify));
    engine.setActiveTrackCount(3);

    rendered        = render(engine);
    const float bus = juce::Decibels::decibelsToGain(-6.0f);
    CHECK_THAT(middlePeak(rendered, 2), WithinAbs(levelOf(0) * bus, 0.003));
    CHECK_THAT(middlePeak(rendered, 4), WithinAbs(levelOf(0) * bus, 0.003));
    CHECK_THAT(middlePeak(rendered, 5), WithinAbs(levelOf(1) * bus, 0.003));
    CHECK(middlePeak(rendered, 0) < 1.0e-4f);
}

TEST_CASE("A stereo device hears a 5.1 mix folded down", "[gui][multichannel]")
{
    JuceFixture              fixture;
    const juce::TemporaryFile temp(".wav");
    engine::AudioEngine      engine(false);
    FakeDevice               device;
    engine.audioDeviceAboutToStart(&device);
    engine.setMixChannels(6);
    playFile(engine, writeChannels(temp.getFile(), 6, fivePointOne));
    engine.setActiveTrackCount(1);
    engine.postCommand({ engine::EngineCommand::Type::SetPlaying, 1.0 });

    // A second of blocks, keeping the loudest of the last half.
    juce::AudioBuffer<float> out(2, 512);
    float                    peaks[2] {};
    for (int block = 0; block < 94; ++block)
    {
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, 512, {});
        if (block >= 47)
            for (int ch = 0; ch < 2; ++ch)
                peaks[ch] = std::max(peaks[ch], out.getMagnitude(ch, 0, 512));
    }

    const float half = 0.70710678f;
    CHECK_THAT(peaks[0], WithinAbs(levelOf(0) + half * (levelOf(2) + levelOf(4)), 0.004));
    CHECK_THAT(peaks[1], WithinAbs(levelOf(1) + half * (levelOf(2) + levelOf(5)), 0.004));

    // The meters show every channel, on the side it's heard on.
    CHECK(engine.masterPeak(0) > levelOf(4) * 0.9f);
    CHECK(engine.trackPeak(0, 1) > levelOf(5) * 0.9f);
}

TEST_CASE("A surround mix's loudness counts its surrounds more and its LFE not at all", "[gui][multichannel]")
{
    const auto weights = engine::speakers::loudnessWeights(fivePointOne);
    CHECK(weights == std::vector<double> { 1.0, 1.0, 1.0, 0.0, 1.41, 1.41 });
    CHECK(engine::speakers::loudnessWeights(sevenPointOne)[6] == 1.41);

    // The same tone on a surround reads 1.5 dB (10 log 1.41) louder than on
    // the left, and on the LFE as nothing.
    const auto oneChannel = [](int ch)
    {
        juce::AudioBuffer<float> audio(6, (int) kRate * 3);
        audio.clear();
        for (int i = 0; i < audio.getNumSamples(); ++i)
            audio.setSample(ch, i, 0.25f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * i / kRate));
        return engine::exportloudness::measure(audio, kRate).integratedLufs;
    };
    CHECK_THAT(oneChannel(4) - oneChannel(0), WithinAbs(10.0 * std::log10(1.41), 0.05));
    CHECK_FALSE(std::isfinite(oneChannel(3)));
}

TEST_CASE("A surround mix exports with its speakers, or folded for a format that can't", "[gui][multichannel]")
{
    JuceFixture fixture;
    CHECK(engine::keepsChannels(engine::ExportFormat::Wav, 8));
    CHECK(engine::keepsChannels(engine::ExportFormat::Flac, 8));
    CHECK(engine::keepsChannels(engine::ExportFormat::Mp3, 2));
    CHECK_FALSE(engine::keepsChannels(engine::ExportFormat::Mp3, 6));
    CHECK_FALSE(engine::keepsChannels(engine::ExportFormat::Opus, 6));
    CHECK_FALSE(engine::keepsChannels(engine::ExportFormat::OggVorbis, 6));

    // A WAV 7.1 stays the WAV 7.1, where JUCE given a count writes its own.
    juce::TemporaryFile wav(".wav"), w64(".w64"), flac(".flac"), opus(".opus");
    writeChannels(wav.getFile(), 8, sevenPointOne);
    CHECK(engine::audioformats::channelLayoutOf(wav.getFile()) == sevenPointOne);

    engine::ExportOptions asWave64;
    asWave64.format = engine::ExportFormat::Wave64;
    juce::AudioBuffer<float> mix(8, 4800);
    mix.clear();
    REQUIRE(engine::writeAudioFile(w64.getFile(), mix, asWave64));
    CHECK(engine::audioformats::channelLayoutOf(w64.getFile()) == sevenPointOne);

    // FLAC keeps the channels; Opus can't, so gets the mix folded down.
    engine::ExportOptions asFlac;
    asFlac.format        = engine::ExportFormat::Flac;
    asFlac.bitsPerSample = 24;
    REQUIRE(engine::writeAudioFile(flac.getFile(), mix, asFlac));
    CHECK(engine::audioformats::channelLayoutOf(flac.getFile()).size() == 8);

    engine::ExportOptions asOpus;
    asOpus.format = engine::ExportFormat::Opus;
    juce::AudioBuffer<float> tone(6, 48000);
    for (int i = 0; i < tone.getNumSamples(); ++i)
        for (int ch = 0; ch < 6; ++ch)
            tone.setSample(ch, i, 0.1f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / kRate));
    REQUIRE(engine::writeAudioFile(opus.getFile(), tone, asOpus));
    CHECK(engine::audioformats::channelLayoutOf(opus.getFile()).size() == 2);

    const auto folded = engine::channelsForExport(tone, asOpus);
    CHECK(folded.getNumChannels() == 2);
    CHECK(engine::channelsForExport(tone, asFlac).getNumChannels() == 6);
}

TEST_CASE("The surround panner knows where each speaker is and pans between them at constant power",
          "[gui][multichannel][panner]")
{
    using engine::speakers::kOffRing;
    const auto five = engine::speakers::ringAngles(fivePointOne);
    CHECK(five[0] == -30.0f);
    CHECK(five[1] == 30.0f);
    CHECK(five[2] == 0.0f);
    CHECK(five[3] == kOffRing); // the LFE
    CHECK(five[4] == -110.0f);
    CHECK(five[5] == 110.0f);

    const auto seven = engine::speakers::ringAngles(sevenPointOne);
    CHECK(seven[4] == -135.0f);
    CHECK(seven[6] == -90.0f);
    CHECK(seven[7] == 90.0f);
    const auto quad = engine::speakers::ringAngles(S::quadraphonic());
    CHECK(quad[0] == -45.0f);
    CHECK(quad[3] == 135.0f);

    std::array<float, engine::speakers::kMaxMixChannels> gains {};

    // On a speaker: that one alone.
    engine::speakers::panGains(five, 6, -110.0f, gains);
    CHECK(gains[4] == 1.0f);
    CHECK(gains[0] + gains[1] + gains[2] + gains[3] + gains[5] == 0.0f);

    // Halfway between two: both at -3 dB, the LFE never.
    engine::speakers::panGains(five, 6, -15.0f, gains);
    CHECK_THAT(gains[0], WithinAbs(0.7071, 1.0e-3));
    CHECK_THAT(gains[2], WithinAbs(0.7071, 1.0e-3));
    engine::speakers::panGains(five, 6, 180.0f, gains);
    CHECK_THAT(gains[4], WithinAbs(0.7071, 1.0e-3));
    CHECK_THAT(gains[5], WithinAbs(0.7071, 1.0e-3));
    CHECK(gains[3] == 0.0f);

    // All the way round, the power stays the same.
    for (float angle = -180.0f; angle < 180.0f; angle += 7.5f)
    {
        engine::speakers::panGains(five, 6, angle, gains);
        float power = 0.0f;
        for (float gain : gains)
            power += gain * gain;
        INFO(angle);
        CHECK_THAT(power, WithinAbs(1.0, 1.0e-4));
    }
}

TEST_CASE("A panned track is placed around a 5.1 mix", "[gui][multichannel][panner]")
{
    JuceFixture              fixture;
    const juce::TemporaryFile mono(".wav"), stereo(".wav");
    engine::AudioEngine      engine(false);
    engine.setMixChannels(6);
    CHECK(engine.setTrackSpeakers(0, engine::TrackSpeakers::Panned)); // its chain, built for its source
    CHECK_FALSE(engine.setTrackSpeakers(0, engine::TrackSpeakers::Panned));
    const auto monoFile   = writeChannels(mono.getFile(), 1);
    const auto stereoFile = writeChannels(stereo.getFile(), 2);
    playFile(engine, monoFile);
    engine.setActiveTrackCount(1);

    const auto at = [&](float angle, float width = 60.0f, float lfe = 0.0f)
    {
        engine.setTrackSurroundPan(0, angle, width, lfe);
        return render(engine);
    };

    // A mono source: on the left surround, then between it and the left.
    auto rendered = at(-110.0f);
    CHECK_THAT(middlePeak(rendered, 4), WithinAbs(levelOf(0), 0.003));
    for (int ch : { 0, 1, 2, 3, 5 })
        CHECK(middlePeak(rendered, ch) < 1.0e-4f);
    rendered = at(-70.0f);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(levelOf(0) * 0.7071, 0.003));
    CHECK_THAT(middlePeak(rendered, 4), WithinAbs(levelOf(0) * 0.7071, 0.003));

    // Some of it to the LFE as well.
    rendered = at(0.0f, 60.0f, 0.5f);
    CHECK_THAT(middlePeak(rendered, 2), WithinAbs(levelOf(0), 0.003));
    CHECK_THAT(middlePeak(rendered, 3), WithinAbs(levelOf(0) * 0.5, 0.003));

    // A stereo source: ahead at the front pair's width, as it would play
    // on the front; behind, its two sides on the two surrounds; at no width,
    // (L + R) / 2 in the centre.
    playFile(engine, stereoFile);
    rendered = at(0.0f);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(levelOf(0), 0.003));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(levelOf(1), 0.003));
    CHECK(middlePeak(rendered, 2) < 1.0e-4f);
    rendered = at(180.0f, 140.0f);
    CHECK_THAT(middlePeak(rendered, 5), WithinAbs(levelOf(0), 0.003)); // its left, behind, is on the listener's right
    CHECK_THAT(middlePeak(rendered, 4), WithinAbs(levelOf(1), 0.003));
    rendered = at(0.0f, 0.0f);
    CHECK_THAT(middlePeak(rendered, 2), WithinAbs(0.5 * (levelOf(0) + levelOf(1)), 0.003));
    CHECK(middlePeak(rendered, 0) < 1.0e-4f);

    // Its effects run on its source: Amplify at -6 dB.
    auto amplify           = model::makeEffectSlot(model::EffectKind::Amplify);
    amplify.enabled        = true;
    amplify.amplify.gainDb = -6.0f;
    engine::EffectSlotSpec shape;
    shape.kind = amplify.kind;
    engine.setTrackEffectChain(0, { shape });
    engine.setTrackEffectSlotParams(0, 0, model::effectParamValues(amplify));
    rendered = at(0.0f);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(levelOf(0) * juce::Decibels::decibelsToGain(-6.0f), 0.003));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(levelOf(1) * juce::Decibels::decibelsToGain(-6.0f), 0.003));

    // In a stereo mix, Panned is the front pair, pan and all.
    engine.setMixChannels(2);
    playFile(engine, stereoFile);
    rendered = render(engine);
    REQUIRE(rendered.getNumChannels() == 2);
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(levelOf(1) * juce::Decibels::decibelsToGain(-6.0f), 0.003));
}

TEST_CASE("A panned track's angle can be automated", "[gui][multichannel][panner]")
{
    JuceFixture              fixture;
    const juce::TemporaryFile mono(".wav");
    engine::AudioEngine      engine(false);
    engine.setMixChannels(6);
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Panned);
    playFile(engine, writeChannels(mono.getFile(), 1));
    engine.setActiveTrackCount(1);

    // From the left surround to the right one, round the front - by way of
    // a point there, the turn being more than half a circle - over the
    // render's eight beats.
    engine::TrackAutomation curves;
    curves.angle.addPoint(0.0, -110.0f);
    curves.angle.addPoint(4.0, 0.0f);
    curves.angle.addPoint(8.0, 110.0f);
    engine.setTrackAutomation(0, curves);

    const auto rendered = render(engine);
    const int  quarter  = rendered.getNumSamples() / 8;
    CHECK(rendered.getMagnitude(4, 0, quarter) > 0.9f * levelOf(0));
    CHECK(rendered.getMagnitude(5, 0, quarter) < 0.01f);
    CHECK(rendered.getMagnitude(5, rendered.getNumSamples() - quarter, quarter) > 0.9f * levelOf(0));
    CHECK(rendered.getMagnitude(4, rendered.getNumSamples() - quarter, quarter) < 0.01f);
    // Halfway, ahead: the centre.
    CHECK(rendered.getMagnitude(2, rendered.getNumSamples() / 2 - quarter / 4, quarter / 2) > 0.9f * levelOf(0));

    // Two points either side of behind: it turns the short way, behind the
    // listener, the centre never hearing it.
    engine::TrackAutomation behind;
    behind.angle.addPoint(0.0, 150.0f);
    behind.angle.addPoint(8.0, -150.0f);
    CHECK_THAT(behind.angle.angleAt(4.0, 0.0f), WithinAbs(180.0, 1.0e-4));
    CHECK_THAT(behind.angle.angleAt(2.0, 0.0f), WithinAbs(165.0, 1.0e-4));
    CHECK_THAT(behind.angle.valueAt(4.0, 0.0f), WithinAbs(0.0, 1.0e-4)); // a plain curve goes through the front
    engine.setTrackAutomation(0, behind);
    const auto round = render(engine);
    CHECK(round.getMagnitude(2, 0, round.getNumSamples()) < 1.0e-4f);
    CHECK(round.getMagnitude(4, round.getNumSamples() / 2 - quarter / 4, quarter / 2) > 0.6f * levelOf(0));
    CHECK(round.getMagnitude(5, round.getNumSamples() / 2 - quarter / 4, quarter / 2) > 0.6f * levelOf(0));
}

TEST_CASE("Ambisonics encodes a direction as AmbiX has it", "[gui][multichannel][ambisonic]")
{
    using engine::speakers::ambisonicGains;
    std::array<float, engine::speakers::kMaxMixChannels> g {};

    // W everywhere; Y to the left, Z up, X ahead.
    ambisonicGains(1, 0.0f, 0.0f, g);
    CHECK(g[0] == 1.0f);
    CHECK_THAT(g[1], WithinAbs(0.0, 1.0e-6));
    CHECK_THAT(g[3], WithinAbs(1.0, 1.0e-6));
    ambisonicGains(1, -90.0f, 0.0f, g); // the panner's left
    CHECK_THAT(g[1], WithinAbs(1.0, 1.0e-6));
    CHECK_THAT(g[3], WithinAbs(0.0, 1.0e-6));
    ambisonicGains(1, 0.0f, 90.0f, g);
    CHECK_THAT(g[2], WithinAbs(1.0, 1.0e-6));
    CHECK_THAT(g[3], WithinAbs(0.0, 1.0e-6));
    CHECK(g[4] == 0.0f); // nothing past the order asked for

    // SN3D: each order's harmonics, squared, add to one, in every direction.
    for (const auto [azimuth, elevation] : { std::pair { 0.0f, 0.0f }, std::pair { 37.0f, 12.0f },
                                             std::pair { -120.0f, -45.0f }, std::pair { 170.0f, 80.0f } })
    {
        ambisonicGains(3, azimuth, elevation, g);
        for (int order = 0; order <= 3; ++order)
        {
            float sum = 0.0f;
            for (int acn = order * order; acn < (order + 1) * (order + 1); ++acn)
                sum += g[(size_t) acn] * g[(size_t) acn];
            INFO(azimuth << " " << elevation << " order " << order);
            CHECK_THAT(sum, WithinAbs(1.0, 1.0e-4));
        }
    }

    // The layouts, what they're called, and how they're metered, measured
    // and heard on two speakers.
    const auto foa = engine::speakers::mixLayoutFor(2, 1);
    CHECK(foa == S::ambisonic(1));
    CHECK(engine::speakers::mixLayoutFor(6, 2).size() == 9);
    CHECK(engine::speakers::mixLayoutFor(6, 3).size() == 16);
    CHECK(engine::speakers::channelNames(foa).joinIntoString(" ") == "W Y Z X");
    CHECK(engine::speakers::loudnessWeights(foa) == std::vector<double> { 2.0, 0.0, 0.0, 0.0 });
    CHECK(engine::speakers::meterSides(foa)[0] == 3);
    CHECK(engine::speakers::meterSides(foa)[1] == 0);
    const auto decode = engine::speakers::stereoFoldDown(foa);
    CHECK(decode[0].left == 0.5f);
    CHECK(decode[1].left == 0.5f);
    CHECK(decode[1].right == -0.5f);
    CHECK(decode[3].left == 0.0f);
}

TEST_CASE("Clips are encoded into an ambisonic mix where they're for", "[gui][multichannel][ambisonic]")
{
    using engine::ClipChannels;
    using engine::TrackSpeakers;
    const auto foa = S::ambisonic(1);

    // A mono clip in the centre: W and X, all of it.
    const auto centre = engine::routeClip(S::mono(), foa, ClipChannels::Both, TrackSpeakers::Centre);
    CHECK_THAT(gainOf(centre, 0, 0), WithinAbs(1.0, 1.0e-5));
    CHECK_THAT(gainOf(centre, 3, 0), WithinAbs(1.0, 1.0e-5));
    CHECK(std::abs(gainOf(centre, 1, 0)) < 1.0e-5f);

    // A stereo clip on the front pair: its left 30 degrees to the left.
    const auto front = engine::routeClip(S::stereo(), foa, ClipChannels::Both, TrackSpeakers::Front);
    CHECK_THAT(gainOf(front, 1, 0), WithinAbs(0.5, 1.0e-5));
    CHECK_THAT(gainOf(front, 1, 1), WithinAbs(-0.5, 1.0e-5));
    CHECK_THAT(gainOf(front, 3, 0), WithinAbs(0.8660, 1.0e-4));

    // A 5.1 clip: each speaker where it is, the LFE nowhere.
    const auto bed = engine::routeClip(fivePointOne, foa, ClipChannels::Both, TrackSpeakers::Front);
    CHECK_THAT(gainOf(bed, 3, 2), WithinAbs(1.0, 1.0e-5)); // the centre, ahead
    for (int acn = 0; acn < 4; ++acn)
        CHECK(gainOf(bed, acn, 3) == 0.0f);

    // An AmbiX file read back - numbered channels - in place; and decoded
    // into a stereo mix.
    const auto again = engine::routeClip(S::discreteChannels(4), foa, ClipChannels::Both, TrackSpeakers::Front);
    for (int acn = 0; acn < 4; ++acn)
        CHECK(gainOf(again, acn, acn) == 1.0f);
    const auto heard = engine::routeClip(foa, S::stereo(), ClipChannels::Both, TrackSpeakers::Front);
    CHECK(gainOf(heard, 0, 0) == 0.5f);
    CHECK(gainOf(heard, 0, 1) == 0.5f);
    CHECK(gainOf(heard, 1, 1) == -0.5f);
    CHECK_FALSE(engine::mixHasSpeakers(foa, TrackSpeakers::Lfe));
    CHECK(engine::mixHasSpeakers(foa, TrackSpeakers::Side));
}

TEST_CASE("A panned track is encoded into an ambisonic mix, height and all", "[gui][multichannel][ambisonic]")
{
    JuceFixture              fixture;
    const juce::TemporaryFile mono(".wav"), wav(".wav"), opus(".opus");
    engine::AudioEngine      engine(false);
    REQUIRE(engine.setMixLayout(S::ambisonic(1)));
    CHECK(engine.mixChannels() == 4);
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Panned);
    playFile(engine, writeChannels(mono.getFile(), 1));
    engine.setActiveTrackCount(1);

    // To the left: W and Y.
    engine.setTrackSurroundPan(0, -90.0f, 60.0f, 0.0f, 0.0f);
    auto rendered = render(engine);
    REQUIRE(rendered.getNumChannels() == 4);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(levelOf(0), 0.003));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(levelOf(0), 0.003));
    CHECK(middlePeak(rendered, 2) < 1.0e-4f);
    CHECK(middlePeak(rendered, 3) < 1.0e-4f);

    // Overhead: W and Z.
    engine.setTrackSurroundPan(0, 0.0f, 60.0f, 0.0f, 90.0f);
    rendered = render(engine);
    CHECK_THAT(middlePeak(rendered, 2), WithinAbs(levelOf(0), 0.003));
    CHECK(middlePeak(rendered, 1) < 1.0e-4f);
    CHECK(middlePeak(rendered, 3) < 1.0e-4f);

    // Written as AmbiX: four numbered channels, not quad's speakers; and
    // for a format of two, decoded.
    engine::ExportOptions asWav;
    asWav.channelLayout = engine.mixLayout();
    REQUIRE(engine::writeAudioFile(wav.getFile(), rendered, asWav));
    CHECK(engine::audioformats::channelLayoutOf(wav.getFile()) == S::discreteChannels(4));
    engine::ExportOptions asOpus;
    asOpus.format        = engine::ExportFormat::Opus;
    asOpus.channelLayout = engine.mixLayout();
    REQUIRE(engine::writeAudioFile(opus.getFile(), rendered, asOpus));
    CHECK(engine::audioformats::channelLayoutOf(opus.getFile()).size() == 2);

    // Third order: all sixteen, as the encoder has them.
    REQUIRE(engine.setMixLayout(S::ambisonic(3)));
    playFile(engine, writeChannels(mono.getFile(), 1));
    engine.setTrackSurroundPan(0, 45.0f, 60.0f, 0.0f, 20.0f);
    rendered = render(engine);
    REQUIRE(rendered.getNumChannels() == 16);
    std::array<float, engine::speakers::kMaxMixChannels> expected {};
    engine::speakers::ambisonicGains(3, 45.0f, 20.0f, expected);
    for (int acn = 0; acn < 16; ++acn)
    {
        INFO("ACN " << acn);
        CHECK_THAT(middlePeak(rendered, acn), WithinAbs(levelOf(0) * std::abs(expected[(size_t) acn]), 0.003));
    }
}

TEST_CASE("A stereo device hears an ambisonic mix decoded", "[gui][multichannel][ambisonic]")
{
    JuceFixture              fixture;
    const juce::TemporaryFile mono(".wav");
    engine::AudioEngine      engine(false);
    FakeDevice               device;
    engine.audioDeviceAboutToStart(&device);
    engine.setMixLayout(S::ambisonic(1));
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Panned);
    engine.setTrackSurroundPan(0, -90.0f, 60.0f, 0.0f, 0.0f); // hard left
    playFile(engine, writeChannels(mono.getFile(), 1));
    engine.setActiveTrackCount(1);
    engine.postCommand({ engine::EngineCommand::Type::SetPlaying, 1.0 });

    juce::AudioBuffer<float> out(2, 512);
    float                    peaks[2] {};
    for (int block = 0; block < 94; ++block)
    {
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, 512, {});
        if (block >= 47)
            for (int ch = 0; ch < 2; ++ch)
                peaks[ch] = std::max(peaks[ch], out.getMagnitude(ch, 0, 512));
    }
    CHECK_THAT(peaks[0], WithinAbs(levelOf(0), 0.003));
    CHECK(peaks[1] < 1.0e-4f);
}

TEST_CASE("A clip marked as AmbiX is ambisonics, decoded onto speakers", "[gui][multichannel][ambisonic]")
{
    CHECK(engine::speakers::ambisonicOrderFor(4) == 1);
    CHECK(engine::speakers::ambisonicOrderFor(9) == 2);
    CHECK(engine::speakers::ambisonicOrderFor(16) == 3);
    CHECK(engine::speakers::ambisonicOrderFor(6) == 0);
    CHECK(engine::speakers::clipLayout(S::discreteChannels(4), 4, true) == S::ambisonic(1));
    CHECK(engine::speakers::clipLayout(S::discreteChannels(4), 4, false) == S::discreteChannels(4));
    CHECK(engine::speakers::clipLayout(fivePointOne, 6, true) == fivePointOne); // no whole order: as it says

    // The decode onto 5.1: a cardioid at each speaker, none at the LFE.
    const auto  decode = engine::speakers::ambisonicDecode(fivePointOne);
    const float scale  = 1.0f / std::sqrt(0.375f * 5.0f);
    CHECK_THAT(decode[2][0], WithinAbs(0.5 * scale, 1.0e-5)); // the centre's W
    CHECK_THAT(decode[2][3], WithinAbs(0.5 * scale, 1.0e-5)); // and X: it points ahead
    CHECK_THAT(decode[0][1], WithinAbs(0.5 * scale * 0.5, 1.0e-5)); // the left's Y: 30 degrees left
    for (float gain : decode[3])
        CHECK(gain == 0.0f);

    // A sound straight ahead, as AmbiX: W and X, nothing to the side.
    JuceFixture              fixture;
    const juce::TemporaryFile temp(".wav");
    {
        juce::AudioBuffer<float> audio(4, (int) (kRate * 4.0));
        audio.clear();
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const auto v = 0.3f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / kRate);
            audio.setSample(0, i, v);
            audio.setSample(3, i, v);
        }
        engine::ExportOptions options;
        options.channelLayout = S::ambisonic(1); // written as AmbiX is: numbered
        REQUIRE(engine::writeAudioFile(temp.getFile(), audio, options));
    }

    engine::AudioEngine engine(false);
    engine.setMixChannels(6);
    const auto playAs = [&](bool ambisonic)
    {
        engine::AudioClipSpec clip;
        clip.file        = temp.getFile();
        clip.lengthBeats = 8.0;
        clip.clipId      = 1;
        clip.ambisonic   = ambisonic;
        REQUIRE(engine.setTrackAudioClips(0, { clip }));
        engine.setActiveTrackCount(1);
        return render(engine);
    };

    // Marked: loudest in the centre, the fronts close by, the LFE silent.
    auto rendered = playAs(true);
    CHECK_THAT(middlePeak(rendered, 2), WithinAbs(0.3 * scale, 0.003));
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(0.3 * 0.5 * scale * (1.0 + std::cos(juce::degreesToRadians(30.0))), 0.003));
    CHECK(middlePeak(rendered, 3) < 1.0e-4f);
    CHECK(middlePeak(rendered, 4) < middlePeak(rendered, 0));

    // Not marked: four numbered channels, channel for channel - W on the
    // left, X on the LFE.
    rendered = playAs(false);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(0.3, 0.003));
    CHECK_THAT(middlePeak(rendered, 3), WithinAbs(0.3, 0.003));
    CHECK(middlePeak(rendered, 2) < 1.0e-4f);

    // And in an ambisonic mix, marked or not, in place.
    engine.setMixLayout(S::ambisonic(1));
    rendered = playAs(true);
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(0.3, 0.003));
    CHECK_THAT(middlePeak(rendered, 3), WithinAbs(0.3, 0.003));
    CHECK(middlePeak(rendered, 1) < 1.0e-4f);
}

namespace
{
    /** The first sample of @p ear whose size passes @p threshold. */
    int onsetIn(const juce::AudioBuffer<float>& ears, int ear, float threshold = 1.0e-3f)
    {
        for (int i = 0; i < ears.getNumSamples(); ++i)
            if (std::abs(ears.getSample(ear, i)) > threshold)
                return i;
        return -1;
    }

    /** One channel of @p layout playing @p signal, the rest silent. */
    juce::AudioBuffer<float> onChannel(const S& layout, int channel, const std::vector<float>& signal)
    {
        juce::AudioBuffer<float> audio(layout.size(), (int) signal.size());
        audio.clear();
        audio.copyFrom(channel, 0, signal.data(), (int) signal.size());
        return audio;
    }

    std::vector<float> tone(double hz, int samples, float level = 0.5f)
    {
        std::vector<float> out((size_t) samples);
        for (int i = 0; i < samples; ++i)
            out[(size_t) i] = level * (float) std::sin(2.0 * juce::MathConstants<double>::pi * hz * i / kRate);
        return out;
    }

    float rms(const juce::AudioBuffer<float>& audio, int ch) { return audio.getRMSLevel(ch, audio.getNumSamples() / 2, audio.getNumSamples() / 2); }
}

TEST_CASE("The head the binaural decode hears with", "[gui][multichannel][binaural]")
{
    using namespace engine::binaural;

    // From the left: the left ear faces it, the right is as far from it as
    // an ear can be.
    CHECK_THAT(cosToEar(-90.0f, 0.0f, -1), WithinAbs(1.0, 1.0e-6));
    CHECK_THAT(cosToEar(-90.0f, 0.0f, 1), WithinAbs(-1.0, 1.0e-6));
    CHECK_THAT(cosToEar(0.0f, 0.0f, 1), WithinAbs(0.0, 1.0e-6));

    // Reached at once by the ear it faces; round the head, about 0.66 ms.
    CHECK(delaySeconds(1.0f) == 0.0f);
    CHECK_THAT(delaySeconds(-1.0f), WithinAbs(kHeadRadius / kSpeedOfSound * (1.0 + juce::MathConstants<double>::halfPi), 1.0e-7));
    CHECK_THAT(delaySeconds(0.0f), WithinAbs(kHeadRadius / kSpeedOfSound, 1.0e-7)); // ahead: both ears the same

    // The shadow: treble doubled facing it, a tenth 150 degrees away.
    CHECK_THAT(shadowAlpha(1.0f), WithinAbs(2.0, 1.0e-5));
    CHECK_THAT(shadowAlpha(std::cos(juce::degreesToRadians(150.0f))), WithinAbs(0.1, 1.0e-4));

    // A shelf is unity at DC and alpha at the top.
    const auto shelf = Shelf::of(0.25f, 2.0f * kSpeedOfSound / kHeadRadius, kRate);
    CHECK_THAT(shelf.b0 + shelf.b1, WithinAbs(1.0 + shelf.a1, 1.0e-6));          // H(1) = 1
    CHECK_THAT((shelf.b0 - shelf.b1) / (1.0 - shelf.a1), WithinAbs(0.25, 1.0e-5)); // H(-1) = alpha

    // The ambisonic decode comes out, all round, about as loud as it went in.
    const auto decode = ambisonicDecode(1);
    REQUIRE(decode.size() == ambisonicSpeakers().size());
    for (const auto [azimuth, elevation] : { std::pair { 0.0f, 0.0f }, std::pair { 100.0f, 30.0f }, std::pair { -150.0f, -60.0f } })
    {
        std::array<float, engine::speakers::kMaxMixChannels> source {};
        engine::speakers::ambisonicGains(1, azimuth, elevation, source);
        double power = 0.0;
        for (const auto& speaker : decode)
        {
            double feed = 0.0;
            for (int acn = 0; acn < 4; ++acn)
                feed += speaker[(size_t) acn] * source[(size_t) acn];
            power += feed * feed;
        }
        INFO(azimuth << " " << elevation);
        CHECK(std::abs(10.0 * std::log10(power)) < 1.5);
    }
}

TEST_CASE("The pinna's echoes come sooner from higher up, and move its notches up", "[gui][multichannel][binaural]")
{
    using namespace engine::binaural;

    // In the model's terms: ahead is 0 and 0, overhead phi 90, the right
    // ear's side theta 90; behind is given its mirror image in front.
    const auto at = [](float azimuth, float elevation, float theta, float phi)
    {
        const auto [t, p] = pinnaAngles(azimuth, elevation);
        INFO(azimuth << " " << elevation << " -> " << t << " " << p);
        CHECK_THAT(t, WithinAbs(theta, 1.0e-3));
        CHECK_THAT(p, WithinAbs(phi, 1.0e-3));
    };
    at(0.0f, 0.0f, 0.0f, 0.0f);
    at(0.0f, 90.0f, 0.0f, 90.0f);
    at(90.0f, 0.0f, 90.0f, 0.0f);
    at(-90.0f, 0.0f, -90.0f, 0.0f);
    at(0.0f, -45.0f, 0.0f, -45.0f);
    at(180.0f, 0.0f, 0.0f, 0.0f);
    at(180.0f, 45.0f, 0.0f, 45.0f);
    at(180.0f, -45.0f, 0.0f, -45.0f);

    // Overhead, each echo is its shortest, B samples at 44.1 kHz; ahead,
    // the first is A + B.
    const auto overhead = pinnaDelays(0.0f, 90.0f);
    for (size_t n = 0; n < kPinnaEchoes.size(); ++n)
        CHECK_THAT(overhead[n], WithinAbs(kPinnaEchoes[n].offset / 44100.0, 1.0e-9));
    CHECK_THAT(pinnaDelays(0.0f, 0.0f)[0], WithinAbs(3.0 / 44100.0, 1.0e-9));
    CHECK(longestPinnaDelay() == Catch::Approx(18.0 / 44100.0));

    // The later four, the sooner the higher the sound, ahead or to a side;
    // and the same in either ear.
    for (const float azimuth : { 0.0f, 60.0f, -60.0f })
        for (float elevation = -60.0f; elevation < 60.0f; elevation += 30.0f)
        {
            const auto lower = pinnaDelays(azimuth, elevation), higher = pinnaDelays(azimuth, elevation + 30.0f);
            for (size_t n = 1; n < kPinnaEchoes.size(); ++n)
            {
                INFO(azimuth << " " << elevation << " echo " << n);
                CHECK(higher[n] < lower[n]);
            }
        }
    CHECK(pinnaDelays(40.0f, 20.0f) == pinnaDelays(-40.0f, 20.0f));

    // At DC the echoes cancel: unity. Above 4 kHz the deepest notch moves
    // up as the sound rises, as an ear's does.
    CHECK_THAT(pinnaGain(30.0f, 20.0f, 0.0f), WithinAbs(1.0, 1.0e-5));
    const auto notch = [](float elevation)
    {
        float deepest = 1.0e9f, frequency = 0.0f;
        for (float f = 4000.0f; f <= 16000.0f; f += 10.0f)
            if (const float gain = pinnaGain(0.0f, elevation, f); gain < deepest)
            {
                deepest   = gain;
                frequency = f;
            }
        return frequency;
    };
    INFO("notches " << notch(-30.0f) << " " << notch(0.0f) << " " << notch(30.0f));
    CHECK(notch(-30.0f) < notch(0.0f));
    CHECK(notch(0.0f) < notch(30.0f));

    // The treble they add, on average, is what's taken back off.
    double power = 0.0;
    int    count = 0;
    for (float f = 3000.0f; f <= 20000.0f; f += 25.0f, ++count)
        power += std::pow(pinnaGain(20.0f, 10.0f, f), 2.0);
    CHECK_THAT(pinnaTreble(), WithinAbs(1.0 / std::sqrt(2.625), 1.0e-6));
    CHECK(power / count * pinnaTreble() * pinnaTreble() == Catch::Approx(1.0).margin(0.25));
}

TEST_CASE("A 5.1 mix heard binaurally", "[gui][multichannel][binaural]")
{
    using engine::binaural::Head;
    std::vector<float> click(256, 0.0f);
    click[16] = 1.0f;

    // The model's treble is a tone; a real ear's notches put a dip in any
    // one tone somewhere (KEMAR's near ear, 110 degrees round, is barely
    // louder at 4 kHz), so the measured head is heard with noise.
    const auto high  = tone(4000.0, 9600);
    const auto noise = []
    {
        juce::Random       random(11);
        std::vector<float> out(9600);
        for (auto& v : out)
            v = random.nextFloat() - 0.5f;
        return out;
    }();

    for (const auto head : { Head::Model, Head::Measured })
    {
        INFO((head == Head::Model ? "the model" : "the measured head"));

        // The front left reaches the left ear first.
        auto ears = engine::binaural::render(onChannel(fivePointOne, 0, click), fivePointOne, kRate, head);
        REQUIRE(ears.getNumChannels() == 2);
        const int toLeft = onsetIn(ears, 0), toRight = onsetIn(ears, 1);
        CHECK(toLeft >= 0);
        CHECK(toRight > toLeft);

        // The centre, both at once and alike.
        ears = engine::binaural::render(onChannel(fivePointOne, 2, click), fivePointOne, kRate, head);
        for (int i = 0; i < ears.getNumSamples(); ++i)
            REQUIRE(ears.getSample(0, i) == ears.getSample(1, i));

        // The left surround: far louder in the left ear. The LFE in both, alike.
        const auto& heard = head == Head::Model ? high : noise;
        ears              = engine::binaural::render(onChannel(fivePointOne, 4, heard), fivePointOne, kRate, head);
        CAPTURE(juce::Decibels::gainToDecibels(rms(ears, 0) / rms(ears, 1)));
        CHECK(juce::Decibels::gainToDecibels(rms(ears, 0) / rms(ears, 1)) > 6.0f);
        ears = engine::binaural::render(onChannel(fivePointOne, 3, tone(60.0, 9600)), fivePointOne, kRate, head);
        CHECK_THAT(rms(ears, 0), WithinAbs(rms(ears, 1), 1.0e-6));
        CHECK(rms(ears, 0) > 0.2f);

        // And ambisonics: a sound from the left, louder in the left ear.
        std::array<float, engine::speakers::kMaxMixChannels> gains {};
        engine::speakers::ambisonicGains(1, -90.0f, 0.0f, gains);
        juce::AudioBuffer<float> field(4, (int) heard.size());
        for (int acn = 0; acn < 4; ++acn)
            for (int i = 0; i < field.getNumSamples(); ++i)
                field.setSample(acn, i, gains[(size_t) acn] * heard[(size_t) i]);
        ears = engine::binaural::render(field, S::ambisonic(1), kRate, head);
        CAPTURE(juce::Decibels::gainToDecibels(rms(ears, 0) / rms(ears, 1)));
        CHECK(rms(ears, 0) > 2.0f * rms(ears, 1));
    }
}

TEST_CASE("Listening on headphones hears a 5.1 mix binaurally, and only then", "[gui][multichannel][binaural]")
{
    JuceFixture              fixture;
    const juce::TemporaryFile mono(".wav");
    engine::AudioEngine      engine(false);
    FakeDevice               device;
    engine.audioDeviceAboutToStart(&device);
    engine.setMixChannels(6);
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Panned);
    engine.setTrackSurroundPan(0, -110.0f, 60.0f, 0.0f); // the left surround
    playFile(engine, writeChannels(mono.getFile(), 1));
    engine.setActiveTrackCount(1);

    const auto listen = [&]
    {
        engine.postCommand({ engine::EngineCommand::Type::Seek, 0.0 });
        engine.postCommand({ engine::EngineCommand::Type::SetPlaying, 1.0 });
        juce::AudioBuffer<float> out(2, 512);
        float                    peaks[2] {};
        for (int block = 0; block < 94; ++block)
        {
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, 512, {});
            if (block >= 47)
                for (int ch = 0; ch < 2; ++ch)
                    peaks[ch] = std::max(peaks[ch], out.getMagnitude(ch, 0, 512));
        }
        return std::pair { peaks[0], peaks[1] };
    };

    // Folded down: the left surround on the left speaker alone, at -3 dB.
    auto [left, right] = listen();
    CHECK_THAT(left, WithinAbs(levelOf(0) * 0.7071, 0.003));
    CHECK(right < 1.0e-4f);

    // On headphones: both ears hear it, the left more.
    engine.setBinauralMonitoring(true);
    std::tie(left, right) = listen();
    CHECK(left > right);
    CHECK(right > 0.01f * levelOf(0));
}

TEST_CASE("A 7.0 mix exported as FLAC or AIFF keeps its speakers, and plays them in place", "[gui][multichannel]")
{
    JuceFixture fixture;
    // L R C Ls Rs Lss Rss, as a WAV holds it - where a FLAC that doesn't say
    // is FLAC's 6.1, and an AIFF that doesn't is anyone's guess.
    const auto seven = engine::speakers::defaultLayout(7);

    juce::AudioBuffer<float> audio(7, (int) (kRate * 4.0));
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto v = (float) std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / kRate);
        for (int ch = 0; ch < 7; ++ch)
            audio.setSample(ch, i, levelOf(ch) * v);
    }

    for (const auto format : { engine::ExportFormat::Flac, engine::ExportFormat::Aiff })
    {
        const bool flac = format == engine::ExportFormat::Flac;
        INFO((flac ? "FLAC" : "AIFF"));
        const juce::TemporaryFile temp(flac ? ".flac" : ".aiff");
        engine::ExportOptions     options;
        options.format        = format;
        options.sampleRate    = kRate;
        options.bitsPerSample = 24;
        options.channelLayout = seven;
        options.tags.title    = "Seven";
        REQUIRE(engine::writeAudioFile(temp.getFile(), audio, options));
        CHECK(engine::audioformats::channelLayoutOf(temp.getFile()) == seven);

        // A FLAC's tags and its speakers, side by side in its comments.
        if (flac)
        {
            juce::MemoryBlock data;
            REQUIRE(temp.getFile().loadFileAsData(data));
            const std::string text(static_cast<const char*>(data.getData()), data.getSize());
            CHECK(text.find("TITLE=Seven") != std::string::npos);
            CHECK(text.find("WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x0637") != std::string::npos);
        }

        engine::AudioEngine engine(false);
        engine.setMixChannels(7);
        REQUIRE(engine.mixLayout() == seven);
        playFile(engine, temp.getFile());
        engine.setActiveTrackCount(1);

        const auto rendered = render(engine);
        REQUIRE(rendered.getNumChannels() == 7);
        for (int ch = 0; ch < 7; ++ch)
        {
            INFO(ch);
            CHECK_THAT(middlePeak(rendered, ch), WithinAbs(levelOf(ch), 0.003));
        }
    }
}

TEST_CASE("A BW64 export says what its channels are for as ADM", "[gui][multichannel][adm]")
{
    JuceFixture fixture;
    const std::pair<S, const char*> cases[] { { S::stereo(), "AP_00010002" },
                                              { fivePointOne, "AP_00010003" },
                                              { engine::speakers::defaultLayout(7), "AP_00011001" },
                                              { sevenPointOne, "AP_0001000f" },
                                              { S::quadraphonic(), "AP_00011001" },
                                              { S::ambisonic(1), "AP_00040001" } };
    for (const auto& [layout, pack] : cases)
    {
        INFO(pack << ", " << layout.size() << " channels");
        const juce::TemporaryFile temp(".wav");
        juce::AudioBuffer<float>  audio(layout.size(), 4800);
        audio.clear();
        engine::ExportOptions options;
        options.format        = engine::ExportFormat::Bw64;
        options.sampleRate    = kRate;
        options.bitsPerSample = 24;
        options.channelLayout = layout;
        options.tags.title    = "Bed & Room";
        REQUIRE(engine::writeAudioFile(temp.getFile(), audio, options));

        juce::MemoryBlock data;
        REQUIRE(temp.getFile().loadFileAsData(data));
        const auto* bytes = static_cast<const std::uint8_t*>(data.getData());
        const engine::pcmcontainer::ReadAt read = [&](std::uint64_t offset, std::uint8_t* to, std::size_t count)
        {
            if (offset + count > data.getSize())
                return false;
            std::memcpy(to, bytes + offset, count);
            return true;
        };
        CHECK(std::memcmp(bytes, "BW64", 4) == 0);

        const auto chna = engine::adm::waveChunk(read, data.getSize(), "chna");
        const auto axml = engine::adm::waveChunk(read, data.getSize(), "axml");
        REQUIRE(chna);
        REQUIRE(axml);
        const auto tracks = engine::adm::parseChna(chna->data(), chna->size());
        REQUIRE(tracks);
        REQUIRE((int) tracks->size() == layout.size());

        const auto xml = juce::XmlDocument::parse(juce::String::fromUTF8(reinterpret_cast<const char*>(axml->data()),
                                                                         (int) axml->size()));
        REQUIRE(xml != nullptr);
        CHECK(xml->hasTagName("ebuCoreMain"));
        const auto* core     = xml->getChildByName("coreMetadata");
        const auto* format   = core != nullptr ? core->getChildByName("format") : nullptr;
        const auto* extended = format != nullptr ? format->getChildByName("audioFormatExtended") : nullptr;
        REQUIRE(extended != nullptr);
        REQUIRE(extended->getChildByName("audioProgramme") != nullptr);
        CHECK(extended->getChildByName("audioProgramme")->getStringAttribute("audioProgrammeName") == "Bed & Room");

        // One object, playing every track as the pack.
        const auto* object = extended->getChildByName("audioObject");
        REQUIRE(object != nullptr);
        CHECK(object->getChildElementAllSubText("audioPackFormatIDRef", {}) == pack);
        int uidRefs = 0;
        for (auto* ref : object->getChildWithTagNameIterator("audioTrackUIDRef"))
            uidRefs += ref != nullptr ? 1 : 0;
        CHECK(uidRefs == layout.size());

        // Each track the chna lists, the axml describes: the same track format and pack.
        for (const auto& track : *tracks)
        {
            const juce::String      uid = engine::adm::trackUid(track.index - 1);
            const juce::XmlElement* described = nullptr;
            for (auto* each : extended->getChildWithTagNameIterator("audioTrackUID"))
                if (each->getStringAttribute("UID") == uid)
                    described = each;
            REQUIRE(described != nullptr);
            CHECK(described->getChildElementAllSubText("audioTrackFormatIDRef", {}).toLowerCase() == juce::String(track.trackFormat));
            CHECK(described->getChildElementAllSubText("audioPackFormatIDRef", {}).toLowerCase() == juce::String(track.pack));
            CHECK(juce::String(track.pack) == juce::String(pack).toLowerCase());
        }

        // A pack of its own is defined in it, of as many speakers; BS.2094's aren't.
        const auto* ownPack = extended->getChildByName("audioPackFormat");
        CHECK((ownPack != nullptr) == (juce::String(pack) == engine::adm::kOwnPackId));
        if (ownPack != nullptr)
        {
            int speakers = 0;
            for (auto* ref : ownPack->getChildWithTagNameIterator("audioChannelFormatIDRef"))
                speakers += ref != nullptr ? 1 : 0;
            CHECK(speakers == layout.size());
        }

        // Read back, the speakers it was for (AmbiX as numbered channels, as
        // from a WAV), and still a BW64 with every sample there.
        CHECK(engine::audioformats::channelLayoutOf(temp.getFile())
              == (layout.getAmbisonicOrder() > 0 ? S::discreteChannels(layout.size()) : layout));
        juce::AudioFormatManager formats;
        engine::audioformats::registerAll(formats);
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(temp.getFile()));
        REQUIRE(reader != nullptr);
        CHECK(reader->getFormatName() == "BW64 file");
        CHECK(reader->lengthInSamples == 4800);
        CHECK((int) reader->numChannels == layout.size());
    }

    // Numbered channels have no ADM speakers: a BW64 of them has no chna.
    {
        const juce::TemporaryFile temp(".wav");
        juce::AudioBuffer<float>  audio(6, 480);
        audio.clear();
        engine::ExportOptions options;
        options.format        = engine::ExportFormat::Bw64;
        options.channelLayout = S::discreteChannels(6);
        REQUIRE(engine::writeAudioFile(temp.getFile(), audio, options));
        juce::MemoryBlock data;
        REQUIRE(temp.getFile().loadFileAsData(data));
        const std::string text(static_cast<const char*>(data.getData()), data.getSize());
        CHECK(text.find("chna") == std::string::npos);
        CHECK(engine::audioformats::channelLayoutOf(temp.getFile()) == S::discreteChannels(6));
    }

    // A chna says more than a header: a WAV of numbered channels whose ADM
    // says 5.1 is 5.1. Said once.
    const juce::TemporaryFile wav(".wav");
    writeChannels(wav.getFile(), 6, S::discreteChannels(6));
    REQUIRE(engine::audioformats::channelLayoutOf(wav.getFile()) == S::discreteChannels(6));
    REQUIRE(engine::audioformats::writeAdm(wav.getFile(), fivePointOne, kRate, 32, "Bed"));
    CHECK(engine::audioformats::channelLayoutOf(wav.getFile()) == fivePointOne);
    CHECK_FALSE(engine::audioformats::writeAdm(wav.getFile(), fivePointOne, kRate, 32, "Bed"));
}

TEST_CASE("A render with objects puts a track panned around after the mix, its source as it leaves its fader", "[gui][multichannel][adm][objects]")
{
    JuceFixture               fixture;
    const juce::TemporaryFile mono(".wav"), stereo(".wav");
    engine::AudioEngine       engine(false);
    engine.setMixChannels(6);

    // A mono track panned around, turned down 6 dB, and a stereo one on the
    // front pair in the bed.
    engine.setTrackSpeakers(0, engine::TrackSpeakers::Panned);
    engine.setTrackSurroundPan(0, -110.0f, 60.0f, 0.0f);
    engine.setTrackGainDb(0, -6.0f);
    playFile(engine, writeChannels(mono.getFile(), 1), 0, 1);
    playFile(engine, writeChannels(stereo.getFile(), 2), 1, 2);
    engine.setActiveTrackCount(2);
    REQUIRE(engine.objectTracks() == std::vector<engine::AudioEngine::ObjectTrack> { { 0, 1 } });

    engine::AudioEngine::OfflineRenderOptions options;
    options.lengthBeats = 8.0;
    options.sampleRate  = kRate;
    options.objects     = true;
    const auto rendered = engine.renderOffline(options);
    REQUIRE(rendered.getNumChannels() == 7);

    // The bed has the stereo track and nothing of the panned one: its Ls,
    // where it would have been, is empty.
    CHECK_THAT(middlePeak(rendered, 0), WithinAbs(levelOf(0), 0.003));
    CHECK_THAT(middlePeak(rendered, 1), WithinAbs(levelOf(1), 0.003));
    CHECK(middlePeak(rendered, 4) < 1.0e-4f);
    CHECK_THAT(middlePeak(rendered, 6), WithinAbs(levelOf(0) * juce::Decibels::decibelsToGain(-6.0f), 0.003));

    // Without objects, it's panned into the bed as ever, and nothing after.
    options.objects = false;
    const auto mixed = engine.renderOffline(options);
    REQUIRE(mixed.getNumChannels() == 6);
    CHECK(middlePeak(mixed, 4) > 0.01f);

    // Routed to a bus, or as a stem, it's no object.
    options.objects = true;
    engine.setTrackRouting(0, false, 2, {});
    engine.setTrackRouting(2, true, -1, {});
    engine.setTrackAudioClips(2, {});
    engine.setActiveTrackCount(3);
    CHECK(engine.objectTracks().empty());
    CHECK(engine.renderOffline(options).getNumChannels() == 6);
}

TEST_CASE("A BW64 with objects says where each is, and reads back as its bed and its objects", "[gui][multichannel][adm][objects]")
{
    JuceFixture               fixture;
    const juce::TemporaryFile temp(".wav");
    juce::AudioBuffer<float>  audio(8, 4800); // 5.1, then a stereo object
    for (int ch = 0; ch < 8; ++ch)
        juce::FloatVectorOperations::fill(audio.getWritePointer(ch), 0.01f * (float) (ch + 1), audio.getNumSamples());

    engine::ExportOptions options;
    options.format        = engine::ExportFormat::Bw64;
    options.sampleRate    = kRate;
    options.bitsPerSample = 32;
    options.channelLayout = fivePointOne;
    options.admObjects    = { { "Pad", { { { 0.0, 0.1, 30.0, 0.0, 1.0 } }, { { 0.0, 0.1, -30.0, 0.0, 1.0 } } } } };
    REQUIRE(engine::writeAudioFile(temp.getFile(), audio, options));

    // All eight channels, the bed's speakers said by the ADM, not the header.
    juce::AudioFormatManager formats;
    engine::audioformats::registerAll(formats);
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(temp.getFile()));
    REQUIRE(reader != nullptr);
    CHECK(reader->numChannels == 8);

    const auto reading = engine::audioformats::admReadingOf(temp.getFile());
    REQUIRE(reading);
    REQUIRE(reading->channels.size() == 8);
    const auto [mask, bed] = engine::adm::bedOf(*reading);
    CHECK(mask == 0x3fu);
    CHECK(bed.size() == 6);
    REQUIRE(reading->objects.size() == 1);
    CHECK(reading->objects[0].name == "Pad");
    CHECK(reading->objectChannels[0] == std::vector<int> { 6, 7 });
    CHECK(reading->objects[0].channels[1][0].azimuth == Catch::Approx(-30.0));

    // The file's samples are where they were written.
    juce::AudioBuffer<float> back(8, 4800);
    reader->read(&back, 0, 4800, 0, true, true);
    CHECK_THAT(back.getSample(7, 100), WithinAbs(0.08f, 1.0e-6));
}

namespace
{
    /** @p taps' level at @p hz, played at @p rate, in dB. */
    double gainAt(const std::vector<float>& taps, double rate, double hz)
    {
        std::complex<double> sum {};
        for (size_t n = 0; n < taps.size(); ++n)
            sum += (double) taps[n] * std::polar(1.0, -2.0 * juce::MathConstants<double>::pi * hz * (double) n / rate);
        return 20.0 * std::log10(std::abs(sum) + 1.0e-12);
    }

    /** How much of @p taps' energy, played at @p rate, is between @p lo and
        @p hi, in dB: its spectrum, summed. */
    double bandOf(const std::vector<float>& taps, double rate, double lo, double hi)
    {
        double total = 0.0;
        for (double hz = lo; hz < hi; hz += 100.0)
            total += std::pow(10.0, gainAt(taps, rate, hz) / 10.0);
        return 10.0 * std::log10(total);
    }
}

TEST_CASE("MIT's KEMAR measurements: every direction, both ears, the left the right mirrored", "[gui][multichannel][binaural][kemar]")
{
    using namespace engine;
    int total = 0;
    for (const auto& level : kemar::kElevations)
        total += level.count;
    CHECK(total == kemar::kDirections);
    CHECK(kemar::kElevations.front().degrees == -40);
    CHECK(kemar::kElevations.back().degrees == 90);

    // Ahead, both ears alike; a sound to the left is one to the right,
    // mirrored.
    const auto ahead = kemar::nearest(0.0f, 0.0f);
    CHECK(ahead.azimuth == 0.0f);
    CHECK_FALSE(ahead.mirrored);
    CHECK(std::equal(kemar::response(ahead, 0), kemar::response(ahead, 0) + kemar::kTaps, kemar::response(ahead, 1)));

    const auto left = kemar::nearest(-30.0f, 0.0f), right = kemar::nearest(30.0f, 0.0f);
    CHECK(left.mirrored);
    CHECK(left.azimuth == -30.0f);
    CHECK(left.index == right.index);
    CHECK(std::equal(kemar::response(left, 0), kemar::response(left, 0) + kemar::kTaps, kemar::response(right, 1)));

    // The nearest of what was measured, round the sphere and past 180.
    CHECK(kemar::nearest(0.0f, 90.0f).elevation == 90.0f);
    CHECK(kemar::nearest(10.0f, -80.0f).elevation == -40.0f); // as low as it goes
    CHECK(kemar::nearest(190.0f, 0.0f).azimuth == -170.0f);
    CHECK(kemar::nearest(112.0f, 0.0f).azimuth == 110.0f);
}

TEST_CASE("The measured head's ears are as loud at any rate", "[gui][multichannel][binaural][kemar]")
{
    using namespace engine;
    const auto measured = binaural::measuredEars(30.0f, 0.0f, kemar::kSampleRate);
    REQUIRE(measured[1].size() == (size_t) kemar::kTaps);
    CHECK(measured[1][20] == (float) kemar::response(kemar::nearest(30.0f, 0.0f), 1)[20] * kemar::kScale);

    for (const double rate : { 32000.0, 48000.0, 96000.0 })
    {
        INFO(rate);
        const auto ears = binaural::measuredEars(30.0f, 0.0f, rate);
        CHECK(ears[0].size() > (size_t) (kemar::kTaps * rate / kemar::kSampleRate) - 2);
        for (int e = 0; e < 2; ++e)
            for (const double hz : { 500.0, 2000.0, 6000.0, 12000.0 })
            {
                INFO("ear " << e << " at " << hz << " Hz");
                CHECK_THAT(gainAt(ears[(size_t) e], rate, hz), WithinAbs(gainAt(measured[(size_t) e], kemar::kSampleRate, hz), 0.5));
            }
    }
}

TEST_CASE("The measured head hears what a model only roughly does: behind darker, above brighter", "[gui][multichannel][binaural][kemar]")
{
    using namespace engine;
    const double rate  = kemar::kSampleRate;
    const auto   ahead = binaural::measuredEars(0.0f, 0.0f, rate);
    const auto   back  = binaural::measuredEars(180.0f, 0.0f, rate);
    const auto   above = binaural::measuredEars(0.0f, 40.0f, rate);
    CHECK(bandOf(ahead[0], rate, 8000.0, 12000.0) - bandOf(back[0], rate, 8000.0, 12000.0) > 2.0);
    CHECK(bandOf(above[0], rate, 4000.0, 8000.0) - bandOf(ahead[0], rate, 4000.0, 8000.0) > 3.0);

    // And the near ear's the louder, and first.
    const auto side = binaural::measuredEars(-60.0f, 0.0f, rate);
    CHECK(bandOf(side[0], rate, 1000.0, 8000.0) - bandOf(side[1], rate, 1000.0, 8000.0) > 6.0);
}

TEST_CASE("Either head can be chosen, the model as it was", "[gui][multichannel][binaural][kemar]")
{
    std::vector<float> click(512, 0.0f);
    click[16] = 1.0f;
    const auto signal = onChannel(fivePointOne, 0, click);

    const auto measured = engine::binaural::render(signal, fivePointOne, kRate, engine::binaural::Head::Measured);
    const auto modelled = engine::binaural::render(signal, fivePointOne, kRate, engine::binaural::Head::Model);
    for (const auto* ears : { &measured, &modelled })
    {
        CHECK(onsetIn(*ears, 0) >= 0);
        CHECK(onsetIn(*ears, 1) > onsetIn(*ears, 0)); // the front left reaches the left ear first
    }
    bool differ = false;
    for (int i = 0; i < measured.getNumSamples() && ! differ; ++i)
        differ = std::abs(measured.getSample(0, i) - modelled.getSample(0, i)) > 1.0e-4f;
    CHECK(differ);

    // Both about as loud: neither head turns a mix up or down.
    const auto noise = [] { juce::Random random(7); std::vector<float> out(9600); for (auto& v : out) v = 0.5f * (random.nextFloat() - 0.5f); return out; }();
    const auto a = engine::binaural::render(onChannel(fivePointOne, 2, noise), fivePointOne, kRate, engine::binaural::Head::Measured);
    const auto b = engine::binaural::render(onChannel(fivePointOne, 2, noise), fivePointOne, kRate, engine::binaural::Head::Model);
    CHECK(std::abs(juce::Decibels::gainToDecibels(rms(a, 0) / rms(b, 0))) < 4.0f);

    JuceFixture         fixture;
    engine::AudioEngine engine(false);
    CHECK(engine.binauralHead() == engine::binaural::Head::Measured);
    engine.setBinauralHead(engine::binaural::Head::Model);
    CHECK(engine.binauralHead() == engine::binaural::Head::Model);
}
