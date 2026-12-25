#include "MainComponentInternal.h"

#include <optional>
#include <set>

#include "model/ArrangementEdits.h"
#include "model/Takes.h"
#include "SpectralRender.h"
#include "engine/Resample.h"
#include "model/TrackResample.h"

// Part of MainComponent (shared pieces in MainComponentInternal.h).
// Tracks, clips and the mixer, and keeping the engine's tracks in step with
// the document.

namespace soundsplice
{
void MainComponent::addTrack()
{
    if (trackCount() >= engine_.maxTracks())
        return;

    history_.edit("Add track", [](model::Song& s)
    {
        const auto name = "Audio " + juce::String((int) s.tracks.size() + 1);
        model::addTrack(s, model::TrackType::Audio, name.toStdString());
    });

    selectedTrackIndex_ = trackCount() - 1;
    selectedClipIndex_  = 0;
    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
    updateMixerStrips();
}

/** Bar length in beats, from the current time signature. */
double MainComponent::beatsPerBar() const
{
    return juce::jmax(1.0, uiTempoMap_.quartersPerBar());
}

/** Copies the selected clip whole. */
void MainComponent::copyClip()
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return;

    const auto& clips = song.tracks[(size_t) selectedTrackIndex_].clips;
    if (selectedClipIndex_ < 0 || selectedClipIndex_ >= (int) clips.size())
        return;

    clipClipboard_.assign(1, clips[(size_t) selectedClipIndex_]);
    showStatus("Copied clip");
}

/** Pastes onto the selected track at the playhead, snapped to a beat — the
    playhead is the one position the user can see, which makes where it lands
    predictable. */
void MainComponent::pasteClip()
{
    if (clipClipboard_.empty() || selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;
    if (! model::rangeedit::appliesTo(history_.current().tracks[(size_t) selectedTrackIndex_]))
    {
        showError("A bus has no clips - paste onto an audio track");
        return;
    }

    const double dropBeat = std::round(uiTempoMap_.ppqFromSamples(engine_.playheadSamples()));
    const int    trackIdx = selectedTrackIndex_;
    auto         pasted   = clipClipboard_.front();
    int          newIndex = -1;

    history_.edit("Paste clip", [trackIdx, dropBeat, &pasted, &newIndex](model::Song& s)
    {
        if (trackIdx < 0 || trackIdx >= (int) s.tracks.size())
            return;
        auto& track  = s.tracks[(size_t) trackIdx];

        auto clip = pasted;
        clip.id   = model::allocateId(s); // a paste is a new clip, not the same one twice
        model::warpedit::moveClip(s, clip, juce::jmax(0.0, dropBeat));
        track.clips.push_back(std::move(clip));
        newIndex = (int) track.clips.size() - 1;
    });

    if (newIndex >= 0)
        selectedClipIndex_ = newIndex;

    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
}

/** Copy + paste in one step, landing the copy immediately after the original
    — the usual way to extend a part by a bar. */
/** Whether selectedClipIndex_ currently names a real clip on the selected
    track — the same bounds check deleteSelectedClip() itself needs, pulled
    out so the bare-delete-key dispatcher (see keyPressed) can ask "is there
    a clip to act on" without duplicating it. */
bool MainComponent::hasSelectedClip() const
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return false;

    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    return selectedClipIndex_ >= 0 && selectedClipIndex_ < (int) track.clips.size();
}

/** Deletes the selected arrangement clip. No confirmation: undo is the safety
    net for editing actions, and a prompt on every delete is friction the user
    pays for on the many times they meant it. */
void MainComponent::deleteSelectedClip()
{
    // Several selected: all of them go, as one step.
    if (const auto selected = arrangementView_.selectedClipIds(); selected.size() > 1)
    {
        deleteClips(selected);
        return;
    }

    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return;

    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    if (selectedClipIndex_ < 0 || selectedClipIndex_ >= (int) track.clips.size())
        return;

    const int trackId   = track.id;
    const int clipIndex = selectedClipIndex_;

    history_.edit("Delete clip", [trackId, clipIndex](model::Song& s)
    {
        model::removeClip(s, trackId, clipIndex);
    });

    // The clip after the deleted one shuffles down into its index; selecting
    // it keeps the selection somewhere real, and clamps at the end.
    const auto& clips = history_.current().tracks[(size_t) selectedTrackIndex_].clips;
    selectedClipIndex_ = clips.empty() ? 0 : juce::jmin(clipIndex, (int) clips.size() - 1);

    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);

    // Reachable by a bare key and the most-used delete in the app, so it's
    // the one most likely to be hit by accident — same reasoning as track
    // deletion below.
    showStatus("Deleted clip - undo to bring it back");
}

/** Deletes the selected track and everything on it. Undo covers it, as with
    clips — but the last track isn't deletable, because a song with no tracks
    has no pane that can do anything and no obvious way back. */
void MainComponent::deleteSelectedTrack()
{
    deleteTrackAt(selectedTrackIndex_);
}

/** Deletes one track by index, which is not necessarily the selected one —
    the gear menu acts on the track whose gear was clicked.

    That is why the selection is fixed up through selectionAfterTrackRemoved
    rather than merely clamped: removing a track above the selected one shifts
    it down, and getting that wrong doesn't crash, it quietly leaves a
    different track selected than the one that was highlighted, so the next
    edit lands somewhere the user didn't mean. */
void MainComponent::deleteTrackAt(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
    {
        showError("No track to delete");
        return;
    }

    if (song.tracks.size() <= 1)
    {
        showError("The last track can't be deleted");
        return;
    }

    const auto& track   = song.tracks[(size_t) trackIndex];
    const int   trackId = track.id;

    // Copied before the edit: committing one move-assigns the document, which
    // leaves any reference into the old one dangling.
    const auto name = track.name.empty() ? ("track " + juce::String(trackIndex + 1))
                                         : ("\"" + juce::String(track.name) + "\"");

    history_.edit("Delete track", [trackId](model::Song& s) { model::removeTrack(s, trackId); });

    selectTrackAndRefreshAll(selectionAfterTrackRemoved(selectedTrackIndex_, trackIndex,
                                                        trackCount()));

    // Deleting is reachable by an unmodified key and by one menu click, so it
    // can be hit by accident. Saying what went and that undo will bring it
    // back is the difference between a recoverable slip and a mystery.
    showStatus("Deleted " + name + " - undo to bring it back");
}

/** Renames the selected track. Track names are the only label distinguishing
    one strip, row or tab from the next, and until now they were whatever the
    Add button happened to generate. */
void MainComponent::renameSelectedTrack()
{
    renameTrackAt(selectedTrackIndex_);
}

/** Copies a track and everything on it, putting the copy directly after it.

    The point of duplicating a track here is a second copy of a part to loop
    against the first, so the copy has to be complete — clips, effect chain
    and all — and it has to be genuinely separate,
    which is what model::duplicateTrack's reissuing of every id gives. */
void MainComponent::duplicateTrackAt(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
    {
        showError("No track to duplicate");
        return;
    }

    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    const auto sourceName = juce::String(song.tracks[(size_t) trackIndex].name);

    int copyIndex = trackIndex + 1;
    history_.edit("Duplicate track", [trackIndex, &copyIndex](model::Song& s)
    {
        // A folder's copy goes after the tracks in it, keeping them in it.
        copyIndex = model::folderedit::duplicate(s, trackIndex);
    });

    selectTrackAndRefreshAll(copyIndex); // the copy, so it can be worked on straight away
    showStatus("Duplicated " + (sourceName.isEmpty() ? juce::String("track") : "\"" + sourceName + "\""));
}

/** Makes the selected audio track a left track and a right track, without
    writing any audio: each only changes which channel its clips play. */
void MainComponent::splitSelectedTrackToMono()
{
    const int   index  = selectedTrackIndex_;
    const auto& tracks = history_.current().tracks;
    if (index < 0 || index >= (int) tracks.size() || tracks[(size_t) index].type != model::TrackType::Audio)
    {
        showError("Select an audio track first");
        return;
    }

    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    history_.edit("Split stereo to mono", [index](model::Song& s)
    {
        model::channelops::splitStereoToMono(s, index);
    });

    selectTrackAndRefreshAll(index);
    showStatus("Split into a left track and a right track");
}

void MainComponent::swapSelectedTrackChannels()
{
    const int   index  = selectedTrackIndex_;
    const auto& tracks = history_.current().tracks;
    if (index < 0 || index >= (int) tracks.size() || tracks[(size_t) index].type != model::TrackType::Audio)
    {
        showError("Select an audio track first");
        return;
    }

    history_.edit("Swap channels", [index](model::Song& s)
    {
        model::channelops::swapChannels(s, index);
    });

    syncEngineTracks();
    arrangementView_.setSong(history_.current());
    showStatus("Swapped left and right");
}

/** Make Stereo Track, as in Audacity: the selected audio track becomes the
    left channel and the track below it the right, as one track in their place.

    Two halves of a split go back together as the track they came from, with
    nothing rendered. Any other pair has no single file to play from, so each
    track is rendered as a stem is (its clips, effects and gain, before the
    master bus), folded back to mono through its pan, and the two written as
    one stereo file. That bakes in their effects, so the new track starts with
    none, at unity and centred. Pan is folded at its fixed value; a pan curve
    isn't followed. */
