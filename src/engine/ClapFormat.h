#pragma once

#include "engine/PluginModule.h"

namespace soundsplice::engine
{
/**
    Hosting CLAP plugins (https://cleveraudio.org), which JUCE 8.0.14 doesn't:
    a plugin format of the app's own, written against CLAP's MIT headers
    (cmake/clap.cmake), that JUCE's format manager takes like any other - so
    scanning (crash-safe, in a copy of the app), the plugin manager, effect
    slots, automation, saved state and editors work as they do for VST3.

    A .clap file - a bundle on a Mac - can hold several plugins: each is
    known by the file and its CLAP id, "<path>#<id>". It's looked for where
    CLAP says to (and in CLAP_PATH): %COMMONPROGRAMFILES%\CLAP and
    %LOCALAPPDATA%\Programs\Common\CLAP on Windows, /Library/Audio/Plug-Ins/CLAP
    and ~/Library/Audio/Plug-Ins/CLAP on a Mac, ~/.clap and /usr/lib/clap on
    Linux.

    A plugin is an AudioPluginInstance (ClapFormat.cpp): activated for the
    rate and block it's prepared for, processing its main audio ports with
    its parameters' changes as events (and its own changes, back), its
    parameters each a HostedParameter, its state through clap.state, its
    latency and tail, and its GUI embedded in an editor where the platform's
    window API is one it takes. As a host it gives plugins clap.log,
    clap.thread-check, clap.params, clap.state, clap.latency, clap.tail,
    clap.audio-ports, clap.gui, clap.timer-support and, on Linux,
    clap.posix-fd-support; a plugin's request for a callback is run on the
    message thread, and a request to restart reactivates it there.
*/
class ClapPluginFormat final : public juce::AudioPluginFormat
{
public:
    static constexpr const char* kName = "CLAP";

    juce::String getName() const override { return kName; }
    void         findAllTypesForFile(juce::OwnedArray<juce::PluginDescription>& results,
                                     const juce::String& fileOrIdentifier) override;
    bool         fileMightContainThisPluginType(const juce::String& fileOrIdentifier) override;
    juce::String getNameOfPluginFromIdentifier(const juce::String& fileOrIdentifier) override;
    bool         pluginNeedsRescanning(const juce::PluginDescription&) override;
    bool         doesPluginStillExist(const juce::PluginDescription&) override;
    bool         canScanForPlugins() const override { return true; }
    bool         isTrivialToScan() const override { return false; }
    juce::StringArray    searchPathsForPlugins(const juce::FileSearchPath& directoriesToSearch, bool recursive,
                                               bool allowPluginsWhichRequireAsynchronousInstantiation = false) override;
    juce::FileSearchPath getDefaultLocationsToSearch() override;
    bool requiresUnblockedMessageThreadDuringCreation(const juce::PluginDescription&) const override { return false; }

    /** The file part of an identifier ("<path>#<id>", or a bare path). */
    static juce::String fileOf(const juce::String& fileOrIdentifier);

protected:
    void createPluginInstance(const juce::PluginDescription&, double initialSampleRate, int initialBufferSize,
                              PluginCreationCallback) override;
};

} // namespace soundsplice::engine
