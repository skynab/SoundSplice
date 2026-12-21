#include <catch2/catch_test_macros.hpp>

#include <catch2/catch_approx.hpp>

#include <engine/Adm.h>
#include <engine/AdmRead.h>
#include <engine/AdmXml.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

using namespace soundsplice::engine;
using namespace soundsplice::engine::adm;

namespace
{
    using Bytes = std::vector<std::uint8_t>;

    void put(Bytes& out, const char* text) { out.insert(out.end(), text, text + std::strlen(text)); }

    void putLE(Bytes& out, std::uint64_t value, int count)
    {
        for (int i = 0; i < count; ++i)
            out.push_back((std::uint8_t) (value >> (8 * i)));
    }

    std::uint64_t readLE(const Bytes& bytes, std::size_t at, int count)
    {
        std::uint64_t value = 0;
        for (int i = count - 1; i >= 0; --i)
            value = (value << 8) | bytes[at + (std::size_t) i];
        return value;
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

    void apply(Bytes& file, const std::vector<pcmcontainer::Patch>& patches)
    {
        for (const auto& patch : patches)
        {
            if (patch.offset + patch.bytes.size() > file.size())
                file.resize((std::size_t) (patch.offset + patch.bytes.size()));
            std::copy(patch.bytes.begin(), patch.bytes.end(), file.begin() + (std::ptrdiff_t) patch.offset);
        }
    }

    /** A WAVE file as JUCE's writer leaves one - RIFF, or made BW64 with
        its sizes in ds64 - of @p dataBytes bytes of samples. */
    Bytes waveFile(bool bw64, std::size_t dataBytes)
    {
        Bytes file;
        put(file, bw64 ? "BW64" : "RIFF");
        putLE(file, 0, 4); // set below
        put(file, "WAVE");
        put(file, bw64 ? "ds64" : "JUNK");
        putLE(file, 28, 4);
        const auto ds64 = file.size();
        file.insert(file.end(), 28, 0);
        put(file, "fmt ");
        putLE(file, 16, 4);
        putLE(file, 1, 2);
        putLE(file, 2, 2);
        putLE(file, 48000, 4);
        putLE(file, 48000 * 4, 4);
        putLE(file, 4, 2);
        putLE(file, 16, 2);
        put(file, "data");
        putLE(file, bw64 ? 0xffffffffu : dataBytes, 4);
        file.insert(file.end(), dataBytes, 0x5a);

        const auto size = file.size() - 8;
        if (bw64)
        {
            for (int i = 0; i < 4; ++i)
                file[4 + (std::size_t) i] = 0xff;
            for (int i = 0; i < 8; ++i)
            {
                file[ds64 + (std::size_t) i]     = (std::uint8_t) (size >> (8 * i));
                file[ds64 + 8 + (std::size_t) i] = (std::uint8_t) (dataBytes >> (8 * i));
            }
        }
        else
            for (int i = 0; i < 4; ++i)
                file[4 + (std::size_t) i] = (std::uint8_t) (size >> (8 * i));
        return file;
    }

    std::vector<std::uint32_t> speakers(std::initializer_list<std::uint32_t> suffixes)
    {
        std::vector<std::uint32_t> out;
        for (const auto s : suffixes)
            out.push_back(0x00010000u | s);
        return out;
    }
}

TEST_CASE("Each mix layout is BS.2094's pack and speakers, where the mix puts them", "[engine][adm]")
{
    struct Case
    {
        std::uint32_t              mask;
        int                        channels;
        const char*                pack;
        std::vector<std::uint32_t> speakers;
    };
    const Case cases[] {
        { 0x4, 1, "AP_00010001", speakers({ 0x03 }) },
        { 0x3, 2, "AP_00010002", speakers({ 0x01, 0x02 }) },
        { 0x7, 3, "AP_0001000a", speakers({ 0x01, 0x02, 0x03 }) },
        // Quad: no pack of BS.2094's, so one of its own; fronts at 45, rears at 135.
        { 0x33, 4, "AP_00011001", speakers({ 0x26, 0x27, 0x1c, 0x1d }) },
        // 5.x's surrounds at 110.
        { 0x37, 5, "AP_0001000c", speakers({ 0x01, 0x02, 0x03, 0x05, 0x06 }) },
        { 0x3f, 6, "AP_00010003", speakers({ 0x01, 0x02, 0x03, 0x04, 0x05, 0x06 }) },
        // 7.x's rears at 135 and sides at 90, in WAV's order: rears first.
        { 0x637, 7, "AP_00011001", speakers({ 0x01, 0x02, 0x03, 0x1c, 0x1d, 0x0a, 0x0b }) },
        { 0x63f, 8, "AP_0001000f", speakers({ 0x01, 0x02, 0x03, 0x04, 0x1c, 0x1d, 0x0a, 0x0b }) },
        // 5.1.4, its top rears at 110.
        { 0x2d03f, 10, "AP_00010005", speakers({ 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x0d, 0x0f, 0x10, 0x12 }) },
    };
    for (const auto& c : cases)
    {
        INFO(c.mask);
        const auto layout = layoutFor(c.mask, c.channels, 0);
        REQUIRE(layout);
        CHECK(layout->packId == c.pack);
        CHECK(layout->ownPack == (std::string(c.pack) == kOwnPackId));
        CHECK_FALSE(layout->hoa);
        CHECK(layout->channels == c.speakers);
    }

    // AmbiX: BS.2094's SN3D HOA, ACN 0 first.
    const auto first = layoutFor(0, 4, 1);
    REQUIRE(first);
    CHECK(first->packId == "AP_00040001");
    CHECK(first->hoa);
    CHECK(first->channels == std::vector<std::uint32_t> { 0x00040001, 0x00040002, 0x00040003, 0x00040004 });
    const auto third = layoutFor(0, 16, 3);
    REQUIRE(third);
    CHECK(third->packId == "AP_00040003");
    CHECK(third->channels.back() == 0x00040010u);

    // Nothing to say: numbered channels, a mask that isn't that many, HOA
    // that isn't a whole order.
    CHECK_FALSE(layoutFor(0, 6, 0));
    CHECK_FALSE(layoutFor(0x3f, 5, 0));
    CHECK_FALSE(layoutFor(0, 6, 1));
    CHECK_FALSE(layoutFor(0, 9, 1));
}

TEST_CASE("A chna chunk lists a track for each channel, and reads back", "[engine][adm]")
{
    const auto layout = *layoutFor(0x3f, 6, 0);
    const auto body   = chnaBody(layout);
    REQUIRE(body.size() == 4 + 40 * 6);
    CHECK(readLE(body, 0, 2) == 6); // tracks
    CHECK(readLE(body, 2, 2) == 6); // UIDs

    // The fourth: track 4, the LFE's.
    const auto* entry = body.data() + 4 + 40 * 3;
    CHECK(entry[0] == 4);
    CHECK(std::string(reinterpret_cast<const char*>(entry) + 2, 12) == "ATU_00000004");
    CHECK(std::string(reinterpret_cast<const char*>(entry) + 14, 14) == "AT_00010004_01");
    CHECK(std::string(reinterpret_cast<const char*>(entry) + 28, 11) == "AP_00010003");
    CHECK(entry[39] == 0);

    const auto tracks = parseChna(body.data(), body.size());
    REQUIRE(tracks);
    REQUIRE(tracks->size() == 6);
    CHECK((*tracks)[3].index == 4);
    CHECK((*tracks)[3].trackFormat == "at_00010004_01");
    CHECK((*tracks)[3].pack == "ap_00010003");
    CHECK_FALSE(parseChna(body.data(), body.size() - 1));
}

TEST_CASE("A chna says what a file's channels are for, in WAV's order", "[engine][adm]")
{
    // Every layout written reads back as the speakers it was for.
    for (const auto& [mask, channels] : std::vector<std::pair<std::uint32_t, int>> {
             { 0x3, 2 }, { 0x7, 3 }, { 0x33, 4 }, { 0x37, 5 }, { 0x3f, 6 }, { 0x637, 7 }, { 0x63f, 8 }, { 0x2d03f, 10 } })
    {
        INFO(mask);
        const auto body   = chnaBody(*layoutFor(mask, channels, 0));
        const auto tracks = parseChna(body.data(), body.size());
        REQUIRE(tracks);
        CHECK(statedBy(*tracks, channels) == layouttags::Stated { mask, 0 });
    }
    const auto ambix  = chnaBody(*layoutFor(0, 9, 2));
    const auto hoa    = parseChna(ambix.data(), ambix.size());
    REQUIRE(hoa);
    CHECK(statedBy(*hoa, 9) == layouttags::Stated { 0, 2 });

    // The tracks may be listed in any order; it's their indices that count.
    auto shuffled = *parseChna(chnaBody(*layoutFor(0x3f, 6, 0)).data(), 4 + 40 * 6);
    std::reverse(shuffled.begin(), shuffled.end());
    CHECK(statedBy(shuffled, 6) == layouttags::Stated { 0x3f, 0 });

    const auto track = [](int index, const char* format) { return Track { index, format, "ap_00011001" }; };
    // A 7.1 whose sides come before its rears would need its channels moved.
    CHECK_FALSE(statedBy({ track(1, "at_00010001_01"), track(2, "at_00010002_01"), track(3, "at_00010003_01"),
                           track(4, "at_00010004_01"), track(5, "at_0001000a_01"), track(6, "at_0001000b_01"),
                           track(7, "at_0001001c_01"), track(8, "at_0001001d_01") },
                         8));
    // Objects, N3D, a speaker WAV has no bit for, a track missing or twice: nothing.
    CHECK_FALSE(statedBy({ track(1, "at_00031001_01"), track(2, "at_00031002_01"), track(3, "at_00031003_01") }, 3));
    CHECK_FALSE(statedBy({ track(1, "at_00040101_01"), track(2, "at_00040102_01"), track(3, "at_00040103_01"),
                           track(4, "at_00040104_01") },
                         4));
    CHECK_FALSE(statedBy({ track(1, "at_00010001_01"), track(2, "at_00010002_01"), track(3, "at_00010013_01") }, 3));
    CHECK_FALSE(statedBy({ track(1, "at_00010001_01"), track(1, "at_00010002_01"), track(3, "at_00010003_01") }, 3));
    CHECK_FALSE(statedBy({ track(1, "at_00010001_01"), track(2, "at_00010002_01") }, 3));
}

TEST_CASE("The axml names its object's pack and every track, and defines a pack of its own", "[engine][adm]")
{
    const auto five = axml(*layoutFor(0x3f, 6, 0), "Bed & \"Room\"", "", 48000, 24);
    CHECK(five.find("<audioPackFormatIDRef>AP_00010003</audioPackFormatIDRef>") != std::string::npos);
    CHECK(five.find("<audioTrackUIDRef>ATU_00000006</audioTrackUIDRef>") != std::string::npos);
    CHECK(five.find("<audioTrackFormatIDRef>AT_00010004_01</audioTrackFormatIDRef>") != std::string::npos);
    CHECK(five.find("sampleRate=\"48000\" bitDepth=\"24\"") != std::string::npos);
    CHECK(five.find("audioProgrammeName=\"Bed &amp; &quot;Room&quot;\"") != std::string::npos);
    CHECK(five.find("<audioPackFormat ") == std::string::npos); // BS.2094's own, not defined here

    const auto quad = axml(*layoutFor(0x33, 4, 0), "", "Quad", 44100, 16);
    CHECK(quad.find("audioProgrammeName=\"Mix\"") != std::string::npos);
    CHECK(quad.find("<audioPackFormat audioPackFormatID=\"AP_00011001\" audioPackFormatName=\"Quad\" typeLabel=\"0001\"")
          != std::string::npos);
    CHECK(quad.find("<audioChannelFormatIDRef>AC_00010026</audioChannelFormatIDRef>") != std::string::npos);
    CHECK(quad.find("<audioChannelFormatIDRef>AC_0001001d</audioChannelFormatIDRef>") != std::string::npos);
}

TEST_CASE("ADM's chunks go on the end of a RIFF or a BW64, its size grown to hold them", "[engine][adm]")
{
    const std::vector<std::pair<std::string, Bytes>> chunks { { "chna", { 1, 2, 3 } }, { "axml", { 'x', 'm', 'l', '!' } } };

    for (const bool bw64 : { false, true })
    {
        INFO(bw64);
        auto       file     = waveFile(bw64, 400);
        const auto original = file;
        const auto patches  = appendPatches(readerOf(file), file.size(), chunks);
        REQUIRE(patches);
        apply(file, *patches);

        // chna's three bytes padded to four, then axml: 8 + 4 + 8 + 4 more.
        REQUIRE(file.size() == original.size() + 24);
        CHECK(std::equal(original.begin() + 12, original.end(), file.begin() + 12) == ! bw64); // a BW64's ds64 changed
        const auto size = bw64 ? readLE(file, 20, 8) : readLE(file, 4, 4);
        CHECK(size == file.size() - 8);
        CHECK(waveChunk(readerOf(file), file.size(), "chna") == Bytes { 1, 2, 3 });
        CHECK(waveChunk(readerOf(file), file.size(), "axml") == Bytes { 'x', 'm', 'l', '!' });

        // Once is all.
        CHECK_FALSE(appendPatches(readerOf(file), file.size(), chunks));
    }

    // One whose size isn't where it ends, or that isn't a WAVE file, is left alone.
    auto cut = waveFile(false, 400);
    cut.resize(cut.size() - 2);
    CHECK_FALSE(appendPatches(readerOf(cut), cut.size(), chunks));
    const Bytes aiff { 'F', 'O', 'R', 'M', 4, 0, 0, 0, 'A', 'I', 'F', 'F' };
    CHECK_FALSE(appendPatches(readerOf(aiff), aiff.size(), chunks));
    CHECK_FALSE(waveChunk(readerOf(aiff), aiff.size(), "chna"));
}

TEST_CASE("The axml reader takes ADM as tools write it", "[engine][adm][axml]")
{
    const auto doc = xml::parse("\xef\xbb\xbf<?xml version=\"1.0\"?>\n<!-- a comment -->\n"
                                "<adm:ebuCoreMain xmlns:adm=\"urn:x\"><adm:audioObject adm:audioObjectID='AO_1001' "
                                "audioObjectName=\"Drums &amp; &quot;Bass&quot; &#233;\">"
                                "<audioTrackUIDRef> ATU_00000001 </audioTrackUIDRef><!-- in the middle -->"
                                "<note><![CDATA[a < b]]></note><empty/></adm:audioObject></adm:ebuCoreMain>");
    REQUIRE(doc);
    CHECK(doc->name == "ebuCoreMain");
    const auto* object = doc->first("audioObject");
    REQUIRE(object != nullptr);
    CHECK(*object->attribute("audioObjectID") == "AO_1001");
    CHECK(*object->attribute("audioObjectName") == "Drums & \"Bass\" \xc3\xa9");
    CHECK(object->first("audioTrackUIDRef")->trimmed() == "ATU_00000001");
    CHECK(object->first("note")->text == "a < b");
    CHECK(object->first("empty") != nullptr);
    CHECK(object->all("audioTrackUIDRef").size() == 1);

    CHECK_FALSE(xml::parse("<a><b></a>"));
    CHECK_FALSE(xml::parse("<a attr=unquoted/>"));
    CHECK_FALSE(xml::parse(""));
}

TEST_CASE("ADM times are written to the hundred-thousandth and read either way BS.2076 has them", "[engine][adm][axml]")
{
    CHECK(timeText(0.0) == "00:00:00.00000");
    CHECK(timeText(3725.123456) == "01:02:05.12346");
    CHECK(*detail::parseTime("01:02:05.12346") == Catch::Approx(3725.12346));
    CHECK(*detail::parseTime("00:00:01.24000S48000") == Catch::Approx(1.5)); // 24000 of 48000
    CHECK_FALSE(detail::parseTime("5.0"));
}

TEST_CASE("Objects go after the bed in a file's chna and axml, and read back where they are", "[engine][adm][objects]")
{
    // A 5.1 bed, then a mono object that turns from 30 degrees left to 90
    // right, and a still stereo one.
    const auto bed = *layoutFor(0x3f, 6, 0);
    Object     turning { "Voice & Echo", { { { 0.0, 1.0, 30.0, 0.0, 1.0 }, { 1.0, 1.0, -90.0, 10.0, 0.8 } } } };
    Object     wide { "Pad", { { { 0.0, 0.0, 45.0, 0.0, 1.0 } }, { { 0.0, 0.0, -45.0, 0.0, 1.0 } } } };
    const std::vector<Object> objects { turning, wide };

    const auto chna = chnaBody(bed, objects);
    REQUIRE(chna.size() == 4 + 40 * 9);
    const auto tracks = parseChna(chna.data(), chna.size());
    REQUIRE(tracks);
    CHECK((*tracks)[6].trackFormat == "at_00031001_01");
    CHECK((*tracks)[6].pack == "ap_00031001");
    CHECK((*tracks)[8].pack == "ap_00031002");
    CHECK((*tracks)[8].uid == "atu_00000009");

    const auto text = axml(bed, "Mix", "", 48000, 24, objects);
    CHECK(text.find("<audioObjectIDRef>AO_1002</audioObjectIDRef>") != std::string::npos);
    CHECK(text.find("typeDefinition=\"Objects\"") != std::string::npos);
    CHECK(text.find("audioObjectName=\"Voice &amp; Echo\"") != std::string::npos);
    CHECK(text.find("rtime=\"00:00:01.00000\" duration=\"00:00:01.00000\"") != std::string::npos);
    CHECK(text.find("<audioTrackFormat audioTrackFormatID=\"AT_00031003_01\"") != std::string::npos);
    REQUIRE(xml::parse(text));

    const auto reading = read(*tracks, text, 9);
    REQUIRE(reading);
    for (int ch = 0; ch < 6; ++ch)
        CHECK(reading->channels[(size_t) ch].kind == Meaning::Kind::Speaker);
    CHECK(reading->channels[6] == Meaning { Meaning::Kind::Object, -1, -1, true, 0 });
    CHECK(reading->channels[8].object == 1);
    REQUIRE(reading->objects.size() == 2);
    CHECK(reading->objects[0].name == "Voice & Echo");
    CHECK(reading->objectChannels[1] == std::vector<int> { 7, 8 });
    REQUIRE(reading->objects[0].channels.size() == 1);
    const auto& blocks = reading->objects[0].channels[0];
    REQUIRE(blocks.size() == 2);
    CHECK(blocks[1].start == Catch::Approx(1.0));
    CHECK(blocks[1].duration == Catch::Approx(1.0));
    CHECK(blocks[1].azimuth == Catch::Approx(-90.0));
    CHECK(blocks[1].elevation == Catch::Approx(10.0));
    CHECK(blocks[1].distance == Catch::Approx(0.8));
    CHECK(reading->objects[1].channels[1][0].azimuth == Catch::Approx(-45.0));

    // With objects among them, its channels aren't speakers; its bed is.
    CHECK_FALSE(statedBy(*reading));
    const auto [mask, channels] = bedOf(*reading);
    CHECK(mask == 0x3fu);
    CHECK(channels == std::vector<int> { 0, 1, 2, 3, 4, 5 });
}

TEST_CASE("A file's own speakers are read from its axml: by label, by where they are, and its LFE by its filter", "[engine][adm][axml]")
{
    // Four channels of a pack of its own, as another tool might write them:
    // a label, a URN label, a position, and an LFE known by its low-pass.
    const std::string text = R"(<?xml version="1.0"?>
<ebuCoreMain><coreMetadata><format><audioFormatExtended>
  <audioChannelFormat audioChannelFormatID="AC_00011001" typeDefinition="DirectSpeakers">
    <audioBlockFormat audioBlockFormatID="AB_00011001_00000001"><speakerLabel>M+030</speakerLabel></audioBlockFormat>
  </audioChannelFormat>
  <audioChannelFormat audioChannelFormatID="AC_00011002" typeLabel="0001">
    <audioBlockFormat><speakerLabel>urn:itu:bs:2051:0:speaker:M-030</speakerLabel></audioBlockFormat>
  </audioChannelFormat>
  <audioChannelFormat audioChannelFormatID="AC_00011003" typeDefinition="DirectSpeakers">
    <audioBlockFormat><position coordinate="azimuth">1.5</position><position coordinate="elevation">0</position></audioBlockFormat>
  </audioChannelFormat>
  <audioChannelFormat audioChannelFormatID="AC_00011004" typeDefinition="DirectSpeakers">
    <frequency typeDefinition="lowPass">120</frequency>
    <audioBlockFormat><speakerLabel>SUB</speakerLabel></audioBlockFormat>
  </audioChannelFormat>
  <audioStreamFormat audioStreamFormatID="AS_00011001"><audioChannelFormatIDRef>AC_00011001</audioChannelFormatIDRef></audioStreamFormat>
  <audioTrackFormat audioTrackFormatID="AT_00011001_01"><audioStreamFormatIDRef>AS_00011001</audioStreamFormatIDRef></audioTrackFormat>
  <audioStreamFormat audioStreamFormatID="AS_00011002"><audioChannelFormatIDRef>AC_00011002</audioChannelFormatIDRef></audioStreamFormat>
  <audioTrackFormat audioTrackFormatID="AT_00011002_01"><audioStreamFormatIDRef>AS_00011002</audioStreamFormatIDRef></audioTrackFormat>
</audioFormatExtended></format></coreMetadata></ebuCoreMain>)";

