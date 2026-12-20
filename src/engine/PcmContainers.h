#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <vector>

#include "engine/RawPcm.h"

namespace soundsplice::engine
{
/**
    Headers of the uncompressed file formats JUCE doesn't open: Sony Wave64
    (.w64), RF64 and BW64 under their own extensions, and Apple's Core Audio
    Format (.caf) holding PCM, U-law or A-law.

    Each is a header in front of plain interleaved samples, so parsing one
    comes down to a RawPcmFormat and where the samples are, and the samples are
    then read exactly as Import Raw Data reads them. JUCE-free, reading through
    a callback, so each layout is tested on bytes built in memory.

    Two are written too: Wave64 from the header wave64Header builds, and BW64
    as JUCE's WAV writer leaves a file, with bw64Patches making its header
    BW64's. discreteChannelPatch marks a WAV's channels as speakerless,
    which JUCE's writer can't.
*/
struct PcmContainer
{
    RawPcmFormat  format;
    std::uint64_t dataOffset = 0; // where the first frame starts
    std::uint64_t frames     = 0;

    /** WAVE_FORMAT_EXTENSIBLE's dwChannelMask: a bit per speaker the
        channels are for, in that order (bit 0 front left, 1 front right,
        2 centre, 3 LFE...), 0 for channels that are for no speaker in
        particular. Nothing when the header doesn't say, as a plain
        WAVEFORMATEX doesn't. */
    std::optional<std::uint32_t> channelMask;

    /** A CAF file's chan chunk as it is: Core Audio's AudioChannelLayout,
        which layouttags::parseCoreAudioLayout reads. Empty if it has none. */
    std::vector<std::uint8_t> coreAudioLayout;
};

namespace pcmcontainer
{
    /** Reads @p count bytes at @p offset into @p destination; false if the
        file doesn't have them. */
    using ReadAt = std::function<bool(std::uint64_t offset, std::uint8_t* destination, std::size_t count)>;

    namespace detail
    {
        inline std::uint64_t littleEndian(const std::uint8_t* bytes, int count)
        {
            std::uint64_t value = 0;
            for (int i = count - 1; i >= 0; --i)
                value = (value << 8) | bytes[i];
            return value;
        }

        inline std::uint64_t bigEndian(const std::uint8_t* bytes, int count)
        {
            std::uint64_t value = 0;
            for (int i = 0; i < count; ++i)
                value = (value << 8) | bytes[i];
            return value;
        }

        /** The encoding a WAVE format tag and sample size describe, if it's
            one this reads. 8-bit WAVE PCM is unsigned; everything wider is signed. */
        inline std::optional<RawEncoding> waveEncoding(int tag, int bits)
        {
            if (tag == 1) // PCM
            {
                switch (bits)
                {
                    case 8:  return RawEncoding::Unsigned8;
                    case 16: return RawEncoding::Signed16;
                    case 24: return RawEncoding::Signed24;
                    case 32: return RawEncoding::Signed32;
                    default: return std::nullopt;
                }
            }
            if (tag == 3) // IEEE float
                return bits == 32 ? std::optional(RawEncoding::Float32)
                     : bits == 64 ? std::optional(RawEncoding::Float64) : std::nullopt;
            if (tag == 6 && bits == 8) return RawEncoding::ALaw;
            if (tag == 7 && bits == 8) return RawEncoding::MuLaw;
            return std::nullopt;
        }

        /** A WAVEFORMATEX (and WAVEFORMATEXTENSIBLE) body into @p out, and an
            extensible one's speaker mask into @p mask. */
        inline bool parseWaveFormat(const std::uint8_t* fmt, std::uint64_t size, RawPcmFormat& out,
                                    std::optional<std::uint32_t>* mask = nullptr)
        {
            if (size < 16)
                return false;

            int tag = (int) littleEndian(fmt, 2);
            if (tag == 0xfffe && size >= 26) // extensible: the real tag starts the sub-format GUID
            {
                tag = (int) littleEndian(fmt + 24, 2);
                if (mask != nullptr)
                    *mask = (std::uint32_t) littleEndian(fmt + 20, 4);
            }

            const auto encoding = waveEncoding(tag, (int) littleEndian(fmt + 14, 2));
            if (! encoding)
                return false;

            out.encoding   = *encoding;
            out.bigEndian  = false;
            out.channels   = (int) littleEndian(fmt + 2, 2);
            out.sampleRate = (double) littleEndian(fmt + 4, 4);
            return out.isValid();
        }

