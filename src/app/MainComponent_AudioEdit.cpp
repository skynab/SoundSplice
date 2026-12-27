#include "MainComponentInternal.h"
#include "engine/HqStretch.h"

#include "engine/Paulstretch.h"
#include "engine/Spectrogram.h"
#include "model/TextEdit.h"

// Part of MainComponent (shared pieces in MainComponentInternal.h).
// The audio editor: clip gain, selection edits, noise reduction, speed and pitch,
// analysis, and applying or previewing effects on a selection.

namespace soundsplice
{
/** The selected clip if it's an Audio clip that actually references a file,
    or nullptr. Everything the audio editor does needs all three of those to
    hold, so they're checked once here rather than at each call site. */
const model::Clip* MainComponent::selectedAudioClip() const
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return nullptr;

    const auto& clips = song.tracks[(size_t) selectedTrackIndex_].clips;
    if (selectedClipIndex_ < 0 || selectedClipIndex_ >= (int) clips.size())
        return nullptr;

    const auto& clip = clips[(size_t) selectedClipIndex_];
    if (clip.audioFile.empty())
        return nullptr;

    return &clip;
}

void MainComponent::refreshAudioEditorForSelected()
{
    refreshEssentialSoundForSelected();

    // A take being recorded keeps the editor until it ends.
    if (audioEditor_.showsLiveTake())
        return;

    const auto* clip = selectedAudioClip();

    // Whatever the editor shows is open, however it got there.
    if (clip != nullptr)
        openFiles_.open(clip->id);
    if (clip != nullptr && history_.current().tracks[(size_t) selectedTrackIndex_].waveformOnly)
        lastWaveformClipId_ = clip->id;
    updateOpenFilesPane();

    if (clip == nullptr)
    {
        audioEditor_.setNoAudioClipSelected();
        return;
    }

    // A warped clip plays its file stretched: the samples the editor would
    // show aren't the ones heard, where they're heard.
    if (clip->warp)
    {
        audioEditor_.setNoAudioClipSelected("This clip is warped to the song's tempo - turn Warp off "
                                            "(right-click the clip) to edit its audio");
        return;
    }

    const juce::File file(clip->audioFile);
    const auto&      track = history_.current().tracks[(size_t) selectedTrackIndex_];

    // The clip's audible window rather than the whole file: a split or
    // trimmed clip shares its file with audio it doesn't play, and editing
    // "this clip" has to mean the part that's heard. Positions in the editor
    // are seconds from the clip's start — readClipAudio maps them back.
    const double clipSeconds = clipAudibleSeconds(*clip, engine_.probeDurationSeconds(file),
                                                  model::clockFor(history_.current()));
    audioEditor_.setClip(file, clipSeconds, clip->gainDb, track.name, track.colour,
                         clip->sourceOffsetSeconds);
    audioEditor_.setNoisePrintCaptured(! noiseProfiles_.empty() && noiseProfileFile_ == file);
    {
        auto stored = clip->spectralEdits;
        for (auto& region : stored)
        {
            region.startSeconds -= clip->sourceOffsetSeconds;
            region.endSeconds   -= clip->sourceOffsetSeconds;
        }
        audioEditor_.setStoredSpectralEdits(std::move(stored));
    }

    // Read once per window, not once per refresh. A destructive edit writes a
    // new file and a trim moves the window, so a changed key is exactly the
    // signal that the peaks are stale.
    // The spectrogram is only built while it's shown, so turning it on is a
    // change of key too.
    // Marking it as ambisonics is one too: its lanes are named again.
    const auto peaksKey = file.getFullPathName() + "|" + juce::String(clip->sourceOffsetSeconds, 9)
                        + "|" + juce::String(clipSeconds, 9) + (clip->ambisonic ? "|ambix" : "")
                        + (audioEditor_.showsSpectrogram()
                               ? "|spectrogram" + juce::String(spectrogramSettings_.fftSize) + "/"
                                     + juce::String((int) spectrogramSettings_.window)
                               : juce::String());
    if (peaksKey != waveformPeaksKey_)
    {
        waveformPeaks_.clear();
        waveformPeaksSampleRate_ = 0.0;

        audioEditor_.clearSpectrogram();

        ClipAudio audio;
        if (openSelectedClipAudio(audio))
        {
            // A chunk at a time, so a long recording is never all in memory
            // at once just to be drawn: the peaks are a tiny fraction of it.
            constexpr int chunk  = WaveformPeaks::kDefaultSamplesPerBin * 16384;
            const int     length = audio.window.length();

            std::optional<engine::SpectrogramBuilder> spectrogram;
            if (audioEditor_.showsSpectrogram())
                spectrogram.emplace(audio.sequence.sampleRate, (std::int64_t) length, spectrogramSettings_);

            for (int from = 0; from < length; from += chunk)
            {
                const auto channels = readClipAudio(audio, from, from + chunk);
                if (channels.empty())
                {
                    waveformPeaks_.clear();
                    spectrogram.reset();
                    break;
                }
                waveformPeaks_.append(channels);

                if (spectrogram)
                {
                    std::vector<const float*> pointers;
                    for (const auto& channel : channels)
                        pointers.push_back(channel.data());
                    spectrogram->append(pointers.data(), (int) pointers.size(), (int) channels[0].size());
                }
            }
            waveformPeaksSampleRate_ = audio.sequence.sampleRate;

            // A file of more than two channels has its lanes named for
            // their speakers: L R C LFE Ls Rs, not 1 to 6.
            const int channels = waveformPeaks_.numChannels();
            audioEditor_.setChannelNames(channels > 2 ? engine::speakers::channelNames(selectedClipLayout(channels))
                                                      : juce::StringArray());

            if (spectrogram)
                audioEditor_.setSpectrogram(spectrogram->finish());
        }

        waveformPeaksKey_ = peaksKey;
    }

    audioEditor_.setWaveform(waveformPeaks_, waveformPeaksSampleRate_);
}

void MainComponent::updateOpenFilesPane()
{
    const auto& song = history_.current();
    openFiles_.prune(song);

    // A file opened in the Waveform editor is open for as long as it exists:
    // the list is the only way to it (it has no lane in Multitrack), so one
    // brought back by an undo has to reappear here.
    for (const auto& track : song.tracks)
        if (track.waveformOnly)
            for (const auto& clip : track.clips)
                openFiles_.open(clip.id);

    std::vector<OpenFilesPane::Entry> entries;
    for (int id : openFiles_.clipIds())
    {
        const auto  where = app::OpenFiles::locate(song, id);
        const auto& track = song.tracks[(size_t) where.track];
        const auto& clip  = track.clips[(size_t) where.clip];

        // The clip's length in the arrangement: probing the file here would
        // open every one of them on each refresh.
        const double seconds = song.bpm > 0.0
                                   ? model::clockFor(song).secondsBetween(clip.startBeats, clip.startBeats + clip.lengthBeats)
                                   : 0.0;
        const int    minutes = (int) (seconds / 60.0);

        OpenFilesPane::Entry entry;
        entry.clipId = id;
        entry.name   = app::media::fileFromPath(app::OpenFiles::shownPath(track, clip)).getFileNameWithoutExtension();
        entry.detail = juce::String(track.name.empty() ? "Track" : track.name) + "  |  " + juce::String(minutes)
                     + ":" + juce::String(seconds - minutes * 60.0, 1).paddedLeft('0', 4);
        entry.colour = track.colour != 0 ? juce::Colour(track.colour) : juce::Colour(0xff5a6a80);
        entry.inMultitrack = ! track.waveformOnly;
        if (track.waveformOnly && isWaveformFileModified(track))
            entry.name = juce::String::fromUTF8("\xe2\x80\xa2 ") + entry.name; // a bullet: unsaved changes
        if (track.waveformOnly)
            entry.detail = "Waveform only  |  " + juce::String(minutes) + ":"
                         + juce::String(seconds - minutes * 60.0, 1).paddedLeft('0', 4);
        entries.push_back(std::move(entry));
    }

    const auto* showing = selectedAudioClip();
    openFilesPane_.setEntries(std::move(entries), showing != nullptr ? showing->id : 0);
}

void MainComponent::showOpenFile(int clipId)
{
    const auto where = app::OpenFiles::locate(history_.current(), clipId);
    if (! where.isValid())
    {
        updateOpenFilesPane();
        return;
    }

    selectTrackAndClip(where.track, where.clip);
    if (workspace_.isPanelOpen("Audio"))
        workspace_.revealPanel("Audio");
}

/** Open Files' Show in Multitrack: switches to the Multitrack workspace
    with the clip selected and scrolled into view, at the zoom it was. */
void MainComponent::showOpenFileInMultitrack(int clipId)
{
    auto where = app::OpenFiles::locate(history_.current(), clipId);
    if (! where.isValid())
    {
        updateOpenFilesPane();
        return;
    }

    if (history_.current().tracks[(size_t) where.track].waveformOnly)
    {
        addOpenFileToMultitrack(clipId);
        return;
    }

    if (activeWorkspace_ != layouts::Workspace::MusicCreation)
    {
        applyWorkspaceLayout(layouts::Workspace::MusicCreation);
        layoutToolbar();
    }
    if (! workspace_.isPanelOpen("Tracks"))
        workspace_.openPanel("Tracks");
    workspace_.revealPanel("Tracks");

    selectTrackAndClip(where.track, where.clip);

    const auto& clip = history_.current().tracks[(size_t) where.track].clips[(size_t) where.clip];
    const int   x    = app::scrollToShow(clip.startBeats, clip.lengthBeats, arrangementView_.geometry());
    const int   y    = juce::jmax(0, (int) arrangementView_.trackTop(where.track)
                                         - (int) arrangementView_.geometry().rulerHeight);
    arrangementViewport_.setViewPosition(x, y);
}

/** Open Files' Reveal in Files: the clip's file, selected in the Files
    browser. */
void MainComponent::revealOpenFileInFiles(int clipId)
{
    const auto& song  = history_.current();
    const auto  where = app::OpenFiles::locate(song, clipId);
    if (! where.isValid())
    {
        updateOpenFilesPane();
        return;
    }

    const juce::File file(song.tracks[(size_t) where.track].clips[(size_t) where.clip].audioFile);
    if (! file.existsAsFile())
    {
        showError("The clip's file is missing: " + file.getFullPathName());
        return;
    }

    if (! workspace_.isPanelOpen("Files"))
        workspace_.openPanel("Files");
    workspace_.revealPanel("Files");
    fileBrowser_.revealFile(file);
}

namespace
{
    /** The file an open clip plays, or none if the clip has gone. */
    juce::File openClipFile(const model::Song& song, int clipId)
    {
        const auto where = app::OpenFiles::locate(song, clipId);
        if (! where.isValid())
            return {};
        return juce::File(juce::String::fromUTF8(song.tracks[(size_t) where.track].clips[(size_t) where.clip].audioFile.c_str()));
    }
}