    // Two through track formats, two named by their channel formats, as
    // BS.2076-2 allows.
    const std::vector<Track> tracks { { 1, "at_00011001_01", "ap_00011001", "atu_00000001" },
                                      { 2, "at_00011002_01", "ap_00011001", "atu_00000002" },
                                      { 3, "ac_00011003_00", "ap_00011001", "atu_00000003" },
                                      { 4, "ac_00011004_00", "ap_00011001", "atu_00000004" } };
    const auto reading = read(tracks, text, 4);
    REQUIRE(reading);
    CHECK(reading->channels[0].bit == 0);
    CHECK(reading->channels[1].bit == 1);
    CHECK(reading->channels[2].bit == 2);
    CHECK(reading->channels[3].bit == 3);
    CHECK(statedBy(*reading) == layouttags::Stated { 0xf, 0 });

    // Common definitions need no axml at all.
    const auto quad = chnaBody(*layoutFor(0x33, 4, 0));
    CHECK(statedBy(*read(*parseChna(quad.data(), quad.size()), "", 4)) == layouttags::Stated { 0x33, 0 });

    // A track that leads nowhere is a channel it can't tell; a chna short of
    // a channel, nothing.
    const auto lost = read({ { 1, "at_00011009_01", "ap_00011001", "" } }, text, 1);
    REQUIRE(lost);
    CHECK(lost->channels[0].kind == Meaning::Kind::Unknown);
    CHECK_FALSE(read({ { 1, "at_00010001_01", "", "" } }, text, 2));
}

