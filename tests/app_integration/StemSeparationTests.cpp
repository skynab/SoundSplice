#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "AppFixture.h"
#include "CommandTable.h"

#include "../StandInStemModel.h"

using namespace soundsplice;
using T = MainComponentTestAccess;

namespace
{
    /** @p clipSeconds of a @p fileSeconds-long tone on the first track, a
        second into the timeline and @p offsetSeconds into its file. */
    juce::File addSong(AppFixture& app, double fileSeconds = 3.0, double offsetSeconds = 0.5, double clipSeconds = 2.0)
    {
        auto song = T::history(*app).current();
        const double beatsPerSecond = song.bpm / 60.0;
        const auto   file           = app.writeTone("song", fileSeconds);
        model::Clip clip;
        clip.id                  = model::allocateId(song);
        clip.audioFile           = file.getFullPathName().toStdString();
        clip.startBeats          = 1.0 * beatsPerSecond;
        clip.lengthBeats         = clipSeconds * beatsPerSecond;
        clip.sourceOffsetSeconds = offsetSeconds;
        song.tracks.front().clips.push_back(clip);
        T::history(*app).reset(song);
        T::selectTrack(*app, 0);
        return file;
    }

    /** A stand-in for HTDemucs that gives each stem its share of the mix. */
    void useStandInModel(AppFixture& app)
    {
        const auto model = app.folder.getChildFile("stand-in.onnx");
        const auto bytes = testing::standInStemModel(4410, { 0.1f, 0.2f, 0.3f, 0.4f });
        REQUIRE(model.replaceWithData(bytes.data(), bytes.size()));
        T::settings(*app).setValue("stems.model", model.getFullPathName());
    }

    /** Separates the first track, and waits for it. */
    void separate(AppFixture& app, bool vocalsAndInstrumental = false, bool muteOriginal = true)
    {
        const int windows = juce::Desktop::getInstance().getNumComponents();
        T::separateStems(*app, T::history(*app).current().tracks[0].id, vocalsAndInstrumental, muteOriginal);
        // Headless, the job has no progress window, shown or not: on Linux
        // with no window manager, making one ended the test process.
        CHECK(juce::Desktop::getInstance().getNumComponents() == windows);
        REQUIRE(T::finishJob(*app));
        INFO(T::status(*app).message());
        REQUIRE_FALSE(T::status(*app).isError());
    }

    double rmsOf(const juce::File& file)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader == nullptr)
            return -1.0;
        juce::AudioBuffer<float> buffer((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
        return buffer.getRMSLevel(0, 0, buffer.getNumSamples());
    }

    juce::File fileOf(const model::Clip& clip) { return juce::File(juce::String::fromUTF8(clip.audioFile.c_str())); }
}

TEST_CASE("Separate Stems is offered for an audio track in Multitrack", "[app][stems]")
{
    AppFixture app;
    T::selectTrack(*app, 0);
    CHECK_FALSE(T::active(*app, commands::separateStems)); // nothing on it

    addSong(app);
    CHECK(T::active(*app, commands::separateStems));

    T::workspace(*app, layouts::Workspace::AudioEditing);
    CHECK_FALSE(T::active(*app, commands::separateStems));
}

TEST_CASE("Separating a track puts each stem on a track of its own under it", "[app][stems]")
{
   #if ! SOUNDSPLICE_ONNXRUNTIME
    SKIP("no ONNX Runtime in this build");
   #endif
    AppFixture app;
    const auto source = addSong(app);
    useStandInModel(app);

    const auto before = T::history(*app).current();
    separate(app);

    const auto& song = T::history(*app).current();
    REQUIRE(song.tracks.size() == before.tracks.size() + 4);
    CHECK(song.tracks[0].muted);
    CHECK(T::selectedTrack(*app) == 1);

    const auto&                    original = song.tracks[0].clips[0];
    const double                   level    = rmsOf(source);
    const double                   shares[] { 0.1, 0.2, 0.3, 0.4 };
    const std::vector<std::string> names { "Drums", "Bass", "Other", "Vocals" };
    for (size_t k = 0; k < 4; ++k)
    {
        const auto& track = song.tracks[k + 1];
        CHECK(track.name == song.tracks[0].name + " " + names[k]);
        REQUIRE(track.clips.size() == 1);
        const auto& clip = track.clips[0];
        CHECK(clip.startBeats == original.startBeats);
        CHECK(clip.lengthBeats == original.lengthBeats);
        CHECK(clip.sourceOffsetSeconds == original.sourceOffsetSeconds); // the file is short: all of it

        // A file the length of the original, in the edits folder, with the
        // stem's share of it.
        const auto stem = fileOf(clip);
        REQUIRE(stem.existsAsFile());
        CHECK(stem.isAChildOf(T::editsFolder(*app)));
        CHECK(AppFixture::secondsIn(stem) == AppFixture::secondsIn(source));
        CHECK(std::abs(rmsOf(stem) - shares[k] * level) < 0.01 * level);
    }

    // One undo step takes it all back.
    T::history(*app).undo();
    CHECK(T::history(*app).current().tracks.size() == before.tracks.size());
    CHECK_FALSE(T::history(*app).current().tracks[0].muted);
}

