#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <engine/SpeakerLayout.h>

using namespace soundsplice::engine;
using Catch::Matchers::WithinAbs;
using S = juce::AudioChannelSet;

namespace
{
    juce::String namesOf(const S& layout) { return speakers::channelNames(layout).joinIntoString(" "); }
}

TEST_CASE("A file that doesn't say has WAV's speakers for its channel count", "[gui][speakers]")
{
    CHECK(namesOf(speakers::defaultLayout(3)) == "L R C");
    CHECK(namesOf(speakers::defaultLayout(4)) == "L R Ls Rs");
    CHECK(namesOf(speakers::defaultLayout(5)) == "L R C Ls Rs");
    CHECK(namesOf(speakers::defaultLayout(6)) == "L R C LFE Ls Rs");
    CHECK(namesOf(speakers::defaultLayout(7)) == "L R C Ls Rs Lss Rss");
    CHECK(namesOf(speakers::defaultLayout(8)) == "L R C LFE Ls Rs Lss Rss");
    CHECK(namesOf(speakers::defaultLayout(10)) == "1 2 3 4 5 6 7 8 9 10");

    // 7.1 as a WAV holds it: every speaker one WAV has a bit for.
    CHECK(speakers::maskFor(speakers::defaultLayout(8)) == 0x63f);
}

TEST_CASE("A WAV channel mask and a layout say the same thing", "[gui][speakers]")
{
    CHECK(speakers::layoutFromMask(0x3f, 6) == S::create5point1());
    CHECK(speakers::maskFor(S::create5point1()) == 0x3f);
    CHECK(speakers::maskFor(speakers::layoutFromMask(0x63f, 8)) == 0x63f);

    // No mask: channels for no speaker, numbered.
    CHECK(speakers::layoutFromMask(0, 6) == S::discreteChannels(6));
    CHECK(speakers::maskFor(S::discreteChannels(6)) == 0);

    // A mask with fewer speakers than channels numbers the rest.
    CHECK(namesOf(speakers::layoutFromMask(0x3, 4)) == "L R 3 4");

    // Speakers WAV has no bit for can't be given one.
    CHECK(speakers::maskFor(S::create7point1()) == 0); // JUCE's own, with rear surrounds
}

TEST_CASE("A layout of the wrong size gives way to the default", "[gui][speakers]")
{
    CHECK(speakers::layoutFor(S::create5point1(), 6) == S::create5point1());
    CHECK(speakers::layoutFor(S::create5point1(), 4) == S::quadraphonic());
    CHECK(speakers::layoutFor({}, 6) == S::create5point1());
}

TEST_CASE("Speakers fold down to stereo as ITU-R BS.775 has it", "[gui][speakers]")
{
    const auto gains = speakers::stereoFoldDown(S::create5point1());
    REQUIRE(gains.size() == 6);

    const auto check = [&gains](int channel, float left, float right)
    {
        INFO("channel " << channel);
        CHECK_THAT(gains[(size_t) channel].left, WithinAbs(left, 1e-6));
        CHECK_THAT(gains[(size_t) channel].right, WithinAbs(right, 1e-6));
    };
    const float half = std::sqrt(0.5f);
    check(0, 1.0f, 0.0f);  // L
    check(1, 0.0f, 1.0f);  // R
    check(2, half, half);  // C, -3 dB each side
    check(3, 0.0f, 0.0f);  // LFE, left out
    check(4, half, 0.0f);  // Ls
    check(5, 0.0f, half);  // Rs
}

TEST_CASE("Numbered channels take turns left and right", "[gui][speakers]")
{
    const auto four = speakers::stereoFoldDown(S::discreteChannels(4));
    REQUIRE(four.size() == 4);
    const float half = std::sqrt(0.5f);
    CHECK_THAT(four[0].left, WithinAbs(half, 1e-6));
    CHECK(four[0].right == 0.0f);
    CHECK(four[1].left == 0.0f);
    CHECK_THAT(four[1].right, WithinAbs(half, 1e-6));
    CHECK_THAT(four[2].left, WithinAbs(half, 1e-6));
    CHECK_THAT(four[3].right, WithinAbs(half, 1e-6));

    // Three: two on the left, one on its own on the right.
    const auto three = speakers::stereoFoldDown(S::discreteChannels(3));
    CHECK_THAT(three[0].left, WithinAbs(half, 1e-6));
    CHECK_THAT(three[1].right, WithinAbs(1.0, 1e-6));
    CHECK_THAT(three[2].left, WithinAbs(half, 1e-6));
}

TEST_CASE("Folding a 5.1 buffer to stereo hears the centre on both sides, and not the LFE", "[gui][speakers]")
{
    juce::AudioBuffer<float> six(6, 4);
    six.clear();
    for (int i = 0; i < 4; ++i)
    {
        six.setSample(2, i, 1.0f); // centre
        six.setSample(3, i, 1.0f); // LFE
        six.setSample(4, i, 0.5f); // left surround
    }

    const auto stereo = speakers::foldToStereo(six, S::create5point1());
    REQUIRE(stereo.getNumChannels() == 2);
    REQUIRE(stereo.getNumSamples() == 4);
    const float half = std::sqrt(0.5f);
    CHECK_THAT(stereo.getSample(0, 1), WithinAbs(half + 0.5f * half, 1e-6));
    CHECK_THAT(stereo.getSample(1, 1), WithinAbs(half, 1e-6));

    // One or two channels are left as they are.
    juce::AudioBuffer<float> two(2, 3);
    two.clear();
    two.setSample(1, 0, 0.25f);
    const auto same = speakers::foldToStereo(two, {});
    REQUIRE(same.getNumChannels() == 2);
    CHECK(same.getSample(1, 0) == 0.25f);
}
