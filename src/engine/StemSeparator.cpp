#include "engine/StemSeparator.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>

#if SOUNDSPLICE_ONNXRUNTIME
 // The API comes from the library the app opens itself, not from linking it.
 #define ORT_API_MANUAL_INIT
 #include <onnxruntime_cxx_api.h>
#endif

namespace soundsplice::engine
{
#if SOUNDSPLICE_ONNXRUNTIME
namespace
{
    /** Beside the executable, or in a Mac bundle's Frameworks, where
        cmake/onnxruntime.cmake puts it. */
    juce::File runtimeLibrary()
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
       #if JUCE_MAC
        const auto inBundle = folder.getSiblingFile("Frameworks").getChildFile(SOUNDSPLICE_ONNXRUNTIME_LIBRARY);
        if (inBundle.existsAsFile())
            return inBundle;
       #endif
        return folder.getChildFile(SOUNDSPLICE_ONNXRUNTIME_LIBRARY);
    }

    /** ONNX Runtime, opened once, the first time it's wanted, and kept: the
        environment is destroyed before the library is closed. */
    struct Runtime
    {
        juce::DynamicLibrary      library;
        std::string               problem;
        std::unique_ptr<Ort::Env> env;

        Runtime()
        {
            const auto file = runtimeLibrary();
            const auto name = file.getFileName().toStdString();
            if (! file.existsAsFile())
            {
                problem = "ONNX Runtime isn't installed beside SoundSplice (" + name + " is missing) - reinstall the app";
                return;
            }
            if (! library.open(file.getFullPathName()))
            {
                problem = "Could not open ONNX Runtime (" + name + ")";
                return;
            }
            using GetApiBase = const OrtApiBase*(ORT_API_CALL*)();
            const auto getApiBase = reinterpret_cast<GetApiBase>(library.getFunction("OrtGetApiBase"));
            if (getApiBase == nullptr)
            {
                problem = name + " isn't ONNX Runtime";
                return;
            }
            const OrtApi* api = getApiBase()->GetApi(ORT_API_VERSION);
            if (api == nullptr)
            {
                problem = std::string("ONNX Runtime ") + getApiBase()->GetVersionString() + " is older than this SoundSplice needs";
                return;
            }
            Ort::InitApi(api);
            try
            {
                env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "SoundSplice");
            }
            catch (const std::exception& e)
            {
                problem = std::string("ONNX Runtime didn't start: ") + e.what();
            }
        }
    };

    Runtime& runtime()
    {
        static Runtime instance;
        return instance;
    }
}

struct StemSeparator::Session
{
    Ort::Session session { nullptr };
    std::string  inputName, outputName;
    int          segment  = stemsplit::kDefaultSegment;
    std::string  declared; // the stems' names, if the model says
};

StemSeparator::StemSeparator(const juce::File& model, int threads)
{
    if (! model.existsAsFile())
    {
        error_ = "No stem separation model at " + model.getFullPathName().toStdString() + " - choose one in Preferences > Folders";
        return;
    }
    auto& onnx = runtime();
    if (! onnx.problem.empty())
    {
        error_ = onnx.problem;
        return;
    }

    const auto name = model.getFileName().toStdString();
    try
    {
        Ort::SessionOptions options;
        // 0: ONNX Runtime's own choice, a thread per physical core.
        options.SetIntraOpNumThreads(std::max(0, threads));
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

        auto session = std::make_unique<Session>();
       #if JUCE_WINDOWS
        session->session = Ort::Session(*onnx.env, model.getFullPathName().toWideCharPointer(), options);
       #else
        session->session = Ort::Session(*onnx.env, model.getFullPathName().toRawUTF8(), options);
       #endif
        auto& s = session->session;

        const std::string unusable = name + " isn't a stem separation model SoundSplice can use: ";
        if (s.GetInputCount() != 1 || s.GetOutputCount() < 1)
        {
            error_ = unusable + "it should take one input, the mix";
            return;
        }
        // The shape infos are views into the type infos, which must outlive them.
        const auto inputType  = s.GetInputTypeInfo(0);
        const auto outputType = s.GetOutputTypeInfo(0);
        const auto input      = inputType.GetTensorTypeAndShapeInfo();
        const auto output     = outputType.GetTensorTypeAndShapeInfo();
        const auto inShape  = input.GetShape();
        const auto outShape = output.GetShape();
        if (input.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || inShape.size() != 3
            || (inShape[1] > 0 && inShape[1] != 2))
        {
            error_ = unusable + "it should take a stereo mix of 32-bit floats, [1, 2, frames]";
            return;
        }
        if (output.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || outShape.size() != 4)
        {
            error_ = unusable + "it should give stems, [1, stems, 2, frames]";
            return;
        }
        if (inShape[2] > 0)
            session->segment = (int) inShape[2];

        Ort::AllocatorWithDefaultOptions allocator;
        session->inputName  = s.GetInputNameAllocated(0, allocator).get();
        session->outputName = s.GetOutputNameAllocated(0, allocator).get();
        if (auto sources = s.GetModelMetadata().LookupCustomMetadataMapAllocated("sources", allocator))
            session->declared = sources.get();

        session_ = std::move(session);
    }
    catch (const std::exception& e)
    {
        error_ = name + " isn't a model ONNX Runtime can load (" + e.what() + ")";
    }
}

