#include <catch2/catch_test_macros.hpp>

#include <engine/StemSplit.h>

#include <cmath>
#include <vector>

using namespace soundsplice::engine::stemsplit;

namespace
{
    constexpr double kPi = 3.14159265358979323846;

    /** A network that gives stem s shares[s] of what it hears. */
    Runner sharing(std::vector<float> shares)
    {
        return [shares](const std::vector<float>& input, std::vector<float>& output, std::string&)
        {
            output.clear();
            for (const auto share : shares)
                for (const auto v : input)
                    output.push_back(share * v);
            return true;
        };
    }

    std::vector<float> ramp(int frames, float from, float step)
    {
        std::vector<float> x((size_t) frames);
        for (int i = 0; i < frames; ++i)
            x[(size_t) i] = from + step * (float) i;
        return x;
    }
}

TEST_CASE("Stretches overlap by a quarter and fade by a triangle, as Demucs's do", "[engine][stems]")
{
    REQUIRE(segmentStarts(10, 4) == std::vector<std::int64_t> { 0, 3, 6, 9 });
    REQUIRE(segmentStarts(3, 4) == std::vector<std::int64_t> { 0 });
    REQUIRE(segmentStarts(4, 4) == std::vector<std::int64_t> { 0, 3 }); // range(0, length, stride), as Demucs has it
    REQUIRE(segmentStarts(0, 4).empty());

    // torch.cat([arange(1, 3), arange(2, 0, -1)]) / 2, and the odd case.
    REQUIRE(segmentWeights(4) == std::vector<float> { 0.5f, 1.0f, 1.0f, 0.5f });
    const auto five = segmentWeights(5);
    REQUIRE(five.size() == 5);
    REQUIRE(std::abs(five[0] - 1.0f / 3.0f) < 1e-6f);
    REQUIRE(five[2] == 1.0f);
    REQUIRE(std::abs(five[4] - 1.0f / 3.0f) < 1e-6f);
}

TEST_CASE("Each stretch is heard with the audio around it", "[engine][stems]")
{
    // 2500 frames in stretches of 1000 from 0, 750, 1500 and 2250: the last
    // has 250 frames of its own, in the middle of the 1000 it hears.
    const auto left  = ramp(2500, 0.0f, 1.0f);
    const auto right = ramp(2500, 0.0f, -1.0f);
    std::vector<std::vector<float>> heard;
    const Runner recording = [&heard](const std::vector<float>& input, std::vector<float>& output, std::string&)
    {
        heard.push_back(input);
        output = input; // one stem: the mix
        return true;
    };

    const auto result = separateStereo(left, right, 1000, recording);
    REQUIRE(result.ok);
    REQUIRE(heard.size() == 4);
    REQUIRE(heard[1][0] == 750.0f);
    REQUIRE(heard[1][1000] == -750.0f); // the right channel follows the left
    REQUIRE(heard[3][0] == 1875.0f);    // 2250 less half of the 750 it's short
    REQUIRE(heard[3][624] == 2499.0f);
    REQUIRE(heard[3][625] == 0.0f);     // silence past the end

    // And with one stem that's the mix, the mix comes back, joins and all.
    REQUIRE(result.stems.size() == 1);
    for (size_t i = 0; i < left.size(); ++i)
    {
        REQUIRE(std::abs(result.stems[0][0][i] - left[i]) < 1e-3f);
        REQUIRE(std::abs(result.stems[0][1][i] - right[i]) < 1e-3f);
    }
}

TEST_CASE("Overlapping stretches are blended by their weights", "[engine][stems]")
{
    // A network that says which stretch it is, whatever it hears.
    int        stretch  = 0;
    const Runner counting = [&stretch](const std::vector<float>& input, std::vector<float>& output, std::string&)
    {
        output.assign(input.size(), (float) stretch++);
        return true;
    };
    const std::vector<float> silence(2500, 0.0f);
    const auto result = separateStereo(silence, silence, 1000, counting);
    REQUIRE(result.ok);
    const auto& out = result.stems[0][0];
    REQUIRE(out[0] == 0.0f);   // only the first heard these
    REQUIRE(out[749] == 0.0f);
    REQUIRE(out[750] > 0.0f);  // then the second fades in
    REQUIRE(out[750] < 0.01f); // from almost nothing,
    REQUIRE(out[999] > 0.99f); // to almost all of it as the first ends
    REQUIRE(out[1200] == 1.0f);
    for (size_t i = 751; i < 1000; ++i)
        REQUIRE(out[i] >= out[i - 1]);
}

