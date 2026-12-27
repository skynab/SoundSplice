#pragma once

#include <juce_data_structures/juce_data_structures.h>

namespace soundsplice::app
{
/** Where the app keeps its settings - devices, favorites, macros, shortcuts.
    Shared with soundsplice-cli, which reads the macros saved there. */
inline juce::PropertiesFile::Options settingsOptions()
{
    juce::PropertiesFile::Options opts;
    opts.applicationName     = "SoundSplice";
    opts.filenameSuffix      = ".settings";
    opts.folderName          = "SoundSplice";
    opts.osxLibrarySubFolder = "Application Support";
    return opts;
}

/** Where the settings file goes instead, when set: for the app tests, which
    run the whole app and mustn't read or write the user's settings - or
    the autosave beside them. Empty in the app. */
inline juce::File& settingsFileOverride()
{
    static juce::File file;
    return file;
}

/** The settings file: the override, or the usual place. */
inline juce::File settingsFile()
{
    return settingsFileOverride() != juce::File{} ? settingsFileOverride() : settingsOptions().getDefaultFile();
}

/** Where crash reports are written (app/CrashReports.h): beside the settings. */
inline juce::File crashReportsFolder()
{
    return settingsFile().getSiblingFile("Crash Reports");
}

} // namespace soundsplice::app
