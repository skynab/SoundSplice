#include <catch2/catch_test_macros.hpp>

#include <juce_audio_formats/juce_audio_formats.h>

#include <engine/StemSeparator.h>

#include "../StandInStemModel.h"

#include <cmath>
#include <vector>

using namespace soundsplice;

namespace
{
    constexpr double kPi = 3.14159265358979323846;

    juce::File writeModel(const juce::TemporaryFile& file, const std::string& bytes)
    {
        REQUIRE(file.getFile().replaceWithData(bytes.data(), bytes.size()));
        return file.getFile();
    }

    /** A second of two different sines at 48 kHz: left and right apart. */
    engine::stemsplit::Channels tones(int frames, double rate)
    {
        engine::stemsplit::Channels audio(2, std::vector<float>((size_t) frames));
        for (int i = 0; i < frames; ++i)
        {
            audio[0][(size_t) i] = (float) (0.5 * std::sin(2.0 * kPi * 220.0 * i / rate));
            audio[1][(size_t) i] = (float) (0.3 * std::sin(2.0 * kPi * 330.0 * i / rate));
        }
        return audio;
    }

    double rms(const std::vector<float>& x)
    {
        double sum = 0.0;
        for (const auto v : x)
            sum += (double) v * v;
        return x.empty() ? 0.0 : std::sqrt(sum / (double) x.size());
    }
}

TEST_CASE("Stem separation says why it can't run", "[gui][stems]")
{
    engine::StemSeparator missing(juce::File::getCurrentWorkingDirectory().getChildFile("no such model.onnx"));
    REQUIRE_FALSE(missing.ok());
    REQUIRE(missing.error().find("No stem separation model") != std::string::npos);
    REQUIRE_FALSE(missing.separate({ { 0.0f, 0.0f } }, 44100.0).ok);

   #if SOUNDSPLICE_ONNXRUNTIME
    // The build put ONNX Runtime beside the tests, as it does beside the app.
    INFO(engine::stemSeparationProblem());
    REQUIRE(engine::stemSeparationProblem().empty());

    const juce::TemporaryFile notAModel(".onnx");
    REQUIRE(notAModel.getFile().replaceWithText("this is not an ONNX model"));
    engine::StemSeparator text(notAModel.getFile());
    REQUIRE_FALSE(text.ok());
    REQUIRE(text.error().find("isn't a model ONNX Runtime can load") != std::string::npos);

    // A model, but one that doesn't give stems.
    const juce::TemporaryFile passThrough(".onnx");
    engine::StemSeparator unseparated(writeModel(passThrough, testing::passThroughModel(4410)));
    REQUIRE_FALSE(unseparated.ok());
    REQUIRE(unseparated.error().find("it should give stems") != std::string::npos);
   #else
    REQUIRE_FALSE(engine::stemSeparationProblem().empty());
   #endif
}

TEST_CASE("ONNX Runtime runs a model over a whole file, stretch by stretch", "[gui][stems]")
{
   #if ! SOUNDSPLICE_ONNXRUNTIME
    SKIP("no ONNX Runtime in this build");
   #endif
    // A tenth of a second at a time, so a second at 48 kHz is fourteen
    // overlapping stretches at 44.1, and back.
    const std::vector<float> shares { 0.1f, 0.2f, 0.3f, 0.4f };
    const juce::TemporaryFile file(".onnx");
    engine::StemSeparator separator(writeModel(file, testing::standInStemModel(4410, shares, "kick, low, rest, voice")));
    INFO(separator.error());
    REQUIRE(separator.ok());

    constexpr int    frames = 48000;
    constexpr double rate   = 48000.0;
    const auto       audio  = tones(frames, rate);

    int    reports = 0;
    double last    = -1.0;
    const auto result = separator.separate(audio, rate, [&](double p)
    {
        ++reports;
        last = p;
        return true;
    });
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(result.names == std::vector<std::string> { "Kick", "Low", "Rest", "Voice" }); // as the model says
    REQUIRE(reports > 10);
    REQUIRE(last == 1.0);

    REQUIRE(result.stems.size() == 4);
    std::vector<std::vector<double>> sum(2, std::vector<double>((size_t) frames, 0.0));
    for (size_t s = 0; s < 4; ++s)
    {
        REQUIRE(result.stems[s].size() == 2);
        for (size_t ch = 0; ch < 2; ++ch)
        {
            const auto& stem = result.stems[s][ch];
            REQUIRE(stem.size() == (size_t) frames);
            // Each its share of the mix, sample for sample, past the
            // resampler's run-in at the ends.
            double worst = 0.0;
            for (size_t i = 200; i < (size_t) frames - 200; ++i)
            {
                worst = std::max(worst, std::abs((double) stem[i] - shares[s] * audio[ch][i]));
                sum[ch][i] += stem[i];
            }
            INFO("stem " << s << " channel " << ch);
            REQUIRE(worst < 2.0e-3);
        }
    }
    double worst = 0.0;
    for (size_t ch = 0; ch < 2; ++ch)
        for (size_t i = 200; i < (size_t) frames - 200; ++i)
            worst = std::max(worst, std::abs(sum[ch][i] - audio[ch][i]));
    REQUIRE(worst < 2.0e-3); // they add up to it

    // Mono in, mono out.
    const auto mono = separator.separate({ audio[0] }, rate);
    REQUIRE(mono.ok);
    REQUIRE(mono.stems.size() == 4);
    REQUIRE(mono.stems[3].size() == 1);
    REQUIRE(std::abs(rms(mono.stems[3][0]) - 0.4 * rms(audio[0])) < 1.0e-3);

    // Stopped part way.
    const auto stopped = separator.separate(audio, rate, [](double p) { return p < 0.3; });
    REQUIRE_FALSE(stopped.ok);
    REQUIRE(stopped.error == "Stopped");

    // Asked to stop from elsewhere (a job's Cancel).
    const auto cancelled = separator.separate(audio, rate, {}, [] { return true; });
    REQUIRE_FALSE(cancelled.ok);
    REQUIRE(cancelled.error == "Stopped");
}

