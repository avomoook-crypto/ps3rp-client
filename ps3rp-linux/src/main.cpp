// Native Linux PS3 Remote Play client. Uses SDL2 for window/audio/input and FFmpeg for codecs.
#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "media.hpp"
#include "premo.hpp"

using namespace premo;

namespace {

volatile std::sig_atomic_t g_stop = 0;

struct Options {
    std::string cmd = "play";
    std::string config;
    std::string host;
    std::string platform;
    std::string resolution;
    std::string xregistry;
    int slot = 0;
    int bitrate = 0;             // 0 = use config
    double refresh = -1.0;       // <0 = use config
    double stream_delay = -1.0;  // <0 = use config
    double seconds = 10.0;
    double find_timeout = -1.0;
    int scale = 2;
    bool headless = false, fullscreen = false, no_audio = false, debug = false;
};

void usage() {
    fprintf(stderr,
            "PS3 Remote Play client for Linux (native, no Wine)\n"
            "Usage:\n"
            "  ps3rp-linux [play] [options]\n"
            "  ps3rp-linux import <xRegistry.sys> [--slot N] [--host IP] [--config FILE]\n"
            "  ps3rp-linux slots <xRegistry.sys>\n"
            "  ps3rp-linux find [--host IP] [--config FILE] [--timeout S]\n"
            "\n"
            "Play options:\n"
            "  --config FILE          settings file (default: %s)\n"
            "  --host IP              PS3 address\n"
            "  --platform PSP|VITA|PC (default VITA)\n"
            "  --resolution WxH       requested resolution (default 852x480; PS3 may choose lower)\n"
            "  --bitrate N            video bitrate in bit/s (256000..1024000)\n"
            "  --refresh S            start a fresh session every S seconds (0 = off)\n"
            "  --stream-delay S       wait before opening streams\n"
            "  --scale N              window scale (default 2)\n"
            "  --fullscreen\n"
            "  --no-audio\n"
            "  --headless --seconds S decode streams without a window\n"
            "  --debug\n"
            "\n"
            "Keys: arrows=d-pad, Z/X/A/S=cross/circle/square/triangle, Q/W=L1/R1,\n"
            "      1/2=L2/R2, E/R=L3/R3, Enter=Start, Backspace/RightShift=Select,\n"
            "      H/Esc=PS button, F1/F2=bitrate, F5=new session, F11/Ctrl+F=fullscreen,\n"
            "      Ctrl+Q=quit\n",
            Config::default_path().c_str());
}

bool parse_args(int argc, char** argv, Options& o) {
    int i = 1;
    if (i < argc && argv[i][0] != '-') {
        std::string c = argv[i];
        if (c == "play" || c == "import" || c == "slots" || c == "find") {
            o.cmd = c;
            ++i;
        }
    }
    for (; i < argc; ++i) {
        std::string a = argv[i];
        auto val = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error(a + " needs a value");
            return argv[++i];
        };
        if (a == "-h" || a == "--help") {
            usage();
            exit(0);
        } else if (o.cmd == "import" || o.cmd == "slots") {
            if (a == "--slot") o.slot = std::stoi(val());
            else if (a == "--host") o.host = val();
            else if (a == "--config") o.config = val();
            else if (a == "--platform") o.platform = val();
            else if (a == "--debug") o.debug = true;
            else if (a[0] != '-') o.xregistry = a;
            else throw std::runtime_error("unknown option " + a);
        } else {
            if (a == "--config") o.config = val();
            else if (a == "--host") o.host = val();
            else if (a == "--platform") o.platform = val();
            else if (a == "--resolution") o.resolution = val();
            else if (a == "--bitrate") o.bitrate = std::stoi(val());
            else if (a == "--refresh") o.refresh = std::stod(val());
            else if (a == "--stream-delay") o.stream_delay = std::stod(val());
            else if (a == "--seconds") o.seconds = std::stod(val());
            else if (a == "--timeout") o.find_timeout = std::stod(val());
            else if (a == "--scale") o.scale = std::stoi(val());
            else if (a == "--headless") o.headless = true;
            else if (a == "--fullscreen") o.fullscreen = true;
            else if (a == "--no-audio") o.no_audio = true;
            else if (a == "--debug") o.debug = true;
            else if (a[0] != '-') o.host = a;   // positional host
            else throw std::runtime_error("unknown option " + a);
        }
    }
    return true;
}

Config load_config_for(const std::string& path, bool* exists, std::string* err) {
    Config cfg;
    cfg.path = path.empty() ? Config::default_path() : path;
    *exists = cfg.load(err);
    return cfg;
}

