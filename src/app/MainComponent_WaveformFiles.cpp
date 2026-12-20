#include "MainComponentInternal.h"

#include "app/ClipWindow.h"

#include <cstring>

// Part of MainComponent (shared pieces in MainComponentInternal.h).
// Saving the files open in the Waveform editor: Save writes one back over
// the file it was opened from, Save As somewhere new, with every edit, the
// trim and the clip's gain in it. Edits are kept non-destructively until
// then (a sequence of blocks; see engine/SequenceAudioFormat.h), so saving
// is the one step that changes a file the user owns.

namespace soundsplice
{
namespace
{
    /** The formats Save writes in place. Anything else is saved as a WAV,
        through Save As: an MP3 or an Ogg would lose quality every save. */
    bool canSaveInPlace(const juce::File& file)
    {
        return file.hasFileExtension(".wav") || file.hasFileExtension(".aif") || file.hasFileExtension(".aiff")
            || file.hasFileExtension(".flac") || file.hasFileExtension(".w64");
    }

    /** Whether @p file is a BW64 file: a .wav JUCE's WAV writer would write
        back as a plain one. */
    bool isBw64(const juce::File& file)
    {
        juce::FileInputStream in(file);
        char                  id[4] {};
        return in.openedOk() && in.read(id, 4) == 4 && std::memcmp(id, "BW64", 4) == 0;
    }

    /** Calls @p fn with every audio path of a clip or take in @p song, to
        change. */
    template <typename Fn>
    void forEachClipPath(model::Song& song, Fn&& fn)
    {
        for (auto& track : song.tracks)
            for (auto& clip : track.clips)
            {
                fn(clip.audioFile);
                for (auto& take : clip.takes)
                    fn(take.audioFile);
            }
    }

    template <typename Fn>
    void forEachClipPath(const model::Song& song, Fn&& fn)
    {
        for (const auto& track : song.tracks)
            for (const auto& clip : track.clips)
            {
                fn(clip.audioFile);
                for (const auto& take : clip.takes)
                    fn(take.audioFile);
            }
    }
}

/** The speakers of the selected clip's @p channels channels: as the file
    it was opened from has them, or else the file it plays, whichever of
    those has that many channels - an edit's sequence of blocks doesn't
    say, so it's the file before the edits that does. WAV's default for that
    many channels when neither says. */
juce::AudioChannelSet MainComponent::selectedClipLayout(int channels) const
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr || channels <= 2)
        return engine::speakers::defaultLayout(channels);

    // Marked as AmbiX: what its file can't say.
    if (clip->ambisonic && engine::speakers::ambisonicOrderFor(channels) > 0)
        return juce::AudioChannelSet::ambisonic(engine::speakers::ambisonicOrderFor(channels));

    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    for (const auto* path : { &track.waveformSource, &clip->audioFile })
    {
        if (path->empty())
            continue;
        const auto file = app::media::fileFromPath(*path);
        if (! file.existsAsFile() || engine::sequencefile::isSequenceFile(file))
            continue;
        if (const auto layout = engine::audioformats::channelLayoutOf(file); layout.size() == channels)
            return layout;
    }
    return engine::speakers::defaultLayout(channels);
}

/** How many channels the selected clip's file has, 0 for no clip or a
    file that can't be read. Asked whenever the menus are, so each file is
    read once: its channel count doesn't change when it's saved over. */
int MainComponent::selectedClipChannels() const
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return 0;

    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    for (const auto* path : { &track.waveformSource, &clip->audioFile })
    {
        if (path->empty())
            continue;
        if (const auto known = fileChannelCounts_.find(*path); known != fileChannelCounts_.end())
            return known->second;

        const auto file = app::media::fileFromPath(*path);
        if (! file.existsAsFile() || engine::sequencefile::isSequenceFile(file))
            continue;
        const int channels = engine::audioformats::channelLayoutOf(file).size();
        fileChannelCounts_[*path] = channels;
        return channels;
    }
    return 0;
}

/** Edit > Channels Are Ambisonics: the selected file's or clip's channels
    taken as AmbiX, or numbered again. */
