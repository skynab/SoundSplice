#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <engine/PcmContainers.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

using namespace soundsplice::engine;
using namespace soundsplice::engine::pcmcontainer;
using Catch::Matchers::WithinAbs;

namespace
{
    using Bytes = std::vector<std::uint8_t>;

    void put(Bytes& out, const char* text) { out.insert(out.end(), text, text + std::strlen(text)); }

    void putLE(Bytes& out, std::uint64_t value, int count)
    {
        for (int i = 0; i < count; ++i)
            out.push_back((std::uint8_t) (value >> (8 * i)));
    }

    void putBE(Bytes& out, std::uint64_t value, int count)
    {
        for (int i = count - 1; i >= 0; --i)
            out.push_back((std::uint8_t) (value >> (8 * i)));
    }

    ReadAt readerOf(const Bytes& bytes)
    {
        return [&bytes](std::uint64_t offset, std::uint8_t* destination, std::size_t count)
        {
            if (offset + count > bytes.size())
                return false;
            std::memcpy(destination, bytes.data() + offset, count);
            return true;
        };
    }

    /** A WAVEFORMATEX for 16-bit PCM. */
    Bytes pcm16Format(int channels, int rate)
    {
        Bytes fmt;
        putLE(fmt, 1, 2);
        putLE(fmt, (std::uint64_t) channels, 2);
        putLE(fmt, (std::uint64_t) rate, 4);
        putLE(fmt, (std::uint64_t) (rate * channels * 2), 4);
        putLE(fmt, (std::uint64_t) (channels * 2), 2);
        putLE(fmt, 16, 2);
        return fmt;
    }

    void putW64Chunk(Bytes& out, const char* fourcc, const Bytes& body)
    {
        const auto id = detail::w64Id(fourcc);
        out.insert(out.end(), id.begin(), id.end());
        putLE(out, 24 + body.size(), 8);
        out.insert(out.end(), body.begin(), body.end());
        while (out.size() % 8 != 0)
            out.push_back(0);
    }
}

TEST_CASE("A Wave64 file gives its format and where its samples are", "[engine][pcmcontainer]")
{
    Bytes samples;
    for (int i = 0; i < 5; ++i)
    {
        putLE(samples, 16384, 2);                  // left 0.5
        putLE(samples, (std::uint16_t) -16384, 2); // right -0.5
    }

    Bytes file;
    const auto riff = detail::w64RiffId();
    file.insert(file.end(), riff.begin(), riff.end());
    putLE(file, 0, 8); // the whole size, which isn't checked
    const auto wave = detail::w64Id("wave");
    file.insert(file.end(), wave.begin(), wave.end());

    putW64Chunk(file, "fmt ", pcm16Format(2, 96000));
    putW64Chunk(file, "junk", Bytes(13, 0xee)); // padded to 8, and skipped
    const auto dataAt = file.size() + 24;
    putW64Chunk(file, "data", samples);

    const auto parsed = parseWave64(readerOf(file), file.size());
    REQUIRE(parsed);
    REQUIRE(parsed->format.encoding == RawEncoding::Signed16);
    REQUIRE_FALSE(parsed->format.bigEndian);
    REQUIRE(parsed->format.channels == 2);
    REQUIRE(parsed->format.sampleRate == 96000.0);
    REQUIRE(parsed->dataOffset == dataAt);
    REQUIRE(parsed->frames == 5);

    const auto* first = file.data() + parsed->dataOffset;
    REQUIRE_THAT(rawpcm::decodeSample(first, parsed->format.encoding, false), WithinAbs(0.5, 1e-6));
    REQUIRE_THAT(rawpcm::decodeSample(first + 2, parsed->format.encoding, false), WithinAbs(-0.5, 1e-6));

    REQUIRE_FALSE(parseRf64(readerOf(file), file.size()));
    REQUIRE_FALSE(parseCaf(readerOf(file), file.size()));
}