        using Guid = std::array<std::uint8_t, 16>;

        /** Wave64's chunk ids: the four RIFF letters followed by the same
            tail on every id but the file's own. */
        inline Guid w64Id(const char* fourcc)
        {
            static constexpr std::uint8_t tail[] { 0xf3, 0xac, 0xd3, 0x11, 0x8c, 0xd1, 0x00, 0xc0, 0x4f, 0x8e, 0xdb, 0x8a };
            Guid id {};
            std::memcpy(id.data(), fourcc, 4);
            std::memcpy(id.data() + 4, tail, sizeof tail);
            return id;
        }

        inline Guid w64RiffId()
        {
            return { 0x72, 0x69, 0x66, 0x66, 0x2e, 0x91, 0xcf, 0x11, 0xa5, 0xd6, 0x28, 0xdb, 0x04, 0xc1, 0x00, 0x00 };
        }

        inline void putLittleEndian(std::vector<std::uint8_t>& out, std::uint64_t value, int count)
        {
            for (int i = 0; i < count; ++i)
                out.push_back((std::uint8_t) (value >> (8 * i)));
        }

        inline void putBytes(std::vector<std::uint8_t>& out, const std::uint8_t* bytes, std::size_t count)
        {
            out.insert(out.end(), bytes, bytes + count);
        }

        inline void putId(std::vector<std::uint8_t>& out, const char* fourcc)
        {
            putBytes(out, reinterpret_cast<const std::uint8_t*>(fourcc), 4);
        }
    }

    /** The header a Wave64 file starts with, holding @p dataBytes bytes of
        interleaved little-endian samples: the file's own chunk, a format
        chunk (WAVEFORMATEX; WAVEFORMATEXTENSIBLE past two channels) and the
        data chunk's header. The samples follow it, then zeros to the 8-byte
        boundary every Wave64 chunk ends on. Its length doesn't depend on
        @p dataBytes, so a writer writes it first and again once it knows.
        8-bit samples are unsigned, as in WAV; @p floating is 32-bit float.
        @p channelMask is the speakers the channels are for (PcmContainer::
        channelMask), 0 for none; mono and stereo files don't say. */
    inline std::vector<std::uint8_t> wave64Header(int channels, double sampleRate, int bits, bool floating,
                                                  std::uint64_t dataBytes, std::uint32_t channelMask = 0)
    {
        const bool          extensible = channels > 2;
        const std::uint64_t fmtBody    = extensible ? 40 : 16;
        const std::uint64_t blockAlign = (std::uint64_t) channels * (std::uint64_t) bits / 8;
        const std::uint64_t padded     = (dataBytes + 7) & ~(std::uint64_t) 7;
        const int           tag        = floating ? 3 : 1;

        std::vector<std::uint8_t> out;
        detail::putBytes(out, detail::w64RiffId().data(), 16);
        detail::putLittleEndian(out, 40 + (24 + fmtBody) + 24 + padded, 8); // the whole file
        detail::putBytes(out, detail::w64Id("wave").data(), 16);

        detail::putBytes(out, detail::w64Id("fmt ").data(), 16);
        detail::putLittleEndian(out, 24 + fmtBody, 8);
        detail::putLittleEndian(out, extensible ? 0xfffe : (std::uint64_t) tag, 2);
        detail::putLittleEndian(out, (std::uint64_t) channels, 2);
        detail::putLittleEndian(out, (std::uint64_t) sampleRate, 4);
        detail::putLittleEndian(out, (std::uint64_t) sampleRate * blockAlign, 4); // bytes a second
        detail::putLittleEndian(out, blockAlign, 2);
        detail::putLittleEndian(out, (std::uint64_t) bits, 2);
        if (extensible)
        {
            // The speaker positions, then the sub-format: PCM's or float's GUID.
            static constexpr std::uint8_t guidTail[] { 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 };
            detail::putLittleEndian(out, 22, 2);
            detail::putLittleEndian(out, (std::uint64_t) bits, 2);
            detail::putLittleEndian(out, channelMask, 4);
            detail::putLittleEndian(out, (std::uint64_t) tag, 4);
            detail::putBytes(out, guidTail, sizeof guidTail);
        }

        detail::putBytes(out, detail::w64Id("data").data(), 16);
        detail::putLittleEndian(out, 24 + dataBytes, 8); // the padding isn't counted
        return out;
    }

