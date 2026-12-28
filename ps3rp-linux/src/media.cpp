#include "media.hpp"

#include <cstdarg>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace premo {

// ---------------------------------------------------------------- audio ----

AudioBuffer::AudioBuffer(double max_delay, double target_delay)
    : max_bytes_(size_t(max_delay * double(BYTES_PER_SEC)) / 4 * 4),
      target_bytes_(size_t(target_delay * double(BYTES_PER_SEC)) / 4 * 4) {}

void AudioBuffer::feed(const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> l(mu_);
    buf_.insert(buf_.end(), data, data + len);
    fed += len;
    if (buf_.size() > max_bytes_) {
        size_t cut = buf_.size() - target_bytes_;
        buf_.erase(buf_.begin(), buf_.begin() + long(cut));
        dropped += cut;
    }
}

void AudioBuffer::fill(uint8_t* out, size_t len) {
    size_t take = 0;
    {
        std::lock_guard<std::mutex> l(mu_);
        if (!primed_ && buf_.size() >= target_bytes_) primed_ = true;
        if (primed_) {
            take = std::min(len, buf_.size());
            if (take) memcpy(out, buf_.data(), take);
            buf_.erase(buf_.begin(), buf_.begin() + long(take));
            if (take < len) {
                underruns++;
                primed_ = false;
            }
        }
    }
    if (take < len) memset(out + take, 0, len - take);
    played += take;
}

double AudioBuffer::delay() const {
    std::lock_guard<std::mutex> l(mu_);
    return double(buf_.size()) / double(BYTES_PER_SEC);
}

// -------------------------------------------------------------- FFmpeg log --

