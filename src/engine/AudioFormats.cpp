#include "engine/AudioFormats.h"

#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include <ogg/ogg.h>
#include <opus.h>
#include <opusfile.h>
#include <wavpack.h>

#if SOUNDSPLICE_VOAACENC
 #include <cmnMemory.h>
 #include <voAAC.h>
#endif

#include "engine/Adm.h"
#include "engine/Mp4Writer.h"
#include "engine/AdmRead.h"
#include "engine/ChannelLayoutTags.h"
#include "engine/Dither.h"
#include "engine/Resample.h"

#include "engine/PcmContainers.h"
#include "engine/SpeakerLayout.h"

#if JUCE_WINDOWS
 #include <mfapi.h>
 #include <mferror.h>
 #include <mfidl.h>
 #include <mfreadwrite.h>
 #pragma comment(lib, "mfplat.lib")
 #pragma comment(lib, "mfreadwrite.lib")
 #pragma comment(lib, "mfuuid.lib")
 #pragma comment(lib, "ole32.lib")
#endif

#if JUCE_MAC
 #include <AudioToolbox/AudioToolbox.h> // linked by juce_audio_formats
#endif

namespace soundsplice::engine
{
namespace
{
    /** A file's channels as layouttags reads what it says about them. A
        file saying it's AmbiX reads as numbered channels, as a WAV of AmbiX
        does: whether to hear them as ambisonics is the clip's mark
        (model::Clip::ambisonic), which Edit > Channels Are Ambisonics sets. */
    juce::AudioChannelSet layoutStated(const layouttags::Stated& stated, int channels)
    {
        if (stated.mask == 0)
            return juce::AudioChannelSet::discreteChannels(channels);
        return speakers::layoutFromMask(stated.mask, channels);
    }

    /** Reads @p in at an offset, as pcmcontainer and layouttags read. */
    pcmcontainer::ReadAt readerOver(juce::InputStream& in)
    {
        return [&in](std::uint64_t offset, std::uint8_t* destination, std::size_t count)
        {
            return in.setPosition((juce::int64) offset) && in.read(destination, (int) count) == (int) count;
        };
    }

    /** Writes @p patches over @p file in place, nothing else changing. */
    bool applyPatches(const juce::File& file, const std::vector<pcmcontainer::Patch>& patches)
    {
        juce::FileOutputStream out(file); // opened for writing without being emptied
        if (out.failedToOpen())
            return false;
        for (const auto& patch : patches)
            if (! out.setPosition((juce::int64) patch.offset) || ! out.write(patch.bytes.data(), patch.bytes.size()))
                return false;
        out.flush();
        return out.getStatus().wasOk();
    }

    /** Zeros @p numSamples of each destination channel from @p offset. */
    void clearDestination(int* const* destChannels, int numDestChannels, int offset, int numSamples)
    {
        for (int ch = 0; ch < numDestChannels; ++ch)
            if (destChannels[ch] != nullptr)
                std::fill_n(destChannels[ch] + offset, numSamples, 0);
    }

    //==========================================================================
    /** Samples laid out as a PcmContainer describes, decoded as Import Raw
        Data decodes them. */
    class PcmContainerReader final : public juce::AudioFormatReader
    {
    public:
        PcmContainerReader(juce::InputStream* stream, const juce::String& name, PcmContainer container)
            : juce::AudioFormatReader(stream, name), container_(container)
        {
            sampleRate            = container.format.sampleRate;
            numChannels           = (unsigned int) container.format.channels;
            lengthInSamples       = (juce::int64) container.frames;
            bitsPerSample         = 32;
            usesFloatingPointData = true;
        }

        bool readSamples(int* const* destChannels, int numDestChannels, int startOffsetInDestBuffer,
                         juce::int64 startSampleInFile, int numSamples) override
        {
            clearDestination(destChannels, numDestChannels, startOffsetInDestBuffer, numSamples);

            const auto first = juce::jmax<juce::int64>(0, startSampleInFile);
            const auto end   = juce::jmin<juce::int64>(lengthInSamples, startSampleInFile + numSamples);
            if (end <= first)
                return true;

            const auto& format     = container_.format;
            const int   channels   = format.channels;
            const int   sampleSize = bytesPerSample(format.encoding);
            const int   frameBytes = format.frameBytes();
            const int   frames     = (int) (end - first);

            bytes_.resize((size_t) frames * (size_t) frameBytes);
            if (! input->setPosition((juce::int64) container_.dataOffset + first * frameBytes))
                return false;
            const int got    = input->read(bytes_.data(), (int) bytes_.size());
            const int usable = juce::jmax(0, got) / frameBytes;

            const int skip = (int) (first - startSampleInFile);
            for (int ch = 0; ch < numDestChannels; ++ch)
            {
                if (destChannels[ch] == nullptr)
                    continue;
                auto*     out    = (float*) destChannels[ch] + startOffsetInDestBuffer + skip;
                const int source = juce::jmin(ch, channels - 1);
                for (int n = 0; n < usable; ++n)
                    out[n] = rawpcm::decodeSample(bytes_.data() + ((size_t) n * (size_t) channels + (size_t) source) * (size_t) sampleSize,
                                                  format.encoding, format.bigEndian);
            }
            return true;
        }

        /** The speakers the header gives the channels, or the default for
            that many when it doesn't say (or says nothing more than mono or
            stereo, which a mask of 0 means for two channels in WAV). */
        juce::AudioChannelSet getChannelLayout() override
        {
            const int channels = container_.format.channels;
            if (channels <= 2)
                return speakers::defaultLayout(channels);
            if (! container_.coreAudioLayout.empty())
                if (const auto stated = layouttags::parseCoreAudioLayout(container_.coreAudioLayout.data(),
                                                                         container_.coreAudioLayout.size(), channels))
                    return layoutStated(*stated, channels);
            if (! container_.channelMask)
                return speakers::defaultLayout(channels);
            return speakers::layoutFromMask(*container_.channelMask, channels);
        }

    private:
        PcmContainer              container_;
        std::vector<std::uint8_t> bytes_;
    };

    using ContainerParser = std::optional<PcmContainer> (*)(const pcmcontainer::ReadAt&, std::uint64_t);

    /** A BW64 file, and only that: a RIFF or RF64 one is turned down, for
        JUCE's WAV reader to have. */
    std::optional<PcmContainer> parseBw64(const pcmcontainer::ReadAt& read, std::uint64_t fileLength)
    {
        std::uint8_t id[4];
        if (fileLength < sizeof id || ! read(0, id, sizeof id) || std::memcmp(id, "BW64", 4) != 0)
            return std::nullopt;
        return pcmcontainer::parseRf64(read, fileLength);
    }

    class PcmContainerFormat : public juce::AudioFormat
    {
    public:
        PcmContainerFormat(const juce::String& name, const juce::StringArray& extensions, ContainerParser parse)
            : juce::AudioFormat(name, extensions), parse_(parse)
        {
        }

        juce::Array<int> getPossibleSampleRates() override { return {}; }
        juce::Array<int> getPossibleBitDepths() override { return {}; }
        bool             canDoStereo() override { return true; }
        bool             canDoMono() override { return true; }

        juce::AudioFormatReader* createReaderFor(juce::InputStream* stream, bool deleteStreamIfOpeningFails) override
        {
            const auto start  = stream->getPosition();
            const auto length = stream->getTotalLength() - start;

            const pcmcontainer::ReadAt read = [stream, start](std::uint64_t offset, std::uint8_t* destination, std::size_t count)
            {
                return stream->setPosition(start + (juce::int64) offset)
                    && stream->read(destination, (int) count) == (int) count;
            };

            if (length > 0)
                if (auto container = parse_(read, (std::uint64_t) length))
                    if (container->frames > 0)
                        return new PcmContainerReader(stream, getFormatName(), *container);

            if (deleteStreamIfOpeningFails)
                delete stream;
            return nullptr;
        }

        std::unique_ptr<juce::AudioFormatWriter> createWriterFor(std::unique_ptr<juce::OutputStream>&,
                                                                 const juce::AudioFormatWriterOptions&) override
        {
            return nullptr;
        }

        using juce::AudioFormat::createWriterFor;

