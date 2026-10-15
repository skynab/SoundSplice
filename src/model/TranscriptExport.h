#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "model/TextEdit.h"

namespace soundsplice::model::transcriptexport
{
/**
    A track's transcript written out as captions (SubRip .srt, WebVTT .vtt)
    or as plain text for show notes.

    Captions follow the usual broadcast limits: at most two lines of 42
    characters and six seconds on screen, a new caption after each sentence
    and at each pause, and every caption up for long enough to read unless
    the next one needs the screen. Times are the timeline's, so they line up
    with an export of the mix from its start.
*/
struct Cue
{
    double      start = 0.0, end = 0.0; // seconds
    std::string text;                   // lines joined by '\n'
};

struct CueLimits
{
    int    lineChars    = 42;
    int    lines        = 2;
    double maxSeconds   = 6.0;
    double pauseSeconds = 0.75; // a gap this long starts a new caption
    double minSeconds   = 1.0;  // shown at least this long, if the next allows
};

enum class Format
{
    srt,
    vtt,
    text,
};

/** The format a file name asks for by its extension; SubRip if it names none
    of them. */
inline Format formatForExtension(std::string extension)
{
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return (char) std::tolower(c); });
    if (! extension.empty() && extension.front() == '.')
        extension.erase(0, 1);
    if (extension == "vtt")
        return Format::vtt;
    if (extension == "txt")
        return Format::text;
    return Format::srt;
}

/** True if @p word ends a sentence ("shop." "really?" "go!\""). */
inline bool endsSentence(const std::string& word)
{
    for (auto it = word.rbegin(); it != word.rend(); ++it)
    {
        if (*it == '"' || *it == '\'' || *it == ')')
            continue;
        return *it == '.' || *it == '?' || *it == '!';
    }
    return false;
}

/** @p text broken into lines of at most @p lineChars at spaces, as evenly as
    it'll go over the fewest lines; a word longer than a line gets one of its
    own. */
inline std::string wrapped(const std::string& text, int lineChars)
{
    if ((int) text.size() <= lineChars)
        return text;

    // Two lines is the common case: break at the space nearest the middle
    // that leaves both short enough.
    size_t best = std::string::npos;
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == ' ' && (int) i <= lineChars && (int) (text.size() - i - 1) <= lineChars)
            if (best == std::string::npos
                || std::abs((double) i - text.size() / 2.0) < std::abs((double) best - text.size() / 2.0))
                best = i;
    if (best != std::string::npos)
        return text.substr(0, best) + "\n" + text.substr(best + 1);

    // Otherwise fill each line greedily.
    std::string out, line;
    size_t      pos = 0;
    while (pos < text.size())
    {
        auto space = text.find(' ', pos);
        if (space == std::string::npos)
            space = text.size();
        const auto word = text.substr(pos, space - pos);
        if (! line.empty() && (int) (line.size() + 1 + word.size()) > lineChars)
        {
            out += (out.empty() ? "" : "\n") + line;
            line.clear();
        }
        line += (line.empty() ? "" : " ") + word;
        pos = space + 1;
    }
    if (! line.empty())
        out += (out.empty() ? "" : "\n") + line;
    return out;
}

/** @p words (in time order) grouped into captions within @p limits. */
inline std::vector<Cue> cuesFor(const std::vector<textedit::TrackWord>& words, const CueLimits& limits = {})
{
    std::vector<Cue> cues;
    const int   maxChars = limits.lineChars * std::max(1, limits.lines);
    Cue         current;
    bool        open = false;
    std::string lastWord;

    auto close = [&]
    {
        if (open)
            cues.push_back(current);
        open = false;
    };

    for (const auto& word : words)
    {
        if (word.text.empty())
            continue;
        if (open)
        {
            const bool tooLong  = (int) (current.text.size() + 1 + word.text.size()) > maxChars;
            const bool tooSlow  = word.end - current.start > limits.maxSeconds;
            const bool paused   = word.start - current.end >= limits.pauseSeconds;
            const bool sentence = endsSentence(lastWord);
            if (tooLong || tooSlow || paused || sentence)
                close();
        }
        if (! open)
        {
            current = { word.start, word.end, word.text };
            open    = true;
        }
        else
        {
            current.text += " " + word.text;
            current.end = std::max(current.end, word.end);
        }
        lastWord = word.text;
    }
    close();

    // Long enough to read, without running into the next caption.
    for (size_t i = 0; i < cues.size(); ++i)
    {
        auto& cue = cues[i];
        double end = std::max(cue.end, cue.start + limits.minSeconds);
        if (i + 1 < cues.size())
            end = std::max(cue.end, std::min(end, cues[i + 1].start));
        cue.end  = end;
        cue.text = wrapped(cue.text, limits.lineChars);
    }
    return cues;
}