namespace {

thread_local int t_av_errors = 0;
std::once_flag g_av_log_once;

void av_log_callback(void* avcl, int level, const char* fmt, va_list vl) {
    if (level <= AV_LOG_ERROR) {
        t_av_errors++;
        if (g_debug && level <= AV_LOG_FATAL) {
            va_list copy;
            va_copy(copy, vl);
            av_log_default_callback(avcl, level, fmt, copy);
            va_end(copy);
        }
    }
}

bool set_extradata(AVCodecContext* c, const Bytes& b) {
    if (b.empty()) return true;
    c->extradata = static_cast<uint8_t*>(av_mallocz(b.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    if (!c->extradata) return false;
    memcpy(c->extradata, b.data(), b.size());
    c->extradata_size = int(b.size());
    return true;
}

int send_packet(AVCodecContext* c, AVPacket* packet, const uint8_t* data, int size) {
    int result = av_new_packet(packet, size);
    if (result < 0) return result;
    memcpy(packet->data, data, size);
    result = avcodec_send_packet(c, packet);
    av_packet_unref(packet);
    return result;
}

const int AAC_RATES[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                         22050, 16000, 12000, 11025, 8000, 7350};

}  // namespace

// ------------------------------------------------------------------ media --

Media::Media(Session& s, AudioBuffer* audio) : sess_(s), audio_(audio) {
    std::call_once(g_av_log_once, [] { av_log_set_callback(av_log_callback); });
}

Media::~Media() { stop(); }

void Media::start(double delay) {
    vt_ = std::thread([this, delay] {
        try {
            double until = now_s() + delay;
            while (!stopping && now_s() < until) sleep_s(0.01);
            if (stopping) return;
            at_ = std::thread([this] { audio_thread(); });
            until = now_s() + 5.0;
            while (!audio_open_ && !stopping && now_s() < until) sleep_s(0.01);
            if (stopping) return;
            if (!audio_open_) logf("warning: audio stream did not open; requesting video anyway\n");
            video_started_at_ = now_s();
            video_thread();
        } catch (const std::exception& e) {
            if (!stopping) set_event(std::string("error: ") + e.what());
        }
    });
}

void Media::stop() {
    stopping = true;
    if (vt_.joinable()) vt_.join();
    if (at_.joinable()) at_.join();
}

std::string Media::event() {
    std::lock_guard<std::mutex> l(mu_);
    return event_;
}

void Media::set_event(const std::string& e) {
    std::lock_guard<std::mutex> l(mu_);
    if (event_.empty()) event_ = e;
}

bool Media::special(const Packet& p) {
    if (p.type == PKT_RESTORE) {
        set_event("restore");
        return true;
    }
    if (p.type == PKT_POWEROFF) {
        set_event("poweroff");
        return true;
    }
    return false;
}

bool Media::take_picture(Picture& out, uint64_t* seen) {
    std::lock_guard<std::mutex> l(mu_);
    if (pic_no_ == *seen) return false;
    std::swap(out, pic_);
    *seen = pic_no_;
    return true;
}

void Media::video_thread() {
    const std::string codec = sess_.video_codec();
    const AVCodecID id = (codec == "M4V") ? AV_CODEC_ID_MPEG4 : AV_CODEC_ID_H264;
    const AVCodec* dec = avcodec_find_decoder(id);
    AVCodecContext* c = nullptr;
    AVCodecParserContext* parser = nullptr;
    AVPacket* pkt = av_packet_alloc();
    AVFrame* f = av_frame_alloc();
    SwsContext* sws = nullptr;

    if (!dec) {
        set_event("error: FFmpeg has no decoder for " + codec);
        stopping = true;
    }
    if (!stopping) {
        c = avcodec_alloc_context3(dec);
        if (c) {
            c->flags |= AV_CODEC_FLAG_LOW_DELAY;
            c->flags2 |= AV_CODEC_FLAG2_FAST;
            c->thread_type = FF_THREAD_SLICE;
            c->thread_count = 1;
            parser = av_parser_init(id);
        }
        if (!c || !parser || !pkt || !f || !set_extradata(c, hex_decode(sess_.info("premo-video-config"))) ||
            avcodec_open2(c, dec, nullptr) < 0) {
            set_event("error: cannot open the " + codec + " decoder");
            stopping = true;
        }
    }

    if (!stopping) {
        try {
            StreamReader stream(sess_, "video", stopping);
            bool prev_enc = false;
            while (auto p = stream.next()) {
                packets++;
                if (special(*p)) break;
                if (p->type != PKT_AVC_A && p->type != PKT_AVC_B && p->type != PKT_M4V) continue;

                t_av_errors = 0;
                int size = int(p->payload.size());
                p->payload.resize(p->payload.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);
                const uint8_t* data = p->payload.data();
                while (size > 0) {
                    uint8_t* out = nullptr;
                    int out_size = 0;
                    int used = av_parser_parse2(parser, c, &out, &out_size, data, size,
                                                AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
                    if (used < 0) break;
                    if (used == 0 && out_size == 0) break;
                    data += used;
                    size -= used;
                    if (!out_size) continue;
                    if (send_packet(c, pkt, out, out_size) < 0) {
                        video_errors++;
                        continue;
                    }
                    while (avcodec_receive_frame(c, f) == 0) {
                        Picture pic;
                        pic.w = f->width;
                        pic.h = f->height;
                        int cw = (f->width + 1) / 2;
                        pic.ys = f->width;
                        pic.us = pic.vs = cw;
                        int ch = (f->height + 1) / 2;
                        pic.y.resize(size_t(pic.ys) * size_t(f->height));
                        pic.u.resize(size_t(pic.us) * size_t(ch));
                        pic.v.resize(size_t(pic.vs) * size_t(ch));
                        if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) {
                            for (int row = 0; row < f->height; ++row)
                                memcpy(pic.y.data() + size_t(row) * size_t(pic.ys),
                                       f->data[0] + size_t(row) * size_t(f->linesize[0]), size_t(pic.ys));
                            for (int row = 0; row < ch; ++row) {
                                memcpy(pic.u.data() + size_t(row) * size_t(pic.us),
                                       f->data[1] + size_t(row) * size_t(f->linesize[1]), size_t(pic.us));
                                memcpy(pic.v.data() + size_t(row) * size_t(pic.vs),
                                       f->data[2] + size_t(row) * size_t(f->linesize[2]), size_t(pic.vs));
                            }
                        } else {
                            sws = sws_getCachedContext(sws, f->width, f->height, AVPixelFormat(f->format),
                                                       f->width, f->height, AV_PIX_FMT_YUV420P,
                                                       SWS_BILINEAR, nullptr, nullptr, nullptr);
                            if (!sws) {
                                video_errors++;
                                continue;
                            }
                            uint8_t* dst[4] = {pic.y.data(), pic.u.data(), pic.v.data(), nullptr};
                            int dst_lines[4] = {pic.ys, pic.us, pic.vs, 0};
                            if (sws_scale(sws, f->data, f->linesize, 0, f->height, dst, dst_lines) <= 0) {
                                video_errors++;
                                continue;
                            }
                        }
                        {
                            std::lock_guard<std::mutex> l(mu_);
                            pic_ = std::move(pic);
                            pic_no_++;
                        }
                        frames++;
                    }
                }
                if ((p->encrypted || prev_enc) && t_av_errors) damaged_keyframes++;
                prev_enc = p->encrypted;
            }
            if (!stopping) set_event("error: video stream ended");
        } catch (const std::exception& e) {
            if (!stopping) set_event(std::string("error: ") + e.what());
        }
    }
    sws_freeContext(sws);
    av_frame_free(&f);
    av_packet_free(&pkt);
    if (parser) av_parser_close(parser);
    if (c) avcodec_free_context(&c);
}

void Media::audio_thread() {
    const std::string codec = sess_.audio_codec();
    int rate = 48000, ch = 2;
    try {
        rate = std::stoi(sess_.info("premo-audio-samplingrate", "48000"));
        ch = std::stoi(sess_.info("premo-audio-channels", "2"));
    } catch (...) {
        rate = 48000;
        ch = 2;
    }
    int block = 0;
    int at3_mode = 0;
    AVCodecContext* c = nullptr;

    auto open_codec = [&](bool at3) -> bool {
        if (c) avcodec_free_context(&c);
        const AVCodec* d = avcodec_find_decoder(at3 ? AV_CODEC_ID_ATRAC3 : AV_CODEC_ID_AAC);
        if (!d) return false;
        c = avcodec_alloc_context3(d);
        if (!c) return false;
        c->sample_rate = rate;
        av_channel_layout_default(&c->ch_layout, ch);
        if (at3) {
            uint8_t x[14] = {};
            x[0] = 1;
            x[3] = 4;             // 1024 samples per frame
            x[6] = uint8_t(at3_mode);
            x[8] = 1;
            x[10] = 1;
            if (!set_extradata(c, Bytes(x, x + 14))) return false;
            c->block_align = block;
        } else {
            int idx = 3;
            for (int i = 0; i < 13; ++i)
                if (AAC_RATES[i] == rate) idx = i;
            int asc = (2 << 11) | (idx << 7) | (ch << 3);   // AAC-LC AudioSpecificConfig
            uint8_t ascb[2] = {uint8_t(asc >> 8), uint8_t(asc & 0xFF)};
            if (!set_extradata(c, Bytes(ascb, ascb + 2))) return false;
        }
        return avcodec_open2(c, d, nullptr) >= 0;
    };

    bool at3 = (codec == "AT3");
    if (at3) block = 192 * ch;
    if (!open_codec(at3)) {
        logf("audio disabled: cannot open the %s decoder\n", codec.c_str());
        if (c) avcodec_free_context(&c);
    }

    AVPacket* pkt = av_packet_alloc();
    AVFrame* f = av_frame_alloc();
    if (!pkt || !f) {
        logf("audio disabled: cannot allocate FFmpeg packet or frame\n");
        avcodec_free_context(&c);
    }
    SwrContext* swr = nullptr;
    Bytes out;
    try {
        StreamReader stream(sess_, "audio", stopping);
        audio_open_ = true;
        while (auto p = stream.next()) {
            packets++;
            if (special(*p)) break;
            if (p->type != PKT_AAC && p->type != PKT_AT3) continue;
            if (!c) continue;
            size_t step = block ? size_t(block) : p->payload.size();
            if (!step) continue;
            for (size_t off = 0; off + step <= p->payload.size(); off += step) {
                int r = send_packet(c, pkt, p->payload.data() + off, int(step));
                while (r >= 0 && avcodec_receive_frame(c, f) == 0) {
                    audio_frames++;
                    if (!audio_) continue;
                    if (!swr) {
                        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
                        if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, 48000,
                                                &f->ch_layout, AVSampleFormat(f->format),
                                                f->sample_rate, 0, nullptr) < 0 ||
                            swr_init(swr) < 0) {
                            swr_free(&swr);
                            audio_errors++;
                            continue;
                        }
                    }
                    if (!swr) continue;
                    int max_samples = swr_get_out_samples(swr, f->nb_samples);
                    if (max_samples <= 0) continue;
                    out.resize(size_t(max_samples) * 4);
                    uint8_t* o = out.data();
                    int n = swr_convert(swr, &o, max_samples,
                                        const_cast<const uint8_t**>(f->extended_data), f->nb_samples);
                    if (n > 0) audio_->feed(out.data(), size_t(n) * 4);
                }
                if (r < 0) {
                    audio_errors++;
                    if (at3 && at3_mode == 0 && !audio_frames && audio_errors >= 5) {
                        at3_mode = 1;
                        if (g_debug) logf("[debug] AT3: switching to coding mode 1\n");
                        if (!open_codec(true)) {
                            avcodec_free_context(&c);
                            break;
                        }
                        audio_errors = 0;
                    }
                }
            }
        }
    } catch (const std::exception& e) {
        audio_open_ = true;
        if (!stopping) logf("audio disabled: %s\n", e.what());
    }
    swr_free(&swr);
    av_frame_free(&f);
    av_packet_free(&pkt);
    if (c) avcodec_free_context(&c);
}

uint32_t msec_since(uint32_t t0) { return uint32_t(now_s() * 1000.0) - t0; }

}  // namespace premo