/** Renames the file an open clip plays, on disk, keeping its extension. */
void MainComponent::renameOpenFile(int clipId)
{
    const auto file = openClipFile(history_.current(), clipId);
    if (! file.existsAsFile())
    {
        showError(file == juce::File{} ? juce::String("That clip is no longer in the project")
                                       : "The clip's file is missing: " + file.getFullPathName());
        updateOpenFilesPane();
        return;
    }

    dialog("Rename File", "Renames " + file.getFileName() + " on disk. Every clip playing it follows.")
        .text("name", "Name:", file.getFileNameWithoutExtension())
        .unsaved()
        .show("Rename", [this, file](const FormDialog::Values& v)
        {
            const auto name = juce::File::createLegalFileName(v.text("name").trim());
            if (name.isEmpty() || name == file.getFileNameWithoutExtension())
                return;

            const auto target = file.getSiblingFile(name + file.getFileExtension());
            if (target.exists())
            {
                showError(target.getFileName() + " already exists there");
                return;
            }

            if (relocateAudioFile(file, target))
                showStatus("Renamed to " + target.getFileName());
        });
}

/** Moves the file an open clip plays into a folder of the user's own -
    starting from the one the Files browser shows, which is where it's then
    revealed. A recording otherwise lives in the app's recordings folder or
    the project's audio folder, neither of which is somewhere anyone browses
    to. */
void MainComponent::moveOpenFile(int clipId)
{
    const auto file = openClipFile(history_.current(), clipId);
    if (! file.existsAsFile())
    {
        showError(file == juce::File{} ? juce::String("That clip is no longer in the project")
                                       : "The clip's file is missing: " + file.getFullPathName());
        updateOpenFilesPane();
        return;
    }

    auto start = fileBrowser_.currentDirectory();
    if (! start.isDirectory() || start == file.getParentDirectory())
        start = juce::File::getSpecialLocation(juce::File::userMusicDirectory);

    chooser_ = std::make_unique<juce::FileChooser>("Move " + file.getFileName() + " to...", start);
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this, file](const juce::FileChooser& fc)
    {
        const auto folder = fc.getResult();
        if (folder == juce::File{} || ! folder.isDirectory())
            return;
        if (folder == file.getParentDirectory())
        {
            showStatus(file.getFileName() + " is already there");
            return;
        }

        // A sequence becomes one WAV of what it plays: its blocks are kept
        // beside it, so it can't travel on its own.
        const bool render = engine::sequencefile::isSequenceFile(file);
        const auto target = folder.getNonexistentChildFile(file.getFileNameWithoutExtension(),
                                                           render ? juce::String(".wav") : file.getFileExtension());
        if (! relocateAudioFile(file, target))
            return;

        if (! workspace_.isPanelOpen("Files"))
            workspace_.openPanel("Files");
        workspace_.revealPanel("Files");
        fileBrowser_.revealFile(target);
        showStatus("Moved to " + target.getFullPathName());
    });
}

/** Puts the audio of @p from at @p to - moved, or rendered to a WAV for a
    sequence going to another folder - and points everything that played
    @p from at @p to instead: every clip and take, in the document and in
    every state the undo history holds, so neither an undo nor a redo can
    bring back a clip whose file has gone. The same audio at a new path,
    like collecting a project's audio on save, so no undo step is made.

    Copied rather than moved when anything else still reads the file - an
    edited clip's sequence can play stretches of the recording it was made
    from - or when it can't be moved (the engine may have it open). */
bool MainComponent::relocateAudioFile(const juce::File& from, const juce::File& to)
{
    const bool toOtherFolder = from.getParentDirectory() != to.getParentDirectory();

    if (engine::sequencefile::isSequenceFile(from) && toOtherFolder)
    {
        juce::AudioFormatManager formats;
        engine::sequencefile::registerFormats(formats);
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(from));

        auto stream = std::make_unique<juce::FileOutputStream>(to);
        if (reader == nullptr || stream->failedToOpen())
        {
            showError("Could not write " + to.getFullPathName());
            return false;
        }

        std::unique_ptr<juce::OutputStream> out = std::move(stream);
        const auto options = juce::AudioFormatWriterOptions{}
                                 .withSampleRate(reader->sampleRate)
                                 .withNumChannels(juce::jmax(1, (int) reader->numChannels))
                                 .withBitsPerSample(32)
                                 .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(out, options);
        const bool written = writer != nullptr && writer->writeFromAudioReader(*reader, 0, -1);
        writer.reset();
        if (! written)
        {
            to.deleteFile();
            showError("Could not write " + to.getFullPathName());
            return false;
        }
    }
    else
    {
        // Read by another file, in any state the history holds: a sequence
        // whose spans come from it. Those keep reading it where it is.
        bool readByOthers = false;
        history_.forEachState([&](const model::Song& song)
        {
            app::media::forEachAudioPath(song, [&](const std::string& path)
            {
                const auto audio = app::media::fileFromPath(path);
                if (audio != from && engine::sequencefile::filesUsedBy(audio).contains(from))
                    readByOthers = true;
            });
        });

        const bool moved = ! readByOthers && from.moveFileTo(to);
        if (! moved && ! from.copyFileTo(to))
        {
            showError("Could not write " + to.getFullPathName());
            return false;
        }
    }

    const auto toPath = app::media::pathOf(to);
    const auto relink = [&from, &toPath](std::string& path)
    {
        if (! path.empty() && app::media::fileFromPath(path) == from)
            path = toPath;
    };
    history_.forEachStateMutable([&relink](model::Song& song)
    {
        for (auto& track : song.tracks)
        {
            for (auto& clip : track.clips)
            {
                relink(clip.audioFile);
                for (auto& take : clip.takes)
                    relink(take.audioFile);
            }
        }
    });

    // Same audio at a new path: the engine and the panes follow the document.
    syncEngineTracks();
    arrangementView_.setSong(history_.current());
    refreshAudioEditorForSelected();
    updateOpenFilesPane();
    return true;
}

/** Open Files' Close: a Waveform file with unsaved changes asks first -
    closing it can be undone, but a change only noticed later is easily lost
    under the edits made since. */
void MainComponent::closeOpenFile(int clipId)
{
    const auto& song  = history_.current();
    const auto  where = app::OpenFiles::locate(song, clipId);
    if (! where.isValid() || ! song.tracks[(size_t) where.track].waveformOnly
        || ! isWaveformFileModified(song.tracks[(size_t) where.track]) || ! askToCloseModified_)
    {
        closeOpenFileNow(clipId);
        return;
    }

    const auto& track = song.tracks[(size_t) where.track];
    const auto  name  = app::media::fileFromPath(app::OpenFiles::shownPath(track, track.clips[(size_t) where.clip]));
    const auto  what  = track.name.empty() ? name.getFileNameWithoutExtension()
                                           : juce::String::fromUTF8(track.name.c_str());
    askToCloseModified_(what, canSaveOpenFileInPlace(clipId), [this, clipId](CloseChoice choice)
    {
        if (choice == CloseChoice::cancel)
            return;
        if (choice == CloseChoice::saveAndClose && ! saveOpenFileInPlace(clipId))
            return; // the save said why; the file stays open
        closeOpenFileNow(clipId);
    });
}

/** Close All: asks once if any Waveform file has unsaved changes. */
void MainComponent::closeAllOpenFiles()
{
    int modified = 0;
    for (const auto& track : history_.current().tracks)
        if (track.waveformOnly && isWaveformFileModified(track))
            ++modified;

    if (modified == 0 || ! askToCloseModified_)
    {
        closeAllOpenFilesNow();
        return;
    }

    askToCloseModified_(juce::String(modified) + (modified == 1 ? " file" : " files"), false,
                        [this](CloseChoice choice)
    {
        if (choice == CloseChoice::discard)
            closeAllOpenFilesNow();
    });
}

/** Puts a copy of a Waveform file's clip on a new track in Multitrack, at
    Multitrack's playhead, and shows it there. The Waveform file stays open:
    the arrangement plays its own copy, as Audition's sessions reference
    the file rather than taking it over. */
void MainComponent::addOpenFileToMultitrack(int clipId)
{
    const auto where = app::OpenFiles::locate(history_.current(), clipId);
    if (! where.isValid())
        return;
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    const double at =
        activeWorkspace_ == layouts::Workspace::AudioEditing ? sessionPlayheadBeat_ : playheadBeat();
    int newTrack = -1, newClipId = 0;
    history_.edit("Add to Multitrack", [&](model::Song& s)
    {
        auto clip       = s.tracks[(size_t) where.track].clips[(size_t) where.clip];
        clip.id         = model::allocateId(s);
        clip.startBeats = juce::jmax(0.0, at);
        // Its length in beats is kept in seconds: the clip plays the same audio.
        const auto clock = model::clockFor(s);
        const auto& from = s.tracks[(size_t) where.track].clips[(size_t) where.clip];
        clip.lengthBeats = juce::jmax(1.0e-3, clock.beatsAfter(clip.startBeats,
                                                               clock.secondsBetween(from.startBeats, from.startBeats + from.lengthBeats)));
        const auto name = juce::File(clip.audioFile).getFileNameWithoutExtension().toStdString();
        model::addTrack(s, model::TrackType::Audio, name);
        newClipId = clip.id;
        s.tracks.back().clips.push_back(clip);
        newTrack = (int) s.tracks.size() - 1;
    });

    syncEngineTracks();
    arrangementView_.setSong(history_.current());
    updateMixerStrips();
    showStatus("Added to Multitrack on a new track");
    showOpenFileInMultitrack(newClipId);
    juce::ignoreUnused(newTrack);
}

/** File > Export Audio in the Waveform editor: the open file as it now
    sounds - its edits and gain - written to a WAV of the user's choosing. */
void MainComponent::exportOpenFile()
{
    const auto* clip = selectedAudioClip();
    ClipAudio   audio;
    if (clip == nullptr || ! openSelectedClipAudio(audio) || audio.window.isEmpty())
    {
        showError("Open a file in the Waveform editor first");
        return;
    }

    const auto  source = juce::File(clip->audioFile);
    const float gain   = juce::Decibels::decibelsToGain(clip->gainDb);
    auto start = fileBrowser_.currentDirectory();
    if (! start.isDirectory())
        start = juce::File::getSpecialLocation(juce::File::userMusicDirectory);

    chooser_ = std::make_unique<juce::FileChooser>("Export " + source.getFileNameWithoutExtension(),
                                                   start.getChildFile(source.getFileNameWithoutExtension() + ".wav"),
                                                   "*.wav");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this, audio, gain](const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File{})
            return;
        file = file.withFileExtension(".wav");

        const auto channels = readClipAudio(audio, 0, audio.window.length());
        if (channels.empty())
        {
            showError("Could not read the file to export");
            return;
        }
        juce::AudioBuffer<float> buffer((int) channels.size(), (int) channels.front().size());
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            std::copy(channels[(size_t) ch].begin(), channels[(size_t) ch].end(), buffer.getWritePointer(ch));
        buffer.applyGain(gain);

        if (! engine::OfflineRenderer::writeWav(file, buffer, audio.sequence.sampleRate))
        {
            showError("Could not write " + file.getFullPathName());
            return;
        }
        fileBrowser_.revealFile(file);
        showStatus("Exported " + file.getFullPathName());
    });
}