void MainComponent::toggleSelectedClipAmbisonic()
{
    const auto* clip  = selectedAudioClip();
    const int   order = engine::speakers::ambisonicOrderFor(selectedClipChannels());
    if (clip == nullptr || order == 0)
    {
        showError("Select a file or clip of 4, 9 or 16 channels: a whole ambisonic order's");
        return;
    }

    const int  clipId = clip->id;
    const bool marked = ! clip->ambisonic;
    history_.edit(marked ? "Mark as ambisonics" : "Mark as channels", [clipId, marked](model::Song& s)
    {
        for (auto& track : s.tracks)
            for (auto& each : track.clips)
                if (each.id == clipId)
                    each.ambisonic = marked;
    });
    refreshAfterArrangementEdit();
    commandManager_.commandStatusChanged();
    showStatus(marked ? engine::speakers::ambisonicFormatName(order)
                            + " (AmbiX): lanes W Y Z X, heard decoded to stereo"
                      : juce::String("Numbered channels again"));
}

bool MainComponent::isWaveformFileModified(const model::Track& track) const
{
    // A file with no record - opened in a session before this one - has no
    // known saved state, and reading it as changed would mark every file
    // in a reopened project.
    const auto saved = waveformSaved_.find(track.id);
    if (saved == waveformSaved_.end())
        return false;
    if (track.clips.size() != 1)
        return true;

    // Marking it as ambisonics changes how it's heard, not what's in it.
    auto now      = track.clips.front();
    now.ambisonic = saved->second.ambisonic;
    return ! (now == saved->second);
}

void MainComponent::noteWaveformFileSaved(int trackId)
{
    for (const auto& track : history_.current().tracks)
        if (track.id == trackId && ! track.clips.empty())
            waveformSaved_[trackId] = track.clips.front();
    updateOpenFilesPane();
}

/** File > Save File (cmd+S in the Waveform editor): the open file back over
    the one it came from; or, with @p askWhere, or when there's nowhere it
    can be written in place, to a file chosen. A clip from Multitrack shown
    here isn't the editor's to save over, so it's saved as a copy. */
void MainComponent::saveOpenFile(bool askWhere)
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
    {
        showError("Open a file in the Waveform editor first");
        return;
    }

    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    if (! track.waveformOnly)
    {
        exportOpenFile();
        return;
    }

    const juce::File source(juce::String::fromUTF8(track.waveformSource.c_str()));
    if (! askWhere && source != juce::File{} && canSaveInPlace(source))
    {
        writeOpenFileTo(source);
        return;
    }

    auto start = source != juce::File{} ? source.getParentDirectory() : fileBrowser_.currentDirectory();
    if (! start.isDirectory())
        start = juce::File::getSpecialLocation(juce::File::userMusicDirectory);
    const auto name = source != juce::File{} ? source.getFileNameWithoutExtension() : juce::String(track.name);

    chooser_ = std::make_unique<juce::FileChooser>("Save " + name + " as...",
                                                   start.getChildFile(name + ".wav"), "*.wav;*.aif;*.aiff;*.flac;*.w64");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this](const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File{})
            return;
        if (! canSaveInPlace(file))
            file = file.withFileExtension(".wav");
        writeOpenFileTo(file);
    });
}

/** Whether the Waveform file @p clipId can be saved back where it came from,
    with no file to choose. */
bool MainComponent::canSaveOpenFileInPlace(int clipId) const
{
    const auto where = app::OpenFiles::locate(history_.current(), clipId);
    if (! where.isValid())
        return false;
    const auto& track = history_.current().tracks[(size_t) where.track];
    const juce::File source(juce::String::fromUTF8(track.waveformSource.c_str()));
    return track.waveformOnly && source != juce::File{} && canSaveInPlace(source);
}

/** Saves the Waveform file @p clipId back where it came from, showing it
    first: saving writes the file showing in the editor. */
bool MainComponent::saveOpenFileInPlace(int clipId)
{
    if (! canSaveOpenFileInPlace(clipId))
        return false;
    showOpenFile(clipId);
    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];
    return writeOpenFileTo(juce::File(juce::String::fromUTF8(track.waveformSource.c_str())));
}

/** Writes the open file's audio as it now sounds over @p target, and makes
    the clip play @p target from then on: its window at the start of it and
    its gain in it, so nothing is applied twice. Through a temporary file,
    so a failed write leaves @p target as it was. One undo step, which
    plays the audio from before the save again. */
