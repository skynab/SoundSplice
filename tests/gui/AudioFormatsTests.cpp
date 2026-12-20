#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <juce_audio_formats/juce_audio_formats.h>

#include <engine/AudioFormats.h>
#include <engine/SpeakerLayout.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <ogg/ogg.h>
#include <opus.h>
#include <wavpack.h>

using namespace soundsplice::engine;
using Catch::Matchers::WithinAbs;

namespace
{
    struct TempFolder
    {
        juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                              .getChildFile("SoundSpliceAudioFormatsTests")
                              .getNonexistentChildFile("run", "", false);

        TempFolder() { root.createDirectory(); }
        ~TempFolder() { root.deleteRecursively(); }
    };

    std::unique_ptr<juce::AudioFormatReader> open(const juce::File& file)
    {
        juce::AudioFormatManager formats;
        audioformats::registerAll(formats);
        return std::unique_ptr<juce::AudioFormatReader>(formats.createReaderFor(file));
    }

    juce::AudioBuffer<float> readAll(juce::AudioFormatReader& reader)
    {
        juce::AudioBuffer<float> buffer((int) reader.numChannels, (int) reader.lengthInSamples);
        REQUIRE(reader.read(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), 0, buffer.getNumSamples()));
        return buffer;
    }

    /** Reads [from, from + count) on its own, as a player paging through the file does. */
    juce::AudioBuffer<float> readRange(juce::AudioFormatReader& reader, juce::int64 from, int count)
    {
        juce::AudioBuffer<float> buffer((int) reader.numChannels, count);
        REQUIRE(reader.read(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), from, count));
        return buffer;
    }

    //==========================================================================
    /** A WavPack file of @p frames stereo frames: left ramps up, right down.
        16-bit integers, or 32-bit float. */
    juce::File writeWavPack(const juce::File& file, int frames, bool asFloat)
    {
        juce::MemoryOutputStream bytes;
        auto blockOut = [](void* id, void* data, int32_t count)
        {
            return static_cast<juce::MemoryOutputStream*>(id)->write(data, (size_t) count) ? 1 : 0;
        };

        auto* context = WavpackOpenFileOutput(blockOut, &bytes, nullptr);
        REQUIRE(context != nullptr);

        WavpackConfig config {};
        config.num_channels     = 2;
        config.channel_mask     = 3;
        config.sample_rate      = 44100;
        config.bytes_per_sample = asFloat ? 4 : 2;
        config.bits_per_sample  = asFloat ? 32 : 16;
        config.float_norm_exp   = asFloat ? 127 : 0;
        REQUIRE(WavpackSetConfiguration64(context, &config, frames, nullptr));
        REQUIRE(WavpackPackInit(context));

        std::vector<int32_t> interleaved((size_t) frames * 2);
        for (int i = 0; i < frames; ++i)
        {
            if (asFloat)
            {
                const float left = (float) i / (float) frames, right = -left;
                std::memcpy(&interleaved[(size_t) i * 2], &left, 4);
                std::memcpy(&interleaved[(size_t) i * 2 + 1], &right, 4);
            }
            else
            {
                interleaved[(size_t) i * 2]     = i % 32768;
                interleaved[(size_t) i * 2 + 1] = -(i % 32768);
            }
        }

        REQUIRE(WavpackPackSamples(context, interleaved.data(), (uint32_t) frames));
        REQUIRE(WavpackFlushSamples(context));
        WavpackCloseFile(context);

        REQUIRE(file.replaceWithData(bytes.getData(), bytes.getDataSize()));
        return file;
    }
}