int cmd_slots(const Options& o) {
    if (o.xregistry.empty()) throw std::runtime_error("usage: ps3rp-linux slots <xRegistry.sys>");
    auto slots = parse_xregistry(read_file(o.xregistry));
    for (const auto& s : slots) {
        bool any = !s.nickname.empty() || !s.mac.empty() || !s.id.empty() || !s.key.empty();
        if (!any) continue;
        printf("psp%02d  %-10s  nick='%s'  mac=%s  keyType=%u\n", s.number,
               s.registered ? "REGISTERED" : "empty", s.nickname.c_str(),
               hex_encode(s.mac, ":").c_str(), s.key_type);
    }
    return 0;
}

int cmd_import(const Options& o) {
    if (o.xregistry.empty())
        throw std::runtime_error("usage: ps3rp-linux import <xRegistry.sys> [--slot N] [--host IP]");
    auto slots = parse_xregistry(read_file(o.xregistry));
    std::vector<int> registered;
    for (const auto& s : slots) {
        bool any = !s.nickname.empty() || !s.mac.empty() || !s.id.empty() || !s.key.empty();
        if (!any) continue;
        printf("  psp%02d  %-10s  nick='%s'  mac=%s  keyType=%u\n", s.number,
               s.registered ? "REGISTERED" : "empty", s.nickname.c_str(),
               hex_encode(s.mac, ":").c_str(), s.key_type);
        if (s.registered) registered.push_back(s.number);
    }
    if (registered.empty()) throw std::runtime_error("no registered Remote Play device found in xRegistry.sys");
    int pick = o.slot;
    if (!pick) pick = registered.front();
    const XSlot* chosen = nullptr;
    for (const auto& s : slots)
        if (s.number == pick) chosen = &s;
    if (!chosen || !chosen->registered) throw std::runtime_error("slot " + std::to_string(pick) + " is not registered");
    if (chosen->id.size() != 16 || chosen->key.size() != 16 || chosen->mac.size() != 6)
        throw std::runtime_error("unexpected field sizes in slot " + std::to_string(pick));

    std::string err;
    bool exists = false;
    Config cfg = load_config_for(o.config, &exists, &err);
    if (!exists) cfg = Config();
    cfg.path = o.config.empty() ? Config::default_path() : o.config;
    if (!o.host.empty()) cfg.host = o.host;
    cfg.nickname = chosen->nickname.empty() ? "PSP" : chosen->nickname;
    cfg.psp_id = chosen->id;
    cfg.pkey = chosen->key;
    cfg.psp_mac = chosen->mac;
    cfg.platform = o.platform.empty() ? "PSP" : o.platform;
    for (auto& c : cfg.platform) c = char(toupper(static_cast<unsigned char>(c)));
    if (chosen->key_type != 0)
        logf("note: slot keyType=%u; the verified PSP session crypto is used (keyType 0).\n", chosen->key_type);
    if (!cfg.save(&err)) throw std::runtime_error(err);
    printf("Wrote %s (slot psp%02d, nickname '%s'). Keep it private.\n",
           cfg.path.c_str(), chosen->number, cfg.nickname.c_str());
    return 0;
}

int cmd_find(const Options& o) {
    std::string err;
    bool exists = false;
    Config cfg = load_config_for(o.config, &exists, &err);
    if (!o.host.empty()) cfg.host = o.host;
    if (o.find_timeout > 0) cfg.find_timeout = o.find_timeout;
    cfg.debug = o.debug;
    g_debug = o.debug;
    if (!find_ps3(cfg, cfg.find_timeout)) {
        printf("No PS3 answered. Is Remote Play active on the PS3 (XMB > Network > Remote Play)?\n");
        return 1;
    }
    return 0;
}