void MainComponent::makeStereoTrack()
{
    const int   index  = selectedTrackIndex_;
    const auto& song   = history_.current();
    const auto& tracks = song.tracks;
    if (index < 0 || index + 1 >= (int) tracks.size() || tracks[(size_t) index].type != model::TrackType::Audio
        || tracks[(size_t) index + 1].type != model::TrackType::Audio)
    {
        showError("Select an audio track with an audio track below it");
        return;
    }

    if (model::channelops::areSplitHalves(song, index))
    {
        history_.edit("Make stereo track", [index](model::Song& s)
        {
            model::channelops::joinSplitHalves(s, index);
        });

        selectTrackAndRefreshAll(index);
        showStatus("Joined the left and right tracks back into one");
        return;
    }

    if (renderJob_ != nullptr)
    {
        showError("A render is already running");
        return;
    }

    if (index + 1 >= engine_.maxTracks() || ! engine_.trackContributesToMix(index)
        || ! engine_.trackContributesToMix(index + 1))
    {
        showError("Both tracks need to be heard - unmute them, or clear the solo");
        return;
    }

    const double rate = engine_.sampleRate();
    if (rate <= 0.0)
    {
        showError("Rendering needs an audio device - choose one in Audio Settings");
        return;
    }

    double startBeats = 0.0;
    double endBeats   = 0.0;
    bool   any        = false;
    for (int i = index; i <= index + 1; ++i)
        for (const auto& clip : tracks[(size_t) i].clips)
        {
            const double end = clip.startBeats + clip.lengthBeats;
            startBeats       = any ? juce::jmin(startBeats, clip.startBeats) : clip.startBeats;
            endBeats         = any ? juce::jmax(endBeats, end) : end;
            any              = true;
        }

    if (! any || endBeats <= startBeats)
    {
        showError("Nothing on those tracks to join");
        return;
    }

    const auto&  left    = tracks[(size_t) index];
    const auto&  right   = tracks[(size_t) index + 1];
    const float  pans[2] = { left.pan, right.pan };
    const auto   name    = left.name.empty() ? std::string("Stereo")
                                             : model::channelops::detail::withoutSideSuffix(left.name);
    const int    leftId  = left.id;
    const int    rightId = right.id;
    const double length  = endBeats - startBeats;
    const auto   file    = audioDirectoryFor(recordingsDirectory()).getNonexistentChildFile("Stereo", ".wav");
    auto         written = std::make_shared<bool>(false);

    // The engine belongs to the render thread for the duration, as for an export.
    offlineRenderInProgress_ = true;

    auto work = [this, index, startBeats, length, rate, file, written, pans](app::OfflineRenderJob& job)
    {
        juce::AudioBuffer<float> stereo;

        for (int side = 0; side < 2; ++side)
        {
            engine::AudioEngine::OfflineRenderOptions options;
            options.startBeats     = startBeats;
            options.lengthBeats    = length;
            options.soloTrack      = index + side;
            options.applyMasterBus = false;
            options.onProgress     = [&job, side](double fraction)
            {
                job.report(app::overallProgress(side, 2, fraction),
                           side == 0 ? "Rendering the left track" : "Rendering the right track");
                return ! job.shouldAbort();
            };

            const auto buffer = engine_.renderOffline(options);
            if (buffer.getNumSamples() == 0 || job.shouldAbort())
                return; // cancelled

            if (stereo.getNumSamples() == 0)
            {
                stereo.setSize(2, buffer.getNumSamples());
                stereo.clear();
            }

            const float leftGain  = engine::MixerTrack::panGainFor(0, pans[side]);
            const float rightGain = engine::MixerTrack::panGainFor(1, pans[side]);
            const int   samples   = juce::jmin(stereo.getNumSamples(), buffer.getNumSamples());
            const auto* inLeft    = buffer.getReadPointer(0);
            const auto* inRight   = buffer.getReadPointer(juce::jmin(1, buffer.getNumChannels() - 1));
            auto*       out       = stereo.getWritePointer(side);

            for (int n = 0; n < samples; ++n)
                out[n] = model::channelops::foldToMono(inLeft[n], inRight[n], leftGain, rightGain);
        }

        *written = stereo.getNumSamples() > 0 && engine::OfflineRenderer::writeWav(file, stereo, rate);
    };

    auto onFinished = [self = juce::Component::SafePointer<MainComponent>(this), written, file, startBeats, length,
                       leftId, rightId, name](bool cancelled)
    {
        if (self == nullptr)
            return;

        self->offlineRenderInProgress_ = false;
        self->renderJob_.reset();
        self->followSystemOutputIfEnabled();

        if (cancelled || ! *written)
        {
            file.deleteFile();
            if (cancelled)
                self->showStatus("Make stereo track cancelled");
            else
                self->showError("Could not write " + file.getFileName());
            return;
        }

        const auto path     = file.getFullPathName().toStdString();
        int        newIndex = -1;

        // By id: the render ran behind a modal progress window, but ids are
        // what edits address tracks by everywhere else too.
        self->history_.edit("Make stereo track", [&](model::Song& s)
        {
            int at = -1;
            for (int i = 0; i < (int) s.tracks.size(); ++i)
                if (s.tracks[(size_t) i].id == leftId)
                    at = i;
            if (at < 0)
                return;

            model::Track track;
            track.id   = model::allocateId(s);
            track.name = name;
            track.type = model::TrackType::Audio;

            model::Clip clip;
            clip.id          = model::allocateId(s);
            clip.startBeats  = startBeats;
            clip.lengthBeats = length;
            clip.audioFile   = path;
            track.clips.push_back(clip);

            s.tracks[(size_t) at] = std::move(track);
            s.tracks.erase(std::remove_if(s.tracks.begin(), s.tracks.end(),
                                          [rightId](const model::Track& t) { return t.id == rightId; }),
                           s.tracks.end());
            newIndex = (int) std::min((size_t) at, s.tracks.size() - 1);
        });

        if (newIndex < 0)
        {
            file.deleteFile();
            self->showError("The tracks were removed while rendering");
            return;
        }

        self->selectTrackAndRefreshAll(newIndex);
        self->showStatus("Made a stereo track");
    };

    renderJob_ = app::OfflineRenderJob::launch("Make Stereo Track", std::move(work), std::move(onFinished));
}

void MainComponent::showResampleTrackDialog()
{
    const auto& tracks = history_.current().tracks;
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) tracks.size()
        || tracks[(size_t) selectedTrackIndex_].type != model::TrackType::Audio)
    {
        showError("Select an audio track first");
        return;
    }

    static const int kRates[] = { 8000, 11025, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000 };


    juce::StringArray names;
    int               selected = 6; // 48 kHz, unless the device runs at one of the others
    for (int i = 0; i < (int) std::size(kRates); ++i)
    {
        names.add(juce::String(kRates[i]) + " Hz");
        if (std::abs(engine_.sampleRate() - kRates[i]) < 0.5)
            selected = i;
    }

    dialog("Resample Track",
           "Converts the track's audio to a new sample rate. Clips keep their timing, fades and volume curves.")
        .choice("rate", "New sample rate:", names, selected)
        .unsaved()
        .show("Resample", [this](const FormDialog::Values& v) { resampleSelectedTrack((double) kRates[v.choice("rate")]); });
}

/** Resample, as in Audacity: the track's audio converted to another rate.

    Clips here play files of any rate (the engine converts as it plays), so
    this writes a converted copy of each file the track plays that isn't
    already at the rate, and points the clips at the copies. Clip positions,
    offsets, fades and volume curves are all in seconds, so nothing else about
    a clip changes, and undo points them back at the files they played before,
    which are untouched. Files are read and written a chunk at a time, so a
    long recording never has to fit in memory. The engine isn't involved, so
    it keeps its device. */
void MainComponent::resampleSelectedTrack(double sampleRate)
{
    const int   index  = selectedTrackIndex_;
    const auto& tracks = history_.current().tracks;
    if (index < 0 || index >= (int) tracks.size() || tracks[(size_t) index].type != model::TrackType::Audio)
    {
        showError("Select an audio track first");
        return;
    }

    if (renderJob_ != nullptr)
    {
        showError("A render is already running");
        return;
    }

    const auto sources = model::trackresample::audioFilesOf(tracks[(size_t) index]);
    if (sources.empty())
    {
        showError("That track has no audio to resample");
        return;
    }

    struct Outcome
    {
        std::map<std::string, std::string> replacements;
        juce::Array<juce::File>            written;
        juce::String                       error;
    };

    const int  trackId = tracks[(size_t) index].id;
    const auto folder  = audioDirectoryFor(editsDirectory());
    auto       outcome = std::make_shared<Outcome>();

    auto work = [sources, sampleRate, folder, outcome](app::OfflineRenderJob& job)
    {
        juce::AudioFormatManager formats;
        engine::sequencefile::registerFormats(formats);

        constexpr int kChunk = 1 << 16;

        for (size_t f = 0; f < sources.size(); ++f)
        {
            const auto source = engine::sequencefile::fileFromPath(sources[f]);
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(source));
            if (reader == nullptr || reader->sampleRate <= 0.0)
            {
                outcome->error = "Could not read " + source.getFileName();
                return;
            }

            if (std::abs(reader->sampleRate - sampleRate) < 0.5)
                continue; // already there

            const engine::Resampler resampler(reader->sampleRate, sampleRate);
            const auto              inputLength = (std::int64_t) reader->lengthInSamples;
            const auto              outLength   = resampler.outputLength(inputLength);
            const int               channels    = juce::jmax(1, (int) reader->numChannels);

            if (folder.createDirectory().failed())
            {
                outcome->error = "Could not write into " + folder.getFullPathName();
                return;
            }

            const auto destination = folder.getNonexistentChildFile(
                source.getFileNameWithoutExtension() + "-" + juce::String((int) std::lround(sampleRate)), ".wav");

            auto fileStream = std::make_unique<juce::FileOutputStream>(destination);
            if (fileStream->failedToOpen())
            {
                outcome->error = "Could not write " + destination.getFileName();
                return;
            }
            std::unique_ptr<juce::OutputStream> stream = std::move(fileStream);

            const auto options = juce::AudioFormatWriterOptions{}
                                     .withSampleRate(sampleRate)
                                     .withNumChannels(channels)
                                     .withBitsPerSample(32)
                                     .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);

            juce::WavAudioFormat wav;
            auto                 writer = wav.createWriterFor(stream, options);
            outcome->written.add(destination);
            if (writer == nullptr)
            {
                outcome->error = "Could not write " + destination.getFileName();
                return;
            }

            juce::AudioBuffer<float> input;
            juce::AudioBuffer<float> output(channels, kChunk);
            const auto               status = "Resampling " + source.getFileName();

            for (std::int64_t out = 0; out < outLength; out += kChunk)
            {
                if (job.shouldAbort())
                    return;

                const int    count = (int) juce::jmin<std::int64_t>(kChunk, outLength - out);
                std::int64_t first = 0, end = 0;
                resampler.inputRangeFor(out, count, first, end);

                // The reader gives silence for frames outside the file.
                input.setSize(channels, (int) (end - first), false, false, true);
                input.clear();
                reader->read(input.getArrayOfWritePointers(), channels, first, input.getNumSamples());

                for (int ch = 0; ch < channels; ++ch)
                    resampler.process(input.getReadPointer(ch), first, input.getNumSamples(), inputLength, out, count,
                                      output.getWritePointer(ch));

                if (! writer->writeFromAudioSampleBuffer(output, 0, count))
                {
                    outcome->error = "Could not write " + destination.getFileName();
                    return;
                }

                job.report(app::overallProgress((int) f, (int) sources.size(), (double) (out + count) / (double) outLength),
                           status);
            }

            writer.reset(); // finishes the header before anything plays the file
            outcome->replacements[sources[f]] = engine::sequencefile::pathOf(destination);
        }
    };

    auto onFinished = [self = juce::Component::SafePointer<MainComponent>(this), outcome, trackId,
                       sampleRate](bool cancelled)
    {
        const auto discard = [outcome]
        {
            for (const auto& file : outcome->written)
                file.deleteFile();
        };

        if (self == nullptr)
            return;

        self->renderJob_.reset();

        if (cancelled || outcome->error.isNotEmpty())
        {
            discard();
            if (cancelled)
                self->showStatus("Resample cancelled");
            else
                self->showError(outcome->error);
            return;
        }

        const auto rateText = juce::String((int) std::lround(sampleRate)) + " Hz";
        if (outcome->replacements.empty())
        {
            self->showStatus("That track's audio is already at " + rateText);
            return;
        }

        int trackIndex = -1;
        self->history_.edit("Resample track", [&](model::Song& s)
        {
            for (int i = 0; i < (int) s.tracks.size(); ++i)
                if (s.tracks[(size_t) i].id == trackId)
                {
                    model::trackresample::replaceAudioFiles(s.tracks[(size_t) i], outcome->replacements);
                    trackIndex = i;
                }
        });

        if (trackIndex < 0)
        {
            discard();
            self->showError("The track was removed while resampling");
            return;
        }

        // The noise print and the editor's peaks describe the old files.
        self->noiseProfiles_.clear();
        self->noiseProfileFile_ = juce::File{};
        self->waveformPeaksKey_ = {};

        // Every clip is where it was, so the selection stays.
        self->syncEngineTracks();
        self->refreshAudioEditorForSelected();
        self->arrangementView_.setSong(self->history_.current());
        self->showStatus("Resampled the track to " + rateText);
    };

    renderJob_ = app::OfflineRenderJob::launch("Resample Track", std::move(work), std::move(onFinished));
}

