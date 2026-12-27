// Two CLAP plugins in one file, for the host's tests (gui/ClapHostingTests.cpp):
//
//   Test Gain (com.soundsplice.test.gain): stereo, its gain a parameter (id 7,
//   -60 to +12 dB) and its state, the peak of what it last put out reported
//   back as a read-only parameter (id 8), and 32 samples of latency - a
//   real delay, which it says.
//   On Windows it has a window too, a plain child window in the one it's
//   given, 300 by 200, so the host's editor can be made and put away.
//   Test Mono (com.soundsplice.test.mono): mono, turning its input upside
//   down, and nothing else.
//
// Written straight against CLAP's headers, as small as a plugin can be.

#include <clap/clap.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

namespace
{
    constexpr clap_id kGain  = 7;
    constexpr clap_id kPeak  = 8;
    constexpr uint32_t kLatency = 32;

    const char* const kGainFeatures[] { CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_STEREO, nullptr };
    const char* const kMonoFeatures[] { CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_MONO, nullptr };

    const clap_plugin_descriptor_t kGainDescriptor { CLAP_VERSION_INIT, "com.soundsplice.test.gain", "Test Gain", "SoundSplice",
                                                     "", "", "", "1.0", "A gain, for testing", kGainFeatures };
    const clap_plugin_descriptor_t kMonoDescriptor { CLAP_VERSION_INIT, "com.soundsplice.test.mono", "Test Mono", "SoundSplice",
                                                     "", "", "", "1.0", "", kMonoFeatures };

    struct Plugin
    {
        clap_plugin_t      plugin {};
        const clap_host_t* host   = nullptr;
        bool               stereo = true;
        double             gainDb = 0.0;
        double             peak   = 0.0;
        float              delay[2][kLatency] {};
        uint32_t           write = 0;
        void*              window = nullptr; // its GUI's, on Windows
    };

    Plugin& of(const clap_plugin_t* plugin) { return *static_cast<Plugin*>(plugin->plugin_data); }

    void applyEvents(Plugin& self, const clap_input_events_t* in)
    {
        if (in == nullptr)
            return;
        for (uint32_t i = 0; i < in->size(in); ++i)
        {
            const auto* event = in->get(in, i);
            if (event->space_id == CLAP_CORE_EVENT_SPACE_ID && event->type == CLAP_EVENT_PARAM_VALUE)
            {
                const auto* change = reinterpret_cast<const clap_event_param_value_t*>(event);
                if (change->param_id == kGain)
                    self.gainDb = std::clamp(change->value, -60.0, 12.0);
            }
        }
    }

    clap_process_status process(const clap_plugin_t* plugin, const clap_process_t* process)
    {
        auto& self = of(plugin);
        applyEvents(self, process->in_events);
        if (process->audio_inputs_count < 1 || process->audio_outputs_count < 1)
            return CLAP_PROCESS_ERROR;

        const auto&  in  = process->audio_inputs[0];
        const auto&  out = process->audio_outputs[0];
        const double gain = self.stereo ? std::pow(10.0, self.gainDb / 20.0) : -1.0;
        double       peak = 0.0;
        for (uint32_t i = 0; i < process->frames_count; ++i)
        {
            for (uint32_t c = 0; c < out.channel_count; ++c)
            {
                float v = c < in.channel_count ? in.data32[c][i] : 0.0f;
                if (self.stereo && c < 2)
                {
                    // Late by kLatency, as it says it is.
                    const float late       = self.delay[c][self.write];
                    self.delay[c][self.write] = v;
                    v                       = late;
                }
                out.data32[c][i] = (float) (v * gain);
                peak             = std::max(peak, (double) std::abs(out.data32[c][i]));
            }
            if (self.stereo)
                self.write = (self.write + 1) % kLatency;
        }

        // The peak back, as the plugin's own change to its read-only parameter.
        if (self.stereo && process->out_events != nullptr)
        {
            clap_event_param_value_t event {};
            event.header.size     = sizeof event;
            event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            event.header.type     = CLAP_EVENT_PARAM_VALUE;
            event.param_id        = kPeak;
            event.note_id         = -1;
            event.port_index      = -1;
            event.channel         = -1;
            event.key             = -1;
            event.value           = peak;
            process->out_events->try_push(process->out_events, &event.header);
            self.peak = peak;
        }
        return CLAP_PROCESS_CONTINUE;
    }