/** "01:02:03,456" (SubRip) or "01:02:03.456" (WebVTT). */
inline std::string timestamp(double seconds, char separator)
{
    const auto ms    = (long long) std::llround(std::max(0.0, seconds) * 1000.0);
    char       buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%02lld:%02lld:%02lld%c%03lld", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60,
                  separator, ms % 1000);
    return buffer;
}

inline std::string srt(const std::vector<Cue>& cues)
{
    std::string out;
    for (size_t i = 0; i < cues.size(); ++i)
        out += std::to_string(i + 1) + "\n" + timestamp(cues[i].start, ',') + " --> " + timestamp(cues[i].end, ',') + "\n"
             + cues[i].text + "\n\n";
    return out;
}

/** WebVTT reads "<" and "&" as markup, so they're escaped. */
inline std::string vtt(const std::vector<Cue>& cues)
{
    std::string out = "WEBVTT\n\n";
    for (const auto& cue : cues)
    {
        std::string text;
        for (const char c : cue.text)
            text += c == '&' ? std::string("&amp;") : c == '<' ? std::string("&lt;") : c == '>' ? std::string("&gt;") : std::string(1, c);
        out += timestamp(cue.start, '.') + " --> " + timestamp(cue.end, '.') + "\n" + text + "\n\n";
    }
    return out;
}

/** "[1:05]", or "[1:02:05]" past an hour. */
inline std::string clockTime(double seconds)
{
    const auto s = (long long) std::floor(std::max(0.0, seconds));
    char       buffer[32];
    if (s >= 3600)
        std::snprintf(buffer, sizeof(buffer), "[%lld:%02lld:%02lld]", s / 3600, s / 60 % 60, s % 60);
    else
        std::snprintf(buffer, sizeof(buffer), "[%lld:%02lld]", s / 60, s % 60);
    return buffer;
}

/** The words as running text, a new paragraph at each pause of
    @p paragraphSeconds or more, each one opened by its time if
    @p timestamps. */
inline std::string plainText(const std::vector<textedit::TrackWord>& words, bool timestamps, double paragraphSeconds = 2.0)
{
    std::string out, paragraph;
    double      lastEnd = 0.0;
    auto        finish  = [&]
    {
        if (! paragraph.empty())
            out += paragraph + "\n\n";
        paragraph.clear();
    };

    for (const auto& word : words)
    {
        if (word.text.empty())
            continue;
        if (! paragraph.empty() && word.start - lastEnd >= paragraphSeconds)
            finish();
        if (paragraph.empty())
            paragraph = timestamps ? clockTime(word.start) + " " + word.text : word.text;
        else
            paragraph += " " + word.text;
        lastEnd = word.end;
    }
    finish();
    if (! out.empty())
        out.pop_back(); // one newline at the end, not a blank line
    return out;
}

/** The file's contents for @p format. Plain text is timestamped. */
inline std::string write(const std::vector<textedit::TrackWord>& words, Format format, const CueLimits& limits = {})
{
    switch (format)
    {
        case Format::vtt:  return vtt(cuesFor(words, limits));
        case Format::text: return plainText(words, true);
        case Format::srt:
        default:           return srt(cuesFor(words, limits));
    }
}

} // namespace soundsplice::model::transcriptexport