StemSeparator::~StemSeparator() = default;

StemSeparation StemSeparator::separate(const stemsplit::Channels& audio, double sampleRate, std::function<bool(double)> progress,
                                       std::function<bool()> shouldStop)
{
    StemSeparation result;
    if (session_ == nullptr)
    {
        result.error = error_;
        return result;
    }

    auto&      session = *session_;
    const auto memory  = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    // Stopping mid-stretch: ONNX Runtime's terminate flag, set from a
    // watcher while Run works, makes Run give up and throw.
    Ort::RunOptions   runOptions;
    std::atomic<bool> stopped { false }, finished { false };
    std::thread       watcher;
    if (shouldStop)
        watcher = std::thread([&]
        {
            while (! finished.load())
            {
                if (shouldStop())
                {
                    stopped = true;
                    runOptions.SetTerminate();
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
    struct Joiner
    {
        std::atomic<bool>& finished;
        std::thread&       watcher;
        ~Joiner()
        {
            finished = true;
            if (watcher.joinable())
                watcher.join();
        }
    } joiner { finished, watcher };

    const auto run = [&session, &memory, &runOptions](const std::vector<float>& input, std::vector<float>& output,
                                                      std::string& error)
    {
        try
        {
            const std::array<std::int64_t, 3> shape { 1, 2, session.segment };
            auto tensor = Ort::Value::CreateTensor<float>(memory, const_cast<float*>(input.data()), input.size(), shape.data(),
                                                          shape.size());
            const char* inputs[]  = { session.inputName.c_str() };
            const char* outputs[] = { session.outputName.c_str() };
            auto results = session.session.Run(runOptions, inputs, &tensor, 1, outputs, 1);
            const auto  count = results[0].GetTensorTypeAndShapeInfo().GetElementCount();
            const auto* data  = results[0].GetTensorData<float>();
            output.assign(data, data + count);
            return true;
        }
        catch (const std::exception& e)
        {
            error = std::string("The model failed: ") + e.what();
            return false;
        }
    };

    const auto told = [&](double p)
    {
        if (stopped || (shouldStop && shouldStop()))
            return false;
        return ! progress || progress(p);
    };
    auto separated = stemsplit::separate(audio, sampleRate, session.segment, run, told);
    if (! separated.ok)
    {
        result.error = stopped ? std::string("Stopped") : separated.error;
        return result;
    }
    result.names = stemsplit::stemNames((int) separated.stems.size(), session.declared);
    result.stems = std::move(separated.stems);
    result.ok    = true;
    return result;
}

std::string stemSeparationProblem()
{
    return runtime().problem;
}

#else // no ONNX Runtime for this platform

struct StemSeparator::Session
{
};

namespace
{
    constexpr const char* kUnavailable = "Stem separation isn't part of this build: ONNX Runtime has none for this platform";
}

StemSeparator::StemSeparator(const juce::File&, int) : error_(kUnavailable) {}
StemSeparator::~StemSeparator() = default;

StemSeparation StemSeparator::separate(const stemsplit::Channels&, double, std::function<bool(double)>, std::function<bool()>)
{
    StemSeparation result;
    result.error = error_;
    return result;
}

std::string stemSeparationProblem()
{
    return kUnavailable;
}

#endif

} // namespace soundsplice::engine
