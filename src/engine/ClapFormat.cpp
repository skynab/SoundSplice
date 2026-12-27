#include "engine/ClapFormat.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <clap/clap.h>

// Editors need the GUI hosting module, which the headless tools don't link.
#if defined(JUCE_MODULE_AVAILABLE_juce_audio_processors) && defined(JUCE_MODULE_AVAILABLE_juce_gui_extra)
 #include <juce_gui_extra/juce_gui_extra.h>
 #define SOUNDSPLICE_CLAP_GUI 1
#else
 #define SOUNDSPLICE_CLAP_GUI 0
#endif

#if SOUNDSPLICE_CLAP_GUI && JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#elif SOUNDSPLICE_CLAP_GUI && JUCE_MAC
 #include <CoreGraphics/CoreGraphics.h>
 #include <objc/message.h>
 #include <objc/runtime.h>
#endif

namespace soundsplice::engine
{
namespace
{
    // Whether this thread is the one processing audio, for clap.thread-check.
    thread_local bool onAudioThread = false;

    struct AudioThreadScope
    {
        bool was = onAudioThread;
        AudioThreadScope() { onAudioThread = true; }
        ~AudioThreadScope() { onAudioThread = was; }
    };

    bool isMessageThread()
    {
        auto* mm = juce::MessageManager::getInstanceWithoutCreating();
        return mm != nullptr && mm->isThisTheMessageThread();
    }

    // ---- identifiers -------------------------------------------------------

    juce::String idOf(const juce::String& identifier)
    {
        const auto file = ClapPluginFormat::fileOf(identifier);
        return file.length() < identifier.length() ? identifier.substring(file.length() + 1) : juce::String();
    }

    // ---- a loaded .clap ------------------------------------------------------

    /** A .clap's binary: the file itself, or a Mac bundle's executable, as
        its Info.plist names it (or the bundle's own name, failing that). */
    juce::File binaryOf(const juce::File& clap)
    {
       #if JUCE_MAC
        if (clap.isDirectory())
        {
            const auto macos = clap.getChildFile("Contents").getChildFile("MacOS");
            if (auto plist = juce::parseXML(clap.getChildFile("Contents").getChildFile("Info.plist")))
                if (auto* dict = plist->getChildByName("dict"))
                    for (auto* key = dict->getFirstChildElement(); key != nullptr; key = key->getNextElement())
                        if (key->hasTagName("key") && key->getAllSubText().trim() == "CFBundleExecutable")
                            if (auto* value = key->getNextElement(); value != nullptr && value->hasTagName("string"))
                                if (const auto named = macos.getChildFile(value->getAllSubText().trim()); named.existsAsFile())
                                    return named;
            if (const auto named = macos.getChildFile(clap.getFileNameWithoutExtension()); named.existsAsFile())
                return named;
            const auto files = macos.findChildFiles(juce::File::findFiles, false);
            return files.isEmpty() ? clap : files.getFirst();
        }
       #endif
        return clap;
    }

    /** A .clap, loaded and its entry initialised, for as long as anything
        made from it lives: shared by every plugin from the same file. */
    class ClapModule
    {
    public:
        static std::shared_ptr<ClapModule> open(const juce::String& path, juce::String& error)
        {
            static std::mutex                                        lock;
            static std::map<juce::String, std::weak_ptr<ClapModule>> loaded;
            const std::lock_guard<std::mutex>                        hold(lock);

            if (auto existing = loaded[path].lock())
                return existing;

            auto module = std::shared_ptr<ClapModule>(new ClapModule());
            if (! module->library_.open(binaryOf(juce::File(path)).getFullPathName()))
            {
                error = "couldn't load " + path;
                return nullptr;
            }
            module->entry_ = static_cast<const clap_plugin_entry_t*>(module->library_.getFunction("clap_entry"));
            if (module->entry_ == nullptr || ! clap_version_is_compatible(module->entry_->clap_version))
            {
                error = path + " isn't a CLAP plugin this host can load";
                module->entry_ = nullptr;
                return nullptr;
            }
            if (! module->entry_->init(path.toRawUTF8()))
            {
                error = path + " wouldn't initialise";
                module->entry_ = nullptr;
                return nullptr;
            }
            module->factory_ = static_cast<const clap_plugin_factory_t*>(module->entry_->get_factory(CLAP_PLUGIN_FACTORY_ID));
            if (module->factory_ == nullptr)
            {
                error = path + " has no plugin factory";
                return nullptr;
            }
            loaded[path] = module;
            return module;
        }

        ~ClapModule()
        {
            if (entry_ != nullptr)
                entry_->deinit();
        }

        const clap_plugin_factory_t* factory() const noexcept { return factory_; }

        /** The descriptor of plugin @p id, or the first for an empty one. */
        const clap_plugin_descriptor_t* descriptor(const juce::String& id) const
        {
            if (factory_ == nullptr)
                return nullptr;
            for (uint32_t i = 0; i < factory_->get_plugin_count(factory_); ++i)
                if (const auto* d = factory_->get_plugin_descriptor(factory_, i))
                    if (id.isEmpty() || id == juce::String::fromUTF8(d->id))
                        return d;
            return nullptr;
        }

    private:
        ClapModule() = default;

        juce::DynamicLibrary             library_;
        const clap_plugin_entry_t*       entry_   = nullptr;
        const clap_plugin_factory_t*     factory_ = nullptr;
    };

    class ClapInstance;

    // ---- the host a plugin sees ------------------------------------------------

    /** What a plugin's clap_host points at: the plugin, its instance once it
        has one, its timers and file descriptors. Callbacks that run later on
        the message thread hold its alive flag, and do nothing once it's gone. */
    struct Bridge
    {
        clap_host_t                         host {};
        const clap_plugin_t*                plugin = nullptr;
        ClapInstance*                       owner  = nullptr;
        juce::String                        name;
        std::shared_ptr<std::atomic<bool>>  alive = std::make_shared<std::atomic<bool>>(true);

        struct PluginTimer final : juce::Timer
        {
            Bridge* bridge = nullptr;
            clap_id id     = 0;
            void    timerCallback() override;
        };
        std::map<clap_id, std::unique_ptr<PluginTimer>> timers;
        clap_id                                         nextTimer = 1;
        std::vector<int>                                fds;