std::unique_ptr<Session> connect_session(Config& cfg, int bitrate, bool quick,
                                         const std::function<bool()>& cancelled) {
    auto open = [&] {
        auto s = std::make_unique<Session>(cfg);
        s->open();
        if (bitrate && !cancelled()) {
            try {
                int status = s->ctrl("change-bitrate", bitrate);
                if (status != 200) logf("warning: bitrate request returned HTTP %d\n", status);
            } catch (const std::exception& e) {
                logf("warning: could not set bitrate: %s\n", e.what());
            }
        }
        return s;
    };
    if (cancelled()) return nullptr;
    if (quick) {
        try {
            if (find_ps3(cfg, 1.5, cancelled) && !cancelled()) return open();
        } catch (const std::exception& e) {
            if (g_debug) logf("[debug] quick reconnect failed: %s\n", e.what());
        }
    }
    if (cancelled()) return nullptr;
    wake_on_lan(cfg);
    bool found = find_ps3(cfg, cfg.find_timeout, cancelled);
    if (cancelled()) return nullptr;
    if (!found)
        throw SessionError("No PS3 answered the Remote Play search; start Network > Remote Play on the console");
    auto s = open();
    logf("Connected to '%s': video %s %s, audio %s, mode %s\n", s->ps3_nickname().c_str(),
         s->video_codec().c_str(), s->info("premo-video-resolution", "?").c_str(),
         s->audio_codec().c_str(), s->info("premo-exec-mode", "?").c_str());
    return s;
}

std::string refresh_reason(double refresh, double started, bool damaged) {
    if (started == 0.0) return "";
    double age = now_s() - started;
    if (refresh > 0 && age >= refresh) return "timer";
    if (damaged && age >= 5.0)
        return "damaged keyframe after " + std::to_string(int(age)) + " s";
    return "";
}

int run_headless(Config& cfg, const Options& o) {
    double end = now_s() + o.seconds;
    int refreshes = 0;
    while (!g_stop) {
        std::unique_ptr<Session> sess;
        try {
            sess = connect_session(cfg, o.bitrate, refreshes > 0, [] { return g_stop != 0; });
        } catch (...) {
            if (g_stop) return 0;
            throw;
        }
        if (g_stop || !sess) {
            if (sess) sess->close();
            return 0;
        }
        auto media = std::make_unique<Media>(*sess, nullptr);
        media->start(refreshes ? 0.0 : o.stream_delay);
        std::string ev, why;
        while (!g_stop && now_s() < end && (ev = media->event()).empty()) {
            why = refresh_reason(cfg.refresh, media->video_started_at(), media->damaged_keyframes != 0);
            if (!why.empty()) break;
            sleep_s(0.1);
        }
        media->stopping = true;
        sess->close();
        media->stop();
        logf("session: %llu video frames (%llu errors, %llu damaged), %llu audio frames (%llu errors)%s%s\n",
             (unsigned long long)media->frames.load(), (unsigned long long)media->video_errors.load(),
             (unsigned long long)media->damaged_keyframes.load(), (unsigned long long)media->audio_frames.load(),
             (unsigned long long)media->audio_errors.load(), ev.empty() ? "" : "; event: ", ev.c_str());
        bool got = media->frames > 0;
        if (g_stop) return 0;
        if (why.empty() || now_s() >= end) return got ? 0 : 1;
        refreshes++;
        logf("Starting a fresh session (%s)\n", why.c_str());
    }
    return 0;
}

// -------------------------------------------------------------------- GUI --

struct KeyMap {
    SDL_Keycode key;
    Button button;
};
const KeyMap KEYS[] = {
    {SDLK_UP, BTN_UP}, {SDLK_DOWN, BTN_DOWN}, {SDLK_LEFT, BTN_LEFT}, {SDLK_RIGHT, BTN_RIGHT},
    {SDLK_z, BTN_CROSS}, {SDLK_x, BTN_CIRCLE}, {SDLK_a, BTN_SQUARE}, {SDLK_s, BTN_TRIANGLE},
    {SDLK_q, BTN_L1}, {SDLK_w, BTN_R1}, {SDLK_1, BTN_L2}, {SDLK_2, BTN_R2},
    {SDLK_e, BTN_L3}, {SDLK_r, BTN_R3}, {SDLK_RETURN, BTN_START},
    {SDLK_BACKSPACE, BTN_SELECT}, {SDLK_RSHIFT, BTN_SELECT},
};

const std::pair<SDL_GameControllerButton, Button> PAD_BUTTONS[] = {
    {SDL_CONTROLLER_BUTTON_A, BTN_CROSS}, {SDL_CONTROLLER_BUTTON_B, BTN_CIRCLE},
    {SDL_CONTROLLER_BUTTON_X, BTN_SQUARE}, {SDL_CONTROLLER_BUTTON_Y, BTN_TRIANGLE},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, BTN_L1}, {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, BTN_R1},
    {SDL_CONTROLLER_BUTTON_LEFTSTICK, BTN_L3}, {SDL_CONTROLLER_BUTTON_RIGHTSTICK, BTN_R3},
    {SDL_CONTROLLER_BUTTON_START, BTN_START}, {SDL_CONTROLLER_BUTTON_BACK, BTN_SELECT},
    {SDL_CONTROLLER_BUTTON_DPAD_UP, BTN_UP}, {SDL_CONTROLLER_BUTTON_DPAD_DOWN, BTN_DOWN},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, BTN_LEFT}, {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, BTN_RIGHT},
};

