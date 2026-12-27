#pragma once

#include <memory>
#include <optional>

#include <juce_audio_formats/juce_audio_formats.h>

#include "engine/ExportTags.h"
#include "engine/AudioFormats.h"
#include "engine/Dither.h"
#include "engine/Mp3Encoder.h"
#include "engine/SpeakerLayout.h"

namespace soundsplice::engine
{
/**
    Writing a rendered mix to a file, in whichever format was asked for.

    One place that knows what each format can and cannot do, so the export
    dialog can be built from these queries rather than from a second, parallel
    table of its own. That matters more than it sounds: an unsupported
    combination (FLAC at 32 bits, say) doesn't fail loudly, it returns a null
    writer - and it does so at the *end* of a long render, after the work is
    already done. A UI that can't offer the bad combination in the first place
    is the fix.
*/
enum class ExportFormat
{
    Wav = 0,
    Aiff,
    Flac,
    OggVorbis,
    Mp3,
    Opus,
    WavPack,
    M4a, // the system's AAC encoder on Windows and macOS, VisualOn's on Linux (see writeM4a)
    Wave64,
    Bw64, // JUCE's WAV, its header made BW64's (see convertToBw64)
};

/** How many formats this platform can export: M4A only where there's an AAC
    encoder to write it with - the system's, or VisualOn's built in. */
#if JUCE_WINDOWS || JUCE_MAC || SOUNDSPLICE_VOAACENC
inline constexpr int kNumExportFormats = 10;
#else
inline constexpr int kNumExportFormats = 9;
#endif

/** In the order the export dialog lists them. */
inline const std::array<ExportFormat, kNumExportFormats>& allExportFormats()
{
    static const std::array<ExportFormat, kNumExportFormats> formats {
        ExportFormat::Wav, ExportFormat::Aiff, ExportFormat::Bw64, ExportFormat::Wave64,
        ExportFormat::Flac, ExportFormat::WavPack, ExportFormat::OggVorbis, ExportFormat::Opus, ExportFormat::Mp3,
       #if JUCE_WINDOWS || JUCE_MAC || SOUNDSPLICE_VOAACENC
        ExportFormat::M4a,
       #endif
    };
    return formats;
}

/** What an export writes: the master mix, the individual tracks, or both. */
enum class ExportContents
{
    MasterMix = 0,
    MasterMixAndStems,
    StemsOnly
};

inline constexpr int kNumExportContents = 3;

inline juce::String displayNameFor (ExportContents contents)
{
    switch (contents)
    {
        case ExportContents::MasterMix:         return "Master mix";
        case ExportContents::MasterMixAndStems: return "Master mix + stems";
        case ExportContents::StemsOnly:         return "Stems only";
    }
    return "Master mix";
}

inline bool writesMasterMix (ExportContents contents)
{
    return contents != ExportContents::StemsOnly;
}

inline bool writesStems (ExportContents contents)
{
    return contents != ExportContents::MasterMix;
}

struct ExportOptions
{
    ExportFormat   format   = ExportFormat::Wav;
    ExportContents contents = ExportContents::MasterMix;

    /** 16, 24, or 32. For the PCM formats, 32 means IEEE float rather than
        32-bit integer - a float file is what you want when the mix will be
        processed further, since it cannot clip on the way out. Ignored by the
        formats where usesBitDepth() is false. */
    int          bitsPerSample = 24;

    double       sampleRate    = 48000.0;

    /** Index into qualityOptionsFor(format). Ignored where that is empty. */
    int          qualityIndex  = 3;

    /** Adds TPDF dither before the writer quantises - see engine::TpdfDither.
        On by default, because reducing a float mix to a fixed word length
        without it adds distortion rather than noise, and the place it is heard
        is fades and reverb tails.

        Worth turning off in one case: when the file is going to be processed
        again somewhere else, since dithering twice adds the noise twice. It is
        ignored where nothing is quantised - 32-bit float, and the lossy
        formats, which do their own thing entirely. */
    bool         dither        = true;

