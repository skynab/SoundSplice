#pragma once

#include <algorithm>
#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "engine/AudioExport.h"
#include "ExportChoice.h"

namespace soundsplice::app
{
/**
    The "what kind of file?" step of an audio export.

    An `AlertWindow` with five combo boxes, following showSpeedPitchDialog's
    pattern rather than building a Component of its own — this is a
    pick-a-few-things-and-go dialog, and a bespoke pane would be more code to
    lay out, parent and audit for no gain.

    The dependent boxes are rebuilt from `engine::AudioExport`'s
    capability queries every time the format changes, rather than from a second
    list kept here. That is the whole reason those queries exist: an export
    that offers an impossible combination doesn't fail loudly, it returns a
    null writer *after* the render has already run.
*/
class ExportAudioDialog
{
public:
    /** Asks for export options. @p onAccepted runs only if the user confirms;
        the dialog owns and deletes itself either way.

        @p defaultSampleRate is the device's rate, so the default export
        matches what is being heard unless the user says otherwise. */
    static void show (juce::Component* parent,
                      double defaultSampleRate,
                      bool hasTimeSelection,
                      int markerRangeCount,
                      int markerCount,
                      std::vector<NamedExportChoice> presets,
                      const ExportChoice* initial,
                      std::function<void (ExportChoice, ExportAction)> onAccepted)
    {
        auto* window = new juce::AlertWindow ("Export Audio", {},
                                              juce::MessageBoxIconType::NoIcon, parent);

        // Presets first: choosing one fills in everything below.
        juce::StringArray presetNames { "-" };
        for (const auto& preset : presets)
            presetNames.add (preset.name);
        window->addComboBox ("preset", presetNames, "Preset:");
        window->getComboBoxComponent ("preset")->setSelectedItemIndex (0, juce::dontSendNotification);
        window->getComboBoxComponent ("preset")->setEnabled (! presets.empty());

        buildControls (*window, defaultSampleRate, hasTimeSelection, markerRangeCount, markerCount);
        if (initial != nullptr)
            applyChoice (*window, *initial, defaultSampleRate);

        window->getComboBoxComponent ("preset")->onChange = [window, presets, defaultSampleRate]
        {
            const int index = window->getComboBoxComponent ("preset")->getSelectedItemIndex() - 1;
            if (index >= 0 && index < (int) presets.size())
                applyChoice (*window, presets[(size_t) index].choice, defaultSampleRate);
        };

        window->addButton ("Export", (int) ExportAction::Export, juce::KeyPress (juce::KeyPress::returnKey));
        window->addButton ("Add to Render Queue", (int) ExportAction::Queue);
        window->addButton ("Save Preset...", (int) ExportAction::SavePreset);
        window->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

        window->enterModalState (true, juce::ModalCallbackFunction::create (
            [window, onAccepted = std::move (onAccepted)] (int result)
            {
                std::unique_ptr<juce::AlertWindow> owned (window);
                if (result == 0 || ! onAccepted)
                    return;

                onAccepted (readChoice (*window), (ExportAction) result);
            }));
    }

