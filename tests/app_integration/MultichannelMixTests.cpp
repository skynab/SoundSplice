#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>

#include "AppFixture.h"
#include "CommandTable.h"
#include "ExportChoice.h"
#include "StemNaming.h"
#include "engine/AudioExport.h"
#include "engine/AudioFormats.h"
#include "engine/ClipRouting.h"
#include "engine/SpeakerLayout.h"

using namespace soundsplice;
using T = MainComponentTestAccess;
using Catch::Matchers::WithinAbs;
using S = juce::AudioChannelSet;

// A Multitrack mix wider than stereo: Edit > Mix Format, each track's
// speakers, and an export of every channel with them.

namespace
{
    constexpr double kRate    = 48000.0;
    constexpr double kSeconds = 2.0;

    float levelOf(int ch) { return 0.06f * (float) (ch + 1); }

    /** Two seconds of one tone on every channel, at levelOf each, for
        @p layout's speakers (the default for @p channels if empty). */
    juce::File writeChannels(AppFixture& app, const juce::String& name, int channels, const S& layout = {})
    {
        juce::AudioBuffer<float> audio(channels, (int) (kSeconds * kRate));
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const auto v = (float) std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / kRate);
            for (int ch = 0; ch < channels; ++ch)
                audio.setSample(ch, i, levelOf(ch) * v);
        }
        engine::ExportOptions options;
        options.sampleRate    = kRate;
        options.bitsPerSample = 24;
        options.channelLayout = layout;
        const auto file       = app.folder.getChildFile(name + ".wav");
        REQUIRE(engine::writeAudioFile(file, audio, options));
        return file;
    }

    /** @p file read whole. */
    juce::AudioBuffer<float> readAll(const juce::File& file)
    {
        juce::AudioFormatManager formats;
        engine::audioformats::registerAll(formats);
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        REQUIRE(reader != nullptr);
        juce::AudioBuffer<float> audio((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);
        return audio;
    }

    /** Channel @p ch's loudest sample over the middle of @p audio. */
    float middlePeak(const juce::AudioBuffer<float>& audio, int ch)
    {
        return audio.getMagnitude(ch, audio.getNumSamples() / 4, audio.getNumSamples() / 2);
    }

    /** File > Export Audio of the whole project as @p format, to @p file. */
    juce::File exportAs(AppFixture& app, const juce::String& name, engine::ExportFormat format)
    {
        app::ExportChoice choice;
        choice.options.format        = format;
        choice.options.sampleRate    = kRate;
        choice.options.bitsPerSample = 24;
        choice.options.dither        = false;
        choice.tagging               = app::ExportTagging::None;
        const auto file = app.folder.getChildFile(name + "." + engine::extensionFor(format));
        T::exportTo(*app, file, choice);
        REQUIRE(T::finishJob(*app));
        REQUIRE(file.existsAsFile());
        return file;
    }

    /** The arrangement's track with @p file on it. */
    int trackFor(AppFixture& app, const juce::File& file)
    {
        const auto& tracks = T::history(*app).current().tracks;
        for (int i = 0; i < (int) tracks.size(); ++i)
            for (const auto& clip : tracks[(size_t) i].clips)
                if (juce::File(juce::String::fromUTF8(clip.audioFile.c_str())) == file)
                    return i;
        FAIL("no track plays " << file.getFileName());
        return -1;
    }
}

TEST_CASE("Mix Format makes the whole mix wider, and undoes", "[app][multitrack][multichannel]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    REQUIRE(T::history(*app).current().mixChannels == 2);

    T::setMixChannels(*app, 6);
    CHECK(T::history(*app).current().mixChannels == 6);
    CHECK(T::engine(*app).mixChannels() == 6);
    CHECK(T::engine(*app).mixLayout() == S::create5point1());

    REQUIRE(T::run(*app, commands::undo));
    CHECK(T::history(*app).current().mixChannels == 2);
    CHECK(T::engine(*app).mixChannels() == 2);

    // Saved with the project.
    T::setMixChannels(*app, 8);
    const auto project = app.folder.getChildFile("surround.splice");
    REQUIRE(T::saveProjectTo(*app, project));
    CHECK(project.loadFileAsString().contains("MIXCHANNELS 8"));
}

TEST_CASE("A 5.1 file in a 5.1 mix exports as 5.1, every channel in its place", "[app][multitrack][multichannel]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    T::setMixChannels(*app, 6);
    const auto source = writeChannels(app, "mix stem", 6, S::create5point1());
    T::open(*app, source);
    trackFor(app, source);

    const auto file = exportAs(app, "five one", engine::ExportFormat::Wav);
    CHECK(engine::audioformats::channelLayoutOf(file) == S::create5point1());
    const auto audio = readAll(file);
    REQUIRE(audio.getNumChannels() == 6);
    for (int ch = 0; ch < 6; ++ch)
    {
        INFO(ch);
        CHECK_THAT(middlePeak(audio, ch), WithinAbs(levelOf(ch), 0.004));
    }
}