TEST_CASE("RF64 and BW64 take the data size from ds64", "[engine][pcmcontainer]")
{
    for (const char* magic : { "RF64", "BW64" })
    {
        INFO(magic);
        Bytes file;
        put(file, magic);
        putLE(file, 0xffffffffu, 4);
        put(file, "WAVE");

        put(file, "ds64");
        putLE(file, 28, 4);
        putLE(file, 0, 8);  // riff size
        putLE(file, 12, 8); // data size: 3 float frames of 1 channel
        putLE(file, 3, 8);  // sample count
        putLE(file, 0, 4);  // table length

        // 32-bit float, as WAVE_FORMAT_EXTENSIBLE.
        Bytes fmt;
        putLE(fmt, 0xfffe, 2);
        putLE(fmt, 1, 2);
        putLE(fmt, 48000, 4);
        putLE(fmt, 192000, 4);
        putLE(fmt, 4, 2);
        putLE(fmt, 32, 2);
        putLE(fmt, 22, 2);
        putLE(fmt, 32, 2);
        putLE(fmt, 4, 4);
        putLE(fmt, 3, 2); // the sub-format GUID starts with the real tag
        fmt.resize(40, 0);
        put(file, "fmt ");
        putLE(file, fmt.size(), 4);
        file.insert(file.end(), fmt.begin(), fmt.end());

        put(file, "data");
        putLE(file, 0xffffffffu, 4);
        const auto dataAt = file.size();
        putLE(file, 0, 12);

        const auto parsed = parseRf64(readerOf(file), file.size());
        REQUIRE(parsed);
        REQUIRE(parsed->format.encoding == RawEncoding::Float32);
        REQUIRE(parsed->format.channels == 1);
        REQUIRE(parsed->dataOffset == dataAt);
        REQUIRE(parsed->frames == 3);
    }
}

TEST_CASE("A data chunk longer than the file counts only the frames there", "[engine][pcmcontainer]")
{
    Bytes file;
    put(file, "RIFF");
    putLE(file, 0, 4);
    put(file, "WAVE");
    const auto fmt = pcm16Format(1, 8000);
    put(file, "fmt ");
    putLE(file, fmt.size(), 4);
    file.insert(file.end(), fmt.begin(), fmt.end());
    put(file, "data");
    putLE(file, 1000, 4); // a recording cut off mid-write
    putLE(file, 0, 7);    // three whole frames and a half

    const auto parsed = parseRf64(readerOf(file), file.size());
    REQUIRE(parsed);
    REQUIRE(parsed->frames == 3);
}

namespace
{
    Bytes cafWith(const char* formatId, std::uint32_t flags, int bytesPerPacket, int channels, int bits,
                  const Bytes& samples, bool unknownDataSize = false)
    {
        Bytes file;
        put(file, "caff");
        putBE(file, 1, 2);
        putBE(file, 0, 2);

        put(file, "desc");
        putBE(file, 32, 8);
        double     rate = 44100.0;
        std::uint64_t rateBits = 0;
        std::memcpy(&rateBits, &rate, sizeof rate);
        putBE(file, rateBits, 8);
        put(file, formatId);
        putBE(file, flags, 4);
        putBE(file, (std::uint64_t) bytesPerPacket, 4);
        putBE(file, 1, 4);
        putBE(file, (std::uint64_t) channels, 4);
        putBE(file, (std::uint64_t) bits, 4);

        put(file, "free");
        putBE(file, 3, 8);
        putLE(file, 0, 3);

        put(file, "data");
        putBE(file, unknownDataSize ? ~(std::uint64_t) 0 : samples.size() + 4, 8);
        putBE(file, 0, 4); // edit count
        file.insert(file.end(), samples.begin(), samples.end());
        return file;
    }
}

TEST_CASE("CAF linear PCM in either byte order", "[engine][pcmcontainer]")
{
    Bytes bigEndian;
    putBE(bigEndian, 0x4000, 2);
    putBE(bigEndian, 0xc000, 2);

    auto file   = cafWith("lpcm", 0, 2, 1, 16, bigEndian);
    auto parsed = parseCaf(readerOf(file), file.size());
    REQUIRE(parsed);
    REQUIRE(parsed->format.encoding == RawEncoding::Signed16);
    REQUIRE(parsed->format.bigEndian);
    REQUIRE(parsed->format.sampleRate == 44100.0);
    REQUIRE(parsed->frames == 2);
    REQUIRE_THAT(rawpcm::decodeSample(file.data() + parsed->dataOffset, parsed->format.encoding, true),
                 WithinAbs(0.5, 1e-6));

    // Float, little-endian (flags 1 and 2), stereo, with the data running to
    // the end of the file.
    Bytes floats(16, 0);
    file   = cafWith("lpcm", 3, 8, 2, 32, floats, true);
    parsed = parseCaf(readerOf(file), file.size());
    REQUIRE(parsed);
    REQUIRE(parsed->format.encoding == RawEncoding::Float32);
    REQUIRE_FALSE(parsed->format.bigEndian);
    REQUIRE(parsed->format.channels == 2);
    REQUIRE(parsed->frames == 2);
}