void MainComponent::closeOpenFileNow(int clipId)
{
    const auto* showing = selectedAudioClip();
    const bool  wasShowing = showing != nullptr && showing->id == clipId;
    const int   next       = openFiles_.close(clipId);

    // A file opened in the Waveform editor exists only to be edited there,
    // so closing it removes it - undoably, and nothing on disk is touched.
    if (const auto where = app::OpenFiles::locate(history_.current(), clipId);
        where.isValid() && history_.current().tracks[(size_t) where.track].waveformOnly)
    {
        const auto& track   = history_.current().tracks[(size_t) where.track];
        const int   trackId = track.id;
        const auto  name    = app::media::fileFromPath(app::OpenFiles::shownPath(track, track.clips[(size_t) where.clip]))
                                  .getFileName();
        stopFilePlayback(false);
        history_.edit("Close " + name.toStdString(), [trackId](model::Song& s) { model::removeTrack(s, trackId); });
        selectedTrackIndex_ = selectionAfterTrackRemoved(selectedTrackIndex_, where.track, trackCount());
        selectedClipIndex_  = -1;
        syncEngineTracks();
        arrangementView_.setSong(history_.current());
        updateMixerStrips();
        showStatus("Closed " + name + " - undo to open it again");
        if (next != 0 && app::OpenFiles::locate(history_.current(), next).isValid())
            showOpenFile(next);
        else
            selectTrackAndClip(selectedTrackIndex_, -1);
        return;
    }

    if (! wasShowing)
    {
        updateOpenFilesPane();
        return;
    }

    if (next != 0)
    {
        showOpenFile(next);
        return;
    }

    // Nothing left open: the editor shows nothing rather than reopening the
    // clip that was just closed.
    selectTrackAndClip(selectedTrackIndex_, -1);
}

void MainComponent::closeAllOpenFilesNow()
{
    // Every Waveform file goes, in one undo step; clips in Multitrack only
    // leave the list.
    std::vector<int> waveformTracks;
    for (const auto& track : history_.current().tracks)
        if (track.waveformOnly)
            waveformTracks.push_back(track.id);
    if (! waveformTracks.empty())
    {
        stopFilePlayback(false);
        history_.edit("Close all files", [waveformTracks](model::Song& s)
        {
            for (const int id : waveformTracks)
                model::removeTrack(s, id);
        });
        selectedTrackIndex_ = juce::jlimit(0, juce::jmax(0, trackCount() - 1), selectedTrackIndex_);
        selectedClipIndex_  = -1;
        syncEngineTracks();
        arrangementView_.setSong(history_.current());
        updateMixerStrips();
    }

    openFiles_.closeAll();
    if (selectedAudioClip() != nullptr)
        selectTrackAndClip(selectedTrackIndex_, -1);
    else
        updateOpenFilesPane();
}

void MainComponent::stepOpenFile(int direction)
{
    const auto* showing = selectedAudioClip();
    const int   next    = openFiles_.neighbour(showing != nullptr ? showing->id : 0, direction);
    if (next != 0)
        showOpenFile(next);
}

/** A clip's volume curve as drawn in the arrangement: one undo step per
    gesture, since the view only reports a curve when a point is released. */
void MainComponent::setClipEnvelope(int trackIndex, int clipIndex, const engine::ClipEnvelope& envelope)
{
    history_.edit("Edit volume curve", [trackIndex, clipIndex, envelope](model::Song& s)
    {
        if (trackIndex < 0 || trackIndex >= (int) s.tracks.size())
            return;

        auto& clips = s.tracks[(size_t) trackIndex].clips;
        if (clipIndex >= 0 && clipIndex < (int) clips.size())
            clips[(size_t) clipIndex].envelope = envelope;
    });

    syncEngineTracks();
    arrangementView_.setSong(history_.current());
}

/** The selected clip's actual samples over [fromSeconds, toSeconds), seconds
    from its start, for the audio editor zoomed in past its peaks. Only what's
    asked for is read, which at a zoom that close is a few tens of thousands
    of samples at most; a request for more than that isn't one a close zoom
    makes, and is ignored. */
void MainComponent::sendSampleDetailToEditor(double fromSeconds, double toSeconds)
{
    ClipAudio audio;
    if (! openSelectedClipAudio(audio))
        return;

    constexpr int kMostFrames = 1 << 20;

    const double rate   = audio.sequence.sampleRate;
    const int    length = audio.window.length();
    const int    from   = juce::jlimit(0, length, (int) std::floor(fromSeconds * rate));
    const int    to     = juce::jlimit(from, length, (int) std::ceil(toSeconds * rate));
    if (to <= from || to - from > kMostFrames)
        return;

    SampleDetail detail;
    detail.startSeconds = (double) from / rate;
    detail.sampleRate   = rate;
    detail.channels     = readClipAudio(audio, from, to);
    audioEditor_.setSampleDetail(std::move(detail));
}

/** A stroke of the draw tool: samples from @p firstSample of @p channel
    redrawn by hand, usually to take out a click. Written like any other edit,
    as a new block over just those samples, so it undoes as one step; the
    clip's other channels over the same span are written back unchanged. */
void MainComponent::drawSamplesOnSelectedClip(int channel, long firstSample, const std::vector<float>& values)
{
    ClipAudio audio;
    if (values.empty() || ! openSelectedClipAudio(audio))
        return;

    const int from = (int) juce::jlimit(0L, (long) audio.window.length(), firstSample);
    const int to   = (int) juce::jlimit((long) from, (long) audio.window.length(), firstSample + (long) values.size());
    if (to <= from)
        return;

    auto channels = readClipAudio(audio, from, to);
    if (channels.empty() || channel < 0 || channel >= (int) channels.size())
    {
        showError("Could not read " + audio.file.getFileName());
        return;
    }

    auto& target = channels[(size_t) channel];
    std::copy_n(values.begin() + (from - firstSample), juce::jmin((size_t) (to - from), target.size()), target.begin());

    if (replaceClipAudio("Draw samples", audio, from, to, channels))
        showStatus("Redrew " + juce::String(to - from) + (to - from == 1 ? " sample" : " samples"));
}

/** Writes the selected clip's gain. Live during a slider drag — the
    surrounding beginStructDrag/commitStructDrag pair is what makes the whole
    drag one undo step, same as every other continuous control here. */
void MainComponent::setSelectedClipGainDb(float gainDb)
{
    if (selectedAudioClip() == nullptr)
        return;

    const int trackIndex = selectedTrackIndex_;
    const int clipIndex  = selectedClipIndex_;

    auto& song = history_.mutableCurrent();
    song.tracks[(size_t) trackIndex].clips[(size_t) clipIndex].gainDb = gainDb;

    syncEngineTracks();
}

/** Sets the clip's gain so its loudest sample just reaches @p targetPeak
    (kNormaliseTargetPeak from the editor's button).

    Reads the file rather than using the thumbnail's summary: a thumbnail is a
    downsampled peak envelope, so it can under-report the true peak by enough
    to leave a "normalised" clip clipping. Reading is exact and happens once,
    on a button press, which is the one place it's affordable. */
void MainComponent::normaliseSelectedClip()
{
    normaliseSelectedClipTo(kNormaliseTargetPeak);
}

void MainComponent::normaliseSelectedClipTo(float targetPeak)
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return;

    const juce::File file(clip->audioFile);
    juce::AudioFormatManager formats;
    engine::sequencefile::registerFormats(formats);

    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr)
    {
        showError("Could not read " + file.getFileName());
        return;
    }

    // Both extremes per channel, then the largest magnitude across them: a
    // waveform is rarely symmetric, so taking only the maximum would
    // under-read a signal whose biggest excursion is negative.
    //
    // Only over the samples the clip plays: a trimmed clip's hidden audio may
    // be louder than anything heard, and normalising to it would leave the
    // clip quieter than it should be.
    const auto window = clipSampleWindow(*clip,
                                         (int) juce::jmin<juce::int64>(reader->lengthInSamples,
                                                                       std::numeric_limits<int>::max()),
                                         reader->sampleRate, model::clockFor(history_.current()));

    const int numChannels = juce::jmax(1, (int) reader->numChannels);
    std::vector<juce::Range<float>> levels((size_t) numChannels);
    if (! window.isEmpty())
        reader->readMaxLevels(window.start, window.length(), levels.data(), numChannels);

    float peak = 0.0f;
    for (const auto& range : levels)
        peak = juce::jmax(peak, std::abs(range.getStart()), std::abs(range.getEnd()));

    if (peak <= 0.0f)
    {
        // Silence has no peak to normalise to, and the alternative is
        // dividing by zero and handing the clip an infinite gain.
        showError("That clip is silent");
        return;
    }

    const float gainDb = juce::Decibels::gainToDecibels(targetPeak / peak);

    const int trackIndex = selectedTrackIndex_;
    const int clipIndex  = selectedClipIndex_;
    history_.edit("Normalize clip", [trackIndex, clipIndex, gainDb](model::Song& s)
    {
        s.tracks[(size_t) trackIndex].clips[(size_t) clipIndex].gainDb = gainDb;
    });

    syncEngineTracks();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    showStatus("Normalized: " + juce::String(gainDb, 1) + " dB");
}

/** The selected clip's audio as a sequence, and which of its samples the clip
    plays. Reads the file's header (or the sequence file) but no samples.
    False if no audio clip is selected or its audio can't be opened. */
bool MainComponent::openSelectedClipAudio(ClipAudio& out) const
{
    const auto* clip = selectedAudioClip();
    return clip != nullptr && openClipAudio(*clip, out);
}

/** @p clip's audio as a sequence, and which of its samples the clip plays -
    of a warped clip too, mapped back to the file's own time (model/Warp.h).
    Reads the header but no samples. */
