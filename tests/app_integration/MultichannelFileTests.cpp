#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <cstring>

#include "AppFixture.h"
#include "CommandTable.h"
#include "engine/AudioFormats.h"
#include "engine/SpeakerLayout.h"

using namespace soundsplice;
using T = MainComponentTestAccess;
using Catch::Matchers::WithinAbs;
using S = juce::AudioChannelSet;

// Files of more than two channels in the Waveform editor: every channel
// opened, edited and saved as itself, in its place, with the speakers the
// file gives it.

namespace
{
    constexpr double kRate    = 48000.0;
    constexpr double kSeconds = 2.0;

    /** How loud channel @p ch is written: each its own, so a channel that
        moved or was dropped shows. */
    float levelOf(int ch) { return 0.08f * (float) (ch + 1); }

    /** Two seconds of tone on every channel of @p layout, at levelOf each,
        written as @p format with that layout. A WAV of numbered channels is
        marked as such, as a recorder writes one. */
    juce::File writeChannels(AppFixture& app, const juce::String& name, const S& layout, juce::AudioFormat& format,
                             const juce::String& extension = ".wav")
    {
        const int                channels = layout.size();
        const int                frames   = (int) (kSeconds * kRate);
        juce::AudioBuffer<float> audio(channels, frames);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < frames; ++i)
                audio.setSample(ch, i, levelOf(ch) * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / kRate));

        const auto file = app.folder.getChildFile(name + extension);
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
            auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
                                                             .withSampleRate(kRate)
                                                             .withBitsPerSample(24)
                                                             .withChannelLayout(layout));
            REQUIRE(writer != nullptr);
            REQUIRE(writer->writeFromAudioSampleBuffer(audio, 0, frames));
        }
        if (layout.isDiscreteLayout() && extension == ".wav")
            REQUIRE(engine::audioformats::markDiscreteChannels(file));
        REQUIRE(engine::audioformats::channelLayoutOf(file) == layout);
        return file;
    }

    juce::File writeWav(AppFixture& app, const juce::String& name, const S& layout)
    {
        juce::WavAudioFormat wav;
        return writeChannels(app, name, layout, wav);
    }

    /** Every channel of @p file over [@p from, @p to) seconds. */
    juce::AudioBuffer<float> readSeconds(const juce::File& file, double from, double to)
    {
        juce::AudioFormatManager formats;
        engine::audioformats::registerAll(formats);
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        REQUIRE(reader != nullptr);
        const auto first = (juce::int64) (from * reader->sampleRate);
        const int  count = (int) ((to - from) * reader->sampleRate);
        juce::AudioBuffer<float> audio((int) reader->numChannels, count);
        REQUIRE(reader->read(audio.getArrayOfWritePointers(), audio.getNumChannels(), first, count));
        return audio;
    }

    int channelsIn(const juce::File& file)
    {
        juce::AudioFormatManager formats;
        engine::audioformats::registerAll(formats);
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        return reader == nullptr ? 0 : (int) reader->numChannels;
    }

    /** Opens @p file in the Waveform editor, deletes [0.5, 1.0) and saves it
        in place. */
    void editAndSave(AppFixture& app, const juce::File& file)
    {
        T::open(*app, file);
        REQUIRE(T::selectedClip(*app) != nullptr);
        T::editor(*app).selectRange({ 0.5, 1.0 });
        REQUIRE(T::run(*app, commands::deleteAudio));
        REQUIRE(T::canSaveInPlace(*app));
        T::save(*app);
    }

    /** That each channel of @p audio is still the one written there. */
    void requireEachChannelItsOwn(const juce::AudioBuffer<float>& audio)
    {
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        {
            INFO("channel " << ch + 1);
            CHECK_THAT(audio.getMagnitude(ch, 0, audio.getNumSamples()), WithinAbs(levelOf(ch), 0.002));
        }
    }
}

TEST_CASE("A 5.1 file opens in the Waveform editor with a lane for each speaker", "[app][waveform][multichannel]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, writeWav(app, "mix", S::create5point1()));

    REQUIRE(T::selectedClip(*app) != nullptr);
    CHECK(T::editor(*app).channelNames().joinIntoString(" ") == "L R C LFE Ls Rs");
}