TEST_CASE("WavPack files import sample for sample", "[gui][audioformats]")
{
    TempFolder temp;
    constexpr int frames = 50000;

    for (bool asFloat : { false, true })
    {
        INFO((asFloat ? "float" : "16-bit"));
        const auto file   = writeWavPack(temp.root.getChildFile(asFloat ? "float.wv" : "int.wv"), frames, asFloat);
        auto       reader = open(file);
        REQUIRE(reader != nullptr);
        REQUIRE(reader->getFormatName() == "WavPack file");
        REQUIRE(reader->sampleRate == 44100.0);
        REQUIRE(reader->numChannels == 2);
        REQUIRE(reader->lengthInSamples == frames);

        const auto all = readAll(*reader);
        for (int i = 0; i < frames; i += 97)
        {
            const float left = asFloat ? (float) i / (float) frames : (float) (i % 32768) / 32768.0f;
            REQUIRE(all.getSample(0, i) == left);
            REQUIRE(all.getSample(1, i) == -left);
        }

        // Out of order, as a seek.
        const auto middle = readRange(*reader, 31000, 500);
        for (int i = 0; i < 500; ++i)
            REQUIRE(middle.getSample(0, i) == all.getSample(0, 31000 + i));
        const auto start = readRange(*reader, 0, 100);
        REQUIRE(start.getSample(1, 99) == all.getSample(1, 99));
    }
}

namespace
{
    /** An Ogg Opus file of a 1 kHz sine at half scale, encoded 20 ms at a time. */
    juce::File writeOpus(const juce::File& file, int channels, int frames)
    {
        int  error   = 0;
        auto encoder = opus_encoder_create(48000, channels, OPUS_APPLICATION_AUDIO, &error);
        REQUIRE(encoder != nullptr);
        opus_encoder_ctl(encoder, OPUS_SET_BITRATE(128000));
        opus_int32 preSkip = 0;
        opus_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD(&preSkip));

        juce::MemoryOutputStream bytes;
        ogg_stream_state         stream;
        ogg_stream_init(&stream, 1234);

        const auto writePages = [&](bool flush)
        {
            ogg_page page;
            while ((flush ? ogg_stream_flush(&stream, &page) : ogg_stream_pageout(&stream, &page)) != 0)
            {
                bytes.write(page.header, (size_t) page.header_len);
                bytes.write(page.body, (size_t) page.body_len);
            }
        };

        const auto submit = [&](std::vector<unsigned char>& data, ogg_int64_t granule, bool bos, bool eos,
                                ogg_int64_t number)
        {
            ogg_packet packet {};
            packet.packet     = data.data();
            packet.bytes      = (long) data.size();
            packet.b_o_s      = bos ? 1 : 0;
            packet.e_o_s      = eos ? 1 : 0;
            packet.granulepos = granule;
            packet.packetno   = number;
            ogg_stream_packetin(&stream, &packet);
        };

        std::vector<unsigned char> head { 'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, (unsigned char) channels,
                                          (unsigned char) (preSkip & 0xff), (unsigned char) (preSkip >> 8),
                                          0x80, 0xbb, 0, 0, 0, 0, 0 };
        submit(head, 0, true, false, 0);
        writePages(true);

        std::vector<unsigned char> tags { 'O', 'p', 'u', 's', 'T', 'a', 'g', 's', 4, 0, 0, 0, 't', 'e', 's', 't', 0, 0, 0, 0 };
        submit(tags, 0, false, false, 1);
        writePages(true);

        constexpr int              packetFrames = 960;
        std::vector<float>         pcm((size_t) (packetFrames * channels));
        std::vector<unsigned char> encoded(4000);
        ogg_int64_t                number = 2;

        // Encoded past the end, to flush the encoder's lookahead out.
        for (int at = 0; at < frames + preSkip; at += packetFrames, ++number)
        {
            for (int n = 0; n < packetFrames; ++n)
                for (int ch = 0; ch < channels; ++ch)
                    pcm[(size_t) (n * channels + ch)] =
                        at + n < frames ? 0.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * (at + n) / 48000.0)
                                        : 0.0f;

            const int size = opus_encode_float(encoder, pcm.data(), packetFrames, encoded.data(), (opus_int32) encoded.size());
            REQUIRE(size > 0);
            std::vector<unsigned char> packet(encoded.begin(), encoded.begin() + size);