/** Copies the selected track for later pasting. Deliberately its own
    clipboard rather than sharing the clip one: pasting a track when a clip
    was copied, or the reverse, is the kind of guess that loses work. */
void MainComponent::copyTrack()
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
    {
        showError("No track selected");
        return;
    }

    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    trackClipboard_   = track;

    showStatus("Copied " + (track.name.empty() ? juce::String("track")
                                               : "\"" + juce::String(track.name) + "\""));
}

void MainComponent::pasteTrack()
{
    if (! trackClipboard_.has_value())
    {
        showError("No track copied");
        return;
    }

    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    const auto copied = *trackClipboard_;

    // appendTrackCopy reissues every id, so pasting the same buffer twice
    // gives two genuinely separate tracks rather than two the app can't tell
    // apart.
    history_.edit("Paste track", [&copied](model::Song& s) { model::appendTrackCopy(s, copied); });

    selectTrackAndRefreshAll(trackCount() - 1);
    showStatus("Pasted " + (copied.name.empty() ? juce::String("track")
                                                : "\"" + juce::String(copied.name) + "\""));
}

/** The per-track settings menu, opened from the gear in the tracks pane. */
void MainComponent::showTrackSettingsMenu(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto& track = song.tracks[(size_t) trackIndex];

    juce::PopupMenu colours;
    for (int i = 0; i < kNumTrackColours; ++i)
    {
        const auto& option = kTrackColours[i];
        const bool  chosen = (track.colour == option.argb);

        // Ticked rather than swatched: PopupMenu has no colour-chip item, and
        // a tick at least says which one is in force.
        colours.addItem(kFirstColourMenuId + i, option.name, true, chosen);
    }

    // Edit groups: see model/TrackGroups.h. Each says who's in it already.
    juce::PopupMenu groups;
    groups.addItem(kFirstEditGroupMenuId, "None", true, track.editGroup == 0);
    for (int g = 1; g <= model::kEditGroupCount; ++g)
    {
        juce::StringArray members;
        for (const auto& other : song.tracks)
            if (other.editGroup == g && other.id != track.id)
                members.add(other.name.empty() ? juce::String("unnamed") : juce::String(other.name));
        groups.addItem(kFirstEditGroupMenuId + g,
                       "Group " + juce::String(g) + (members.isEmpty() ? juce::String() : " (with " + members.joinIntoString(", ") + ")"),
                       true, track.editGroup == g);
    }

    // Which speakers of a surround mix its mono and stereo audio is on.
    // Greyed in a stereo mix, where it's always the front pair.
    juce::PopupMenu speakers;
    const bool      surround = isSurroundMix(song);
    const auto      mix      = mixLayoutOf(song);
    for (int s = 0; s < engine::kNumTrackSpeakers; ++s)
    {
        const auto choice = (engine::TrackSpeakers) s;
        speakers.addItem(kFirstSpeakersMenuId + s, engine::displayNameFor(choice),
                         surround && engine::mixHasSpeakers(mix, choice), track.speakers == s);
    }

    // How many channels the track has of its own (model::Track::channels):
    // an audio track's, and not while it's panned around, which is the
    // mix's. Each says its speakers.
    juce::PopupMenu channels;
    const bool      ownChannels = track.type == model::TrackType::Audio
                               && ! (surround && track.speakers == (int) engine::TrackSpeakers::Panned);
    channels.addItem(kFirstChannelsMenuId, "As the Mix (" + mixFormatName(mix) + ")", ownChannels, track.channels == 0);
    for (const int count : { 1, 2, 4, 5, 6, 7, 8 })
        channels.addItem(kFirstChannelsMenuId + count, trackChannelsName(count), ownChannels, track.channels == count);

    juce::PopupMenu menu;
    menu.addSectionHeader(track.name.empty() ? ("Track " + juce::String(trackIndex + 1))
                                             : juce::String(track.name));
    menu.addSubMenu("Colour", colours);
    menu.addSubMenu("Edit Group", groups);
    menu.addSubMenu("Channels", channels, track.type == model::TrackType::Audio);
    menu.addSubMenu(surround ? "Speakers" : "Speakers (in a surround mix)", speakers);
    menu.addItem(kSurroundPannerMenuId, "Surround Panner...", surround);
    if (model::folderedit::parentIndexOf(song, trackIndex) >= 0)
        menu.addItem(kOutdentTrackMenuId, "Take Out of Folder");
    else
    {
        auto trial = song;
        menu.addItem(kIndentTrackMenuId, "Put in Folder Above", model::folderedit::indent(trial, trackIndex));
    }
    menu.addItem(1, "Rename...");
    menu.addSeparator();

    // Greyed rather than absent when it's the last track: an item that isn't
    // there reads as a missing feature, where a disabled one says the rule.
    menu.addItem(2, "Delete Track", song.tracks.size() > 1);

    juce::Component::SafePointer<MainComponent> self(this);
    menu.showMenuAsync(juce::PopupMenu::Options(), [self, trackIndex](int result)
    {
        if (self == nullptr || result == 0)
            return;

        if (result == 1)
        {
            self->renameTrackAt(trackIndex);
            return;
        }

        if (result == 2)
        {
            self->deleteTrackAt(trackIndex);
            return;
        }

        if (result == kIndentTrackMenuId)
        {
            self->indentTrack(trackIndex);
            return;
        }

        if (result == kOutdentTrackMenuId)
        {
            self->outdentTrack(trackIndex);
            return;
        }

        if (result == kSurroundPannerMenuId)
        {
            self->showSurroundPanner(trackIndex);
            return;
        }

        if (const int group = result - kFirstEditGroupMenuId; group >= 0 && group <= model::kEditGroupCount)
        {
            self->setTrackEditGroup(trackIndex, group);
            return;
        }

        if (const int choice = result - kFirstSpeakersMenuId; choice >= 0 && choice < engine::kNumTrackSpeakers)
        {
            self->setTrackSpeakers(trackIndex, choice);
            return;
        }

        if (const int count = result - kFirstChannelsMenuId; count >= 0 && count <= 8)
        {
            self->setTrackChannels(trackIndex, count);
            return;
        }

        if (const int index = result - kFirstColourMenuId; index >= 0 && index < kNumTrackColours)
            self->setTrackColour(trackIndex, kTrackColours[index].argb);
    });
}

/** The tracks mute and solo on @p trackIndex act on: its edit group and,
    for a folder, the tracks in each. */
std::vector<int> MainComponent::linkedTracks(int trackIndex) const
{
    const auto&      song = history_.current();
    std::vector<int> linked;
    for (const int member : model::groupedit::memberIndices(song, trackIndex))
        for (const int track : model::folderedit::withChildren(song, member))
            if (std::find(linked.begin(), linked.end(), track) == linked.end())
                linked.push_back(track);
    return linked;
}

/** Collapses a folder track, hiding the tracks in it, or opens it again. */
void MainComponent::toggleFolder(int trackIndex)
{
    const auto& song = history_.current();
    if (! model::folderedit::isFolder(song, trackIndex))
        return;

    const int  trackId   = song.tracks[(size_t) trackIndex].id;
    const bool collapsed = ! song.tracks[(size_t) trackIndex].folderCollapsed;
    history_.edit(collapsed ? "Collapse folder" : "Expand folder", [trackId, collapsed](model::Song& s)
    {
        if (auto* track = model::findTrack(s, trackId))
            track->folderCollapsed = collapsed;
    });
    arrangementView_.setSong(history_.current());
}

/** Puts a track in the folder above it (see model::folderedit::indent). */
void MainComponent::indentTrack(int trackIndex)
{
    auto trial = history_.current();
    if (! model::folderedit::indent(trial, trackIndex))
        return;

    history_.edit("Put track in folder", [trackIndex](model::Song& s) { model::folderedit::indent(s, trackIndex); });
    arrangementView_.setSong(history_.current());
    showStatus("In the folder above - click its triangle to collapse it");
}

/** Takes a track out of its folder, moving it past the folder's last track. */
void MainComponent::outdentTrack(int trackIndex)
{
    auto      trial = history_.current();
    const int moved = model::folderedit::outdent(trial, trackIndex);
    if (moved < 0)
        return;

    history_.edit("Take track out of folder", [trackIndex](model::Song& s) { model::folderedit::outdent(s, trackIndex); });

    // The track list's order changed: the selection follows its track, and
    // everything indexed by it is refreshed.
    int selected = selectedTrackIndex_;
    if (selected == trackIndex)
        selected = moved;
    else if (selected > trackIndex && selected <= moved)
        --selected;
    selectTrackAndRefreshAll(selected);
}

/** Track @p trackIndex's routing to the engine, by indices: where its
    output goes and its sends, each to a bus that's still there. */
void MainComponent::pushTrackRouting(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto&                            track = song.tracks[(size_t) trackIndex];
    std::vector<engine::AudioEngine::SendSpec> sends;
    for (const auto& send : track.sends)
        for (int b = 0; b < (int) song.tracks.size(); ++b)
            if (song.tracks[(size_t) b].id == send.busId && model::routing::isBus(song.tracks[(size_t) b]))
                sends.push_back({ b, send.levelDb, send.preFader });

    engine_.setTrackRouting(trackIndex, model::routing::isBus(track), model::routing::outputIndex(song, trackIndex), sends);

    // Sidechains: each keyed slot and the track it listens to, while that
    // track is still there.
    std::vector<std::pair<int, int>> keys;
    for (int s = 0; s < (int) track.effectChain.size(); ++s)
    {
        const auto& slot = track.effectChain[(size_t) s];
        if (! model::canBeKeyed(slot.kind) || slot.sidechainTrackId == 0)
            continue;
        for (int t = 0; t < (int) song.tracks.size(); ++t)
            if (t != trackIndex && song.tracks[(size_t) t].id == slot.sidechainTrackId)
                keys.push_back({ s, t });
    }
    engine_.setTrackSidechains(trackIndex, keys);
}

/** Which track the selected track's compressor or gate in slot
    @p slotIndex listens to: its own input, or any track it doesn't feed
    (a track it feeds would be listening to itself, a moment late). */
void MainComponent::chooseSidechain(int slotIndex)
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return;

    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    if (slotIndex < 0 || slotIndex >= (int) track.effectChain.size())
        return;

    const int        current = track.effectChain[(size_t) slotIndex].sidechainTrackId;
    std::vector<int> sources;
    juce::PopupMenu  menu;
    menu.addSectionHeader("Listen to");
    menu.addItem(1, "Own Input", true, current == 0);
    for (const auto& other : song.tracks)
        if (other.id != track.id && ! model::routing::feeds(song, track.id, other.id))
        {
            sources.push_back(other.id);
            menu.addItem(100 + (int) sources.size() - 1, juce::String(other.name), true, other.id == current);
        }

    menu.showMenuAsync(juce::PopupMenu::Options(),
        [self = juce::Component::SafePointer<MainComponent>(this), trackId = track.id, slotIndex, sources](int result)
        {
            if (self == nullptr || result == 0)
                return;
            const int source = result == 1 ? 0 : sources[(size_t) (result - 100)];
            self->history_.edit(source == 0 ? "Remove sidechain" : "Set sidechain", [trackId, slotIndex, source](model::Song& s)
            {
                if (auto* t = model::findTrack(s, trackId); t != nullptr && slotIndex < (int) t->effectChain.size())
                    t->effectChain[(size_t) slotIndex].sidechainTrackId = source;
            });
            self->syncEngineTracks();
            self->refreshEffectChainForSelected();
        });
}

