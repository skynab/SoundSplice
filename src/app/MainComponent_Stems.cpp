#include "engine/AudioExport.h"
#include "engine/AudioFormats.h"
#include "engine/StemSeparator.h"
#include "model/Stems.h"
#include "MainComponentInternal.h"

#include <limits>

// Part of MainComponent (shared pieces in MainComponentInternal.h).
// Edit > Separate Stems: a track's music into drums, bass, vocals and the
// rest, each on a track of its own (engine/StemSeparator.h, model/Stems.h).

namespace soundsplice
{
/** An audio track of Multitrack's with audio on it, and nothing rendering. */
bool MainComponent::canSeparateStems() const
{
    if (renderJob_ != nullptr || ! arrangementSelectionApplies())
        return false;
    const auto& song = history_.current();
    if (selectedTrackIndex_ < 0 || selectedTrackIndex_ >= (int) song.tracks.size())
        return false;
    const auto& track = song.tracks[(size_t) selectedTrackIndex_];
    return track.type == model::TrackType::Audio && ! track.waveformOnly
        && std::any_of(track.clips.begin(), track.clips.end(), [](const model::Clip& c) { return ! c.audioFile.empty(); });
}

/** Edit > Separate Stems: what's needed is checked first, so the dialog
    only asks once it can run - which stems, and whether to mute the
    original - and then the selected track is separated. */
void MainComponent::separateSelectedTrackStems()
{
    if (renderJob_ != nullptr)
    {
        showError("Something is already rendering");
        return;
    }
    if (! canSeparateStems())
    {
        showError("Select an audio track in Multitrack to separate");
        return;
    }
    if (const auto problem = engine::stemSeparationProblem(); ! problem.empty())
    {
        showError(juce::String::fromUTF8(problem.c_str()));
        return;
    }
    const juce::File model(settings_.getValue("stems.model"));
    if (! model.existsAsFile())
    {
        showError("Choose a stem separation model first: Preferences > Folders > Stem Separation");
        showPreferences(4);
        return;
    }

    const auto& track   = history_.current().tracks[(size_t) selectedTrackIndex_];
    const int   trackId = track.id;
    dialog("Separate Stems",
           "Splits " + juce::String::fromUTF8(track.name.c_str()) + "'s music on this computer, with " + model.getFileName()
               + ". A song takes a few minutes.")
        .choice("stems.split", "Stems:", { "Drums, bass, other and vocals", "Vocals and instrumental" }, 0)
        .toggle("stems.muteOriginal", "Mute the original track", true)
        .show("Separate", [this, trackId](const FormDialog::Values& v)
        {
            separateTrackStems(trackId, v.choice("stems.split") == 1, v.toggle("stems.muteOriginal"));
        });
}

/** Separates the stretches of its files track @p trackId's clips play, on
    a background job, into stem files in the edits folder; then, as one undo
    step, a track per stem under it with copies of its clips, and the
    original muted if @p muteOriginal. With @p vocalsAndInstrumental, the
    stems but the vocals are mixed into one. Stopping it keeps nothing. */
void MainComponent::separateTrackStems(int trackId, bool vocalsAndInstrumental, bool muteOriginal)
{
    if (renderJob_ != nullptr)
    {
        showError("Something is already rendering");
        return;
    }
    const juce::File model(settings_.getValue("stems.model"));
    // HTDemucs gives four; a six-stem model is checked again at the end.
    const int wanted = vocalsAndInstrumental ? 2 : 4;
    if (trackCount() + wanted > engine_.maxTracks())
    {
        showError("Separating needs room for " + juce::String(wanted) + " more tracks (" + juce::String(engine_.maxTracks())
                  + " at most)");
        return;
    }

    const auto ranges = model::stems::separationRanges(history_.current(), trackId, [this](const std::string& file)
    {
        return engine_.probeDurationSeconds(juce::File(juce::String::fromUTF8(file.c_str())));
    });
    if (ranges.empty())
    {
        showError("The track's audio can't be read to separate");
        return;
    }

    const auto folder  = audioDirectoryFor(editsDirectory());
    auto       results = std::make_shared<std::vector<model::stems::FileStems>>();
    auto       names   = std::make_shared<std::vector<std::string>>();
    auto       error   = std::make_shared<juce::String>();

    auto work = [ranges, model, folder, vocalsAndInstrumental, results, names, error](app::OfflineRenderJob& job)
    {
        job.report(0.0, "Loading " + model.getFileName());
        engine::StemSeparator separator(model);
        if (! separator.ok())
        {
            *error = juce::String::fromUTF8(separator.error().c_str());
            return;
        }

        juce::AudioFormatManager formats;
        engine::audioformats::registerAll(formats);
        const int count = (int) ranges.size();
        for (int r = 0; r < count && ! job.shouldAbort(); ++r)
        {
            const auto&      range = ranges[(size_t) r];
            const juce::File file(juce::String::fromUTF8(range.source.c_str()));
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0)
            {
                *error = "Could not read " + file.getFileName();
                continue;
            }
            // Sample-exact, so a clip moved onto the stems plays the same audio.
            const double rate  = reader->sampleRate;
            const auto   first = juce::jlimit<juce::int64>(0, reader->lengthInSamples, (juce::int64) std::llround(range.startSeconds * rate));
            const auto   end   = juce::jlimit<juce::int64>(first, reader->lengthInSamples, (juce::int64) std::llround(range.endSeconds * rate));
            if (end - first <= 0 || end - first > std::numeric_limits<int>::max())
            {
                *error = "Could not read " + file.getFileName();
                continue;
            }
            const int frames   = (int) (end - first);
            const int channels = (int) juce::jlimit(1u, 2u, reader->numChannels);
            juce::AudioBuffer<float> audio((int) juce::jmax(1u, reader->numChannels), frames);
            reader->read(&audio, 0, frames, first, true, true);
            engine::stemsplit::Channels input((size_t) channels);
            for (int ch = 0; ch < channels; ++ch)
                input[(size_t) ch].assign(audio.getReadPointer(ch), audio.getReadPointer(ch) + frames);
            audio.setSize(1, 0); // the stems need the memory more

            auto separated = separator.separate(
                input, rate,
                [&job, r, count, file](double p)
                {
                    job.report(app::overallProgress(r, count, p), "Separating " + file.getFileName());
                    return ! job.shouldAbort();
                },
                [&job] { return job.shouldAbort(); });
            if (! separated.ok)
            {
                *error = juce::String::fromUTF8(separated.error.c_str());
                continue;
            }
            if (vocalsAndInstrumental && ! engine::stemsplit::vocalsAndInstrumental(separated.stems, separated.names))
                *error = "this model has no vocals stem, so every stem is kept";

            engine::ExportOptions options;
            options.format        = engine::ExportFormat::Wav;
            options.bitsPerSample = 32; // float: a stem can peak past the mix
            options.sampleRate    = rate;
            options.dither        = false;

            model::stems::FileStems written { range.source, {}, (double) first / rate, (double) end / rate };
            for (size_t s = 0; s < separated.stems.size(); ++s)
            {
                const auto& stem = separated.stems[s];
                juce::AudioBuffer<float> buffer((int) stem.size(), frames);
                for (int ch = 0; ch < (int) stem.size(); ++ch)
                    buffer.copyFrom(ch, 0, stem[(size_t) ch].data(), frames);
                const auto out = folder.getNonexistentChildFile(
                    file.getFileNameWithoutExtension() + " " + juce::String::fromUTF8(separated.names[s].c_str()), ".wav");
                if (! engine::writeAudioFile(out, buffer, options))
                {
                    *error = "Could not write " + out.getFileName();
                    break;
                }
                written.stems.push_back(out.getFullPathName().toStdString());
            }
            if (written.stems.size() != separated.stems.size())
            {
                for (const auto& path : written.stems)
                    juce::File(juce::String::fromUTF8(path.c_str())).deleteFile();
                continue;
            }
            *names = separated.names;
            results->push_back(std::move(written));
        }
    };

