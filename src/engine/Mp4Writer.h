#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

#include "engine/Mp4Tags.h"

namespace soundsplice::engine
{
/**
    An M4A file (ISO/IEC 14496-12 and -14) around AAC-LC frames that an
    encoder of our own made, where the system's writer isn't there to do it
    (Linux; see audioformats::writeM4aPortable). JUCE-free, on bytes, as
    engine/Mp4Tags.h is, whose box helpers it shares - and whose rewrite then
    puts the tags in, as it does for the system's files.

    ftyp, then the audio in one mdat, then the moov: one sound track of one
    chunk, every frame 1024 samples. An edit list skips the frames' priming,
    the encoder's delay, and ends where the audio did, so a player that reads
    it as the standard has it - Apple's, FFmpeg's, VLC - plays exactly what
    was encoded. (Windows' Media Foundation takes an edit list's start for a
    delay instead, as measured: it plays such a file that much late.)
*/
namespace mp4writer
{
    /** AAC frames as an encoder made them, and what they are. */
    struct AacStream
    {
        int                                    sampleRate   = 44100;
        int                                    channels     = 2;
        int                                    bitrate      = 128000; // bits a second, as asked for
        int                                    encoderDelay = 0;      // samples of priming before the audio
        std::int64_t                           samples      = 0;      // how long the audio itself is
        std::vector<std::vector<std::uint8_t>> frames;
    };

    inline constexpr int kFrameLength = 1024;