TEST_CASE("ONNX Runtime separates a long file a block at a time", "[gui][stems]")
{
   #if ! SOUNDSPLICE_ONNXRUNTIME
    SKIP("no ONNX Runtime in this build");
   #endif
    // Six seconds at 48 kHz in stretches of a tenth: blocks of sixteen
    // stretches are about 1.2 s each, so the stems come in several, each
    // the model's share of its stretch of the file.
    const std::vector<float> shares { 0.1f, 0.2f, 0.3f, 0.4f };
    const juce::TemporaryFile file(".onnx");
    engine::StemSeparator separator(writeModel(file, testing::standInStemModel(4410, shares)));
    REQUIRE(separator.ok());

    constexpr int    frames = 6 * 48000;
    constexpr double rate   = 48000.0;
    const auto       audio  = tones(frames, rate);

    int                      reads = 0, longestRead = 0;
    const engine::stemsplit::Source source = [&](std::int64_t first, int count, engine::stemsplit::Channels& out)
    {
        ++reads;
        longestRead = std::max(longestRead, count);
        out.assign(2, std::vector<float>((size_t) count, 0.0f));
        for (size_t ch = 0; ch < 2; ++ch)
            for (int i = 0; i < count; ++i)
                if (first + i >= 0 && first + i < frames)
                    out[ch][(size_t) i] = audio[ch][(size_t) (first + i)];
        return true;
    };
    std::vector<engine::stemsplit::Channels> stems;
    std::vector<std::string>                 names;
    int                                      blocks = 0;
    const engine::StemSeparator::StemSink sink = [&](const std::vector<std::string>& n, const std::vector<engine::stemsplit::Channels>& block)
    {
        ++blocks;
        names = n;
        if (stems.empty())
            stems.assign(block.size(), engine::stemsplit::Channels(2));
        for (size_t s = 0; s < block.size(); ++s)
            for (size_t ch = 0; ch < 2; ++ch)
                stems[s][ch].insert(stems[s][ch].end(), block[s][ch].begin(), block[s][ch].end());
        return true;
    };
    const auto result = separator.separate(source, frames, 2, rate, sink);
    INFO(result.error);
    REQUIRE(result.ok);
    CHECK(result.stems.empty()); // they went to the sink
    CHECK(result.names == std::vector<std::string> { "Drums", "Bass", "Other", "Vocals" });
    CHECK(names == result.names);
    CHECK(blocks >= 4);
    CHECK(longestRead < frames / 2); // never the whole file at once

    REQUIRE(stems.size() == 4);
    for (size_t s = 0; s < 4; ++s)
        for (size_t ch = 0; ch < 2; ++ch)
        {
            REQUIRE(stems[s][ch].size() == (size_t) frames);
            double worst = 0.0;
            for (size_t i = 200; i < (size_t) frames - 200; ++i)
                worst = std::max(worst, std::abs((double) stems[s][ch][i] - shares[s] * audio[ch][i]));
            INFO("stem " << s << " channel " << ch);
            CHECK(worst < 2.0e-3);
        }

    // A sink that says stop stops it.
    const auto stopped = separator.separate(source, frames, 2, rate, [](const auto&, const auto&) { return false; });
    CHECK_FALSE(stopped.ok);
    CHECK(stopped.error == "Stopped");
}

