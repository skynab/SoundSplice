#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "AppFixture.h"
#include "CommandTable.h"

#include "../StandInStemModel.h"

using namespace soundsplice;
using T = MainComponentTestAccess;

namespace
{
    /** Two seconds of a three-second tone on the first track, a second into
        the timeline and half a second into its file. */
    juce::File addSong(AppFixture& app)
    {
        auto song = T::history(*app).current();
        const double beatsPerSecond = song.bpm / 60.0;
        const auto   file           = app.writeTone("song", 3.0);
        model::Clip clip;
        clip.id                  = model::allocateId(song);
        clip.audioFile           = file.getFullPathName().toStdString();
        clip.startBeats          = 1.0 * beatsPerSecond;
        clip.lengthBeats         = 2.0 * beatsPerSecond;
        clip.sourceOffsetSeconds = 0.5;
        song.tracks.front().clips.push_back(clip);
        T::history(*app).reset(song);
        T::selectTrack(*app, 0);
        return file;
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

    // A stand-in for HTDemucs that gives each stem its share of the mix.
    const double shares[] { 0.1, 0.2, 0.3, 0.4 };
    const auto   model = app.folder.getChildFile("stand-in.onnx");
    const auto   bytes = testing::standInStemModel(4410, { 0.1f, 0.2f, 0.3f, 0.4f });
    REQUIRE(model.replaceWithData(bytes.data(), bytes.size()));
    T::settings(*app).setValue("stems.model", model.getFullPathName());

    const auto before = T::history(*app).current();
    REQUIRE(T::run(*app, commands::separateStems));
    REQUIRE(T::finishJob(*app));
    INFO(T::status(*app).message());
    REQUIRE_FALSE(T::status(*app).isError());

    const auto& song = T::history(*app).current();
    REQUIRE(song.tracks.size() == before.tracks.size() + 4);
    CHECK(song.tracks[0].muted);
    CHECK(T::selectedTrack(*app) == 1);

    const auto&                    original = song.tracks[0].clips[0];
    const double                   level    = rmsOf(source);
    const std::vector<std::string> names { "Drums", "Bass", "Other", "Vocals" };
    for (size_t k = 0; k < 4; ++k)
    {
        const auto& track = song.tracks[k + 1];
        CHECK(track.name == song.tracks[0].name + " " + names[k]);
        REQUIRE(track.clips.size() == 1);
        const auto& clip = track.clips[0];
        CHECK(clip.startBeats == original.startBeats);
        CHECK(clip.lengthBeats == original.lengthBeats);
        CHECK(clip.sourceOffsetSeconds == original.sourceOffsetSeconds);

        // A file the length of the original, in the edits folder, with the
        // stem's share of it.
        const juce::File stem(juce::String::fromUTF8(clip.audioFile.c_str()));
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
