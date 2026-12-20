#include <catch2/catch_test_macros.hpp>

#include <engine/Mp4Tags.h>

#include <string>
#include <vector>

using namespace soundsplice::engine;
using namespace soundsplice::engine::mp4tags::detail;

namespace
{
    constexpr std::uint32_t kAudioBytes = 32;

    Bytes audioBytes()
    {
        Bytes audio;
        for (std::uint32_t i = 0; i < kAudioBytes; ++i)
            audio.push_back((std::uint8_t) (0x40 + i));
        return audio;
    }

    /** A moov as Media Foundation writes one: ten seconds at a timescale of
        1000, one sound track whose one chunk is at @p audioOffset, and a
        udta with an empty list and Microsoft's Xtra. */
    Bytes moovWith(std::uint32_t audioOffset)
    {
        Bytes mvhd;
        putBigEndian(mvhd, 0, 8);
        putBigEndian(mvhd, 1000, 4);  // timescale
        putBigEndian(mvhd, 10000, 4); // ten seconds
        putBigEndian(mvhd, 0x10000, 4);
        putBigEndian(mvhd, 0x0100, 2);
        mvhd.resize(mvhd.size() + 10 + 36 + 24, 0);
        putBigEndian(mvhd, 2, 4); // next track ID

        Bytes tkhd;
        putBigEndian(tkhd, 0, 8);
        putBigEndian(tkhd, 1, 4); // track 1
        tkhd.resize(80, 0);

        Bytes hdlr;
        putBigEndian(hdlr, 0, 4);
        putBytes(hdlr, "soun", 4);
        putBigEndian(hdlr, 0, 12);
        hdlr.push_back(0);

        Bytes stco;
        putBigEndian(stco, 1, 4);
        putBigEndian(stco, audioOffset, 4);
        Bytes empty(4, 0);
        const auto stbl = box("stbl", join({ fullBox("stsd", 0, 0, empty), fullBox("stts", 0, 0, empty),
                                             fullBox("stsc", 0, 0, empty), fullBox("stsz", 0, 0, Bytes(8, 0)),
                                             fullBox("stco", 0, 0, stco) }));
        const auto trak = box("trak", join({ fullBox("tkhd", 0, 1, tkhd),
                                             box("mdia", join({ fullBox("mdhd", 0, 0, Bytes(20, 0)), fullBox("hdlr", 0, 0, hdlr),
                                                                box("minf", join({ fullBox("smhd", 0, 0, Bytes(4, 0)), stbl })) })) }));

        Bytes metaHandler;
        putBigEndian(metaHandler, 0, 4);
        putBytes(metaHandler, "mdirappl", 8);
        putBigEndian(metaHandler, 0, 8);
        metaHandler.push_back(0);
        const auto udta = box("udta", join({ fullBox("meta", 0, 0, join({ fullBox("hdlr", 0, 0, metaHandler), box("ilst", {}) })),
                                             box("Xtra", {}) }));
        return box("moov", join({ fullBox("mvhd", 0, 0, mvhd), trak, udta }));
    }

    Bytes ftyp()
    {
        Bytes brands;
        putBytes(brands, "M4A ", 4);
        putBigEndian(brands, 0, 4);
        putBytes(brands, "M4A mp42isom", 12);
        return box("ftyp", brands);
    }

    /** An M4A with its moov after the audio, as Media Foundation writes it,
        or before it. */
    Bytes m4a(bool moovFirst)
    {
        const auto head = ftyp();
        const auto mdat = box("mdat", audioBytes());
        if (! moovFirst)
            return join({ head, mdat, moovWith((std::uint32_t) head.size() + 8) });
        const auto moovSize = moovWith(0).size();
        return join({ head, moovWith((std::uint32_t) (head.size() + moovSize + 8)), mdat });
    }

    /** The box at @p path under @p within (whole file if none), stepping
        into meta past its version and flags. */
    std::optional<Found> find(const Bytes& data, std::vector<std::string> path)
    {
        std::uint64_t from = 0, to = data.size();
        std::optional<Found> at;
        for (const auto& type : path)
        {
            const auto boxes = boxesIn(data, from, to);
            if (! boxes)
                return std::nullopt;
            at.reset();
            for (const auto& b : *boxes)
                if (std::string(b.type, 4) == type)
                {
                    at = b;
                    break;
                }
            if (! at)
                return std::nullopt;
            from = at->body + (type == "meta" ? 4 : 0);
            to   = at->end;
        }
        return at;
    }