        Bridge();
        ~Bridge();

        static Bridge& of(const clap_host_t* host) { return *static_cast<Bridge*>(host->host_data); }

        /** Runs @p call on the message thread later, if this is still there. */
        void later(std::function<void(Bridge&)> call)
        {
            auto flag = alive;
            juce::MessageManager::callAsync([this, flag, call = std::move(call)]
            {
                if (flag->load())
                    call(*this);
            });
        }

        template <typename Ext>
        const Ext* extension(const char* id) const
        {
            return plugin != nullptr ? static_cast<const Ext*>(plugin->get_extension(plugin, id)) : nullptr;
        }
    };

    const void* CLAP_ABI hostExtension(const clap_host_t* host, const char* id);
    void CLAP_ABI        hostRequestRestart(const clap_host_t* host);
    void CLAP_ABI        hostRequestProcess(const clap_host_t*) {}
    void CLAP_ABI        hostRequestCallback(const clap_host_t* host)
    {
        Bridge::of(host).later([](Bridge& bridge)
        {
            if (bridge.plugin != nullptr)
                bridge.plugin->on_main_thread(bridge.plugin);
        });
    }

    Bridge::Bridge()
    {
        host.clap_version     = CLAP_VERSION;
        host.host_data        = this;
        host.name             = "SoundSplice";
        host.vendor           = "SoundSplice";
        host.url              = "https://github.com/skynab/SoundSplice";
        host.version          = "1.0";
        host.get_extension    = hostExtension;
        host.request_restart  = hostRequestRestart;
        host.request_process  = hostRequestProcess;
        host.request_callback = hostRequestCallback;
    }

    Bridge::~Bridge()
    {
        alive->store(false);
        timers.clear();
       #if JUCE_LINUX || JUCE_BSD
        for (const int fd : fds)
            juce::LinuxEventLoop::unregisterFdCallback(fd);
       #endif
    }

    void Bridge::PluginTimer::timerCallback()
    {
        if (const auto* support = bridge->extension<clap_plugin_timer_support_t>(CLAP_EXT_TIMER_SUPPORT))
            support->on_timer(bridge->plugin, id);
    }

    // clap.log: a plugin's warnings and worse go to the app's log.
    const clap_host_log_t kLog {
        [](const clap_host_t* host, clap_log_severity severity, const char* message)
        {
            if (severity >= CLAP_LOG_WARNING && message != nullptr)
                juce::Logger::writeToLog("CLAP " + Bridge::of(host).name + ": " + juce::String::fromUTF8(message));
        }
    };

    const clap_host_thread_check_t kThreadCheck {
        [](const clap_host_t*) { return isMessageThread(); },
        [](const clap_host_t*) { return onAudioThread; },
    };

    const clap_host_state_t kState { [](const clap_host_t*) {} };
    const clap_host_tail_t  kTail { [](const clap_host_t*) {} };
    const clap_host_audio_ports_t kAudioPorts {
        [](const clap_host_t*, uint32_t) { return false; },
        [](const clap_host_t*, uint32_t) {},
    };

    const clap_host_timer_support_t kTimers {
        [](const clap_host_t* host, uint32_t periodMs, clap_id* timerId)
        {
            auto& bridge = Bridge::of(host);
            if (! isMessageThread() || timerId == nullptr)
                return false;
            auto timer    = std::make_unique<Bridge::PluginTimer>();
            timer->bridge = &bridge;
            timer->id     = bridge.nextTimer++;
            timer->startTimer((int) juce::jlimit(1u, 60000u, periodMs));
            *timerId = timer->id;
            bridge.timers[timer->id] = std::move(timer);
            return true;
        },
        [](const clap_host_t* host, clap_id timerId)
        {
            return Bridge::of(host).timers.erase(timerId) > 0;
        },
    };

   #if JUCE_LINUX || JUCE_BSD
    // clap.posix-fd-support: a plugin's descriptors watched by JUCE's own
    // event loop, which a Linux GUI's connection to its display needs.
    bool CLAP_ABI registerFd(const clap_host_t* host, int fd, clap_posix_fd_flags_t flags)
    {
        auto& bridge = Bridge::of(host);
        auto  flag   = bridge.alive;
        auto* raw    = &bridge;
        short events = 0;
        if (flags & CLAP_POSIX_FD_READ) events |= 0x001;  // POLLIN
        if (flags & CLAP_POSIX_FD_WRITE) events |= 0x004; // POLLOUT
        juce::LinuxEventLoop::registerFdCallback(fd, [raw, flag](int which)
        {
            if (! flag->load())
                return;
            if (const auto* support = raw->extension<clap_plugin_posix_fd_support_t>(CLAP_EXT_POSIX_FD_SUPPORT))
                support->on_fd(raw->plugin, which, CLAP_POSIX_FD_READ);
        }, events != 0 ? events : (short) 0x001);
        if (std::find(bridge.fds.begin(), bridge.fds.end(), fd) == bridge.fds.end())
            bridge.fds.push_back(fd);
        return true;
    }

    const clap_host_posix_fd_support_t kFds {
        registerFd,
        [](const clap_host_t* host, int fd, clap_posix_fd_flags_t flags)
        {
            juce::LinuxEventLoop::unregisterFdCallback(fd);
            return registerFd(host, fd, flags);
        },
        [](const clap_host_t* host, int fd)
        {
            auto& fds = Bridge::of(host).fds;
            juce::LinuxEventLoop::unregisterFdCallback(fd);
            fds.erase(std::remove(fds.begin(), fds.end(), fd), fds.end());
            return true;
        },
    };
   #endif

    // ---- parameters --------------------------------------------------------

    class ClapParameter final : public juce::AudioPluginInstance::HostedParameter
    {
    public:
        ClapParameter(const clap_plugin_t* plugin, const clap_plugin_params_t* params, const clap_param_info_t& info,
                      double value, std::atomic<bool>& anyDirty)
            : plugin_(plugin), params_(params), info_(info), value_(value), anyDirty_(anyDirty)
        {
        }

