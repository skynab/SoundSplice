#include <catch2/catch_test_macros.hpp>

#include <engine/ChannelLayoutTags.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

using namespace soundsplice::engine;
using namespace soundsplice::engine::layouttags;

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

    pcmcontainer::ReadAt readerOf(const Bytes& bytes)
    {
        return [&bytes](std::uint64_t offset, std::uint8_t* destination, std::size_t count)
        {
            if (offset + count > bytes.size())
                return false;
            std::memcpy(destination, bytes.data() + offset, count);
            return true;
        };
    }

    Bytes vorbisComments(const std::string& vendor, const std::vector<std::string>& comments)
    {
        Bytes body;
        putLE(body, vendor.size(), 4);
        put(body, vendor.c_str());
        putLE(body, comments.size(), 4);
        for (const auto& comment : comments)
        {
            putLE(body, comment.size(), 4);
            put(body, comment.c_str());
        }
        return body;
    }

    /** A FLAC file's shape: STREAMINFO, the blocks given, then "frames". */
    Bytes flacWith(const std::vector<std::pair<int, Bytes>>& blocks)
    {
        Bytes file;
        put(file, "fLaC");
        std::vector<std::pair<int, Bytes>> all { { 0, Bytes(34, 0x11) } };
        all.insert(all.end(), blocks.begin(), blocks.end());
        for (std::size_t i = 0; i < all.size(); ++i)
        {
            file.push_back((std::uint8_t) ((i + 1 == all.size() ? 0x80 : 0) | all[i].first));
            putBE(file, all[i].second.size(), 3);
            file.insert(file.end(), all[i].second.begin(), all[i].second.end());
        }
        put(file, "FRAMES");
        return file;
    }

    /** Each block's type, and whether it says it's the last, in order. */
    std::vector<std::pair<int, bool>> blockTypes(const Bytes& file)
    {
        std::vector<std::pair<int, bool>> types;
        for (std::size_t at = 4;;)
        {
            const bool last   = (file[at] & 0x80) != 0;
            const auto length = ((std::size_t) file[at + 1] << 16) | ((std::size_t) file[at + 2] << 8) | file[at + 3];
            types.emplace_back(file[at] & 0x7f, last);
            at += 4 + length;
            if (last)
                break;
        }
        return types;
    }

    bool endsWithFrames(const Bytes& file)
    {
        return file.size() >= 6 && std::memcmp(file.data() + file.size() - 6, "FRAMES", 6) == 0;
    }

    /** An AudioChannelLayout of channel descriptions with @p labels. */
    Bytes describedLayout(const std::vector<std::uint32_t>& labels)
    {
        Bytes layout;
        putBE(layout, 0, 4); // UseChannelDescriptions
        putBE(layout, 0, 4);
        putBE(layout, labels.size(), 4);
        for (const auto label : labels)
        {
            putBE(layout, label, 4);
            putBE(layout, 0, 4);  // flags
            putBE(layout, 0, 12); // coordinates
        }
        return layout;
    }

    Bytes taggedLayout(std::uint32_t tag)
    {
        Bytes layout;
        putBE(layout, tag, 4);
        putBE(layout, 0, 8);
        return layout;
    }
}

TEST_CASE("FLAC's own speakers for each channel count", "[engine][layouttags]")
{
    // WAV's first ones for three to six and for eight...
    CHECK(flacDefaultMask(3) == 0x7);
    CHECK(flacDefaultMask(4) == 0x33);
    CHECK(flacDefaultMask(5) == 0x37);
    CHECK(flacDefaultMask(6) == 0x3f);
    CHECK(flacDefaultMask(8) == 0x63f);
    // ...but seven is 6.1: L R C LFE, a back centre, then the sides.
    CHECK(flacDefaultMask(7) == 0x70f);
    CHECK(flacDefaultMask(9) == 0);
}