bool MainComponent::openClipAudio(const model::Clip& clipIn, ClipAudio& out) const
{
    // A warped clip measures its offset and window in the stretched time it
    // plays in: in the file they're where its curve puts them.
    auto        mapped = clipIn;
    const auto  curve  = model::warpedit::curveFor(history_.current(), clipIn);
    const auto* clip   = &mapped;
    if (curve.warped())
    {
        const auto   clock   = model::clockFor(history_.current());
        const double seconds = clock.secondsBetween(clipIn.startBeats, clipIn.startBeats + clipIn.lengthBeats);
        const double from    = curve.fileSeconds(clipIn.sourceOffsetSeconds);
        const double to      = curve.fileSeconds(clipIn.sourceOffsetSeconds + seconds);
        mapped.sourceOffsetSeconds = from;
        mapped.lengthBeats         = clock.beatsAfter(clipIn.startBeats, to - from);
    }

    out.file      = juce::File(clip->audioFile);
    auto sequence = engine::sequencefile::sequenceOf(out.file);
    if (! sequence || sequence->sampleRate <= 0.0)
        return false;

    out.sequence = std::move(*sequence);
    out.window   = clipSampleWindow(*clip,
                                    (int) juce::jmin<std::int64_t>(out.sequence.length(),
                                                                   std::numeric_limits<int>::max()),
                                    out.sequence.sampleRate, model::clockFor(history_.current()));
    return true;
}

/** Samples [from, to) of the clip, counted from its start and clamped to it.

    Only those samples are read, however long the recording, and always fresh
    rather than from AudioEngine's decode cache: that cache is shared by every
    clip playing the same file, so processing a buffer borrowed from it would
    silently alter all of them. */
std::vector<std::vector<float>> MainComponent::readClipAudio(const ClipAudio& audio, int from, int to) const
{
    const int length = audio.window.length();
    from = juce::jlimit(0, length, from);
    to   = juce::jlimit(from, length, to);

    juce::AudioBuffer<float> buffer;
    if (! engine::sequencefile::readRange(audio.file, (juce::int64) audio.window.start + from, to - from, buffer))
        return {};

    std::vector<std::vector<float>> channels((size_t) buffer.getNumChannels());
    if (buffer.getNumSamples() > 0)
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            channels[(size_t) ch].assign(buffer.getReadPointer(ch), buffer.getReadPointer(ch) + buffer.getNumSamples());

    return channels;
}

/** The nearest zero crossing to sample @p at of the clip (counted from its
    start), reading only the samples the search can reach.

    Decided from the first channel and applied to all: snapping each channel
    to its own crossing would shear a stereo file apart. */
int MainComponent::zeroCrossingNear(const ClipAudio& audio, int at) const
{
    constexpr int radius = 512;

    const int length = audio.window.length();
    at = juce::jlimit(0, length, at);

    // One sample more either side than the search reaches, so a crossing at
    // the edge of its reach has the sample before it to compare against.
    const int  from   = juce::jmax(0, at - radius - 1);
    const auto nearby = readClipAudio(audio, from, at + radius + 1);
    if (nearby.empty())
        return at;

    return from + engine::audioedits::nearestZeroCrossing(nearby[0], at - from, radius);
}

/** Moves each of @p clipSeconds (seconds from the selected clip's start) to
    the nearest zero crossing in its audio, so a clip edge placed there
    doesn't click. Left as given if the clip can't be read. */
std::vector<double> MainComponent::zeroCrossingsNear(std::vector<double> clipSeconds) const
{
    ClipAudio audio;
    if (! openSelectedClipAudio(audio) || audio.window.isEmpty())
        return clipSeconds;

    const double sampleRate = audio.sequence.sampleRate;
    for (auto& seconds : clipSeconds)
        seconds = (double) zeroCrossingNear(audio, (int) std::llround(seconds * sampleRate)) / sampleRate;

    return clipSeconds;
}

/** Copies the selection into the audio clipboard. Non-destructive, so it
    doesn't go through replaceClipAudio. */
void MainComponent::copyAudioSelection()
{
    ClipAudio audio;
    int       from = 0, to = 0;
    if (! openSelectedClipAudio(audio) || ! selectedClipRange(audio, from, to, false))
    {
        showError("Select part of the clip first");
        return;
    }

    auto channels = readClipAudio(audio, from, to);
    if (channels.empty())
    {
        showError("Could not read " + audio.file.getFileName());
        return;
    }

    audioClipboard_           = std::move(channels);
    razorClipboardIsLatest_   = false; // Paste means this now
    audioClipboardSampleRate_ = audio.sequence.sampleRate;
    showStatus("Copied " + juce::String((double) (to - from) / audio.sequence.sampleRate, 2) + "s");
}

/** Runs @p transform over the selected samples and puts whatever it leaves
    (the same number, more, fewer or none) in their place.

    Only the selection is read, and only what the transform leaves is written:
    the rest of the clip stays in the blocks it's already in. That's what keeps
    an edit to a two-hour recording as quick as one to a three-second take. */
bool MainComponent::editSelection(
    const juce::String& label, bool snapToZeroCrossings,
    const std::function<void(std::vector<std::vector<float>>&, double sampleRate)>& transform)
{
    if (selectedAudioClip() == nullptr)
        return false;

    // For a destructive edit "no selection" must refuse rather than mean
    // "the whole clip" — a stray click before Cut would otherwise destroy
    // the take.
    if (audioEditor_.selection().isEmpty())
    {
        showError("Select part of the clip first");
        return false;
    }

    ClipAudio audio;
    if (! openSelectedClipAudio(audio))
    {
        showError("Could not read that clip");
        return false;
    }

    int from = 0, to = 0;
    if (! selectedClipRange(audio, from, to, snapToZeroCrossings) || to <= from)
    {
        showError("Select part of the clip first");
        return false;
    }
    if (previewing_)
        to = juce::jmin(to, from + (int) (kPreviewSeconds * audio.sequence.sampleRate));

    auto selection = readClipAudio(audio, from, to);
    if (selection.empty())
    {
        showError("Could not read " + audio.file.getFileName());
        return false;
    }

    if (previewing_)
    {
        const auto original = selection;
        transform(selection, audio.sequence.sampleRate);
        return capturePreview(original, selection, audio.sequence.sampleRate);
    }

    transform(selection, audio.sequence.sampleRate);
    return replaceClipAudio(label, audio, from, to, selection);
}

void MainComponent::cutAudioSelection()
{
    const auto range = audioEditor_.selection();

    if (editSelection("Cut audio", true, [this](std::vector<std::vector<float>>& selection, double sampleRate)
        {
            // Lifted from the same samples that are about to be cut.
            audioClipboard_           = selection;
            razorClipboardIsLatest_   = false;
            audioClipboardSampleRate_ = sampleRate;

            for (auto& channel : selection)
                channel.clear();
        }))
        showStatus("Cut " + juce::String(range.lengthSeconds(), 2) + "s");
}

void MainComponent::deleteAudioSelection()
{
    const auto range = audioEditor_.selection();

    if (editSelection("Delete audio", true, [](std::vector<std::vector<float>>& selection, double)
        {
            for (auto& channel : selection)
                channel.clear();
        }))
        showStatus("Deleted " + juce::String(range.lengthSeconds(), 2) + "s");
}

/** Pastes the clipboard at the selection's start, replacing the selection if
    there is one. Resamples when the clipboard came from a file at another
    rate — otherwise pasting 44.1k into 48k would play back too fast. */
void MainComponent::pasteAudioAtSelection()
{
    if (audioClipboard_.empty())
    {
        showError("Nothing to paste");
        return;
    }

    const auto range = audioEditor_.selection();

    // With no selection, paste lands at the cursor — not at the start. It
    // used to read startSeconds off an *empty* range, which is always zero,
    // so every paste without a selection went to the beginning of the clip
    // however far along the cursor had been placed.
    const double atSeconds = range.isEmpty() ? audioEditor_.cursorSeconds() : range.startSeconds;

    ClipAudio audio;
    if (! openSelectedClipAudio(audio))
    {
        if (selectedAudioClip() != nullptr)
            showError("Could not read that clip");
        return;
    }

    const double sampleRate = audio.sequence.sampleRate;
    const int    length     = audio.window.length();
    const int    wanted     = juce::jmax(0, (int) std::llround(atSeconds * sampleRate));
    const int    at         = juce::jmin(wanted, length);
    const int    until      = range.isEmpty()
                                  ? at
                                  : juce::jlimit(at, length, (int) std::llround(range.endSeconds * sampleRate));
    const double ratio      = audioClipboardSampleRate_ > 0.0 ? audioClipboardSampleRate_ / sampleRate : 1.0;

    std::vector<std::vector<float>> replacement((size_t) juce::jmax(1, audio.sequence.numChannels));
    for (int ch = 0; ch < (int) replacement.size(); ++ch)
    {
        // A cursor past the end of the clip is a request to paste *after* the
        // recording, so the gap is filled with silence rather than the paste
        // being dragged back to the last sample.
        auto& out = replacement[(size_t) ch];
        out.assign((size_t) (wanted - at), 0.0f);

        // A mono clipboard into a stereo clip (or the reverse) reuses the
        // last available channel rather than refusing — the same rule the
        // players follow for channel-count mismatches.
        const auto& source = audioClipboard_[(size_t) juce::jmin(ch, (int) audioClipboard_.size() - 1)];
        const auto  fitted = std::abs(ratio - 1.0) < 1.0e-9
                                 ? source
                                 : engine::audioedits::resample(source, ratio);
        out.insert(out.end(), fitted.begin(), fitted.end());
    }

    if (replaceClipAudio("Paste audio", audio, at, until, replacement))
        showStatus("Pasted");
}

/** Trims the clip to the selection without touching its file: the clip's
    window moves onto the selection, so the audio either side is still there
    to drag back out from the timeline. The kept audio stays where it was on
    the timeline rather than jumping back to the clip's old start. */
void MainComponent::trimToAudioSelection()
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return;

    const auto range = audioEditor_.selection();
    if (range.isEmpty())
    {
        showError("Select part of the clip first");
        return;
    }

    // Snapped, as the destructive trim was: a clip edge that lands mid-cycle
    // clicks.
    auto edges = zeroCrossingsNear({ range.startSeconds, range.endSeconds });
    if (edges[1] < edges[0])
        std::swap(edges[0], edges[1]);

    const double from = edges[0];
    const double to   = edges[1];
    if (to - from <= 0.0)
    {
        showError("That would leave the clip empty");
        return;
    }

    const int    trackIndex = selectedTrackIndex_;
    const int    clipIndex  = selectedClipIndex_;
    history_.edit("Trim audio", [trackIndex, clipIndex, from, to](model::Song& s)
    {
        const auto clock = model::clockFor(s);
        auto& target = s.tracks[(size_t) trackIndex].clips[(size_t) clipIndex];
        target = trimClipToRange(target, from, to, clock);
    });

    syncEngineTracks();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    showStatus("Trimmed to " + juce::String(to - from, 2) + "s");
}