/** Run with SOUNDSPLICE_STEM_MODEL set to an HTDemucs .onnx model
    (htdemucs_fp16weights.onnx, from engine::kStemModelsUrl), and optionally
    SOUNDSPLICE_STEM_SAMPLE to a piece of music and SOUNDSPLICE_STEM_THREADS
    to a thread count to time: the real thing. Skipped without them - a
    model is 166 MB. */
TEST_CASE("A real HTDemucs model separates music", "[gui][stems][.model]")
{
    const juce::File model(juce::SystemStats::getEnvironmentVariable("SOUNDSPLICE_STEM_MODEL", {}));
    if (! model.existsAsFile())
        SKIP("set SOUNDSPLICE_STEM_MODEL");

    double                      rate = 44100.0;
    engine::stemsplit::Channels audio;
    const juce::File sample(juce::SystemStats::getEnvironmentVariable("SOUNDSPLICE_STEM_SAMPLE", {}));
    if (sample.existsAsFile())
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(sample));
        REQUIRE(reader != nullptr);
        const int frames = (int) std::min<juce::int64>(reader->lengthInSamples, (juce::int64) (30.0 * reader->sampleRate));
        juce::AudioBuffer<float> buffer((int) reader->numChannels, frames);
        reader->read(&buffer, 0, frames, 0, true, true);
        rate = reader->sampleRate;
        for (int ch = 0; ch < juce::jmin(2, buffer.getNumChannels()); ++ch)
            audio.emplace_back(buffer.getReadPointer(ch), buffer.getReadPointer(ch) + frames);
    }
    else
    {
        // Ten seconds of a low bass line, nothing else: the bass stem's.
        const int frames = (int) (10.0 * rate);
        audio.assign(2, std::vector<float>((size_t) frames));
        for (int i = 0; i < frames; ++i)
        {
            const double t    = i / rate;
            const double note = std::fmod(t, 2.0) < 1.0 ? 55.0 : 73.4;
            const auto   v    = (float) (0.4 * std::sin(2.0 * kPi * note * t));
            audio[0][(size_t) i] = audio[1][(size_t) i] = v;
        }
    }

    const int threads = juce::SystemStats::getEnvironmentVariable("SOUNDSPLICE_STEM_THREADS", "0").getIntValue();
    engine::StemSeparator separator(model, threads);
    INFO(separator.error());
    REQUIRE(separator.ok());
    const auto started = juce::Time::getMillisecondCounterHiRes();
    const auto result  = separator.separate(audio, rate);
    INFO(result.error);
    REQUIRE(result.ok);
    WARN("Separated " << audio[0].size() / rate << " s in " << (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0
                      << " s on " << (threads > 0 ? juce::String(threads) : juce::String("ONNX Runtime's choice of")) << " threads");

    // Cancel stops it in the middle of a stretch, not after: each takes
    // seconds on a CPU.
    const auto asked   = juce::Time::getMillisecondCounterHiRes() + 500.0;
    const auto stopped = separator.separate(audio, rate, {}, [asked] { return juce::Time::getMillisecondCounterHiRes() >= asked; });
    const auto late    = juce::Time::getMillisecondCounterHiRes() - asked;
    WARN("Stopped " << late << " ms after being asked");
    REQUIRE(stopped.error == "Stopped");
    REQUIRE(late < 500.0);

    REQUIRE(result.names == std::vector<std::string> { "Drums", "Bass", "Other", "Vocals" });
    REQUIRE(result.stems.size() == 4);
    for (const auto& stem : result.stems)
    {
        REQUIRE(stem.size() == audio.size());
        REQUIRE(stem[0].size() == audio[0].size());
    }

    // The stems add up to about the mix (the network isn't held to it).
    std::vector<float> residual(audio[0].size());
    for (size_t i = 0; i < residual.size(); ++i)
    {
        double sum = 0.0;
        for (const auto& stem : result.stems)
            sum += stem[0][i];
        residual[i] = (float) (sum - audio[0][i]);
    }
    WARN("Residual " << rms(residual) / rms(audio[0]) << " of the mix");
    REQUIRE(rms(residual) < 0.3 * rms(audio[0]));

    if (! sample.existsAsFile())
    {
        const double bass = rms(result.stems[1][0]);
        for (size_t s : { 0, 2, 3 })
            REQUIRE(bass > 2.0 * rms(result.stems[s][0]));
    }
}