TEST_CASE("Only what the clips play is separated", "[app][stems]")
{
   #if ! SOUNDSPLICE_ONNXRUNTIME
    SKIP("no ONNX Runtime in this build");
   #endif
    // Two seconds from eight seconds into a twenty-second file: six seconds
    // are separated, from two before the clip to two after.
    AppFixture app;
    addSong(app, 20.0, 8.0, 2.0);
    useStandInModel(app);
    separate(app);

    const auto& song = T::history(*app).current();
    const auto& clip = song.tracks[1].clips[0];
    CHECK(AppFixture::secondsIn(fileOf(clip)) == 6.0);
    CHECK(clip.sourceOffsetSeconds == 2.0);
    CHECK(clip.startBeats == song.tracks[0].clips[0].startBeats);
}

TEST_CASE("Vocals and instrumental, keeping the original as it was", "[app][stems]")
{
   #if ! SOUNDSPLICE_ONNXRUNTIME
    SKIP("no ONNX Runtime in this build");
   #endif
    AppFixture app;
    const auto source = addSong(app);
    useStandInModel(app);
    const auto before = T::history(*app).current();
    separate(app, true, false);

    const auto& song = T::history(*app).current();
    REQUIRE(song.tracks.size() == before.tracks.size() + 2);
    CHECK_FALSE(song.tracks[0].muted);
    CHECK(song.tracks[1].name == song.tracks[0].name + " Vocals");
    CHECK(song.tracks[2].name == song.tracks[0].name + " Instrumental");

    // The vocals' 0.4 of the mix, and the rest's 0.1 + 0.2 + 0.3.
    const double level = rmsOf(source);
    CHECK(std::abs(rmsOf(fileOf(song.tracks[1].clips[0])) - 0.4 * level) < 0.01 * level);
    CHECK(std::abs(rmsOf(fileOf(song.tracks[2].clips[0])) - 0.6 * level) < 0.01 * level);
}

#if SOUNDSPLICE_ONNXRUNTIME
TEST_CASE("In the Waveform editor, the open file is separated into files opened there", "[app][stems][waveform]")
{
    // An edited file, so what's open is a sequence of its pieces: two
    // seconds of a three-second tone, the middle second cut out.
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    useStandInModel(app);
    const auto file = app.writeTone("interview", 3.0);
    T::open(*app, file);
    T::editor(*app).selectRange({ 1.0, 2.0 });
    REQUIRE(T::run(*app, commands::deleteAudio));
    REQUIRE(T::active(*app, commands::separateStems));

    const auto  before = T::history(*app).current();
    const auto& open   = *std::find_if(before.tracks.begin(), before.tracks.end(), [](const model::Track& t) { return t.waveformOnly; });
    const int windows = juce::Desktop::getInstance().getNumComponents();
    T::separateStems(*app, open.id, false, true);
    CHECK(juce::Desktop::getInstance().getNumComponents() == windows);
    REQUIRE(T::finishJob(*app));
    INFO(T::status(*app).message());
    REQUIRE_FALSE(T::status(*app).isError());

    // Four new files, each opened in the editor, each the open file's two
    // seconds; the file that was open is as it was, and nothing of it muted.
    const auto& song = T::history(*app).current();
    REQUIRE(song.tracks.size() == before.tracks.size() + 4);
    const std::vector<std::string> names { "Drums", "Bass", "Other", "Vocals" };
    for (size_t k = 0; k < 4; ++k)
    {
        const auto& track = song.tracks[before.tracks.size() + k];
        CHECK(track.waveformOnly);
        CHECK(track.name == open.name + " " + names[k]);
        REQUIRE(track.clips.size() == 1);
        CHECK(track.waveformSource == track.clips[0].audioFile);
        CHECK(std::abs(AppFixture::secondsIn(fileOf(track.clips[0])) - 2.0) < 0.01);
        CHECK_FALSE(T::modified(*app, track));
    }
    const auto& kept = *std::find_if(song.tracks.begin(), song.tracks.end(), [&open](const model::Track& t) { return t.id == open.id; });
    CHECK_FALSE(kept.muted);
    CHECK(kept.clips[0].audioFile == open.clips[0].audioFile);
    CHECK(T::selectedTrack(*app) == (int) before.tracks.size());

    // One undo closes them all.
    T::history(*app).undo();
    CHECK(T::history(*app).current().tracks.size() == before.tracks.size());
}
#endif
