// Native Linux client for PlayStation 3 Remote Play ("premo").
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace premo {

#ifdef _WIN32
using Socket = uintptr_t;
#else
using Socket = int;
#endif
constexpr Socket INVALID_FD = static_cast<Socket>(-1);

using Bytes = std::vector<uint8_t>;
using Headers = std::vector<std::pair<std::string, std::string>>;

constexpr int PORT = 9293;
constexpr int PAD_LEN = 128;
constexpr int PAD_BATCH = 60;

enum PacketType : uint8_t {
    PKT_AAC = 0x80,
    PKT_POWEROFF = 0x81,
    PKT_M4V = 0xFB,
    PKT_AT3 = 0xFC,
    PKT_RESTORE = 0xFD,
    PKT_AVC_A = 0xFE,
    PKT_AVC_B = 0xFF,
};

extern bool g_debug;
void logf(const char* fmt, ...);
double now_s();
void sleep_s(double s);

// ---------------------------------------------------------------- helpers --
std::string b64_encode(const Bytes& in);
Bytes b64_decode(const std::string& s);
Bytes hex_decode(const std::string& s);
std::string hex_encode(const Bytes& b, const char* sep = "");
Bytes read_file(const std::string& path);
bool write_file(const std::string& path, const Bytes& b);
void mkdir_parents(const std::string& path);

// AES-128-CBC (no padding), used for auth tokens and stream payloads.
Bytes aes_cbc_encrypt(const Bytes& in, const uint8_t* key, const uint8_t* iv);
Bytes aes_cbc_decrypt(const Bytes& in, const uint8_t* key, const uint8_t* iv);

// ----------------------------------------------------------------- config --
struct Config {
    std::string path;
    std::string host;
    int port = PORT;
    std::string platform = "VITA";
    std::string nickname = "PSP";
    std::string resolution = "852x480";
    std::string ps3_mac;
    Bytes psp_id, pkey, psp_mac;
    int bitrate = 768000;
    double refresh = 0.0;
    double stream_delay = 1.5;
    double find_timeout = 15.0;
    bool debug = false;
    bool have_keys() const { return psp_id.size() == 16 && pkey.size() == 16 && psp_mac.size() == 6; }

    static std::string default_path();
    bool load(std::string* err);
    bool save(std::string* err) const;
};

// Parsing the PS3's /dev_flash2/etc/xRegistry.sys for paired Remote Play devices.
struct XSlot {
    int number = 0;
    uint32_t key_type = 0;
    std::string nickname;
    Bytes mac, id, key;
    bool registered = false;
};
std::vector<XSlot> parse_xregistry(const Bytes& data);

// --------------------------------------------------------------- session --
struct SessionError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct SessionKeys {
    std::array<uint8_t, 16> key{};
    std::array<uint8_t, 16> iv{};
    std::string auth;
    static SessionKeys derive(const Bytes& pkey, const Bytes& nonce, const Bytes& mac);
    void decrypt(uint8_t* data, size_t len) const;
};

struct Packet {
    uint8_t type = 0;
    uint32_t clock = 0;
    Bytes header;
    Bytes payload;
    bool encrypted = false;
};

bool packet_is_encrypted(const uint8_t* h);
Packet parse_packet(const uint8_t* chunk, size_t len, const SessionKeys& keys);

class ChunkReader {
public:
    enum class Result { NeedMore, Chunk, End };
    void feed(const uint8_t* data, size_t len);
    Result next(Bytes& out);
private:
    Bytes buf_;
    size_t pos_ = 0;
};

struct HttpResponse {
    int status = 0;
    std::map<std::string, std::string> headers;
    Bytes rest;
    Socket fd = INVALID_FD;
};
HttpResponse http_request(const Config& cfg, const std::string& method, const std::string& path,
                          const Headers& extra, bool keep_open, double timeout = 10);
Socket connect_tcp(const std::string& host, int port, double timeout);
void send_all(Socket fd, const void* data, size_t len);
void close_fd(Socket fd);
int read_http_head(Socket fd, std::map<std::string, std::string>& headers, Bytes& rest, double timeout);

struct Found {
    std::string ip;
    Bytes mac;
    std::string nickname;
};
bool find_ps3(Config& cfg, double timeout, const std::function<bool()>& cancelled = {});
void wake_on_lan(const Config& cfg);

class Session {
public:
    explicit Session(const Config& cfg) : cfg_(cfg) {}
    void open();
    int ctrl(const std::string& mode, int bitrate = 0);
    void close();
    std::string info(const std::string& key, const std::string& def = "") const;
    std::string video_codec() const;
    std::string audio_codec() const;
    std::string ps3_nickname() const;
    const SessionKeys& keys() const { return keys_; }
    const Config& cfg() const { return cfg_; }
    const std::string& id() const { return id_; }
    HttpResponse open_stream(const std::string& kind);

private:
    const Config& cfg_;
    std::string id_;
    Bytes nonce_;
    SessionKeys keys_;
    std::map<std::string, std::string> info_;
    std::map<std::string, std::string> ctrl_auth_;
};

class StreamReader {
public:
    StreamReader(Session& s, const std::string& kind, std::atomic<bool>& stop);
    ~StreamReader();
    std::optional<Packet> next();
private:
    Session& sess_;
    std::string kind_;
    std::atomic<bool>& stop_;
    Socket fd_ = INVALID_FD;
    ChunkReader reader_;
};

// ------------------------------------------------------------ input pad ----
enum Button : uint16_t {
    BTN_SELECT = 0x0501, BTN_L3 = 0x0502, BTN_R3 = 0x0504, BTN_START = 0x0508,
    BTN_UP = 0x0510, BTN_RIGHT = 0x0520, BTN_DOWN = 0x0540, BTN_LEFT = 0x0580,
    BTN_R2 = 0x0701, BTN_L2 = 0x0702, BTN_L1 = 0x0704, BTN_R1 = 0x0708,
    BTN_TRIANGLE = 0x0710, BTN_CIRCLE = 0x0720, BTN_CROSS = 0x0740, BTN_SQUARE = 0x0780,
};
enum Axis : uint8_t { AXIS_RX = 0x08, AXIS_RY = 0x0A, AXIS_LX = 0x0C, AXIS_LY = 0x0E };

class PadSender {
public:
    PadSender(Session& s, std::atomic<bool>& stop);
    ~PadSender();
    void button(Button b, bool down);
    void axis(Axis a, int value);   // 0..255, centre 128
    void home();
    void update(uint8_t digital, uint8_t face, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry, bool home);
    std::string take_error();
private:
    void run();
    uint32_t ticks() const;
    Session& sess_;
    std::atomic<bool>& stop_;
    Bytes state_;
    uint32_t event_id_ = 0;
    uint32_t t0_ms_ = 0;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Bytes> q_;
    std::string error_;
    std::thread th_;
};

}  // namespace premo