    private:
        ContainerParser parse_;
    };

    //==========================================================================
    /** Samples written as JUCE's WAV writer writes them, under the header
        pcmcontainer::wave64Header builds: written first with nothing in it,
        and again with the sizes once the samples are all there. */
    class Wave64Writer final : public juce::AudioFormatWriter
    {
    public:
        Wave64Writer(juce::OutputStream* out, double rate, unsigned int channels, unsigned int bits, bool floating,
                     std::uint32_t channelMask)
            : juce::AudioFormatWriter(out, "Wave64 file", rate, channels, bits), start_(out->getPosition()),
              channelMask_(channelMask)
        {
            usesFloatingPointData = floating;
            writeHeader();
        }

        ~Wave64Writer() override
        {
            // The data chunk ends on 8 bytes, as every Wave64 chunk does.
            if (const auto pad = (8 - dataBytes_ % 8) % 8; pad > 0)
                output->writeRepeatedByte(0, (size_t) pad);
            writeHeader();
        }

        bool write(const int** data, int numSamples) override
        {
            if (failed_ || numSamples < 0)
                return false;

            using namespace juce;
            const auto bytes = (size_t) numChannels * (size_t) numSamples * (size_t) bitsPerSample / 8;
            block_.ensureSize(bytes, false);
            switch (bitsPerSample)
            {
                case 8:  WriteHelper<AudioData::UInt8, AudioData::Int32, AudioData::LittleEndian>::write(block_.getData(), (int) numChannels, data, numSamples); break;
                case 16: WriteHelper<AudioData::Int16, AudioData::Int32, AudioData::LittleEndian>::write(block_.getData(), (int) numChannels, data, numSamples); break;
                case 24: WriteHelper<AudioData::Int24, AudioData::Int32, AudioData::LittleEndian>::write(block_.getData(), (int) numChannels, data, numSamples); break;
                case 32: WriteHelper<AudioData::Int32, AudioData::Int32, AudioData::LittleEndian>::write(block_.getData(), (int) numChannels, data, numSamples); break; // float's bits, if float
                default: return false;
            }

            if (! output->write(block_.getData(), bytes))
            {
                failed_ = true;
                return false;
            }
            dataBytes_ += bytes;
            return true;
        }

        bool flush() override
        {
            const auto end = output->getPosition();
            writeHeader();
            if (! output->setPosition(end))
                return false;
            output->flush();
            return true;
        }

    private:
        void writeHeader()
        {
            const auto header = pcmcontainer::wave64Header((int) numChannels, sampleRate, (int) bitsPerSample,
                                                           usesFloatingPointData, dataBytes_, channelMask_);
            if (output->setPosition(start_))
                output->write(header.data(), header.size());
        }

        juce::int64       start_;
        std::uint32_t     channelMask_;
        std::uint64_t     dataBytes_ = 0;
        juce::MemoryBlock block_;
        bool              failed_ = false;
    };

    /** Wave64, read as the other containers are and written by Wave64Writer:
        8 to 32 bits, 32 as float unless integers are asked for, as WAV. */
    class Wave64Format final : public PcmContainerFormat
    {
    public:
        Wave64Format() : PcmContainerFormat("Wave64 file", { ".w64" }, pcmcontainer::parseWave64) {}

        juce::Array<int> getPossibleSampleRates() override
        {
            return { 8000, 11025, 12000, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000 };
        }

        juce::Array<int> getPossibleBitDepths() override { return { 8, 16, 24, 32 }; }

        /** Any speakers WAV has a bit for, or numbered channels. */
        bool isChannelLayoutSupported(const juce::AudioChannelSet& layout) override
        {
            return layout.size() > 0 && (layout.isDiscreteLayout() || speakers::maskFor(layout) != 0);
        }

        /** With the options' channel layout or, as WAV is written, the
            default for that many channels. */
        std::unique_ptr<juce::AudioFormatWriter> createWriterFor(std::unique_ptr<juce::OutputStream>& stream,
                                                                 const juce::AudioFormatWriterOptions& options) override
        {
            const int bits = options.getBitsPerSample();
            if (stream == nullptr || ! getPossibleBitDepths().contains(bits) || options.getNumChannels() < 1
                || options.getSampleRate() <= 0.0)
                return nullptr;

            const int  channels = options.getNumChannels();
            const auto layout   = options.getChannelLayout().value_or(speakers::defaultLayout(channels));
            if (! isChannelLayoutSupported(layout))
                return nullptr;

            const bool floating = bits == 32 && options.getSampleFormat() != juce::AudioFormatWriterOptions::SampleFormat::integral;
            return std::make_unique<Wave64Writer>(std::exchange(stream, {}).release(), options.getSampleRate(),
                                                  (unsigned int) channels, (unsigned int) bits, floating,
                                                  speakers::maskFor(layout));
        }

        using juce::AudioFormat::createWriterFor;
    };

    //==========================================================================
    namespace opusio
    {
        int read(void* stream, unsigned char* buffer, int count)
        {
            return juce::jmax(0, static_cast<juce::InputStream*>(stream)->read(buffer, count));
        }

        int seek(void* stream, opus_int64 offset, int whence)
        {
            auto*      in   = static_cast<juce::InputStream*>(stream);
            const auto base = whence == SEEK_CUR ? in->getPosition() : whence == SEEK_END ? in->getTotalLength() : 0;
            return in->setPosition(base + offset) ? 0 : -1;
        }

        opus_int64 tell(void* stream)
        {
            return static_cast<juce::InputStream*>(stream)->getPosition();
        }
    }

    /** An Ogg Opus file, always decoded at Opus's 48 kHz. A chained file whose
        links have different channel counts is read with the first link's. */
    class OpusReader final : public juce::AudioFormatReader
    {
    public:
        OpusReader(juce::InputStream* stream, OggOpusFile* file)
            : juce::AudioFormatReader(stream, "Opus file"), file_(file)
        {
            sampleRate            = 48000.0;
            numChannels           = (unsigned int) juce::jmax(1, op_channel_count(file, 0));
            lengthInSamples       = juce::jmax<juce::int64>(0, op_pcm_total(file, -1));
            bitsPerSample         = 32;
            usesFloatingPointData = true;
        }

        ~OpusReader() override { op_free(file_); }

        bool readSamples(int* const* destChannels, int numDestChannels, int startOffsetInDestBuffer,
                         juce::int64 startSampleInFile, int numSamples) override
        {
            clearDestination(destChannels, numDestChannels, startOffsetInDestBuffer, numSamples);

            auto       at  = juce::jmax<juce::int64>(0, startSampleInFile);
            const auto end = juce::jmin<juce::int64>(lengthInSamples, startSampleInFile + numSamples);
            if (end <= at)
                return true;

            // Room for the most one call returns, 120 ms at 48 kHz. A later
            // link with more channels just gets fewer frames back per call.
            constexpr int kMaxFrames = 5760;
            const int     room       = kMaxFrames * (int) numChannels;
            decoded_.resize((size_t) room);

            // Not in what's already decoded, and not where the decoder is, or
            // coming up soon: seek. A decoder that starts from a seek takes a
            // while to settle, longer than opusfile's own 80 ms pre-roll on
            // steady tones, so it starts a second early and decodes forward.
            // That way a read gives the same audio however it was reached,
            // which a waveform drawn in pieces and an edit that keeps the
            // audio either side of it both rely on.
            const bool buffered = at >= bufferStart_ && at < bufferStart_ + bufferFrames_;
            if (! buffered && (at < decoderPosition_ || at > decoderPosition_ + kSettleFrames))
            {
                const auto from = juce::jmax<juce::int64>(0, at - kSettleFrames);
                if (op_pcm_seek(file_, from) != 0)
                    return false;
                decoderPosition_ = from;
                bufferFrames_    = 0;
            }

            while (at < end)
            {
                // A call decodes a whole packet, often more than was asked
                // for, so what's left over stays for the next read.
                if (at < bufferStart_ || at >= bufferStart_ + bufferFrames_)
                {
                    int link = 0;
                    const int frames = op_read_float(file_, decoded_.data(), room, &link);
                    if (frames <= 0)
                    {
                        bufferFrames_ = 0;
                        break; // an error or the end: the rest reads as silence
                    }

                    bufferStart_      = decoderPosition_;
                    bufferFrames_     = frames;
                    bufferChannels_   = juce::jmax(1, op_channel_count(file_, link));
                    decoderPosition_ += frames;
                    continue;
                }

                const int  from   = (int) (at - bufferStart_);
                const int  count  = (int) juce::jmin<juce::int64>(end - at, bufferFrames_ - from);
                const auto offset = startOffsetInDestBuffer + (int) (at - startSampleInFile);

                for (int ch = 0; ch < numDestChannels; ++ch)
                    if (destChannels[ch] != nullptr)
                    {
                        const int source = juce::jmin(ch, bufferChannels_ - 1);
                        auto*     out    = (float*) destChannels[ch] + offset;
                        for (int n = 0; n < count; ++n)
                            out[n] = decoded_[(size_t) ((from + n) * bufferChannels_ + source)];
                    }

                at += count;
            }
            return true;
        }