    /** Sets every box to @p choice, where the box can show it. */
    static void applyChoice (juce::AlertWindow& window, const ExportChoice& choice, double defaultSampleRate)
    {
        const auto& o = choice.options;
        const auto& formats = engine::allExportFormats();
        const auto  at = std::find (formats.begin(), formats.end(), o.format);
        window.getComboBoxComponent ("format")->setSelectedItemIndex ((int) (at != formats.end() ? at - formats.begin() : 0),
                                                                   juce::dontSendNotification);
        refreshDependentBoxes (window, defaultSampleRate);

        if (const auto rates = engine::possibleSampleRates (o.format); rates.contains ((int) o.sampleRate))
            window.getComboBoxComponent ("rate")->setSelectedItemIndex (rates.indexOf ((int) o.sampleRate), juce::dontSendNotification);
        if (const auto depths = engine::possibleBitDepths (o.format); depths.contains (o.bitsPerSample))
            window.getComboBoxComponent ("bits")->setSelectedItemIndex (depths.indexOf (o.bitsPerSample), juce::dontSendNotification);
        if (const auto qualities = engine::qualityOptionsFor (o.format); o.qualityIndex >= 0 && o.qualityIndex < qualities.size())
            window.getComboBoxComponent ("quality")->setSelectedItemIndex (o.qualityIndex, juce::dontSendNotification);
        window.getComboBoxComponent ("dither")->setSelectedItemIndex (! o.dither ? 2 : o.noiseShaping ? 1 : 0, juce::dontSendNotification);
        refreshDitherEnablement (window);
        window.getComboBoxComponent ("objects")->setSelectedItemIndex (o.pannedAsObjects ? 1 : 0, juce::dontSendNotification);
        window.getComboBoxComponent ("contents")->setSelectedItemIndex ((int) o.contents, juce::dontSendNotification);

        // A target the list hasn't got (a delivery spec's, say) is added to
        // it, with the ceiling it came with kept for readOptions.
        auto* loudness = window.getComboBoxComponent ("loudness");
        window.getProperties().set ("ceiling", o.truePeakCeilingDb);
        bool listed = false;
        for (int i = 0; i < (int) std::size (kExportLoudnessTargets); ++i)
            if (kExportLoudnessTargets[i].lufs == o.loudnessLufs)
            {
                loudness->setSelectedItemIndex (i, juce::dontSendNotification);
                listed = true;
            }
        if (! listed && o.loudnessLufs < 0.0)
        {
            const int custom = (int) std::size (kExportLoudnessTargets);
            loudness->clear (juce::dontSendNotification); // the listed ones again, then this one
            for (int i = 0; i < custom; ++i)
                loudness->addItem (kExportLoudnessTargets[i].name, i + 1);
            loudness->addItem (juce::String (o.loudnessLufs, 1) + " LUFS, true peak under " + juce::String (o.truePeakCeilingDb, 1) + " dB",
                               custom + 1);
            loudness->setSelectedItemIndex (custom, juce::dontSendNotification);
            window.getProperties().set ("customLufs", o.loudnessLufs);
        }

        // The range only if this project has it to offer.
        auto* range = window.getComboBoxComponent ("range");
        if (range->indexOfItemId (1 + (int) choice.range) >= 0)
            range->setSelectedId (1 + (int) choice.range, juce::dontSendNotification);
        window.getTextEditor ("names")->setText (choice.namePattern, false);
        refreshNamesEnablement (window);
        window.getComboBoxComponent ("tags")->setSelectedItemIndex ((int) choice.tagging, juce::dontSendNotification);
        window.getComboBoxComponent ("report")->setSelectedItemIndex (choice.report ? 1 : 0, juce::dontSendNotification);
    }

