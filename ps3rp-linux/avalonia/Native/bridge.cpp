#include "../../src/media.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>

extern "C" {
#include <libswscale/swscale.h>
}

#ifdef PREMO_DESKTOP
#include <SDL.h>
#endif

#ifdef _WIN32
#define API extern "C" __declspec(dllexport)
#else
#define API extern "C" __attribute__((visibility("default")))
#endif

using namespace premo;

namespace {

void write_text(const std::string& text, char* output, int capacity) {
    if (capacity <= 0) return;
    size_t length = std::min(text.size(), size_t(capacity - 1));
    std::memcpy(output, text.data(), length);
    output[length] = '\0';
}

struct Playback {
    Config cfg;
    std::atomic<bool> cancelled{false};
    AudioBuffer audio;
    Session session{cfg};
    bool opened = false;
    std::unique_ptr<Media> media;
    std::unique_ptr<PadSender> pad;
    Picture picture;
    uint64_t seen = 0;
    SwsContext* converter = nullptr;
#ifdef PREMO_DESKTOP
    SDL_AudioDeviceID audio_device = 0;
#endif

    ~Playback() {
#ifdef PREMO_DESKTOP
        if (audio_device) {
            SDL_CloseAudioDevice(audio_device);
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
#endif
        if (media) media->stopping = true;
        if (opened) session.close();
        pad.reset();
        if (media) media->stop();
        sws_freeContext(converter);
    }
};

constexpr std::array<Button, 16> buttons{
    BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_CROSS, BTN_CIRCLE, BTN_SQUARE, BTN_TRIANGLE,
    BTN_L1, BTN_R1, BTN_L2, BTN_R2, BTN_L3, BTN_R3, BTN_SELECT, BTN_START
};

} // namespace

API int pr_find(const char* host, const char* mac, int port, char* address, char* console_mac,
                char* detail, int capacity) {
    try {
        Config cfg;
        cfg.host = host;
        cfg.ps3_mac = mac;
        cfg.port = port;
        if (!find_ps3(cfg, 3.0)) {
            write_text("console-no-answer", detail, capacity);
            return 0;
        }
        write_text(cfg.host, address, 16);
        write_text(cfg.ps3_mac, console_mac, 18);
        return 1;
    } catch (const std::exception& e) {
        write_text(e.what(), detail, capacity);
        return 0;
    }
}

API Playback* pr_create() {
    try { return new Playback; }
    catch (...) { return nullptr; }
}
API void pr_cancel(Playback* p) { p->cancelled = true; }
API void pr_destroy(Playback* p) { delete p; }

API int pr_open(Playback* p, const char* host, const char* console_mac, int port,
                const char* id, const char* key, const char* device_mac, const char* nickname,
                const char* platform, const char* resolution, int bitrate, double delay,
                int audio, int reconnect, char* detail, int capacity) {
    try {
        auto& cfg = p->cfg;
        cfg.host = host;
        cfg.ps3_mac = console_mac;
        cfg.port = port;
        cfg.psp_id = hex_decode(id);
        cfg.pkey = hex_decode(key);
        cfg.psp_mac = hex_decode(device_mac);
        cfg.nickname = nickname;
        cfg.platform = platform;
        cfg.resolution = resolution;
        if (!cfg.have_keys()) throw SessionError("invalid-pairing");
        auto cancelled = [p] { return p->cancelled.load(); };
        if (cancelled()) return 0;
        if (!reconnect) wake_on_lan(cfg);
        if (!find_ps3(cfg, reconnect ? 4.0 : cfg.find_timeout, cancelled)) {
            if (cancelled()) return 0;
            throw SessionError("console-no-answer");
        }
        if (cancelled()) return 0;
        p->session.open();
        p->opened = true;
        if (cancelled()) return 0;
        if (bitrate) {
            try {
                p->session.ctrl("change-bitrate", bitrate);
            } catch (const std::exception& e) {
                logf("Could not set bitrate: %s\n", e.what());
            }
        }
        if (cancelled()) return 0;
        p->media = std::make_unique<Media>(p->session, audio ? &p->audio : nullptr);
        p->pad = std::make_unique<PadSender>(p->session, p->media->stopping);
        p->media->start(reconnect ? 0.0 : delay);
        write_text(p->session.ps3_nickname() + " · " +
                   p->session.info("premo-video-resolution", ""), detail, capacity);
        return 1;
    } catch (const std::exception& e) {
        write_text(e.what(), detail, capacity);
        return 0;
    }
}

API int pr_picture(Playback* p, int* width, int* height) {
    if (!p->media->take_picture(p->picture, &p->seen)) return 0;
    *width = p->picture.w;
    *height = p->picture.h;
    return 1;
}

API int pr_copy_picture(Playback* p, uint8_t* buffer, int stride) {
    const auto& pic = p->picture;
    if (!buffer || pic.w <= 0 || pic.h <= 0 || stride / 4 < pic.w) return 0;
    p->converter = sws_getCachedContext(p->converter, pic.w, pic.h, AV_PIX_FMT_YUV420P,
                                        pic.w, pic.h, AV_PIX_FMT_BGRA, SWS_BILINEAR,
                                        nullptr, nullptr, nullptr);
    if (!p->converter) return 0;
    const uint8_t* input[] = {pic.y.data(), pic.u.data(), pic.v.data(), nullptr};
    const int input_stride[] = {pic.ys, pic.us, pic.vs, 0};
    uint8_t* output[] = {buffer, nullptr, nullptr, nullptr};
    const int output_stride[] = {stride, 0, 0, 0};
    return sws_scale(p->converter, input, input_stride, 0, pic.h, output, output_stride) == pic.h;
}

API int pr_event(Playback* p, double refresh, char* detail, int capacity) {
    try {
        auto event = p->media->event();
        if (!event.empty()) {
            write_text(event, detail, capacity);
            return event == "poweroff" ? 2 : 1;
        }
        double started = p->media->video_started_at();
        if (started > 0) {
            double age = now_s() - started;
            if ((refresh > 0 && age >= refresh) || (age >= 5 && p->media->damaged_keyframes)) {
                write_text("stream-refresh", detail, capacity);
                return 1;
            }
        }
        auto warning = p->pad->take_error();
        if (!warning.empty()) {
            write_text(warning, detail, capacity);
            return 3;
        }
        return 0;
    } catch (const std::exception& e) {
        write_text(e.what(), detail, capacity);
        return 1;
    }
}

API void pr_input(Playback* p, unsigned pressed, int lx, int ly, int rx, int ry, int home) {
    try {
        uint8_t digital = 0, face = 0;
        for (unsigned i = 0; i < buttons.size(); ++i) {
            if (!(pressed & (1u << i))) continue;
            if (buttons[i] >> 8 == 5) digital |= uint8_t(buttons[i]);
            else face |= uint8_t(buttons[i]);
        }
        p->pad->update(digital, face, uint8_t(lx), uint8_t(ly), uint8_t(rx), uint8_t(ry), home != 0);
    } catch (const std::exception& e) {
        logf("Input: %s\n", e.what());
    }
}

API void pr_audio(Playback* p, uint8_t* output, int length) { p->audio.fill(output, size_t(length)); }

#ifdef PREMO_DESKTOP
API int pr_desktop_audio(Playback* p, char* detail, int capacity) {
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
        SDL_AudioSpec spec{};
        spec.freq = 48000;
        spec.format = AUDIO_S16SYS;
        spec.channels = 2;
        spec.samples = 512;
        spec.callback = [](void* userdata, Uint8* output, int length) {
            pr_audio(static_cast<Playback*>(userdata), output, length);
        };
        spec.userdata = p;
        p->audio_device = SDL_OpenAudioDevice(nullptr, 0, &spec, nullptr, 0);
        if (p->audio_device) {
            SDL_PauseAudioDevice(p->audio_device, 0);
            return 1;
        }
        write_text(SDL_GetError(), detail, capacity);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return 0;
    }
    write_text(SDL_GetError(), detail, capacity);
    return 0;
}