TEST_CASE("CAF U-law and A-law are read, compressed CAF isn't", "[engine][pcmcontainer]")
{
    const Bytes bytes(10, 0xff);

    auto file = cafWith("ulaw", 0, 1, 1, 8, bytes);
    REQUIRE(parseCaf(readerOf(file), file.size())->format.encoding == RawEncoding::MuLaw);

    file = cafWith("alaw", 0, 2, 2, 8, bytes);
    const auto alaw = parseCaf(readerOf(file), file.size());
    REQUIRE(alaw->format.encoding == RawEncoding::ALaw);
    REQUIRE(alaw->frames == 5);

    file = cafWith("aac ", 0, 0, 2, 0, bytes);
    REQUIRE_FALSE(parseCaf(readerOf(file), file.size()));
}

TEST_CASE("Other files, and truncated headers, aren't taken for containers", "[engine][pcmcontainer]")
{
    Bytes junk(64, 0x42);
    REQUIRE_FALSE(parseWave64(readerOf(junk), junk.size()));
    REQUIRE_FALSE(parseRf64(readerOf(junk), junk.size()));
    REQUIRE_FALSE(parseCaf(readerOf(junk), junk.size()));

    Bytes shortCaf;
    put(shortCaf, "caff");
    REQUIRE_FALSE(parseCaf(readerOf(shortCaf), shortCaf.size()));
}

// ---- writing ----------------------------------------------------------------

TEST_CASE("A Wave64 header as the writer builds it reads back", "[engine][pcmcontainer]")
{
    struct Case
    {
        int         channels, bits;
        bool        floating;
        RawEncoding encoding;
    };
    for (const auto& c : { Case { 1, 8, false, RawEncoding::Unsigned8 }, Case { 2, 16, false, RawEncoding::Signed16 },
                           Case { 2, 24, false, RawEncoding::Signed24 }, Case { 2, 32, true, RawEncoding::Float32 },
                           Case { 6, 24, false, RawEncoding::Signed24 } })
    {
        INFO(c.channels << " channels at " << c.bits << " bits");
        const std::uint64_t frames = 7; // never a whole number of 8 bytes in mono 8-bit
        const auto          bytes  = frames * (std::uint64_t) c.channels * (std::uint64_t) c.bits / 8;

        Bytes file = wave64Header(c.channels, 44100.0, c.bits, c.floating, bytes);
        REQUIRE(file.size() == wave64Header(c.channels, 44100.0, c.bits, c.floating, 0).size()); // fixed length
        const auto dataAt = file.size();
        file.resize(file.size() + bytes, 0x55);
        while (file.size() % 8 != 0)
            file.push_back(0);
        REQUIRE(detail::littleEndian(file.data() + 16, 8) == file.size()); // the whole file, padding and all

        const auto parsed = parseWave64(readerOf(file), file.size());
        REQUIRE(parsed);
        REQUIRE(parsed->format.encoding == c.encoding);
        REQUIRE(parsed->format.channels == c.channels);
        REQUIRE(parsed->format.sampleRate == 44100.0);
        REQUIRE(parsed->dataOffset == dataAt);
        REQUIRE(parsed->frames == frames);
    }
}

namespace
{
    void applyPatches(Bytes& file, const std::vector<Patch>& patches)
    {
        for (const auto& patch : patches)
        {
            REQUIRE(patch.offset + patch.bytes.size() <= file.size());
            std::copy(patch.bytes.begin(), patch.bytes.end(), file.begin() + (std::ptrdiff_t) patch.offset);
        }
    }

