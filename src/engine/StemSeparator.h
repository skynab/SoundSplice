#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "engine/StemSplit.h"

namespace soundsplice::engine
{
/**
    Music source separation on this computer: a song into its drums, bass,
    vocals and the rest, by a Demucs-type network (HTDemucs) exported to
    ONNX and run by ONNX Runtime on the CPU. Nothing leaves the machine.

    The model is a .onnx file the user downloaded (Preferences > Folders):
    one that takes a stereo stretch at 44.1 kHz, [1, 2, frames], and gives
    every stem's, [1, stems, 2, frames], with its STFT inside it. ONNX
    Runtime is a library beside the app (cmake/onnxruntime.cmake), opened
    the first time it's needed, so the app runs without it and says why
    separation can't. Implemented in StemSeparator.cpp, the only file that
    sees ONNX Runtime's headers; the cutting up and putting back together is
    engine/StemSplit.h.
*/
struct StemSeparation
{
    bool                            ok = false;
    std::string                     error;
    std::vector<std::string>        names; // one per stem, in order: "Drums", "Bass", "Other", "Vocals"
    std::vector<stemsplit::Channels> stems; // each the input's length, rate and channel count
};

class StemSeparator
{
public:
    /** Loads @p model, which takes a second or two; error() says why not.
        It runs on @p threads, or for 0 on as many as the CPU has cores, as
        ONNX Runtime chooses (hyperthreads only slow it down). */
    explicit StemSeparator(const juce::File& model, int threads = 0);
    ~StemSeparator();

    bool               ok() const noexcept { return session_ != nullptr; }
    const std::string& error() const noexcept { return error_; }

    /** Separates @p audio (planar, at @p sampleRate). @p progress is told
        0-1 as it goes and returns false to stop, which leaves it not ok.
        @p shouldStop is asked from a thread of its own every few
        hundredths of a second, and when it says so stops the network in
        the middle of a stretch - each takes seconds - rather than after. */
    StemSeparation separate(const stemsplit::Channels& audio, double sampleRate, std::function<bool(double)> progress = {},
                            std::function<bool()> shouldStop = {});

    /** Each block's stems, in order, with what each stem is. False to stop. */
    using StemSink = std::function<bool(const std::vector<std::string>& names, const std::vector<stemsplit::Channels>& block)>;

    /** The same, for @p frames of @p channels read from @p source and given
        to @p sink a block at a time (stemsplit::separateStream): a file of
        any length in the memory of about a minute and a half of it, with
        the same stems as separating it whole. The result has the names and
        no stems. */
    StemSeparation separate(const stemsplit::Source& source, std::int64_t frames, int channels, double sampleRate,
                            const StemSink& sink, std::function<bool(double)> progress = {},
                            std::function<bool()> shouldStop = {});

private:
    struct Session;
    std::unique_ptr<Session> session_;
    std::string              error_;
};

/** Why stem separation can't run here - ONNX Runtime isn't beside the app,
    or this build has none - or empty when it can. */
std::string stemSeparationProblem();

/** Where a model comes from, to open in a browser: HTDemucs exported to
    ONNX with its STFT inside. */
inline constexpr const char* kStemModelsUrl = "https://huggingface.co/StemSplitio/htdemucs-onnx/tree/main";

} // namespace soundsplice::engine
