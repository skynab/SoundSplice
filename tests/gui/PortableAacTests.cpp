#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <juce_audio_formats/juce_audio_formats.h>

#include "engine/AudioExport.h"
#include "engine/AudioFormats.h"
#include "engine/Mp4Tags.h"
#include "engine/Mp4Writer.h"

#include <cmath>
#include <cstring>
#include <optional>

// M4A by VisualOn's AAC encoder, as Linux exports it (writeM4aPortable):
// built into these tests everywhere, so Windows can play what it writes
// through the system's own decoder.

using namespace soundsplice;
using Catch::Matchers::WithinAbs;

#if SOUNDSPLICE_VOAACENC
namespace
{
    struct JuceFixture
    {
        juce::ScopedJuceInitialiser_GUI juce;
    };

    constexpr double kRate = 44100.0;

    /** Two seconds: a quarter of silence, then 440 Hz on the left and 660 on
        the right at half scale. */
    juce::AudioBuffer<float> tones()
    {
        juce::AudioBuffer<float> audio(2, (int) (2.0 * kRate));
        audio.clear();
        for (int i = (int) (0.25 * kRate); i < audio.getNumSamples(); ++i)
        {
            const double t = (double) i / kRate;
            audio.setSample(0, i, 0.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * t));
            audio.setSample(1, i, 0.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 660.0 * t));
        }
        return audio;
    }

    /** How strongly @p hz is in @p count samples from @p at: Goertzel's. */
    double strength(const float* at, int count, double hz)
    {
        const double c = 2.0 * std::cos(2.0 * juce::MathConstants<double>::pi * hz / kRate);
        double       s1 = 0.0, s2 = 0.0;
        for (int i = 0; i < count; ++i)
        {
            const double s = at[i] + c * s1 - s2;
            s2 = s1;
            s1 = s;
        }
        return std::sqrt(juce::jmax(0.0, s1 * s1 + s2 * s2 - c * s1 * s2)) / count;
    }
}