            const bool last = at + packetFrames >= frames + preSkip;
            // A granule position counts the decoded samples, pre-skip included.
            submit(packet, last ? preSkip + frames : at + packetFrames, false, last, number);
            writePages(false);
        }
        writePages(true);

        ogg_stream_clear(&stream);
        opus_encoder_destroy(encoder);

        REQUIRE(file.replaceWithData(bytes.getData(), bytes.getDataSize()));
        return file;
    }

    double rms(const juce::AudioBuffer<float>& buffer, int channel, int from, int to)
    {
        double sum = 0.0;
        for (int i = from; i < to; ++i)
            sum += (double) buffer.getSample(channel, i) * buffer.getSample(channel, i);
        return std::sqrt(sum / (to - from));
    }
}

TEST_CASE("Opus files import at 48 kHz, their full length, sounding as encoded", "[gui][audioformats]")
{
    TempFolder    temp;
    constexpr int frames = 48000;

    for (int channels : { 1, 2 })
    {
        INFO(channels << " channels");
        const auto file   = writeOpus(temp.root.getChildFile("tone" + juce::String(channels) + ".opus"), channels, frames);
        auto       reader = open(file);
        REQUIRE(reader != nullptr);
        REQUIRE(reader->getFormatName() == "Opus file");
        REQUIRE(reader->sampleRate == 48000.0);
        REQUIRE((int) reader->numChannels == channels);
        REQUIRE(reader->lengthInSamples == frames);

        const auto all = readAll(*reader);
        for (int ch = 0; ch < channels; ++ch)
            REQUIRE_THAT(rms(all, ch, 2000, frames - 2000), WithinAbs(0.5 / std::sqrt(2.0), 0.02));

        // Pre-skip is removed: the tone starts at the start, in phase.
        REQUIRE_THAT(all.getSample(0, 12 + 1000), WithinAbs(0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * 1012.0 / 48.0), 0.05));

        // A read in the middle, after a seek, gives what reading straight
        // through did: the reader lets the decoder settle before it.
        const auto middle = readRange(*reader, 30000, 700);
        double     worst  = 0.0;
        for (int i = 0; i < 700; ++i)
            worst = std::max(worst, (double) std::abs(middle.getSample(0, i) - all.getSample(0, 30000 + i)));
        INFO("worst difference " << worst);
        REQUIRE(worst < 1.0e-4);

        // Both start with the same seek, so these can match exactly.
        const auto run = readRange(*reader, 1000, 50 * 37);
        for (juce::int64 at = 1000; at < 1000 + 50 * 37; at += 37)
        {
            const auto piece = readRange(*reader, at, 37);
            for (int i = 0; i < 37; ++i)
                REQUIRE(piece.getSample(0, i) == run.getSample(0, (int) (at - 1000) + i));
        }
    }
}