void sound_callback(void* user, Uint8* stream, int len) {
    static_cast<AudioBuffer*>(user)->fill(stream, size_t(len));
}

void ignore_sigpipe() { std::signal(SIGPIPE, SIG_IGN); }
void handle_stop_signal(int) { g_stop = 1; }

int run_window(Config& cfg, const Options& o) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        logf("SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "best");
    bool fullscreen = o.fullscreen;
    SDL_Window* win = SDL_CreateWindow("PS3 Remote Play - connecting...", SDL_WINDOWPOS_CENTERED,
                                       SDL_WINDOWPOS_CENTERED, 480 * o.scale, 272 * o.scale,
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                                           (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    SDL_Renderer* ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED) : nullptr;
    if (!win || !ren) {
        logf("SDL: %s\n", SDL_GetError());
        if (ren) SDL_DestroyRenderer(ren);
        if (win) SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_ShowCursor(fullscreen ? SDL_DISABLE : SDL_ENABLE);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    SDL_RenderPresent(ren);

    AudioBuffer sound;
    SDL_AudioDeviceID dev = 0;
    if (!o.no_audio) {
        SDL_AudioSpec want{}, have{};
        want.freq = 48000;
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 512;
        want.callback = sound_callback;
        want.userdata = &sound;
        dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (dev) SDL_PauseAudioDevice(dev, 0);
        else logf("no sound: %s\n", SDL_GetError());
    }
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) SDL_GameControllerOpen(i);

    SDL_Texture* tex = nullptr;
    int tex_w = 0, tex_h = 0;
    Picture pic;
    int bitrate = o.bitrate ? o.bitrate : cfg.bitrate;
    int retries = 0;
    int exit_status = 0;
    bool quick = false, quit = false, reconnecting = false;
    double log_t = now_s();
    uint64_t log_fed = 0, log_played = 0;

    auto poll_quit = [&] {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT ||
                (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_q &&
                 (e.key.keysym.mod & (KMOD_CTRL | KMOD_GUI)))) {
                quit = true;
            }
        }
        if (g_stop) quit = true;
    };
    auto reconnect_delay = [&] {
        SDL_SetWindowTitle(win, "PS3 Remote Play - reconnecting...");
        double until = now_s() + 3.0;
        while (!quit && now_s() < until) {
            poll_quit();
            SDL_Delay(10);
        }
    };
    auto connect_responsive = [&] {
        std::atomic<bool> cancelled{false};
        auto job = std::async(std::launch::async, [&] {
            return connect_session(cfg, bitrate, quick, [&] { return cancelled.load(); });
        });
        while (job.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready) {
            poll_quit();
            if (quit) cancelled = true;
        }
        poll_quit();
        return job.get();
    };

    while (!quit && !g_stop) {
        SDL_SetWindowTitle(win, "PS3 Remote Play - connecting...");
        std::unique_ptr<Session> sess;
        try {
            sess = connect_responsive();
        } catch (const std::exception& e) {
            if (quit || g_stop) break;
            logf("Error: %s\n", e.what());
            if (reconnecting && ++retries < 3) {
                quick = false;
                reconnect_delay();
                continue;
            }
            exit_status = 1;
            break;
        }
        if (quit || !sess) {
            if (sess) sess->close();
            break;
        }
        auto media = std::make_unique<Media>(*sess, dev ? &sound : nullptr);
        auto pad = std::make_unique<PadSender>(*sess, media->stopping);
        media->start(quick ? 0.0 : o.stream_delay);
        std::string title = "PS3 Remote Play - " + sess->ps3_nickname() + " - " +
                            sess->info("premo-video-resolution", "?");
        SDL_SetWindowTitle(win, title.c_str());
        double fps_t = now_s();
        uint64_t seen = 0, fps_n = 0;
        bool redraw = true, back = false, start = false, force_refresh = false;
        std::string ev, why;

        while (!quit && !g_stop && (ev = media->event()).empty()) {
            why = refresh_reason(cfg.refresh, media->video_started_at(), media->damaged_keyframes != 0);
            if (!why.empty()) break;
            if (force_refresh) {
                why = "manual";
                break;
            }
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                switch (e.type) {
                case SDL_QUIT:
                    quit = true;
                    break;
                case SDL_WINDOWEVENT:
                    redraw = true;
                    break;
                case SDL_KEYDOWN:
                case SDL_KEYUP: {
                    bool down = e.type == SDL_KEYDOWN;
                    SDL_Keycode k = e.key.keysym.sym;
                    Uint16 mod = e.key.keysym.mod;
                    if (down && k == SDLK_q && (mod & (KMOD_CTRL | KMOD_GUI))) {
                        quit = true;
                    } else if (down && (k == SDLK_F11 || (k == SDLK_f && (mod & (KMOD_CTRL | KMOD_GUI))) ||
                                        (k == SDLK_ESCAPE && fullscreen))) {
                        fullscreen = !fullscreen;
                        SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                        SDL_ShowCursor(fullscreen ? SDL_DISABLE : SDL_ENABLE);
                        redraw = true;
                    } else if (k == SDLK_h || k == SDLK_ESCAPE) {
                        if (down) pad->home();
                    } else if (down && k == SDLK_F5) {
                        force_refresh = true;
                    } else if (down && (k == SDLK_F1 || k == SDLK_F2)) {
                        int want_rate = k == SDLK_F1 ? 1024000 : 384000;
                        try {
                            if (sess->ctrl("change-bitrate", want_rate) == 200) bitrate = want_rate;
                        } catch (...) {
                        }
                    } else if (!e.key.repeat) {
                        for (auto& m : KEYS)
                            if (m.key == k) pad->button(m.button, down);
                    }
                    break;
                }
                case SDL_CONTROLLERBUTTONDOWN:
                case SDL_CONTROLLERBUTTONUP: {
                    bool down = e.type == SDL_CONTROLLERBUTTONDOWN;
                    auto b = SDL_GameControllerButton(e.cbutton.button);
                    if (b == SDL_CONTROLLER_BUTTON_GUIDE) {
                        if (down) pad->home();
                        break;
                    }
                    if (b == SDL_CONTROLLER_BUTTON_BACK) back = down;
                    if (b == SDL_CONTROLLER_BUTTON_START) start = down;
                    if (down && back && start) {
                        pad->button(BTN_SELECT, false);
                        pad->button(BTN_START, false);
                        pad->home();
                        break;
                    }
                    for (auto& [cb, pb] : PAD_BUTTONS)
                        if (cb == b) pad->button(pb, down);
                    break;
                }
                case SDL_CONTROLLERAXISMOTION: {
                    int v = (e.caxis.value + 32768) >> 8;
                    switch (e.caxis.axis) {
                    case SDL_CONTROLLER_AXIS_LEFTX: pad->axis(AXIS_LX, v); break;
                    case SDL_CONTROLLER_AXIS_LEFTY: pad->axis(AXIS_LY, v); break;
                    case SDL_CONTROLLER_AXIS_RIGHTX: pad->axis(AXIS_RX, v); break;
                    case SDL_CONTROLLER_AXIS_RIGHTY: pad->axis(AXIS_RY, v); break;
                    case SDL_CONTROLLER_AXIS_TRIGGERLEFT: pad->button(BTN_L2, e.caxis.value > 16000); break;
                    case SDL_CONTROLLER_AXIS_TRIGGERRIGHT: pad->button(BTN_R2, e.caxis.value > 16000); break;
                    }
                    break;
                }
                case SDL_CONTROLLERDEVICEADDED:
                    SDL_GameControllerOpen(e.cdevice.which);
                    break;
                }
            }

            if (media->take_picture(pic, &seen)) {
                if (!tex || pic.w != tex_w || pic.h != tex_h) {
                    if (tex) SDL_DestroyTexture(tex);
                    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING,
                                            pic.w, pic.h);
                    tex_w = pic.w;
                    tex_h = pic.h;
                }
                if (tex)
                    SDL_UpdateYUVTexture(tex, nullptr, pic.y.data(), pic.ys, pic.u.data(), pic.us,
                                         pic.v.data(), pic.vs);
                redraw = true;
            }
            if (redraw && tex) {
                int ow = 0, oh = 0;
                SDL_GetRendererOutputSize(ren, &ow, &oh);
                double k = std::min(double(ow) / double(pic.w), double(oh) / double(pic.h));
                SDL_Rect dst{int((ow - pic.w * k) / 2), int((oh - pic.h * k) / 2),
                             int(pic.w * k), int(pic.h * k)};
                SDL_RenderClear(ren);
                SDL_RenderCopy(ren, tex, nullptr, &dst);
                SDL_RenderPresent(ren);
                redraw = false;
            }
            double t = now_s();
            if (t - fps_t >= 1.0) {
                uint64_t n = media->frames;
                char cap[256];
                snprintf(cap, sizeof cap, "%s - %d fps - %d kbps", title.c_str(),
                         int((n - fps_n) / (t - fps_t) + 0.5), bitrate / 1000);
                SDL_SetWindowTitle(win, cap);
                fps_t = t;
                fps_n = n;
            }
            if (g_debug && t - log_t >= 10.0) {
                if (dev) {
                    logf("[debug] audio: in %.3f s/s, played %.3f s/s, delay %.0f ms, dropped %.2f s, underruns %llu\n",
                         double(sound.fed - log_fed) / double(AudioBuffer::BYTES_PER_SEC) / (t - log_t),
                         double(sound.played - log_played) / double(AudioBuffer::BYTES_PER_SEC) / (t - log_t),
                         sound.delay() * 1000.0,
                         double(sound.dropped) / double(AudioBuffer::BYTES_PER_SEC),
                         (unsigned long long)sound.underruns.load());
                }
                log_t = t;
                log_fed = sound.fed;
                log_played = sound.played;
            }
            std::string perr = pad->take_error();
            if (!perr.empty() && !quit) logf("pad connection error: %s\n", perr.c_str());
            SDL_Delay(2);
        }

        bool got_frames = media->frames > 0;
        media->stopping = true;
        auto close_job = std::async(std::launch::async, [&] {
            sess->close();
            pad.reset();
            media->stop();
        });
        while (close_job.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready)
            poll_quit();
        close_job.get();
        poll_quit();
        if (quit || g_stop || (ev.empty() && why.empty()) || ev == "poweroff") {
            if (!ev.empty()) logf("Session ended: %s\n", ev.c_str());
            break;
        }
        reconnecting = true;
        if (got_frames) retries = 0;
        bool fast = !why.empty();
        if (fast) {
            if (g_debug) logf("[debug] starting a fresh session (%s)\n", why.c_str());
            quick = true;
            continue;
        }
        if (!got_frames) ++retries;
        if (retries >= 3) {
            logf("Session ended: %s (gave up after %d reconnects)\n", ev.c_str(), retries);
            exit_status = 1;
            break;
        }
        logf("%s; reconnecting...\n", ev == "restore" ? "PS3 asked to restore the session" : ev.c_str());
        quick = false;
        reconnect_delay();
    }

    if (dev) SDL_CloseAudioDevice(dev);
    if (tex) SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return exit_status;
}

}  // namespace