TEST_CASE("A file's own HOA is read by order and degree, and only SN3D in ACN order is AmbiX", "[engine][adm][axml]")
{
    std::string text = "<ebuCoreMain>";
    std::vector<Track> tracks;
    for (int acn = 0; acn < 4; ++acn)
    {
        const int  order = acn == 0 ? 0 : 1, degree = acn == 0 ? 0 : (acn == 1 ? -1 : acn == 2 ? 0 : 1);
        const auto id    = "AC_0004100" + std::to_string(acn + 1);
        text += "<audioChannelFormat audioChannelFormatID=\"" + id + "\" typeDefinition=\"HOA\"><audioBlockFormat><order>"
              + std::to_string(order) + "</order><degree>" + std::to_string(degree) + "</degree></audioBlockFormat></audioChannelFormat>";
        tracks.push_back({ acn + 1, "ac_0004100" + std::to_string(acn + 1) + "_00", "ap_00041001", "" });
    }
    text += "</ebuCoreMain>";

    const auto ambix = read(tracks, text, 4);
    REQUIRE(ambix);
    CHECK(ambix->channels[3].acn == 3);
    CHECK(statedBy(*ambix) == layouttags::Stated { 0, 1 });

    // N3D, said in the pack, isn't.
    const auto n3d = text.substr(0, text.size() - 14)
                   + "<audioPackFormat audioPackFormatID=\"AP_00041001\"><normalization>N3D</normalization>"
                     "<audioChannelFormatIDRef>AC_00041001</audioChannelFormatIDRef></audioPackFormat></ebuCoreMain>";
    const auto other = read(tracks, n3d, 4);
    REQUIRE(other);
    CHECK_FALSE(other->channels[0].sn3d);
    CHECK_FALSE(statedBy(*other));
}