TEST_CASE("Wave64, RF64 and CAF files import through their readers", "[gui][audioformats]")
{
    TempFolder temp;

    // A W64 file: 2 channels, 24-bit, three frames.
    juce::MemoryOutputStream w64;
    const auto guid = [&w64](const char* fourcc)
    {
        static constexpr unsigned char tail[] { 0xf3, 0xac, 0xd3, 0x11, 0x8c, 0xd1, 0x00, 0xc0, 0x4f, 0x8e, 0xdb, 0x8a };
        w64.write(fourcc, 4);
        w64.write(tail, sizeof tail);
    };
    static constexpr unsigned char riff[] { 0x72, 0x69, 0x66, 0x66, 0x2e, 0x91, 0xcf, 0x11,
                                            0xa5, 0xd6, 0x28, 0xdb, 0x04, 0xc1, 0x00, 0x00 };
    w64.write(riff, sizeof riff);
    w64.writeInt64(0);
    guid("wave");
    guid("fmt ");
    w64.writeInt64(24 + 16);
    w64.writeShort(1);
    w64.writeShort(2);
    w64.writeInt(22050);
    w64.writeInt(22050 * 6);
    w64.writeShort(6);
    w64.writeShort(24);
    guid("data");
    w64.writeInt64(24 + 18);
    for (int frame = 0; frame < 3; ++frame)
    {
        const int left = frame * 0x100000, right = -left;
        for (int value : { left, right })
        {
            w64.writeByte((char) (value & 0xff));
            w64.writeByte((char) ((value >> 8) & 0xff));
            w64.writeByte((char) ((value >> 16) & 0xff));
        }
    }
    w64.writeRepeatedByte(0, 6); // padding to 8

    const auto file = temp.root.getChildFile("take.w64");
    REQUIRE(file.replaceWithData(w64.getData(), w64.getDataSize()));

    auto reader = open(file);
    REQUIRE(reader != nullptr);
    REQUIRE(reader->sampleRate == 22050.0);
    REQUIRE(reader->numChannels == 2);
    REQUIRE(reader->lengthInSamples == 3);

    // Starting before the file and running past it: silence either side.
    juce::AudioBuffer<float> buffer(2, 6);
    REQUIRE(reader->read(buffer.getArrayOfWritePointers(), 2, -1, 6));
    REQUIRE(buffer.getSample(0, 0) == 0.0f);
    REQUIRE_THAT(buffer.getSample(0, 2), WithinAbs(0.125, 1e-6));
    REQUIRE_THAT(buffer.getSample(1, 3), WithinAbs(-0.25, 1e-6));
    REQUIRE(buffer.getSample(0, 4) == 0.0f);

    // The same bytes named .rf64 aren't RF64, and nothing else claims them.
    const auto misnamed = temp.root.getChildFile("take.rf64");
    REQUIRE(file.copyFileTo(misnamed));
    REQUIRE(open(misnamed) == nullptr);
}

namespace
{
    /** @p layout's worth of channels, each a ramp of its own height, written
        by @p format (with @p layout, or only its channel count). */
    juce::File writeChannels(juce::AudioFormat& format, const juce::File& file, const juce::AudioChannelSet& layout,
                             bool giveLayout)
    {
        const int                channels = layout.size();
        juce::AudioBuffer<float> audio(channels, 64);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < 64; ++i)
                audio.setSample(ch, i, 0.1f * (float) (ch + 1) * (float) i / 64.0f);

        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
        auto options = juce::AudioFormatWriterOptions{}.withSampleRate(48000.0).withBitsPerSample(24).withNumChannels(channels);
        if (giveLayout)
            options = options.withChannelLayout(layout);
        auto writer = format.createWriterFor(stream, options);
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(audio, 0, 64));
        return file;
    }
}

TEST_CASE("A Wave64 file keeps the speakers its channels are for", "[gui][audioformats][speakers]")
{
    TempFolder temp;
    auto       wave64 = audioformats::createWave64Format();

    for (const auto& layout : { juce::AudioChannelSet::create5point1(), juce::AudioChannelSet::discreteChannels(6),
                                speakers::layoutFromMask(0x63f, 8) })
    {
        INFO(layout.getSpeakerArrangementAsString());
        REQUIRE(wave64->isChannelLayoutSupported(layout));
        const auto file = writeChannels(*wave64, temp.root.getNonexistentChildFile("take", ".w64"), layout, true);

        auto reader = open(file);
        REQUIRE(reader != nullptr);
        REQUIRE(reader->numChannels == (unsigned int) layout.size());
        CHECK(reader->getChannelLayout() == layout);
        CHECK(audioformats::channelLayoutOf(file) == layout);
        const auto audio = readAll(*reader);
        CHECK_THAT(audio.getSample(layout.size() - 1, 32), WithinAbs(0.1f * (float) layout.size() * 0.5f, 1e-5));
    }

    // Given only a count, as a WAV is: WAV's speakers for that many.
    const auto counted = writeChannels(*wave64, temp.root.getChildFile("counted.w64"),
                                       juce::AudioChannelSet::discreteChannels(6), false);
    CHECK(audioformats::channelLayoutOf(counted) == juce::AudioChannelSet::create5point1());

    // JUCE's own 7.1 has rear speakers WAV has no bits for.
    CHECK_FALSE(wave64->isChannelLayoutSupported(juce::AudioChannelSet::create7point1()));
}