TEST_CASE("A track's speakers put dialogue in the centre and ambience behind", "[app][multitrack][multichannel]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    T::setMixChannels(*app, 6);
    const auto dialogue = writeChannels(app, "dialogue", 1);
    const auto ambience = writeChannels(app, "ambience", 2);
    T::open(*app, dialogue);
    T::open(*app, ambience);

    T::setTrackSpeakers(*app, trackFor(app, dialogue), (int) engine::TrackSpeakers::Centre);
    T::setTrackSpeakers(*app, trackFor(app, ambience), (int) engine::TrackSpeakers::Surround);
    CHECK(T::history(*app).current().tracks[(size_t) trackFor(app, dialogue)].speakers == 1);

    const auto audio = readAll(exportAs(app, "placed", engine::ExportFormat::Wav));
    REQUIRE(audio.getNumChannels() == 6);
    CHECK(middlePeak(audio, 0) < 1.0e-3f);
    CHECK(middlePeak(audio, 1) < 1.0e-3f);
    CHECK_THAT(middlePeak(audio, 2), WithinAbs(levelOf(0), 0.004));
    CHECK(middlePeak(audio, 3) < 1.0e-3f);
    CHECK_THAT(middlePeak(audio, 4), WithinAbs(levelOf(0), 0.004));
    CHECK_THAT(middlePeak(audio, 5), WithinAbs(levelOf(1), 0.004));
}

TEST_CASE("A surround mix exported as a format of two channels is folded down", "[app][multitrack][multichannel]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    T::setMixChannels(*app, 6);
    T::open(*app, writeChannels(app, "bed", 6, S::create5point1()));

    const auto opus = readAll(exportAs(app, "folded", engine::ExportFormat::Opus));
    CHECK(opus.getNumChannels() == 2);
    CHECK(middlePeak(opus, 0) > levelOf(0));

    // A stereo mix folds the same file down the same way, as WAV.
    T::setMixChannels(*app, 2);
    const auto stereo = readAll(exportAs(app, "stereo", engine::ExportFormat::Wav));
    REQUIRE(stereo.getNumChannels() == 2);
    const float half = 0.70710678f;
    CHECK_THAT(middlePeak(stereo, 0), WithinAbs(levelOf(0) + half * (levelOf(2) + levelOf(4)), 0.005));
    CHECK_THAT(middlePeak(stereo, 1), WithinAbs(levelOf(1) + half * (levelOf(2) + levelOf(5)), 0.005));
}

TEST_CASE("A track panned behind the listener exports on the surrounds", "[app][multitrack][multichannel][panner]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    T::setMixChannels(*app, 6);
    const auto voice = writeChannels(app, "fly by", 1);
    T::open(*app, voice);
    const int track = trackFor(app, voice);

    T::setTrackSpeakers(*app, track, (int) engine::TrackSpeakers::Panned);
    T::setSurroundPan(*app, track, 110.0f, 60.0f, 0.0f);
    CHECK(T::history(*app).current().tracks[(size_t) track].surroundAngle == 110.0f);

    auto audio = readAll(exportAs(app, "behind right", engine::ExportFormat::Wav));
    REQUIRE(audio.getNumChannels() == 6);
    CHECK_THAT(middlePeak(audio, 5), WithinAbs(levelOf(0), 0.004));
    for (int ch : { 0, 1, 2, 3, 4 })
        CHECK(middlePeak(audio, ch) < 1.0e-3f);

    // Undone, it's back ahead, in the centre.
    REQUIRE(T::run(*app, commands::undo));
    CHECK(T::history(*app).current().tracks[(size_t) track].surroundAngle == 0.0f);
    audio = readAll(exportAs(app, "ahead", engine::ExportFormat::Wav));
    CHECK_THAT(middlePeak(audio, 2), WithinAbs(levelOf(0), 0.004));
    CHECK(middlePeak(audio, 5) < 1.0e-3f);
}