        clap_id id() const noexcept { return info_.id; }
        void*   cookie() const noexcept { return info_.cookie; }

        double plain() const noexcept { return value_.load(std::memory_order_relaxed); }

        /** The plugin's own value, as it changed it: no event goes back. */
        void setFromPlugin(double value) noexcept { value_.store(value, std::memory_order_relaxed); }

        /** Takes a change waiting to go to the plugin, if there is one. */
        bool takeChange(double& value) noexcept
        {
            if (! dirty_.exchange(false, std::memory_order_acq_rel))
                return false;
            value = plain();
            return true;
        }

        float getValue() const override { return normalised(plain()); }

        void setValue(float newValue) override
        {
            value_.store(denormalised(newValue), std::memory_order_relaxed);
            dirty_.store(true, std::memory_order_release);
            anyDirty_.store(true, std::memory_order_release);
        }

        float getDefaultValue() const override { return normalised(info_.default_value); }

        juce::String getName(int maximumStringLength) const override
        {
            return juce::String::fromUTF8(info_.name).substring(0, maximumStringLength);
        }

        juce::String getLabel() const override { return {}; }

        juce::String getText(float normalisedValue, int maximumStringLength) const override
        {
            // The value now as it is, not as it comes back from a float of
            // 0 to 1 (-60 + 0.8333333 * 72 isn't quite 0 dB).
            const double value = normalisedValue == getValue() ? plain() : denormalised(normalisedValue);
            char         text[256] {};
            if (params_->value_to_text != nullptr && isMessageThread()
                && params_->value_to_text(plugin_, info_.id, value, text, sizeof text))
                return juce::String::fromUTF8(text).substring(0, maximumStringLength);
            return juce::String(value, 2).substring(0, maximumStringLength);
        }

        float getValueForText(const juce::String& text) const override
        {
            double value = 0.0;
            if (params_->text_to_value != nullptr && isMessageThread()
                && params_->text_to_value(plugin_, info_.id, text.toRawUTF8(), &value))
                return normalised(value);
            return normalised(text.getDoubleValue());
        }

        int getNumSteps() const override
        {
            if (stepped())
                return juce::jmax(2, (int) std::lround(info_.max_value - info_.min_value) + 1);
            return juce::AudioProcessor::getDefaultNumParameterSteps();
        }

        bool isDiscrete() const override { return stepped(); }
        bool isAutomatable() const override { return (info_.flags & CLAP_PARAM_IS_AUTOMATABLE) != 0 && ! readOnly(); }
        bool isMetaParameter() const override { return false; }
        juce::String getParameterID() const override { return juce::String((juce::uint32) info_.id); }

        bool readOnly() const noexcept { return (info_.flags & CLAP_PARAM_IS_READONLY) != 0; }

    private:
        bool stepped() const noexcept { return (info_.flags & CLAP_PARAM_IS_STEPPED) != 0; }

        float normalised(double plainValue) const noexcept
        {
            const double span = info_.max_value - info_.min_value;
            return span > 0.0 ? (float) juce::jlimit(0.0, 1.0, (plainValue - info_.min_value) / span) : 0.0f;
        }

        double denormalised(float normalisedValue) const noexcept
        {
            double v = info_.min_value + juce::jlimit(0.0f, 1.0f, normalisedValue) * (info_.max_value - info_.min_value);
            return stepped() ? std::round(v) : v;
        }

        const clap_plugin_t*        plugin_;
        const clap_plugin_params_t* params_;
        clap_param_info_t           info_;
        std::atomic<double>         value_;
        std::atomic<bool>           dirty_ { false };
        std::atomic<bool>&          anyDirty_;
    };

    // ---- streams for clap.state ---------------------------------------------------

    struct OutStream
    {
        clap_ostream_t           stream {};
        juce::MemoryOutputStream out;

        OutStream()
        {
            stream.ctx   = this;
            stream.write = [](const clap_ostream_t* s, const void* buffer, uint64_t size) -> int64_t
            {
                auto* self = static_cast<OutStream*>(s->ctx);
                return self->out.write(buffer, (size_t) size) ? (int64_t) size : -1;
            };
        }
    };

    struct InStream
    {
        clap_istream_t      stream {};
        const std::uint8_t* data = nullptr;
        size_t              size = 0, at = 0;

        InStream(const void* bytes, size_t count) : data(static_cast<const std::uint8_t*>(bytes)), size(count)
        {
            stream.ctx  = this;
            stream.read = [](const clap_istream_t* s, void* buffer, uint64_t wanted) -> int64_t
            {
                auto*        self = static_cast<InStream*>(s->ctx);
                const size_t n    = (size_t) std::min<uint64_t>(wanted, self->size - self->at);
                std::memcpy(buffer, self->data + self->at, n);
                self->at += n;
                return (int64_t) n;
            };
        }
    };

    // ---- a plugin's ports ---------------------------------------------------------

    struct Ports
    {
        std::vector<uint32_t> inputs, outputs; // channels each port has, the main first
    };

    Ports portsOf(const clap_plugin_t* plugin)
    {
        Ports ports;
        const auto* ext = static_cast<const clap_plugin_audio_ports_t*>(plugin->get_extension(plugin, CLAP_EXT_AUDIO_PORTS));
        if (ext == nullptr)
            return ports;
        for (const bool input : { true, false })
        {
            auto& into = input ? ports.inputs : ports.outputs;
            for (uint32_t i = 0; i < ext->count(plugin, input); ++i)
            {
                clap_audio_port_info_t info {};
                if (! ext->get(plugin, i, input, &info))
                    continue;
                if ((info.flags & CLAP_AUDIO_PORT_IS_MAIN) != 0)
                    into.insert(into.begin(), info.channel_count);
                else
                    into.push_back(info.channel_count);
            }
        }
        return ports;
    }

