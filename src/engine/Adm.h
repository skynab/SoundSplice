#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "engine/ChannelLayoutTags.h"

namespace soundsplice::engine
{
/**
    BW64's Audio Definition Model metadata (ITU-R BS.2076, carried as BS.2088
    has it): a chna chunk saying which ADM track each of the file's channels
    is, and an axml chunk with the programme, content and object that play
    them. Every speaker, and every pack but two, is one of ITU-R BS.2094's
    common definitions, which a reader knows without the file defining them;
    quad and 7.0, which BS.2094 has no pack for, get a pack of their own made
    of its speakers. AmbiX is BS.2094's HOA, SN3D in ACN order.

    Each channel is the speaker the mix puts it at (speakers::ringAngles): a
    5.1's surrounds at 110 degrees, a 7.1's rears and a quad's at 135, a
    quad's fronts at 45. The IDs are as BS.2094 writes them, hex in lower
    case (AP_0001000a).

    JUCE-free, on bytes, as ChannelLayoutTags.h is.
*/
namespace adm
{
    /** A file's channels as ADM has them. Each channel is the number BS.2094's
        channel, stream and track formats for it share: 0x00010003 is the front
        centre's AC_00010003, AS_00010003 and AT_00010003_01. */
    struct Layout
    {
        std::string                packId;          // AP_00010003, or AP_00011001 for a pack of its own
        std::string                packName;        // BS.2094's; empty for one of its own
        bool                       ownPack = false; // defined in the axml rather than BS.2094
        bool                       hoa     = false;
        std::vector<std::uint32_t> channels;        // in the file's order
    };

    /** Where an object is for one stretch of time - an audioBlockFormat: from
        @p start seconds for @p duration (0: to the end of the file), at
        @p azimuth degrees (ADM's: 0 ahead, positive to the left), @p elevation
        degrees up, and @p distance (0 to 1). */
    struct ObjectBlock
    {
        double start     = 0.0;
        double duration  = 0.0;
        double azimuth   = 0.0;
        double elevation = 0.0;
        double distance  = 1.0;

        bool operator==(const ObjectBlock&) const = default;
    };

    /** An object (an audioObject of an Objects pack): its name, and for each
        of its channels - one, or a stereo source's two - where it is over
        time, in order. Its channels follow the bed's in the file, in the
        order the objects are given. */
    struct Object
    {
        std::string                           name;
        std::vector<std::vector<ObjectBlock>> channels;

        bool operator==(const Object&) const = default;
    };

    namespace detail
    {
        inline std::string hex8(std::uint32_t value)
        {
            char text[16];
            std::snprintf(text, sizeof text, "%08x", (unsigned) value);
            return text;
        }

        inline std::string lower(std::string text)
        {
            for (auto& c : text)
                c = (char) std::tolower((unsigned char) c);
            return text;
        }

        struct CommonPack
        {
            const char*                id;
            const char*                name;
            std::vector<std::uint32_t> channels; // the suffixes, any order
        };

        /** BS.2094's DirectSpeakers packs a layout here can be. */
        inline const std::vector<CommonPack>& commonPacks()
        {
            static const std::vector<CommonPack> packs {
                { "AP_00010001", "urn:itu:bs:775:3:pack:mono_(0+1+0)", { 0x03 } },
                { "AP_00010002", "urn:itu:bs:2051:0:pack:stereo_(0+2+0)", { 0x01, 0x02 } },
                { "AP_0001000a", "urn:itu:bs:775:3:pack:3.0_(0+3+0)", { 0x01, 0x02, 0x03 } },
                { "AP_0001000b", "urn:itu:bs:775:3:pack:4.0_(0+4+0)", { 0x01, 0x02, 0x03, 0x09 } },
                { "AP_0001000c", "urn:itu:bs:2051:0:pack:5.0_(0+5+0)", { 0x01, 0x02, 0x03, 0x05, 0x06 } },
                { "AP_00010003", "urn:itu:bs:2051:0:pack:5.1_(0+5+0)", { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06 } },
                { "AP_0001000d", "6.1_(0+6+0)", { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x09 } },
                { "AP_0001000f", "7.1back_(0+7+0)", { 0x01, 0x02, 0x03, 0x04, 0x0a, 0x0b, 0x1c, 0x1d } },
                { "AP_00010004", "urn:itu:bs:2051:0:pack:7.1top_(2+5+0)", { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x0d, 0x0f } },
                { "AP_00010005", "urn:itu:bs:2051:0:pack:9.1_5.1.4_(4+5+0)",
                  { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x0d, 0x0f, 0x10, 0x12 } },
            };
            return packs;
        }