    /** Bytes to write at an offset in a file. */
    struct Patch
    {
        std::uint64_t             offset = 0;
        std::vector<std::uint8_t> bytes;
    };

    /** What to write over a RIFF or RF64 WAVE file, as JUCE's WAV writer
        leaves one, to make it BW64 (ITU-R BS.2088): the id made BW64, the
        padding chunk JUCE keeps after the header made the ds64 chunk with the
        real sizes, and the 32-bit sizes set to -1, which says to read those.
        Nothing moves, so a file of any length changes in a few bytes. Nothing
        if the file isn't laid out that way. */
    inline std::optional<std::vector<Patch>> bw64Patches(const ReadAt& read, std::uint64_t fileLength)
    {
        std::uint8_t header[12];
        if (fileLength < 12 || ! read(0, header, sizeof header) || std::memcmp(header + 8, "WAVE", 4) != 0)
            return std::nullopt;
        const bool riff = std::memcmp(header, "RIFF", 4) == 0;
        if (! riff && std::memcmp(header, "RF64", 4) != 0)
            return std::nullopt;

        std::uint64_t junkSize = 0, dataSize64 = 0, dataAt = 0, dataSize = 0, blockAlign = 0;
        for (std::uint64_t at = 12; at + 8 <= fileLength;)
        {
            std::uint8_t chunk[8];
            if (! read(at, chunk, sizeof chunk))
                return std::nullopt;
            const auto size = detail::littleEndian(chunk + 4, 4);

            if (at == 12 && std::memcmp(chunk, "JUNK", 4) == 0)
                junkSize = size;
            else if (std::memcmp(chunk, "ds64", 4) == 0)
            {
                std::uint8_t ds64[16];
                if (size < 16 || ! read(at + 8, ds64, sizeof ds64))
                    return std::nullopt;
                dataSize64 = detail::littleEndian(ds64 + 8, 8);
            }
            else if (std::memcmp(chunk, "fmt ", 4) == 0)
            {
                std::uint8_t fmt[16];
                if (size < 16 || ! read(at + 8, fmt, sizeof fmt))
                    return std::nullopt;
                blockAlign = detail::littleEndian(fmt + 12, 2);
            }
            else if (std::memcmp(chunk, "data", 4) == 0)
            {
                dataAt   = at;
                dataSize = size == 0xffffffffu ? dataSize64 : size;
                break;
            }
            at += 8 + size + (size & 1);
        }
        if (dataAt == 0 || blockAlign == 0)
            return std::nullopt;

        std::vector<Patch> patches;
        Patch              id { 0, {} };
        detail::putId(id.bytes, "BW64");
        detail::putLittleEndian(id.bytes, 0xffffffffu, 4);
        patches.push_back(std::move(id));

        if (riff)
        {
            // The padding chunk becomes ds64, and what it has left over stays
            // padding. An RF64 file has its ds64 already.
            constexpr std::uint64_t ds64Body = 28;
            if (junkSize != ds64Body && junkSize < ds64Body + 8)
                return std::nullopt;

            Patch ds64 { 12, {} };
            detail::putId(ds64.bytes, "ds64");
            detail::putLittleEndian(ds64.bytes, ds64Body, 4);
            detail::putLittleEndian(ds64.bytes, fileLength - 8, 8);           // the file's size
            detail::putLittleEndian(ds64.bytes, dataSize, 8);                 // the samples'
            detail::putLittleEndian(ds64.bytes, dataSize / blockAlign, 8);    // frames
            detail::putLittleEndian(ds64.bytes, 0, 4);                        // no table of other sizes
            if (junkSize > ds64Body)
            {
                detail::putId(ds64.bytes, "JUNK");
                detail::putLittleEndian(ds64.bytes, junkSize - ds64Body - 8, 4);
            }
            patches.push_back(std::move(ds64));
        }

        Patch data { dataAt + 4, {} };
        detail::putLittleEndian(data.bytes, 0xffffffffu, 4);
        patches.push_back(std::move(data));
        return patches;
    }