    /** MPEG-4's index for @p sampleRate, or nothing for one AAC hasn't one for. */
    inline std::optional<int> sampleRateIndex(int sampleRate)
    {
        static constexpr int rates[] { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
        for (int i = 0; i < (int) std::size(rates); ++i)
            if (rates[i] == sampleRate)
                return i;
        return std::nullopt;
    }

    /** The AudioSpecificConfig of AAC-LC at @p sampleRate in @p channels:
        five bits of object type (2), four of rate index, four of channels,
        then three of nothing. */
    inline std::vector<std::uint8_t> audioSpecificConfig(int sampleRate, int channels)
    {
        const int index = sampleRateIndex(sampleRate).value_or(4);
        const int bits  = (2 << 11) | (index << 7) | ((channels & 0xf) << 3);
        return { (std::uint8_t) (bits >> 8), (std::uint8_t) bits };
    }

    namespace detail
    {
        using mp4tags::detail::Bytes;
        using mp4tags::detail::box;
        using mp4tags::detail::fullBox;
        using mp4tags::detail::join;
        using mp4tags::detail::putBigEndian;

        /** An MPEG-4 descriptor: its tag, its size in the four-byte form
            iTunes writes, and @p body. */
        inline Bytes descriptor(std::uint8_t tag, const Bytes& body)
        {
            Bytes out { tag };
            const auto size = body.size();
            out.push_back((std::uint8_t) (0x80 | ((size >> 21) & 0x7f)));
            out.push_back((std::uint8_t) (0x80 | ((size >> 14) & 0x7f)));
            out.push_back((std::uint8_t) (0x80 | ((size >> 7) & 0x7f)));
            out.push_back((std::uint8_t) (size & 0x7f));
            out.insert(out.end(), body.begin(), body.end());
            return out;
        }

        /** The identity matrix, as mvhd and tkhd hold it. */
        inline void putMatrix(Bytes& out)
        {
            for (const std::uint32_t v : { 0x00010000u, 0u, 0u, 0u, 0x00010000u, 0u, 0u, 0u, 0x40000000u })
                putBigEndian(out, v, 4);
        }
    }

    /** The whole file, or nothing for a stream it can't say: no frames, a
        rate AAC hasn't, more than two channels, or more than 4 GB of audio. */
    inline std::optional<std::vector<std::uint8_t>> m4a(const AacStream& stream)
    {
        using namespace detail;
        if (stream.frames.empty() || ! sampleRateIndex(stream.sampleRate) || stream.channels < 1 || stream.channels > 2
            || stream.sampleRate > 65535)
            return std::nullopt;

        std::uint64_t audioBytes = 0;
        std::uint32_t largest    = 0;
        for (const auto& frame : stream.frames)
        {
            audioBytes += frame.size();
            largest = std::max(largest, (std::uint32_t) frame.size());
        }
        if (audioBytes > 0xffffffffull - 1024 * 1024)
            return std::nullopt;

        const auto rate      = (std::uint32_t) stream.sampleRate;
        const auto frames    = (std::uint32_t) stream.frames.size();
        const auto encoded   = (std::uint64_t) frames * kFrameLength;
        const auto delay     = (std::uint64_t) std::max(0, stream.encoderDelay);
        const auto playable  = encoded > delay ? encoded - delay : 0;
        const auto duration  = std::min<std::uint64_t>(playable, (std::uint64_t) std::max<std::int64_t>(0, stream.samples));
        const auto seconds   = (double) encoded / rate;
        const auto average   = (std::uint32_t) (seconds > 0.0 ? audioBytes * 8.0 / seconds : stream.bitrate);

        Bytes ftyp;
        mp4tags::detail::putBytes(ftyp, "M4A ", 4);
        putBigEndian(ftyp, 0, 4);
        for (const char* brand : { "M4A ", "mp42", "isom" })
            mp4tags::detail::putBytes(ftyp, brand, 4);
        const auto ftypBox = box("ftyp", ftyp);

        // mdat: the frames, one after another, starting after its 8-byte header.
        const auto dataOffset = ftypBox.size() + 8;

        Bytes mvhd;
        putBigEndian(mvhd, 0, 4); // created
        putBigEndian(mvhd, 0, 4); // modified
        putBigEndian(mvhd, rate, 4);
        putBigEndian(mvhd, duration, 4);
        putBigEndian(mvhd, 0x00010000, 4); // rate 1.0
        putBigEndian(mvhd, 0x0100, 2);     // volume 1.0
        putBigEndian(mvhd, 0, 2);
        putBigEndian(mvhd, 0, 8);
        putMatrix(mvhd);
        mvhd.insert(mvhd.end(), 24, 0); // pre-defined
        putBigEndian(mvhd, 2, 4);  // the next track's ID

        Bytes tkhd;
        putBigEndian(tkhd, 0, 4);
        putBigEndian(tkhd, 0, 4);
        putBigEndian(tkhd, 1, 4); // track 1
        putBigEndian(tkhd, 0, 4);
        putBigEndian(tkhd, duration, 4);
        putBigEndian(tkhd, 0, 8);
        putBigEndian(tkhd, 0, 2); // layer
        putBigEndian(tkhd, 0, 2); // alternate group
        putBigEndian(tkhd, 0x0100, 2);
        putBigEndian(tkhd, 0, 2);
        putMatrix(tkhd);
        putBigEndian(tkhd, 0, 4); // width
        putBigEndian(tkhd, 0, 4); // height

        // Play from past the priming, for as long as the audio was.
        Bytes elst;
        putBigEndian(elst, 1, 4);
        putBigEndian(elst, duration, 4);
        putBigEndian(elst, delay, 4);
        putBigEndian(elst, 0x00010000, 4);

        Bytes mdhd;
        putBigEndian(mdhd, 0, 4);
        putBigEndian(mdhd, 0, 4);
        putBigEndian(mdhd, rate, 4);
        putBigEndian(mdhd, encoded, 4);
        putBigEndian(mdhd, 0x55c4, 2); // "und"
        putBigEndian(mdhd, 0, 2);

        Bytes hdlr;
        putBigEndian(hdlr, 0, 4);
        mp4tags::detail::putBytes(hdlr, "soun", 4);
        hdlr.insert(hdlr.end(), 12, 0); // reserved
        mp4tags::detail::putBytes(hdlr, "SoundHandler", 13); // with its terminator

        Bytes smhd;
        putBigEndian(smhd, 0, 4); // balance, reserved

        Bytes dref;
        putBigEndian(dref, 1, 4);
        const auto drefBox = fullBox("dref", 0, 0, join({ dref, fullBox("url ", 0, 1, {}) }));

        // The sample description: AAC in an mp4a, its config in an esds.
        Bytes decoderConfig { 0x40, 0x15 }; // MPEG-4 audio, an audio stream
        putBigEndian(decoderConfig, std::max<std::uint32_t>(largest, 6144 * (std::uint32_t) stream.channels / 8), 3);
        putBigEndian(decoderConfig, std::max<std::uint32_t>(average, (std::uint32_t) stream.bitrate), 4);
        putBigEndian(decoderConfig, average, 4);
        const auto config = audioSpecificConfig(stream.sampleRate, stream.channels);
        decoderConfig     = join({ decoderConfig, descriptor(0x05, Bytes(config.begin(), config.end())) });
        Bytes es { 0x00, 0x00, 0x00 }; // ES ID, flags
        es = join({ es, descriptor(0x04, decoderConfig), descriptor(0x06, Bytes { 0x02 }) });
        const auto esds = fullBox("esds", 0, 0, descriptor(0x03, es));

        Bytes mp4a;
        putBigEndian(mp4a, 0, 6);  // reserved
        putBigEndian(mp4a, 1, 2);  // data reference 1
        putBigEndian(mp4a, 0, 8);  // version and the rest
        putBigEndian(mp4a, (std::uint64_t) stream.channels, 2);
        putBigEndian(mp4a, 16, 2); // sample size
        putBigEndian(mp4a, 0, 4);
        putBigEndian(mp4a, (std::uint64_t) rate << 16, 4);
        Bytes stsd;
        putBigEndian(stsd, 1, 4);
        const auto stsdBox = fullBox("stsd", 0, 0, join({ stsd, box("mp4a", join({ mp4a, esds })) }));

        Bytes stts;
        putBigEndian(stts, 1, 4);
        putBigEndian(stts, frames, 4);
        putBigEndian(stts, kFrameLength, 4);

        Bytes stsc;
        putBigEndian(stsc, 1, 4);
        putBigEndian(stsc, 1, 4);      // from chunk 1,
        putBigEndian(stsc, frames, 4); // every frame in it
        putBigEndian(stsc, 1, 4);

        Bytes stsz;
        putBigEndian(stsz, 0, 4); // each its own size
        putBigEndian(stsz, frames, 4);
        for (const auto& frame : stream.frames)
            putBigEndian(stsz, frame.size(), 4);

        Bytes stco;
        putBigEndian(stco, 1, 4);
        putBigEndian(stco, dataOffset, 4);

        const auto stbl = box("stbl", join({ stsdBox, fullBox("stts", 0, 0, stts), fullBox("stsc", 0, 0, stsc),
                                             fullBox("stsz", 0, 0, stsz), fullBox("stco", 0, 0, stco) }));
        const auto minf = box("minf", join({ fullBox("smhd", 0, 0, smhd), box("dinf", drefBox), stbl }));
        const auto mdia = box("mdia", join({ fullBox("mdhd", 0, 0, mdhd), fullBox("hdlr", 0, 0, hdlr), minf }));
        const auto trak = box("trak", join({ fullBox("tkhd", 0, 7, tkhd), box("edts", fullBox("elst", 0, 0, elst)), mdia }));
        const auto moov = box("moov", join({ fullBox("mvhd", 0, 0, mvhd), trak }));

        std::vector<std::uint8_t> file = ftypBox;
        putBigEndian(file, 8 + audioBytes, 4);
        mp4tags::detail::putBytes(file, "mdat", 4);
        for (const auto& frame : stream.frames)
            file.insert(file.end(), frame.begin(), frame.end());
        file.insert(file.end(), moov.begin(), moov.end());
        return file;
    }
}

} // namespace soundsplice::engine