    private:
        static constexpr juce::int64 kSettleFrames = 48000;

        OggOpusFile*       file_;
        juce::int64        decoderPosition_ = 0; // the frame op_read_float decodes next
        juce::int64        bufferStart_     = 0; // the frame decoded_ starts at
        int                bufferFrames_    = 0;
        int                bufferChannels_  = 1;
        std::vector<float> decoded_;
    };

    class OpusAudioFormat final : public juce::AudioFormat
    {
    public:
        OpusAudioFormat() : juce::AudioFormat("Opus file", juce::StringArray { ".opus" }) {}

        juce::Array<int> getPossibleSampleRates() override { return { 48000 }; }
        juce::Array<int> getPossibleBitDepths() override { return {}; }
        bool             canDoStereo() override { return true; }
        bool             canDoMono() override { return true; }
        bool             isCompressed() override { return true; }

        juce::AudioFormatReader* createReaderFor(juce::InputStream* stream, bool deleteStreamIfOpeningFails) override
        {
            static const OpusFileCallbacks callbacks { opusio::read, opusio::seek, opusio::tell, nullptr };

            if (auto* file = op_open_callbacks(stream, &callbacks, nullptr, 0, nullptr))
                return new OpusReader(stream, file);

            if (deleteStreamIfOpeningFails)
                delete stream;
            return nullptr;
        }

        std::unique_ptr<juce::AudioFormatWriter> createWriterFor(std::unique_ptr<juce::OutputStream>&,
                                                                 const juce::AudioFormatWriterOptions&) override
        {
            return nullptr;
        }

        using juce::AudioFormat::createWriterFor;
    };

    //==========================================================================
    namespace wavpackio
    {
        juce::InputStream& in(void* id) { return *static_cast<juce::InputStream*>(id); }

        int32_t readBytes(void* id, void* data, int32_t count) { return juce::jmax(0, in(id).read(data, count)); }
        int64_t getPos(void* id) { return in(id).getPosition(); }
        int     setPosAbs(void* id, int64_t pos) { return in(id).setPosition(pos) ? 0 : -1; }

        int setPosRel(void* id, int64_t delta, int mode)
        {
            const auto base = mode == SEEK_CUR ? in(id).getPosition() : mode == SEEK_END ? in(id).getTotalLength() : 0;
            return in(id).setPosition(base + delta) ? 0 : -1;
        }

        // Only ever the byte just read, so stepping back one is the same thing.
        int pushBackByte(void* id, int c)
        {
            return in(id).setPosition(in(id).getPosition() - 1) ? c : EOF;
        }

        int64_t getLength(void* id) { return in(id).getTotalLength(); }
        int     canSeek(void*) { return 1; }
    }

    class WavPackReader final : public juce::AudioFormatReader
    {
    public:
        WavPackReader(juce::InputStream* stream, WavpackContext* context)
            : juce::AudioFormatReader(stream, "WavPack file"), context_(context)
        {
            sampleRate            = (double) WavpackGetSampleRate(context);
            numChannels           = (unsigned int) juce::jmax(1, WavpackGetNumChannels(context));
            lengthInSamples       = juce::jmax<juce::int64>(0, WavpackGetNumSamples64(context));
            bitsPerSample         = 32;
            usesFloatingPointData = true;
            isFloat_              = (WavpackGetMode(context) & MODE_FLOAT) != 0;
            scale_                = 1.0f / (float) (1u << (juce::jlimit(1, 4, WavpackGetBytesPerSample(context)) * 8 - 1));
        }

        ~WavPackReader() override { WavpackCloseFile(context_); }

        bool readSamples(int* const* destChannels, int numDestChannels, int startOffsetInDestBuffer,
                         juce::int64 startSampleInFile, int numSamples) override
        {
            clearDestination(destChannels, numDestChannels, startOffsetInDestBuffer, numSamples);

            auto       at  = juce::jmax<juce::int64>(0, startSampleInFile);
            const auto end = juce::jmin<juce::int64>(lengthInSamples, startSampleInFile + numSamples);
            if (end <= at)
                return true;

            if (at != position_)
            {
                if (! WavpackSeekSample64(context_, at))
                    return false;
                position_ = at;
            }

            const int channels = (int) numChannels;
            constexpr int kBlock = 4096;
            decoded_.resize((size_t) kBlock * (size_t) channels);

            while (at < end)
            {
                const auto wanted = (uint32_t) juce::jmin<juce::int64>(end - at, kBlock);
                const auto frames = (int) WavpackUnpackSamples(context_, decoded_.data(), wanted);
                if (frames <= 0)
                    break;

                const auto offset = startOffsetInDestBuffer + (int) (at - startSampleInFile);
                for (int ch = 0; ch < numDestChannels; ++ch)
                    if (destChannels[ch] != nullptr)
                    {
                        const int source = juce::jmin(ch, channels - 1);
                        auto*     out    = (float*) destChannels[ch] + offset;
                        for (int n = 0; n < frames; ++n)
                        {
                            const auto sample = decoded_[(size_t) (n * channels + source)];
                            if (isFloat_)
                                std::memcpy(out + n, &sample, sizeof(float));
                            else
                                out[n] = (float) sample * scale_;
                        }
                    }

                at        += frames;
                position_ += frames;
            }
            return true;
        }

    private:
        WavpackContext*      context_;
        juce::int64          position_ = 0;
        bool                 isFloat_  = false;
        float                scale_    = 1.0f;
        std::vector<int32_t> decoded_;
    };

    class WavPackAudioFormat final : public juce::AudioFormat
    {
    public:
        WavPackAudioFormat() : juce::AudioFormat("WavPack file", juce::StringArray { ".wv" }) {}

        juce::Array<int> getPossibleSampleRates() override { return {}; }
        juce::Array<int> getPossibleBitDepths() override { return {}; }
        bool             canDoStereo() override { return true; }
        bool             canDoMono() override { return true; }
        bool             isCompressed() override { return true; }

        juce::AudioFormatReader* createReaderFor(juce::InputStream* stream, bool deleteStreamIfOpeningFails) override
        {
            static WavpackStreamReader64 callbacks {
                wavpackio::readBytes, nullptr, wavpackio::getPos, wavpackio::setPosAbs, wavpackio::setPosRel,
                wavpackio::pushBackByte, wavpackio::getLength, wavpackio::canSeek, nullptr, nullptr
            };

            // Floats scaled to +/-1, and DSD audio decimated to PCM.
            char error[80] {};
            if (auto* context = WavpackOpenFileInputEx64(&callbacks, stream, nullptr, error,
                                                         OPEN_NORMALIZE | OPEN_DSD_AS_PCM, 0))
            {
                if (WavpackGetNumSamples64(context) > 0 && WavpackGetSampleRate(context) > 0)
                    return new WavPackReader(stream, context);
                WavpackCloseFile(context);
            }

            if (deleteStreamIfOpeningFails)
                delete stream;
            return nullptr;
        }

        std::unique_ptr<juce::AudioFormatWriter> createWriterFor(std::unique_ptr<juce::OutputStream>&,
                                                                 const juce::AudioFormatWriterOptions&) override
        {
            return nullptr;
        }