TEST_CASE("A WAV of channels for no speaker reads back as that once it's marked", "[gui][audioformats][speakers]")
{
    TempFolder           temp;
    juce::WavAudioFormat wav;
    const auto           six  = juce::AudioChannelSet::discreteChannels(6);
    const auto           file = writeChannels(wav, temp.root.getChildFile("six mics.wav"), six, true);

    // As JUCE writes it, a reader takes six channels for 5.1.
    REQUIRE(audioformats::channelLayoutOf(file) == juce::AudioChannelSet::create5point1());
    const auto before = readAll(*open(file));

    REQUIRE(audioformats::markDiscreteChannels(file));
    CHECK(audioformats::channelLayoutOf(file) == six);
    const auto after = readAll(*open(file));
    REQUIRE(after.getNumChannels() == 6);
    REQUIRE(after.getNumSamples() == before.getNumSamples());
    for (int ch = 0; ch < 6; ++ch)
        for (int i = 0; i < after.getNumSamples(); ++i)
            REQUIRE(after.getSample(ch, i) == before.getSample(ch, i));

    // Once is all: marked, it says so already.
    CHECK_FALSE(audioformats::markDiscreteChannels(file));

    // And a BW64 made of it keeps it.
    REQUIRE(audioformats::convertToBw64(file));
    CHECK(audioformats::channelLayoutOf(file) == six);

    // A 5.1 WAV, which JUCE writes with its mask, isn't touched.
    const auto surround = writeChannels(wav, temp.root.getChildFile("mix.wav"), juce::AudioChannelSet::create5point1(), true);
    CHECK_FALSE(audioformats::markDiscreteChannels(surround));
    CHECK(audioformats::channelLayoutOf(surround) == juce::AudioChannelSet::create5point1());
}