bool MainComponent::writeOpenFileTo(const juce::File& target)
{
    const auto* clip = selectedAudioClip();
    ClipAudio   audio;
    if (clip == nullptr || ! openSelectedClipAudio(audio) || audio.window.isEmpty())
    {
        showError("Could not read the file to save");
        return false;
    }

    const double rate     = audio.sequence.sampleRate;
    const auto   channels = readClipAudio(audio, 0, audio.window.length());
    if (channels.empty() || rate <= 0.0)
    {
        showError("Could not read the file to save");
        return false;
    }

    juce::AudioBuffer<float> buffer((int) channels.size(), (int) channels.front().size());
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        std::copy(channels[(size_t) ch].begin(), channels[(size_t) ch].end(), buffer.getWritePointer(ch));
    buffer.applyGain(juce::Decibels::decibelsToGain(clip->gainDb));

    juce::AudioFormatManager formats;
    formats.registerFormat(engine::audioformats::createWave64Format().release(), false);
    formats.registerBasicFormats();
    auto* format = formats.findFormatForFileExtension(target.getFileExtension());
    if (format == nullptr)
    {
        showError("Can't save as " + target.getFileExtension());
        return false;
    }

    // At the depth the file had, so saving a 16-bit recording doesn't
    // double its size; 24-bit for a new one. Float only where it was float.
    int  bits      = 24;
    bool floating  = false;
    if (std::unique_ptr<juce::AudioFormatReader> was(formats.createReaderFor(target)); was != nullptr)
    {
        bits     = (int) was->bitsPerSample;
        floating = was->usesFloatingPointData;
    }
    // Ours (Wave64, BW64) read as float whatever they hold: what they hold.
    if (const auto stored = engine::audioformats::storedSamples(target))
    {
        bits     = stored->bits;
        floating = stored->floating;
    }
    if (! format->getPossibleBitDepths().contains(bits))
        bits = format->getPossibleBitDepths().contains(24) ? 24 : format->getPossibleBitDepths().getLast();

    // With the speakers the file had: given only a channel count, the writer
    // would make every six-channel file 5.1, six microphones included, and
    // a 7.1 one a different 7.1. Formats with no say in it get the count.
    // AmbiX has no WAV speakers: its channels are written numbered, in ACN
    // order, as the format has it.
    const auto heard        = selectedClipLayout(buffer.getNumChannels());
    const auto layout       = heard.getAmbisonicOrder() > 0 ? juce::AudioChannelSet::discreteChannels(heard.size()) : heard;
    const bool sayLayout    = buffer.getNumChannels() > 2 && format->isChannelLayoutSupported(layout);
    const bool markNumbered = sayLayout && layout.isDiscreteLayout() && target.hasFileExtension(".wav");

    stopFilePlayback(false);

    juce::TemporaryFile temp(target);
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(temp.getFile());
        if (static_cast<juce::FileOutputStream*>(stream.get())->failedToOpen())
        {
            showError("Could not write into " + target.getParentDirectory().getFullPathName());
            return false;
        }
        auto options = juce::AudioFormatWriterOptions{}
                           .withSampleRate(rate)
                           .withNumChannels(buffer.getNumChannels())
                           .withBitsPerSample(bits);
        if (floating && format->getPossibleBitDepths().contains(32))
            options = options.withBitsPerSample(32).withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
        if (sayLayout)
            options = options.withChannelLayout(layout);
        auto writer = format->createWriterFor(stream, options);
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()))
        {
            showError("Could not write " + target.getFileName());
            return false;
        }
    }

    // JUCE writes a WAV whose channels are for no speaker as though they
    // were for the first ones in WAV's order; its header has to say so.
    // Not a failure if it can't: the file still holds every channel.
    if (markNumbered)
        engine::audioformats::markDiscreteChannels(temp.getFile());
    // FLAC's and AIFF's writers take only a count, so the file says what
    // its channels are for after.
    if (buffer.getNumChannels() > 2 && target.hasFileExtension("flac;aif;aiff"))
        engine::audioformats::sayChannelLayout(temp.getFile(), layout);

    // A BW64 file stays one: written as a WAV, then its header made BW64's.
    if (isBw64(target) && ! engine::audioformats::convertToBw64(temp.getFile()))
    {
        showError("Could not write " + target.getFileName());
        return false;
    }
    // With ADM saying what its channels are for, as an exported one has.
    if (isBw64(target))
        engine::audioformats::writeAdm(temp.getFile(), heard, rate, bits, target.getFileNameWithoutExtension());

    // Whatever else plays the file as it was goes on playing it as it was.
    if (target.existsAsFile() && ! keepBeforeOverwriting(target))
        return false;

    // Let go of the file before writing over it - Windows won't replace a
    // file something has open, and a long clip is streamed from its file.
    // The engine plays the kept copy from the next block; what it was
    // reading is freed once the audio thread hands it back (pump).
    syncEngineTracks();
    engine_.forgetCachedAudio(target);
    arrangementView_.forgetWaveform(target);
    waveformPeaksKey_.clear();

    bool replaced = false;
    for (int attempt = 0; attempt < 20 && ! replaced; ++attempt)
    {
        replaced = temp.overwriteTargetFileWithTemporary();
        if (! replaced)
        {
            juce::Thread::sleep(25);
            engine_.pump();
        }
    }
    if (! replaced)
    {
        showError("Could not save over " + target.getFileName() + " - is it open in another program?");
        return false;
    }

    const int  trackIndex = selectedTrackIndex_;
    const int  clipIndex  = selectedClipIndex_;
    const auto path       = app::media::pathOf(target);
    const auto name       = target.getFileNameWithoutExtension().toStdString();
    history_.edit("Save " + target.getFileName().toStdString(), [=](model::Song& s)
    {
        auto& track = s.tracks[(size_t) trackIndex];
        auto& saved = track.clips[(size_t) clipIndex];
        saved           = rebasedToWindowStart(saved);
        saved.audioFile = path;
        saved.gainDb    = 0.0f;
        track.waveformSource = path;
        track.name           = name;
    });

    noteWaveformFileSaved(history_.current().tracks[(size_t) trackIndex].id);
    syncEngineTracks();
    refreshAudioEditorForSelected();
    arrangementView_.setSong(history_.current());
    showStatus("Saved " + target.getFullPathName());
    return true;
}