    /** A WAV laid out as JUCE's writer lays one out: the padding chunk first,
        @p junk bytes of it (28, or 52 when the format chunk is the short
        one), then fmt, a bext chunk and the samples. */
    Bytes juceWav(std::uint64_t junk, std::uint64_t frames, std::uint64_t& dataAt)
    {
        Bytes file;
        put(file, "RIFF");
        putLE(file, 0, 4);
        put(file, "WAVE");
        put(file, "JUNK");
        putLE(file, junk, 4);
        file.resize(file.size() + junk, 0);

        const auto fmt = pcm16Format(2, 48000);
        put(file, "fmt ");
        putLE(file, fmt.size(), 4);
        file.insert(file.end(), fmt.begin(), fmt.end());

        put(file, "bext");
        putLE(file, 6, 4);
        put(file, "tagged");

        put(file, "data");
        putLE(file, frames * 4, 4);
        dataAt = file.size() - 8;
        for (std::uint64_t i = 0; i < frames * 4; ++i)
            file.push_back((std::uint8_t) i);

        const auto riffSize = file.size() - 8;
        for (int i = 0; i < 4; ++i)
            file[4 + (size_t) i] = (std::uint8_t) (riffSize >> (8 * i));
        return file;
    }

    /** The chunk ids from the first after the header to the data, by walking
        the sizes as a reader does. */
    std::vector<std::string> chunkIds(const Bytes& file)
    {
        std::vector<std::string> ids;
        for (std::uint64_t at = 12; at + 8 <= file.size();)
        {
            ids.emplace_back((const char*) file.data() + at, 4);
            if (ids.back() == "data")
                break;
            const auto size = detail::littleEndian(file.data() + at + 4, 4);
            at += 8 + size + (size & 1);
        }
        return ids;
    }
}

TEST_CASE("A WAV as JUCE leaves it becomes BW64 in place", "[engine][pcmcontainer]")
{
    for (const std::uint64_t junk : { 52u, 28u })
    {
        INFO("padding of " << junk);
        std::uint64_t dataAt = 0;
        const auto    wav    = juceWav(junk, 5, dataAt);

        const auto patches = bw64Patches(readerOf(wav), wav.size());
        REQUIRE(patches);
        Bytes bw64 = wav;
        applyPatches(bw64, *patches);
        REQUIRE(bw64.size() == wav.size());

        REQUIRE(std::memcmp(bw64.data(), "BW64", 4) == 0);
        REQUIRE(detail::littleEndian(bw64.data() + 4, 4) == 0xffffffffu);
        REQUIRE(std::memcmp(bw64.data() + 12, "ds64", 4) == 0);
        REQUIRE(detail::littleEndian(bw64.data() + 16, 4) == 28);
        REQUIRE(detail::littleEndian(bw64.data() + 20, 8) == bw64.size() - 8); // the file
        REQUIRE(detail::littleEndian(bw64.data() + 28, 8) == 20);              // the samples
        REQUIRE(detail::littleEndian(bw64.data() + 36, 8) == 5);               // frames
        REQUIRE(detail::littleEndian(bw64.data() + dataAt + 4, 4) == 0xffffffffu);

        // The rest of the padding stays padding, and every chunk is where it was.
        const auto ids = chunkIds(bw64);
        if (junk == 52)
            REQUIRE(ids == std::vector<std::string> { "ds64", "JUNK", "fmt ", "bext", "data" });
        else
            REQUIRE(ids == std::vector<std::string> { "ds64", "fmt ", "bext", "data" });
        REQUIRE(std::memcmp(bw64.data() + dataAt + 8, wav.data() + dataAt + 8, 20) == 0);

        const auto parsed = parseRf64(readerOf(bw64), bw64.size());
        REQUIRE(parsed);
        REQUIRE(parsed->dataOffset == dataAt + 8);
        REQUIRE(parsed->frames == 5);
    }
}