        using juce::AudioFormat::createWriterFor;
    };
}

#if JUCE_WINDOWS
namespace
{
    /**
        M4A, AAC and the audio of a video file (MP4, MOV, WMV), read through
        Windows' own Media Foundation decoders: nothing bundled, nothing
        licensed, and whatever codecs the system has. (On a Mac, JUCE's
        CoreAudioFormat does the same through Core Audio.)

        Streamed, as the other readers are: decoded forward a sample buffer
        at a time, and a read elsewhere seeks - Media Foundation lands on a
        keyframe at or before the time asked, and the decoded samples before
        the one wanted are dropped by their timestamps, so a seek is sample
        exact. The first audio stream only; any video is never decoded.

        Media Foundation wants COM on the thread that calls it, and a reader
        is read from whichever thread plays or renders, so each call makes
        sure of it for its thread.
    */
    class MediaFoundationReader final : public juce::AudioFormatReader
    {
    public:
        static constexpr const char* kName = "Media Foundation file";

        static bool ensureCom()
        {
            thread_local bool done = false;
            if (! done)
            {
                const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                done = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; // already in an apartment: fine
            }
            static const bool started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
            return done && started;
        }

        MediaFoundationReader(juce::InputStream* stream, const juce::File& file)
            : juce::AudioFormatReader(stream, kName)
        {
            if (! ensureCom())
                return;
            IMFSourceReader* reader = nullptr;
            if (FAILED(MFCreateSourceReaderFromURL(file.getFullPathName().toWideCharPointer(), nullptr, &reader)))
                return;
            reader_ = reader;

            // The first audio stream, as 32-bit float.
            reader_->SetStreamSelection((DWORD) MF_SOURCE_READER_ALL_STREAMS, FALSE);
            reader_->SetStreamSelection((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
            IMFMediaType* wanted = nullptr;
            if (FAILED(MFCreateMediaType(&wanted)))
                return;
            wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
            const auto set = reader_->SetCurrentMediaType((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, wanted);
            wanted->Release();
            if (FAILED(set))
                return;

            IMFMediaType* actual = nullptr;
            if (FAILED(reader_->GetCurrentMediaType((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, &actual)))
                return;
            UINT32 channels = 0, rate = 0;
            actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
            actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
            actual->Release();
            if (channels == 0 || rate == 0)
                return;

            PROPVARIANT duration;
            PropVariantInit(&duration);
            if (FAILED(reader_->GetPresentationAttribute((DWORD) MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &duration)))
                return;
            const auto hundredNs = (juce::int64) duration.uhVal.QuadPart;
            PropVariantClear(&duration);

            sampleRate            = rate;
            numChannels           = channels;
            bitsPerSample         = 32;
            usesFloatingPointData = true;
            lengthInSamples       = (juce::int64) ((double) hundredNs * rate / 1.0e7);
            ok_                   = lengthInSamples > 0;
        }

        ~MediaFoundationReader() override
        {
            if (reader_ != nullptr)
                reader_->Release();
        }

        bool isOk() const noexcept { return ok_; }

        bool readSamples(int* const* destChannels, int numDestChannels, int startOffsetInDestBuffer,
                         juce::int64 startSampleInFile, int numSamples) override
        {
            ensureCom();
            int written = 0;
            if (startSampleInFile != position_)
                seek(startSampleInFile);

            while (written < numSamples)
            {
                if (pendingAt_ >= pending_.size() / numChannels)
                    if (! decodeMore())
                        break;
                const auto available = (int) (pending_.size() / numChannels - pendingAt_);
                const int  n         = juce::jmin(available, numSamples - written);
                for (int ch = 0; ch < numDestChannels; ++ch)
                    if (destChannels[ch] != nullptr)
                    {
                        auto*        out = reinterpret_cast<float*>(destChannels[ch]) + startOffsetInDestBuffer + written;
                        const size_t source = (size_t) juce::jmin(ch, (int) numChannels - 1);
                        for (int i = 0; i < n; ++i)
                            out[i] = pending_[(pendingAt_ + (size_t) i) * numChannels + source];
                    }
                pendingAt_ += (size_t) n;
                written += n;
                position_ += n;
            }

            // Past the end, or a decoder that stopped short: silence.
            for (int ch = 0; ch < numDestChannels; ++ch)
                if (destChannels[ch] != nullptr && written < numSamples)
                    std::fill_n(reinterpret_cast<float*>(destChannels[ch]) + startOffsetInDestBuffer + written,
                                numSamples - written, 0.0f);
            return true;
        }

    private:
        void seek(juce::int64 sample)
        {
            pending_.clear();
            pendingAt_ = 0;
            PROPVARIANT where;
            PropVariantInit(&where);
            // A little early: the decoder may land just after the time asked,
            // and what comes before the sample wanted is dropped anyway.
            const double seconds = juce::jmax(0.0, (double) sample / sampleRate - 0.2);
            where.vt             = VT_I8;
            where.hVal.QuadPart  = (LONGLONG) (seconds * 1.0e7);
            reader_->SetCurrentPosition(GUID_NULL, where);
            PropVariantClear(&where);
            position_ = sample;
        }

        /** The next buffer of samples, into pending_. False at the end. */
        bool decodeMore()
        {
            pending_.clear();
            pendingAt_ = 0;
            // A null sample is a stream tick or a format change, but a broken
            // file can return nothing but those: give up after a while.
            for (int empty = 0; reader_ != nullptr && empty < 64;)
            {
                DWORD     flags = 0;
                LONGLONG  time  = 0;
                IMFSample* sample = nullptr;
                if (FAILED(reader_->ReadSample((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, &time, &sample)))
                    return false;
                if ((flags & MF_SOURCE_READERF_ERROR) != 0)
                {
                    if (sample != nullptr)
                        sample->Release();
                    return false;
                }
                if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0 && sample == nullptr)
                    return false;
                if (sample == nullptr)
                {
                    ++empty;
                    continue;
                }
                empty = 0;

                IMFMediaBuffer* buffer = nullptr;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)))
                {
                    BYTE* data = nullptr;
                    DWORD bytes = 0;
                    if (SUCCEEDED(buffer->Lock(&data, nullptr, &bytes)))
                    {
                        const auto* floats = reinterpret_cast<const float*>(data);
                        const auto  count  = (size_t) bytes / sizeof(float);
                        // Placed by its own timestamp, whether reading on or
                        // just after a seek, so the two agree to the sample:
                        // what's before the next frame wanted is dropped, and
                        // a gap before it is silence.
                        const auto first = (juce::int64) std::llround((double) time / 1.0e7 * sampleRate);
                        if (first > position_)
                            pending_.assign((size_t) (first - position_) * numChannels, 0.0f);
                        const auto skip = position_ > first ? (size_t) (position_ - first) * numChannels : 0;
                        if (skip < count)
                            pending_.insert(pending_.end(), floats + skip, floats + count);
                        buffer->Unlock();
                    }
                    buffer->Release();
                }
                sample->Release();
                if (! pending_.empty())
                    return true;
            }
            return false;
        }

        IMFSourceReader*   reader_ = nullptr;
        bool               ok_     = false;
        std::vector<float> pending_;   // interleaved
        size_t             pendingAt_ = 0; // frames already handed out
        juce::int64        position_  = 0; // the next frame readSamples will hand out
    };

    class MediaFoundationFormat final : public juce::AudioFormat
    {
    public:
        MediaFoundationFormat()
            : juce::AudioFormat(MediaFoundationReader::kName, juce::StringArray { ".m4a", ".aac", ".mp4", ".m4v", ".mov", ".wma", ".wmv" })
        {
        }

        juce::Array<int> getPossibleSampleRates() override { return {}; }
        juce::Array<int> getPossibleBitDepths() override { return {}; }
        bool             canDoStereo() override { return true; }
        bool             canDoMono() override { return true; }

        juce::AudioFormatReader* createReaderFor(juce::InputStream* stream, bool deleteStreamIfOpeningFails) override
        {
            // Media Foundation opens files by name: only a file stream will do.
            if (auto* fileStream = dynamic_cast<juce::FileInputStream*>(stream))
            {
                auto reader = std::make_unique<MediaFoundationReader>(stream, fileStream->getFile());
                if (reader->isOk())
                    return reader.release();
                reader->input = nullptr; // not ours to delete when opening fails
            }
            if (deleteStreamIfOpeningFails)
                delete stream;
            return nullptr;
        }