void MainComponent::silenceAudioSelection()
{
    // No zero-crossing snap: nothing moves, so there is no join to click.
    if (editSelection("Silence audio", false, [](std::vector<std::vector<float>>& selection, double)
        {
            for (auto& channel : selection)
                channel = engine::audioedits::silenceRange(channel, 0, (int) channel.size());
        }))
        showStatus("Silenced");
}

void MainComponent::fadeInAudioSelection()
{
    if (editSelection("Fade in", false, [](std::vector<std::vector<float>>& selection, double)
        {
            for (auto& channel : selection)
                channel = engine::audioedits::fadeIn(channel, 0, (int) channel.size());
        }))
        showStatus("Faded in");
}

void MainComponent::fadeOutAudioSelection()
{
    if (editSelection("Fade out", false, [](std::vector<std::vector<float>>& selection, double)
        {
            for (auto& channel : selection)
                channel = engine::audioedits::fadeOut(channel, 0, (int) channel.size());
        }))
        showStatus("Faded out");
}

void MainComponent::studioFadeOutAudioSelection()
{
    if (editSelection("Studio fade out", false, [](std::vector<std::vector<float>>& selection, double sampleRate)
        {
            for (auto& channel : selection)
                channel = engine::audioedits::studioFadeOut(channel, 0, (int) channel.size(), sampleRate);
        }))
        showStatus("Faded out");
}

void MainComponent::reverseAudioSelection()
{
    if (editSelection("Reverse audio", true, [](std::vector<std::vector<float>>& selection, double)
        {
            for (auto& channel : selection)
                channel = engine::audioedits::reverseRange(channel, 0, (int) channel.size());
        }))
        showStatus("Reversed");
}

/** Splits the clip in two at the selection's start without touching its
    file: both halves play the same recording, the second from further in.
    It used to write each half out as a file of its own, which doubled the
    disk use of every split and made rejoining them impossible. */
void MainComponent::splitClipAtSelection()
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return;

    const auto range = audioEditor_.selection();
    if (range.isEmpty())
    {
        showError("Select where to split first");
        return;
    }

    const auto   clock       = model::clockFor(history_.current());
    const double clipSeconds = clipAudibleSeconds(*clip, engine_.probeDurationSeconds(juce::File(clip->audioFile)),
                                                  clock);
    const double at          = zeroCrossingsNear({ range.startSeconds })[0];

    if (at <= 0.0 || at >= clipSeconds)
    {
        showError("That split point is at the very edge of the clip");
        return;
    }

    const int trackIndex = selectedTrackIndex_;
    const int clipIndex  = selectedClipIndex_;

    history_.edit("Split audio", [trackIndex, clipIndex, at, clock](model::Song& s)
    {
        auto&      track  = s.tracks[(size_t) trackIndex];
        const auto halves = splitClipAt(track.clips[(size_t) clipIndex], at, clock);

        track.clips[(size_t) clipIndex] = halves.first;
        model::addClip(s, track.id, halves.second); // reissues the id
    });

    syncEngineTracks();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    showStatus("Split at " + juce::String(at, 2) + "s");
}

/** Offers a scratch effect chain to render into the selection. */
void MainComponent::showApplyEffectsDialog()
{
    // A time selection in the arrangement first, as the edit commands do;
    // otherwise the audio editor's selection.
    const auto isSelectedAudioTrack = [this](const model::Track& track)
    {
        return track.type == model::TrackType::Audio && timeSelection_.includes(track.id);
    };
    const auto& tracks          = history_.current().tracks;
    const bool  onTimeSelection = arrangementSelectionApplies() && ! timeSelection_.isEmpty()
                               && std::any_of(tracks.begin(), tracks.end(), isSelectedAudioTrack);

    if (! onTimeSelection && (selectedAudioClip() == nullptr || audioEditor_.selection().isEmpty()))
    {
        showError("Select part of a clip in the audio editor, or time across audio tracks, first");
        return;
    }

    auto dialog = std::make_unique<ApplyEffectsDialog>();
    dialog->setSize(520, 460);

    dialog->setUserPresets(userEffectPresets_);
    dialog->setAvailablePlugins(engine_.pluginHost().offeredPlugins());
    dialog->onPluginEditorRequested = [this](int slotIndex, const model::EffectSlot& slot)
    {
        openScratchPluginEditor(slotIndex, slot);
    };
    dialog->onChainAboutToChange = [this] { closeScratchPluginEditors(); };
    dialog->onPresetSaveRequested = [this](const model::EffectSlot& slot) { promptToSaveEffectPreset(slot); };
    dialog->onUserPresetDeleted   = [this](const std::string& effectId, const std::string& name)
    {
        deleteUserEffectPreset(effectId, name);
    };
    applyEffectsDialog_ = dialog.get();

    dialog->onPreview   = [this, onTimeSelection](const std::vector<model::EffectSlot>& chain)
    {
        if (onTimeSelection)
            previewEffectsOnTimeSelection(chain);
        else
            previewEffectsOnSelection(chain);
    };
    dialog->onDismissed = [safe = juce::Component::SafePointer<MainComponent>(this)]
    {
        if (safe != nullptr)
        {
            safe->engine_.stopAudition();
            safe->closeScratchPluginEditors();
        }
    };

    auto* raw = dialog.get();
    raw->onSaveFavorite = [this](const std::vector<model::EffectSlot>& chain) { promptSaveFavorite(withScratchPluginStates(chain)); };
    raw->onApply = [this, raw, onTimeSelection](const std::vector<model::EffectSlot>& chain)
    {
        engine_.stopAudition();
        const auto before = history_.stateId();
        if (onTimeSelection)
            applyEffectsToTimeSelection(chain);
        else
            applyEffectsToSelection(chain);
        if (history_.stateId() != before)
            noteMacroEffects(withScratchPluginStates(chain));
        if (auto* window = raw->findParentComponentOfClass<juce::DialogWindow>())
            window->exitModalState(0);
    };
    raw->onCancel = [raw]
    {
        if (auto* window = raw->findParentComponentOfClass<juce::DialogWindow>())
            window->exitModalState(0);
    };

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(dialog.release());
    options.dialogTitle                  = "Apply Effects to Selection";
    options.dialogBackgroundColour       = getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar            = true;
    options.resizable                    = true;
    options.launchAsync();
}

/** Plays the start of the selection through @p chain without changing
    anything, or stops a preview that is already playing, which is what
    pressing Preview a second time means. */
void MainComponent::previewEffectsOnSelection(const std::vector<model::EffectSlot>& chain)
{
    if (engine_.isAuditioning())
    {
        engine_.stopAudition();
        showStatus("Preview stopped");
        return;
    }

    if (enabledEffectCount(chain) == 0)
    {
        showError("Add an effect first");
        return;
    }

    ClipAudio audio;
    int       from = 0, to = 0;
    if (! openSelectedClipAudio(audio) || ! selectedClipRange(audio, from, to, false) || to <= from)
    {
        showError("Select part of the clip first");
        return;
    }

    const double sampleRate = audio.sequence.sampleRate;
    const int    count      = juce::jmin(to - from, (int) std::llround(kEffectPreviewSeconds * sampleRate));
    const auto   channels   = readClipAudio(audio, from, from + count);
    if (channels.empty())
    {
        showError("Could not read " + audio.file.getFileName());
        return;
    }

    const int numChannels = (int) channels.size();
    juce::AudioBuffer<float> block(numChannels, count);
    for (int ch = 0; ch < numChannels; ++ch)
        std::copy(channels[(size_t) ch].begin(), channels[(size_t) ch].end(), block.getWritePointer(ch));

    showBusy("Rendering preview...");
    if (const auto result = renderEffectChain(withScratchPluginStates(chain), block, sampleRate,
                                              history_.current().bpm, engine_.pluginHost(),
                                              selectedClipLayout(numChannels));
        ! result.ok)
    {
        showError(result.error);
        return;
    }

    // A few milliseconds of fade at each end, so a preview that starts or
    // ends mid-waveform doesn't click.
    const int fade = juce::jmin(count / 2, (int) std::llround(sampleRate * kEffectEdgeFadeSeconds));
    if (fade > 0)
    {
        block.applyGainRamp(0, fade, 0.0f, 1.0f);
        block.applyGainRamp(count - fade, fade, 1.0f, 0.0f);
    }

    // The song stops: a preview heard over the mix is hard to judge.
    post(Cmd::SetPlaying, 0.0);
    engine_.startAudition(block, sampleRate, selectedClipLayout(block.getNumChannels()));
    showStatus("Previewing " + juce::String((double) count / sampleRate, 1) + "s - press Preview again to stop");
}

/** Renders @p chain into the selected range.

    Rendered first, over a copy of the selection, and only then written: a
    plugin that won't load stops the whole apply before anything reaches
    disk, rather than leaving an undo step that changed nothing.

    The result is blended back over the original with a short crossfade at
    each boundary. Without it an effect that changes level — any compressor,
    or a reverb's wet mix — produces a step at the edges of the selection,
    heard as a click exactly where the edit begins and ends. A few
    milliseconds of blend removes it and is far too short to be heard as a
    fade. */
void MainComponent::applyEffectsToSelection(const std::vector<model::EffectSlot>& chain)
{
    if (audioEditor_.selection().isEmpty())
        return;

    if (enabledEffectCount(chain) == 0)
    {
        showError("Add an effect first");
        return;
    }

    ClipAudio audio;
    int       from = 0, to = 0;
    if (! openSelectedClipAudio(audio) || ! selectedClipRange(audio, from, to, false) || to <= from)
    {
        showError("Select part of the clip first");
        return;
    }

    const double sampleRate = audio.sequence.sampleRate;
    auto         channels   = readClipAudio(audio, from, to);
    if (channels.empty())
    {
        showError("Could not read " + audio.file.getFileName());
        return;
    }

    const int numChannels = (int) channels.size();
    juce::AudioBuffer<float> rendered(numChannels, to - from);
    for (int ch = 0; ch < numChannels; ++ch)
        std::copy(channels[(size_t) ch].begin(), channels[(size_t) ch].end(), rendered.getWritePointer(ch));

    showBusy("Applying effects...");
    if (const auto result = renderEffectChain(withScratchPluginStates(chain), rendered, sampleRate,
                                              history_.current().bpm, engine_.pluginHost(),
                                              selectedClipLayout(numChannels));
        ! result.ok)
    {
        showError(result.error);
        return;
    }

    // Blended back over the original at both edges.
    const int count = juce::jmin(rendered.getNumSamples(), to - from);
    const int fade  = juce::jmin(count / 2, (int) std::llround(sampleRate * kEffectEdgeFadeSeconds));
    for (int ch = 0; ch < numChannels; ++ch)
    {
        auto*       destination = channels[(size_t) ch].data();
        const auto* processed   = rendered.getReadPointer(juce::jmin(ch, rendered.getNumChannels() - 1));

        for (int i = 0; i < count; ++i)
        {
            float wet = 1.0f;
            if (fade > 0)
            {
                if (i < fade)                 wet = (float) i / (float) fade;
                else if (i >= count - fade)   wet = (float) (count - 1 - i) / (float) fade;
            }
            destination[i] = destination[i] * (1.0f - wet) + processed[i] * wet;
        }
    }

    if (replaceClipAudio("Apply effects", audio, from, to, channels))
        showStatus("Applied effects");
}