    /**
        Adds every control the dialog has and wires them together.

        Public, and the *only* way the boxes get built, so a test drives the
        real dialog rather than a hand-made replica of it. It was a replica
        once: adding the dither box left the copy a box short, and the first
        thing that asked for it dereferenced a null and took the test binary
        down with a segfault.
    */
    static void buildControls (juce::AlertWindow& window, double defaultSampleRate,
                               bool hasTimeSelection = false, int markerRangeCount = 0, int markerCount = 0)
    {
        juce::StringArray formatNames;
        for (auto format : engine::allExportFormats())
            formatNames.add (engine::displayNameFor (format));

        juce::StringArray contentsNames;
        for (int i = 0; i < engine::kNumExportContents; ++i)
            contentsNames.add (engine::displayNameFor ((engine::ExportContents) i));

        window.addComboBox ("format", formatNames, "Format:");
        window.addComboBox ("contents", contentsNames, "Contents:");
        window.addComboBox ("rate", {}, "Sample rate:");
        window.addComboBox ("bits", {}, "Bit depth:");
        window.addComboBox ("quality", {}, "Quality:");
        window.addComboBox ("dither", { "On (TPDF)", "Noise-shaped (best for 16-bit)", "Off" }, "Dither:");
        window.addComboBox ("objects", { "Panned into the mix", "As ADM objects after the mix (BW64)" },
                            "Tracks panned around:");
        window.getComboBoxComponent ("objects")->setSelectedItemIndex (0, juce::dontSendNotification);

        juce::StringArray loudnessNames;
        for (const auto& target : kExportLoudnessTargets)
            loudnessNames.add (target.name);
        window.addComboBox ("loudness", loudnessNames, "Loudness (true peak under -1 dB):");
        window.getComboBoxComponent ("loudness")->setSelectedItemIndex (0, juce::dontSendNotification);

        // What it covers: only what there is to cover, by item id so the
        // reading doesn't depend on which were offered.
        window.addComboBox ("range", {}, "Range:");
        auto* rangeBox = window.getComboBoxComponent ("range");
        rangeBox->addItem ("Whole project", 1 + (int) ExportRange::Project);
        if (hasTimeSelection)
            rangeBox->addItem ("Time selection", 1 + (int) ExportRange::TimeSelection);
        if (markerRangeCount > 0)
            rangeBox->addItem ("Each marker range (" + juce::String (markerRangeCount) + " files)",
                               1 + (int) ExportRange::MarkerRanges);
        if (markerCount > 0)
            rangeBox->addItem ("Split at every marker (" + juce::String (markerCount + 1) + " files)",
                               1 + (int) ExportRange::BetweenMarkers);
        rangeBox->setSelectedId (1 + (int) ExportRange::Project, juce::dontSendNotification);

        window.addTextEditor ("names", "$project - $region", "File names ($project $region $index $date):");

        window.addComboBox ("tags", { "Project info, and markers as chapters", "Project info only", "None" },
                            "Tags (File > Project Info):");
        window.getComboBoxComponent ("tags")->setSelectedItemIndex (0, juce::dontSendNotification);

        window.addComboBox ("report", { "None", "An HTML report beside each file" }, "Render report:");
        window.getComboBoxComponent ("report")->setSelectedItemIndex (0, juce::dontSendNotification);
        refreshNamesEnablement (window);
        rangeBox->onChange = [&window] { refreshNamesEnablement (window); };

        auto* formatBox = window.getComboBoxComponent ("format");
        formatBox->setSelectedItemIndex (0, juce::dontSendNotification);

        refreshDependentBoxes (window, defaultSampleRate);

        formatBox->onChange = [&window, defaultSampleRate]
        {
            refreshDependentBoxes (window, defaultSampleRate);
        };

        // Switching between 24-bit and 32-bit float changes whether anything is
        // quantised at all, so the dither box has to follow the depth as well
        // as the format.
        window.getComboBoxComponent ("bits")->onChange = [&window]
        {
            refreshDitherEnablement (window);
        };
    }