/** Adds a bus track (model/Routing.h) after the last track. */
void MainComponent::addBusTrack()
{
    if (trackCount() >= engine_.maxTracks())
    {
        showError("Track limit reached");
        return;
    }

    history_.edit("Add bus", [](model::Song& s)
    {
        int buses = 0;
        for (const auto& track : s.tracks)
            buses += model::routing::isBus(track) ? 1 : 0;
        model::addTrack(s, model::TrackType::Bus, "Bus " + std::to_string(buses + 1));
    });

    selectTrackAndRefreshAll(trackCount() - 1);
    showStatus("Added a bus - on a track's mixer strip, Out sends its output here and Sends adds a send");
}

/** Where a track's output goes: the master, or a bus that doesn't feed it. */
void MainComponent::chooseTrackOutput(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto& track = song.tracks[(size_t) trackIndex];
    const auto  buses = model::routing::busesFor(song, track.id);

    juce::PopupMenu menu;
    menu.addSectionHeader("Output");
    menu.addItem(1, "Master", true, model::routing::outputIndex(song, trackIndex) < 0);
    for (int b = 0; b < (int) buses.size(); ++b)
        menu.addItem(100 + b, juce::String(model::findTrack(song, buses[(size_t) b])->name), true,
                     track.outputBusId == buses[(size_t) b]);
    if (buses.empty())
        menu.addItem(2, "(add a bus to route to one)", false, false);

    menu.showMenuAsync(juce::PopupMenu::Options(),
        [self = juce::Component::SafePointer<MainComponent>(this), trackId = track.id, buses](int result)
        {
            if (self == nullptr || result == 0 || result == 2)
                return;
            const int busId = result == 1 ? 0 : buses[(size_t) (result - 100)];
            self->history_.edit("Route track", [trackId, busId](model::Song& s) { model::routing::setOutput(s, trackId, busId); });
            self->syncEngineTracks();
            self->updateMixerStrips();
        });
}

/** A track's sends: add one to a bus, or for each one, pre or post fader,
    or remove it. */
void MainComponent::showSendsMenu(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto& track = song.tracks[(size_t) trackIndex];
    std::vector<int> addable;
    for (const int busId : model::routing::busesFor(song, track.id))
        if (std::none_of(track.sends.begin(), track.sends.end(), [busId](const model::TrackSend& s) { return s.busId == busId; }))
            addable.push_back(busId);

    juce::PopupMenu add;
    for (int b = 0; b < (int) addable.size(); ++b)
        add.addItem(100 + b, juce::String(model::findTrack(song, addable[(size_t) b])->name));

    juce::PopupMenu menu;
    menu.addSubMenu("Add Send To", add, ! addable.empty());
    for (int k = 0; k < (int) track.sends.size(); ++k)
    {
        const auto* bus = model::routing::busById(song, track.sends[(size_t) k].busId);
        if (bus == nullptr)
            continue;
        juce::PopupMenu one;
        one.addItem(1000 + k * 10, "Pre-Fader", true, track.sends[(size_t) k].preFader);
        one.addItem(1000 + k * 10 + 1, "Remove");
        menu.addSubMenu("Send to " + juce::String(bus->name), one);
    }

    menu.showMenuAsync(juce::PopupMenu::Options(),
        [self = juce::Component::SafePointer<MainComponent>(this), trackId = track.id, addable](int result)
        {
            if (self == nullptr || result == 0)
                return;

            if (result >= 100 && result < 1000)
            {
                const int busId = addable[(size_t) (result - 100)];
                self->history_.edit("Add send", [trackId, busId](model::Song& s) { model::routing::addSend(s, trackId, busId); });
            }
            else
            {
                const int k = (result - 1000) / 10, action = (result - 1000) % 10;
                self->history_.edit(action == 0 ? "Change send" : "Remove send", [trackId, k, action](model::Song& s)
                {
                    auto* track = model::findTrack(s, trackId);
                    if (track == nullptr || k < 0 || k >= (int) track->sends.size())
                        return;
                    if (action == 0)
                        track->sends[(size_t) k].preFader = ! track->sends[(size_t) k].preFader;
                    else
                        track->sends.erase(track->sends.begin() + k);
                });
            }
            self->syncEngineTracks();
            self->updateMixerStrips();
        });
}

/** A send's level, live from its slider; a drag commits as one step. */
void MainComponent::setSendLevel(int trackIndex, int send, float levelDb)
{
    auto& song = history_.mutableCurrent();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;
    auto& sends = song.tracks[(size_t) trackIndex].sends;
    if (send < 0 || send >= (int) sends.size())
        return;

    sends[(size_t) send].levelDb = levelDb;
    pushTrackRouting(trackIndex);
}

void MainComponent::beginSendDrag(int trackIndex, int send)
{
    const auto& tracks = history_.current().tracks;
    if (trackIndex < 0 || trackIndex >= (int) tracks.size() || send < 0 || send >= (int) tracks[(size_t) trackIndex].sends.size())
        return;

    sendDrag_.begin({ trackIndex, send }, tracks[(size_t) trackIndex].sends[(size_t) send].levelDb);
}

void MainComponent::endSendDrag(int trackIndex, int send)
{
    const auto from = sendDrag_.end({ trackIndex, send });
    if (! from)
        return;

    const auto& tracks = history_.current().tracks;
    if (trackIndex >= (int) tracks.size() || send >= (int) tracks[(size_t) trackIndex].sends.size())
        return;

    const float landedOn = tracks[(size_t) trackIndex].sends[(size_t) send].levelDb;
    commitDrag(history_, std::string("Set send level"), *from, landedOn,
               [trackIndex, send](model::Song& s, float v)
               {
                   if (trackIndex < (int) s.tracks.size() && send < (int) s.tracks[(size_t) trackIndex].sends.size())
                       s.tracks[(size_t) trackIndex].sends[(size_t) send].levelDb = v;
               });
}

/** Warps clip @p clipId to the song's tempo, or stops warping it. */
void MainComponent::toggleClipWarp(int trackIndex, int clipId)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;
    const int  trackId = song.tracks[(size_t) trackIndex].id;
    const auto* clip   = model::warpedit::findClip(song, trackId, clipId);
    if (clip == nullptr)
        return;
    const bool warp = ! clip->warp;

    if (warp)
        showBusy("Stretching the clip to the song's tempo...");
    history_.edit(warp ? "Warp clip" : "Unwarp clip",
                  [trackId, clipId, warp](model::Song& s) { model::warpedit::setWarp(s, trackId, clipId, warp); });
    refreshAfterArrangementEdit();
    showStatus(warp ? "Warped - it follows the song's tempo now, tempo changes included"
                    : "Unwarped - it plays at its own tempo again");
}

/** Detects clip @p clipId's tempo from its file and keeps it on the clip. */
void MainComponent::detectClipTempo(int trackIndex, int clipId)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;
    const int   trackId = song.tracks[(size_t) trackIndex].id;
    const auto* clip    = model::warpedit::findClip(song, trackId, clipId);
    if (clip == nullptr)
        return;

    showBusy("Detecting the clip's tempo...");
    const auto estimate = engine_.detectFileTempo(juce::File(clip->audioFile));
    if (! estimate.isUsable())
    {
        showError("No steady tempo found in this clip - use Set Clip Tempo to give it one");
        return;
    }

    const double bpm = estimate.bpm;
    history_.edit("Detect clip tempo", [trackId, clipId, bpm](model::Song& s) { model::warpedit::setSourceTempo(s, trackId, clipId, bpm); });
    refreshAfterArrangementEdit();
    showStatus("Clip tempo: " + juce::String(bpm, 1) + " BPM"
               + (estimate.confidence < 0.5 ? juce::String(" (not sure - check it by ear)") : juce::String()));
}

/** Asks for clip @p clipId's tempo. */
void MainComponent::askClipTempo(int trackIndex, int clipId)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;
    const int   trackId = song.tracks[(size_t) trackIndex].id;
    const auto* clip    = model::warpedit::findClip(song, trackId, clipId);
    if (clip == nullptr)
        return;


    dialog("Set Clip Tempo", "The tempo this clip was played at")
        .text("bpm", "Tempo (BPM):", clip->sourceBpm > 0.0 ? juce::String(clip->sourceBpm, 2) : juce::String())
        .unsaved()
        .show("OK", [this, trackId, clipId](const FormDialog::Values& v)
        {
            const double bpm = v.text("bpm").getDoubleValue();
            if (bpm < 10.0 || bpm > 999.0)
            {
                showError("A tempo between 10 and 999 BPM, please");
                return;
            }
            history_.edit("Set clip tempo", [trackId, clipId, bpm](model::Song& s) { model::warpedit::setSourceTempo(s, trackId, clipId, bpm); });
            refreshAfterArrangementEdit();
        });
}

/** Sets the song's tempo at the clip to the clip's own, so it plays in time
    without warping. */
void MainComponent::songTempoFromClip(int trackIndex, int clipId)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;
    const auto* clip = model::warpedit::findClip(song, song.tracks[(size_t) trackIndex].id, clipId);
    if (clip == nullptr || clip->sourceBpm <= 0.0)
        return;

    const double bpm = clip->sourceBpm;
    const double at  = model::tempoedit::changeInForceAt(song, clip->startBeats);
    history_.edit("Tempo from clip", [at, bpm](model::Song& s) { model::tempoedit::setTempo(s, at, bpm); });
    afterTempoEdit();
    showStatus("Song tempo set to " + juce::String(bpm, 1) + " BPM from the clip");
}

/** Puts a track in edit group @p group, or none (0). */
void MainComponent::setTrackEditGroup(int trackIndex, int group)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size() || song.tracks[(size_t) trackIndex].editGroup == group)
        return;

    const int trackId = song.tracks[(size_t) trackIndex].id;
    history_.edit(group > 0 ? "Set edit group" : "Remove from edit group", [trackId, group](model::Song& s)
    {
        if (auto* track = model::findTrack(s, trackId))
            track->editGroup = group;
    });

    arrangementView_.setSong(history_.current());
    showStatus(group > 0 ? "In edit group " + juce::String(group)
                               + " - selections, mute, solo, faders and lined-up clips follow the group"
                         : juce::String("No longer in an edit group"));
}

/** Colour is document state, so it's an undoable edit rather than a live
    tweak — unlike mute, which is a performance control you flip while
    listening and would not want filling the undo stack. */
/** Gives audio track @p trackIndex @p channels of its own (model::Track::
    channels), or 0 for as many as the mix. */
void MainComponent::setTrackChannels(int trackIndex, int channels)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size()
        || song.tracks[(size_t) trackIndex].type != model::TrackType::Audio
        || song.tracks[(size_t) trackIndex].channels == channels)
        return;

    const int trackId = song.tracks[(size_t) trackIndex].id;
    history_.edit("Track channels", [trackId, channels](model::Song& s)
    {
        if (auto* track = model::findTrack(s, trackId))
            track->channels = channels;
    });
    refreshAfterArrangementEdit();
    showStatus(channels == 0 ? juce::String("Channels: as the mix") : "Channels: " + trackChannelsName(channels));
}

/** Puts track @p trackIndex's mono and stereo audio on @p speakers (an
    engine::TrackSpeakers) in a surround mix. */
