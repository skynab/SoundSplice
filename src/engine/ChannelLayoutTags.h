#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "engine/PcmContainers.h"

namespace soundsplice::engine
{
/**
    What the formats other than WAV say their channels are for, read and
    written in each one's own terms and given as WAV's channel mask (bit 0
    front left, 1 front right, 2 centre, 3 LFE...; 0 for channels for no
    speaker in particular), as SpeakerLayout.h has it.

      - FLAC: the WAVEFORMATEXTENSIBLE_CHANNEL_MASK Vorbis comment the
        reference encoder writes for channels that aren't FLAC's own for
        their count (flacDefaultMask).
      - AIFF and CAF: Core Audio's AudioChannelLayout, AIFF's CHAN chunk and
        CAF's chan, big-endian in both. Its bitmap's bits are WAV's.

    JUCE-free, on bytes, so each is tested on files built in memory.
*/
namespace layouttags
{
    /** What a file says its channels are for. */
    struct Stated
    {
        std::uint32_t mask      = 0; // the speakers, as WAV's channel mask; 0 for none
        int           ambisonic = 0; // or an ambisonic order: AmbiX (ACN order, SN3D)

        bool operator==(const Stated&) const = default;
    };

    namespace detail
    {
        inline std::uint32_t bigEndian32(const std::uint8_t* bytes)
        {
            return ((std::uint32_t) bytes[0] << 24) | ((std::uint32_t) bytes[1] << 16)
                 | ((std::uint32_t) bytes[2] << 8) | bytes[3];
        }

        inline std::uint32_t littleEndian32(const std::uint8_t* bytes)
        {
            return ((std::uint32_t) bytes[3] << 24) | ((std::uint32_t) bytes[2] << 16)
                 | ((std::uint32_t) bytes[1] << 8) | bytes[0];
        }

        inline void putBigEndian(std::vector<std::uint8_t>& out, std::uint64_t value, int bytes)
        {
            for (int i = bytes - 1; i >= 0; --i)
                out.push_back((std::uint8_t) (value >> (8 * i)));
        }

        inline void putLittleEndian32(std::vector<std::uint8_t>& out, std::uint32_t value)
        {
            for (int i = 0; i < 4; ++i)
                out.push_back((std::uint8_t) (value >> (8 * i)));
        }

        inline int bitCount(std::uint32_t mask)
        {
            int count = 0;
            for (; mask != 0; mask &= mask - 1)
                ++count;
            return count;
        }

        /** The ambisonic order of @p channels channels, (order + 1) squared, or 0. */
        inline int ambisonicOrderOf(int channels)
        {
            for (int order = 1; (order + 1) * (order + 1) <= channels; ++order)
                if ((order + 1) * (order + 1) == channels)
                    return order;
            return 0;
        }
    }

    // ---- FLAC -----------------------------------------------------------

    /** The speakers FLAC takes @p channels channels to be for when a file
        doesn't say (its format's channel assignment): WAV's first ones,
        except seven, which FLAC has as 6.1 - a back centre between the side
        speakers. 0 past eight, more than FLAC holds. */
    inline std::uint32_t flacDefaultMask(int channels) noexcept
    {
        switch (channels)
        {
            case 1:  return 0x4;
            case 2:  return 0x3;
            case 3:  return 0x7;
            case 4:  return 0x33;
            case 5:  return 0x37;
            case 6:  return 0x3f;
            case 7:  return 0x70f;
            case 8:  return 0x63f;
            default: return 0;
        }
    }

    constexpr const char* kFlacMaskKey = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK";

    namespace detail
    {
        struct FlacBlock
        {
            int           type   = 0;
            std::uint64_t start  = 0; // the body
            std::uint64_t length = 0;
        };

        /** A FLAC file's metadata blocks, and where its audio starts after
            them. Nothing if it isn't one. */
        inline std::optional<std::vector<FlacBlock>> flacBlocks(const pcmcontainer::ReadAt& read,
                                                                std::uint64_t fileLength,
                                                                std::uint64_t* audioStart = nullptr)
        {
            std::uint8_t magic[4];
            if (fileLength < 8 || ! read(0, magic, 4) || std::memcmp(magic, "fLaC", 4) != 0)
                return std::nullopt;

            std::vector<FlacBlock> blocks;
            std::uint64_t          at = 4;
            for (bool last = false; ! last;)
            {
                std::uint8_t header[4];
                if (at + 4 > fileLength || ! read(at, header, 4))
                    return std::nullopt;
                last               = (header[0] & 0x80) != 0;
                const auto length  = ((std::uint64_t) header[1] << 16) | ((std::uint64_t) header[2] << 8) | header[3];
                if (at + 4 + length > fileLength)
                    return std::nullopt;
                blocks.push_back({ header[0] & 0x7f, at + 4, length });
                at += 4 + length;
            }
            if (audioStart != nullptr)
                *audioStart = at;
            return blocks;
        }