    /** What to write over a RIFF WAVE file of more than two channels, as
        JUCE's WAV writer leaves one with no speaker positions, to say its
        channels are for no speaker in particular: WAVE_FORMAT_EXTENSIBLE with
        a mask of 0. Written as a plain WAVEFORMATEX, a reader takes them for
        the first speakers in WAV's order (six channels for 5.1), and six
        microphones would come back as a centre, an LFE and surrounds.

        JUCE pads its header so that it's the same length either way: the
        padding chunk before a 16-byte format chunk is 24 bytes longer than
        before a 40-byte one, so the two become the other two in place.
        Nothing if the file isn't laid out that way, or already says (an
        RF64 file is always extensible). */
    inline std::optional<Patch> discreteChannelPatch(const ReadAt& read, std::uint64_t fileLength)
    {
        constexpr std::uint64_t junkBody = 28 + 24, fmtBody = 16;
        constexpr std::uint64_t length   = 12 + 8 + junkBody + 8 + fmtBody;

        std::uint8_t header[length];
        if (fileLength < length || ! read(0, header, sizeof header))
            return std::nullopt;
        if (std::memcmp(header, "RIFF", 4) != 0 || std::memcmp(header + 8, "WAVE", 4) != 0
            || std::memcmp(header + 12, "JUNK", 4) != 0 || detail::littleEndian(header + 16, 4) != junkBody)
            return std::nullopt;

        const std::uint8_t* fmt = header + 12 + 8 + junkBody;
        if (std::memcmp(fmt, "fmt ", 4) != 0 || detail::littleEndian(fmt + 4, 4) != fmtBody)
            return std::nullopt;
        const std::uint8_t* body = fmt + 8;
        const auto tag      = detail::littleEndian(body, 2);
        const auto channels = detail::littleEndian(body + 2, 2);
        const auto bits     = detail::littleEndian(body + 14, 2);
        if ((tag != 1 && tag != 3) || channels <= 2)
            return std::nullopt;

        Patch patch { 12, {} };
        detail::putId(patch.bytes, "JUNK");
        detail::putLittleEndian(patch.bytes, junkBody - 24, 4);
        patch.bytes.resize(patch.bytes.size() + (std::size_t) (junkBody - 24), 0);

        static constexpr std::uint8_t guidTail[] { 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 };
        detail::putId(patch.bytes, "fmt ");
        detail::putLittleEndian(patch.bytes, 40, 4);
        detail::putLittleEndian(patch.bytes, 0xfffe, 2);
        detail::putBytes(patch.bytes, body + 2, 14); // channels, rate, bytes a second, block size, bits
        detail::putLittleEndian(patch.bytes, 22, 2);
        detail::putLittleEndian(patch.bytes, bits, 2);
        detail::putLittleEndian(patch.bytes, 0, 4); // no speakers
        detail::putLittleEndian(patch.bytes, tag, 4);
        detail::putBytes(patch.bytes, guidTail, sizeof guidTail);
        return patch;
    }