TEST_CASE("An RF64 file only changes its id to become BW64", "[engine][pcmcontainer]")
{
    std::uint64_t dataAt = 0;
    Bytes         file   = juceWav(28, 3, dataAt);
    applyPatches(file, *bw64Patches(readerOf(file), file.size())); // BW64, sizes in ds64
    std::memcpy(file.data(), "RF64", 4);

    const auto patches = bw64Patches(readerOf(file), file.size());
    REQUIRE(patches);
    REQUIRE(patches->size() == 2); // the id, and the data's size, already -1
    applyPatches(file, *patches);
    REQUIRE(std::memcmp(file.data(), "BW64", 4) == 0);
    REQUIRE(parseRf64(readerOf(file), file.size())->frames == 3);
}

TEST_CASE("A file not laid out as JUCE's WAV writer leaves one isn't made BW64", "[engine][pcmcontainer]")
{
    // No padding to turn into ds64.
    Bytes noJunk;
    put(noJunk, "RIFF");
    putLE(noJunk, 0, 4);
    put(noJunk, "WAVE");
    const auto fmt = pcm16Format(1, 8000);
    put(noJunk, "fmt ");
    putLE(noJunk, fmt.size(), 4);
    noJunk.insert(noJunk.end(), fmt.begin(), fmt.end());
    put(noJunk, "data");
    putLE(noJunk, 4, 4);
    putLE(noJunk, 0, 4);
    REQUIRE_FALSE(bw64Patches(readerOf(noJunk), noJunk.size()));

    // Padding too short to hold it, or nothing after it.
    std::uint64_t dataAt = 0;
    const auto    small  = juceWav(16, 2, dataAt);
    REQUIRE_FALSE(bw64Patches(readerOf(small), small.size()));
    auto noData = juceWav(52, 2, dataAt);
    noData.resize((size_t) dataAt); // cut off before the data chunk
    REQUIRE_FALSE(bw64Patches(readerOf(noData), noData.size()));

    Bytes junk(64, 0x42);
    REQUIRE_FALSE(bw64Patches(readerOf(junk), junk.size()));
}

TEST_CASE("A Wave64 header says which speakers its channels are for", "[engine][pcmcontainer]")
{
    for (const std::uint32_t mask : { 0x3fu, 0x63fu, 0u })
    {
        INFO("mask " << mask);
        const int channels = mask == 0x63fu ? 8 : 6;
        Bytes     file     = wave64Header(channels, 48000.0, 24, false, (std::uint64_t) channels * 3, mask);
        file.resize(file.size() + (size_t) channels * 3, 0);
        while (file.size() % 8 != 0)
            file.push_back(0);

        const auto parsed = parseWave64(readerOf(file), file.size());
        REQUIRE(parsed);
        REQUIRE(parsed->format.channels == channels);
        REQUIRE(parsed->channelMask == mask);
    }

    // Mono and stereo don't say: a plain format chunk.
    Bytes stereo = wave64Header(2, 48000.0, 16, false, 4, 0x3);
    stereo.resize(stereo.size() + 4, 0);
    while (stereo.size() % 8 != 0)
        stereo.push_back(0);
    const auto parsed = parseWave64(readerOf(stereo), stereo.size());
    REQUIRE(parsed);
    REQUIRE_FALSE(parsed->channelMask);
}

namespace
{
    /** A WAV of @p channels 16-bit channels laid out as JUCE's writer lays
        one out with no speakers to give: the 52-byte padding chunk and the
        16-byte format chunk, then the samples. */
    Bytes juceMultichannelWav(int channels, std::uint64_t frames)
    {
        Bytes file;
        put(file, "RIFF");
        putLE(file, 0, 4);
        put(file, "WAVE");
        put(file, "JUNK");
        putLE(file, 52, 4);
        file.resize(file.size() + 52, 0);

        const auto fmt = pcm16Format(channels, 48000);
        put(file, "fmt ");
        putLE(file, fmt.size(), 4);
        file.insert(file.end(), fmt.begin(), fmt.end());

        put(file, "data");
        putLE(file, frames * (std::uint64_t) channels * 2, 4);
        for (std::uint64_t i = 0; i < frames * (std::uint64_t) channels * 2; ++i)
            file.push_back((std::uint8_t) i);

        const auto riffSize = file.size() - 8;
        for (int i = 0; i < 4; ++i)
            file[4 + (size_t) i] = (std::uint8_t) (riffSize >> (8 * i));
        return file;
    }
}