        /** The BS.2094 speaker WAV's channel-mask bit @p bit is, in a layout
            with a centre or not and side speakers or not; 0 for one ADM has
            no speaker for. */
        inline std::uint32_t speakerFor(int bit, bool stereo, bool centre, bool sides)
        {
            const bool wideRears = sides || ! centre; // at 135, as a 7.1's and a quad's are
            switch (bit)
            {
                case 0:  return stereo || centre ? 0x01 : 0x26; // front left, at 30 or 45
                case 1:  return stereo || centre ? 0x02 : 0x27;
                case 2:  return 0x03; // front centre
                case 3:  return 0x04; // LFE
                case 4:  return wideRears ? 0x1c : 0x05; // back left, at 135 or 110
                case 5:  return wideRears ? 0x1d : 0x06;
                case 6:  return 0x07; // front left of centre
                case 7:  return 0x08;
                case 8:  return 0x09; // back centre
                case 9:  return 0x0a; // side left
                case 10: return 0x0b;
                case 11: return 0x0c; // top centre
                case 12: return 0x0d; // top front left
                case 13: return 0x0e;
                case 14: return 0x0f;
                case 15: return 0x10; // top back left: 5.1.4's, at 110
                case 16: return 0x11;
                case 17: return 0x12;
                default: return 0;
            }
        }

        /** The WAV channel-mask bit BS.2094's speaker @p suffix is, or -1. */
        inline int bitFor(std::uint32_t suffix)
        {
            switch (suffix)
            {
                case 0x01: case 0x26: return 0;
                case 0x02: case 0x27: return 1;
                case 0x03: return 2;
                case 0x04: return 3;
                case 0x05: case 0x1c: return 4;
                case 0x06: case 0x1d: return 5;
                case 0x07: return 6;
                case 0x08: return 7;
                case 0x09: return 8;
                case 0x0a: return 9;
                case 0x0b: return 10;
                case 0x0c: return 11;
                case 0x0d: return 12;
                case 0x0e: return 13;
                case 0x0f: return 14;
                case 0x10: case 0x1e: return 15;
                case 0x11: return 16;
                case 0x12: case 0x1f: return 17;
                default:   return -1;
            }
        }

        inline std::string escaped(const std::string& text)
        {
            std::string out;
            for (const char c : text)
            {
                switch (c)
                {
                    case '&':  out += "&amp;"; break;
                    case '<':  out += "&lt;"; break;
                    case '>':  out += "&gt;"; break;
                    case '"':  out += "&quot;"; break;
                    case '\'': out += "&apos;"; break;
                    default:   out += c; break;
                }
            }
            return out;
        }
    }

    constexpr const char* kOwnPackId = "AP_00011001";

    /** The ID of channel @p channel's track format: AT_00010003_01. */
    inline std::string trackFormatId(std::uint32_t channel) { return "AT_" + detail::hex8(channel) + "_01"; }

    /** Its channel format's: AC_00010003. */
    inline std::string channelFormatId(std::uint32_t channel) { return "AC_" + detail::hex8(channel); }

    /** The track UID of the file's @p index'th channel, from 0: ATU_00000001. */
    inline std::string trackUid(int index) { return "ATU_" + detail::hex8((std::uint32_t) index + 1); }

    /** The channel formats of the objects' channels, numbered across them all
        from 0: 0x00031001, the first of the IDs a file defines for itself. */
    inline std::uint32_t objectChannel(int index) { return 0x00031001u + (std::uint32_t) index; }

    /** Object @p index's pack, from 0: AP_00031001. */
    inline std::string objectPackId(int index) { return "AP_" + detail::hex8(0x00031001u + (std::uint32_t) index); }

    /** Object @p index's audioObject, from 0, after the bed's AO_1001. */
    inline std::string objectId(int index)
    {
        char text[16];
        std::snprintf(text, sizeof text, "AO_%04x", 0x1002 + index);
        return text;
    }

