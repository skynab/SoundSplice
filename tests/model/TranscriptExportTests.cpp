#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "model/TranscriptExport.h"

using namespace soundsplice::model;
using namespace soundsplice::model::transcriptexport;
using Catch::Matchers::WithinAbs;

namespace
{
    textedit::TrackWord word(const std::string& text, double start, double end)
    {
        textedit::TrackWord w;
        w.text  = text;
        w.start = start;
        w.end   = end;
        return w;
    }

    /** "Hello there. How are you?" then, after a pause, "Fine." */
    std::vector<textedit::TrackWord> talk()
    {
        return { word("Hello", 0.5, 0.8), word("there.", 0.8, 1.2), word("How", 1.3, 1.5), word("are", 1.5, 1.6),
                 word("you?", 1.6, 1.9), word("Fine.", 5.0, 5.4) };
    }
}

TEST_CASE("Timestamps are written as SubRip and WebVTT want them", "[model][transcriptexport]")
{
    CHECK(timestamp(0.0, ',') == "00:00:00,000");
    CHECK(timestamp(3723.4567, ',') == "01:02:03,457");
    CHECK(timestamp(61.5, '.') == "00:01:01.500");
    CHECK(timestamp(-1.0, '.') == "00:00:00.000");
    CHECK(clockTime(65.9) == "[1:05]");
    CHECK(clockTime(3725.0) == "[1:02:05]");
}

TEST_CASE("The format comes from the file's extension", "[model][transcriptexport]")
{
    CHECK(formatForExtension(".srt") == Format::srt);
    CHECK(formatForExtension(".VTT") == Format::vtt);
    CHECK(formatForExtension("txt") == Format::text);
    CHECK(formatForExtension("") == Format::srt);
}

TEST_CASE("Captions break after each sentence and at pauses", "[model][transcriptexport]")
{
    const auto cues = cuesFor(talk());
    REQUIRE(cues.size() == 3);
    CHECK(cues[0].text == "Hello there.");
    CHECK(cues[1].text == "How are you?");
    CHECK(cues[2].text == "Fine.");
    CHECK_THAT(cues[2].start, WithinAbs(5.0, 1e-9));
}

TEST_CASE("A caption stays up long enough to read, unless the next needs the screen", "[model][transcriptexport]")
{
    const auto cues = cuesFor(talk());
    REQUIRE(cues.size() == 3);
    CHECK_THAT(cues[0].end, WithinAbs(1.3, 1e-9)); // cut short by "How"
    CHECK_THAT(cues[1].end, WithinAbs(2.3, 1e-9)); // a second from its start
    CHECK_THAT(cues[2].end, WithinAbs(6.0, 1e-9));
}

TEST_CASE("Long captions wrap onto two lines and split past the limits", "[model][transcriptexport]")
{
    std::vector<textedit::TrackWord> words;
    double t = 0.0;
    for (int i = 0; i < 40; ++i, t += 0.2)
        words.push_back(word("word" + std::to_string(i), t, t + 0.15));

    for (const auto& cue : cuesFor(words))
    {
        CHECK(cue.end - cue.start <= 6.0 + 1e-9);
        int lines = 1;
        size_t lineStart = 0;
        for (size_t i = 0; i <= cue.text.size(); ++i)
            if (i == cue.text.size() || cue.text[i] == '\n')
            {
                CHECK(i - lineStart <= 42);
                lineStart = i + 1;
                if (i < cue.text.size())
                    ++lines;
            }
        CHECK(lines <= 2);
    }
}

TEST_CASE("Wrapping balances two lines at the space nearest the middle", "[model][transcriptexport]")
{
    CHECK(wrapped("short", 42) == "short");
    CHECK(wrapped("the quick brown fox jumps over the lazy dog again", 42) == "the quick brown fox jumps\nover the lazy dog again");
}

TEST_CASE("SubRip and WebVTT files", "[model][transcriptexport]")
{
    std::vector<textedit::TrackWord> words { word("Salt", 0.0, 0.4), word("&", 0.4, 0.5), word("<pepper>.", 0.5, 1.5) };
    CHECK(write(words, Format::srt) == "1\n00:00:00,000 --> 00:00:01,500\nSalt & <pepper>.\n\n");
    CHECK(write(words, Format::vtt) == "WEBVTT\n\n00:00:00.000 --> 00:00:01.500\nSalt &amp; &lt;pepper&gt;.\n\n");
    CHECK(write({}, Format::srt).empty());
}

TEST_CASE("Plain text starts a paragraph at each long pause", "[model][transcriptexport]")
{
    CHECK(plainText(talk(), false) == "Hello there. How are you?\n\nFine.\n");
    CHECK(plainText(talk(), true) == "[0:00] Hello there. How are you?\n\n[0:05] Fine.\n");
    CHECK(plainText({}, true).empty());
}