TEST_CASE("A WAV of more than two channels can say they're for no speaker, in place", "[engine][pcmcontainer]")
{
    const auto wav   = juceMultichannelWav(6, 3);
    const auto patch = discreteChannelPatch(readerOf(wav), wav.size());
    REQUIRE(patch);
    REQUIRE(patch->offset == 12);
    REQUIRE(patch->bytes.size() == 8 + 52 + 8 + 16); // the two chunks it replaces, exactly

    Bytes marked = wav;
    applyPatches(marked, { *patch });
    REQUIRE(marked.size() == wav.size());
    REQUIRE(chunkIds(marked) == std::vector<std::string> { "JUNK", "fmt ", "data" });

    // WAVEFORMATEXTENSIBLE: the same format, and a mask of no speakers.
    const std::uint8_t* fmt = marked.data() + 12 + 8 + 28;
    REQUIRE(std::memcmp(fmt, "fmt ", 4) == 0);
    REQUIRE(detail::littleEndian(fmt + 4, 4) == 40);
    REQUIRE(detail::littleEndian(fmt + 8, 2) == 0xfffe);
    REQUIRE(std::memcmp(fmt + 10, wav.data() + 12 + 8 + 52 + 8 + 2, 14) == 0);
    REQUIRE(detail::littleEndian(fmt + 8 + 18, 2) == 16);   // valid bits
    REQUIRE(detail::littleEndian(fmt + 8 + 20, 4) == 0);    // no speakers
    REQUIRE(detail::littleEndian(fmt + 8 + 24, 2) == 1);    // PCM's sub-format
    REQUIRE(std::memcmp(marked.data() + marked.size() - 36, wav.data() + wav.size() - 36, 36) == 0); // the samples

    // And it still becomes BW64, which reads it back with its mask.
    const auto bw64 = bw64Patches(readerOf(marked), marked.size());
    REQUIRE(bw64);
    applyPatches(marked, *bw64);
    const auto parsed = parseRf64(readerOf(marked), marked.size());
    REQUIRE(parsed);
    REQUIRE(parsed->format.channels == 6);
    REQUIRE(parsed->channelMask == 0u);
    REQUIRE(parsed->frames == 3);
}

TEST_CASE("Stereo, and a WAV that already says, aren't marked", "[engine][pcmcontainer]")
{
    const auto stereo = juceMultichannelWav(2, 3);
    REQUIRE_FALSE(discreteChannelPatch(readerOf(stereo), stereo.size()));

    // Padding of 28 is what JUCE leaves before an extensible format chunk.
    std::uint64_t dataAt   = 0;
    const auto    extended = juceWav(28, 2, dataAt);
    REQUIRE_FALSE(discreteChannelPatch(readerOf(extended), extended.size()));

    Bytes junk(96, 0x42);
    REQUIRE_FALSE(discreteChannelPatch(readerOf(junk), junk.size()));
}

TEST_CASE("A CAF file's chan chunk is kept for its reader", "[engine][pcmcontainer]")
{
    // Six channels, with a chan chunk before the samples, as Core Audio
    // writes one: a bitmap of 5.1 with side surrounds.
    auto file = cafWith("lpcm", 0, 12, 6, 16, Bytes(24, 0));
    Bytes chan;
    put(chan, "chan");
    putBE(chan, 12, 8);
    Bytes layout;
    putBE(layout, 1u << 16, 4); // UseChannelBitmap
    putBE(layout, 0x60f, 4);
    putBE(layout, 0, 4);
    chan.insert(chan.end(), layout.begin(), layout.end());
    const char* data = "data";
    const auto  at   = std::search(file.begin(), file.end(), data, data + 4);
    REQUIRE(at != file.end());
    file.insert(at, chan.begin(), chan.end());

    const auto parsed = parseCaf(readerOf(file), file.size());
    REQUIRE(parsed);
    CHECK(parsed->coreAudioLayout == layout);
    CHECK(parsed->frames == 2);

    // Without one, nothing.
    const auto plain = cafWith("lpcm", 0, 12, 6, 16, Bytes(24, 0));
    CHECK(parseCaf(readerOf(plain), plain.size())->coreAudioLayout.empty());
}