    auto onFinished = [self = juce::Component::SafePointer<MainComponent>(this), trackId, muteOriginal, results, names,
                       error](bool cancelled)
    {
        const auto discard = [results]
        {
            for (const auto& file : *results)
                for (const auto& path : file.stems)
                    juce::File(juce::String::fromUTF8(path.c_str())).deleteFile();
        };
        if (self == nullptr)
        {
            discard();
            return;
        }
        self->renderJob_.reset();
        if (cancelled)
        {
            discard();
            self->showStatus("Stem separation stopped");
            return;
        }
        if (results->empty())
        {
            self->showError(error->isNotEmpty() ? *error : juce::String("Nothing was separated"));
            return;
        }
        if (self->trackCount() + (int) names->size() > self->engine_.maxTracks())
        {
            discard();
            self->showError("Separating needs room for " + juce::String((int) names->size()) + " more tracks ("
                            + juce::String(self->engine_.maxTracks()) + " at most)");
            return;
        }

        std::vector<int> added;
        self->history_.edit("Separate stems", [&](model::Song& s)
        {
            added = model::stems::addStemTracks(s, trackId, *names, *results, muteOriginal);
        });
        if (added.empty())
        {
            discard();
            self->showError("The track that was separated is gone");
            return;
        }

        const auto& song  = self->history_.current();
        int         first = -1;
        for (int i = 0; i < (int) song.tracks.size() && first < 0; ++i)
            if (song.tracks[(size_t) i].id == added.front())
                first = i;
        self->selectTrackAndRefreshAll(first);

        juce::StringArray list;
        for (const auto& name : *names)
            list.add(juce::String::fromUTF8(name.c_str()));
        const auto spoken = list.size() > 1 ? list.joinIntoString(", ", 0, list.size() - 1) + " and " + list[list.size() - 1]
                                            : list.joinIntoString(", ");
        self->showStatus("Separated into " + spoken + " tracks" + (muteOriginal ? " - the original is muted" : "")
                         + (error->isNotEmpty() ? " (" + *error + ")" : juce::String()));
    };

    renderJob_ = app::OfflineRenderJob::launch("Separating Stems", std::move(work), std::move(onFinished));
}

void MainComponent::chooseStemModel()
{
    chooser_ = std::make_unique<juce::FileChooser>("Stem Separation Model (an HTDemucs .onnx file)",
                                                   juce::File(settings_.getValue("stems.model")), "*.onnx");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this](const juce::FileChooser& fc)
                          {
                              if (fc.getResult() == juce::File{})
                                  return;
                              settings_.setValue("stems.model", fc.getResult().getFullPathName());
                              settings_.saveIfNeeded();
                              showStatus("Stem separation model: " + fc.getResult().getFileName());
                          });
}

} // namespace soundsplice