/** Opens an editor on a plugin slot of the Apply Effects dialog. That chain
    isn't playing on any track, so the editor gets an instance of its own,
    with the slot's state restored; its settings go back to the dialog when
    the window closes, and are read from it directly before a preview or an
    apply, so an editor left open still counts. */
void MainComponent::openScratchPluginEditor(int slotIndex, const model::EffectSlot& slot)
{
    for (auto& editor : scratchPluginEditors_)
    {
        if (editor->slotIndex == slotIndex)
        {
            editor->window->toFront(true);
            return;
        }
    }

    std::string  error;
    const double rate     = engine_.sampleRate() > 0.0 ? engine_.sampleRate() : 48000.0;
    auto         instance = engine_.pluginHost().createInstance(pluginFormatName(slot.plugin.format),
                                                                slot.plugin.identifier, rate, 512, &error);
    if (instance == nullptr)
    {
        showError("That plugin isn't loaded on this machine");
        return;
    }

    juce::MemoryBlock state;
    if (! slot.plugin.state.empty() && state.fromBase64Encoding(juce::String(slot.plugin.state)) && state.getSize() > 0)
        instance->setStateInformation(state.getData(), (int) state.getSize());

    auto editor       = std::make_unique<ScratchPluginEditor>();
    editor->slotIndex = slotIndex;
    editor->instance  = std::move(instance);
    editor->window    = std::make_unique<PluginEditorWindow>(editor->instance->getName(), *editor->instance);
    editor->window->onCloseRequested = [this](PluginEditorWindow* window)
    {
        for (auto it = scratchPluginEditors_.begin(); it != scratchPluginEditors_.end(); ++it)
        {
            if ((*it)->window.get() != window)
                continue;

            if (applyEffectsDialog_ != nullptr)
                applyEffectsDialog_->setPluginState((*it)->slotIndex, pluginStateOf(*(*it)->instance));

            scratchPluginEditors_.erase(it);
            return;
        }
    };

    scratchPluginEditors_.push_back(std::move(editor));
}

/** @p chain with the current settings of any plugin being edited from the
    Apply Effects dialog. */
std::vector<model::EffectSlot> MainComponent::withScratchPluginStates(std::vector<model::EffectSlot> chain) const
{
    for (const auto& editor : scratchPluginEditors_)
        if (editor->slotIndex >= 0 && editor->slotIndex < (int) chain.size()
            && chain[(size_t) editor->slotIndex].kind == model::EffectKind::Plugin)
            chain[(size_t) editor->slotIndex].plugin.state = pluginStateOf(*editor->instance);

    return chain;
}

/** Closes the dialog's plugin editors, handing their settings back first.
    Called before its chain is reordered or shortened, while each editor's
    slot index still names its slot, and when the dialog goes away. */
void MainComponent::closeScratchPluginEditors()
{
    if (applyEffectsDialog_ != nullptr)
        for (const auto& editor : scratchPluginEditors_)
            applyEffectsDialog_->setPluginState(editor->slotIndex, pluginStateOf(*editor->instance));

    scratchPluginEditors_.clear();
}

/** Measures the frequency content of the audio editor's selection.

    Falls back to the whole clip when nothing is selected: unlike the
    destructive actions, analysing everything is harmless — the same rule the
    audition transport follows. */
void MainComponent::analyseSelection()
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
    {
        showError("Select an audio clip first");
        return;
    }

    ClipAudio audio;
    if (! openSelectedClipAudio(audio) || audio.window.isEmpty())
    {
        showError("Could not read that clip");
        return;
    }

    const double sampleRate = audio.sequence.sampleRate;
    const auto   range      = audioEditor_.selection();
    const int    length     = audio.window.length();
    const int    from       = range.isEmpty() ? 0
                                : juce::jlimit(0, length, (int) std::llround(range.startSeconds * sampleRate));
    const int    to         = range.isEmpty() ? length
                                : juce::jlimit(from, length, (int) std::llround(range.endSeconds * sampleRate));

    const auto channels = readClipAudio(audio, from, to);
    if (channels.empty())
    {
        showError("Could not read that clip");
        return;
    }

    // Channel 0 rather than a sum: summing a stereo pair cancels whatever is
    // out of phase between them, which would hide exactly the kind of problem
    // someone opens an analyser to find.
    const auto& passage = channels[0];

    const auto measured = engine::spectrum::analyse(passage, sampleRate);
    if (measured.isEmpty())
    {
        showError("That selection is too short to analyse - select at least ~50ms");
        return;
    }

    analyserPane_.setSpectrum(measured);
    showStatus("Analysed " + juce::String((double) (to - from) / sampleRate, 2) + "s");
}

void MainComponent::showPaulstretchDialog()
{
    if (selectedAudioClip() == nullptr)
    {
        showError("Select an audio clip first");
        return;
    }


    previewedDialog("Paulstretch",
                    "Stretches the whole clip many times over into a smooth pad. "
                    "For small changes use Change Tempo instead - this deliberately "
                    "throws away the sound's timing.")
        .number("paulstretch.factor", "Stretch by (times):", 8.0, 1.0, 100.0)
        .number("paulstretch.window", "Window (seconds: longer is smoother):", 0.25, 0.02, 2.0)
        .show("Stretch", [this](const FormDialog::Values& v)
        {
            paulstretchSelectedClip(v.number("paulstretch.factor"), v.number("paulstretch.window"));
        });
}

void MainComponent::paulstretchSelectedClip(double stretch, double windowSeconds)
{
    showBusy("Stretching...");

    const bool applied = editWholeClip("Paulstretch", [stretch, windowSeconds](std::vector<std::vector<float>>& channels,
                                                                               double sampleRate)
    {
        // One seed for every channel, so a stereo pair keeps its image
        // rather than drifting into two different washes.
        for (auto& channel : channels)
            channel = engine::timestretch::paulstretch(channel, stretch, windowSeconds, sampleRate);
    });

    if (applied)
        showStatus("Stretched " + juce::String(stretch, 1) + "x");
}

void MainComponent::showChangeTempoDialog()
{
    if (selectedAudioClip() == nullptr)
    {
        showError("Select an audio clip first");
        return;
    }


    previewedDialog("Change Tempo", "Makes the whole clip faster or slower without changing its pitch.")
        .number("changeTempo.percent", "Change (%: 50 is half as fast again, -25 a quarter slower):", 10.0, -90.0, 400.0)
        .show("Apply", [this](const FormDialog::Values& v) { changeTempoOfSelectedClip(v.number("changeTempo.percent")); });
}

/** Change Tempo, as Audacity's: the whole clip played @p percent faster (or
    slower, for a negative change) at the same pitch, by Signalsmith Stretch
    (engine/HqStretch.h), all channels together. The clip's length follows. */
void MainComponent::changeTempoOfSelectedClip(double percent)
{
    if (std::abs(percent) < 1.0e-6)
        return;

    showBusy("Processing...");
    const double lengthFactor = 1.0 / (1.0 + percent / 100.0);

    const bool applied = editWholeClip("Change tempo", [lengthFactor](std::vector<std::vector<float>>& channels, double rate)
    {
        engine::hqstretch::Settings settings;
        settings.lengthFactor = lengthFactor;
        auto stretched        = engine::hqstretch::process(channels, rate, settings);
        if (! stretched.empty())
        {
            channels = std::move(stretched);
            return;
        }
        for (auto& channel : channels) // too short for it: the phase vocoder
            channel = engine::timestretch::timeStretch(channel, lengthFactor);
    });

    if (applied)
        showStatus("Tempo changed by " + juce::String(percent > 0 ? "+" : "") + juce::String(percent, 1) + "%");
}

/** Sliding Stretch, as Audacity's: tempo and pitch moving steadily from a
    start value to an end value across the whole clip (whole, as Change Tempo
    is, because the length changes). */
void MainComponent::showSlidingStretchDialog()
{
    if (selectedAudioClip() == nullptr)
    {
        showError("Select an audio clip first");
        return;
    }


    previewedDialog("Sliding Stretch", "Tempo and pitch that change steadily from the start of the clip to its end.")
        .number("slidingStretch.startTempo", "Tempo change at the start (%):", 0.0, -90.0, 400.0)
        .number("slidingStretch.endTempo", "Tempo change at the end (%):", 0.0, -90.0, 400.0)
        .number("slidingStretch.startPitch", "Pitch at the start (semitones):", 0.0, -24.0, 24.0)
        .number("slidingStretch.endPitch", "Pitch at the end (semitones):", 0.0, -24.0, 24.0)
        .choice("speedPitch.keepFormants", "Voice character:", { "Moves with the pitch", "Stays put (for voices)" }, 1)
        .show("Apply", [this](const FormDialog::Values& v)
        {
            engine::hqstretch::Slide slide;
            slide.startTempoPercent = v.number("slidingStretch.startTempo");
            slide.endTempoPercent   = v.number("slidingStretch.endTempo");
            slide.startSemitones    = v.number("slidingStretch.startPitch");
            slide.endSemitones      = v.number("slidingStretch.endPitch");
            slide.keepFormants      = v.choice("speedPitch.keepFormants") == 1;
            applySlidingStretch(slide);
        });
}

void MainComponent::applySlidingStretch(const engine::hqstretch::Slide& slide)
{
    const bool nothing = std::abs(slide.startTempoPercent) < 1.0e-9 && std::abs(slide.endTempoPercent) < 1.0e-9
                      && std::abs(slide.startSemitones) < 1.0e-9 && std::abs(slide.endSemitones) < 1.0e-9;
    if (nothing)
        return;

    showBusy("Stretching...");
    bool       tooShort = false;
    const bool applied  = editWholeClip("Sliding stretch", [&slide, &tooShort](std::vector<std::vector<float>>& channels,
                                                                                double rate)
    {
        auto stretched = engine::hqstretch::slide(channels, rate, slide);
        if (stretched.empty())
            tooShort = true;
        else
            channels = std::move(stretched);
    });

    if (tooShort)
        showError("That clip is too short to stretch gradually");
    else if (applied)
        showStatus("Stretched from " + juce::String(slide.startTempoPercent, 1) + "% to "
                   + juce::String(slide.endTempoPercent, 1) + "% tempo, " + juce::String(slide.startSemitones, 1)
                   + " to " + juce::String(slide.endSemitones, 1) + " semitones");
}