    /** @p seconds as ADM writes a time: hh:mm:ss.zzzzz. */
    inline std::string timeText(double seconds)
    {
        seconds            = (std::max)(0.0, seconds); // parenthesised: Windows' max macro
        const auto hundred = (long long) std::llround(seconds * 100000.0); // 10 us
        char       text[32];
        std::snprintf(text, sizeof text, "%02lld:%02lld:%02lld.%05lld", hundred / 360000000LL,
                      (hundred / 6000000LL) % 60, (hundred / 100000LL) % 60, hundred % 100000LL);
        return text;
    }

    /**
        The ADM layout of @p channels channels for @p mask's speakers (WAV's
        channel mask, in its order), or, @p ambisonic above 0, AmbiX of that
        order. Nothing for channels for no speaker in particular, which ADM
        has no way to say short of objects, or for a mask that isn't
        @p channels speakers.
    */
    inline std::optional<Layout> layoutFor(std::uint32_t mask, int channels, int ambisonic)
    {
        Layout layout;
        if (ambisonic > 0)
        {
            if (ambisonic > 6 || (ambisonic + 1) * (ambisonic + 1) != channels)
                return std::nullopt;
            layout.hoa      = true;
            layout.packId   = "AP_0004000" + std::to_string(ambisonic);
            layout.packName = "3D_order" + std::to_string(ambisonic) + "_SN3D_ACN";
            for (int acn = 0; acn < channels; ++acn)
                layout.channels.push_back(0x00040001u + (std::uint32_t) acn);
            return layout;
        }

        if (mask == 0 || layouttags::detail::bitCount(mask) != channels)
            return std::nullopt;
        const bool stereo = mask == 0x3;
        const bool centre = (mask & 0x4) != 0;
        const bool sides  = (mask & 0x600) != 0;
        for (int bit = 0; bit < 18; ++bit)
            if ((mask >> bit) & 1u)
            {
                const auto speaker = detail::speakerFor(bit, stereo, centre, sides);
                if (speaker == 0)
                    return std::nullopt;
                layout.channels.push_back(0x00010000u | speaker);
            }
        if ((mask >> 18) != 0)
            return std::nullopt;

        auto sorted = layout.channels;
        std::sort(sorted.begin(), sorted.end());
        for (const auto& pack : detail::commonPacks())
        {
            auto theirs = pack.channels;
            for (auto& c : theirs)
                c |= 0x00010000u;
            std::sort(theirs.begin(), theirs.end());
            if (theirs == sorted)
            {
                layout.packId   = pack.id;
                layout.packName = pack.name;
                return layout;
            }
        }
        layout.packId  = kOwnPackId;
        layout.ownPack = true;
        return layout;
    }

    /** The chna chunk's body: a track for each channel, its UID, its track
        format and its pack - the bed's, then each of @p objects' channels.
        40 bytes a track, after the two counts. */
    inline std::vector<std::uint8_t> chnaBody(const Layout& layout, const std::vector<Object>& objects = {})
    {
        // (track format, pack) for every channel of the file, in order.
        std::vector<std::pair<std::uint32_t, std::string>> tracks;
        for (const auto channel : layout.channels)
            tracks.emplace_back(channel, layout.packId);
        int objectChannels = 0;
        for (int o = 0; o < (int) objects.size(); ++o)
            for (std::size_t c = 0; c < objects[(std::size_t) o].channels.size(); ++c)
                tracks.emplace_back(objectChannel(objectChannels++), objectPackId(o));

        std::vector<std::uint8_t> out;
        const auto count = (std::uint16_t) tracks.size();
        for (int i = 0; i < 2; ++i) // tracks, then UIDs: one each
        {
            out.push_back((std::uint8_t) count);
            out.push_back((std::uint8_t) (count >> 8));
        }
        for (int i = 0; i < (int) tracks.size(); ++i)
        {
            const auto index = (std::uint16_t) (i + 1);
            out.push_back((std::uint8_t) index);
            out.push_back((std::uint8_t) (index >> 8));
            for (const auto& [text, length] : { std::pair { trackUid(i), 12 },
                                                std::pair { trackFormatId(tracks[(std::size_t) i].first), 14 },
                                                std::pair { tracks[(std::size_t) i].second, 11 } })
            {
                auto field = text;
                field.resize((std::size_t) length, '\0');
                out.insert(out.end(), field.begin(), field.end());
            }
            out.push_back(0); // padding
        }
        return out;
    }

