#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/AudioEngine.h"
#include "engine/ClapFormat.h"
#include "engine/PluginHost.h"
#include "engine/PluginNode.h"

#include <cstdlib>

// Hosting CLAP (engine/ClapFormat.h), against the tests' own two plugins
// (clap/TestPlugins.cpp, built beside these tests as SOUNDSPLICE_TEST_CLAP).

using namespace soundsplice;
using Catch::Approx;
using Catch::Matchers::WithinAbs;

namespace
{
    struct JuceFixture
    {
        juce::ScopedJuceInitialiser_GUI juce;
    };

    // As the platform writes a path - a scan's are - not as CMake does.
    const juce::String kPath   = juce::File(SOUNDSPLICE_TEST_CLAP).getFullPathName();
    const juce::String kGainId = kPath + "#com.soundsplice.test.gain";
    const juce::String kMonoId = kPath + "#com.soundsplice.test.mono";

    /** Where scanning looks, as CLAP says a host should: CLAP_PATH. */
    void lookIn(const juce::File& folder)
    {
       #if JUCE_WINDOWS
        _putenv_s("CLAP_PATH", folder.getFullPathName().toRawUTF8());
       #else
        setenv("CLAP_PATH", folder.getFullPathName().toRawUTF8(), 1);
       #endif
    }

    std::unique_ptr<juce::AudioPluginInstance> load(const juce::String& identifier)
    {
        engine::ClapPluginFormat                  format;
        juce::OwnedArray<juce::PluginDescription> found;
        format.findAllTypesForFile(found, identifier);
        REQUIRE(found.size() == 1);
        juce::AudioPluginFormatManager formats;
        formats.addFormat(std::make_unique<engine::ClapPluginFormat>());
        juce::String error;
        auto         instance = formats.createPluginInstance(*found[0], 48000.0, 512, error);
        INFO(error);
        REQUIRE(instance != nullptr);
        return instance;
    }

    juce::HostedAudioProcessorParameter* parameter(juce::AudioPluginInstance& instance, const juce::String& id)
    {
        for (int i = 0; i < instance.getParameters().size(); ++i)
            if (auto* p = instance.getHostedParameter(i); p != nullptr && p->getParameterID() == id)
                return p;
        return nullptr;
    }
}

TEST_CASE("A CLAP file's plugins are found, each by its file and its id", "[gui][clap]")
{
    JuceFixture              fixture;
    engine::ClapPluginFormat format;
    REQUIRE(format.fileMightContainThisPluginType(kPath));
    CHECK_FALSE(format.fileMightContainThisPluginType(kPath + ".missing"));

    juce::OwnedArray<juce::PluginDescription> found;
    format.findAllTypesForFile(found, kPath);
    REQUIRE(found.size() == 2);
    CHECK(found[0]->name == "Test Gain");
    CHECK(found[0]->pluginFormatName == "CLAP");
    CHECK(found[0]->manufacturerName == "SoundSplice");
    CHECK(found[0]->fileOrIdentifier == kGainId);
    CHECK(found[0]->numInputChannels == 2);
    CHECK(found[0]->numOutputChannels == 2);
    CHECK(found[0]->hasSharedContainer);
    CHECK(found[0]->category == "audio-effect");
    CHECK(found[1]->fileOrIdentifier == kMonoId);
    CHECK(found[1]->numOutputChannels == 1);
    CHECK(engine::ClapPluginFormat::fileOf(kMonoId) == kPath);

    // Just one, asked for by its id.
    juce::OwnedArray<juce::PluginDescription> one;
    format.findAllTypesForFile(one, kMonoId);
    REQUIRE(one.size() == 1);
    CHECK(one[0]->name == "Test Mono");

    // A file that isn't one: nothing.
    juce::OwnedArray<juce::PluginDescription> none;
    format.findAllTypesForFile(none, juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName());
    CHECK(none.isEmpty());

    // Found where it's searched for.
    const auto folder = juce::File(kPath).getParentDirectory();
    CHECK(format.searchPathsForPlugins(juce::FileSearchPath(folder.getFullPathName()), false).contains(kPath));
}