    std::vector<Found> all(const Bytes& data, const Found& in, const char* type)
    {
        std::vector<Found> found;
        if (const auto boxes = boxesIn(data, in.body, in.end))
            for (const auto& b : *boxes)
                if (is(b, type))
                    found.push_back(b);
        return found;
    }

    /** The text in an ilst item's data box, and its type. */
    std::pair<std::uint32_t, std::string> itemValue(const Bytes& data, const char* type)
    {
        const auto item = find(data, { "moov", "udta", "meta", "ilst", type, "data" });
        if (! item)
            return { 0xffffffffu, {} };
        return { (std::uint32_t) bigEndian(data.data() + item->body, 4),
                 std::string((const char*) data.data() + item->body + 8, (size_t) (item->end - item->body - 8)) };
    }

    /** The first chunk offset of the track whose handler is @p handler. */
    std::uint64_t chunkOffsetOf(const Bytes& data, const char* handler)
    {
        const auto moov = find(data, { "moov" });
        for (const auto& trak : all(data, *moov, "trak"))
            if (handlerOf(data, trak) == handler)
            {
                const auto mdia = all(data, trak, "mdia").at(0);
                const auto minf = all(data, mdia, "minf").at(0);
                const auto stbl = all(data, minf, "stbl").at(0);
                const auto stco = all(data, stbl, "stco").at(0);
                return bigEndian(data.data() + stco.body + 8, 4);
            }
        return 0;
    }

    bool audioAt(const Bytes& data, std::uint64_t offset)
    {
        const auto audio = audioBytes();
        return offset + audio.size() <= data.size() && std::equal(audio.begin(), audio.end(), data.begin() + (std::ptrdiff_t) offset);
    }
}

TEST_CASE("Tags go into an M4A's list as iTunes writes them", "[engine][mp4]")
{
    const auto file = m4a(false);
    REQUIRE(audioAt(file, chunkOffsetOf(file, "soun")));

    mp4tags::Tags tags;
    tags.title  = "Episode 12 \xe2\x80\x94 Rain"; // with an em dash
    tags.artist = "The Show";
    tags.album  = "Season 2";
    tags.year   = "2026";
    tags.track  = "3/12";
    tags.cover  = { 0xff, 0xd8, 0xff, 0xe0, 1, 2, 3 };

    const auto tagged = mp4tags::rewrite(file, tags);
    REQUIRE(tagged);

    CHECK(itemValue(*tagged, "\xa9nam") == std::pair<std::uint32_t, std::string> { 1, tags.title });
    CHECK(itemValue(*tagged, "\xa9" "ART").second == "The Show");
    CHECK(itemValue(*tagged, "\xa9" "alb").second == "Season 2");
    CHECK(itemValue(*tagged, "\xa9" "day").second == "2026");
    CHECK(itemValue(*tagged, "\xa9too").second == "SoundSplice");
    CHECK(itemValue(*tagged, "\xa9gen").first == 0xffffffffu); // none given, none written
    CHECK(itemValue(*tagged, "trkn") == std::pair<std::uint32_t, std::string> { 0, std::string("\0\0\0\x03\0\x0c\0\0", 8) });
    CHECK(itemValue(*tagged, "covr") == std::pair<std::uint32_t, std::string> { 13, std::string(tags.cover.begin(), tags.cover.end()) });

    // Microsoft's Xtra is kept, the audio is untouched and its offset still
    // finds it, and there are no chapters.
    CHECK(find(*tagged, { "moov", "udta", "Xtra" }));
    CHECK(audioAt(*tagged, chunkOffsetOf(*tagged, "soun")));
    CHECK(chunkOffsetOf(*tagged, "soun") == chunkOffsetOf(file, "soun"));
    CHECK_FALSE(find(*tagged, { "moov", "udta", "chpl" }));
    CHECK(chunkOffsetOf(*tagged, "text") == 0);

    // Tagged again, it's the new tags, once.
    mp4tags::Tags other;
    other.title = "Other";
    const auto again = mp4tags::rewrite(*tagged, other);
    REQUIRE(again);
    CHECK(itemValue(*again, "\xa9nam").second == "Other");
    CHECK(itemValue(*again, "\xa9" "ART").first == 0xffffffffu);
    const auto udta = find(*again, { "moov", "udta" });
    CHECK(all(*again, *udta, "meta").size() == 1);
}