    /** The options currently shown. Public so a test can drive the boxes and
        read back what the dialog would have produced. */
    static engine::ExportOptions readOptions (juce::AlertWindow& window)
    {
        engine::ExportOptions options;

        const int formatIndex = juce::jlimit (0, engine::kNumExportFormats - 1,
                                              window.getComboBoxComponent ("format")->getSelectedItemIndex());
        options.format = engine::allExportFormats()[(size_t) formatIndex];

        const auto rates = engine::possibleSampleRates (options.format);
        if (! rates.isEmpty())
        {
            const int index = juce::jlimit (0, rates.size() - 1,
                                            window.getComboBoxComponent ("rate")->getSelectedItemIndex());
            options.sampleRate = (double) rates[index];
        }

        const auto depths = engine::possibleBitDepths (options.format);
        if (! depths.isEmpty())
        {
            const int index = juce::jlimit (0, depths.size() - 1,
                                            window.getComboBoxComponent ("bits")->getSelectedItemIndex());
            options.bitsPerSample = depths[index];
        }

        const auto qualities = engine::qualityOptionsFor (options.format);
        if (! qualities.isEmpty())
            options.qualityIndex = juce::jlimit (0, qualities.size() - 1,
                                                 window.getComboBoxComponent ("quality")->getSelectedItemIndex());

        if (auto* ditherBox = window.getComboBoxComponent ("dither"))
        {
            options.dither       = ditherBox->getSelectedItemIndex() != 2;
            options.noiseShaping = ditherBox->getSelectedItemIndex() == 1;
        }

        if (auto* loudnessBox = window.getComboBoxComponent ("loudness"))
        {
            const int index = loudnessBox->getSelectedItemIndex();
            options.loudnessLufs = index >= (int) std::size (kExportLoudnessTargets)
                                     ? (double) window.getProperties().getWithDefault ("customLufs", 0.0)
                                     : kExportLoudnessTargets[juce::jmax (0, index)].lufs;
            options.truePeakCeilingDb = index >= (int) std::size (kExportLoudnessTargets)
                                          ? (double) window.getProperties().getWithDefault ("ceiling", -1.0)
                                          : -1.0; // what the listed targets say
        }

        if (auto* contentsBox = window.getComboBoxComponent ("contents"))
            options.contents = (engine::ExportContents)
                                   juce::jlimit (0, engine::kNumExportContents - 1,
                                                 contentsBox->getSelectedItemIndex());

        // Objects only where ADM can carry them.
        if (auto* objectsBox = window.getComboBoxComponent ("objects"))
            options.pannedAsObjects = options.format == engine::ExportFormat::Bw64 && objectsBox->getSelectedItemIndex() == 1;

        return options;
    }

    static ExportChoice readChoice (juce::AlertWindow& window)
    {
        ExportChoice choice;
        choice.options     = readOptions (window);
        choice.range       = readRange (window);
        choice.namePattern = readNamePattern (window);
        if (auto* tags = window.getComboBoxComponent ("tags"))
            choice.tagging = (ExportTagging) juce::jlimit (0, 2, tags->getSelectedItemIndex());
        if (auto* report = window.getComboBoxComponent ("report"))
            choice.report = report->getSelectedItemIndex() == 1;
        return choice;
    }

    static ExportRange readRange (juce::AlertWindow& window)
    {
        if (auto* rangeBox = window.getComboBoxComponent ("range"); rangeBox != nullptr && rangeBox->getSelectedId() > 0)
            return (ExportRange) juce::jlimit (0, 3, rangeBox->getSelectedId() - 1);
        return ExportRange::Project;
    }

    static juce::String readNamePattern (juce::AlertWindow& window)
    {
        auto* names = window.getTextEditor ("names");
        const auto pattern = names != nullptr ? names->getText().trim() : juce::String();
        return pattern.isEmpty() ? juce::String ("$project - $region") : pattern;
    }

    /** The name pattern only means anything for one file per range. */
    static void refreshNamesEnablement (juce::AlertWindow& window)
    {
        if (auto* names = window.getTextEditor ("names"))
            names->setEnabled (readRange (window) == ExportRange::MarkerRanges || readRange (window) == ExportRange::BetweenMarkers);
    }