        std::unique_ptr<juce::AudioFormatWriter> createWriterFor(std::unique_ptr<juce::OutputStream>&,
                                                                 const juce::AudioFormatWriterOptions&) override
        {
            return nullptr;
        }

        using juce::AudioFormat::createWriterFor;
    };
}
#endif

void audioformats::registerAll(juce::AudioFormatManager& formats)
{
    // Ours first. A file goes to the first registered format that claims its
    // extension and can open it, and on a Mac registerBasicFormats includes
    // CoreAudioFormat, which claims .opus and .caf (among others) and would
    // otherwise take them. Each of ours turns down a file it can't decode -
    // an ALAC .caf, say - which then still goes on to Core Audio.
    formats.registerFormat(new OpusAudioFormat(), false);
    formats.registerFormat(new WavPackAudioFormat(), false);
    formats.registerFormat(new Wave64Format(), false);
    formats.registerFormat(new PcmContainerFormat("RF64 file", { ".rf64", ".bw64" }, pcmcontainer::parseRf64), false);
    formats.registerFormat(new PcmContainerFormat("CAF file", { ".caf" }, pcmcontainer::parseCaf), false);
    // A BW64 file named .wav, as BS.2088 names them. JUCE's WAV reader turns
    // one down, and on a Mac Core Audio would read it, but as a speaker
    // layout of its own: channels for no speaker came back as 5.1. BW64
    // only, so JUCE's reader keeps every RIFF and RF64 .wav.
    formats.registerFormat(new PcmContainerFormat("BW64 file", { ".wav" }, parseBw64), false);
    formats.registerBasicFormats();
   #if JUCE_WINDOWS
    // Last, so the formats above keep their own files: Media Foundation can
    // read MP3 and WMA too, but JUCE's readers do those already.
    formats.registerFormat(new MediaFoundationFormat(), false);
   #endif
}

namespace audioformats
{
    std::unique_ptr<juce::AudioFormat> createWave64Format()
    {
        return std::make_unique<Wave64Format>();
    }

    std::optional<StoredSamples> storedSamples(const juce::File& file)
    {
        juce::FileInputStream in(file);
        if (in.failedToOpen() || in.getTotalLength() <= 0)
            return std::nullopt;
        const pcmcontainer::ReadAt read = [&in](std::uint64_t offset, std::uint8_t* destination, std::size_t count)
        {
            return in.setPosition((juce::int64) offset) && in.read(destination, (int) count) == (int) count;
        };
        const auto length = (std::uint64_t) in.getTotalLength();

        std::optional<PcmContainer> container = pcmcontainer::parseWave64(read, length);
        if (! container)
            container = pcmcontainer::parseRf64(read, length);
        if (! container)
            container = pcmcontainer::parseCaf(read, length);
        if (! container)
            return std::nullopt;

        const auto encoding = container->format.encoding;
        if (encoding == RawEncoding::MuLaw || encoding == RawEncoding::ALaw)
            return StoredSamples { 16, false };
        const bool floating = encoding == RawEncoding::Float32 || encoding == RawEncoding::Float64;
        return StoredSamples { floating ? 32 : bytesPerSample(encoding) * 8, floating };
    }

    bool convertToBw64(const juce::File& file)
    {
        std::optional<std::vector<pcmcontainer::Patch>> patches;
        {
            juce::FileInputStream in(file);
            if (in.failedToOpen())
                return false;
            const pcmcontainer::ReadAt read = [&in](std::uint64_t offset, std::uint8_t* destination, std::size_t count)
            {
                return in.setPosition((juce::int64) offset) && in.read(destination, (int) count) == (int) count;
            };
            patches = pcmcontainer::bw64Patches(read, (std::uint64_t) in.getTotalLength());
        }
        if (! patches)
            return false;

        // Opened for writing without being emptied: only the patches change.
        juce::FileOutputStream out(file);
        if (out.failedToOpen())
            return false;
        for (const auto& patch : *patches)
            if (! out.setPosition((juce::int64) patch.offset) || ! out.write(patch.bytes.data(), patch.bytes.size()))
                return false;
        out.flush();
        return out.getStatus().wasOk();
    }

    bool markDiscreteChannels(const juce::File& file)
    {
        std::optional<pcmcontainer::Patch> patch;
        {
            juce::FileInputStream in(file);
            if (in.failedToOpen())
                return false;
            const pcmcontainer::ReadAt read = [&in](std::uint64_t offset, std::uint8_t* destination, std::size_t count)
            {
                return in.setPosition((juce::int64) offset) && in.read(destination, (int) count) == (int) count;
            };
            patch = pcmcontainer::discreteChannelPatch(read, (std::uint64_t) in.getTotalLength());
        }
        if (! patch)
            return false;

        // Opened for writing without being emptied: only the header changes.
        juce::FileOutputStream out(file);
        if (out.failedToOpen() || ! out.setPosition((juce::int64) patch->offset)
            || ! out.write(patch->bytes.data(), patch->bytes.size()))
            return false;
        out.flush();
        return out.getStatus().wasOk();
    }

    juce::AudioChannelSet channelLayoutOf(const juce::File& file)
    {
        juce::AudioFormatManager formats;
        registerAll(formats);
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader == nullptr || reader->numChannels == 0)
            return {};
        return channelLayoutOf(*reader, file);
    }

    juce::AudioChannelSet channelLayoutOf(juce::AudioFormatReader& reader, const juce::File& file)
    {
        const auto fromReader = speakers::layoutOfReader(reader);
        const int  channels   = fromReader.size();
        const auto format     = reader.getFormatName();
        const bool flac       = format == "FLAC file";
        const bool wave       = format == "WAV file" || format == "BW64 file" || format == "RF64 file";
        if (channels <= 2 || (! flac && ! wave && format != "AIFF file"))
            return fromReader;

        juce::FileInputStream in(file);
        if (in.failedToOpen())
            return fromReader;
        const auto read   = readerOver(in);
        const auto length = (std::uint64_t) in.getTotalLength();

        if (wave)
        {
            // ADM's chna, where there is one, says more than the header can:
            // an ADM file's mask is often 0, or missing. Its common
            // definitions are known; what the file defines for itself, its
            // axml says (adm::read).
            if (const auto chna = adm::waveChunk(read, length, "chna"))
                if (const auto tracks = adm::parseChna(chna->data(), chna->size()))
                {
                    if (const auto stated = adm::statedBy(*tracks, channels))
                        return layoutStated(*stated, channels);
                    const auto axml = adm::waveChunk(read, length, "axml");
                    const auto text = axml ? std::string(axml->begin(), axml->end()) : std::string();
                    if (const auto reading = adm::read(*tracks, text, channels))
                        if (const auto stated = adm::statedBy(*reading))
                            return layoutStated(*stated, channels);
                }
            return fromReader;
        }

        if (flac)
        {
            if (const auto mask = layouttags::flacChannelMask(read, length))
                return layoutStated({ *mask, 0 }, channels);
            if (const auto mask = layouttags::flacDefaultMask(channels); mask != 0)
                return speakers::layoutFromMask(mask, channels);
            return fromReader;
        }

        if (const auto body = layouttags::aiffChannelLayout(read, length))
            if (const auto stated = layouttags::parseCoreAudioLayout(body->data(), body->size(), channels))
                return layoutStated(*stated, channels);
        return fromReader;
    }

