#pragma once

#include <vector>

#include <juce_core/juce_core.h>

namespace soundsplice::notices
{
/** One component SoundSplice is built with, as THIRD-PARTY-NOTICES.txt lists it. */
struct Notice
{
    juce::String name;
    juce::String version;  ///< empty where the notices give none
    juce::String licence;  ///< its name, short: "MIT", "BSD 3-Clause"
    juce::String usedFor;
    juce::String homePage;
    juce::String text;     ///< the licence itself, in full, as its authors wrote it
};

struct Notices
{
    juce::String        preamble; ///< what the file says before the first component
    std::vector<Notice> entries;  ///< in the file's order: SoundSplice first
};

/** Reads THIRD-PARTY-NOTICES.txt as cmake/notices.cmake writes it: a preamble,
    then for each component a rule of 78 '=', its "Key: value" lines, a rule
    of 78 '-', and its licence texts. A key it doesn't know is skipped. */
inline Notices parse(const juce::String& file)
{
    const auto rule    = juce::String::repeatedString("=", 78);
    const auto divider = juce::String::repeatedString("-", 78);

    Notices           result;
    juce::StringArray body;
    enum class Part { preamble, header, text } part = Part::preamble;

    const auto finish = [&]
    {
        const auto text = body.joinIntoString("\n").trim();
        if (part == Part::preamble)
            result.preamble = text;
        else if (! result.entries.empty())
            result.entries.back().text = text;
        body.clear();
    };

    for (const auto& line : juce::StringArray::fromLines(file))
    {
        if (line == rule)
        {
            finish();
            result.entries.emplace_back();
            part = Part::header;
            continue;
        }
        if (part == Part::header)
        {
            if (line == divider)
            {
                part = Part::text;
                continue;
            }
            auto&      entry = result.entries.back();
            const auto key   = line.upToFirstOccurrenceOf(":", false, false).trim();
            const auto value = line.fromFirstOccurrenceOf(":", false, false).trim();
            if (key == "Name")           entry.name     = value;
            else if (key == "Version")   entry.version  = value;
            else if (key == "Licence")   entry.licence  = value;
            else if (key == "Used for")  entry.usedFor  = value;
            else if (key == "Home page") entry.homePage = value;
            continue;
        }
        body.add(line);
    }
    finish();
    return result;
}

/** This build's notices, embedded in it (cmake/notices.cmake). Defined in
    ThirdPartyNotices.cpp, which only a target linking soundsplice_notices
    compiles. */
const Notices& thisBuild();
} // namespace soundsplice::notices