    /** The axml chunk's body: one programme of one content, named @p name,
        of one object playing the bed's tracks as @p layout's pack - that
        pack defined, if it's one of its own, as @p ownPackName, of BS.2094's
        speakers - and then each of @p objects, its channels' positions over
        time as their block formats say, with the stream and track formats
        their PCM needs. */
    inline std::string axml(const Layout& layout, const std::string& name, const std::string& ownPackName,
                            int sampleRate, int bitDepth, const std::vector<Object>& objects = {})
    {
        const auto title = detail::escaped(name.empty() ? std::string("Mix") : name);
        std::string x;
        x += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        x += "<ebuCoreMain xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns=\"urn:ebu:metadata-schema:ebuCore_2016\""
             " schema=\"EBU_CORE_20161222.xsd\" xml:lang=\"en\">\n";
        x += "  <coreMetadata>\n    <format>\n      <audioFormatExtended>\n";
        x += "        <audioProgramme audioProgrammeID=\"APR_1001\" audioProgrammeName=\"" + title + "\">\n";
        x += "          <audioContentIDRef>ACO_1001</audioContentIDRef>\n        </audioProgramme>\n";
        x += "        <audioContent audioContentID=\"ACO_1001\" audioContentName=\"" + title + "\">\n";
        x += "          <audioObjectIDRef>AO_1001</audioObjectIDRef>\n";
        for (int o = 0; o < (int) objects.size(); ++o)
            x += "          <audioObjectIDRef>" + objectId(o) + "</audioObjectIDRef>\n";
        x += "        </audioContent>\n";
        x += "        <audioObject audioObjectID=\"AO_1001\" audioObjectName=\"" + title + "\">\n";
        x += "          <audioPackFormatIDRef>" + layout.packId + "</audioPackFormatIDRef>\n";
        for (int i = 0; i < (int) layout.channels.size(); ++i)
            x += "          <audioTrackUIDRef>" + trackUid(i) + "</audioTrackUIDRef>\n";
        x += "        </audioObject>\n";
        if (layout.ownPack)
        {
            x += "        <audioPackFormat audioPackFormatID=\"" + layout.packId + "\" audioPackFormatName=\""
               + detail::escaped(ownPackName) + "\" typeLabel=\"0001\" typeDefinition=\"DirectSpeakers\">\n";
            for (const auto channel : layout.channels)
                x += "          <audioChannelFormatIDRef>" + channelFormatId(channel) + "</audioChannelFormatIDRef>\n";
            x += "        </audioPackFormat>\n";
        }
        const auto trackUidText = [&](int i, std::uint32_t channel, const std::string& pack)
        {
            x += "        <audioTrackUID UID=\"" + trackUid(i) + "\" sampleRate=\"" + std::to_string(sampleRate)
               + "\" bitDepth=\"" + std::to_string(bitDepth) + "\">\n";
            x += "          <audioTrackFormatIDRef>" + trackFormatId(channel) + "</audioTrackFormatIDRef>\n";
            x += "          <audioPackFormatIDRef>" + pack + "</audioPackFormatIDRef>\n";
            x += "        </audioTrackUID>\n";
        };
        for (int i = 0; i < (int) layout.channels.size(); ++i)
            trackUidText(i, layout.channels[(std::size_t) i], layout.packId);

        // The objects: each its audioObject and pack, each channel of it its
        // channel format of block formats, and the stream and track formats
        // that carry it as PCM.
        int next = (int) layout.channels.size(); // the file's channel, from 0
        int made = 0;                            // object channels so far
        for (int o = 0; o < (int) objects.size(); ++o)
        {
            const auto& object = objects[(std::size_t) o];
            const auto  label  = detail::escaped(object.name.empty() ? "Object " + std::to_string(o + 1) : object.name);
            const auto  pack   = objectPackId(o);

            x += "        <audioObject audioObjectID=\"" + objectId(o) + "\" audioObjectName=\"" + label + "\">\n";
            x += "          <audioPackFormatIDRef>" + pack + "</audioPackFormatIDRef>\n";
            for (std::size_t c = 0; c < object.channels.size(); ++c)
                x += "          <audioTrackUIDRef>" + trackUid(next + (int) c) + "</audioTrackUIDRef>\n";
            x += "        </audioObject>\n";

            x += "        <audioPackFormat audioPackFormatID=\"" + pack + "\" audioPackFormatName=\"" + label
               + "\" typeLabel=\"0003\" typeDefinition=\"Objects\">\n";
            for (std::size_t c = 0; c < object.channels.size(); ++c)
                x += "          <audioChannelFormatIDRef>" + channelFormatId(objectChannel(made + (int) c))
                   + "</audioChannelFormatIDRef>\n";
            x += "        </audioPackFormat>\n";

            for (std::size_t c = 0; c < object.channels.size(); ++c)
            {
                const auto channel = objectChannel(made);
                const auto suffix  = detail::hex8(channel);
                const auto named   = object.channels.size() > 1 ? label + (c == 0 ? " L" : " R") : label;
                x += "        <audioChannelFormat audioChannelFormatID=\"" + channelFormatId(channel)
                   + "\" audioChannelFormatName=\"" + named + "\" typeLabel=\"0003\" typeDefinition=\"Objects\">\n";
                const auto& blocks = object.channels[c];
                for (std::size_t b = 0; b < blocks.size(); ++b)
                {
                    const auto& block = blocks[b];
                    char        id[40];
                    std::snprintf(id, sizeof id, "AB_%s_%08x", suffix.c_str(), (unsigned) b + 1);
                    char position[200];
                    std::snprintf(position, sizeof position,
                                  "            <position coordinate=\"azimuth\">%.4f</position>\n"
                                  "            <position coordinate=\"elevation\">%.4f</position>\n"
                                  "            <position coordinate=\"distance\">%.4f</position>\n",
                                  block.azimuth, block.elevation, block.distance);
                    x += std::string("          <audioBlockFormat audioBlockFormatID=\"") + id + "\" rtime=\""
                       + timeText(block.start) + "\"";
                    if (block.duration > 0.0)
                        x += " duration=\"" + timeText(block.duration) + "\"";
                    x += ">\n" + std::string(position) + "          </audioBlockFormat>\n";
                }
                x += "        </audioChannelFormat>\n";

                x += "        <audioStreamFormat audioStreamFormatID=\"AS_" + suffix + "\" audioStreamFormatName=\"PCM_"
                   + named + "\" formatLabel=\"0001\" formatDefinition=\"PCM\">\n";
                x += "          <audioChannelFormatIDRef>" + channelFormatId(channel) + "</audioChannelFormatIDRef>\n";
                x += "          <audioTrackFormatIDRef>" + trackFormatId(channel) + "</audioTrackFormatIDRef>\n";
                x += "        </audioStreamFormat>\n";
                x += "        <audioTrackFormat audioTrackFormatID=\"" + trackFormatId(channel) + "\" audioTrackFormatName=\"PCM_"
                   + named + "\" formatLabel=\"0001\" formatDefinition=\"PCM\">\n";
                x += "          <audioStreamFormatIDRef>AS_" + suffix + "</audioStreamFormatIDRef>\n";
                x += "        </audioTrackFormat>\n";

                trackUidText(next++, channel, pack);
                ++made;
            }
        }
        x += "      </audioFormatExtended>\n    </format>\n  </coreMetadata>\n</ebuCoreMain>\n";
        return x;
    }