void MainComponent::setTrackSpeakers(int trackIndex, int speakers)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size() || song.tracks[(size_t) trackIndex].speakers == speakers)
        return;

    const int trackId = song.tracks[(size_t) trackIndex].id;
    history_.edit("Track speakers", [trackId, speakers](model::Song& s)
    {
        if (auto* track = model::findTrack(s, trackId))
            track->speakers = speakers;
    });
    refreshAfterArrangementEdit();
    showStatus("Speakers: " + engine::displayNameFor(engine::trackSpeakersFrom(speakers)));
}

namespace
{
    SurroundPanner::Position surroundPanOf(const model::Track& track)
    {
        return { track.surroundAngle, track.surroundWidth, track.surroundLfe, track.surroundElevation };
    }

    void writeSurroundPan(model::Song& song, int trackId, const SurroundPanner::Position& position)
    {
        if (auto* track = model::findTrack(song, trackId))
        {
            track->surroundAngle = position.angle;
            track->surroundWidth = position.width;
            track->surroundLfe   = position.lfe;
            track->surroundElevation = position.elevation;
        }
    }

    int trackIndexOf(const model::Song& song, int trackId)
    {
        for (int i = 0; i < (int) song.tracks.size(); ++i)
            if (song.tracks[(size_t) i].id == trackId)
                return i;
        return -1;
    }
}

/** The surround panner for track @p trackIndex, beside the pointer. Panning
    a track at all puts it on Panned Around. */
void MainComponent::showSurroundPanner(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size() || ! isSurroundMix(song))
        return;

    if (song.tracks[(size_t) trackIndex].speakers != (int) engine::TrackSpeakers::Panned)
        setTrackSpeakers(trackIndex, (int) engine::TrackSpeakers::Panned);

    const auto& track  = history_.current().tracks[(size_t) trackIndex];
    auto        panner = std::make_unique<SurroundPanner>(mixLayoutOf(history_.current()), surroundPanOf(track));

    juce::Component::SafePointer<MainComponent> self(this);
    const int                                   trackId = track.id;
    panner->onDragStart = [self, trackId] { if (self != nullptr) self->beginSurroundPanDrag(trackId); };
    panner->onChange    = [self, trackId](SurroundPanner::Position p) { if (self != nullptr) self->moveSurroundPan(trackId, p); };
    panner->onDragEnd   = [self, trackId] { if (self != nullptr) self->endSurroundPanDrag(trackId); };

    const auto at = juce::Desktop::getMousePosition();
    juce::CallOutBox::launchAsynchronously(std::move(panner), juce::Rectangle<int>(at.x - 2, at.y - 2, 4, 4), nullptr);
}

/** Remembers where the track was when its panner was grabbed. */
void MainComponent::beginSurroundPanDrag(int trackId)
{
    const auto& song  = history_.current();
    const int   index = trackIndexOf(song, trackId);
    if (index < 0)
        return;
    surroundPanDrag_.begin(trackId, surroundPanOf(song.tracks[(size_t) index]));
    automationControlMoved(LaneKey::trackParam(index, model::TrackParam::SurroundAngle),
                           song.tracks[(size_t) index].surroundAngle, true);
}

/** The panner moved: heard at once. Inside a drag it's a live change, the
    drag's end the undo step; outside one (a value typed in) it's its own. */
void MainComponent::moveSurroundPan(int trackId, SurroundPanner::Position position)
{
    const int index = trackIndexOf(history_.current(), trackId);
    if (index < 0)
        return;

    if (surroundPanDrag_.startOf(trackId) != nullptr)
        writeSurroundPan(history_.mutableCurrent(), trackId, position);
    else if (surroundPanOf(history_.current().tracks[(size_t) index]) != position)
        history_.edit("Surround pan", [trackId, position](model::Song& s) { writeSurroundPan(s, trackId, position); });

    engine_.setTrackSurroundPan(index, position.angle, position.width, position.lfe, position.elevation);
    automationControlMoved(LaneKey::trackParam(index, model::TrackParam::SurroundAngle), position.angle, false);
}

/** Turns a whole panner drag into one undo step (see endFaderDrag). */
void MainComponent::endSurroundPanDrag(int trackId)
{
    auto start = surroundPanDrag_.end(trackId);
    const int index = trackIndexOf(history_.current(), trackId);
    if (! start || index < 0)
        return;

    automationControlReleased(LaneKey::trackParam(index, model::TrackParam::SurroundAngle));
    commitStructDrag(history_, "Surround pan", *start, surroundPanOf(history_.current().tracks[(size_t) index]),
                     [trackId](model::Song& s, const SurroundPanner::Position& p) { writeSurroundPan(s, trackId, p); });
}

/** Makes the Multitrack mix @p channels channels wide (Edit > Mix Format):
    every track, bus and the master, and what it exports. */
void MainComponent::setMixChannels(int channels)
{
    channels = engine::speakers::mixChannelsFrom(channels);
    if (history_.current().mixChannels == channels && history_.current().mixAmbisonicOrder == 0)
        return;

    history_.edit("Mix format", [channels](model::Song& s)
    {
        s.mixChannels       = channels;
        s.mixAmbisonicOrder = 0;
    });
    refreshAfterArrangementEdit();
    showStatus("Mix format: " + engine::speakers::mixFormatName(channels)
               + (channels > 2 ? " - a track's settings menu puts it on its speakers" : juce::String()));
}

/** Makes the Multitrack mix ambisonic, of @p order 1 to 3 (Edit > Mix
    Format): AmbiX, every track encoded at its speakers or where its panner
    puts it, heard decoded to stereo. */
void MainComponent::setMixAmbisonic(int order)
{
    order = juce::jlimit(1, engine::speakers::kMaxAmbisonicOrder, order);
    if (history_.current().mixAmbisonicOrder == order)
        return;

    history_.edit("Mix format", [order](model::Song& s) { s.mixAmbisonicOrder = order; });
    refreshAfterArrangementEdit();
    showStatus("Mix format: " + engine::speakers::ambisonicFormatName(order)
               + " - a track's Surround Panner puts it anywhere, above and below too");
}

void MainComponent::setTrackColour(int trackIndex, unsigned int argb)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const int trackId = song.tracks[(size_t) trackIndex].id;

    history_.edit("Recolour track", [trackId, argb](model::Song& s)
    {
        if (auto* track = model::findTrack(s, trackId))
            track->colour = argb;
    });

    arrangementView_.setSong(history_.current());
    updateMixerStrips();
}

/** Moves an arrangement clip from one track to another, in place of a
    same-track reposition (see ArrangementView::onClipMovedToTrack — this
    only ever fires when the drop landed on a track the view already
    confirmed is compatible, but the check is repeated here rather than
    trusted, since the model layer shouldn't rely on a UI-side gate alone).

    Composed from the same two model primitives every other clip edit uses —
    erase from the source track's clips, model::addClip into the
    destination (which reissues the id) — as one history_.edit, so a
    cross-track drag is one undo step just like a same-track one. */
void MainComponent::moveClipToTrack(int srcTrackIndex, int clipIndex, int destTrackIndex, double newStartBeats)
{
    const auto& song = history_.current();
    if (srcTrackIndex < 0 || srcTrackIndex >= (int) song.tracks.size())
        return;
    if (destTrackIndex < 0 || destTrackIndex >= (int) song.tracks.size())
        return;

    const auto& srcTrack = song.tracks[(size_t) srcTrackIndex];
    if (clipIndex < 0 || clipIndex >= (int) srcTrack.clips.size())
        return;

    const auto& destTrack = song.tracks[(size_t) destTrackIndex];
    if (srcTrack.type != model::TrackType::Audio || destTrack.type != model::TrackType::Audio)
        return;

    const int srcTrackId  = srcTrack.id;
    const int destTrackId = destTrack.id;
    int       newClipIndex = -1;

    history_.edit("Move clip to track", [srcTrackId, destTrackId, clipIndex, newStartBeats, &newClipIndex](model::Song& s)
    {
        auto* source = model::findTrack(s, srcTrackId);
        if (source == nullptr || clipIndex < 0 || clipIndex >= (int) source->clips.size())
            return;

        model::Clip clip = source->clips[(size_t) clipIndex]; // copied before erase invalidates the reference
        source->clips.erase(source->clips.begin() + clipIndex);
        model::warpedit::moveClip(s, clip, juce::jmax(0.0, newStartBeats));

        if (model::addClip(s, destTrackId, clip) != nullptr)
        {
            if (auto* dest = model::findTrack(s, destTrackId))
                newClipIndex = (int) dest->clips.size() - 1;
        }
    });

    if (newClipIndex < 0)
        return; // the edit above bailed out (a stale index) - nothing to select or refresh

    selectedTrackIndex_ = destTrackIndex;
    selectedClipIndex_  = newClipIndex;

    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
}

namespace
{
    /** Where clip @p clipId is in @p song, as (track, clip) indices. */
    std::optional<std::pair<int, int>> locateClip(const model::Song& song, int clipId)
    {
        for (int t = 0; t < (int) song.tracks.size(); ++t)
            for (int c = 0; c < (int) song.tracks[(size_t) t].clips.size(); ++c)
                if (song.tracks[(size_t) t].clips[(size_t) c].id == clipId)
                    return std::pair<int, int> { t, c };
        return std::nullopt;
    }
}

/** Moves the clips in @p clipIds together (see arrangeedit::moveClips), as
    one undo step: dragged as a selection, or nudged. Moved along their own
    tracks, the clips lined up with each on its edit group go too, as with one
    clip. The clip being worked on stays the one selected, wherever it lands.
    Returns whether anything moved. */
bool MainComponent::moveClipsTogether(const std::vector<int>& clipIds, double deltaBeats, int deltaTracks)
{
    const auto& song = history_.current();
    int workingId = -1;
    if (selectedTrackIndex_ >= 0 && selectedTrackIndex_ < (int) song.tracks.size()
        && selectedClipIndex_ >= 0 && selectedClipIndex_ < (int) song.tracks[(size_t) selectedTrackIndex_].clips.size())
        workingId = song.tracks[(size_t) selectedTrackIndex_].clips[(size_t) selectedClipIndex_].id;

    const bool crossfade = autoCrossfades_;
    const auto move = [&clipIds, deltaBeats, deltaTracks, crossfade](model::Song& s)
    {
        auto ids = clipIds;
        if (deltaTracks == 0)
            for (const int id : clipIds)
                if (const auto at = locateClip(s, id))
                    for (const auto& [t, c] : model::groupedit::alignedClips(s, at->first, at->second))
                        if (const int other = s.tracks[(size_t) t].clips[(size_t) c].id;
                            std::find(ids.begin(), ids.end(), other) == ids.end())
                            ids.push_back(other);

        // The tracks they leave and the ones they land on.
        std::set<int> touched;
        for (const int id : ids)
            if (const auto at = locateClip(s, id))
                touched.insert(at->first);
        if (! model::arrangeedit::moveClips(s, ids, deltaBeats, deltaTracks))
            return false;
        for (const int id : ids)
            if (const auto at = locateClip(s, id))
                touched.insert(at->first);

        if (crossfade)
            for (const int t : touched)
                model::arrangeedit::applyAutoCrossfades(s, t);
        return true;
    };

    auto trial = song;
    if (! move(trial))
        return false;
    history_.edit(clipIds.size() == 1 ? "Move clip" : "Move clips", [&move](model::Song& s) { move(s); });

    if (const auto at = locateClip(history_.current(), workingId))
    {
        selectedTrackIndex_ = at->first;
        selectedClipIndex_  = at->second;
    }

    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    updateMixerStrips();
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
    return true;
}

