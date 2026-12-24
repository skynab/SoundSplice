#pragma once

#include <optional>

#include <juce_audio_formats/juce_audio_formats.h>

#include "engine/AdmRead.h"
#include "engine/ExportTags.h"

namespace soundsplice::engine
{
/**
    Every audio file format SoundSplice reads: JUCE's own (WAV, AIFF, FLAC,
    Ogg Vorbis, MP3), plus Opus and WavPack through their BSD-licensed
    libraries (cmake/codecs.cmake), and Wave64, RF64/BW64 and CAF PCM through
    engine/PcmContainers.h. A BW64 file named .wav, which JUCE's WAV reader
    turns down, is read by ours after it.

    Anything that opens audio a person brought in registers these, not
    registerBasicFormats, or a clip imported from one of them would play as
    silence. Implemented in AudioFormats.cpp, which every target that links
    JUCE's audio formats compiles.
*/
namespace audioformats
{
    /** The formats above, then registerBasicFormats, so ours are tried first
        for their own extensions. */
    void registerAll(juce::AudioFormatManager& formats);

    /** Sony Wave64, read and written: 8 to 32 bits (32 as float unless
        integers are asked for), any rate, no tags. */
    std::unique_ptr<juce::AudioFormat> createWave64Format();

    /** How a file in one of the containers above (Wave64, RF64, BW64, a
        .wav one too, and CAF) stores its samples: the reader decodes every
        one to float, so this is what keeps a 16-bit file 16-bit when it's
        saved again. U-law and A-law count as 16-bit. Nothing for any other
        file. */
    struct StoredSamples
    {
        int  bits     = 0;
        bool floating = false;
    };
    std::optional<StoredSamples> storedSamples(const juce::File& file);

    /** Makes the RIFF or RF64 WAV that JUCE's writer left at @p file a BW64
        file (ITU-R BS.2088), in place: its header gains the 64-bit sizes,
        and its tags (BWF, iXML, INFO) and samples stay as they are. False,
        leaving the file as it was, if it isn't laid out as JUCE lays one out. */
    bool convertToBw64(const juce::File& file);

    /** Which speaker each of @p file's channels is for, as it says (a WAV's
        or Wave64's channel mask, or a BW64's or WAV's ADM chna, which says
        more; a FLAC's Vorbis comment, an AIFF's or CAF's channel layout), or
        as its format has it for that many channels when it doesn't say.
        Empty if it can't be read. See engine/SpeakerLayout.h. */
    juce::AudioChannelSet channelLayoutOf(const juce::File& file);

    /** channelLayoutOf for @p file, open already in @p reader: what the
        reader says, and for FLAC and AIFF, whose JUCE readers don't, what the
        file does (engine/ChannelLayoutTags.h). Unsaid, a FLAC file's seven
        channels are its 6.1, not WAV's 7.0. */
    juce::AudioChannelSet channelLayoutOf(juce::AudioFormatReader& reader, const juce::File& file);

    /** Makes the FLAC or AIFF file of more than two channels that JUCE's
        writer left at @p file, with only their count, say they're for
        @p layout's speakers - or for none, numbered channels, AmbiX's among
        them: a Vorbis comment in a FLAC, a CHAN chunk on an AIFF. Nothing to
        do, and true, for a FLAC laid out as FLAC's own for that many. False,
        leaving the file as it was, for any other file, or a speaker neither
        format can name. */
    bool sayChannelLayout(const juce::File& file, const juce::AudioChannelSet& layout);

    /** Gives the BW64 (or WAV) file JUCE's writer left at @p file ADM
        metadata for @p layout's speakers, or for AmbiX (engine/Adm.h): a chna
        chunk and an axml chunk on its end, its samples where they were.
        @p name names its programme, content and object. False, leaving the
        file as it was, for channels for no speaker in particular, which ADM
        can't say, a file that isn't such a WAVE file, or one with ADM already. */
    bool writeAdm(const juce::File& file, const juce::AudioChannelSet& layout, double sampleRate, int bitDepth,
                  const juce::String& name);

    /** As writeAdm, with @p objects after the bed - the file's channels past
        @p layout's, each object's one or two, in order - as ADM objects
        with where they are over time (adm::Object). */
    bool writeAdm(const juce::File& file, const juce::AudioChannelSet& layout, double sampleRate, int bitDepth,
                  const juce::String& name, const std::vector<adm::Object>& objects);

    /** What the WAV-family file at @p file's channels are, as its ADM says
        (engine/AdmRead.h), objects and all: nothing for a file with no chna,
        or one whose chna doesn't give each channel a track. */
    std::optional<adm::Reading> admReadingOf(const juce::File& file);

    /** Makes the WAV of more than two channels that JUCE's writer left at
        @p file, with no speakers given, say its channels are for no speaker
        in particular, in place (pcmcontainer::discreteChannelPatch): read
        back, they'd be taken for 5.1 or whatever WAV's first speakers are.
        False, leaving the file as it was, if it isn't laid out that way. */
    bool markDiscreteChannels(const juce::File& file);

    /** The two formats written by their own libraries rather than a JUCE
        writer. Each writes @p audio whole, with @p tags, or nothing.

        WavPack: lossless, @p bits 16, 24 or 32 (float), @p level 0-3 (fast,
        normal, high, very high), TPDF dither below 32 bits when @p dither;
        tags as APEv2, the cover as a binary item. More than two channels
        are said to be for @p layout's speakers (empty: the default for that
        many), as a WAV's channel mask says. */
    bool writeWavPack(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate, int bits,
                      int level, bool dither, const ExportTags& tags, bool noiseShaping = false,
                      const juce::AudioChannelSet& layout = {});

    /** Ogg Opus at @p bitrateKbps, one or two channels, resampled to the
        48 kHz Opus always runs at (the original rate goes in its header);
        tags as Vorbis comments, the cover as METADATA_BLOCK_PICTURE. */
    bool writeOpus(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate, int bitrateKbps,
                   const ExportTags& tags);

    /** M4A (AAC in MPEG-4) at @p bitrateKbps (96-192), one or two channels,
        44.1 or 48 kHz, written by the system's own encoder: Media Foundation
        on Windows, Core Audio on macOS; on Linux, which has none, by
        writeM4aPortable. False if that can't. No tags: the
        system's writer has no way to add them, so writeAudioFile puts them
        in afterwards (tags::finishFile, engine/Mp4Tags.h). */
    bool writeM4a(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate, int bitrateKbps);

    /** M4A as writeM4a writes it, by an AAC encoder of the app's own:
        VisualOn's (cmake/voaacenc.cmake), at any rate AAC has up to 48 kHz,
        in an MP4 of the app's own (engine/Mp4Writer.h). What writeM4a uses
        where the system has no encoder - Linux - and false in a build
        without it (SOUNDSPLICE_VOAACENC). */
    bool writeM4aPortable(const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate,
                          int bitrateKbps);

    /** The samples of priming before VisualOn's first one comes out, which
        the file's edit list skips: a frame, and the 576 its look-ahead adds,
        as measured through Media Foundation's decoder (PortableAacTests). */
    inline constexpr int kVoAacEncDelay = 1600;
}

} // namespace soundsplice::engine