    // ---- In a file -------------------------------------------------------

    namespace detail
    {
        /** Calls @p each(id, bodyStart, bodySize) for every chunk of a RIFF,
            RF64 or BW64 WAVE file, after the samples too; the data chunk's
            size from ds64 where its own says to look there. Sets
            @p ds64Body to where ds64's body is, 0 if it has none. False if
            it isn't such a file or a chunk runs past its end. */
        template <typename Each>
        bool forEachChunk(const pcmcontainer::ReadAt& read, std::uint64_t fileLength, Each&& each,
                          std::uint64_t* ds64Body = nullptr)
        {
            std::uint8_t header[12];
            if (fileLength < 12 || ! read(0, header, sizeof header) || std::memcmp(header + 8, "WAVE", 4) != 0
                || (std::memcmp(header, "RIFF", 4) != 0 && std::memcmp(header, "RF64", 4) != 0
                    && std::memcmp(header, "BW64", 4) != 0))
                return false;
            if (ds64Body != nullptr)
                *ds64Body = 0;

            std::uint64_t dataSize64 = 0;
            for (std::uint64_t at = 12; at + 8 <= fileLength;)
            {
                std::uint8_t chunk[8];
                if (! read(at, chunk, sizeof chunk))
                    return false;
                std::uint64_t size = layouttags::detail::littleEndian32(chunk + 4);
                if (std::memcmp(chunk, "ds64", 4) == 0)
                {
                    std::uint8_t ds64[16];
                    if (size < 16 || ! read(at + 8, ds64, sizeof ds64))
                        return false;
                    dataSize64 = (std::uint64_t) layouttags::detail::littleEndian32(ds64 + 8)
                               | (std::uint64_t) layouttags::detail::littleEndian32(ds64 + 12) << 32;
                    if (ds64Body != nullptr)
                        *ds64Body = at + 8;
                }
                if (std::memcmp(chunk, "data", 4) == 0 && size == 0xffffffffu)
                    size = dataSize64;
                if (at + 8 + size > fileLength)
                    return false;
                const std::string id(reinterpret_cast<const char*>(chunk), 4);
                each(id, at + 8, size);
                at += 8 + size + (size & 1);
            }
            return true;
        }
    }