TEST_CASE("Stems are scaled back and add up to the audio, at any rate", "[engine][stems]")
{
    // 48 kHz, so to 44.1 and back; with a DC offset, which comes back shared.
    constexpr double rate   = 48000.0;
    constexpr int    frames = 30000;
    Channels audio(2, std::vector<float>((size_t) frames));
    for (int i = 0; i < frames; ++i)
    {
        audio[0][(size_t) i] = (float) (0.25 + 0.5 * std::sin(2.0 * kPi * 200.0 * i / rate));
        audio[1][(size_t) i] = (float) (0.25 - 0.3 * std::sin(2.0 * kPi * 300.0 * i / rate));
    }

    // What the network hears is scaled to zero mean and unit deviation over
    // the whole file: measured on the first stretch, which is all audio, at
    // the model's own rate, so nothing is resampled.
    double heardMean = 0.0, heardSquares = 0.0;
    bool   first     = true;
    const Runner measuring = [&](const std::vector<float>& input, std::vector<float>& output, std::string& error)
    {
        if (first)
        {
            first = false;
            const size_t half = input.size() / 2;
            for (size_t i = 0; i < half; ++i)
            {
                const double m = 0.5 * (input[i] + input[half + i]);
                heardMean += m;
                heardSquares += m * m;
            }
            heardMean /= (double) half;
            heardSquares /= (double) half;
        }
        return sharing({ 0.5f, 0.5f })(input, output, error);
    };
    REQUIRE(separate(audio, kModelRate, 20000, measuring).ok);

    const auto result = separate(audio, rate, 4410, sharing({ 0.1f, 0.2f, 0.3f, 0.4f }));
    REQUIRE(result.ok);
    REQUIRE(result.stems.size() == 4);
    for (size_t ch = 0; ch < 2; ++ch)
        for (size_t i = 200; i < (size_t) frames - 200; ++i)
        {
            double sum = 0.0;
            for (const auto& stem : result.stems)
            {
                REQUIRE(stem[ch].size() == (size_t) frames);
                sum += stem[ch][i];
            }
            REQUIRE(std::abs(sum - audio[ch][i]) < 2e-3);
        }
    // The offset is shared: the stems' own parts are their shares of the rest.
    REQUIRE(std::abs(result.stems[3][0][5000] - (0.25 / 4 + 0.4 * (audio[0][5000] - 0.25))) < 2e-3);

    REQUIRE(std::abs(heardMean) < 0.01);
    REQUIRE(std::abs(std::sqrt(heardSquares - heardMean * heardMean) - 1.0) < 0.01);
}

TEST_CASE("Mono stays mono, and failures say why", "[engine][stems]")
{
    const Channels mono { ramp(3000, -0.5f, 1.0f / 3000.0f) };
    const auto result = separate(mono, 44100.0, 1000, sharing({ 0.5f, 0.5f }));
    REQUIRE(result.ok);
    REQUIRE(result.stems.size() == 2);
    REQUIRE(result.stems[0].size() == 1);
    REQUIRE(std::abs(result.stems[0][0][1500] - 0.5f * mono[0][1500]) < 1e-4f);

    REQUIRE(separate({}, 44100.0, 1000, sharing({ 1.0f })).error == "Nothing to separate");

    const Runner failing = [](const std::vector<float>&, std::vector<float>&, std::string& error)
    {
        error = "out of memory";
        return false;
    };
    REQUIRE(separate(mono, 44100.0, 1000, failing).error == "out of memory");

    const Runner wrongSize = [](const std::vector<float>&, std::vector<float>& output, std::string&)
    {
        output.assign(7, 0.0f);
        return true;
    };
    REQUIRE(separate(mono, 44100.0, 1000, wrongSize).error.find("not stems") != std::string::npos);

    const auto stopped = separate(mono, 44100.0, 1000, sharing({ 1.0f }), [](double p) { return p < 0.5; });
    REQUIRE_FALSE(stopped.ok);
    REQUIRE(stopped.error == "Stopped");
}

