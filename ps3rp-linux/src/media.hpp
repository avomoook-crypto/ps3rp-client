// Stream decoding: H.264/MPEG-4 video into the latest picture, AAC/ATRAC3 audio into a buffer.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "premo.hpp"

namespace premo {

struct Picture {
    int w = 0, h = 0;
    Bytes y, u, v;
    int ys = 0, us = 0, vs = 0;
};

// 48 kHz stereo signed 16-bit PCM. The decoder feeds it, SDL drains it.
// Excess sound is dropped so audio stays close to the picture.
class AudioBuffer {
public:
    static constexpr size_t BYTES_PER_SEC = 48000 * 4;
    explicit AudioBuffer(double max_delay = 0.25, double target_delay = 0.08);
    void feed(const uint8_t* data, size_t len);
    void fill(uint8_t* out, size_t len);
    double delay() const;
    std::atomic<uint64_t> fed{0}, played{0}, dropped{0}, underruns{0};
private:
    mutable std::mutex mu_;
    Bytes buf_;
    size_t max_bytes_, target_bytes_;
    bool primed_ = false;
};

class Media {
public:
    Media(Session& s, AudioBuffer* audio);
    ~Media();
    void start(double delay);
    void stop();

    bool take_picture(Picture& out, uint64_t* seen);
    std::string event();
    double video_started_at() const { return video_started_at_; }
    std::atomic<bool> stopping{false};
    std::atomic<uint64_t> frames{0}, video_errors{0}, damaged_keyframes{0};
    std::atomic<uint64_t> audio_frames{0}, audio_errors{0}, packets{0};

private:
    void video_thread();
    void audio_thread();
    void set_event(const std::string& e);
    bool special(const Packet& p);

    Session& sess_;
    AudioBuffer* audio_;
    std::thread vt_, at_;
    std::atomic<bool> audio_open_{false};
    std::atomic<double> video_started_at_{0.0};
    std::mutex mu_;
    std::string event_;
    Picture pic_;
    uint64_t pic_no_ = 0;
};

uint32_t msec_since(uint32_t t0);

}  // namespace premo