    /** The body of a RIFF, RF64 or BW64 WAVE file's chunk @p id, if it has one. */
    inline std::optional<std::vector<std::uint8_t>> waveChunk(const pcmcontainer::ReadAt& read, std::uint64_t fileLength,
                                                              const char* id, std::uint64_t largest = 1u << 20)
    {
        std::optional<std::pair<std::uint64_t, std::uint64_t>> found;
        if (! detail::forEachChunk(read, fileLength, [&](const std::string& each, std::uint64_t at, std::uint64_t size)
            {
                if (! found && each == id)
                    found = std::pair { at, size };
            }))
            return std::nullopt;
        if (! found || found->second > largest)
            return std::nullopt;
        std::vector<std::uint8_t> body((std::size_t) found->second);
        if (! body.empty() && ! read(found->first, body.data(), body.size()))
            return std::nullopt;
        return body;
    }

    /**
        What to write over a RIFF, RF64 or BW64 WAVE file to put @p chunks
        (id, body) on its end: each chunk, padded to an even length, and the
        file's size - the header's, or ds64's for RF64 and BW64 - grown to hold
        them. Nothing moves. Nothing if it isn't such a file, its size isn't
        where the file ends, or it has a chunk of one of their ids already.
    */
    inline std::optional<std::vector<pcmcontainer::Patch>> appendPatches(
        const pcmcontainer::ReadAt& read, std::uint64_t fileLength,
        const std::vector<std::pair<std::string, std::vector<std::uint8_t>>>& chunks)
    {
        std::uint64_t ds64Body = 0;
        bool          clash    = false;
        if ((fileLength & 1) != 0
            || ! detail::forEachChunk(read, fileLength, [&](const std::string& id, std::uint64_t, std::uint64_t)
                {
                    for (const auto& chunk : chunks)
                        clash = clash || chunk.first == id;
                }, &ds64Body)
            || clash)
            return std::nullopt;

        std::uint8_t header[8];
        if (! read(0, header, sizeof header))
            return std::nullopt;
        const bool riff = std::memcmp(header, "RIFF", 4) == 0;

        std::uint64_t size = 0;
        if (riff)
            size = layouttags::detail::littleEndian32(header + 4);
        else
        {
            std::uint8_t riffSize[8];
            if (ds64Body == 0 || ! read(ds64Body, riffSize, sizeof riffSize))
                return std::nullopt;
            size = (std::uint64_t) layouttags::detail::littleEndian32(riffSize)
                 | (std::uint64_t) layouttags::detail::littleEndian32(riffSize + 4) << 32;
        }
        if (size + 8 != fileLength)
            return std::nullopt;

        pcmcontainer::Patch added { fileLength, {} };
        for (const auto& [id, body] : chunks)
        {
            if (id.size() != 4 || body.size() > 0xffffffffull)
                return std::nullopt;
            added.bytes.insert(added.bytes.end(), id.begin(), id.end());
            for (int i = 0; i < 4; ++i)
                added.bytes.push_back((std::uint8_t) (body.size() >> (8 * i)));
            added.bytes.insert(added.bytes.end(), body.begin(), body.end());
            if (body.size() & 1)
                added.bytes.push_back(0);
        }

        const auto grown = size + added.bytes.size();
        if (riff && grown > 0xffffffffull)
            return std::nullopt;
        pcmcontainer::Patch sizePatch { riff ? 4 : ds64Body, {} };
        for (int i = 0; i < (riff ? 4 : 8); ++i)
            sizePatch.bytes.push_back((std::uint8_t) (grown >> (8 * i)));
        return std::vector<pcmcontainer::Patch> { sizePatch, added };
    }

