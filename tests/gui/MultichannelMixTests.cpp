#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <juce_audio_formats/juce_audio_formats.h>

#include "engine/AudioEngine.h"
#include "engine/AudioExport.h"
#include "engine/ClipRouting.h"
#include "engine/ExportLoudness.h"
#include "engine/SpeakerLayout.h"
#include "model/EffectParams.h"

#include <cmath>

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