        /** A VORBIS_COMMENT block's body as its vendor and its comments. */
        struct VorbisComments
        {
            std::string              vendor;
            std::vector<std::string> comments;
        };

        inline std::optional<VorbisComments> parseVorbisComments(const std::uint8_t* body, std::size_t size)
        {
            VorbisComments out;
            std::size_t    at   = 0;
            const auto     take = [&](std::string& into)
            {
                if (at + 4 > size)
                    return false;
                const auto length = littleEndian32(body + at);
                at += 4;
                if (length > size - at)
                    return false;
                into.assign(reinterpret_cast<const char*>(body + at), length);
                at += length;
                return true;
            };

            if (! take(out.vendor) || at + 4 > size)
                return std::nullopt;
            const auto count = littleEndian32(body + at);
            at += 4;
            for (std::uint32_t i = 0; i < count; ++i)
                if (! take(out.comments.emplace_back()))
                    return std::nullopt;
            return out;
        }

        inline std::vector<std::uint8_t> vorbisCommentBody(const VorbisComments& c)
        {
            std::vector<std::uint8_t> out;
            putLittleEndian32(out, (std::uint32_t) c.vendor.size());
            out.insert(out.end(), c.vendor.begin(), c.vendor.end());
            putLittleEndian32(out, (std::uint32_t) c.comments.size());
            for (const auto& comment : c.comments)
            {
                putLittleEndian32(out, (std::uint32_t) comment.size());
                out.insert(out.end(), comment.begin(), comment.end());
            }
            return out;
        }

        /** True if @p comment is "@p key=...", the key's case ignored, as
            Vorbis comments' keys are. */
        inline bool hasKey(const std::string& comment, const char* key)
        {
            const auto length = std::strlen(key);
            if (comment.size() <= length || comment[length] != '=')
                return false;
            for (std::size_t i = 0; i < length; ++i)
            {
                const char c = comment[i];
                if ((c >= 'a' && c <= 'z' ? (char) (c - 'a' + 'A') : c) != key[i])
                    return false;
            }
            return true;
        }
    }

    /** The channel mask a FLAC file's Vorbis comments state, if they do:
        "0x63F", as the reference encoder writes it, or a plain number. */
    inline std::optional<std::uint32_t> flacChannelMask(const pcmcontainer::ReadAt& read, std::uint64_t fileLength)
    {
        const auto blocks = detail::flacBlocks(read, fileLength);
        if (! blocks)
            return std::nullopt;

        for (const auto& block : *blocks)
        {
            if (block.type != 4)
                continue;
            std::vector<std::uint8_t> body((std::size_t) block.length);
            if (! body.empty() && ! read(block.start, body.data(), body.size()))
                return std::nullopt;
            const auto parsed = detail::parseVorbisComments(body.data(), body.size());
            if (! parsed)
                return std::nullopt;
            for (const auto& comment : parsed->comments)
            {
                if (! detail::hasKey(comment, kFlacMaskKey))
                    continue;
                const char* value = comment.c_str() + std::strlen(kFlacMaskKey) + 1;
                char*       end   = nullptr;
                const bool  hex   = value[0] == '0' && (value[1] == 'x' || value[1] == 'X');
                const auto  mask  = std::strtoul(hex ? value + 2 : value, &end, hex ? 16 : 10);
                if (end == value || *end != '\0' || mask > 0xffffffffUL)
                    return std::nullopt;
                return (std::uint32_t) mask;
            }
        }
        return std::nullopt;
    }