    // ---- extensions ----

    uint32_t portCount(const clap_plugin_t*, bool) { return 1; }

    bool portGet(const clap_plugin_t* plugin, uint32_t index, bool, clap_audio_port_info_t* info)
    {
        if (index != 0)
            return false;
        const bool stereo = of(plugin).stereo;
        info->id          = 0;
        std::snprintf(info->name, sizeof info->name, "%s", "main");
        info->flags         = CLAP_AUDIO_PORT_IS_MAIN;
        info->channel_count = stereo ? 2 : 1;
        info->port_type     = stereo ? CLAP_PORT_STEREO : CLAP_PORT_MONO;
        info->in_place_pair = CLAP_INVALID_ID;
        return true;
    }

    const clap_plugin_audio_ports_t kPorts { portCount, portGet };

    uint32_t paramCount(const clap_plugin_t*) { return 2; }

    bool paramInfo(const clap_plugin_t*, uint32_t index, clap_param_info_t* info)
    {
        std::memset(info, 0, sizeof *info);
        if (index == 0)
        {
            info->id    = kGain;
            info->flags = CLAP_PARAM_IS_AUTOMATABLE;
            std::snprintf(info->name, sizeof info->name, "%s", "Gain");
            info->min_value     = -60.0;
            info->max_value     = 12.0;
            info->default_value = 0.0;
            return true;
        }
        if (index == 1)
        {
            info->id    = kPeak;
            info->flags = CLAP_PARAM_IS_READONLY;
            std::snprintf(info->name, sizeof info->name, "%s", "Peak");
            info->min_value     = 0.0;
            info->max_value     = 4.0;
            info->default_value = 0.0;
            return true;
        }
        return false;
    }

    bool paramValue(const clap_plugin_t* plugin, clap_id id, double* value)
    {
        auto& self = of(plugin);
        if (id == kGain) { *value = self.gainDb; return true; }
        if (id == kPeak) { *value = self.peak; return true; }
        return false;
    }

    bool paramText(const clap_plugin_t*, clap_id id, double value, char* out, uint32_t capacity)
    {
        if (id != kGain)
            return false;
        std::snprintf(out, capacity, "%.1f dB", value);
        return true;
    }

    bool paramFromText(const clap_plugin_t*, clap_id id, const char* text, double* value)
    {
        if (id != kGain)
            return false;
        *value = std::strtod(text, nullptr);
        return true;
    }

    void paramFlush(const clap_plugin_t* plugin, const clap_input_events_t* in, const clap_output_events_t*)
    {
        applyEvents(of(plugin), in);
    }

    const clap_plugin_params_t kParams { paramCount, paramInfo, paramValue, paramText, paramFromText, paramFlush };

    // The state: "SSTG" and the gain, as a double.
    bool stateSave(const clap_plugin_t* plugin, const clap_ostream_t* stream)
    {
        char data[12];
        std::memcpy(data, "SSTG", 4);
        std::memcpy(data + 4, &of(plugin).gainDb, 8);
        return stream->write(stream, data, sizeof data) == (int64_t) sizeof data;
    }

    bool stateLoad(const clap_plugin_t* plugin, const clap_istream_t* stream)
    {
        char    data[12];
        int64_t got = 0;
        while (got < (int64_t) sizeof data)
        {
            const auto n = stream->read(stream, data + got, sizeof data - (uint64_t) got);
            if (n <= 0)
                return false;
            got += n;
        }
        if (std::memcmp(data, "SSTG", 4) != 0)
            return false;
        std::memcpy(&of(plugin).gainDb, data + 4, 8);
        return true;
    }