int main(int argc, char** argv) {
    ignore_sigpipe();
    std::signal(SIGINT, handle_stop_signal);
    std::signal(SIGTERM, handle_stop_signal);
    Options o;
    try {
        parse_args(argc, argv, o);
    } catch (const std::exception& e) {
        logf("%s\n", e.what());
        usage();
        return 2;
    }
    g_debug = o.debug;
    try {
        if (o.cmd == "slots") return cmd_slots(o);
        if (o.cmd == "import") return cmd_import(o);
        if (o.cmd == "find") return cmd_find(o);

        std::string err;
        bool exists = false;
        Config cfg = load_config_for(o.config, &exists, &err);
        if (!exists) {
            logf("Error: %s\n", err.c_str());
            logf("Run: ps3rp-linux import xRegistry.sys --host PS3_IP\n");
            return 1;
        }
        if (!cfg.have_keys()) {
            logf("Error: config has no pairing keys. Use: ps3rp-linux import xRegistry.sys\n");
            return 1;
        }
        if (!o.host.empty()) cfg.host = o.host;
        if (!o.platform.empty()) {
            cfg.platform = o.platform;
            for (auto& c : cfg.platform) c = char(toupper(static_cast<unsigned char>(c)));
        }
        if (!o.resolution.empty()) cfg.resolution = o.resolution;
        if (o.bitrate) cfg.bitrate = o.bitrate;
        if (o.refresh >= 0) cfg.refresh = o.refresh;
        if (o.stream_delay >= 0) cfg.stream_delay = o.stream_delay;
        if (o.find_timeout > 0) cfg.find_timeout = o.find_timeout;
        if (o.debug) cfg.debug = true;
        return o.headless ? run_headless(cfg, o) : run_window(cfg, o);
    } catch (const std::exception& e) {
        logf("Error: %s\n", e.what());
        return 1;
    }
}