    juce::PluginDescription describe(const juce::String& path, const clap_plugin_descriptor_t& d, bool shared,
                                     const Ports& ports)
    {
        juce::PluginDescription description;
        description.name              = juce::String::fromUTF8(d.name);
        description.descriptiveName   = d.description != nullptr && *d.description != 0 ? juce::String::fromUTF8(d.description)
                                                                                       : description.name;
        description.pluginFormatName  = ClapPluginFormat::kName;
        description.manufacturerName  = juce::String::fromUTF8(d.vendor != nullptr ? d.vendor : "");
        description.version           = juce::String::fromUTF8(d.version != nullptr ? d.version : "");
        description.fileOrIdentifier  = path + "#" + juce::String::fromUTF8(d.id);
        description.uniqueId          = juce::String::fromUTF8(d.id).hashCode();
        description.deprecatedUid     = description.uniqueId;
        description.hasSharedContainer = shared;
        description.lastFileModTime    = juce::File(path).getLastModificationTime();
        description.lastInfoUpdateTime = juce::Time::getCurrentTime();
        description.numInputChannels   = ports.inputs.empty() ? 0 : (int) ports.inputs.front();
        description.numOutputChannels  = ports.outputs.empty() ? 0 : (int) ports.outputs.front();
        for (auto* feature = d.features; feature != nullptr && *feature != nullptr; ++feature)
        {
            const auto name = juce::String::fromUTF8(*feature);
            if (name == CLAP_PLUGIN_FEATURE_INSTRUMENT)
                description.isInstrument = true;
            if (description.category.isEmpty() && (name == CLAP_PLUGIN_FEATURE_AUDIO_EFFECT || name == CLAP_PLUGIN_FEATURE_INSTRUMENT
                                                   || name == CLAP_PLUGIN_FEATURE_ANALYZER || name == CLAP_PLUGIN_FEATURE_NOTE_EFFECT))
                description.category = name;
        }
        return description;
    }

    // ---- the instance -----------------------------------------------------------------

    juce::AudioChannelSet setFor(uint32_t channels)
    {
        return channels == 0 ? juce::AudioChannelSet::disabled() : juce::AudioChannelSet::canonicalChannelSet((int) channels);
    }

   #if SOUNDSPLICE_CLAP_GUI
    class ClapEditor;
   #endif

    class ClapInstance final : public juce::AudioPluginInstance
    {
        /** The main ports' channels as JUCE's buses (protected there, so here). */
        static BusesProperties busesFor(const Ports& ports)
        {
            BusesProperties buses;
            if (! ports.inputs.empty() && ports.inputs.front() > 0)
                buses = buses.withInput("Input", setFor(ports.inputs.front()), true);
            if (! ports.outputs.empty() && ports.outputs.front() > 0)
                buses = buses.withOutput("Output", setFor(ports.outputs.front()), true);
            return buses;
        }

    public:
        ClapInstance(std::shared_ptr<ClapModule> module, std::unique_ptr<Bridge> bridge, juce::PluginDescription description,
                     const Ports& ports)
            : AudioPluginInstance(busesFor(ports)), module_(std::move(module)), bridge_(std::move(bridge)),
              description_(std::move(description)), ports_(ports)
        {
            bridge_->owner = this;
            plugin_        = bridge_->plugin;
            params_        = bridge_->extension<clap_plugin_params_t>(CLAP_EXT_PARAMS);
            state_         = bridge_->extension<clap_plugin_state_t>(CLAP_EXT_STATE);
            latency_       = bridge_->extension<clap_plugin_latency_t>(CLAP_EXT_LATENCY);
            tail_          = bridge_->extension<clap_plugin_tail_t>(CLAP_EXT_TAIL);
            gui_           = bridge_->extension<clap_plugin_gui_t>(CLAP_EXT_GUI);

            if (params_ != nullptr)
                for (uint32_t i = 0; i < params_->count(plugin_); ++i)
                {
                    clap_param_info_t info {};
                    if (! params_->get_info(plugin_, i, &info) || (info.flags & CLAP_PARAM_IS_HIDDEN) != 0)
                        continue;
                    double value = info.default_value;
                    params_->get_value(plugin_, info.id, &value);
                    auto parameter = std::make_unique<ClapParameter>(plugin_, params_, info, value, paramsDirty_);
                    byId_[info.id] = parameter.get();
                    parameters_.push_back(parameter.get());
                    addHostedParameter(std::move(parameter));
                }
            events_.resize(parameters_.size());
        }

        ~ClapInstance() override
        {
            stopAndDeactivate();
            // Nothing queued for later runs now; the plugin goes while its
            // host is still there to take its last calls (a timer it stops),
            // then the host, then - module_ - the library, once nothing's
            // left of it.
            bridge_->alive->store(false);
            if (plugin_ != nullptr)
                plugin_->destroy(plugin_);
            bridge_->plugin = nullptr;
            bridge_.reset();
        }

        void fillInPluginDescription(juce::PluginDescription& description) const override { description = description_; }
        const juce::String getName() const override { return description_.name; }

        bool isBusesLayoutSupported(const BusesLayout& layouts) const override
        {
            // Whatever the engine asks: the plugin's own ports are filled
            // from and into it (processChunk).
            return layouts.getMainInputChannels() <= 8 && layouts.getMainOutputChannels() <= 8;
        }

        void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) override
        {
            stopAndDeactivate();
            rate_      = sampleRate;
            maxFrames_ = juce::jmax(1, maximumExpectedSamplesPerBlock);
            activate();
        }

        void releaseResources() override { stopAndDeactivate(); }

        void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const AudioThreadScope audio;
            inProcess_.store(true, std::memory_order_seq_cst);
            if (reactivating_.load(std::memory_order_seq_cst) || ! active_.load(std::memory_order_acquire))
            {
                inProcess_.store(false, std::memory_order_release);
                return; // through as it was
            }
            if (! processing_)
                processing_ = plugin_->start_processing(plugin_);
            if (processing_)
                for (int done = 0; done < buffer.getNumSamples(); done += maxFrames_)
                    processChunk(buffer, done, juce::jmin(maxFrames_, buffer.getNumSamples() - done));
            inProcess_.store(false, std::memory_order_release);
        }