    /** A Sony Wave64 file: GUID chunk ids, 64-bit sizes that count the
        24-byte chunk header, and chunks padded to 8 bytes. */
    inline std::optional<PcmContainer> parseWave64(const ReadAt& read, std::uint64_t fileLength)
    {
        std::uint8_t header[40];
        if (fileLength < 40 || ! read(0, header, sizeof header))
            return std::nullopt;
        if (std::memcmp(header, detail::w64RiffId().data(), 16) != 0
            || std::memcmp(header + 24, detail::w64Id("wave").data(), 16) != 0)
            return std::nullopt;

        PcmContainer out;
        bool         haveFormat = false;

        for (std::uint64_t at = 40; at + 24 <= fileLength;)
        {
            std::uint8_t chunk[24];
            if (! read(at, chunk, sizeof chunk))
                return std::nullopt;

            const auto size = detail::littleEndian(chunk + 16, 8);
            if (size < 24)
                return std::nullopt;
            const auto body = size - 24;

            if (std::memcmp(chunk, detail::w64Id("fmt ").data(), 16) == 0)
            {
                std::uint8_t fmt[40] {};
                const auto   wanted = (std::size_t) std::min<std::uint64_t>(body, sizeof fmt);
                if (! read(at + 24, fmt, wanted) || ! detail::parseWaveFormat(fmt, wanted, out.format, &out.channelMask))
                    return std::nullopt;
                haveFormat = true;
            }
            else if (std::memcmp(chunk, detail::w64Id("data").data(), 16) == 0)
            {
                if (! haveFormat)
                    return std::nullopt;
                const auto available = std::min<std::uint64_t>(body, fileLength - (at + 24));
                out.dataOffset       = at + 24;
                out.frames           = available / (std::uint64_t) out.format.frameBytes();
                return out;
            }

            at += (size + 7) & ~(std::uint64_t) 7;
        }
        return std::nullopt;
    }

    /** An RF64 or BW64 file: RIFF with its sizes, which don't fit in 32 bits,
        moved into a ds64 chunk. JUCE reads RF64 in a .wav; this is for the
        files named for what they are, and for BW64, which it doesn't know. */
    inline std::optional<PcmContainer> parseRf64(const ReadAt& read, std::uint64_t fileLength)
    {
        std::uint8_t header[12];
        if (fileLength < 12 || ! read(0, header, sizeof header))
            return std::nullopt;
        const bool riff = std::memcmp(header, "RIFF", 4) == 0;
        if ((! riff && std::memcmp(header, "RF64", 4) != 0 && std::memcmp(header, "BW64", 4) != 0)
            || std::memcmp(header + 8, "WAVE", 4) != 0)
            return std::nullopt;

        PcmContainer  out;
        bool          haveFormat = false;
        std::uint64_t dataSize64 = 0;

        for (std::uint64_t at = 12; at + 8 <= fileLength;)
        {
            std::uint8_t chunk[8];
            if (! read(at, chunk, sizeof chunk))
                return std::nullopt;
            const auto size = detail::littleEndian(chunk + 4, 4);

            if (std::memcmp(chunk, "ds64", 4) == 0)
            {
                std::uint8_t ds64[16];
                if (size < 16 || ! read(at + 8, ds64, sizeof ds64))
                    return std::nullopt;
                dataSize64 = detail::littleEndian(ds64 + 8, 8);
            }
            else if (std::memcmp(chunk, "fmt ", 4) == 0)
            {
                std::uint8_t fmt[40] {};
                const auto   wanted = (std::size_t) std::min<std::uint64_t>(size, sizeof fmt);
                if (! read(at + 8, fmt, wanted) || ! detail::parseWaveFormat(fmt, wanted, out.format, &out.channelMask))
                    return std::nullopt;
                haveFormat = true;
            }
            else if (std::memcmp(chunk, "data", 4) == 0)
            {
                if (! haveFormat)
                    return std::nullopt;
                const auto body      = size == 0xffffffffu ? dataSize64 : size;
                const auto available = std::min<std::uint64_t>(body, fileLength - (at + 8));
                out.dataOffset       = at + 8;
                out.frames           = available / (std::uint64_t) out.format.frameBytes();
                return out;
            }

            at += 8 + size + (size & 1);
        }
        return std::nullopt;
    }