/** Deletes every clip in @p clipIds as one undo step, and selects what's left
    where the one worked on was, as deleting one clip does. */
void MainComponent::deleteClips(const std::vector<int>& clipIds)
{
    auto trial = history_.current();
    if (model::arrangeedit::removeClips(trial, clipIds) == 0)
        return;

    int removed = 0;
    history_.edit(clipIds.size() == 1 ? "Delete clip" : "Delete clips", [&clipIds, &removed](model::Song& s)
    {
        removed = model::arrangeedit::removeClips(s, clipIds);
    });

    const auto& tracks = history_.current().tracks;
    if (selectedTrackIndex_ >= 0 && selectedTrackIndex_ < (int) tracks.size())
    {
        const auto& clips  = tracks[(size_t) selectedTrackIndex_].clips;
        selectedClipIndex_ = clips.empty() ? 0 : juce::jlimit(0, (int) clips.size() - 1, selectedClipIndex_);
    }

    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
    showStatus("Deleted " + juce::String(removed) + (removed == 1 ? " clip" : " clips") + " - undo to bring them back");
}

void MainComponent::renameTrackAt(int trackIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto& track   = song.tracks[(size_t) trackIndex];
    const int   trackId = track.id;


    dialog("Rename Track")
        .text("name", "Name:", juce::String(track.name))
        .unsaved()
        .show("Rename", [this, trackId](const FormDialog::Values& v)
        {
            const auto name = v.text("name");
            if (name.isEmpty())
                return; // an unnamed track is worse than the generated name

            history_.edit("Rename track", [trackId, name](model::Song& s)
            {
                model::renameTrack(s, trackId, name.toStdString());
            });

            syncEngineTracks();
            updateMixerStrips();
            arrangementView_.setSong(history_.current());
        });
}

void MainComponent::duplicateClip()
{
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return;

    const auto& clips = song.tracks[(size_t) selectedTrackIndex_].clips;
    if (selectedClipIndex_ < 0 || selectedClipIndex_ >= (int) clips.size())
        return;

    const auto source   = clips[(size_t) selectedClipIndex_];
    const int  trackIdx = selectedTrackIndex_;
    int        newIndex = -1;

    history_.edit("Duplicate clip", [trackIdx, &source, &newIndex](model::Song& s)
    {
        auto& track = s.tracks[(size_t) trackIdx];

        auto clip = source;
        clip.id   = model::allocateId(s);
        model::warpedit::moveClip(s, clip, source.startBeats + source.lengthBeats);
        track.clips.push_back(std::move(clip));
        newIndex = (int) track.clips.size() - 1;
    });

    if (newIndex >= 0)
        selectedClipIndex_ = newIndex;

    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
}

/** Sets a clip's window on the timeline (from the arrangement's resize
    handle). A track holding a *single* clip is still given an
    unbounded window by syncEngineTracks (the long-standing "one clip plays
    until Stop" rule), so resizing a lone clip changes what you see and what
    gets exported, but not when it stops sounding; that only bites once the
    track has more than one clip. */
void MainComponent::setClipLength(int trackIndex, int clipIndex, double newLengthBeats)
{
    const bool crossfade = autoCrossfades_;
    history_.edit("Resize clip", [trackIndex, clipIndex, newLengthBeats, crossfade](model::Song& s)
    {
        if (trackIndex < 0 || trackIndex >= (int) s.tracks.size())
            return;
        auto& clips = s.tracks[(size_t) trackIndex].clips;
        if (clipIndex >= 0 && clipIndex < (int) clips.size())
            clips[(size_t) clipIndex].lengthBeats = juce::jmax(1.0, newLengthBeats);
        if (crossfade)
            model::arrangeedit::applyAutoCrossfades(s, trackIndex);
    });

    syncEngineTracks();
    arrangementView_.setSong(history_.current());
}

/** Moves an audio clip's left edge (from the arrangement's left resize
    handle) without moving its audio — see trimClipStart. The file is never
    touched, so dragging the edge back out brings the audio back. */
void MainComponent::trimClipStartTo(int trackIndex, int clipIndex, double newStartBeats)
{
    const bool crossfade = autoCrossfades_;
    history_.edit("Trim clip start", [trackIndex, clipIndex, newStartBeats, crossfade](model::Song& s)
    {
        if (trackIndex < 0 || trackIndex >= (int) s.tracks.size())
            return;
        auto& clips = s.tracks[(size_t) trackIndex].clips;
        if (clipIndex < 0 || clipIndex >= (int) clips.size())
            return;

        auto& clip = clips[(size_t) clipIndex];
        clip = trimClipStart(clip, newStartBeats, model::clockFor(s), kMinTrimmedClipBeats);
        if (crossfade)
            model::arrangeedit::applyAutoCrossfades(s, trackIndex);
    });

    syncEngineTracks();
    refreshAudioEditorForSelected();
    arrangementView_.setSong(history_.current());
}

/** Slides an audio clip's audio inside its edges (a Ctrl-drag in the
    arrangement) by changing where in its file it starts playing. The clip
    stays put and the file is untouched; its volume curve, kept in file time,
    moves with the audio, while its fades stay on its edges. */
void MainComponent::slipClipTo(int trackIndex, int clipIndex, double newOffsetSeconds)
{
    history_.edit("Slip clip", [trackIndex, clipIndex, newOffsetSeconds](model::Song& s)
    {
        if (trackIndex < 0 || trackIndex >= (int) s.tracks.size())
            return;
        auto& clips = s.tracks[(size_t) trackIndex].clips;
        if (clipIndex < 0 || clipIndex >= (int) clips.size())
            return;

        clips[(size_t) clipIndex].sourceOffsetSeconds = std::max(0.0, newOffsetSeconds);
    });

    syncEngineTracks();
    refreshAudioEditorForSelected();
    arrangementView_.setSong(history_.current());
}

/** Replaces an audio clip's fades as one undo step, from dragging a fade
    handle or picking a shape. The file is never touched: fades are applied
    as the clip plays. */
void MainComponent::setClipFades(int trackIndex, int clipIndex, const engine::ClipFades& fades,
                                 const juce::String& label)
{
    history_.edit(label.toStdString(), [trackIndex, clipIndex, fades](model::Song& s)
    {
        if (trackIndex < 0 || trackIndex >= (int) s.tracks.size())
            return;
        auto& clips = s.tracks[(size_t) trackIndex].clips;
        if (clipIndex < 0 || clipIndex >= (int) clips.size())
            return;

        auto& clip = clips[(size_t) clipIndex];

        // A fade set by hand is the user's from now on, not an automatic one.
        if (fades.inSeconds != clip.fades.inSeconds || fades.inShape != clip.fades.inShape)
            clip.autoFadeIn = false;
        if (fades.outSeconds != clip.fades.outSeconds || fades.outShape != clip.fades.outShape)
            clip.autoFadeOut = false;

        clip.fades            = fades;
        clip.fades.inSeconds  = juce::jmax(0.0, fades.inSeconds);
        clip.fades.outSeconds = juce::jmax(0.0, fades.outSeconds);
    });

    syncEngineTracks();
    arrangementView_.setSong(history_.current());
}

/** The right-click menu on an audio clip: a shape for each fade, and a way
    to remove both. The two ends get separate shapes because they are used
    differently: an equal-power fade suits a crossfade, while an S-curve
    suits a clean start or finish. */
void MainComponent::showClipMenu(int trackIndex, int clipIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto& clips = song.tracks[(size_t) trackIndex].clips;
    if (clipIndex < 0 || clipIndex >= (int) clips.size())
        return;

    const auto fades = clips[(size_t) clipIndex].fades;

    static constexpr std::pair<engine::FadeShape, const char*> kShapes[] {
        { engine::FadeShape::Linear,     "Linear" },
        { engine::FadeShape::EqualPower, "Equal Power" },
        { engine::FadeShape::SCurve,     "S-Curve" },
        { engine::FadeShape::Exponential, "Exponential" },
        { engine::FadeShape::Logarithmic, "Logarithmic" }
    };
    static constexpr int kFadeInBase  = 100;
    static constexpr int kFadeOutBase = 200;
    static constexpr int kRemoveFades = 1;

    juce::PopupMenu fadeInMenu, fadeOutMenu;
    for (int i = 0; i < (int) std::size(kShapes); ++i)
    {
        fadeInMenu.addItem(kFadeInBase + i, kShapes[i].second, true, fades.inShape == kShapes[i].first);
        fadeOutMenu.addItem(kFadeOutBase + i, kShapes[i].second, true, fades.outShape == kShapes[i].first);
    }

    juce::PopupMenu menu;
    menu.addSectionHeader("Drag a clip's top corners to fade it");
    menu.addSubMenu("Fade In Shape", fadeInMenu);
    menu.addSubMenu("Fade Out Shape", fadeOutMenu);
    menu.addItem(kRemoveFades, "Remove Fades", ! fades.isNone());

    // Takes: which one the clip plays, which one plays over the time
    // selection (comping), and making overlapping clips into takes.
    static constexpr int kTakeBase          = 1000;
    static constexpr int kSelectionTakeBase = 2000;
    static constexpr int kCombineTakes      = 3;

    const auto& clip  = clips[(size_t) clipIndex];
    const int   clipId = clip.id;
    const auto& track = song.tracks[(size_t) trackIndex];
    const bool  selectionOnClip = ! timeSelection_.isEmpty() && timeSelection_.includes(track.id)
                               && timeSelection_.startBeats < clip.startBeats + clip.lengthBeats
                               && timeSelection_.endBeats > clip.startBeats;
    const double selectionFrom = timeSelection_.startBeats, selectionTo = timeSelection_.endBeats;

    menu.addSeparator();
    if (! clip.takes.empty())
    {
        juce::PopupMenu takeMenu, selectionMenu;
        for (int t = 0; t < (int) clip.takes.size(); ++t)
        {
            const auto name = juce::String(clip.takes[(size_t) t].name);
            takeMenu.addItem(kTakeBase + t, name, true, t == clip.activeTake);
            selectionMenu.addItem(kSelectionTakeBase + t, name);
        }
        menu.addSubMenu("Takes", takeMenu);
        menu.addSubMenu("Use Take for Selection", selectionMenu, selectionOnClip);
    }

    int overlapping = 0;
    for (const auto& other : track.clips)
        if (other.startBeats < clip.startBeats + clip.lengthBeats
            && other.startBeats + other.lengthBeats > clip.startBeats)
            ++overlapping;
    menu.addItem(kCombineTakes, "Combine Overlapping Clips into Takes", overlapping > 1);

    // Warp (model/Warp.h): follow the song's tempo, from the tempo the clip
    // was played at.
    static constexpr int kWarp            = 4;
    static constexpr int kDetectTempo     = 5;
    static constexpr int kSetClipTempo    = 6;
    static constexpr int kProjectFromClip = 7;
    menu.addSeparator();
    const bool knows = clip.sourceBpm > 0.0;
    menu.addItem(kWarp, knows ? "Warp to Song Tempo   (clip is " + juce::String(clip.sourceBpm, 1) + " BPM)"
                              : juce::String("Warp to Song Tempo   (detect or set its tempo first)"),
                 knows, clip.warp);
    menu.addItem(kDetectTempo, "Detect Clip Tempo");
    menu.addItem(kSetClipTempo, "Set Clip Tempo...");
    menu.addItem(kProjectFromClip, "Set Song Tempo from Clip", knows);

    menu.showMenuAsync(juce::PopupMenu::Options(),
        [self = juce::Component::SafePointer<MainComponent>(this), trackIndex, clipIndex, fades, clipId,
         clipStart = clip.startBeats, clipEnd = clip.startBeats + clip.lengthBeats, selectionFrom, selectionTo](int result)
        {
            if (self == nullptr || result == 0)
                return;

            if (result == kCombineTakes)
            {
                self->combineOverlappingClipsIntoTakes(trackIndex, clipIndex);
                return;
            }
            if (result == kWarp)            { self->toggleClipWarp(trackIndex, clipId); return; }
            if (result == kDetectTempo)     { self->detectClipTempo(trackIndex, clipId); return; }
            if (result == kSetClipTempo)    { self->askClipTempo(trackIndex, clipId); return; }
            if (result == kProjectFromClip) { self->songTempoFromClip(trackIndex, clipId); return; }
            if (result >= kSelectionTakeBase)
            {
                self->useClipTake(trackIndex, clipId, selectionFrom, selectionTo, result - kSelectionTakeBase);
                return;
            }
            if (result >= kTakeBase)
            {
                self->useClipTake(trackIndex, clipId, clipStart, clipEnd, result - kTakeBase);
                return;
            }

            auto         updated = fades;
            juce::String label;

            if (result == kRemoveFades)
            {
                updated.inSeconds  = 0.0;
                updated.outSeconds = 0.0;
                label = "Remove clip fades";
            }
            else if (result >= kFadeOutBase)
            {
                updated.outShape = kShapes[(size_t) juce::jlimit(0, (int) std::size(kShapes) - 1,
                                                                 result - kFadeOutBase)].first;
                label = "Set fade-out shape";
            }
            else
            {
                updated.inShape = kShapes[(size_t) juce::jlimit(0, (int) std::size(kShapes) - 1,
                                                                result - kFadeInBase)].first;
                label = "Set fade-in shape";
            }

            self->setClipFades(trackIndex, clipIndex, updated, label);
        });
}