TEST_CASE("Saving an edited 5.1 file keeps its six channels, in their places, as 5.1", "[app][waveform][multichannel][save]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = writeWav(app, "mix", S::create5point1());

    editAndSave(app, file);

    CHECK(std::abs(AppFixture::secondsIn(file) - 1.5) < 0.01);
    REQUIRE(channelsIn(file) == 6);
    CHECK(engine::audioformats::channelLayoutOf(file) == S::create5point1());
    requireEachChannelItsOwn(readSeconds(file, 0.0, 1.5));
}

TEST_CASE("Silence in a multichannel file silences every channel, and only there", "[app][waveform][multichannel]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = writeWav(app, "mix", S::create5point1());
    T::open(*app, file);

    T::editor(*app).selectRange({ 0.5, 1.0 });
    REQUIRE(T::run(*app, commands::silenceAudio));
    REQUIRE(T::canSaveInPlace(*app));
    T::save(*app);

    REQUIRE(channelsIn(file) == 6);
    const auto silenced = readSeconds(file, 0.55, 0.95);
    for (int ch = 0; ch < 6; ++ch)
    {
        INFO("channel " << ch + 1);
        CHECK(silenced.getMagnitude(ch, 0, silenced.getNumSamples()) < 1.0e-4f);
    }
    requireEachChannelItsOwn(readSeconds(file, 1.05, 1.95));
}

TEST_CASE("A 7.1 file is saved as the 7.1 it was", "[app][waveform][multichannel][save]")
{
    // WAV's 7.1 has side speakers after the rear ones; JUCE's writer, given
    // only a count of eight, would make it a different 7.1.
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto layout = engine::speakers::layoutFromMask(0x63f, 8);
    const auto file   = writeWav(app, "film", layout);

    T::open(*app, file);
    CHECK(T::editor(*app).channelNames().joinIntoString(" ") == "L R C LFE Ls Rs Lss Rss");
    editAndSave(app, file);

    REQUIRE(channelsIn(file) == 8);
    CHECK(engine::audioformats::channelLayoutOf(file) == layout);
    requireEachChannelItsOwn(readSeconds(file, 0.0, 1.5));
}

TEST_CASE("Six channels for no speaker are numbered, and stay that way through a save", "[app][waveform][multichannel][save]")
{
    // A recorder's six microphones: not a 5.1 mix, whatever their count.
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = writeWav(app, "six mics", S::discreteChannels(6));

    T::open(*app, file);
    CHECK(T::editor(*app).channelNames().joinIntoString(" ") == "1 2 3 4 5 6");
    editAndSave(app, file);

    REQUIRE(channelsIn(file) == 6);
    CHECK(engine::audioformats::channelLayoutOf(file) == S::discreteChannels(6));
    requireEachChannelItsOwn(readSeconds(file, 0.0, 1.5));
}

TEST_CASE("A 5.1 Wave64 file keeps its speakers when it's saved in place", "[app][waveform][multichannel][save]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    auto       wave64 = engine::audioformats::createWave64Format();
    const auto file   = writeChannels(app, "stem", S::create5point1(), *wave64, ".w64");

    editAndSave(app, file);

    juce::MemoryBlock saved;
    REQUIRE(file.loadFileAsData(saved));
    CHECK(std::memcmp(saved.getData(), "riff", 4) == 0); // still Wave64
    REQUIRE(channelsIn(file) == 6);
    CHECK(engine::audioformats::channelLayoutOf(file) == S::create5point1());
    requireEachChannelItsOwn(readSeconds(file, 0.0, 1.5));
}

