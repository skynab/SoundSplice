#include <catch2/catch_test_macros.hpp>

#include <engine/Mp4Writer.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

using namespace soundsplice::engine;
using mp4tags::detail::bigEndian;
using mp4tags::detail::boxesIn;
using mp4tags::detail::Bytes;
using mp4tags::detail::Found;

namespace
{
    /** The box of type @p path's last part inside @p data, down @p path from the top. */
    std::optional<Found> find(const Bytes& data, std::vector<const char*> path)
    {
        std::uint64_t from = 0, to = data.size();
        std::optional<Found> found;
        for (const char* type : path)
        {
            const auto boxes = boxesIn(data, from, to);
            if (! boxes)
                return std::nullopt;
            found.reset();
            for (const auto& b : *boxes)
                if (std::memcmp(b.type, type, 4) == 0)
                    found = b;
            if (! found)
                return std::nullopt;
            from = found->body;
            to   = found->end;
            // A full box's children come after its version and flags; a
            // sample description's after its count; an mp4a's after its fields.
            if (std::strcmp(type, "stsd") == 0)
                from += 8;
            else if (std::strcmp(type, "mp4a") == 0)
                from += 28;
        }
        return found;
    }

    mp4writer::AacStream stream()
    {
        mp4writer::AacStream s;
        s.sampleRate   = 44100;
        s.channels     = 2;
        s.bitrate      = 128000;
        s.encoderDelay = 1024;
        s.samples      = 3000;
        s.frames       = { Bytes(300, 1), Bytes(200, 2), Bytes(250, 3), Bytes(10, 4) };
        return s;
    }
}

TEST_CASE("AAC's config says LC, its rate and its channels", "[engine][m4a]")
{
    CHECK(mp4writer::audioSpecificConfig(44100, 2) == std::vector<std::uint8_t> { 0x12, 0x10 });
    CHECK(mp4writer::audioSpecificConfig(48000, 1) == std::vector<std::uint8_t> { 0x11, 0x88 });
    CHECK(mp4writer::sampleRateIndex(96000) == 0);
    CHECK_FALSE(mp4writer::sampleRateIndex(44000));
}

TEST_CASE("An M4A of AAC frames: the frames in the mdat, the moov saying where and what", "[engine][m4a]")
{
    const auto s    = stream();
    const auto file = mp4writer::m4a(s);
    REQUIRE(file);
    const auto& data = *file;

    const auto top = boxesIn(data, 0, data.size());
    REQUIRE(top);
    REQUIRE(top->size() == 3);
    CHECK(std::memcmp((*top)[0].type, "ftyp", 4) == 0);
    CHECK(std::memcmp(data.data() + 8, "M4A ", 4) == 0);
    CHECK(std::memcmp((*top)[1].type, "mdat", 4) == 0);
    CHECK(std::memcmp((*top)[2].type, "moov", 4) == 0);

    // The frames, one after another, where the chunk offset says.
    const auto& mdat = (*top)[1];
    CHECK(mdat.end - mdat.body == 760);
    const auto stco = find(data, { "moov", "trak", "mdia", "minf", "stbl", "stco" });
    REQUIRE(stco);
    CHECK(bigEndian(data.data() + stco->body + 4, 4) == 1);
    CHECK(bigEndian(data.data() + stco->body + 8, 4) == mdat.body);
    CHECK(data[mdat.body] == 1);
    CHECK(data[mdat.body + 300] == 2);
    CHECK(data[mdat.end - 1] == 4);

    const auto stsz = find(data, { "moov", "trak", "mdia", "minf", "stbl", "stsz" });
    REQUIRE(stsz);
    CHECK(bigEndian(data.data() + stsz->body + 8, 4) == 4);
    CHECK(bigEndian(data.data() + stsz->body + 12, 4) == 300);
    CHECK(bigEndian(data.data() + stsz->body + 24, 4) == 10);

    // 4096 samples in the media; played from past the priming, for as long
    // as the audio was.
    const auto mdhd = find(data, { "moov", "trak", "mdia", "mdhd" });
    REQUIRE(mdhd);
    CHECK(bigEndian(data.data() + mdhd->body + 12, 4) == 44100);
    CHECK(bigEndian(data.data() + mdhd->body + 16, 4) == 4096);
    const auto elst = find(data, { "moov", "trak", "edts", "elst" });
    REQUIRE(elst);
    CHECK(bigEndian(data.data() + elst->body + 8, 4) == 3000);
    CHECK(bigEndian(data.data() + elst->body + 12, 4) == 1024);

    // An mp4a of two channels at 44.1, its esds ending in LC's config.
    const auto esds = find(data, { "moov", "trak", "mdia", "minf", "stbl", "stsd", "mp4a", "esds" });
    REQUIRE(esds);
    const std::uint8_t config[] { 0x05, 0x80, 0x80, 0x80, 0x02, 0x12, 0x10 };
    CHECK(std::search(data.begin() + (std::ptrdiff_t) esds->body, data.begin() + (std::ptrdiff_t) esds->end,
                      std::begin(config), std::end(config))
          != data.begin() + (std::ptrdiff_t) esds->end);

    // And the tags go in as they do for the system's files.
    mp4tags::Tags tags;
    tags.title = "Episode 1";
    const auto tagged = mp4tags::rewrite(data, tags);
    REQUIRE(tagged);
    CHECK(find(*tagged, { "moov", "udta", "meta" }).has_value());
    const std::string title = "Episode 1";
    CHECK(std::search(tagged->begin(), tagged->end(), title.begin(), title.end()) != tagged->end());
}

TEST_CASE("An M4A isn't made of what it can't say", "[engine][m4a]")
{
    auto none = stream();
    none.frames.clear();
    CHECK_FALSE(mp4writer::m4a(none));
    auto odd = stream();
    odd.sampleRate = 44000;
    CHECK_FALSE(mp4writer::m4a(odd));
    auto wide = stream();
    wide.channels = 6;
    CHECK_FALSE(mp4writer::m4a(wide));
}