    /** Rebuilds the rate/depth/quality boxes for whichever format is selected.
        Public for the same reason as readOptions. */
    static void refreshDependentBoxes (juce::AlertWindow& window, double defaultSampleRate)
    {
        const int formatIndex = juce::jlimit (0, engine::kNumExportFormats - 1,
                                              window.getComboBoxComponent ("format")->getSelectedItemIndex());
        const auto format = engine::allExportFormats()[(size_t) formatIndex];

        // Sample rate. Defaults to the device's where the format can do it, so
        // the common case is a straight render with nothing resampled.
        auto* rateBox = window.getComboBoxComponent ("rate");
        const auto rates = engine::possibleSampleRates (format);
        fill (*rateBox, toStrings (rates, " Hz"), indexOfNearest (rates, (int) defaultSampleRate));

        // Bit depth. Empty for the lossy formats, which have none - the box is
        // disabled rather than hidden so the dialog doesn't change height and
        // move the buttons out from under the pointer.
        auto* bitsBox = window.getComboBoxComponent ("bits");
        const auto depths = engine::possibleBitDepths (format);

        juce::StringArray depthNames;
        for (int bits : depths)
            depthNames.add (bits == 32 ? juce::String ("32-bit float")
                                       : juce::String (bits) + "-bit");

        // 24-bit where it exists: the default an export should have, and the
        // one this app produced before there was a choice.
        fill (*bitsBox, depthNames, juce::jmax (0, depths.indexOf (24)));

        auto* qualityBox = window.getComboBoxComponent ("quality");
        const auto qualities = engine::qualityOptionsFor (format);

        // Near the top of the range rather than the middle: someone exporting
        // a finished mix to a lossy format wants it to sound like the mix.
        fill (*qualityBox, qualities, (qualities.size() * 3) / 4);

        // Dither only means anything where something is quantised: not for the
        // lossy formats, and not at 32-bit float. Enabled/disabled rather than
        // removed, so the dialog keeps its shape as the format changes.
        if (auto* ditherBox = window.getComboBoxComponent ("dither"))
            ditherBox->setSelectedItemIndex (0, juce::dontSendNotification); // On

        refreshDitherEnablement (window);
    }

    /** Dither applies only where the export quantises. Split out from
        refreshDependentBoxes so changing the bit depth can call it without
        rebuilding — and resetting — every other box. */
    static void refreshDitherEnablement (juce::AlertWindow& window)
    {
        auto* formatBox = window.getComboBoxComponent ("format");
        auto* bitsBox   = window.getComboBoxComponent ("bits");
        auto* ditherBox = window.getComboBoxComponent ("dither");

        if (formatBox == nullptr || bitsBox == nullptr || ditherBox == nullptr)
            return;

        const int formatIndex = juce::jlimit (0, engine::kNumExportFormats - 1,
                                              formatBox->getSelectedItemIndex());
        const auto format = engine::allExportFormats()[(size_t) formatIndex];
        const auto depths = engine::possibleBitDepths (format);

        const int selectedDepth = depths.isEmpty()
                                    ? 0
                                    : depths[juce::jlimit (0, depths.size() - 1,
                                                           bitsBox->getSelectedItemIndex())];

        ditherBox->setEnabled (! depths.isEmpty() && selectedDepth < 32);

        // And ADM objects only mean anything in a BW64.
        if (auto* objectsBox = window.getComboBoxComponent ("objects"))
            objectsBox->setEnabled (format == engine::ExportFormat::Bw64);
    }

private:
    static juce::StringArray toStrings (const juce::Array<int>& values, const juce::String& suffix)
    {
        juce::StringArray strings;
        for (int value : values)
            strings.add (juce::String (value) + suffix);
        return strings;
    }

    /** An empty list leaves a disabled box showing a dash, rather than an
        empty one that looks broken or a removed one that reflows the dialog. */
    static void fill (juce::ComboBox& box, const juce::StringArray& items, int selectedIndex)
    {
        box.clear (juce::dontSendNotification);

        if (items.isEmpty())
        {
            box.addItem ("-", 1);
            box.setSelectedItemIndex (0, juce::dontSendNotification);
            box.setEnabled (false);
            return;
        }

        box.addItemList (items, 1);
        box.setSelectedItemIndex (juce::jlimit (0, items.size() - 1, selectedIndex),
                                  juce::dontSendNotification);
        box.setEnabled (true);
    }

    static int indexOfNearest (const juce::Array<int>& values, int wanted)
    {
        int best = 0;
        for (int i = 1; i < values.size(); ++i)
            if (std::abs (values[i] - wanted) < std::abs (values[best] - wanted))
                best = i;
        return best;
    }
};

} // namespace soundsplice::app