/** Plays take @p take of clip @p clipId over [@p fromBeats, @p toBeats):
    the whole clip, or, comping, a stretch of it. One undo step. */
void MainComponent::useClipTake(int trackIndex, int clipId, double fromBeats, double toBeats, int take)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const int trackId = song.tracks[(size_t) trackIndex].id;
    auto      trial   = song;
    if (! model::takeedit::compRange(trial, trackId, clipId, fromBeats, toBeats, take))
        return;

    history_.edit("Choose take", [trackId, clipId, fromBeats, toBeats, take](model::Song& s)
    {
        model::takeedit::compRange(s, trackId, clipId, fromBeats, toBeats, take);
    });
    refreshAfterArrangementEdit();
}

/** Swipe comping in the take lanes: take @p take plays over [@p fromBeats,
    @p toBeats) in every clip on the track that has it. One undo step. */
void MainComponent::swipeCompTake(int trackIndex, int take, double fromBeats, double toBeats)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const int trackId = song.tracks[(size_t) trackIndex].id;
    auto      trial   = song;
    if (! model::takeedit::compTrackRange(trial, trackId, fromBeats, toBeats, take))
        return;

    history_.edit("Comp takes", [trackId, fromBeats, toBeats, take](model::Song& s)
    {
        model::takeedit::compTrackRange(s, trackId, fromBeats, toBeats, take);
    });
    refreshAfterArrangementEdit();
}

/** Makes every audio clip on the track that overlaps clip @p clipIndex,
    and that clip, into one clip with a take for each. */
void MainComponent::combineOverlappingClipsIntoTakes(int trackIndex, int clipIndex)
{
    const auto& song = history_.current();
    if (trackIndex < 0 || trackIndex >= (int) song.tracks.size())
        return;

    const auto& track = song.tracks[(size_t) trackIndex];
    if (clipIndex < 0 || clipIndex >= (int) track.clips.size())
        return;

    const auto&      clip = track.clips[(size_t) clipIndex];
    std::vector<int> ids;
    for (const auto& other : track.clips)
        if (other.startBeats < clip.startBeats + clip.lengthBeats
            && other.startBeats + other.lengthBeats > clip.startBeats)
            ids.push_back(other.id);

    const int trackId = track.id;
    int       made    = 0;
    history_.edit("Combine into takes", [trackId, &ids, &made](model::Song& s)
    {
        made = model::takeedit::combineIntoTakes(s, trackId, ids);
    });
    if (made == 0)
        return;

    refreshAfterArrangementEdit();
    showStatus("Combined " + juce::String((int) ids.size()) + " clips into takes - right-click to choose one, "
               "or select a range and use a take for it");
}

/** Whether the song engine keeps @p track silent: muted by the user, a
    file open only in the Waveform editor, or anything at all while the
    Waveform editor is in front - it plays the open file on its own
    (playsOpenFile), never the arrangement. */
bool MainComponent::engineMutes(const model::Track& track) const
{
    return track.muted || track.waveformOnly || activeWorkspace_ == layouts::Workspace::AudioEditing;
}

void MainComponent::syncEngineTracks()
{
    const auto& song = history_.current();
    const int   n    = juce::jmin((int) song.tracks.size(), engine_.maxTracks());

    // The mix's width first: every clip below is routed into it. Only a
    // change does anything (it prepares the engine again, every effect
    // chain built anew - so no plugin editor may stay open on one).
    if (engine_.setMixLayout(mixLayoutOf(song)))
        closePluginEditors();

    for (int i = 0; i < n; ++i)
    {
        const auto& track = song.tracks[(size_t) i];
        if (engine_.setTrackSpeakers(i, engine::trackSpeakersFrom(track.speakers)))
            closePluginEditors();
        if (engine_.setTrackChannels(i, track.type == model::TrackType::Audio ? track.channels : 0))
            closePluginEditors();
        engine_.setTrackSurroundPan(i, track.surroundAngle, track.surroundWidth, track.surroundLfe, track.surroundElevation);

        // Clips -> the track's own audio-clip player. Each clip becomes one
        // AudioClipSlot, gated to its own [startBeats, startBeats+lengthBeats)
        // window. Unconditionally resubmitted every sync — cheap, since
        // AudioEngine caches decoded audio by file path (see AudioEngine::setTrackAudioClips), so this
        // never re-decodes a file it's already loaded, even across tracks
        // that share one.
        std::vector<engine::AudioClipSpec> audioSpecs;
        for (const auto& clip : track.clips)
        {
            if (clip.audioFile.empty())
                continue;

            engine::AudioClipSpec spec;
            // With spectral edits, the file with them applied: made once and
            // cached, the original left as it is.
            spec.file        = spectralrender::fileFor(juce::File(clip.audioFile), clip.spectralEdits);
            spec.startBeats  = clip.startBeats;
            spec.lengthBeats = clip.lengthBeats;
            spec.gainDb      = clip.gainDb;
            spec.sourceOffsetSeconds = clip.sourceOffsetSeconds;
            spec.fades               = clip.fades;
            spec.channels            = clip.channels;
            spec.ambisonic           = clip.ambisonic;
            spec.envelope            = clip.envelope;
            spec.clipId              = clip.id;
            spec.warp                = model::warpedit::curveFor(song, clip);
            for (const auto& slot : clip.effects)
            {
                spec.effects.push_back(model::effectParamValues(slot));
                spec.slots.push_back(effectSlotSpecFor(slot));
            }
            audioSpecs.push_back(spec);
        }
        // Submitted even when empty, which the guard here used to skip: the
        // engine holds the last list it was given, so deleting a track's only
        // audio clip left that clip still loaded and still playing, with
        // nothing on screen to explain it. "Unconditionally resubmitted" in
        // the comment above is only true if it's also submitted when there's
        // nothing to submit.
        engine_.setTrackAudioClips(i, audioSpecs);
        pushTrackRouting(i);

        // A clip's plugin went with its chain: so must any editor showing it.
        if (engine_.takeClipPluginChainsChanged())
            closePluginEditors();

        engine_.setTrackMuted(i, engineMutes(track));
        engine_.setTrackSolo(i, track.solo);
        engine_.setTrackGainDb(i, track.gainDb);
        engine_.setTrackPan(i, track.pan);
        engine_.setTrackAutomation(i, engineAutomationFor(i, track));

        // The chain's shape, in order. Only pushed when it actually changed —
        // rebuilding resets every tail in the chain, so an unrelated edit must
        // not glitch a delay (see AudioEngine::setTrackEffectChain).
        std::vector<engine::EffectSlotSpec> chainSpecs;
        chainSpecs.reserve(track.effectChain.size());
        for (const auto& slot : track.effectChain)
            chainSpecs.push_back(effectSlotSpecFor(slot));
        // A rebuild destroys this track's nodes, hosted plugins included, so
        // any editor drawing one has to go first. Only on an actual rebuild —
        // closing plugin windows on every unrelated edit would be maddening.
        if (engine_.setTrackEffectChain(i, chainSpecs))
            closePluginEditors();

        // Parameters, one call per slot, addressed by position — a chain may
        // hold two filters, and "the filter" stops meaning anything then.
        for (size_t s = 0; s < track.effectChain.size(); ++s)
            engine_.setTrackEffectSlotParams(i, (int) s, model::effectParamValues(track.effectChain[s], true));
    }
    engine_.setActiveTrackCount(n);

    // The master's chain, the same way.
    std::vector<engine::EffectSlotSpec> masterSpecs;
    for (const auto& slot : song.masterEffects)
        masterSpecs.push_back(effectSlotSpecFor(slot));
    if (engine_.setMasterEffectChain(masterSpecs))
        closePluginEditors();
    for (size_t s = 0; s < song.masterEffects.size(); ++s)
        engine_.setMasterEffectSlotParams((int) s, model::effectParamValues(song.masterEffects[s]));

    // The arrangement just changed, so the loop it runs over has too. This is
    // the one place every clip edit passes through, which is why it lives
    // here rather than in each of them.
    updateLoopRegion();
}