    bool sayChannelLayout(const juce::File& file, const juce::AudioChannelSet& layout)
    {
        const int  channels = layout.size();
        const bool numbered = layout.isDiscreteLayout() || layout.getAmbisonicOrder() > 0;
        const auto mask     = numbered ? 0u : speakers::maskFor(layout);
        if (channels <= 2 || (! numbered && mask == 0))
            return false;

        std::vector<std::uint8_t>                       flac;
        std::optional<std::vector<pcmcontainer::Patch>> patches;
        {
            juce::FileInputStream in(file);
            std::uint8_t          magic[4] {};
            if (in.failedToOpen() || in.read(magic, sizeof magic) != (int) sizeof magic)
                return false;

            if (std::memcmp(magic, "fLaC", 4) == 0)
            {
                // Laid out as FLAC's own for that many, nothing needs saying,
                // unless the file says something else already.
                const auto length = (std::uint64_t) in.getTotalLength();
                if (! numbered && mask == layouttags::flacDefaultMask(channels)
                    && layouttags::flacChannelMask(readerOver(in), length).value_or(mask) == mask)
                    return true;

                // Its blocks come first, so the whole file is rewritten behind them.
                flac.resize((std::size_t) in.getTotalLength());
                if (! in.setPosition(0))
                    return false;
                for (std::size_t at = 0; at < flac.size();)
                {
                    const int chunk = (int) std::min<std::size_t>(flac.size() - at, 1u << 24);
                    if (in.read(flac.data() + at, chunk) != chunk)
                        return false;
                    at += (std::size_t) chunk;
                }
            }
            else
            {
                patches = layouttags::aiffChannelPatches(readerOver(in), (std::uint64_t) in.getTotalLength(),
                                                         layouttags::coreAudioLayout({ mask, 0 }, channels));
            }
        }

        if (! flac.empty())
            return layouttags::setFlacChannelMask(flac, mask) && file.replaceWithData(flac.data(), flac.size());
        return patches && applyPatches(file, *patches);
    }

    bool writeAdm(const juce::File& file, const juce::AudioChannelSet& layout, double sampleRate, int bitDepth,
                  const juce::String& name)
    {
        return writeAdm(file, layout, sampleRate, bitDepth, name, {});
    }

    std::optional<adm::Reading> admReadingOf(const juce::File& file)
    {
        juce::FileInputStream in(file);
        if (in.failedToOpen())
            return std::nullopt;
        const auto read   = readerOver(in);
        const auto length = (std::uint64_t) in.getTotalLength();
        const auto chna   = adm::waveChunk(read, length, "chna");
        if (! chna)
            return std::nullopt;
        const auto tracks = adm::parseChna(chna->data(), chna->size());
        if (! tracks)
            return std::nullopt;

        // As many channels as it lists, the most the chna names.
        int channels = 0;
        for (const auto& track : *tracks)
            channels = juce::jmax(channels, track.index); // not std::max: Windows' headers make max a macro here
        const auto axml = adm::waveChunk(read, length, "axml");
        return adm::read(*tracks, axml ? std::string(axml->begin(), axml->end()) : std::string(), channels);
    }

    bool writeAdm(const juce::File& file, const juce::AudioChannelSet& layout, double sampleRate, int bitDepth,
                  const juce::String& name, const std::vector<adm::Object>& objects)
    {
        const int  channels = layout.size();
        const int  order    = layout.getAmbisonicOrder();
        const auto admed    = adm::layoutFor(order > 0 ? 0u : speakers::maskFor(layout), channels, order);
        if (! admed)
            return false;

        // A pack of its own (quad's, 7.0's) is named for the layout.
        const auto packName = channels >= 4 && channels <= 8 ? speakers::mixFormatName(channels)
                                                             : juce::String(channels) + " speakers";
        const auto xml      = adm::axml(*admed, name.toStdString(), packName.toStdString(),
                                        (int) std::lround(sampleRate), bitDepth, objects);
        std::optional<std::vector<pcmcontainer::Patch>> patches;
        {
            juce::FileInputStream in(file);
            if (in.failedToOpen())
                return false;
            patches = adm::appendPatches(readerOver(in), (std::uint64_t) in.getTotalLength(),
                                         { { "chna", adm::chnaBody(*admed, objects) },
                                           { "axml", std::vector<std::uint8_t>(xml.begin(), xml.end()) } });
        }
        return patches && applyPatches(file, *patches);
    }

    bool writeWavPack(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate, int bits,
                      int level, bool dither, const ExportTags& tags, bool noiseShaping,
                      const juce::AudioChannelSet& layout)
    {
        const int channels = audio.getNumChannels();
        const int frames   = audio.getNumSamples();
        if (channels <= 0 || frames <= 0 || sampleRate <= 0.0)
            return false;
        bits = bits == 16 ? 16 : bits == 32 ? 32 : 24;

        juce::MemoryOutputStream bytes;
        auto blockOut = [](void* id, void* data, int32_t count)
        {
            return static_cast<juce::MemoryOutputStream*>(id)->write(data, (size_t) count) ? 1 : 0;
        };

        auto* context = WavpackOpenFileOutput(blockOut, &bytes, nullptr);
        if (context == nullptr)
            return false;

        WavpackConfig config {};
        config.num_channels     = channels;
        config.channel_mask     = channels == 1 ? 4 : channels == 2 ? 3
                                                          : (int) speakers::maskFor(speakers::layoutFor(layout, channels));
        config.sample_rate      = (int32_t) std::lround(sampleRate);
        config.bytes_per_sample = bits / 8;
        config.bits_per_sample  = bits;
        config.float_norm_exp   = bits == 32 ? 127 : 0;
        static constexpr int kLevelFlags[] { CONFIG_FAST_FLAG, 0, CONFIG_HIGH_FLAG, CONFIG_HIGH_FLAG | CONFIG_VERY_HIGH_FLAG };
        config.flags |= kLevelFlags[juce::jlimit(0, 3, level)];

        bool ok = WavpackSetConfiguration64(context, &config, frames, nullptr) && WavpackPackInit(context);

        // A block at a time, interleaved as WavPack takes it.
        constexpr int        kBlock = 8192;
        std::vector<int32_t> interleaved((size_t) kBlock * (size_t) channels);
        TpdfDither           ditherer(bits);
        std::vector<NoiseShapedDither> shapers;
        if (dither && noiseShaping && bits < 32)
            for (int ch = 0; ch < channels; ++ch)
                shapers.emplace_back(bits, sampleRate, 0x9E3779B9u + 0x1000193u * (uint32_t) ch);
        const double         scale = (double) ((int64_t) 1 << (bits - 1));
        for (int at = 0; ok && at < frames; at += kBlock)
        {
            const int n = juce::jmin(kBlock, frames - at);
            for (int i = 0; i < n; ++i)
                for (int ch = 0; ch < channels; ++ch)
                {
                    float x = audio.getSample(ch, at + i);
                    auto& out = interleaved[(size_t) (i * channels + ch)];
                    if (bits == 32)
                        std::memcpy(&out, &x, 4);
                    else
                    {
                        if (! shapers.empty())
                            x = shapers[(size_t) ch].processSample(x);
                        else if (dither)
                            x = ditherer.processSample(x);
                        out = (int32_t) juce::jlimit(-scale, scale - 1.0, std::round((double) x * scale));
                    }
                }
            ok = WavpackPackSamples(context, interleaved.data(), (uint32_t) n) != 0;
        }
        ok = ok && WavpackFlushSamples(context);

        // APEv2 tags, as WavPack players read them.
        if (ok && ! tags.empty())
        {
            const std::pair<const char*, const juce::String*> items[] {
                { "Title", &tags.title }, { "Artist", &tags.artist }, { "Album", &tags.album }, { "Year", &tags.year },
                { "Genre", &tags.genre }, { "Comment", &tags.comment }, { "Track", &tags.track },
            };
            for (const auto& [key, value] : items)
                if (value->isNotEmpty())
                    WavpackAppendTagItem(context, key, value->toRawUTF8(), (int) value->getNumBytesAsUTF8());

            juce::MemoryBlock image;
            if (tags.coverArt.existsAsFile() && tags.coverArt.loadFileAsData(image) && image.getSize() > 0)
            {
                juce::MemoryOutputStream item; // "name\0" then the image
                item.write(tags.coverArt.getFileName().toRawUTF8(), tags.coverArt.getFileName().getNumBytesAsUTF8() + 1);
                item.write(image.getData(), image.getSize());
                WavpackAppendBinaryTagItem(context, "Cover Art (Front)", static_cast<const char*>(item.getData()),
                                           (int) item.getDataSize());
            }
            ok = WavpackWriteTag(context) != 0;
        }
        WavpackCloseFile(context);

        return ok && file.replaceWithData(bytes.getData(), bytes.getDataSize());
    }