TEST_CASE("Chapters go in as Nero's list and as a chapter track", "[engine][mp4]")
{
    const auto file = m4a(false);

    mp4tags::Tags tags;
    tags.chapters = { { 4.0, "The middle" }, { 0.5, "Intro" }, { 25.0, "After the end" } };
    const auto tagged = mp4tags::rewrite(file, tags);
    REQUIRE(tagged);

    // Nero's: in order, inside the audio, the first from the start.
    const auto chpl = find(*tagged, { "moov", "udta", "chpl" });
    REQUIRE(chpl);
    const auto* body = tagged->data() + chpl->body;
    CHECK(body[0] == 1);  // version
    CHECK(body[8] == 2);  // two chapters
    CHECK(bigEndian(body + 9, 8) == 0);
    CHECK(body[17] == 5);
    CHECK(std::string((const char*) body + 18, 5) == "Intro");
    CHECK(bigEndian(body + 23, 8) == 40000000); // 4 s in 100 ns
    CHECK(std::string((const char*) body + 32, body[31]) == "The middle");

    // The chapter track: track 2, pointed to by the sound track, its titles
    // where its offset says, four seconds and six.
    const auto moov = find(*tagged, { "moov" });
    const auto mvhd = find(*tagged, { "moov", "mvhd" });
    CHECK(bigEndian(tagged->data() + mvhd->body + 96, 4) == 3); // the next free track
    const auto traks = all(*tagged, *moov, "trak");
    REQUIRE(traks.size() == 2);
    CHECK(trackIdOf(*tagged, traks[1]) == 2);
    CHECK(handlerOf(*tagged, traks[1]) == "text");
    const auto chap = find(*tagged, { "moov", "trak", "tref", "chap" });
    REQUIRE(chap);
    CHECK(bigEndian(tagged->data() + chap->body, 4) == 2);

    const auto titles = chunkOffsetOf(*tagged, "text");
    REQUIRE(titles + 2 + 5 + 2 + 10 <= tagged->size());
    CHECK(bigEndian(tagged->data() + titles, 2) == 5);
    CHECK(std::string((const char*) tagged->data() + titles + 2, 5) == "Intro");
    CHECK(bigEndian(tagged->data() + titles + 7, 2) == 10);
    CHECK(std::string((const char*) tagged->data() + titles + 9, 10) == "The middle");

    const auto mdia = all(*tagged, traks[1], "mdia").at(0);
    const auto stbl = all(*tagged, all(*tagged, mdia, "minf").at(0), "stbl").at(0);
    const auto stts = all(*tagged, stbl, "stts").at(0);
    const auto* times = tagged->data() + stts.body;
    CHECK(bigEndian(times + 4, 4) == 2);
    CHECK(bigEndian(times + 12, 4) == 4000);
    CHECK(bigEndian(times + 20, 4) == 6000);

    // And the audio is where it was.
    CHECK(audioAt(*tagged, chunkOffsetOf(*tagged, "soun")));

    // A file with a chapter track of its own isn't rebuilt.
    CHECK_FALSE(mp4tags::rewrite(*tagged, tags));
}

TEST_CASE("A file with its moov first keeps its audio where its offsets say", "[engine][mp4]")
{
    const auto file = m4a(true);
    REQUIRE(audioAt(file, chunkOffsetOf(file, "soun")));

    mp4tags::Tags tags;
    tags.title    = "Streamed";
    tags.cover    = Bytes(300, 0x7f);
    tags.coverIsPng = true;
    tags.chapters = { { 0.0, "One" }, { 5.0, "Two" } };
    const auto tagged = mp4tags::rewrite(file, tags);
    REQUIRE(tagged);

    // The moov grew, so the audio after it moved, and its offset with it.
    CHECK(chunkOffsetOf(*tagged, "soun") > chunkOffsetOf(file, "soun"));
    CHECK(audioAt(*tagged, chunkOffsetOf(*tagged, "soun")));
    CHECK(itemValue(*tagged, "covr").first == 14);

    const auto titles = chunkOffsetOf(*tagged, "text");
    CHECK(std::string((const char*) tagged->data() + titles + 2, 3) == "One");
}

TEST_CASE("What isn't an MP4 it can rebuild is left alone", "[engine][mp4]")
{
    mp4tags::Tags tags;
    tags.title = "x";

    CHECK_FALSE(mp4tags::rewrite(Bytes(64, 0x42), tags));
    CHECK_FALSE(mp4tags::rewrite(join({ ftyp(), box("mdat", audioBytes()) }), tags)); // no moov

    auto cut = m4a(false);
    cut.resize(cut.size() - 3); // the moov runs past the end
    CHECK_FALSE(mp4tags::rewrite(cut, tags));

    // No sound track.
    const auto video = join({ ftyp(), box("moov", fullBox("mvhd", 0, 0, Bytes(100, 0))) });
    CHECK_FALSE(mp4tags::rewrite(video, tags));
}