    /** A Core Audio Format file holding linear PCM, U-law or A-law. Compressed
        contents (AAC, ALAC) aren't read. */
    inline std::optional<PcmContainer> parseCaf(const ReadAt& read, std::uint64_t fileLength)
    {
        std::uint8_t header[8];
        if (fileLength < 8 || ! read(0, header, sizeof header) || std::memcmp(header, "caff", 4) != 0
            || detail::bigEndian(header + 4, 2) != 1)
            return std::nullopt;

        PcmContainer out;
        bool         haveFormat = false;

        for (std::uint64_t at = 8; at + 12 <= fileLength;)
        {
            std::uint8_t chunk[12];
            if (! read(at, chunk, sizeof chunk))
                return std::nullopt;
            const auto size = (std::int64_t) detail::bigEndian(chunk + 4, 8);

            if (std::memcmp(chunk, "desc", 4) == 0)
            {
                std::uint8_t desc[32];
                if (size < 32 || ! read(at + 12, desc, sizeof desc))
                    return std::nullopt;

                double rate = 0.0;
                const auto rateBits = detail::bigEndian(desc, 8);
                std::memcpy(&rate, &rateBits, sizeof rate);

                const auto flags    = detail::bigEndian(desc + 12, 4);
                const auto bytes    = detail::bigEndian(desc + 16, 4); // per packet
                const auto packet   = detail::bigEndian(desc + 20, 4); // frames per packet
                const int  channels = (int) detail::bigEndian(desc + 24, 4);
                const int  bits     = (int) detail::bigEndian(desc + 28, 4);
                const bool isFloat  = (flags & 1) != 0;

                std::optional<RawEncoding> encoding;
                if (std::memcmp(desc + 8, "lpcm", 4) == 0 && packet == 1)
                {
                    if (isFloat)
                        encoding = bits == 32 ? std::optional(RawEncoding::Float32)
                                 : bits == 64 ? std::optional(RawEncoding::Float64) : std::nullopt;
                    else
                        encoding = bits == 8  ? std::optional(RawEncoding::Signed8)
                                 : bits == 16 ? std::optional(RawEncoding::Signed16)
                                 : bits == 24 ? std::optional(RawEncoding::Signed24)
                                 : bits == 32 ? std::optional(RawEncoding::Signed32) : std::nullopt;
                }
                else if (std::memcmp(desc + 8, "ulaw", 4) == 0)
                    encoding = RawEncoding::MuLaw;
                else if (std::memcmp(desc + 8, "alaw", 4) == 0)
                    encoding = RawEncoding::ALaw;

                if (! encoding)
                    return std::nullopt;

                out.format.encoding   = *encoding;
                out.format.bigEndian  = (flags & 2) == 0;
                out.format.channels   = channels;
                out.format.sampleRate = rate;
                if (! out.format.isValid() || bytes != (std::uint64_t) out.format.frameBytes())
                    return std::nullopt;
                haveFormat = true;
            }
            else if (std::memcmp(chunk, "chan", 4) == 0 && size >= 12 && size <= 65536)
            {
                out.coreAudioLayout.resize((std::size_t) size);
                if (! read(at + 12, out.coreAudioLayout.data(), out.coreAudioLayout.size()))
                    out.coreAudioLayout.clear();
            }
            else if (std::memcmp(chunk, "data", 4) == 0)
            {
                // Four bytes of edit count, then the samples; a size of -1
                // means the data runs to the end of the file.
                if (! haveFormat || at + 16 > fileLength)
                    return std::nullopt;
                const auto start     = at + 16;
                const auto available = size < 4 ? fileLength - start
                                                : std::min<std::uint64_t>((std::uint64_t) size - 4, fileLength - start);
                out.dataOffset = start;
                out.frames     = available / (std::uint64_t) out.format.frameBytes();
                return out;
            }

            if (size < 0)
                return std::nullopt;
            at += 12 + (std::uint64_t) size;
        }
        return std::nullopt;
    }
}

} // namespace soundsplice::engine