TEST_CASE("An ambisonic mix exports as AmbiX", "[app][multitrack][multichannel][ambisonic]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    T::setMixAmbisonic(*app, 1);
    CHECK(T::history(*app).current().mixAmbisonicOrder == 1);
    CHECK(T::engine(*app).mixLayout() == S::ambisonic(1));

    const auto voice = writeChannels(app, "overhead", 1);
    T::open(*app, voice);
    const int track = trackFor(app, voice);
    T::setTrackSpeakers(*app, track, (int) engine::TrackSpeakers::Panned);
    T::setSurroundPan(*app, track, -90.0f, 60.0f, 0.0f, 0.0f); // to the left

    const auto file = exportAs(app, "ambix", engine::ExportFormat::Wav);
    CHECK(engine::audioformats::channelLayoutOf(file) == S::discreteChannels(4));
    const auto audio = readAll(file);
    REQUIRE(audio.getNumChannels() == 4);
    CHECK_THAT(middlePeak(audio, 0), WithinAbs(levelOf(0), 0.004)); // W
    CHECK_THAT(middlePeak(audio, 1), WithinAbs(levelOf(0), 0.004)); // Y: the left
    CHECK(middlePeak(audio, 3) < 1.0e-3f);                          // X

    // Back to speakers: the order goes, the 5.1 comes.
    T::setMixChannels(*app, 6);
    CHECK(T::history(*app).current().mixAmbisonicOrder == 0);
    CHECK(T::engine(*app).mixLayout() == S::create5point1());
}

TEST_CASE("An AmbiX clip marked as ambisonics is decoded into a 5.1 mix", "[app][multitrack][multichannel][ambisonic]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    T::setMixChannels(*app, 6);

    // A sound straight ahead: W and X.
    juce::AudioBuffer<float> audio(4, (int) (kSeconds * kRate));
    audio.clear();
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto v = 0.3f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / kRate);
        audio.setSample(0, i, v);
        audio.setSample(3, i, v);
    }
    engine::ExportOptions options;
    options.channelLayout = S::ambisonic(1);
    const auto ambix      = app.folder.getChildFile("ahead.wav");
    REQUIRE(engine::writeAudioFile(ambix, audio, options));

    T::open(*app, ambix);
    const int track = trackFor(app, ambix);
    T::selectTrack(*app, track);
    REQUIRE(T::run(*app, commands::ambisonicChannels));
    CHECK(T::history(*app).current().tracks[(size_t) track].clips.front().ambisonic);

    const auto out = readAll(exportAs(app, "decoded", engine::ExportFormat::Wav));
    REQUIRE(out.getNumChannels() == 6);
    CHECK(middlePeak(out, 2) > middlePeak(out, 4));      // ahead, not behind
    CHECK(middlePeak(out, 2) > 0.2f);
    CHECK(middlePeak(out, 3) < 1.0e-3f);                 // ambisonics has no LFE
    CHECK_THAT(middlePeak(out, 0), WithinAbs(middlePeak(out, 1), 0.002)); // and no side
}

TEST_CASE("A track of its own channel count: mono in a stereo mix, its stem one channel, and undone", "[app][multitrack][multichannel][trackchannels]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    const auto source = writeChannels(app, "stereo take", 2);
    T::open(*app, source);
    const int track = trackFor(app, source);

    // Channels > Mono: kept with the project, and heard as one channel in
    // the middle of the pair.
    T::setTrackChannels(*app, track, 1);
    REQUIRE(T::history(*app).current().tracks[(size_t) track].channels == 1);
    CHECK(T::engine(*app).trackLayout(track) == S::mono());
    const float mono = 0.5f * (levelOf(0) + levelOf(1));
    const auto  mix  = readAll(exportAs(app, "mono mix", engine::ExportFormat::Wav));
    REQUIRE(mix.getNumChannels() == 2);
    CHECK_THAT(middlePeak(mix, 0), WithinAbs(mono, 0.003));
    CHECK_THAT(middlePeak(mix, 1), WithinAbs(mono, 0.003));

    // A stem of it is one channel.
    app::ExportChoice choice;
    choice.options.format        = engine::ExportFormat::Wav;
    choice.options.sampleRate    = kRate;
    choice.options.bitsPerSample = 24;
    choice.options.dither        = false;
    choice.options.contents      = engine::ExportContents::StemsOnly;
    choice.tagging               = app::ExportTagging::None;
    const auto master            = app.folder.getChildFile("stems only.wav");
    T::exportTo(*app, master, choice);
    REQUIRE(T::finishJob(*app));
    const auto stems = app::stemFolderFor(master).findChildFiles(juce::File::findFiles, false, "*.wav");
    juce::File ours;
    for (const auto& file : stems)
        if (file.getFileName().contains(juce::String(T::history(*app).current().tracks[(size_t) track].name)))
            ours = file;
    INFO(stems.size() << " stems");
    REQUIRE(ours.existsAsFile());
    const auto stem = readAll(ours);
    REQUIRE(stem.getNumChannels() == 1);
    CHECK_THAT(middlePeak(stem, 0), WithinAbs(mono, 0.003));

    const auto project = app.folder.getChildFile("mono track.splice");
    REQUIRE(T::saveProjectTo(*app, project));
    CHECK(project.loadFileAsString().contains("TRACKCHANNELS 1"));

    // Undone, it's as wide as the mix again.
    REQUIRE(T::run(*app, commands::undo));
    CHECK(T::history(*app).current().tracks[(size_t) track].channels == 0);
    CHECK(T::engine(*app).trackLayout(track) == S::stereo());
    const auto again = readAll(exportAs(app, "stereo mix", engine::ExportFormat::Wav));
    CHECK_THAT(middlePeak(again, 0), WithinAbs(levelOf(0), 0.003));
    CHECK_THAT(middlePeak(again, 1), WithinAbs(levelOf(1), 0.003));
}