TEST_CASE("FLAC and AIFF files say what their channels are for, once told", "[gui][audioformats][speakers]")
{
    using S = juce::AudioChannelSet;
    TempFolder            temp;
    juce::FlacAudioFormat flac;
    juce::AiffAudioFormat aiff;

    // JUCE's writers take only a count; told after, the file says, and every
    // sample stays as it was.
    const S layouts[] { speakers::defaultLayout(8), speakers::defaultLayout(7), S::create5point1(),
                        speakers::layoutFromMask(0x60f, 6), S::discreteChannels(6) };
    for (auto* format : { static_cast<juce::AudioFormat*>(&flac), static_cast<juce::AudioFormat*>(&aiff) })
        for (const auto& layout : layouts)
        {
            INFO(format->getFormatName().toStdString() << ": " << layout.getDescription().toStdString());
            const auto file = writeChannels(*format, temp.root.getNonexistentChildFile("mix", format == &flac ? ".flac" : ".aiff"),
                                            layout, false);
            const auto before = readAll(*open(file));
            REQUIRE(audioformats::sayChannelLayout(file, layout));
            CHECK(audioformats::channelLayoutOf(file) == layout);

            const auto after = readAll(*open(file));
            REQUIRE(after.getNumChannels() == before.getNumChannels());
            REQUIRE(after.getNumSamples() == before.getNumSamples());
            for (int ch = 0; ch < after.getNumChannels(); ++ch)
                for (int i = 0; i < after.getNumSamples(); ++i)
                    REQUIRE(after.getSample(ch, i) == before.getSample(ch, i));
        }

    // Unsaid, a FLAC's seven channels are FLAC's 6.1, and its eight WAV's 7.1:
    // laid out as FLAC's own, nothing needs saying, and nothing is changed.
    const auto seven = writeChannels(flac, temp.root.getChildFile("seven.flac"), speakers::defaultLayout(7), false);
    CHECK(audioformats::channelLayoutOf(seven) == speakers::layoutFromMask(0x70f, 7));
    const auto eight = writeChannels(flac, temp.root.getChildFile("eight.flac"), speakers::defaultLayout(8), false);
    const auto bytes = eight.getSize();
    REQUIRE(audioformats::sayChannelLayout(eight, speakers::defaultLayout(8)));
    CHECK(eight.getSize() == bytes);
    CHECK(audioformats::channelLayoutOf(eight) == speakers::defaultLayout(8));
    // One that says otherwise is told again.
    REQUIRE(audioformats::sayChannelLayout(eight, S::discreteChannels(8)));
    CHECK(audioformats::channelLayoutOf(eight) == S::discreteChannels(8));
    REQUIRE(audioformats::sayChannelLayout(eight, speakers::defaultLayout(8)));
    CHECK(audioformats::channelLayoutOf(eight) == speakers::defaultLayout(8));

    // AmbiX is said as numbered channels, as in a WAV; an AIFF says once.
    const auto ambix = writeChannels(aiff, temp.root.getChildFile("ambix.aiff"), S::discreteChannels(4), false);
    REQUIRE(audioformats::sayChannelLayout(ambix, S::ambisonic(1)));
    CHECK(audioformats::channelLayoutOf(ambix) == S::discreteChannels(4));
    CHECK_FALSE(audioformats::sayChannelLayout(ambix, S::quadraphonic()));

    // Neither can name JUCE's own 7.1's rear speakers, and a WAV is neither.
    const auto rears = writeChannels(aiff, temp.root.getChildFile("rears.aiff"), S::create7point1(), false);
    CHECK_FALSE(audioformats::sayChannelLayout(rears, S::create7point1()));
    juce::WavAudioFormat wav;
    const auto wave = writeChannels(wav, temp.root.getChildFile("mix.wav"), S::create5point1(), true);
    CHECK_FALSE(audioformats::sayChannelLayout(wave, S::create5point1()));
}

TEST_CASE("A CAF file's channel layout is read from its chan chunk", "[gui][audioformats][speakers]")
{
    TempFolder temp;

    // Six channels of big-endian 16-bit PCM, with a chan chunk before the
    // samples as Core Audio writes one: a bitmap, 5.1 with side surrounds.
    const auto caf = [](bool withChan)
    {
        juce::MemoryOutputStream out;
        out.write("caff", 4);
        out.writeShortBigEndian(1);
        out.writeShortBigEndian(0);
        out.write("desc", 4);
        out.writeInt64BigEndian(32);
        out.writeDoubleBigEndian(48000.0);
        out.write("lpcm", 4);
        out.writeIntBigEndian(0);  // integer, big-endian
        out.writeIntBigEndian(12); // bytes per packet
        out.writeIntBigEndian(1);  // frames per packet
        out.writeIntBigEndian(6);
        out.writeIntBigEndian(16);
        if (withChan)
        {
            out.write("chan", 4);
            out.writeInt64BigEndian(12);
            out.writeIntBigEndian(1 << 16); // UseChannelBitmap
            out.writeIntBigEndian(0x60f);
            out.writeIntBigEndian(0);
        }
        out.write("data", 4);
        out.writeInt64BigEndian(4 + 12 * 4);
        out.writeIntBigEndian(0);
        for (int i = 0; i < 12 * 4; ++i)
            out.writeByte(0);
        return out.getMemoryBlock();
    };

    const auto said = temp.root.getChildFile("said.caf");
    REQUIRE(said.replaceWithData(caf(true).getData(), caf(true).getSize()));
    CHECK(audioformats::channelLayoutOf(said) == speakers::layoutFromMask(0x60f, 6));

    const auto unsaid = temp.root.getChildFile("unsaid.caf");
    REQUIRE(unsaid.replaceWithData(caf(false).getData(), caf(false).getSize()));
    CHECK(audioformats::channelLayoutOf(unsaid) == speakers::defaultLayout(6));
}