TEST_CASE("VisualOn's AAC encoder writes an M4A of what it was given", "[gui][m4a]")
{
    JuceFixture               fixture;
    const juce::TemporaryFile temp(".m4a");
    const auto                audio = tones();
    REQUIRE(engine::audioformats::writeM4aPortable(temp.getFile(), audio, kRate, 128));

    juce::MemoryBlock block;
    REQUIRE(temp.getFile().loadFileAsData(block));
    const auto* bytes = static_cast<const std::uint8_t*>(block.getData());
    const std::vector<std::uint8_t> data(bytes, bytes + block.getSize());
    const auto top = engine::mp4tags::detail::boxesIn(data, 0, data.size());
    REQUIRE(top);
    REQUIRE(top->size() == 3);
    const auto& mdat = (*top)[1];
    // About 128 kbps for two seconds and a little.
    CHECK(mdat.end - mdat.body > 20000);
    CHECK(mdat.end - mdat.body < 50000);

    // Tagged as any M4A export is.
    engine::ExportOptions options;
    options.tags.title = "Portable";
    REQUIRE(engine::tags::finishFile(temp.getFile(), false, false, options.tags, true));

    // Not at 96 kHz, which AAC's LC takes but the M4A here doesn't offer; not
    // six channels.
    CHECK_FALSE(engine::audioformats::writeM4aPortable(temp.getFile(), juce::AudioBuffer<float>(6, 4410), kRate, 128));

    // Played from past the encoder's priming, for as long as the audio was.
    const auto findBox = [&data](std::uint64_t from, std::uint64_t to, const char* type) -> std::optional<engine::mp4tags::detail::Found>
    {
        if (const auto found = engine::mp4tags::detail::boxesIn(data, from, to))
            for (const auto& box : *found)
                if (std::memcmp(box.type, type, 4) == 0)
                    return box;
        return std::nullopt;
    };
    const auto moov = findBox(0, data.size(), "moov");
    REQUIRE(moov);
    const auto trak = findBox(moov->body, moov->end, "trak");
    REQUIRE(trak);
    const auto edts = findBox(trak->body, trak->end, "edts");
    REQUIRE(edts);
    const auto elst = findBox(edts->body, edts->end, "elst");
    REQUIRE(elst);
    CHECK(engine::mp4tags::detail::bigEndian(data.data() + elst->body + 8, 4) == (std::uint64_t) audio.getNumSamples());
    CHECK(engine::mp4tags::detail::bigEndian(data.data() + elst->body + 12, 4) == (std::uint64_t) engine::audioformats::kVoAacEncDelay);

   #if JUCE_WINDOWS
    // The system plays it: the tones where they were. Media Foundation takes
    // an edit list's start for a delay rather than for a skip, so the length
    // and the onset are checked on the same frames with no edit list, where
    // the encoder's priming is what's measured.
    juce::AudioFormatManager formats;
    engine::audioformats::registerAll(formats);
    {
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(temp.getFile()));
        if (reader == nullptr)
            SKIP("this Windows has no AAC decoder");
        CHECK(reader->sampleRate == kRate);
        CHECK(reader->numChannels == 2);
        const int frames = (int) reader->lengthInSamples;
        juce::AudioBuffer<float> all(2, frames);
        REQUIRE(reader->read(&all, 0, frames, 0, true, true));
        const int from = (int) kRate, count = 11025;
        CHECK(strength(all.getReadPointer(0, from), count, 440.0) > 0.1);
        CHECK(strength(all.getReadPointer(0, from), count, 660.0) < 0.02);
        CHECK(strength(all.getReadPointer(1, from), count, 660.0) > 0.1);
    }

    // The frames, again, with no edit list.
    const auto mdia = findBox(trak->body, trak->end, "mdia");
    const auto minf = findBox(mdia->body, mdia->end, "minf");
    const auto stbl = findBox(minf->body, minf->end, "stbl");
    const auto stsz = findBox(stbl->body, stbl->end, "stsz");
    REQUIRE(stsz);
    engine::mp4writer::AacStream raw;
    raw.sampleRate = (int) kRate;
    raw.channels   = 2;
    raw.samples    = audio.getNumSamples() + engine::audioformats::kVoAacEncDelay;
    const auto count  = engine::mp4tags::detail::bigEndian(data.data() + stsz->body + 8, 4);
    auto       offset = mdat.body;
    for (std::uint64_t f = 0; f < count; ++f)
    {
        const auto size = engine::mp4tags::detail::bigEndian(data.data() + stsz->body + 12 + 4 * f, 4);
        raw.frames.emplace_back(data.begin() + (std::ptrdiff_t) offset, data.begin() + (std::ptrdiff_t) (offset + size));
        offset += size;
    }
    const juce::TemporaryFile rawFile(".m4a");
    const auto                rawBytes = engine::mp4writer::m4a(raw);
    REQUIRE(rawBytes);
    REQUIRE(rawFile.getFile().replaceWithData(rawBytes->data(), rawBytes->size()));
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(rawFile.getFile()));
    REQUIRE(reader != nullptr);
    const int frames = (int) reader->lengthInSamples;
    CHECK(std::abs(frames - (audio.getNumSamples() + engine::audioformats::kVoAacEncDelay)) < 1100);
    juce::AudioBuffer<float> all(2, frames);
    REQUIRE(reader->read(&all, 0, frames, 0, true, true));
    int onset = -1;
    for (int i = 0; i < frames && onset < 0; ++i)
        if (std::abs(all.getSample(0, i)) > 0.05f)
            onset = i;
    const int expected = (int) (0.25 * kRate) + engine::audioformats::kVoAacEncDelay;
    CAPTURE(onset, onset - expected);
    CHECK(std::abs(onset - expected) < 16);
   #endif
}

#endif