TEST_CASE("The plugin host scans CLAP where CLAP_PATH says, and knows both plugins after", "[gui][clap]")
{
    JuceFixture               fixture;
    const juce::TemporaryFile pedal(".txt");
    lookIn(juce::File(kPath).getParentDirectory());

    engine::PluginHost host;
    const auto         formats = host.availableFormats();
    REQUIRE(std::find(formats.begin(), formats.end(), "CLAP") != formats.end());
    CHECK(host.scanFormat("CLAP", pedal.getFile()) >= 1);
    const auto known = host.knownPlugins();
    const auto has   = [&known](const juce::String& id)
    {
        return std::any_of(known.begin(), known.end(), [&id](const engine::PluginEntry& e) { return e.format == "CLAP" && e.identifier == id.toStdString(); });
    };
    CHECK(has(kGainId));
    CHECK(has(kMonoId));

    // The file's known now: a second scan probes it no more.
    const auto again = host.scanFormat("CLAP", pedal.getFile());
    CHECK(host.knownPlugins().size() == known.size());
    CHECK(again <= 0);

    std::string error;
    auto        instance = host.createInstance("CLAP", kGainId.toStdString(), 48000.0, 512, &error);
    INFO(error);
    REQUIRE(instance != nullptr);
    CHECK(instance->getName() == "Test Gain");
}

TEST_CASE("A CLAP plugin plays, its parameter automated, its own changes read back, its latency said", "[gui][clap]")
{
    JuceFixture fixture;
    auto        instance = load(kGainId);
   #if JUCE_WINDOWS
    CHECK(instance->hasEditor()); // the test plugin has a window on Windows alone
   #else
    CHECK_FALSE(instance->hasEditor());
   #endif
    auto* gain = parameter(*instance, "7");
    auto* peak = parameter(*instance, "8");
    REQUIRE(gain != nullptr);
    REQUIRE(peak != nullptr);
    CHECK(gain->isAutomatable());
    CHECK_FALSE(peak->isAutomatable()); // read-only
    CHECK(gain->getText(gain->getValue(), 32) == "0.0 dB");
    CHECK(gain->getValue() == Approx(60.0 / 72.0));

    // Through a node, as a track's effect chain has it.
    engine::PluginNode node(std::move(instance));
    node.prepare(48000.0, 512);
    const auto params = node.parameters();
    REQUIRE(params.size() == 1);
    CHECK(params[0].name == "Gain");
    CHECK(params[0].lowest == "-60.0 dB");

    juce::AudioBuffer<float> buffer(2, 512);
    const auto run = [&]
    {
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill(buffer.getWritePointer(ch), 0.5f, 512);
        node.process(buffer);
    };
    run();
    CHECK(buffer.getSample(0, 100) == Approx(0.5f));
    CHECK(buffer.getSample(1, 511) == Approx(0.5f));
    CHECK(peak->getValue() == Approx(0.5 / 4.0)); // the plugin's own report

    // -6 dB, automated: from the next block.
    REQUIRE(node.setParam("7", (float) (54.0 / 72.0)));
    run();
    CHECK(buffer.getSample(0, 100) == Approx(0.5 * std::pow(10.0, -6.0 / 20.0)).margin(1.0e-5));
    CHECK(gain->getText(gain->getValue(), 32) == "-6.0 dB");
}

TEST_CASE("A CLAP plugin's state goes with it, and its latency is said", "[gui][clap]")
{
    JuceFixture fixture;
    auto        first = load(kGainId);
    first->prepareToPlay(48000.0, 256);
    CHECK(first->getLatencySamples() == 32);
    parameter(*first, "7")->setValue((float) (48.0 / 72.0)); // -12 dB
    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer         midi;
    buffer.clear();
    first->processBlock(buffer, midi); // the change reaches the plugin

    juce::MemoryBlock state;
    first->getStateInformation(state);
    REQUIRE(state.getSize() == 12);

    auto second = load(kGainId);
    second->setStateInformation(state.getData(), (int) state.getSize());
    CHECK(parameter(*second, "7")->getValue() == Approx(48.0 / 72.0));
}