        double getTailLengthSeconds() const override
        {
            if (tail_ == nullptr || rate_ <= 0.0)
                return 0.0;
            const auto samples = tail_->get(plugin_);
            return samples == std::numeric_limits<uint32_t>::max() ? 3600.0 : samples / rate_;
        }

        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }
        bool hasEditor() const override;
        juce::AudioProcessorEditor* createEditor() override;
        int  getNumPrograms() override { return 1; }
        int  getCurrentProgram() override { return 0; }
        void setCurrentProgram(int) override {}
        const juce::String getProgramName(int) override { return {}; }
        void changeProgramName(int, const juce::String&) override {}

        void getStateInformation(juce::MemoryBlock& destination) override
        {
            destination.reset();
            if (state_ == nullptr)
                return;
            OutStream out;
            if (state_->save(plugin_, &out.stream))
                destination = out.out.getMemoryBlock();
        }

        void setStateInformation(const void* data, int size) override
        {
            if (state_ == nullptr || data == nullptr || size <= 0)
                return;
            InStream in(data, (size_t) size);
            if (state_->load(plugin_, &in.stream))
                refreshValues();
        }

        // ---- what the host side calls ----

        /** clap.host restart: deactivated and activated again, on the
            message thread, with the audio thread kept out of it meanwhile. */
        void restart()
        {
            if (! active_.load())
                return;
            reactivating_.store(true, std::memory_order_seq_cst);
            for (int waited = 0; inProcess_.load(std::memory_order_seq_cst) && waited < 500; ++waited)
                juce::Thread::sleep(1);
            stopAndDeactivate();
            activate();
            reactivating_.store(false, std::memory_order_seq_cst);
        }

        /** The plugin's values, read again (after a state's loaded, or it says
            they've changed). */
        void refreshValues()
        {
            if (params_ == nullptr)
                return;
            for (auto* parameter : parameters_)
            {
                double value = 0.0;
                if (params_->get_value(plugin_, parameter->id(), &value))
                    parameter->setFromPlugin(value);
            }
        }

        /** Changes waiting for a plugin that isn't processing, given to it now
            through flush, on the message thread. */
        void flushNow()
        {
            if (params_ == nullptr || params_->flush == nullptr || processing_)
                return;
            int count = 0;
            gatherChanges(count);
            if (count == 0)
                return;
            InEvents in { this, count };
            OutEvents out { this };
            params_->flush(plugin_, &in.list, &out.list);
        }

        const clap_plugin_t*     plugin() const noexcept { return plugin_; }
        const clap_plugin_gui_t* gui() const noexcept { return gui_; }

       #if SOUNDSPLICE_CLAP_GUI
        ClapEditor* editor_ = nullptr;
       #endif

    private:
        // The plugin's input events this chunk: the parameters' changes.
        struct InEvents
        {
            ClapInstance*       self;
            int                 count;
            clap_input_events_t list {};

            InEvents(ClapInstance* owner, int n) : self(owner), count(n)
            {
                list.ctx  = this;
                list.size = [](const clap_input_events_t* l) { return (uint32_t) static_cast<InEvents*>(l->ctx)->count; };
                list.get  = [](const clap_input_events_t* l, uint32_t index) -> const clap_event_header_t*
                {
                    auto* events = static_cast<InEvents*>(l->ctx);
                    return index < (uint32_t) events->count ? &events->self->events_[index].header : nullptr;
                };
            }
        };

        // And what it says back: its own changes to its parameters.
        struct OutEvents
        {
            ClapInstance*        self;
            clap_output_events_t list {};

            explicit OutEvents(ClapInstance* owner) : self(owner)
            {
                list.ctx      = this;
                list.try_push = [](const clap_output_events_t* l, const clap_event_header_t* event)
                {
                    auto* self = static_cast<OutEvents*>(l->ctx)->self;
                    if (event != nullptr && event->space_id == CLAP_CORE_EVENT_SPACE_ID && event->type == CLAP_EVENT_PARAM_VALUE)
                    {
                        const auto* change = reinterpret_cast<const clap_event_param_value_t*>(event);
                        if (const auto it = self->byId_.find(change->param_id); it != self->byId_.end())
                            it->second->setFromPlugin(change->value);
                    }
                    return true;
                };
            }
        };

        void activate()
        {
            if (rate_ <= 0.0 || plugin_ == nullptr)
                return;
            if (plugin_->activate(plugin_, rate_, 1, (uint32_t) maxFrames_))
            {
                active_.store(true, std::memory_order_release);
                if (latency_ != nullptr)
                    setLatencySamples((int) latency_->get(plugin_));
            }
            size_t inputChannels = 0, outputChannels = 0;
            for (const auto c : ports_.inputs)
                inputChannels += c;
            for (const auto c : ports_.outputs)
                outputChannels += c;
            inputData_.assign(inputChannels * (size_t) maxFrames_, 0.0f);
            outputData_.assign(outputChannels * (size_t) maxFrames_, 0.0f);
            inputPointers_.assign(inputChannels, nullptr);
            outputPointers_.assign(outputChannels, nullptr);
            for (size_t c = 0; c < inputChannels; ++c)
                inputPointers_[c] = inputData_.data() + c * (size_t) maxFrames_;
            for (size_t c = 0; c < outputChannels; ++c)
                outputPointers_[c] = outputData_.data() + c * (size_t) maxFrames_;
            inputBuffers_.assign(ports_.inputs.size(), clap_audio_buffer_t {});
            outputBuffers_.assign(ports_.outputs.size(), clap_audio_buffer_t {});
            size_t at = 0;
            for (size_t p = 0; p < ports_.inputs.size(); ++p)
            {
                inputBuffers_[p].data32        = inputPointers_.data() + at;
                inputBuffers_[p].channel_count = ports_.inputs[p];
                at += ports_.inputs[p];
            }
            at = 0;
            for (size_t p = 0; p < ports_.outputs.size(); ++p)
            {
                outputBuffers_[p].data32        = outputPointers_.data() + at;
                outputBuffers_[p].channel_count = ports_.outputs[p];
                at += ports_.outputs[p];
            }
        }

        void stopAndDeactivate()
        {
            if (processing_)
            {
                const AudioThreadScope audio;
                plugin_->stop_processing(plugin_);
                processing_ = false;
            }
            if (active_.exchange(false))
                plugin_->deactivate(plugin_);
        }

        /** The parameters' waiting changes into events_, @p count of them. */
        void gatherChanges(int& count) noexcept
        {
            count = 0;
            if (! paramsDirty_.exchange(false, std::memory_order_acq_rel))
                return;
            for (auto* parameter : parameters_)
            {
                double value = 0.0;
                if (! parameter->takeChange(value) || count >= (int) events_.size())
                    continue;
                auto& event           = events_[(size_t) count++];
                event                 = {};
                event.header.size     = sizeof(clap_event_param_value_t);
                event.header.time     = 0;
                event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
                event.header.type     = CLAP_EVENT_PARAM_VALUE;
                event.param_id        = parameter->id();
                event.cookie          = parameter->cookie();
                event.note_id         = -1;
                event.port_index      = -1;
                event.channel         = -1;
                event.key             = -1;
                event.value           = value;
            }
        }

        void processChunk(juce::AudioBuffer<float>& buffer, int from, int frames) noexcept
        {
            const int channels = buffer.getNumChannels();

            // The main input from the buffer - a mono buffer into a stereo
            // port on both - and any other input silent.
            const uint32_t mainIn = ports_.inputs.empty() ? 0 : ports_.inputs.front();
            for (uint32_t c = 0; c < (uint32_t) inputPointers_.size(); ++c)
            {
                float* into = inputPointers_[c];
                if (c < mainIn && channels > 0)
                    juce::FloatVectorOperations::copy(into, buffer.getReadPointer(juce::jmin((int) c, channels - 1), from), frames);
                else
                    juce::FloatVectorOperations::clear(into, frames);
            }

            int count = 0;
            gatherChanges(count);
            InEvents  in { this, count };
            OutEvents out { this };

            clap_process_t process {};
            process.steady_time         = steadyTime_;
            process.frames_count        = (uint32_t) frames;
            process.transport           = nullptr;
            process.audio_inputs        = inputBuffers_.data();
            process.audio_outputs       = outputBuffers_.data();
            process.audio_inputs_count  = (uint32_t) inputBuffers_.size();
            process.audio_outputs_count = (uint32_t) outputBuffers_.size();
            process.in_events           = &in.list;
            process.out_events          = &out.list;
            const auto status = plugin_->process(plugin_, &process);
            steadyTime_ += frames;

            // The main output back into the buffer - a mono port onto every
            // channel of it - unless the plugin failed, which leaves it as it was.
            const uint32_t mainOut = ports_.outputs.empty() ? 0 : ports_.outputs.front();
            if (status == CLAP_PROCESS_ERROR || mainOut == 0)
                return;
            for (int c = 0; c < channels; ++c)
                juce::FloatVectorOperations::copy(buffer.getWritePointer(c, from),
                                                  outputPointers_[(size_t) juce::jmin((uint32_t) c, mainOut - 1)], frames);
        }

        std::shared_ptr<ClapModule> module_;
        std::unique_ptr<Bridge>     bridge_;
        juce::PluginDescription     description_;
        Ports                       ports_;

        const clap_plugin_t*         plugin_  = nullptr;
        const clap_plugin_params_t*  params_  = nullptr;
        const clap_plugin_state_t*   state_   = nullptr;
        const clap_plugin_latency_t* latency_ = nullptr;
        const clap_plugin_tail_t*    tail_    = nullptr;
        const clap_plugin_gui_t*     gui_     = nullptr;

        std::vector<ClapParameter*>                   parameters_;
        std::unordered_map<clap_id, ClapParameter*>   byId_;
        std::vector<clap_event_param_value_t>         events_;
        std::atomic<bool>                             paramsDirty_ { false };

        double              rate_      = 0.0;
        int                 maxFrames_ = 512;
        std::atomic<bool>   active_ { false };
        bool                processing_ = false; // the audio thread's, but for stopping
        std::atomic<bool>   inProcess_ { false };
        std::atomic<bool>   reactivating_ { false };
        int64_t             steadyTime_ = 0;

        std::vector<float>               inputData_, outputData_;
        std::vector<float*>              inputPointers_, outputPointers_;
        std::vector<clap_audio_buffer_t> inputBuffers_, outputBuffers_;
    };

    void CLAP_ABI hostRequestRestart(const clap_host_t* host)
    {
        Bridge::of(host).later([](Bridge& bridge)
        {
            if (bridge.owner != nullptr)
                bridge.owner->restart();
        });
    }

    const clap_host_params_t kParams {
        [](const clap_host_t* host, clap_param_rescan_flags)
        {
            if (auto* owner = Bridge::of(host).owner; owner != nullptr && isMessageThread())
                owner->refreshValues();
        },
        [](const clap_host_t*, clap_id, clap_param_clear_flags) {},
        [](const clap_host_t* host)
        {
            Bridge::of(host).later([](Bridge& bridge)
            {
                if (bridge.owner != nullptr)
                    bridge.owner->flushNow();
            });
        },
    };

    const clap_host_latency_t kLatency {
        [](const clap_host_t*) {} // read again when it's next activated, which a restart does
    };

    // ---- the editor -------------------------------------------------------------------

   #if SOUNDSPLICE_CLAP_GUI
    constexpr const char* windowApi()
    {
       #if JUCE_WINDOWS
        return CLAP_WINDOW_API_WIN32;
       #elif JUCE_MAC
        return CLAP_WINDOW_API_COCOA;
       #else
        return CLAP_WINDOW_API_X11;
       #endif
    }

    /** A plugin's own GUI, embedded: a native window of ours (a Win32 child
        window, an NSView, an X11 window by XEmbed) that the plugin puts its
        window into, inside a JUCE component the editor shows. */
    class ClapEditor final : public juce::AudioProcessorEditor
    {
    public:
        explicit ClapEditor(ClapInstance& owner) : AudioProcessorEditor(owner), owner_(owner)
        {
            const auto* plugin = owner.plugin();
            const auto* gui    = owner.gui();
            created_           = gui->create(plugin, windowApi(), false);
            if (! created_)
            {
                setSize(320, 80);
                return;
            }

            // Windows' sizes are its pixels; a Mac's and X11's as JUCE's.
           #if JUCE_WINDOWS
            if (auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
                scale_ = display->scale;
            gui->set_scale(plugin, scale_);
           #endif
            uint32_t width = 400, height = 300;
            gui->get_size(plugin, &width, &height);
            const int w = juce::jmax(1, (int) std::lround(width / scale_)), h = juce::jmax(1, (int) std::lround(height / scale_));

            clap_window_t window {};
            window.api = windowApi();
           #if JUCE_WINDOWS
            hwnd_ = CreateWindowExW(0, L"STATIC", L"", WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, (int) width, (int) height,
                                    nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            embed_.setHWND(hwnd_);
            window.win32 = hwnd_;
           #elif JUCE_MAC
            using Alloc     = void* (*) (void*, SEL);
            using InitFrame = void* (*) (void*, SEL, CGRect);
            using Release   = void (*) (void*, SEL);
            void* view = ((Alloc) objc_msgSend)((void*) objc_getClass("NSView"), sel_registerName("alloc"));
            view       = ((InitFrame) objc_msgSend)(view, sel_registerName("initWithFrame:"), CGRectMake(0, 0, w, h));
            embed_.setView(view);
            ((Release) objc_msgSend)(view, sel_registerName("release")); // the component holds it
            window.cocoa = view;
           #else
            window.x11 = embed_.getHostWindowID();
           #endif
            addAndMakeVisible(embed_);
            resizable_ = gui->can_resize(plugin);
            setResizable(resizable_, false);
            setSize(w, h);
            if (gui->set_parent(plugin, &window))
                gui->show(plugin);
            owner.editor_ = this;
        }

        ~ClapEditor() override
        {
            // As JUCE's own hosted editors do: the processor forgets it, so
            // the window can be opened again.
            processor.editorBeingDeleted(this);
            owner_.editor_ = nullptr;
            if (created_)
            {
                owner_.gui()->hide(owner_.plugin());
                owner_.gui()->destroy(owner_.plugin());
            }
           #if JUCE_WINDOWS
            embed_.setHWND(nullptr);
            if (hwnd_ != nullptr)
                DestroyWindow((HWND) hwnd_);
           #elif JUCE_MAC
            embed_.setView(nullptr);
           #endif
        }

        void paint(juce::Graphics& g) override
        {
            if (! created_)
            {
                g.fillAll(juce::Colours::black);
                g.setColour(juce::Colours::white);
                g.drawFittedText("This plugin's window couldn't be opened here", getLocalBounds().reduced(8),
                                 juce::Justification::centred, 2);
            }
        }

        void resized() override
        {
            embed_.setBounds(getLocalBounds());
            if (created_ && resizable_ && ! resizing_)
            {
                auto width  = (uint32_t) std::lround(getWidth() * scale_);
                auto height = (uint32_t) std::lround(getHeight() * scale_);
                owner_.gui()->adjust_size(owner_.plugin(), &width, &height);
                owner_.gui()->set_size(owner_.plugin(), width, height);
            }
        }

        /** clap.gui request_resize: the plugin wants another size. */
        void pluginAsked(uint32_t width, uint32_t height)
        {
            resizing_ = true;
            setSize(juce::jmax(1, (int) std::lround(width / scale_)), juce::jmax(1, (int) std::lround(height / scale_)));
            resizing_ = false;
            if (created_)
                owner_.gui()->set_size(owner_.plugin(), width, height);
        }

    private:
        ClapInstance& owner_;
        bool          created_   = false;
        bool          resizable_ = false;
        bool          resizing_  = false;
        double        scale_     = 1.0;
       #if JUCE_WINDOWS
        juce::HWNDComponent embed_;
        HWND                hwnd_ = nullptr;
       #elif JUCE_MAC
        juce::NSViewComponent embed_;
       #else
        juce::XEmbedComponent embed_ { true, false };
       #endif
    };

    bool ClapInstance::hasEditor() const
    {
        return gui_ != nullptr && gui_->is_api_supported(plugin_, windowApi(), false);
    }

    juce::AudioProcessorEditor* ClapInstance::createEditor()
    {
        return hasEditor() ? new ClapEditor(*this) : nullptr;
    }

    const clap_host_gui_t kGui {
        [](const clap_host_t*) {},
        [](const clap_host_t* host, uint32_t width, uint32_t height)
        {
            Bridge::of(host).later([width, height](Bridge& bridge)
            {
                if (bridge.owner != nullptr && bridge.owner->editor_ != nullptr)
                    bridge.owner->editor_->pluginAsked(width, height);
            });
            return true;
        },
        [](const clap_host_t*) { return false; },
        [](const clap_host_t*) { return false; },
        [](const clap_host_t*, bool) {},
    };
   #else
    bool ClapInstance::hasEditor() const { return false; }
    juce::AudioProcessorEditor* ClapInstance::createEditor() { return nullptr; }
   #endif

    const void* CLAP_ABI hostExtension(const clap_host_t*, const char* id)
    {
        if (id == nullptr)
            return nullptr;
        const std::string name(id);
        if (name == CLAP_EXT_LOG) return &kLog;
        if (name == CLAP_EXT_THREAD_CHECK) return &kThreadCheck;
        if (name == CLAP_EXT_PARAMS) return &kParams;
        if (name == CLAP_EXT_STATE) return &kState;
        if (name == CLAP_EXT_LATENCY) return &kLatency;
        if (name == CLAP_EXT_TAIL) return &kTail;
        if (name == CLAP_EXT_AUDIO_PORTS) return &kAudioPorts;
        if (name == CLAP_EXT_TIMER_SUPPORT) return &kTimers;
       #if SOUNDSPLICE_CLAP_GUI
        if (name == CLAP_EXT_GUI) return &kGui;
       #endif
       #if JUCE_LINUX || JUCE_BSD
        if (name == CLAP_EXT_POSIX_FD_SUPPORT) return &kFds;
       #endif
        return nullptr;
    }

    /** A plugin of @p module made and initialised, on a bridge of its own. */
    std::unique_ptr<Bridge> makePlugin(const ClapModule& module, const clap_plugin_descriptor_t& descriptor, juce::String& error)
    {
        auto bridge   = std::make_unique<Bridge>();
        bridge->name  = juce::String::fromUTF8(descriptor.name);
        bridge->plugin = module.factory()->create_plugin(module.factory(), &bridge->host, descriptor.id);
        if (bridge->plugin == nullptr)
        {
            error = "couldn't create " + bridge->name;
            return nullptr;
        }
        if (! bridge->plugin->init(bridge->plugin))
        {
            bridge->plugin->destroy(bridge->plugin);
            bridge->plugin = nullptr;
            error = bridge->name + " wouldn't initialise";
            return nullptr;
        }
        return bridge;
    }
}

// ---- the format ----------------------------------------------------------------------

juce::String ClapPluginFormat::fileOf(const juce::String& identifier)
{
    if (juce::File::isAbsolutePath(identifier) && juce::File(identifier).exists())
        return identifier;
    const int hash = identifier.lastIndexOfChar('#');
    return hash > 0 ? identifier.substring(0, hash) : identifier;
}

void ClapPluginFormat::findAllTypesForFile(juce::OwnedArray<juce::PluginDescription>& results, const juce::String& fileOrIdentifier)
{
    const auto  path = fileOf(fileOrIdentifier);
    juce::String error;
    const auto  module = ClapModule::open(path, error);
    if (module == nullptr)
        return;

    const auto* factory = module->factory();
    const auto  count   = factory->get_plugin_count(factory);
    const auto  wanted  = idOf(fileOrIdentifier);
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* descriptor = factory->get_plugin_descriptor(factory, i);
        if (descriptor == nullptr || descriptor->id == nullptr || descriptor->name == nullptr)
            continue;
        if (wanted.isNotEmpty() && wanted != juce::String::fromUTF8(descriptor->id))
            continue;

        // Made once, to ask what its ports are.
        Ports ports;
        if (auto bridge = makePlugin(*module, *descriptor, error))
        {
            ports = portsOf(bridge->plugin);
            bridge->plugin->destroy(bridge->plugin);
            bridge->plugin = nullptr;
        }
        else
            continue;
        results.add(new juce::PluginDescription(describe(path, *descriptor, count > 1, ports)));
    }
}

