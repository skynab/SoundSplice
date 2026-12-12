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

/** Separates every file the selected track's clips play, on a background
    job, into stem files in the edits folder; then, as one undo step, a
    track per stem under it with copies of its clips, and the original
    muted. Stopping it keeps nothing. */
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
    // HTDemucs gives four; a six-stem model is checked again at the end.
    if (trackCount() + 4 > engine_.maxTracks())
    {
        showError("Separating needs room for four more tracks (" + juce::String(engine_.maxTracks()) + " at most)");
        return;
    }

    const auto& track   = history_.current().tracks[(size_t) selectedTrackIndex_];
    const int   trackId = track.id;
    std::vector<std::string> files;
    for (const auto& clip : track.clips)
        if (! clip.audioFile.empty() && std::find(files.begin(), files.end(), clip.audioFile) == files.end())
            files.push_back(clip.audioFile);

    const auto folder  = audioDirectoryFor(editsDirectory());
    auto       results = std::make_shared<std::vector<model::stems::FileStems>>();
    auto       names   = std::make_shared<std::vector<std::string>>();
    auto       error   = std::make_shared<juce::String>();

    auto work = [files, model, folder, results, names, error](app::OfflineRenderJob& job)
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
        const int count = (int) files.size();
        for (int f = 0; f < count && ! job.shouldAbort(); ++f)
        {
            const juce::File file(juce::String::fromUTF8(files[(size_t) f].c_str()));
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if (reader == nullptr || reader->lengthInSamples <= 0 || reader->lengthInSamples > std::numeric_limits<int>::max())
            {
                *error = "Could not read " + file.getFileName();
                continue;
            }
            const int frames   = (int) reader->lengthInSamples;
            const int channels = (int) juce::jlimit(1u, 2u, reader->numChannels);
            juce::AudioBuffer<float> audio((int) juce::jmax(1u, reader->numChannels), frames);
            reader->read(&audio, 0, frames, 0, true, true);
            engine::stemsplit::Channels input((size_t) channels);
            for (int ch = 0; ch < channels; ++ch)
                input[(size_t) ch].assign(audio.getReadPointer(ch), audio.getReadPointer(ch) + frames);
            audio.setSize(1, 0); // the stems need the memory more

            const auto separated = separator.separate(input, reader->sampleRate, [&job, f, count, file](double p)
            {
                job.report(app::overallProgress(f, count, p), "Separating " + file.getFileName());
                return ! job.shouldAbort();
            });
            if (! separated.ok)
            {
                *error = juce::String::fromUTF8(separated.error.c_str());
                continue;
            }

            engine::ExportOptions options;
            options.format        = engine::ExportFormat::Wav;
            options.bitsPerSample = 32; // float: a stem can peak past the mix
            options.sampleRate    = reader->sampleRate;
            options.dither        = false;

            model::stems::FileStems written { files[(size_t) f], {} };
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

    auto onFinished = [self = juce::Component::SafePointer<MainComponent>(this), trackId, results, names, error](bool cancelled)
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
            added = model::stems::addStemTracks(s, trackId, *names, *results);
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
        auto spoken = list.joinIntoString(", ");
        if (list.size() > 1)
            spoken = list.joinIntoString(", ", 0, list.size() - 1) + " and " + list[list.size() - 1];
        self->showStatus("Separated into " + spoken + " tracks - the original is muted"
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