TEST_CASE("A mono CLAP plugin in a stereo chain hears the left and plays to both", "[gui][clap]")
{
    JuceFixture fixture;
    auto        instance = load(kMonoId);
    CHECK(instance->getParameters().isEmpty());
    engine::PluginNode node(std::move(instance));
    node.prepare(48000.0, 512);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::FloatVectorOperations::fill(buffer.getWritePointer(0), 0.3f, 512);
    juce::FloatVectorOperations::fill(buffer.getWritePointer(1), 0.1f, 512);
    node.process(buffer);
    CHECK(buffer.getSample(0, 10) == Approx(-0.3f));
    CHECK(buffer.getSample(1, 10) == Approx(-0.3f));
}

TEST_CASE("A track plays through a CLAP plugin, late by its latency and put back in time", "[gui][clap][render]")
{
    JuceFixture fixture;
    lookIn(juce::File(kPath).getParentDirectory());
    engine::AudioEngine engine(false);
    const juce::TemporaryFile pedal(".txt");
    engine.pluginHost().scanFormat("CLAP", pedal.getFile());

    // A click at 0.1 s, through the gain at 0 dB.
    const juce::TemporaryFile temp(".wav");
    {
        juce::AudioBuffer<float> audio(2, 48000);
        audio.clear();
        audio.setSample(0, 4800, 1.0f);
        audio.setSample(1, 4800, 1.0f);
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> out(temp.getFile().createOutputStream());
        auto writer = wav.createWriterFor(out, juce::AudioFormatWriterOptions {}.withSampleRate(48000.0).withNumChannels(2).withBitsPerSample(32)
                                                   .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        REQUIRE(writer != nullptr);
        writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    }
    engine::AudioClipSpec clip;
    clip.file        = temp.getFile();
    clip.lengthBeats = 2.0;
    clip.clipId      = 1;
    REQUIRE(engine.setTrackAudioClips(0, { clip }));
    engine::EffectSlotSpec slot;
    slot.kind             = engine::EffectKind::Plugin;
    slot.pluginFormat     = "CLAP";
    slot.pluginIdentifier = kGainId.toStdString();
    engine.setTrackEffectChain(0, { slot });
    engine.setActiveTrackCount(1);

    engine::AudioEngine::OfflineRenderOptions options;
    options.lengthBeats    = 2.0;
    options.sampleRate     = 48000.0;
    options.applyMasterBus = false;
    const auto rendered    = engine.renderOffline(options);
    REQUIRE(rendered.getNumSamples() == 48000);
    int at = -1;
    for (int i = 0; i < rendered.getNumSamples() && at < 0; ++i)
        if (rendered.getSample(0, i) > 0.5f)
            at = i;
    CHECK(at == 4800);
}

#if JUCE_WINDOWS
TEST_CASE("A CLAP plugin's window is made in its editor, sized, and put away with it", "[gui][clap][editor]")
{
    // Never shown: the editor's window of its own is hidden until a window
    // of the app's takes it, and none does here.
    JuceFixture fixture;
    auto        instance = load(kGainId);
    REQUIRE(instance->hasEditor());
    std::unique_ptr<juce::AudioProcessorEditor> editor(instance->createEditorAndMakeActive());
    REQUIRE(editor != nullptr);
    double scale = 1.0;
    if (auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        scale = display->scale;
    CHECK(editor->getWidth() == (int) std::lround(300 / scale));
    CHECK(editor->getHeight() == (int) std::lround(200 / scale));
    CHECK_FALSE(editor->isResizable());

    // Put away, then a second, as reopening the window makes one.
    editor.reset();
    editor.reset(instance->createEditorAndMakeActive());
    REQUIRE(editor != nullptr);
    editor.reset();
    instance.reset();
}
#endif