TEST_CASE("Tracks panned around export as ADM objects, and import back onto tracks panned the same", "[app][multitrack][multichannel][adm][objects]")
{
    juce::File exported;
    {
        AppFixture app;
        T::workspace(*app, layouts::Workspace::MusicCreation);
        T::setMixChannels(*app, 6);
        const auto bed   = writeChannels(app, "bed", 2);
        const auto voice = writeChannels(app, "voice", 1);
        T::open(*app, bed);
        T::open(*app, voice);
        const int voiceTrack = trackFor(app, voice);

        // The voice panned around, from 80 degrees left at the start to 80
        // right two beats (a second) in, past the front.
        T::setTrackSpeakers(*app, voiceTrack, (int) engine::TrackSpeakers::Panned);
        T::history(*app).edit("Move the voice", [voiceTrack](model::Song& s)
        {
            auto& lane = s.tracks[(size_t) voiceTrack].laneFor(model::TrackParam::SurroundAngle);
            lane.addPoint(0.0, -80.0f);
            lane.addPoint(2.0, 80.0f);
        });
        T::syncEngine(*app);

        app::ExportChoice choice;
        choice.options.format          = engine::ExportFormat::Bw64;
        choice.options.sampleRate      = kRate;
        choice.options.bitsPerSample   = 24;
        choice.options.dither          = false;
        choice.options.pannedAsObjects = true;
        choice.tagging                 = app::ExportTagging::None;
        exported                       = app.folder.getParentDirectory().getChildFile("objects export.wav");
        T::exportTo(*app, exported, choice);
        REQUIRE(T::finishJob(*app));
        REQUIRE(exported.existsAsFile());

        // The bed's six and the voice's one; the voice where it is, as ADM
        // has it - from 80 to the left to 80 to the right - not in the bed.
        const auto mix = readAll(exported);
        REQUIRE(mix.getNumChannels() == 7);
        CHECK_THAT(middlePeak(mix, 6), WithinAbs(levelOf(0), 0.003));
        CHECK(middlePeak(mix, 4) < 1.0e-4f);
        const auto reading = engine::audioformats::admReadingOf(exported);
        REQUIRE(reading);
        REQUIRE(reading->objects.size() == 1);
        const auto& blocks = reading->objects[0].channels[0];
        REQUIRE(blocks.size() > 5);
        CHECK(blocks.front().azimuth == Catch::Approx(80.0));
        CHECK(blocks.back().azimuth == Catch::Approx(-80.0));
    }

    // Brought into another project: the bed on a track, the voice on one
    // panned around, its angle automated as it was.
    AppFixture other;
    T::workspace(*other, layouts::Workspace::MusicCreation);
    T::setMixChannels(*other, 6);
    const int before = (int) T::history(*other).current().tracks.size();
    T::open(*other, exported);
    const auto& tracks = T::history(*other).current().tracks;
    REQUIRE((int) tracks.size() == before + 2);
    const auto& bedTrack   = tracks[(size_t) before];
    const auto& voiceTrack = tracks[(size_t) before + 1];
    CHECK(bedTrack.speakers == 0);
    REQUIRE(bedTrack.clips.size() == 1);
    CHECK(AppFixture::secondsIn(juce::File(juce::String::fromUTF8(bedTrack.clips[0].audioFile.c_str()))) > 1.0);
    CHECK(voiceTrack.speakers == (int) engine::TrackSpeakers::Panned);
    CHECK(voiceTrack.surroundAngle == Catch::Approx(-80.0).margin(0.5));
    const auto* lane = voiceTrack.lane(model::TrackParam::SurroundAngle);
    REQUIRE(lane != nullptr);
    CHECK(lane->valueAt(1.0) == Catch::Approx(0.0).margin(2.0));
    CHECK(lane->valueAt(3.0) == Catch::Approx(80.0).margin(0.5));

    // One undo takes it all back.
    REQUIRE(T::run(*other, commands::undo));
    CHECK((int) T::history(*other).current().tracks.size() == before);
    exported.deleteFile();
}