    /** With dither: shape its noise out of the ear's most sensitive band
        (engine::NoiseShapedDither). For a 16-bit master, mostly. */
    bool         noiseShaping  = false;

    /** Loudness-normalize on export (engine/ExportLoudness.h): the mix
        brought to this many LUFS with its true peak held under
        truePeakCeilingDb. 0 leaves the loudness as it is. */
    double       loudnessLufs      = 0.0;
    double       truePeakCeilingDb = -1.0;

    /** Tags and chapters, in whichever form the format has (ExportTags.h).
        Empty writes none. */
    ExportTags   tags;

    /** The speakers a buffer of more than two channels is for: a surround
        mix's, or a file's own. Empty means speakers::defaultLayout's for
        that many, which is what every Multitrack mix format is. */
    juce::AudioChannelSet channelLayout;

    /** For BW64: ADM objects after the bed of channelLayout's speakers - the
        buffer's channels past those, each object's one or two in order -
        with where each is over time (adm::Object). Empty for the bed alone. */
    std::vector<adm::Object> admObjects;

    /** What the export asks for: a BW64 mix's tracks panned around written
        as ADM objects after the bed rather than panned into it, which the
        export then fills admObjects in for (app/AdmObjects.h). */
    bool pannedAsObjects = false;
};

/** Whether @p format can hold @p channels channels as they are: the PCM
    formats, FLAC (up to eight, in the WAV order a mix is in) and WavPack
    can; MP3, Opus, Vorbis and M4A are written in stereo here, so a wider
    mix is folded down for them (channelsForExport). */
inline bool keepsChannels (ExportFormat format, int channels)
{
    if (channels <= 2)
        return true;

    switch (format)
    {
        case ExportFormat::Wav:
        case ExportFormat::Aiff:
        case ExportFormat::Wave64:
        case ExportFormat::Bw64:
        case ExportFormat::WavPack:  return true;
        case ExportFormat::Flac:     return channels <= 8;
        case ExportFormat::OggVorbis:
        case ExportFormat::Mp3:
        case ExportFormat::Opus:
        case ExportFormat::M4a:      return false;
    }
    return false;
}

/** @p buffer as @p options's format will hold it: as it is, or a mix of
    more than two channels folded down to stereo (ITU-R BS.775) for a
    format that can't keep them. Called before loudness is measured, so
    what's measured is what's written. */
inline juce::AudioBuffer<float> channelsForExport (const juce::AudioBuffer<float>& buffer, const ExportOptions& options)
{
    if (keepsChannels (options.format, buffer.getNumChannels()))
        return buffer;
    return speakers::foldToStereo (buffer, options.channelLayout);
}

/** The file extension, without the dot. BW64 shares WAV's: BS.2088 names
    its files .wav, and that's what the tools that read them look for. */
inline juce::String extensionFor (ExportFormat format)
{
    switch (format)
    {
        case ExportFormat::Wav:       return "wav";
        case ExportFormat::Aiff:      return "aiff";
        case ExportFormat::Flac:      return "flac";
        case ExportFormat::OggVorbis: return "ogg";
        case ExportFormat::Mp3:       return "mp3";
        case ExportFormat::Opus:      return "opus";
        case ExportFormat::WavPack:   return "wv";
        case ExportFormat::M4a:       return "m4a";
        case ExportFormat::Wave64:    return "w64";
        case ExportFormat::Bw64:      return "wav";
    }
    return "wav";
}

/** A name for the format no other format has, for keeping a choice in a
    preset or a queue: the extension, but "bw64" for BW64, whose extension
    is WAV's. */
inline juce::String keyFor (ExportFormat format)
{
    return format == ExportFormat::Bw64 ? juce::String ("bw64") : extensionFor (format);
}

/** The format @p key names (keyFor), if any. */
inline std::optional<ExportFormat> exportFormatForKey (const juce::String& key)
{
    for (const auto format : allExportFormats())
        if (keyFor (format) == key)
            return format;
    return std::nullopt;
}

/** The format a file named @p file is written in: the first whose extension
    it has, so a .wav is WAV rather than BW64, or else whose key it has (a
    .bw64 is BW64). Nothing for any other name. */
inline std::optional<ExportFormat> exportFormatForFile (const juce::File& file)
{
    for (const auto format : allExportFormats())
        if (file.hasFileExtension (extensionFor (format)))
            return format;
    for (const auto format : allExportFormats())
        if (file.hasFileExtension (keyFor (format)))
            return format;
    return std::nullopt;
}

/** What the format is called in the export dialog, with the trade it makes -
    a format list that just says "FLAC" assumes the reader already knows. */
inline juce::String displayNameFor (ExportFormat format)
{
    switch (format)
    {
        case ExportFormat::Wav:       return "WAV (uncompressed)";
        case ExportFormat::Aiff:      return "AIFF (uncompressed)";
        case ExportFormat::Flac:      return "FLAC (lossless, compressed)";
        case ExportFormat::OggVorbis: return "Ogg Vorbis (lossy)";
        case ExportFormat::Mp3:       return "MP3 (lossy)";
        case ExportFormat::Opus:      return "Opus (lossy, best for speech and streaming)";
        case ExportFormat::WavPack:   return "WavPack (lossless, compressed)";
        case ExportFormat::M4a:       return "M4A / AAC (lossy, for Apple devices and podcasts)";
        case ExportFormat::Wave64:    return "Wave64 (uncompressed, past 4 GB)";
        case ExportFormat::Bw64:      return "BW64 (broadcast WAV with ADM, past 4 GB)";
    }
    return "WAV";
}

namespace detail
{
    inline std::unique_ptr<juce::AudioFormat> audioFormatFor (ExportFormat format)
    {
        switch (format)
        {
            case ExportFormat::Wav:
            case ExportFormat::Bw64:      return std::make_unique<juce::WavAudioFormat>();
            case ExportFormat::Wave64:    return audioformats::createWave64Format();
            case ExportFormat::Aiff:      return std::make_unique<juce::AiffAudioFormat>();
            case ExportFormat::Flac:      return std::make_unique<juce::FlacAudioFormat>();
            case ExportFormat::OggVorbis: return std::make_unique<juce::OggVorbisAudioFormat>();
            case ExportFormat::Mp3:       return std::make_unique<Mp3AudioFormat>();
            case ExportFormat::Opus:
            case ExportFormat::WavPack:
            case ExportFormat::M4a:       break; // written by their own libraries: see writeAudioFile
        }
        return nullptr;
    }
}

/** Whether a bit depth means anything for this format. False for the lossy
    ones, which store frequency-domain data and have no sample depth at all. */
inline bool usesBitDepth (ExportFormat format)
{
    return format == ExportFormat::Wav
        || format == ExportFormat::Aiff
        || format == ExportFormat::Bw64
        || format == ExportFormat::Wave64
        || format == ExportFormat::Flac
        || format == ExportFormat::WavPack;
}

/** The bit depths this format can actually write, out of the ones worth
    offering.

    Asked of the codec rather than hand-listed. A hand-written table here was
    wrong twice on its first outing - it claimed 32 bits for AIFF, which JUCE's
    writer refuses - and the failure mode is the bad kind: a null writer at the
    *end* of a long render, after all the work is done. The codec is the only
    thing that actually knows.

    8-bit is filtered out rather than offered: WAV and AIFF can both write it,
    and nobody exporting a finished mix wants it. */
inline juce::Array<int> possibleBitDepths (ExportFormat format)
{
    if (! usesBitDepth (format))
        return {};

    static const juce::Array<int> worthOffering { 16, 24, 32 };
    if (format == ExportFormat::WavPack)
        return worthOffering; // its library takes any of them

    juce::Array<int> depths;
    if (auto codec = detail::audioFormatFor (format))
        for (int bits : codec->getPossibleBitDepths())
            if (worthOffering.contains (bits))
                depths.add (bits);

    return depths;
}

/** The sample rates this format can write, out of the ones worth offering.

    Per format, not global: MPEG Layer III stops at 48kHz, so a single shared
    list would put 88.2 and 96 in front of someone choosing MP3 and fail at the
    end of the render. */
inline juce::Array<int> possibleSampleRates (ExportFormat format)
{
    // 44.1 and 48 are the two that matter; the higher pair is for handing work
    // to someone else's session.
    static const juce::Array<int> worthOffering { 44100, 48000, 88200, 96000 };
    if (format == ExportFormat::WavPack)
        return worthOffering;
    if (format == ExportFormat::Opus)
        return { 48000 }; // what Opus always runs at
    if (format == ExportFormat::M4a)
        return { 44100, 48000 }; // what the system's AAC encoder takes, and so VisualOn's too

    juce::Array<int> rates;
    if (auto codec = detail::audioFormatFor (format))
        for (int rate : codec->getPossibleSampleRates())
            if (worthOffering.contains (rate))
                rates.add (rate);

    return rates;
}

/** Human-readable quality settings, or empty for the lossless formats where
    quality is not a choice. */
inline juce::StringArray qualityOptionsFor (ExportFormat format)
{
    if (format == ExportFormat::WavPack)
        return { "Fast", "Normal", "High", "Very high" }; // how hard it compresses: the audio is the same
    if (format == ExportFormat::Opus)
        return { "64 kbps", "96 kbps", "128 kbps", "160 kbps", "192 kbps", "256 kbps" };
    if (format == ExportFormat::M4a)
        return { "96 kbps", "128 kbps", "160 kbps", "192 kbps" };
    if (usesBitDepth (format))
        return {};

    if (auto codec = detail::audioFormatFor (format))
        return codec->getQualityOptions();

    return {};
}

namespace detail
{
    /** Whether the export will actually quantise, which is the only case where
        dither means anything. 32-bit is float, and the lossy formats discard
        the concept of a sample depth altogether. */
    inline bool willQuantise (const ExportOptions& options, int bits)
    {
        return usesBitDepth (options.format) && bits < 32;
    }