/** Normalize, with Audacity's options. A plain peak target on the whole clip
    stays non-destructive, as the editor's button is: the clip's gain is set.
    Taking out DC offset, evening the channels out independently, or working
    on only a selection changes the audio itself, as one undo step. */
void MainComponent::showNormalizeDialog()
{
    if (selectedAudioClip() == nullptr)
    {
        showError("Select an audio clip first");
        return;
    }


    previewedDialog("Normalize",
                    "Brings the selection, or the whole clip, up (or down) so its loudest moment reaches a level.")
        .number("normalize.peakDb", "Peak (dB):", -1.0, -60.0, 0.0)
        .choice("normalize.removeDc", "DC offset:", { "Leave it", "Remove it" }, 1)
        .choice("normalize.independently", "Channels:", { "Together (keeps their balance)", "Each on its own" }, 0)
        .show("Apply", [this](const FormDialog::Values& v)
        {
            normalizeWithOptions(juce::Decibels::decibelsToGain((float) v.number("normalize.peakDb")),
                                 v.choice("normalize.removeDc") == 1, v.choice("normalize.independently") == 1);
        });
}

void MainComponent::normalizeWithOptions(float targetPeak, bool removeDc, bool independently)
{
    const bool whole = audioEditor_.selection().isEmpty();
    if (whole && ! removeDc && ! independently)
    {
        normaliseSelectedClipTo(targetPeak); // the clip's gain, the file untouched
        return;
    }

    // The clip's gain applies on top of whatever is written, so the audio is
    // brought to the target as it will play: the target less that gain.
    const float playGain = juce::Decibels::decibelsToGain(selectedAudioClip()->gainDb);
    const float target   = playGain > 0.0f ? targetPeak / playGain : targetPeak;

    bool       silent    = false;
    const auto transform = [target, removeDc, independently, &silent](std::vector<std::vector<float>>& channels, double)
    {
        silent = ! engine::audioedits::normalize(channels, target, removeDc, independently);
    };
    showBusy("Normalizing...");
    const bool edited = whole ? editWholeClip("Normalize", transform) : editSelection("Normalize", false, transform);
    if (silent)
        showError("That's silent: there's no peak to normalize to");
    else if (edited)
        showStatus(juce::String("Normalized to ") + juce::String(juce::Decibels::gainToDecibels(targetPeak), 1) + " dB"
                   + (removeDc ? ", DC removed" : "") + (independently ? ", each channel on its own" : ""));
}

/** Speed and pitch, on the whole clip.

    Whole clip rather than a selection on purpose: both change the audio's
    duration, and splicing a re-timed section back into the middle of a clip
    would either leave a gap or overlap what follows. Audacity's own
    Change Speed works this way for the same reason. */
void MainComponent::showSpeedPitchDialog()
{
    if (selectedAudioClip() == nullptr)
        return;


    juce::StringArray semitones;
    for (int i = -12; i <= 12; ++i)
        semitones.add(i == 0 ? juce::String("0 (unchanged)") : juce::String(i > 0 ? "+" : "") + juce::String(i));

    dialog("Speed and Pitch")
        .choice("speed", "Speed (moves pitch with it):", { "0.5x (half)", "0.75x", "1x (unchanged)", "1.5x", "2x (double)" }, 2)
        .unsaved()
        .choice("pitch", "Pitch, keeping the length:", semitones, 12) // 0
        .unsaved()
        .choice("speedPitch.keepFormants", "Voice character:", { "Moves with the pitch", "Stays put (for voices)" }, 1)
        .show("Apply", [this](const FormDialog::Values& v)
        {
            static const double kSpeeds[] = { 0.5, 0.75, 1.0, 1.5, 2.0 };
            applySpeedAndPitch(kSpeeds[(size_t) v.choice("speed")], (double) (v.choice("pitch") - 12),
                               v.choice("speedPitch.keepFormants") == 1);
        });
}

/** Applies a speed change and a pitch shift to the whole clip.

    Speed first, then pitch: the pitch shift preserves length, so doing it
    second means it operates on the already-retimed audio and the two
    settings compose the way the dialog implies. The shift is Signalsmith
    Stretch's (engine/HqStretch.h), which can keep a voice's formants where
    they were, so it doesn't turn into a chipmunk or a giant. */
void MainComponent::applySpeedAndPitch(double speedFactor, double semitones, bool keepFormants)
{
    const bool changesSpeed = std::abs(speedFactor - 1.0) > 1.0e-9;
    const bool changesPitch = std::abs(semitones) > 1.0e-9;

    if (! changesSpeed && ! changesPitch)
        return;

    showBusy("Processing...");

    const bool applied = editWholeClip("Speed and pitch",
        [speedFactor, semitones, changesSpeed, changesPitch, keepFormants](std::vector<std::vector<float>>& channels,
                                                                            double rate)
    {
        if (changesSpeed)
            for (auto& channel : channels)
                channel = engine::timestretch::changeSpeed(channel, speedFactor);
        if (! changesPitch)
            return;

        engine::hqstretch::Settings settings;
        settings.semitones    = semitones;
        settings.keepFormants = keepFormants;
        auto shifted          = engine::hqstretch::process(channels, rate, settings);
        if (! shifted.empty())
        {
            channels = std::move(shifted);
            return;
        }
        for (auto& channel : channels) // too short for it: the phase vocoder
            channel = engine::timestretch::pitchShift(channel, semitones);
    });

    if (applied)
    {
        juce::String what;
        if (changesSpeed) what += juce::String(speedFactor, 2) + "x speed";
        if (changesSpeed && changesPitch) what += ", ";
        if (changesPitch) what += juce::String(semitones > 0 ? "+" : "") + juce::String((int) semitones) + " semitones";
        showStatus("Applied " + what);
    }
}

/** The song beat a point in the selected clip's file corresponds to.

    The audio editor works in seconds into a file; the transport works in
    song beats. This is the one place that conversion lives, so the click
    gesture and the playhead drawing can't disagree about it. */
double MainComponent::songBeatForClipSeconds(double secondsIntoFile) const
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return 0.0;

    // Clips start at their beat and play in real time, through the tempo map.
    return clip->startBeats + model::clockFor(history_.current()).beatsAfter(clip->startBeats, std::max(0.0, secondsIntoFile));
}

/** The inverse: where the song's playhead falls inside the selected clip's
    file. Negative before the clip starts, past its end after — the editor
    simply draws the playhead off the edge of the view in both cases. */
double MainComponent::clipSecondsForSongBeat(double beat) const
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return 0.0;

    const auto clock = model::clockFor(history_.current());
    if (! clock.valid())
        return 0.0;

    return clock.secondsBetween(clip->startBeats, beat);
}

/** Measures the noise in the selected range, per channel.

    Per channel rather than from a mono sum: a stereo recording's two sides
    routinely have different noise floors (different preamps, or one side
    nearer a fan), and subtracting an average from both would under-clean one
    and over-clean the other. */
void MainComponent::captureNoisePrint()
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return;

    const auto range = audioEditor_.selection();
    if (range.isEmpty())
    {
        showError("Select a passage of noise first");
        return;
    }

    const juce::File                file(clip->audioFile);
    ClipAudio                       audio;
    int                             from = 0, to = 0;
    std::vector<std::vector<float>> channels;

    if (openSelectedClipAudio(audio) && selectedClipRange(audio, from, to, false))
        channels = readClipAudio(audio, from, to);

    if (channels.empty())
    {
        showError("Could not read " + file.getFileName());
        return;
    }

    std::vector<engine::NoiseProfile> profiles;
    for (const auto& passage : channels)
        profiles.push_back(engine::noisereduction::captureNoiseProfile(passage));

    // captureNoiseProfile refuses a passage shorter than one analysis frame,
    // which is the honest answer rather than a profile built from padding —
    // so that refusal has to be reported, not silently stored.
    if (profiles.empty() || profiles[0].isEmpty())
    {
        showError("That selection is too short to measure - select at least ~50ms");
        return;
    }

    noiseProfiles_    = std::move(profiles);
    noiseProfileFile_ = file;
    audioEditor_.setNoisePrintCaptured(true);
    showStatus("Noise print captured from "
               + juce::String(range.lengthSeconds(), 2) + "s");
}

/** Subtracts the captured print from the whole clip, writing the result to a
    new file and repointing the clip at it in one undo step.

    Writing a new file rather than editing in place is what keeps this
    undoable and keeps it from leaking: undo just points the clip back at the
    original, which is still on disk and untouched. It also sidesteps the
    decode cache's path-keyed sharing entirely — a new path is a new entry. */
void MainComponent::reduceNoiseOnSelectedClip(float amountDb, float floorDb)
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return;

    if (noiseProfiles_.empty() || noiseProfileFile_ != juce::File(clip->audioFile))
    {
        showError("Capture a noise print from this clip first");
        return;
    }

    showBusy("Reducing noise...");

    // Through the shared destructive path rather than its own copy of it.
    // This predated that helper and had drifted: it wrote into the
    // Recordings folder alongside real takes instead of the Edits folder
    // every other edit uses, and it repeated the repoint-and-invalidate
    // sequence that only has to be right once.
    const bool applied = editWholeClip("Reduce noise",
        [this, amountDb, floorDb](std::vector<std::vector<float>>& channels, double)
    {
        for (int ch = 0; ch < (int) channels.size(); ++ch)
        {
            // A mono print on a stereo file (or the reverse) is possible if
            // the file changed underneath; reusing the last profile is better
            // than refusing, and clamping is how.
            const auto& profile = noiseProfiles_[(size_t) juce::jmin(ch, (int) noiseProfiles_.size() - 1)];
            channels[(size_t) ch] = engine::noisereduction::reduceNoise(channels[(size_t) ch], profile,
                                                                        amountDb, floorDb);
        }
    });

    if (applied)
        showStatus("Noise reduced");
}

juce::File MainComponent::editsDirectory() const
{
    // Separate from Recordings: these are derived files, and mixing them in
    // with takes makes it impossible to tell which is which when clearing
    // out space later.
    if (const juce::File chosen(settings_.getValue("paths.edits")); chosen.isDirectory())
        return chosen;
    auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                  .getChildFile("SoundSplice Edits");
    dir.createDirectory();
    return dir;
}

/** The editor's selection as samples from the clip's start. False when
    there's no selection, which for a destructive edit must refuse rather than
    quietly mean "the whole clip": a stray click before Cut would otherwise
    destroy the take. */