TEST_CASE("Vocals and instrumental: every stem but the vocals in one", "[engine][stems]")
{
    std::vector<Channels>    stems { { { 1.0f, 2.0f } }, { { 10.0f, 20.0f } }, { { 100.0f, 200.0f } }, { { 0.5f, 0.25f } } };
    std::vector<std::string> names = stemNames(4);
    REQUIRE(vocalsAndInstrumental(stems, names));
    REQUIRE(names == std::vector<std::string> { "Vocals", "Instrumental" });
    REQUIRE(stems.size() == 2);
    REQUIRE(stems[0][0] == std::vector<float> { 0.5f, 0.25f });
    REQUIRE(stems[1][0] == std::vector<float> { 111.0f, 222.0f });

    // A model without a vocals stem is left as it is.
    std::vector<Channels>    three(3, Channels { { 1.0f } });
    std::vector<std::string> numbered = stemNames(3);
    REQUIRE_FALSE(vocalsAndInstrumental(three, numbered));
    REQUIRE(three.size() == 3);
    REQUIRE(numbered.size() == 3);
}

TEST_CASE("Stems are named as the model says, or as HTDemucs's are", "[engine][stems]")
{
    REQUIRE(stemNames(4) == std::vector<std::string> { "Drums", "Bass", "Other", "Vocals" });
    REQUIRE(stemNames(6) == std::vector<std::string> { "Drums", "Bass", "Other", "Vocals", "Guitar", "Piano" });
    REQUIRE(stemNames(2, R"(["vocals", "accompaniment"])") == std::vector<std::string> { "Vocals", "Accompaniment" });
    REQUIRE(stemNames(4, "vocals,other") == std::vector<std::string> { "Drums", "Bass", "Other", "Vocals" }); // too few
    REQUIRE(stemNames(3) == std::vector<std::string> { "Stem 1", "Stem 2", "Stem 3" });
}

namespace
{
    /** A network whose answer depends on where in the stretch a sample is
        and on the whole stretch, as a real one's does, so how the stretches
        are put back together shows: stem 0 the input times a slope across
        the stretch, stem 1 the input plus the stretch's mean. */
    Runner uneven()
    {
        return [](const std::vector<float>& input, std::vector<float>& output, std::string&)
        {
            const size_t half = input.size() / 2;
            double       mean = 0.0;
            for (const auto v : input)
                mean += v;
            mean /= (double) input.size();
            output.assign(input.size() * 2, 0.0f);
            for (size_t i = 0; i < input.size(); ++i)
            {
                const auto along = (float) (i % half) / (float) half;
                output[i]                = input[i] * (0.25f + along);
                output[input.size() + i] = input[i] + (float) mean;
            }
            return true;
        };
    }

    Channels song(int channels, int frames, double rate)
    {
        Channels audio((size_t) channels, std::vector<float>((size_t) frames));
        for (int i = 0; i < frames; ++i)
            for (int ch = 0; ch < channels; ++ch)
                audio[(size_t) ch][(size_t) i] = (float) (0.1 + 0.4 * std::sin(2.0 * kPi * (220.0 + 110.0 * ch) * i / rate)
                                                          + 0.2 * std::sin(2.0 * kPi * 3.0 * i / rate));
        return audio;
    }