TEST_CASE("A FLAC file's channel mask is read from its Vorbis comments", "[engine][layouttags]")
{
    const auto file = flacWith({ { 4, vorbisComments("reference libFLAC", { "TITLE=Mix", "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x0637" }) } });
    CHECK(flacChannelMask(readerOf(file), file.size()) == 0x637u);

    // The key's case doesn't matter, and a plain number does as well.
    const auto lower = flacWith({ { 4, vorbisComments("x", { "waveformatextensible_channel_mask=1551" }) } });
    CHECK(flacChannelMask(readerOf(lower), lower.size()) == 1551u);

    // Saying none at all is saying something: numbered channels.
    const auto none = flacWith({ { 4, vorbisComments("x", { "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x0000" }) } });
    CHECK(flacChannelMask(readerOf(none), none.size()) == 0u);

    // Not saying, a broken value, or not a FLAC file: nothing.
    const auto unsaid = flacWith({ { 4, vorbisComments("x", { "TITLE=Mix" }) } });
    CHECK_FALSE(flacChannelMask(readerOf(unsaid), unsaid.size()));
    const auto broken = flacWith({ { 4, vorbisComments("x", { "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0xZZ" }) } });
    CHECK_FALSE(flacChannelMask(readerOf(broken), broken.size()));
    const auto bare = flacWith({});
    CHECK_FALSE(flacChannelMask(readerOf(bare), bare.size()));
    Bytes riff;
    put(riff, "RIFF....WAVE");
    CHECK_FALSE(flacChannelMask(readerOf(riff), riff.size()));
}

TEST_CASE("A FLAC file is made to say its channel mask, its other blocks kept", "[engine][layouttags]")
{
    // No comment block: one is made after STREAMINFO.
    auto bare = flacWith({ { 1, Bytes(10, 0) } });
    REQUIRE(setFlacChannelMask(bare, 0x637));
    CHECK(blockTypes(bare) == std::vector<std::pair<int, bool>> { { 0, false }, { 4, false }, { 1, true } });
    CHECK(flacChannelMask(readerOf(bare), bare.size()) == 0x637u);
    CHECK(endsWithFrames(bare));

    // A comment block: its vendor and comments kept, the mask replaced.
    auto tagged = flacWith({ { 4, vorbisComments("reference libFLAC 1.4.3",
                                                  { "TITLE=Mix", "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x003F" }) },
                             { 6, Bytes(20, 7) } });
    REQUIRE(setFlacChannelMask(tagged, 0));
    CHECK(blockTypes(tagged) == std::vector<std::pair<int, bool>> { { 0, false }, { 4, false }, { 6, true } });
    CHECK(flacChannelMask(readerOf(tagged), tagged.size()) == 0u);
    CHECK(endsWithFrames(tagged));
    const std::string text(tagged.begin(), tagged.end());
    CHECK(text.find("reference libFLAC 1.4.3") != std::string::npos);
    CHECK(text.find("TITLE=Mix") != std::string::npos);
    CHECK(text.find("0x003F") == std::string::npos);

    // Said again, still one.
    REQUIRE(setFlacChannelMask(tagged, 0x63f));
    const std::string again(tagged.begin(), tagged.end());
    CHECK(again.find("WAVEFORMATEXTENSIBLE_CHANNEL_MASK") == again.rfind("WAVEFORMATEXTENSIBLE_CHANNEL_MASK"));
    CHECK(flacChannelMask(readerOf(tagged), tagged.size()) == 0x63fu);

    // Not a FLAC file: left alone.
    Bytes riff;
    put(riff, "RIFF....WAVE");
    const auto before = riff;
    CHECK_FALSE(setFlacChannelMask(riff, 0x3f));
    CHECK(riff == before);
}

TEST_CASE("Core Audio's channel layout, written and read as WAV's speakers", "[engine][layouttags]")
{
    // Written: a bitmap of the speakers, or discrete, or AmbiX; read back the same.
    const std::pair<Stated, int> written[] { { { 0x63f, 0 }, 8 }, { { 0x637, 0 }, 7 }, { { 0x70f, 0 }, 7 },
                                             { { 0x3f, 0 }, 6 },  { { 0, 0 }, 6 },     { { 0, 2 }, 9 } };
    for (const auto& [stated, channels] : written)
    {
        const auto layout = coreAudioLayout(stated, channels);
        REQUIRE(layout.size() == 12);
        CHECK(parseCoreAudioLayout(layout.data(), layout.size(), channels) == stated);
    }

    // A bitmap for a different number of channels says nothing about these.
    const auto five = coreAudioLayout({ 0x37, 0 }, 5);
    CHECK_FALSE(parseCoreAudioLayout(five.data(), five.size(), 6));
    CHECK_FALSE(parseCoreAudioLayout(five.data(), 8, 5)); // cut short
}