bool MainComponent::selectedClipRange(const ClipAudio& audio, int& fromOut, int& toOut,
                                      bool snapToZeroCrossings) const
{
    const auto range = audioEditor_.selection();
    if (range.isEmpty())
        return false;

    const double sampleRate = audio.sequence.sampleRate;
    const int    length     = audio.window.length();
    fromOut = juce::jlimit(0, length, (int) std::llround(range.startSeconds * sampleRate));
    toOut   = juce::jlimit(0, length, (int) std::llround(range.endSeconds * sampleRate));

    if (snapToZeroCrossings)
    {
        fromOut = zeroCrossingNear(audio, fromOut);
        toOut   = zeroCrossingNear(audio, toOut);
    }

    if (toOut < fromOut)
        std::swap(fromOut, toOut);

    return true;
}

bool MainComponent::editWholeClip(
    const juce::String& label,
    const std::function<void(std::vector<std::vector<float>>&, double sampleRate)>& transform)
{
    if (selectedAudioClip() == nullptr)
        return false;

    ClipAudio                       audio;
    std::vector<std::vector<float>> channels;
    if (openSelectedClipAudio(audio))
        channels = readClipAudio(audio, 0, previewing_ ? juce::jmin(audio.window.length(),
                                                                    (int) (kPreviewSeconds * audio.sequence.sampleRate))
                                                       : audio.window.length());

    if (channels.empty() || channels[0].empty())
    {
        showError("Could not read that clip");
        return false;
    }

    if (previewing_)
    {
        const auto original = channels;
        transform(channels, audio.sequence.sampleRate);
        return capturePreview(original, channels, audio.sequence.sampleRate);
    }

    transform(channels, audio.sequence.sampleRate);
    return replaceClipAudio(label, audio, 0, audio.window.length(), channels);
}

/** Writes a new sequence file that plays @p sequence (the audio of
    @p source) with frames [@p from, @p to) replaced by @p replacement, which
    may be any length: new blocks for the replacement, and the rest shared
    with what's already there. Returns the new file, or nothing, having said
    why, if it couldn't be written. Nothing already on disk is touched.

    Channels can differ in length only if a transform is inconsistent, which
    is a bug — but reading past one would be a crash, so each is padded or cut
    to the first channel's length. */
std::optional<juce::File> MainComponent::writeEditedSequence(const juce::File& source,
                                                             const engine::sequence::SampleSequence& sequence,
                                                             std::int64_t from, std::int64_t to,
                                                             const std::vector<std::vector<float>>& replacement)
{
    const int newFrames   = replacement.empty() ? 0 : (int) replacement[0].size();
    const int numChannels = juce::jmax(1, sequence.numChannels);

    juce::AudioBuffer<float> buffer(numChannels, newFrames);
    buffer.clear();
    for (int ch = 0; ch < numChannels && newFrames > 0; ++ch)
    {
        const auto& channel = replacement[(size_t) juce::jmin(ch, (int) replacement.size() - 1)];
        std::copy_n(channel.data(), juce::jmin(newFrames, (int) channel.size()), buffer.getWritePointer(ch));
    }

    const auto folder = audioDirectoryFor(editsDirectory());
    const auto stem   = source.getFileNameWithoutExtension();

    std::vector<engine::sequence::Span> blocks;
    if (newFrames > 0)
    {
        auto written = engine::sequencefile::writeBlocks(folder, stem, buffer, sequence.sampleRate);
        if (! written)
        {
            showError("Could not write the edited audio into " + folder.getFullPathName());
            return std::nullopt;
        }
        blocks = std::move(*written);
    }

    const auto edited      = engine::sequence::replaced(sequence, from, to, blocks);
    const auto destination = folder.getNonexistentChildFile(stem, engine::sequencefile::kExtension);
    if (! engine::sequencefile::save(destination, edited))
    {
        for (const auto& block : blocks)
            engine::sequencefile::fileFromPath(block.file).deleteFile();

        showError("Could not write " + destination.getFileName());
        return std::nullopt;
    }

    return destination;
}

/** The one path every destructive edit takes.

    Nothing already on disk is rewritten. The replacement goes into new block
    files, and a new sequence file plays the audio before the range from
    wherever it already was, then the new blocks, then the audio after it.
    Undo points the clip back at the previous sequence, whose files are all
    untouched. The audio outside the clip's window (hidden by a trim or split)
    is kept the same way, so its offset still points at the same place.

    Centralised because each step is easy to forget individually and each
    failure is quiet: a clip whose lengthBeats isn't updated plays the old
    duration, and a stale waveform-peaks cache draws the old audio over the
    new. */
bool MainComponent::replaceClipAudio(const juce::String& label, const ClipAudio& audio, int from, int to,
                                     const std::vector<std::vector<float>>& replacement)
{
    const int    length     = audio.window.length();
    const double sampleRate = audio.sequence.sampleRate;
    from = juce::jlimit(0, length, from);
    to   = juce::jlimit(from, length, to);

    const int newFrames = replacement.empty() ? 0 : (int) replacement[0].size();
    const int newLength = length - (to - from) + newFrames;
    if (newLength <= 0)
    {
        // Editing a clip down to nothing would leave a clip with no audio,
        // which plays as silence with no explanation.
        showError("That would leave the clip empty");
        return false;
    }

    const auto written = writeEditedSequence(audio.file, audio.sequence, (std::int64_t) audio.window.start + from,
                                             (std::int64_t) audio.window.start + to, replacement);
    if (! written)
        return false;

    const auto destination = *written;

    // The clip's window takes the edited audio's new duration. Its offset
    // doesn't move, because nothing before the window changed.
    const double newSeconds     = (double) newLength / sampleRate;
    const int    trackIndex     = selectedTrackIndex_;
    const int    clipIndex      = selectedClipIndex_;
    const auto   newPath        = destination.getFullPathName().toStdString();
    const double newLengthBeats = model::clockFor(history_.current())
                                      .beatsAfter(selectedAudioClip() != nullptr ? selectedAudioClip()->startBeats : 0.0, newSeconds);

    // Its words follow the audio: those after the edit move with it.
    const double editFrom = (double) (audio.window.start + from) / sampleRate;
    const double editTo   = (double) (audio.window.start + to) / sampleRate;
    const double editNew  = (double) newFrames / sampleRate;

    history_.edit(label.toStdString(), [trackIndex, clipIndex, newPath, newLengthBeats, editFrom, editTo, editNew](model::Song& s)
    {
        auto& target       = s.tracks[(size_t) trackIndex].clips[(size_t) clipIndex];
        target.audioFile   = newPath;
        target.lengthBeats = juce::jmax(0.25, newLengthBeats);
        model::textedit::remapAfterReplace(target.transcript, editFrom, editTo, editNew);
    });

    // A noise print described the old file, and the peaks cache is keyed by
    // path — without clearing it the editor keeps drawing the old audio.
    noiseProfiles_.clear();
    noiseProfileFile_  = juce::File{};
    waveformPeaksKey_  = {};

    syncEngineTracks();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    return true;
}

/** Remembers the selected clip's gain before a drag on the audio editor's
    gain slider started, so the whole drag lands as one undo step rather than
    one per mouse-move — the same pair, for the same reason, as the fader
    drags. */
void MainComponent::beginClipGainDrag()
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return;

    clipGainDrag_.begin({ selectedTrackIndex_, selectedClipIndex_ }, clip->gainDb);
}

void MainComponent::endClipGainDrag()
{
    const int  trackIndex = selectedTrackIndex_;
    const int  clipIndex  = selectedClipIndex_;
    const auto from       = clipGainDrag_.end({ trackIndex, clipIndex });
    if (! from)
        return;

    const auto* clip = selectedAudioClip();
    if (clip == nullptr)
        return;

    const float landedOn = clip->gainDb;

    commitStructDrag(history_, "Set clip gain", *from, landedOn,
                     [trackIndex, clipIndex](model::Song& s, const float& value)
    {
        s.tracks[(size_t) trackIndex].clips[(size_t) clipIndex].gainDb = value;
    });
}

namespace
{
    constexpr int kSpectrogramSizes[] { 256, 512, 1024, 2048, 4096, 8192, 16384 };
}

void MainComponent::loadSpectrogramSettings()
{
    spectrogramSettings_.fftSize = engine::SpectrogramSettings::validFftSize(settings_.getIntValue("spectrogram.fftSize", 2048));
    spectrogramSettings_.window  = (engine::SpectrogramWindow) juce::jlimit(0, 3, settings_.getIntValue("spectrogram.window", 0));

    spectrogramimage::Display display;
    display.rangeDb = (float) juce::jlimit(20.0, 150.0, settings_.getDoubleValue("spectrogram.rangeDb", display.rangeDb));
    display.gainDb  = (float) juce::jlimit(-40.0, 60.0, settings_.getDoubleValue("spectrogram.gainDb", display.gainDb));
    audioEditor_.setSpectrogramDisplay(display);
    arrangementView_.setSpectrogramStyle(audioEditor_.spectrogramScale(), display);
}

/** Audacity's spectrogram settings: the window it's measured through, and
    how its levels are coloured. */
void MainComponent::showSpectrogramSettingsDialog()
{

    juce::StringArray sizes;
    int               sizeIndex = 0;
    for (int i = 0; i < (int) std::size(kSpectrogramSizes); ++i)
    {
        sizes.add(juce::String(kSpectrogramSizes[i]) + (kSpectrogramSizes[i] == 2048 ? " (default)" : ""));
        if (kSpectrogramSizes[i] == spectrogramSettings_.fftSize)
            sizeIndex = i;
    }
    const auto display = audioEditor_.spectrogramDisplay();

    // Shown as the settings stand, which loadSpectrogramSettings keeps; saved
    // below as the values they stand for.
    dialog("Spectrogram Settings", "A longer window separates nearby pitches; a shorter one shows quick sounds sharply.")
        .choice("size", "Window size (samples):", sizes, sizeIndex)
        .unsaved()
        .choice("window", "Window type:", { "Hann (default)", "Hamming", "Blackman-Harris", "Rectangular" },
                (int) spectrogramSettings_.window)
        .unsaved()
        .text("gain", "Gain (dB):", juce::String(display.gainDb, 1))
        .unsaved()
        .text("range", "Range (dB):", juce::String(display.rangeDb, 1))
        .unsaved()
        .show("OK", [this](const FormDialog::Values& v)
        {
            settings_.setValue("spectrogram.fftSize", kSpectrogramSizes[v.choice("size")]);
            settings_.setValue("spectrogram.window", v.choice("window"));
            settings_.setValue("spectrogram.gainDb", v.text("gain").getDoubleValue());
            settings_.setValue("spectrogram.rangeDb", v.text("range").getDoubleValue());
            settings_.saveIfNeeded();

            loadSpectrogramSettings();
            refreshAudioEditorForSelected(); // measured again if the window changed
        });
}

} // namespace soundsplice