    /** @p data, a whole FLAC file, with its Vorbis comments saying @p mask:
        the comment replaced if it had one, the others kept, and a
        VORBIS_COMMENT block made after STREAMINFO if it had none. False,
        changing nothing, if it isn't a FLAC file. */
    inline bool setFlacChannelMask(std::vector<std::uint8_t>& data, std::uint32_t mask)
    {
        const pcmcontainer::ReadAt read = [&data](std::uint64_t offset, std::uint8_t* destination, std::size_t count)
        {
            if (offset > data.size() || count > data.size() - offset)
                return false;
            std::memcpy(destination, data.data() + offset, count);
            return true;
        };
        std::uint64_t audioStart = 0;
        const auto    blocks     = detail::flacBlocks(read, data.size(), &audioStart);
        if (! blocks || blocks->empty())
            return false;

        char value[48];
        std::snprintf(value, sizeof value, "%s=0x%04X", kFlacMaskKey, (unsigned) mask);

        std::vector<std::pair<int, std::vector<std::uint8_t>>> kept;
        bool                                                   said = false;
        for (const auto& block : *blocks)
        {
            std::vector<std::uint8_t> body(data.begin() + (std::ptrdiff_t) block.start,
                                           data.begin() + (std::ptrdiff_t) (block.start + block.length));
            if (block.type == 4 && ! said)
            {
                auto comments = detail::parseVorbisComments(body.data(), body.size());
                if (! comments)
                    return false;
                std::erase_if(comments->comments, [](const std::string& c) { return detail::hasKey(c, kFlacMaskKey); });
                comments->comments.emplace_back(value);
                body = detail::vorbisCommentBody(*comments);
                said = true;
            }
            else if (block.type == 4)
                continue; // a second comment block: one is all a file has
            kept.emplace_back(block.type, std::move(body));
        }
        if (! said)
            kept.insert(kept.begin() + 1, { 4, detail::vorbisCommentBody({ "SoundSplice", { value } }) });

        std::vector<std::uint8_t> out { 'f', 'L', 'a', 'C' };
        for (std::size_t i = 0; i < kept.size(); ++i)
        {
            if (kept[i].second.size() >= (1u << 24))
                return false;
            out.push_back((std::uint8_t) ((i + 1 == kept.size() ? 0x80 : 0) | kept[i].first));
            detail::putBigEndian(out, kept[i].second.size(), 3);
            out.insert(out.end(), kept[i].second.begin(), kept[i].second.end());
        }
        out.insert(out.end(), data.begin() + (std::ptrdiff_t) audioStart, data.end());
        data = std::move(out);
        return true;
    }

    // ---- Core Audio's AudioChannelLayout: AIFF and CAF --------------------

    namespace coreaudio
    {
        constexpr std::uint32_t kUseChannelDescriptions = 0;
        constexpr std::uint32_t kUseChannelBitmap       = 1u << 16;
        constexpr std::uint32_t kDiscreteInOrder        = 147u << 16; // | channels
        constexpr std::uint32_t kHoaAcnSn3d             = 190u << 16; // | channels: AmbiX
        constexpr std::uint32_t kLabelDiscrete          = 1u << 16;   // | channel, from 0
        constexpr std::uint32_t kLabelHoaAcn            = 2u << 16;   // | ACN, from 0
    }

    /** An AudioChannelLayout for @p channels channels as @p stated has
        them: a bitmap of their speakers (Core Audio's bits are WAV's),
        DiscreteInOrder for none, HOA_ACN_SN3D for AmbiX. Big-endian, as AIFF
        and CAF hold it. */
    inline std::vector<std::uint8_t> coreAudioLayout(const Stated& stated, int channels)
    {
        std::uint32_t tag    = coreaudio::kUseChannelBitmap;
        std::uint32_t bitmap = stated.mask;
        if (stated.ambisonic > 0 || stated.mask == 0)
        {
            tag    = (stated.ambisonic > 0 ? coreaudio::kHoaAcnSn3d : coreaudio::kDiscreteInOrder) | (std::uint32_t) channels;
            bitmap = 0;
        }

        std::vector<std::uint8_t> out;
        detail::putBigEndian(out, tag, 4);
        detail::putBigEndian(out, bitmap, 4);
        detail::putBigEndian(out, 0, 4); // no channel descriptions
        return out;
    }