TEST_CASE("Core Audio's named layouts and channel descriptions", "[engine][layouttags]")
{
    const auto parse = [](const Bytes& layout, int channels) { return parseCoreAudioLayout(layout.data(), layout.size(), channels); };

    // The named layouts in WAV's order.
    CHECK(parse(taggedLayout((121u << 16) | 6), 6) == Stated { 0x3f, 0 }); // 5.1: L R C LFE Ls Rs
    CHECK(parse(taggedLayout((117u << 16) | 5), 5) == Stated { 0x37, 0 }); // 5.0
    CHECK(parse(taggedLayout((108u << 16) | 4), 4) == Stated { 0x33, 0 }); // quad
    CHECK(parse(taggedLayout((113u << 16) | 3), 3) == Stated { 0x7, 0 });  // L R C
    CHECK(parse(taggedLayout((147u << 16) | 12), 12) == Stated {});        // discrete
    CHECK(parse(taggedLayout((190u << 16) | 16), 16) == Stated { 0, 3 });  // AmbiX, third order
    // Ones in another order (the film orders, centre first; 7.1 with its
    // sides before its rears) would need channels moved: not read.
    CHECK_FALSE(parse(taggedLayout((123u << 16) | 6), 6)); // MPEG 5.1 C: L C R Ls Rs LFE
    CHECK_FALSE(parse(taggedLayout((128u << 16) | 8), 8)); // MPEG 7.1 C
    // Nor a tag for some other count, or HOA that isn't a whole order.
    CHECK_FALSE(parse(taggedLayout((121u << 16) | 6), 8));
    CHECK_FALSE(parse(taggedLayout((190u << 16) | 6), 6));

    // Described channel by channel, in WAV's order: its speakers.
    CHECK(parse(describedLayout({ 1, 2, 3, 4, 5, 6, 10, 11 }), 8) == Stated { 0x63f, 0 });
    // Out of order, or with a speaker WAV has no bit for: not read.
    CHECK_FALSE(parse(describedLayout({ 1, 3, 2, 4, 5, 6 }), 6));
    CHECK_FALSE(parse(describedLayout({ 1, 2, 3, 4, 33, 34 }), 6)); // rear surrounds
    // Numbered, or ACN, in order: discrete, or AmbiX.
    CHECK(parse(describedLayout({ 1u << 16, (1u << 16) | 1, (1u << 16) | 2 }), 3) == Stated {});
    CHECK(parse(describedLayout({ 2u << 16, (2u << 16) | 1, (2u << 16) | 2, (2u << 16) | 3 }), 4) == Stated { 0, 1 });
    // Fewer descriptions than channels: not read.
    CHECK_FALSE(parse(describedLayout({ 1, 2, 3 }), 4));
}

TEST_CASE("An AIFF file gains a CHAN chunk on its end, its FORM grown to hold it", "[engine][layouttags]")
{
    // An AIFF as JUCE's writer leaves one: COMM, then SSND to the end.
    Bytes file;
    put(file, "FORM");
    putBE(file, 0, 4); // set below
    put(file, "AIFF");
    put(file, "COMM");
    putBE(file, 18, 4);
    file.insert(file.end(), 18, 0);
    put(file, "SSND");
    putBE(file, 8 + 12, 4);
    file.insert(file.end(), 8 + 12, 0x22);
    const auto form = file.size() - 8;
    for (int i = 0; i < 4; ++i)
        file[4 + (std::size_t) i] = (std::uint8_t) (form >> (24 - 8 * i));

    CHECK_FALSE(aiffChannelLayout(readerOf(file), file.size()));
    const auto original = file;
    const auto layout   = coreAudioLayout({ 0x637, 0 }, 7);
    const auto patches = aiffChannelPatches(readerOf(file), file.size(), layout);
    REQUIRE(patches);
    for (const auto& patch : *patches)
    {
        if (patch.offset + patch.bytes.size() > file.size())
            file.resize((std::size_t) (patch.offset + patch.bytes.size()));
        std::copy(patch.bytes.begin(), patch.bytes.end(), file.begin() + (std::ptrdiff_t) patch.offset);
    }

    const auto said = aiffChannelLayout(readerOf(file), file.size());
    REQUIRE(said);
    CHECK(*said == layout);
    CHECK(file.size() == 8 + form + 8 + layout.size());
    CHECK(((std::uint64_t) file[4] << 24 | (std::uint64_t) file[5] << 16 | (std::uint64_t) file[6] << 8 | file[7])
          == file.size() - 8);

    // Once is all, and a file that isn't an AIFF, or whose FORM doesn't
    // end where the file does, isn't touched.
    CHECK_FALSE(aiffChannelPatches(readerOf(file), file.size(), layout));
    Bytes riff;
    put(riff, "RIFF....WAVE");
    CHECK_FALSE(aiffChannelPatches(readerOf(riff), riff.size(), layout));
    auto cut = original;
    cut.resize(cut.size() - 2);
    CHECK_FALSE(aiffChannelPatches(readerOf(cut), cut.size(), layout));
}