   #ifdef _WIN32
    // A window of its own, in the host's.
    const clap_plugin_gui_t kGui {
        [](const clap_plugin_t*, const char* api, bool floating) { return std::strcmp(api, CLAP_WINDOW_API_WIN32) == 0 && ! floating; },
        [](const clap_plugin_t*, const char** api, bool* floating) { *api = CLAP_WINDOW_API_WIN32; *floating = false; return true; },
        [](const clap_plugin_t*, const char* api, bool floating) { return std::strcmp(api, CLAP_WINDOW_API_WIN32) == 0 && ! floating; },
        [](const clap_plugin_t* plugin)
        {
            auto& self = of(plugin);
            if (self.window != nullptr)
                DestroyWindow((HWND) self.window);
            self.window = nullptr;
        },
        [](const clap_plugin_t*, double) { return true; },
        [](const clap_plugin_t*, uint32_t* width, uint32_t* height) { *width = 300; *height = 200; return true; },
        [](const clap_plugin_t*) { return false; },
        [](const clap_plugin_t*, clap_gui_resize_hints_t*) { return false; },
        [](const clap_plugin_t*, uint32_t*, uint32_t*) { return false; },
        [](const clap_plugin_t*, uint32_t, uint32_t) { return false; },
        [](const clap_plugin_t* plugin, const clap_window_t* window)
        {
            auto& self  = of(plugin);
            self.window = CreateWindowExW(0, L"STATIC", L"Test Gain", WS_CHILD, 0, 0, 300, 200, (HWND) window->win32, nullptr,
                                          GetModuleHandleW(nullptr), nullptr);
            return self.window != nullptr;
        },
        [](const clap_plugin_t*, const clap_window_t*) { return false; },
        [](const clap_plugin_t*, const char*) {},
        [](const clap_plugin_t* plugin) { return of(plugin).window != nullptr && ShowWindow((HWND) of(plugin).window, SW_SHOWNA) >= 0; },
        [](const clap_plugin_t* plugin) { return of(plugin).window != nullptr && ShowWindow((HWND) of(plugin).window, SW_HIDE) >= 0; },
    };
   #endif

    const clap_plugin_state_t   kState { stateSave, stateLoad };
    const clap_plugin_latency_t kLatencyExt { [](const clap_plugin_t*) { return kLatency; } };

    const void* extension(const clap_plugin_t* plugin, const char* id)
    {
        if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0)
            return &kPorts;
        if (! of(plugin).stereo)
            return nullptr;
        if (std::strcmp(id, CLAP_EXT_PARAMS) == 0)
            return &kParams;
        if (std::strcmp(id, CLAP_EXT_STATE) == 0)
            return &kState;
        if (std::strcmp(id, CLAP_EXT_LATENCY) == 0)
            return &kLatencyExt;
       #ifdef _WIN32
        if (std::strcmp(id, CLAP_EXT_GUI) == 0)
            return &kGui;
       #endif
        return nullptr;
    }

    const clap_plugin_t* create(const clap_host_t* host, const clap_plugin_descriptor_t* descriptor, bool stereo)
    {
        auto* self   = new Plugin();
        self->host   = host;
        self->stereo = stereo;
        auto& p      = self->plugin;
        p.desc        = descriptor;
        p.plugin_data = self;
        p.init        = [](const clap_plugin_t*) { return true; };
        p.destroy     = [](const clap_plugin_t* plugin)
        {
           #ifdef _WIN32
            if (of(plugin).window != nullptr)
                DestroyWindow((HWND) of(plugin).window);
           #endif
            delete &of(plugin);
        };
        p.activate    = [](const clap_plugin_t*, double, uint32_t, uint32_t) { return true; };
        p.deactivate  = [](const clap_plugin_t*) {};
        p.start_processing = [](const clap_plugin_t*) { return true; };
        p.stop_processing  = [](const clap_plugin_t*) {};
        p.reset            = [](const clap_plugin_t*) {};
        p.process          = process;
        p.get_extension    = extension;
        p.on_main_thread   = [](const clap_plugin_t*) {};
        return &p;
    }

    const clap_plugin_factory_t kFactory {
        [](const clap_plugin_factory_t*) -> uint32_t { return 2; },
        [](const clap_plugin_factory_t*, uint32_t index) -> const clap_plugin_descriptor_t*
        {
            return index == 0 ? &kGainDescriptor : index == 1 ? &kMonoDescriptor : nullptr;
        },
        [](const clap_plugin_factory_t*, const clap_host_t* host, const char* id) -> const clap_plugin_t*
        {
            if (! clap_version_is_compatible(host->clap_version))
                return nullptr;
            if (std::strcmp(id, kGainDescriptor.id) == 0)
                return create(host, &kGainDescriptor, true);
            if (std::strcmp(id, kMonoDescriptor.id) == 0)
                return create(host, &kMonoDescriptor, false);
            return nullptr;
        },
    };
}

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry {
    CLAP_VERSION_INIT,
    [](const char*) { return true; },
    [] {},
    [](const char* id) -> const void* { return std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &kFactory : nullptr; },
};