    /**
        What an AudioChannelLayout of @p size bytes says @p channels channels
        are for. Nothing for a layout that doesn't say, or whose channels come
        in an order other than WAV's - which would need them moved, as Core
        Audio's 7.1 (sides before rears) and its film orders (centre first)
        would - or that this doesn't know.
    */
    inline std::optional<Stated> parseCoreAudioLayout(const std::uint8_t* body, std::size_t size, int channels)
    {
        if (size < 12 || channels <= 0)
            return std::nullopt;
        const auto tag    = detail::bigEndian32(body);
        const auto bitmap = detail::bigEndian32(body + 4);
        const auto count  = detail::bigEndian32(body + 8);

        if (tag == coreaudio::kUseChannelBitmap)
        {
            if (detail::bitCount(bitmap) != channels)
                return std::nullopt;
            return Stated { bitmap, 0 };
        }

        if (tag == coreaudio::kUseChannelDescriptions)
        {
            // Each a label, flags and three coordinates: 20 bytes.
            if (count != (std::uint32_t) channels || (size - 12) / 20 < count)
                return std::nullopt;
            std::uint32_t mask      = 0;
            bool          discrete  = true;
            bool          ambisonic = detail::ambisonicOrderOf(channels) > 0;
            int           previous  = 0;
            bool          speakers  = true;
            for (int i = 0; i < channels; ++i)
            {
                const auto label = detail::bigEndian32(body + 12 + 20 * (std::size_t) i);
                discrete  = discrete && label == (coreaudio::kLabelDiscrete | (std::uint32_t) i);
                ambisonic = ambisonic && label == (coreaudio::kLabelHoaAcn | (std::uint32_t) i);
                // Left (1) ... top back right (18) are WAV's bits, in WAV's order.
                speakers = speakers && label >= 1 && label <= 18 && (int) label > previous;
                previous = (int) label;
                if (speakers)
                    mask |= 1u << (label - 1);
            }
            if (discrete)
                return Stated {};
            if (ambisonic)
                return Stated { 0, detail::ambisonicOrderOf(channels) };
            if (speakers)
                return Stated { mask, 0 };
            return std::nullopt;
        }

        if ((tag & 0xffff) != (std::uint32_t) channels)
            return std::nullopt;
        switch (tag >> 16)
        {
            case 100: return Stated { 0x4, 0 };  // mono
            case 101: return Stated { 0x3, 0 };  // stereo
            case 108: return Stated { 0x33, 0 }; // quadraphonic: L R Ls Rs
            case 113: return Stated { 0x7, 0 };  // MPEG 3.0 A: L R C
            case 117: return Stated { 0x37, 0 }; // MPEG 5.0 A: L R C Ls Rs
            case 121: return Stated { 0x3f, 0 }; // MPEG 5.1 A: L R C LFE Ls Rs
            case 147: return Stated {};          // discrete, in order
            case 190:                            // HOA, ACN order, SN3D: AmbiX
                if (const int order = detail::ambisonicOrderOf(channels); order > 0)
                    return Stated { 0, order };
                return std::nullopt;
            default:  return std::nullopt;
        }
    }

    /** The body of an AIFF or AIFF-C file's CHAN chunk, if it has one. */
    inline std::optional<std::vector<std::uint8_t>> aiffChannelLayout(const pcmcontainer::ReadAt& read,
                                                                      std::uint64_t fileLength)
    {
        std::uint8_t header[12];
        if (fileLength < 12 || ! read(0, header, sizeof header) || std::memcmp(header, "FORM", 4) != 0
            || (std::memcmp(header + 8, "AIFF", 4) != 0 && std::memcmp(header + 8, "AIFC", 4) != 0))
            return std::nullopt;

        for (std::uint64_t at = 12; at + 8 <= fileLength;)
        {
            std::uint8_t chunk[8];
            if (! read(at, chunk, sizeof chunk))
                return std::nullopt;
            const std::uint64_t size = detail::bigEndian32(chunk + 4);
            if (std::memcmp(chunk, "CHAN", 4) == 0)
            {
                if (size > 65536 || at + 8 + size > fileLength)
                    return std::nullopt;
                std::vector<std::uint8_t> body((std::size_t) size);
                if (! body.empty() && ! read(at + 8, body.data(), body.size()))
                    return std::nullopt;
                return body;
            }
            at += 8 + size + (size & 1);
        }
        return std::nullopt;
    }

    /** What to write over an AIFF file, as JUCE's writer leaves one, to say
        what its channels are for: a CHAN chunk with @p layout (from
        coreAudioLayout) on the end, and its FORM's size grown to hold it.
        Nothing moves. Nothing if it isn't such a file, or says already. */
    inline std::optional<std::vector<pcmcontainer::Patch>> aiffChannelPatches(const pcmcontainer::ReadAt& read,
                                                                              std::uint64_t fileLength,
                                                                              const std::vector<std::uint8_t>& layout)
    {
        std::uint8_t header[12];
        if (fileLength < 12 || (fileLength & 1) != 0 || ! read(0, header, sizeof header)
            || std::memcmp(header, "FORM", 4) != 0
            || (std::memcmp(header + 8, "AIFF", 4) != 0 && std::memcmp(header + 8, "AIFC", 4) != 0)
            || detail::bigEndian32(header + 4) + 8ull != fileLength || aiffChannelLayout(read, fileLength))
            return std::nullopt;

        const std::uint64_t chunkBytes = 8 + layout.size() + (layout.size() & 1);
        if (fileLength - 8 + chunkBytes > 0xffffffffull)
            return std::nullopt;

        pcmcontainer::Patch size { 4, {} };
        detail::putBigEndian(size.bytes, fileLength - 8 + chunkBytes, 4);

        pcmcontainer::Patch chunk { fileLength, { 'C', 'H', 'A', 'N' } };
        detail::putBigEndian(chunk.bytes, layout.size(), 4);
        chunk.bytes.insert(chunk.bytes.end(), layout.begin(), layout.end());
        if (layout.size() & 1)
            chunk.bytes.push_back(0);
        return std::vector<pcmcontainer::Patch> { size, chunk };
    }
}

} // namespace soundsplice::engine