/** Before @p target is written over: anything that plays it - a clip or a
    take in any state the history holds, in either view, or an edit's
    sequence reading stretches of it - is pointed at a copy of it as it
    is, kept in the edits folder, so the save changes the file it was asked
    to and nothing else - undoing the save included. Nothing is copied
    when nothing reads it. */
bool MainComponent::keepBeforeOverwriting(const juce::File& target)
{
    bool                    played = false;
    juce::Array<juce::File> sequences;
    history_.forEachState([&](const model::Song& song)
    {
        forEachClipPath(song, [&](const std::string& path)
        {
            if (path.empty())
                return;
            const auto audio = app::media::fileFromPath(path);
            if (audio == target)
                played = true;
            else if (engine::sequencefile::isSequenceFile(audio)
                     && engine::sequencefile::filesUsedBy(audio).contains(target))
                sequences.addIfNotAlreadyThere(audio);
        });
    });

    // Even when the only thing playing it is the clip being saved, a copy is
    // kept: the save is an undo step, and undoing it has to play the audio
    // from before.
    if (! played && sequences.isEmpty())
        return true;

    const auto folder = audioDirectoryFor(editsDirectory());
    folder.createDirectory();
    const auto kept = folder.getNonexistentChildFile(target.getFileNameWithoutExtension() + " (before save)",
                                                     target.getFileExtension());
    if (! target.copyFileTo(kept))
    {
        showError("Could not keep a copy of " + target.getFileName() + " - nothing was saved");
        return false;
    }

    for (const auto& sequenceFile : sequences)
    {
        auto loaded = engine::sequencefile::load(sequenceFile);
        if (! loaded)
            continue;
        for (auto& span : loaded->spans)
            if (engine::sequencefile::fileFromPath(span.file) == target)
                span.file = engine::sequencefile::pathOf(kept);
        if (! engine::sequencefile::save(sequenceFile, *loaded))
        {
            showError("Could not update " + sequenceFile.getFileName() + " - nothing was saved");
            return false;
        }
        engine_.forgetCachedAudio(sequenceFile);
    }

    const auto keptPath = app::media::pathOf(kept);
    history_.forEachStateMutable([&](model::Song& song)
    {
        forEachClipPath(song, [&](std::string& path)
        {
            if (! path.empty() && app::media::fileFromPath(path) == target)
                path = keptPath;
        });
    });
    return true;
}

} // namespace soundsplice