    /** @p audio separated by separateStream, @p blockStretches at a time,
        the blocks it gave, and how long each was. */
    std::vector<Channels> streamed(const Channels& audio, double rate, int segment, int blockStretches,
                                   std::vector<int>* blocks = nullptr)
    {
        std::vector<Channels> stems;
        const Source source = [&audio](std::int64_t first, int count, Channels& out)
        {
            out.assign(audio.size(), std::vector<float>((size_t) count, 0.0f));
            for (size_t ch = 0; ch < audio.size(); ++ch)
                for (int i = 0; i < count; ++i)
                    if (first + i >= 0 && first + i < (std::int64_t) audio[ch].size())
                        out[ch][(size_t) i] = audio[ch][(size_t) (first + i)];
            return true;
        };
        const Sink sink = [&](const std::vector<Channels>& block)
        {
            if (stems.empty())
                stems.assign(block.size(), Channels(block[0].size()));
            for (size_t s = 0; s < block.size(); ++s)
                for (size_t ch = 0; ch < block[s].size(); ++ch)
                    stems[s][ch].insert(stems[s][ch].end(), block[s][ch].begin(), block[s][ch].end());
            if (blocks != nullptr)
                blocks->push_back((int) block[0][0].size());
            return true;
        };
        const auto result = separateStream(source, (std::int64_t) audio[0].size(), (int) audio.size(), rate, segment,
                                           uneven(), sink, {}, blockStretches);
        REQUIRE(result.ok);
        REQUIRE(result.stems == 2);
        return stems;
    }
}

TEST_CASE("Separating a block at a time gives what separating it whole does", "[engine][stems]")
{
    // Short segments and blocks of as little as one stretch, so there are
    // many joins; at the model's rate, and at 48 kHz, which is resampled
    // both ways a block at a time; stereo and mono.
    for (const double rate : { kModelRate, 48000.0 })
        for (const int channels : { 2, 1 })
        {
            INFO(rate << " Hz, " << channels << " channels");
            const auto audio = song(channels, 23456, rate);
            const auto whole = streamed(audio, rate, 1000, 1 << 20);
            for (const int perBlock : { 1, 2, 5 })
            {
                INFO(perBlock << " stretches a block");
                std::vector<int> blocks;
                const auto       pieces = streamed(audio, rate, 1000, perBlock, &blocks);
                REQUIRE(blocks.size() > 3);

                REQUIRE(pieces.size() == whole.size());
                float worst = 0.0f;
                for (size_t s = 0; s < whole.size(); ++s)
                {
                    REQUIRE(pieces[s].size() == (size_t) channels);
                    for (size_t ch = 0; ch < whole[s].size(); ++ch)
                    {
                        REQUIRE(pieces[s][ch].size() == audio[0].size());
                        for (size_t i = 0; i < whole[s][ch].size(); ++i)
                            worst = std::max(worst, std::abs(pieces[s][ch][i] - whole[s][ch][i]));
                    }
                }
                CHECK(worst < 1.0e-6f);

                // No block is much longer than it was asked to be.
                const double most = perBlock * 750.0 * rate / kModelRate + 2.0;
                for (const int length : blocks)
                    CHECK(length <= most);
            }
        }

    // The in-memory separate is the same thing.
    const auto audio  = song(2, 23456, 48000.0);
    const auto memory = separate(audio, 48000.0, 1000, uneven());
    REQUIRE(memory.ok);
    const auto pieces = streamed(audio, 48000.0, 1000, 1);
    for (size_t s = 0; s < 2; ++s)
        for (size_t i = 0; i < audio[0].size(); i += 97)
            REQUIRE(std::abs(memory.stems[s][0][i] - pieces[s][0][i]) < 1.0e-6f);
}

TEST_CASE("A sink that says stop stops the separation", "[engine][stems]")
{
    const auto   audio  = song(2, 20000, kModelRate);
    int          given  = 0;
    const Source source = [&audio](std::int64_t first, int count, Channels& out)
    {
        out.assign(2, std::vector<float>((size_t) count, 0.0f));
        for (size_t ch = 0; ch < 2; ++ch)
            for (int i = 0; i < count; ++i)
                if (first + i >= 0 && first + i < (std::int64_t) audio[ch].size())
                    out[ch][(size_t) i] = audio[ch][(size_t) (first + i)];
        return true;
    };
    const auto result = separateStream(source, 20000, 2, kModelRate, 1000, uneven(),
                                       [&given](const std::vector<Channels>&) { return ++given < 2; }, {}, 1);
    CHECK_FALSE(result.ok);
    CHECK(result.error == "Stopped");
    CHECK(given == 2);

    const Source failing = [](std::int64_t, int, Channels&) { return false; };
    CHECK(separateStream(failing, 20000, 2, kModelRate, 1000, uneven(), [](const std::vector<Channels>&) { return true; })
              .error == "Could not read the audio to separate");
}
