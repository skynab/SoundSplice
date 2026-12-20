#include "AppFixture.h"

#include <cmath>

#include "SettingsLocation.h"
#include "engine/SequenceAudioFormat.h"

namespace soundsplice
{
AppFixture::AppFixture()
{
    folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("soundsplice-app-tests")
                 .getChildFile(juce::Uuid().toString());
    folder.createDirectory();

    // The app's settings, and so its autosave, in here; its recordings and
    // edits too, which the settings name.
    const auto settings = folder.getChildFile("SoundSplice.settings");
    {
        juce::PropertiesFile file(settings, app::settingsOptions());
        const auto recordings = folder.getChildFile("Recordings");
        const auto edits      = folder.getChildFile("Edits");
        recordings.createDirectory();
        edits.createDirectory();
        file.setValue("paths.recordings", recordings.getFullPathName());
        file.setValue("paths.edits", edits.getFullPathName());
        file.saveIfNeeded();
    }
    app::settingsFileOverride() = settings;

    app = std::make_unique<MainComponent>(true);
    app->setSize(1400, 900); // laid out, so the panes have somewhere to be
}

AppFixture::~AppFixture()
{
    app.reset();
    app::settingsFileOverride() = juce::File{};
    folder.deleteRecursively();
}

juce::File AppFixture::writeTone(const juce::String& name, double seconds) const
{
    constexpr double rate = 48000.0;
    const int        n    = (int) std::lround(seconds * rate);
    juce::AudioBuffer<float> buffer(2, n);
    for (int i = 0; i < n; ++i)
    {
        const float v = 0.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / rate);
        buffer.setSample(0, i, v);
        buffer.setSample(1, i, v);
    }

    const auto file = folder.getChildFile(name + ".wav");
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions{}
                                                  .withSampleRate(rate)
                                                  .withNumChannels(2)
                                                  .withBitsPerSample(24));
    writer->writeFromAudioSampleBuffer(buffer, 0, n);
    return file;
}

double AppFixture::secondsIn(const juce::File& file)
{
    juce::AudioFormatManager formats;
    engine::sequencefile::registerFormats(formats);
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr || reader->sampleRate <= 0.0)
        return -1.0;
    return (double) reader->lengthInSamples / reader->sampleRate;
}

} // namespace soundsplice