namespace {
SDL_GameController* controller = nullptr;
SDL_Joystick* joystick = nullptr;

void close_controller() {
    if (controller) SDL_GameControllerClose(controller);
    else if (joystick) SDL_JoystickClose(joystick);
    controller = nullptr;
    joystick = nullptr;
}
}

API int pr_controller_start(char* detail, int capacity) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) == 0) return 1;
    write_text(SDL_GetError(), detail, capacity);
    return 0;
}

API void pr_controller_stop() {
    close_controller();
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
}

API int pr_controller_poll(unsigned* buttons_out, int* axes, char* name, int capacity) {
    SDL_PumpEvents();
    SDL_FlushEvents(SDL_JOYAXISMOTION, SDL_CONTROLLERSENSORUPDATE);
    SDL_GameControllerUpdate();
    if (joystick && !SDL_JoystickGetAttached(joystick)) close_controller();
    if (!joystick) {
        for (int index = 0; index < SDL_NumJoysticks() && !joystick; ++index) {
            if (SDL_IsGameController(index)) {
                controller = SDL_GameControllerOpen(index);
                if (controller) joystick = SDL_GameControllerGetJoystick(controller);
            } else {
                joystick = SDL_JoystickOpen(index);
            }
        }
    }
    if (!joystick) return 0;
    const char* label = controller ? SDL_GameControllerName(controller) : SDL_JoystickName(joystick);
    write_text(label ? label : "HID", name, capacity);
    *buttons_out = 0;
    if (controller) {
        for (int i = 0; i < SDL_CONTROLLER_BUTTON_MAX && i < 32; ++i)
            if (SDL_GameControllerGetButton(controller, static_cast<SDL_GameControllerButton>(i)))
                *buttons_out |= 1u << i;
        for (int i = 0; i < SDL_CONTROLLER_AXIS_MAX; ++i)
            axes[i] = SDL_GameControllerGetAxis(controller, static_cast<SDL_GameControllerAxis>(i));
        return 1;
    }
    for (int i = 0; i < SDL_JoystickNumButtons(joystick) && i < 32; ++i)
        if (SDL_JoystickGetButton(joystick, i)) *buttons_out |= 1u << i;
    std::fill(axes, axes + 6, 0);
    for (int i = 0; i < std::min(4, SDL_JoystickNumAxes(joystick)); ++i)
        axes[i] = SDL_JoystickGetAxis(joystick, i);
    axes[4] = SDL_JoystickNumHats(joystick) ? SDL_JoystickGetHat(joystick, 0) : 0;
    return 2;
}
#endif