    bool writeOpus(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate, int bitrateKbps,
                   const ExportTags& tags)
    {
        const int sourceFrames = audio.getNumSamples();
        if (audio.getNumChannels() <= 0 || sourceFrames <= 0 || sampleRate <= 0.0)
            return false;
        const int channels = juce::jmin(2, audio.getNumChannels());

        // Opus runs at 48 kHz: anything else is resampled first.
        std::vector<std::vector<float>> pcm((size_t) channels);
        for (int ch = 0; ch < channels; ++ch)
        {
            pcm[(size_t) ch].assign(audio.getReadPointer(ch), audio.getReadPointer(ch) + sourceFrames);
            if (std::abs(sampleRate - 48000.0) > 0.5)
                pcm[(size_t) ch] = Resampler(sampleRate, 48000.0).processAll(pcm[(size_t) ch]);
        }
        const int frames = (int) pcm[0].size();

        int  error   = 0;
        auto encoder = opus_encoder_create(48000, channels, OPUS_APPLICATION_AUDIO, &error);
        if (encoder == nullptr)
            return false;
        opus_encoder_ctl(encoder, OPUS_SET_BITRATE(juce::jlimit(16, 512, bitrateKbps) * 1000));
        opus_int32 preSkip = 0;
        opus_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD(&preSkip));

        juce::MemoryOutputStream bytes;
        ogg_stream_state         stream;
        ogg_stream_init(&stream, (int) juce::Random::getSystemRandom().nextInt());

        const auto writePages = [&](bool flush)
        {
            ogg_page page;
            while ((flush ? ogg_stream_flush(&stream, &page) : ogg_stream_pageout(&stream, &page)) != 0)
            {
                bytes.write(page.header, (size_t) page.header_len);
                bytes.write(page.body, (size_t) page.body_len);
            }
        };
        const auto submit = [&](const void* data, size_t size, ogg_int64_t granule, bool bos, bool eos, ogg_int64_t number)
        {
            ogg_packet packet {};
            packet.packet     = static_cast<unsigned char*>(const_cast<void*>(data));
            packet.bytes      = (long) size;
            packet.b_o_s      = bos ? 1 : 0;
            packet.e_o_s      = eos ? 1 : 0;
            packet.granulepos = granule;
            packet.packetno   = number;
            ogg_stream_packetin(&stream, &packet);
        };

        // OpusHead: version, channels, pre-skip, the original rate, no gain,
        // mapping family 0.
        {
            juce::MemoryOutputStream head;
            head.write("OpusHead", 8);
            head.writeByte(1);
            head.writeByte((char) channels);
            head.writeShort((short) preSkip);
            head.writeInt((int) std::lround(sampleRate));
            head.writeShort(0);
            head.writeByte(0);
            submit(head.getData(), head.getDataSize(), 0, true, false, 0);
            writePages(true);
        }

        // OpusTags: Vorbis comments, and the cover as METADATA_BLOCK_PICTURE.
        {
            auto comments = tags::vorbisComments(tags);
            if (const auto picture = tags::pictureBlock(tags); picture.getSize() > 0)
                comments.add("METADATA_BLOCK_PICTURE=" + juce::Base64::toBase64(picture.getData(), picture.getSize()));
            juce::MemoryOutputStream tagPacket;
            tagPacket.write("OpusTags", 8);
            const juce::String vendor = juce::String("SoundSplice (") + opus_get_version_string() + ")";
            tagPacket.writeInt((int) vendor.getNumBytesAsUTF8());
            tagPacket.write(vendor.toRawUTF8(), vendor.getNumBytesAsUTF8());
            tagPacket.writeInt(comments.size());
            for (const auto& comment : comments)
            {
                tagPacket.writeInt((int) comment.getNumBytesAsUTF8());
                tagPacket.write(comment.toRawUTF8(), comment.getNumBytesAsUTF8());
            }
            submit(tagPacket.getData(), tagPacket.getDataSize(), 0, false, false, 1);
            writePages(true);
        }

        constexpr int              packetFrames = 960; // 20 ms
        std::vector<float>         block((size_t) (packetFrames * channels));
        std::vector<unsigned char> encoded(4000);
        ogg_int64_t                number = 2;
        bool                       ok     = true;

        // Encoded past the end, to flush the encoder's lookahead out.
        for (int at = 0; ok && at < frames + preSkip; at += packetFrames, ++number)
        {
            for (int n = 0; n < packetFrames; ++n)
                for (int ch = 0; ch < channels; ++ch)
                    block[(size_t) (n * channels + ch)] = at + n < frames ? pcm[(size_t) ch][(size_t) (at + n)] : 0.0f;

            const int size = opus_encode_float(encoder, block.data(), packetFrames, encoded.data(), (opus_int32) encoded.size());
            if (size <= 0)
            {
                ok = false;
                break;
            }
            const bool last = at + packetFrames >= frames + preSkip;
            // A granule position counts decoded samples, pre-skip included;
            // the last one says where the audio really ends.
            submit(encoded.data(), (size_t) size, last ? preSkip + frames : at + packetFrames, false, last, number);
            writePages(false);
        }
        writePages(true);

        ogg_stream_clear(&stream);
        opus_encoder_destroy(encoder);
        return ok && file.replaceWithData(bytes.getData(), bytes.getDataSize());
    }
}