bool ClapPluginFormat::fileMightContainThisPluginType(const juce::String& fileOrIdentifier)
{
    const juce::File file(fileOf(fileOrIdentifier));
    return file.hasFileExtension(".clap") && file.exists();
}

juce::String ClapPluginFormat::getNameOfPluginFromIdentifier(const juce::String& fileOrIdentifier)
{
    const auto id = idOf(fileOrIdentifier);
    return id.isNotEmpty() ? id : juce::File(fileOf(fileOrIdentifier)).getFileNameWithoutExtension();
}

bool ClapPluginFormat::pluginNeedsRescanning(const juce::PluginDescription& description)
{
    return juce::File(fileOf(description.fileOrIdentifier)).getLastModificationTime() != description.lastFileModTime;
}

bool ClapPluginFormat::doesPluginStillExist(const juce::PluginDescription& description)
{
    return juce::File(fileOf(description.fileOrIdentifier)).exists();
}

juce::StringArray ClapPluginFormat::searchPathsForPlugins(const juce::FileSearchPath& directoriesToSearch, bool recursive, bool)
{
    juce::StringArray found;
    std::function<void(const juce::File&)> search = [&](const juce::File& folder)
    {
        for (const auto& entry : folder.findChildFiles(juce::File::findFilesAndDirectories, false))
        {
            if (entry.hasFileExtension(".clap"))
                found.addIfNotAlreadyThere(entry.getFullPathName()); // a Mac bundle isn't looked inside
            else if (recursive && entry.isDirectory())
                search(entry);
        }
    };
    for (int i = 0; i < directoriesToSearch.getNumPaths(); ++i)
        search(directoriesToSearch[i]);
    return found;
}