    /** One track a chna chunk lists: its index (from 1), its track format
        (or, as BS.2076-2 allows, its channel format), its pack and its UID,
        all in lower case. */
    struct Track
    {
        int         index = 0;
        std::string trackFormat;
        std::string pack;
        std::string uid;
    };

    /** The tracks a chna chunk's body lists. Nothing if it's cut short. */
    inline std::optional<std::vector<Track>> parseChna(const std::uint8_t* body, std::size_t size)
    {
        if (size < 4)
            return std::nullopt;
        const int uids = body[2] | (body[3] << 8);
        if ((size - 4) / 40 < (std::size_t) uids)
            return std::nullopt;

        std::vector<Track> tracks;
        for (int i = 0; i < uids; ++i)
        {
            const auto* entry = body + 4 + 40 * (std::size_t) i;
            const auto  text  = [&](std::size_t from, std::size_t length)
            {
                std::string field(reinterpret_cast<const char*>(entry + from), length);
                field.resize(std::strlen(field.c_str()));
                return detail::lower(field);
            };
            tracks.push_back({ entry[0] | (entry[1] << 8), text(14, 14), text(28, 11), text(2, 12) });
        }
        return tracks;
    }

    /**
        What @p tracks, a file's chna, say its @p channels channels are for:
        BS.2094 speakers WAV has a bit for, one track to a channel and in
        WAV's order, or AmbiX's HOA in ACN order. Nothing for anything else -
        objects, speakers out of WAV's order, another HOA normalisation - which
        the file's own header then has to say.
    */
    inline std::optional<layouttags::Stated> statedBy(const std::vector<Track>& tracks, int channels)
    {
        if (channels <= 0 || tracks.size() != (std::size_t) channels)
            return std::nullopt;
        std::vector<const Track*> byIndex((std::size_t) channels, nullptr);
        for (const auto& track : tracks)
        {
            if (track.index < 1 || track.index > channels || byIndex[(std::size_t) track.index - 1] != nullptr)
                return std::nullopt;
            byIndex[(std::size_t) track.index - 1] = &track;
        }

        const auto suffixOf = [](const std::string& trackFormat, std::uint32_t kind) -> std::optional<std::uint32_t>
        {
            // at_0001xxxx_01 for a speaker, at_0004xxxx_01 for HOA
            if (trackFormat.size() != 14 || trackFormat.compare(0, 3, "at_") != 0 || trackFormat.compare(11, 3, "_01") != 0)
                return std::nullopt;
            char* end   = nullptr;
            const auto value = std::strtoul(trackFormat.substr(3, 8).c_str(), &end, 16);
            if (end == nullptr || *end != '\0' || (value >> 16) != kind)
                return std::nullopt;
            return (std::uint32_t) (value & 0xffff);
        };

        // AmbiX: ACN 0, 1, 2... (SN3D's channel formats from 0x00040001)
        const int order = layouttags::detail::ambisonicOrderOf(channels);
        bool      hoa   = order > 0;
        for (int i = 0; i < channels && hoa; ++i)
            hoa = suffixOf(byIndex[(std::size_t) i]->trackFormat, 0x0004) == (std::uint32_t) (i + 1);
        if (hoa)
            return layouttags::Stated { 0, order };

        std::uint32_t mask     = 0;
        int           previous = -1;
        for (int i = 0; i < channels; ++i)
        {
            const auto suffix = suffixOf(byIndex[(std::size_t) i]->trackFormat, 0x0001);
            const int  bit    = suffix ? detail::bitFor(*suffix) : -1;
            if (bit <= previous)
                return std::nullopt;
            mask |= 1u << bit;
            previous = bit;
        }
        return layouttags::Stated { mask, 0 };
    }
}

} // namespace soundsplice::engine