bool audioformats::writeM4a(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate, int bitrateKbps)
{
   #if JUCE_WINDOWS
    const int    channels = juce::jmin(2, audio.getNumChannels());
    const int    frames   = audio.getNumSamples();
    const UINT32 rate     = (UINT32) std::lround(sampleRate);
    if (channels <= 0 || frames <= 0 || (rate != 44100 && rate != 48000) || ! MediaFoundationReader::ensureCom())
        return false;

    file.deleteFile();
    IMFSinkWriter* writer = nullptr;
    if (FAILED(MFCreateSinkWriterFromURL(file.getFullPathName().toWideCharPointer(), nullptr, nullptr, &writer)))
        return false;

    const auto audioType = [&](bool aac)
    {
        IMFMediaType* type = nullptr;
        MFCreateMediaType(&type);
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        type->SetGUID(MF_MT_SUBTYPE, aac ? MFAudioFormat_AAC : MFAudioFormat_PCM);
        type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
        type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32) channels);
        if (aac)
            type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32) juce::jlimit(96, 192, bitrateKbps) * 125);
        else
        {
            type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, (UINT32) channels * 2);
            type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, rate * (UINT32) channels * 2);
        }
        return type;
    };

    DWORD stream = 0;
    auto* out = audioType(true);
    auto* in  = audioType(false);
    bool  ok  = SUCCEEDED(writer->AddStream(out, &stream)) && SUCCEEDED(writer->SetInputMediaType(stream, in, nullptr))
             && SUCCEEDED(writer->BeginWriting());
    out->Release();
    in->Release();

    // 16-bit in, dithered, a tenth of a second at a time.
    TpdfDither    dither[2] { TpdfDither(16, 0x9E3779B9u), TpdfDither(16, 0x2545F491u) };
    const int     block = (int) rate / 10;
    for (int at = 0; ok && at < frames; at += block)
    {
        const int       n      = juce::jmin(block, frames - at);
        IMFMediaBuffer* buffer = nullptr;
        if (FAILED(MFCreateMemoryBuffer((DWORD) (n * channels * 2), &buffer)))
        {
            ok = false;
            break;
        }
        BYTE* data = nullptr;
        buffer->Lock(&data, nullptr, nullptr);
        auto* pcm = reinterpret_cast<int16_t*>(data);
        for (int i = 0; i < n; ++i)
            for (int ch = 0; ch < channels; ++ch)
            {
                const float x = dither[ch].processSample(audio.getSample(ch, at + i));
                pcm[i * channels + ch] = (int16_t) juce::jlimit(-32768L, 32767L, std::lround(x * 32768.0f));
            }
        buffer->Unlock();
        buffer->SetCurrentLength((DWORD) (n * channels * 2));

        IMFSample* sample = nullptr;
        MFCreateSample(&sample);
        sample->AddBuffer(buffer);
        sample->SetSampleTime((LONGLONG) ((double) at * 1.0e7 / rate));
        sample->SetSampleDuration((LONGLONG) ((double) n * 1.0e7 / rate));
        ok = SUCCEEDED(writer->WriteSample(stream, sample));
        sample->Release();
        buffer->Release();
    }
    ok = ok && SUCCEEDED(writer->Finalize());
    writer->Release();
    return ok;
   #elif JUCE_MAC
    // Core Audio's own AAC encoder, through ExtAudioFile: it's given float
    // and converts, so there's no dither to do.
    const int  channels = juce::jmin(2, audio.getNumChannels());
    const int  frames   = audio.getNumSamples();
    const long rate     = std::lround(sampleRate);
    if (channels <= 0 || frames <= 0 || (rate != 44100 && rate != 48000))
        return false;

    AudioStreamBasicDescription aac {};
    aac.mSampleRate       = (Float64) rate;
    aac.mFormatID         = kAudioFormatMPEG4AAC;
    aac.mChannelsPerFrame = (UInt32) channels;
    aac.mFramesPerPacket  = 1024;

    const auto path = file.getFullPathName();
    CFURLRef   url  = CFURLCreateFromFileSystemRepresentation(nullptr, (const UInt8*) path.toRawUTF8(),
                                                             (CFIndex) path.getNumBytesAsUTF8(), false);
    if (url == nullptr)
        return false;
    ExtAudioFileRef out    = nullptr;
    const OSStatus  opened = ExtAudioFileCreateWithURL(url, kAudioFileM4AType, &aac, nullptr, kAudioFileFlags_EraseFile, &out);
    CFRelease(url);
    if (opened != noErr || out == nullptr)
        return false;

    AudioStreamBasicDescription pcm {};
    pcm.mSampleRate       = (Float64) rate;
    pcm.mFormatID         = kAudioFormatLinearPCM;
    pcm.mFormatFlags      = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
    pcm.mBitsPerChannel   = 32;
    pcm.mChannelsPerFrame = (UInt32) channels;
    pcm.mFramesPerPacket  = 1;
    pcm.mBytesPerFrame    = 4; // a channel's, as it's planar
    pcm.mBytesPerPacket   = 4;
    bool ok = ExtAudioFileSetProperty(out, kExtAudioFileProperty_ClientDataFormat, sizeof pcm, &pcm) == noErr;

    // The bit rate is the encoder's, so it's set on the converter, which
    // ExtAudioFile is then told to take up again.
    AudioConverterRef converter = nullptr;
    UInt32            size      = sizeof converter;
    if (ok && ExtAudioFileGetProperty(out, kExtAudioFileProperty_AudioConverter, &size, &converter) == noErr && converter != nullptr)
    {
        UInt32 bitrate = (UInt32) bitrateKbps * 1000u;
        if (AudioConverterSetProperty(converter, kAudioConverterEncodeBitRate, sizeof bitrate, &bitrate) == noErr)
        {
            CFArrayRef config = nullptr;
            ExtAudioFileSetProperty(out, kExtAudioFileProperty_ConverterConfig, sizeof config, &config);
        }
    }

    constexpr int        kBlock = 4096;
    std::vector<uint8_t> list(offsetof(AudioBufferList, mBuffers) + sizeof(AudioBuffer) * (size_t) channels);
    auto*                buffers = reinterpret_cast<AudioBufferList*>(list.data());
    for (int at = 0; ok && at < frames; at += kBlock)
    {
        const int n             = juce::jmin(kBlock, frames - at);
        buffers->mNumberBuffers = (UInt32) channels;
        for (int ch = 0; ch < channels; ++ch)
        {
            buffers->mBuffers[ch].mNumberChannels = 1;
            buffers->mBuffers[ch].mDataByteSize   = (UInt32) n * 4u;
            buffers->mBuffers[ch].mData           = const_cast<float*>(audio.getReadPointer(ch, at));
        }
        ok = ExtAudioFileWrite(out, (UInt32) n, buffers) == noErr;
    }
    ok = ExtAudioFileDispose(out) == noErr && ok;
    return ok;
   #else
    // No system encoder: VisualOn's, where it's built in (writeM4aPortable).
    return writeM4aPortable(file, audio, sampleRate, bitrateKbps);
   #endif
}

bool audioformats::writeM4aPortable(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate,
                                    int bitrateKbps)
{
   #if SOUNDSPLICE_VOAACENC
    const int channels = audio.getNumChannels();
    const int rate     = (int) std::lround(sampleRate);
    const int total    = audio.getNumSamples();
    if (channels < 1 || channels > 2 || total <= 0 || ! mp4writer::sampleRateIndex(rate))
        return false;

    VO_AUDIO_CODECAPI api {};
    if (voGetAACEncAPI(&api) != VO_ERR_NONE)
        return false;
    VO_MEM_OPERATOR memory {};
    memory.Alloc = cmnMemAlloc;
    memory.Copy  = cmnMemCopy;
    memory.Free  = cmnMemFree;
    memory.Set   = cmnMemSet;
    memory.Check = cmnMemCheck;
    VO_CODEC_INIT_USERDATA user {};
    user.memflag = VO_IMF_USERMEMOPERATOR;
    user.memData = &memory;
    VO_HANDLE handle = nullptr;
    if (api.Init(&handle, VO_AUDIO_CodingAAC, &user) != VO_ERR_NONE || handle == nullptr)
        return false;
    const std::unique_ptr<void, std::function<void(void*)>> release(handle, [&api](void* h) { api.Uninit(h); });

    AACENC_PARAM params {};
    params.sampleRate = rate;
    params.bitRate    = juce::jlimit(32, 320, bitrateKbps) * 1000;
    params.nChannels  = (short) channels;
    params.adtsUsed   = 0; // raw frames: the MP4 says what they are
    if (api.SetParam(handle, VO_PID_AAC_ENCPARAM, &params) != VO_ERR_NONE)
        return false;

    mp4writer::AacStream stream;
    stream.sampleRate   = rate;
    stream.channels     = channels;
    stream.bitrate      = params.bitRate;
    stream.encoderDelay = kVoAacEncDelay;
    stream.samples      = total;

    // A frame of 16-bit PCM at a time, then silence until the delay and the
    // last of the audio have come out.
    constexpr int                 kFrame = mp4writer::kFrameLength;
    const int                     feeds  = (total + kVoAacEncDelay + kFrame - 1) / kFrame + 1;
    std::vector<std::int16_t>     pcm((size_t) (kFrame * channels));
    std::vector<std::uint8_t>     out(20480);
    for (int f = 0; f < feeds; ++f)
    {
        for (int i = 0; i < kFrame; ++i)
        {
            const int at = f * kFrame + i;
            for (int c = 0; c < channels; ++c)
            {
                const float v = at < total ? juce::jlimit(-1.0f, 1.0f, audio.getSample(c, at)) : 0.0f;
                pcm[(size_t) (i * channels + c)] = (std::int16_t) std::lround(v * 32767.0f);
            }
        }
        VO_CODECBUFFER input {};
        input.Buffer = reinterpret_cast<VO_PBYTE>(pcm.data());
        input.Length = (VO_U32) (pcm.size() * sizeof(std::int16_t));
        if (api.SetInputData(handle, &input) != VO_ERR_NONE)
            return false;

        // Every frame it has for that input.
        for (;;)
        {
            VO_CODECBUFFER      output {};
            VO_AUDIO_OUTPUTINFO info {};
            output.Buffer      = out.data();
            output.Length      = (VO_U32) out.size();
            const auto result  = api.GetOutputData(handle, &output, &info);
            if (result == VO_ERR_INPUT_BUFFER_SMALL)
                break;
            if (result != VO_ERR_NONE)
                return false;
            if (output.Length > 0)
                stream.frames.emplace_back(out.begin(), out.begin() + output.Length);
        }
    }

    const auto bytes = mp4writer::m4a(stream);
    return bytes && file.replaceWithData(bytes->data(), bytes->size());
   #else
    juce::ignoreUnused(file, audio, sampleRate, bitrateKbps);
    return false;
   #endif
}

} // namespace soundsplice::engine
