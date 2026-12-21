#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>

#include "AppFixture.h"
#include "CommandTable.h"
#include "ExportChoice.h"
#include "engine/AudioExport.h"
#include "engine/AudioFormats.h"
#include "model/Warp.h"

using namespace soundsplice;
using T = MainComponentTestAccess;
using Catch::Approx;
using Catch::Matchers::WithinAbs;

// A warped clip in the Multitrack, under a tempo map that changes halfway
// through it: what's exported is each of its beats on the song's, and an edit
// to the tempo afterwards takes it along.

namespace
{
    constexpr double kRate = 48000.0;

    /** A 120 bpm click: a 10 ms burst of 1 kHz, faded in and out, on each of
        eight beats, 4 s. */
    juce::File writeClicks(AppFixture& app)
    {
        juce::AudioBuffer<float> audio(1, (int) (4.0 * kRate));
        audio.clear();
        const int burst = (int) (0.01 * kRate);
        for (int beat = 0; beat < 8; ++beat)
            for (int i = 0; i < burst; ++i)
                audio.setSample(0, (int) (beat * 0.5 * kRate) + i,
                                (float) (0.8 * (0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * i / burst))
                                         * std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * i / kRate)));
        engine::ExportOptions options;
        options.sampleRate    = kRate;
        options.bitsPerSample = 24;
        const auto file       = app.folder.getChildFile("clicks.wav");
        REQUIRE(engine::writeAudioFile(file, audio, options));
        return file;
    }

    /** File > Export Audio of the whole project as a WAV, read back whole. */
    juce::AudioBuffer<float> exportMix(AppFixture& app, const juce::String& name)
    {
        app::ExportChoice choice;
        choice.options.format        = engine::ExportFormat::Wav;
        choice.options.sampleRate    = kRate;
        choice.options.bitsPerSample = 24;
        choice.options.dither        = false;
        choice.tagging               = app::ExportTagging::None;
        const auto file              = app.folder.getChildFile(name + ".wav");
        T::exportTo(*app, file, choice);
        REQUIRE(T::finishJob(*app));
        REQUIRE(file.existsAsFile());

        juce::AudioFormatManager formats;
        engine::audioformats::registerAll(formats);
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        REQUIRE(reader != nullptr);
        juce::AudioBuffer<float> audio((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);
        return audio;
    }

    /** The second where the energy of @p audio's first channel within
        @p radius seconds of @p around is centred. */
    double energyCentre(const juce::AudioBuffer<float>& audio, double around, double radius)
    {
        const int from = juce::jmax(0, (int) ((around - radius) * kRate));
        const int to   = juce::jmin(audio.getNumSamples(), (int) ((around + radius) * kRate));
        double    sum = 0.0, weighted = 0.0;
        for (int i = from; i < to; ++i)
        {
            const double power = (double) audio.getSample(0, i) * audio.getSample(0, i);
            sum += power;
            weighted += power * i;
        }
        return sum > 0.0 ? weighted / sum / kRate : -1.0;
    }

    /** The track playing @p file. */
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

    /** Each click of @p mix after the first, where the song puts it: its
        beat in the file, b times half a second, plus the 5 ms to the click's
        middle, played where the warped clip on @p track puts that moment. */
    void requireClicksOnBeats(AppFixture& app, int track, const juce::AudioBuffer<float>& mix)
    {
        const auto& song  = T::history(*app).current();
        const auto& clip  = song.tracks[(size_t) track].clips.front();
        const auto  curve = model::warpedit::curveFor(song, clip);
        const auto  start = model::clockFor(song).secondsAt(clip.startBeats);
        for (int beat = 1; beat < 8; ++beat)
        {
            INFO("beat " << beat);
            const double middle = start + curve.stretchedSeconds(beat * 0.5 + 0.005) - clip.sourceOffsetSeconds;
            REQUIRE_THAT(energyCentre(mix, middle, 0.2), WithinAbs(middle, 0.01));
        }
    }
}

TEST_CASE("A warped clip follows a tempo change halfway through it, and the tempo edits after", "[app][multitrack][warp]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    const auto file = writeClicks(app);
    T::open(*app, file);

    const int   track  = trackFor(app, file);
    const auto& tracks = T::history(*app).current().tracks;
    REQUIRE(tracks[(size_t) track].clips.size() == 1);
    const int trackId = tracks[(size_t) track].id;
    const int clipId  = tracks[(size_t) track].clips.front().id;

    // Its tempo, as Set Clip Tempo gives it, then Warp to Song Tempo.
    T::history(*app).edit("Set clip tempo", [trackId, clipId](model::Song& s)
    {
        model::warpedit::setSourceTempo(s, trackId, clipId, 120.0);
    });
    T::toggleWarp(*app, track, clipId);
    const auto clipOf = [&]() -> const model::Clip& { return T::history(*app).current().tracks[(size_t) track].clips.front(); };
    REQUIRE(clipOf().warp);
    REQUIRE(clipOf().lengthBeats == Approx(8.0));

    // Down to 60 at beat 4: the clip keeps its eight beats, the last four of
    // them twice as long now.
    T::setTempoChangeAt(*app, 4.0, 60.0);
    REQUIRE(clipOf().startBeats == 0.0);
    REQUIRE(clipOf().lengthBeats == Approx(8.0));
    const auto halfway = T::history(*app).current();
    const auto dropped = exportMix(app, "dropped");
    REQUIRE(dropped.getNumSamples() >= (int) (6.0 * kRate) - 1);
    requireClicksOnBeats(app, track, dropped);
    REQUIRE(model::warpedit::curveFor(T::history(*app).current(), clipOf()).stretchedSeconds(3.505) == Approx(5.01)); // beat 7

    // The change edited to 90, then ramped into: still on the beats.
    T::setTempoChangeAt(*app, 4.0, 90.0);
    REQUIRE(clipOf().lengthBeats == Approx(8.0));
    requireClicksOnBeats(app, track, exportMix(app, "edited"));

    T::toggleTempoRamp(*app, 4.0);
    requireClicksOnBeats(app, track, exportMix(app, "ramped"));

    // Undone twice, the clip is as it was at 60.
    REQUIRE(T::run(*app, commands::undo));
    REQUIRE(T::run(*app, commands::undo));
    REQUIRE(T::history(*app).current() == halfway);
    requireClicksOnBeats(app, track, exportMix(app, "undone"));
}