juce::FileSearchPath ClapPluginFormat::getDefaultLocationsToSearch()
{
    juce::FileSearchPath paths;
   #if JUCE_WINDOWS
    if (const auto common = juce::SystemStats::getEnvironmentVariable("COMMONPROGRAMFILES", {}); common.isNotEmpty())
        paths.add(juce::File(common).getChildFile("CLAP"));
    if (const auto local = juce::SystemStats::getEnvironmentVariable("LOCALAPPDATA", {}); local.isNotEmpty())
        paths.add(juce::File(local).getChildFile("Programs").getChildFile("Common").getChildFile("CLAP"));
    const char separator = ';';
   #elif JUCE_MAC
    paths.add(juce::File("/Library/Audio/Plug-Ins/CLAP"));
    paths.add(juce::File("~/Library/Audio/Plug-Ins/CLAP"));
    const char separator = ':';
   #else
    paths.add(juce::File("~/.clap"));
    paths.add(juce::File("/usr/lib/clap"));
    const char separator = ':';
   #endif
    const auto extra = juce::SystemStats::getEnvironmentVariable("CLAP_PATH", {});
    for (const auto& folder : juce::StringArray::fromTokens(extra, juce::String::charToString(separator), {}))
        if (folder.trim().isNotEmpty())
            paths.add(juce::File(folder.trim()));
    paths.removeNonExistentPaths();
    return paths;
}

void ClapPluginFormat::createPluginInstance(const juce::PluginDescription& description, double initialSampleRate,
                                            int initialBufferSize, PluginCreationCallback callback)
{
    juce::String error;
    const auto   path   = fileOf(description.fileOrIdentifier);
    const auto   module = ClapModule::open(path, error);
    const auto*  found  = module != nullptr ? module->descriptor(idOf(description.fileOrIdentifier)) : nullptr;
    if (found == nullptr)
    {
        callback(nullptr, error.isNotEmpty() ? error : "no such plugin in " + path);
        return;
    }
    auto bridge = makePlugin(*module, *found, error);
    if (bridge == nullptr)
    {
        callback(nullptr, error);
        return;
    }
    const auto ports    = portsOf(bridge->plugin);
    auto       instance = std::make_unique<ClapInstance>(module, std::move(bridge), description, ports);
    instance->setRateAndBufferSizeDetails(initialSampleRate, initialBufferSize);
    callback(std::move(instance), {});
}

} // namespace soundsplice::engine