TEST_CASE("Apply Effects runs on every channel of a 5.1 file, not only the front two", "[app][waveform][multichannel]")
{
    // A built-in effect keeps state for two channels, so the chain runs on
    // the file a pair at a time.
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = writeWav(app, "mix", S::create5point1());
    const auto before = readSeconds(file, 0.5, 1.5);
    T::open(*app, file);

    model::EffectSlot drive;
    drive.kind          = model::EffectKind::Drive;
    drive.enabled       = true;
    drive.drive.enabled = true;
    T::editor(*app).selectRange({ 0.25, 1.75 });
    T::applyEffects(*app, { drive });
    REQUIRE(T::canSaveInPlace(*app));
    T::save(*app);

    REQUIRE(channelsIn(file) == 6);
    const auto after = readSeconds(file, 0.5, 1.5);
    for (int ch = 0; ch < 6; ++ch)
    {
        INFO("channel " << ch + 1);
        double change = 0.0;
        for (int i = 0; i < after.getNumSamples(); ++i)
            change = std::max(change, (double) std::abs(after.getSample(ch, i) - before.getSample(ch, i)));
        CHECK(change > 0.01);
    }
}

TEST_CASE("A 5.1 file plays in the Waveform editor", "[app][waveform][multichannel]")
{
    // Folded down to the two speakers it's heard on (engine/SpeakerLayout.h
    // has the arithmetic, tested in its own right).
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, writeWav(app, "mix", S::create5point1()));

    T::play(*app);
    CHECK(T::filePlayback(*app).active);
    CHECK(T::engine(*app).isAuditioning());
}

TEST_CASE("An AmbiX file marked as ambisonics is named, heard and saved as AmbiX", "[app][waveform][multichannel][ambisonic]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);

    // Six channels are no whole order: nothing to mark.
    T::open(*app, writeWav(app, "mix", S::create5point1()));
    CHECK_FALSE(T::active(*app, commands::ambisonicChannels));

    // Four numbered channels, as an AmbiX WAV is.
    const auto file = writeWav(app, "field", S::discreteChannels(4));
    T::open(*app, file);
    REQUIRE(T::selectedClip(*app) != nullptr);
    CHECK(T::editor(*app).channelNames().joinIntoString(" ") == "1 2 3 4");
    REQUIRE(T::active(*app, commands::ambisonicChannels));

    REQUIRE(T::run(*app, commands::ambisonicChannels));
    CHECK(T::selectedClip(*app)->ambisonic);
    CHECK(T::editor(*app).channelNames().joinIntoString(" ") == "W Y Z X");
    CHECK_FALSE(T::modified(*app, T::history(*app).current().tracks[(size_t) T::selectedTrack(*app)]));

    // Heard, decoded.
    T::play(*app);
    CHECK(T::filePlayback(*app).active);
    CHECK(T::engine(*app).isAuditioning());
    T::play(*app);

    // Edited and saved: AmbiX still, four numbered channels, not quad.
    T::editor(*app).selectRange({ 0.5, 1.0 });
    REQUIRE(T::run(*app, commands::deleteAudio));
    REQUIRE(T::canSaveInPlace(*app));
    T::save(*app);
    CHECK(engine::audioformats::channelLayoutOf(file) == S::discreteChannels(4));
    requireEachChannelItsOwn(readSeconds(file, 0.0, 1.5));
    CHECK(T::selectedClip(*app)->ambisonic);

    // And unmarked, numbered again.
    REQUIRE(T::run(*app, commands::ambisonicChannels));
    CHECK_FALSE(T::selectedClip(*app)->ambisonic);
    CHECK(T::editor(*app).channelNames().joinIntoString(" ") == "1 2 3 4");
}

TEST_CASE("Listen on Headphones is kept, and a 5.1 file plays through it", "[app][waveform][multichannel][binaural]")
{
    AppFixture app;
    CHECK_FALSE(T::engine(*app).binauralMonitoring());
    REQUIRE(T::run(*app, commands::binauralMonitoring));
    CHECK(T::engine(*app).binauralMonitoring());
    CHECK(T::settings(*app).getValue("binauralMonitoring") == "1");

    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, writeWav(app, "mix", S::create5point1()));
    T::play(*app);
    CHECK(T::filePlayback(*app).active);
    CHECK(T::engine(*app).isAuditioning());
    T::play(*app);

    REQUIRE(T::run(*app, commands::binauralMonitoring));
    CHECK_FALSE(T::engine(*app).binauralMonitoring());
}