void MainComponent::refreshAutomationPaneForSelected()
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
    {
        automationPane_.setNoTrackSelected();
        return;
    }

    const auto& track = history_.current().tracks[(size_t) selectedTrackIndex_];

    // The picker: the track's own parameters, then every parameter of every
    // effect in its chain, a section per effect. A plugin's come from the
    // loaded instance, in its own 0..1 range and its own words for the ends;
    // one that isn't loaded has none to offer.
    auto targets = AutomationPane::trackTargets();

    // A track panned around a surround mix: where it is, too.
    if (isSurroundMix(history_.current()) && track.speakers == (int) engine::TrackSpeakers::Panned)
        targets.push_back({ AutomationTarget::track(model::TrackParam::SurroundAngle), "Surround angle", {},
                            automationRangeFor(model::TrackParam::SurroundAngle) });
    for (size_t s = 0; s < track.effectChain.size(); ++s)
    {
        const auto& slot = track.effectChain[s];
        if (slot.kind == model::EffectKind::Plugin)
        {
            const auto* node = engine_.trackPluginNode(selectedTrackIndex_, (int) s);
            if (node == nullptr)
                continue;

            const auto heading = juce::String((int) s + 1) + ". "
                               + (slot.plugin.name.empty() ? juce::String("Plugin") : juce::String(slot.plugin.name));
            for (const auto& info : node->parameters())
                targets.push_back({ AutomationTarget::effect((int) s, slot.kind, info.id), juce::String(info.name),
                                    heading, { 0.0f, 1.0f, info.highest, info.lowest, info.value } });
            continue;
        }

        const auto* effect = model::descriptorFor(slot.kind);
        if (effect == nullptr)
            continue;

        const auto heading = juce::String((int) s + 1) + ". " + effect->name;
        for (size_t p = 0; p < effect->params.size(); ++p)
        {
            const auto& param = effect->params[p];
            targets.push_back({ AutomationTarget::effect((int) s, slot.kind, param.id),
                                juce::String(automationParamName(*effect, p)), heading,
                                automationRangeFor(param, model::paramValue(slot, param)) });
        }
    }
    automationPane_.setTargets(std::move(targets));

    // A track with no lane for this parameter gets an empty one rather than
    // nothing: an empty lane is a real state (no automation, sitting at the
    // static value) and is the one you start drawing into.
    const auto& target = automationPane_.target();
    const auto* lane   = target.isEffect() ? track.effectChain[(size_t) target.slot].lane(target.paramId)
                                           : track.lane(target.trackParam);

    automationPane_.setLane(track.name.empty()
                                ? ("Track " + juce::String(selectedTrackIndex_ + 1))
                                : juce::String(track.name),
                            track.type,
                            lane != nullptr ? *lane : model::AutomationLane {},
                            juce::jmax(16.0, songEndBeats()));
}

/** Commits a lane edited in the automation pane.

    One undo step per gesture, not per breakpoint: the pane reports the whole
    lane when a drag ends, which is the same "a drag is one edit" rule the
    mixer faders follow. */
void MainComponent::applyEditedAutomationLane(const AutomationTarget& target,
                                              const model::AutomationLane& lane)
{
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= trackCount())
        return;

    const int index = selectedTrackIndex_;

    history_.edit("Edit automation", [index, &target, &lane](model::Song& s)
    {
        if (index < 0 || index >= (int) s.tracks.size())
            return;

        // Not if the slot no longer holds the effect it was drawn for.
        automationlanes::storeLane(s.tracks[(size_t) index], target, lane);
    });

    syncEngineTracks();
    arrangementView_.setSong(history_.current());
}

void MainComponent::updateMixerStrips()
{
    const auto& song = history_.current();

    for (int i = 0; i < engine_.maxTracks(); ++i)
    {
        auto* strip  = trackStrips_[i];
        const bool active = i < (int) song.tracks.size();
        // No strip for a file open only in the Waveform editor: it isn't in the mix.
        strip->setVisible(active && ! song.tracks[(size_t) i].waveformOnly);

        if (active)
        {
            const auto& track = song.tracks[(size_t) i];
            strip->setTrackName(track.name.empty() ? ("Track " + juce::String(i + 1)) : juce::String(track.name));
            strip->setGainDb(track.gainDb);
            strip->setMuted(track.muted);
            strip->setSoloed(track.solo);
            strip->setPan(track.pan);
            strip->setArmed(armedTrackIds_.count(track.id) > 0);

            // Routing: where the output goes, the sends, and no arming a bus.
            const int out = model::routing::outputIndex(song, i);
            strip->setOutputName(out < 0 ? juce::String("Master") : juce::String(song.tracks[(size_t) out].name));
            std::vector<MixerStrip::SendView> sends;
            for (const auto& send : track.sends)
                if (const auto* bus = model::routing::busById(song, send.busId))
                    sends.push_back({ juce::String(bus->name), send.levelDb, send.preFader });
            strip->setSends(sends);
            strip->setArmable(! model::routing::isBus(track));

            static const char* const modeNames[] = { "Read", "Touch", "Latch", "Write" };
            strip->setAutomationMode(modeNames[(int) automationModeFor(i)], track.automationMode >= 0);

            const auto inputs = engine_.inputChannelNames();
            const int  input  = track.recordInput;
            strip->setInputName(input < 0 ? juce::String("as in Recording Format")
                                          : input < inputs.size() ? inputs[input] : "input " + juce::String(input + 1));
        }
        strip->setSelected(i == selectedTrackIndex_);
    }

    layoutMixerView();
}

void MainComponent::setTrackGain(int index, float gainDb)
{
    // Live tweak: update the current document in place (not a separate undo step).
    // The rest of its edit group move by as much.
    auto& song = history_.mutableCurrent();
    writeGroupFader(song, index, MixerStrip::Fader::Gain, gainDb, faderDragBaseFor(index, MixerStrip::Fader::Gain));
    for (const int member : model::groupedit::memberIndices(song, index))
    {
        engine_.setTrackGainDb(member, song.tracks[(size_t) member].gainDb);
        if (member != index && member < trackStrips_.size())
            trackStrips_[member]->setGainDb(song.tracks[(size_t) member].gainDb);
    }

    // Written into the lane if the automation mode says so (see
    // MainComponent_AutomationWrite.cpp); the drag hooks say when it's held.
    automationControlMoved(LaneKey::trackParam(index, model::TrackParam::Gain), gainDb, false);
}

/** The song as the drag of @p fader on @p trackIndex began, which its edit
    group's faders move from; nullptr when that fader isn't being dragged. */
const model::Song* MainComponent::faderDragBaseFor(int trackIndex, MixerStrip::Fader fader) const
{
    const auto* start = faderDrag_.startOf({ trackIndex, fader });
    return start != nullptr ? &start->song : nullptr;
}

/** Remembers where a fader was when it was grabbed. */
void MainComponent::beginFaderDrag(int trackIndex, MixerStrip::Fader fader)
{
    const float value = readFader(history_.current(), trackIndex, fader);
    faderDrag_.begin({ trackIndex, fader }, { value, history_.current() }); // where its edit group's faders were too

    const auto param = fader == MixerStrip::Fader::Gain ? model::TrackParam::Gain : model::TrackParam::Pan;
    automationControlMoved(LaneKey::trackParam(trackIndex, param), value, true);
}

/** Turns a whole fader drag into one undo step.

    The live changes during the drag go through mutableCurrent, so the audio
    follows the fader without hundreds of snapshots. On release the document is
    rewound to where the drag started and the final value committed as a single
    edit — which is what leaves exactly one step on the stack for the whole
    gesture.

    Mute and solo don't need this: a click is already one edit. A fader is
    hundreds of values, and one step each would bury the last real edit under a
    drag. */
void MainComponent::endFaderDrag(int trackIndex, MixerStrip::Fader fader)
{
    auto start = faderDrag_.end({ trackIndex, fader });
    if (! start)
        return;

    automationControlReleased(LaneKey::trackParam(
        trackIndex, fader == MixerStrip::Fader::Gain ? model::TrackParam::Gain : model::TrackParam::Pan));

    const float landedOn = readFader(history_.current(), trackIndex, fader);
    commitDrag(history_, faderName(fader), start->value, landedOn,
               [trackIndex, fader, base = std::move(start->song)](model::Song& s, float v)
               { writeGroupFader(s, trackIndex, fader, v, &base); });
}

/** Mutes or unmutes a track, as an undoable edit.

    Mute and solo go through the history where gain, pan and send level do
    not, and the difference is that these two are discrete. A click is one
    edit, so it makes one undo step. A fader is a drag of hundreds of values,
    and putting each on the stack would bury the last real edit under a
    hundred nudges — those stay live tweaks until there is somewhere to
    coalesce a whole drag into a single step.

    Undo reaches the audio as well as the document: refreshFromModel runs
    syncEngineTracks, which pushes every track's mute and solo back to the
    engine. Without that an undone mute would restore the checkbox and leave
    the track silent. */
void MainComponent::setTrackMuted(int index, bool muted)
{
    const auto& song = history_.current();
    if (index < 0 || index >= (int) song.tracks.size())
        return;

    if (song.tracks[(size_t) index].muted == muted)
        return; // nothing changed, so nothing worth an undo step

    // Its whole edit group with it, and on a folder the tracks in it.
    const auto members = linkedTracks(index);
    history_.edit(muted ? "Mute track" : "Unmute track", [members, muted](model::Song& s)
    {
        for (const int member : members)
            s.tracks[(size_t) member].muted = muted;
    });

    for (const int member : members)
        engine_.setTrackMuted(member, engineMutes(history_.current().tracks[(size_t) member]));

    // Both views show mute, and either can set it, so both are refreshed from
    // the document here rather than by whichever one happened to be clicked.
    // Without this the tracks pane muted the audio and left its own icon
    // unchanged — indistinguishable from a button that does nothing.
    // MixerStrip::setMuted uses dontSendNotification, so this can't echo back.
    arrangementView_.setSong(history_.current());
    updateMixerStrips();
}

/** Solos or unsolos a track. Undoable for the same reason as mute — see
    setTrackMuted, which explains why the continuous controls are not. */
void MainComponent::setTrackSolo(int index, bool solo)
{
    const auto& song = history_.current();
    if (index < 0 || index >= (int) song.tracks.size())
        return;

    if (song.tracks[(size_t) index].solo == solo)
        return;

    const auto members = linkedTracks(index);
    history_.edit(solo ? "Solo track" : "Unsolo track", [members, solo](model::Song& s)
    {
        for (const int member : members)
            s.tracks[(size_t) member].solo = solo;
    });

    for (const int member : members)
        engine_.setTrackSolo(member, solo);
    updateMixerStrips();
}

void MainComponent::setTrackPan(int index, float pan)
{
    auto& song = history_.mutableCurrent();
    writeGroupFader(song, index, MixerStrip::Fader::Pan, pan, faderDragBaseFor(index, MixerStrip::Fader::Pan));
    for (const int member : model::groupedit::memberIndices(song, index))
    {
        engine_.setTrackPan(member, song.tracks[(size_t) member].pan);
        if (member != index && member < trackStrips_.size())
            trackStrips_[member]->setPan(song.tracks[(size_t) member].pan);
    }
    automationControlMoved(LaneKey::trackParam(index, model::TrackParam::Pan), pan, false);
}

void MainComponent::selectTrack(int index)
{
    // A mixer-strip click doesn't know about specific clips, so it defaults to
    // the track's first one.
    selectTrackAndClip(index, 0);
}

void MainComponent::selectTrackAndClip(int trackIndex, int clipIndex)
{
    if (trackIndex < 0 || trackIndex >= trackCount())
        return;

    selectedTrackIndex_ = trackIndex;
    selectedClipIndex_  = clipIndex;
    refreshEffectChainForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    updateMixerStrips(); // refreshes the selection highlight
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
}

/** Points the whole UI at a track: every pane that shows per-track state is
    refreshed from it. Used after adding a track and after deleting one, which
    is why it isn't named for either. */
void MainComponent::selectTrackAndRefreshAll(int newTrackIndex)
{
    if (newTrackIndex < 0)
        return;

    selectedTrackIndex_ = newTrackIndex;
    selectedClipIndex_  = 0;
    syncEngineTracks();
    refreshEffectChainForSelected();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
    arrangementView_.setSong(history_.current());
    arrangementView_.setSelectedClip(selectedTrackIndex_, selectedClipIndex_);
    updateMixerStrips();
}

} // namespace soundsplice