    /**
        Pushes @p buffer through @p writer, dithering on the way if the export
        is going to quantise.

        Block at a time rather than in one call, because dither has to be added
        to a *copy* - the caller's mix is const, and rightly so - and copying a
        whole export doubles its memory for as long as the write takes. A
        ten-minute stereo master at 96k is over 400MB, so the difference
        between a block and the lot is not academic.
    */
    inline bool writeSamples (juce::AudioFormatWriter& writer,
                              const juce::AudioBuffer<float>& buffer,
                              const ExportOptions& options)
    {
        const int total = buffer.getNumSamples();

        if (! willQuantise (options, options.bitsPerSample) || ! options.dither)
            return writer.writeFromAudioSampleBuffer (buffer, 0, total);

        constexpr int kBlock = 8192;

        const int  channels = buffer.getNumChannels();
        TpdfDither dither (options.bitsPerSample);

        // Shaped: one per channel, each with its own feedback and its own
        // noise (seeded apart, so the channels' noise isn't correlated).
        std::vector<NoiseShapedDither> shapers;
        if (options.noiseShaping)
            for (int ch = 0; ch < channels; ++ch)
                shapers.emplace_back (options.bitsPerSample, options.sampleRate, 0x9E3779B9u + 0x1000193u * (uint32_t) ch);

        juce::AudioBuffer<float> block (channels, juce::jmin (kBlock, total));

        for (int pos = 0; pos < total; pos += kBlock)
        {
            const int n = juce::jmin (kBlock, total - pos);
            block.setSize (channels, n, false, false, true);

            for (int ch = 0; ch < channels; ++ch)
            {
                const auto* in  = buffer.getReadPointer (ch, pos);
                auto*       out = block.getWritePointer (ch);

                // One draw per sample per channel, so the channels get
                // independent noise. Sharing it would put a correlated hiss
                // dead centre in the stereo image, which is exactly where a
                // listener notices it.
                if (! shapers.empty())
                    for (int i = 0; i < n; ++i)
                        out[i] = shapers[(size_t) ch].processSample (in[i]);
                else
                    for (int i = 0; i < n; ++i)
                        out[i] = dither.processSample (in[i]);
            }

            if (! writer.writeFromAudioSampleBuffer (block, 0, n))
                return false;
        }

        return true;
    }
}

/**
    Writes @p buffer to @p file. Returns false, and leaves no file behind, on
    any failure.

    Deleting a failed export rather than leaving a truncated one is deliberate:
    a zero-byte or half-written .wav in the place the user chose looks like a
    successful export until they try to play it.
*/
inline bool writeAudioFile (const juce::File& file,
                            const juce::AudioBuffer<float>& buffer,
                            const ExportOptions& options)
{
    if (buffer.getNumSamples() <= 0 || buffer.getNumChannels() <= 0)
        return false;

    // A mix wider than the format holds, folded down here if the caller
    // hasn't already (channelsForExport).
    if (! keepsChannels (options.format, buffer.getNumChannels()))
        return writeAudioFile (file, speakers::foldToStereo (buffer, options.channelLayout), options);

    if (options.format == ExportFormat::M4a)
    {
        // The system's writer can't tag, so the tags go in afterwards.
        static constexpr int kM4aKbps[] { 96, 128, 160, 192 };
        const bool ok = audioformats::writeM4a (file, buffer, options.sampleRate,
                                                kM4aKbps[juce::jlimit (0, 3, options.qualityIndex)])
                     && tags::finishFile (file, false, false, options.tags, true);
        if (! ok)
            file.deleteFile();
        return ok;
    }

    // The two written by their own libraries.
    if (options.format == ExportFormat::WavPack || options.format == ExportFormat::Opus)
    {
        static constexpr int kOpusKbps[] { 64, 96, 128, 160, 192, 256 };
        const bool ok = options.format == ExportFormat::WavPack
                          ? audioformats::writeWavPack (file, buffer, options.sampleRate, options.bitsPerSample,
                                                        options.qualityIndex, options.dither, options.tags, options.noiseShaping,
                                                        options.channelLayout)
                          : audioformats::writeOpus (file, buffer, options.sampleRate,
                                                     kOpusKbps[juce::jlimit (0, 5, options.qualityIndex)], options.tags);
        if (! ok)
            file.deleteFile();
        return ok;
    }

    auto format = detail::audioFormatFor (options.format);
    if (format == nullptr)
        return false;

    file.deleteFile();

    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    if (stream == nullptr)
        return false;

    // The depth the writer will really use, which is not always the one asked
    // for — possibleBitDepths clamps it. Dither has to be scaled to what is
    // actually written or it is the wrong size.
    int resolvedBits = options.bitsPerSample;

    // BW64 is a WAV until it's written, so it takes WAV's tags: BWF, iXML
    // and INFO. Wave64 takes none.
    // More than two channels are said to be for their speakers, where the
    // format can say: given only a count, JUCE's WAV writer would choose
    // speakers of its own (its 7.1 isn't the one a WAV holds). Numbered
    // channels are marked so after the write (markDiscreteChannels), and
    // FLAC's and AIFF's channels, which their writers take only a count of,
    // too (sayChannelLayout).
    const int  channels   = buffer.getNumChannels();
    // Ambisonics has no WAV speakers to say: AmbiX in a WAV is its channels,
    // numbered, in ACN order.
    //
    // With ADM objects after the bed (BW64 only), the bed is channelLayout's
    // speakers and the file's channels are written numbered, as an ADM file's
    // header often has them: its chna and axml say what each one is.
    int objectChannels = 0;
    for (const auto& object : options.admObjects)
        objectChannels += (int) object.channels.size();
    const bool withObjects = options.format == ExportFormat::Bw64 && objectChannels > 0 && channels > objectChannels;
    const auto stated      = speakers::layoutFor (options.channelLayout, channels - (withObjects ? objectChannels : 0));
    const auto layout      = withObjects || stated.getAmbisonicOrder() > 0 ? juce::AudioChannelSet::discreteChannels (channels)
                                                                           : stated;
    const bool sayLayout  = channels > 2 && format->isChannelLayoutSupported (layout);
    const bool markNumbered = sayLayout && layout.isDiscreteLayout()
                           && (options.format == ExportFormat::Wav || options.format == ExportFormat::Bw64);

    auto writerOptions = juce::AudioFormatWriterOptions{}
                             .withSampleRate (options.sampleRate)
                             .withNumChannels (channels)
                             .withQualityOptionIndex (options.qualityIndex)
                             .withMetadataValues (tags::writerMetadata (options.tags,
                                                                        options.format == ExportFormat::Wav
                                                                            || options.format == ExportFormat::Bw64,
                                                                        options.format == ExportFormat::OggVorbis));

    if (sayLayout)
        writerOptions = writerOptions.withChannelLayout (layout);

    if (usesBitDepth (options.format))
    {
        const auto depths = possibleBitDepths (options.format);
        const int  bits   = depths.contains (options.bitsPerSample) ? options.bitsPerSample
                                                                    : depths.getLast();

        writerOptions = writerOptions.withBitsPerSample (bits);
        resolvedBits  = bits;

        // 32-bit means *float* for the PCM formats. Written as 32-bit integer
        // instead, a mix that touches full scale would come back subtly
        // different, and the whole point of asking for 32 is that it doesn't.
        if (bits == 32)
            writerOptions = writerOptions.withSampleFormat (
                juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
    }
    else
    {
        // The lossy formats still need a depth for the writer's bookkeeping,
        // and 16 is what either of them decodes to.
        writerOptions = writerOptions.withBitsPerSample (16);
    }

    // Consumed on success; see Mp3AudioFormat::createWriterFor for the one
    // case where a failure also takes the stream, which is why the file is
    // deleted below rather than only when the stream survives.
    auto writer = format->createWriterFor (stream, writerOptions);
    if (writer == nullptr)
    {
        file.deleteFile();
        return false;
    }

    ExportOptions resolved = options;
    resolved.bitsPerSample = resolvedBits;

    const bool ok = detail::writeSamples (*writer, buffer, resolved);

    // Before the file is judged: the writer flushes its last frame and closes
    // the stream in its destructor, and for the compressed formats that is
    // where a meaningful part of the data gets written.
    writer.reset();

    if (ok && markNumbered)
        audioformats::markDiscreteChannels (file);

    // BW64: the WAV just written, its header made BW64's in place, and what
    // its channels are for said as ADM has it, by BS.2094's common
    // definitions (writeAdm). Not a failure if there's nothing to say:
    // numbered channels have no ADM speakers.
    const bool made = ok && (options.format != ExportFormat::Bw64 || audioformats::convertToBw64 (file));
    if (made && options.format == ExportFormat::Bw64)
        audioformats::writeAdm (file, stated, options.sampleRate, resolvedBits,
                                options.tags.title.isNotEmpty() ? options.tags.title : file.getFileNameWithoutExtension(),
                                withObjects ? options.admObjects : std::vector<adm::Object> {});

    // The tags the writer had no way to take: FLAC's blocks and MP3's ID3.
    const bool tagged = made && tags::finishFile (file, options.format == ExportFormat::Flac,
                                                  options.format == ExportFormat::Mp3, options.tags);

    // After the tags, which replace a FLAC's comments with theirs. Not a
    // failure if it can't: the file still holds every channel.
    if (tagged && channels > 2 && (options.format == ExportFormat::Flac || options.format == ExportFormat::Aiff))
        audioformats::sayChannelLayout (file, layout);

    if (! made || ! tagged)
        file.deleteFile();

    return made && tagged;
}

} // namespace soundsplice::engine
