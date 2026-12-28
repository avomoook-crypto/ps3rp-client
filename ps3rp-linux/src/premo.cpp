#include "premo.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <openssl/evp.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#ifdef _WIN32
#include <filesystem>
#endif
#include <limits>
#include <set>
#include <sstream>

namespace premo {

bool g_debug = false;

void logf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fflush(stderr);
}

double now_s() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

void sleep_s(double s) {
    if (s > 0) std::this_thread::sleep_for(std::chrono::duration<double>(s));
}

// ---------------------------------------------------------------- helpers --

std::string b64_encode(const Bytes& in) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = (uint32_t(in[i]) << 16) | (uint32_t(in[i + 1]) << 8) | in[i + 2];
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += tbl[(v >> 6) & 63];
        out += tbl[v & 63];
    }
    if (i + 1 == in.size()) {
        uint32_t v = uint32_t(in[i]) << 16;
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == in.size()) {
        uint32_t v = (uint32_t(in[i]) << 16) | (uint32_t(in[i + 1]) << 8);
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += tbl[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

Bytes b64_decode(const std::string& s) {
    Bytes out;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        int d;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+') d = 62;
        else if (c == '/') d = 63;
        else continue;
        acc = (acc << 6) | uint32_t(d);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t((acc >> bits) & 0xFF));
        }
    }
    return out;
}

Bytes hex_decode(const std::string& s) {
    Bytes out;
    int hi = -1;
    for (char c : s) {
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else continue;
        if (hi < 0) hi = d;
        else {
            out.push_back(uint8_t((hi << 4) | d));
            hi = -1;
        }
    }
    return out;
}

std::string hex_encode(const Bytes& b, const char* sep) {
    static const char hx[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < b.size(); ++i) {
        if (i && sep && *sep) out += sep;
        out += hx[b[i] >> 4];
        out += hx[b[i] & 15];
    }
    return out;
}

Bytes read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot read " + path);
    return Bytes(std::istreambuf_iterator<char>(f), {});
}

bool write_file(const std::string& path, const Bytes& b) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    if (!b.empty()) f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    return bool(f);
}

void mkdir_parents(const std::string& path) {
#ifdef _WIN32
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent);
#else
    size_t slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0) return;
    std::string dir = path.substr(0, slash);
    std::string cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur += dir[i];
        if (dir[i] == '/' || i + 1 == dir.size()) ::mkdir(cur.c_str(), 0700);
    }
#endif
}

// --------------------------------------------------------------------- AES --

Bytes aes_cbc_encrypt(const Bytes& in, const uint8_t* key, const uint8_t* iv) {
    if (in.size() % 16) throw std::runtime_error("AES input is not block aligned");
    Bytes out(in.size());
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) throw std::runtime_error("EVP_CIPHER_CTX_new failed");
    int n1 = 0, n2 = 0;
    EVP_CIPHER_CTX_set_padding(ctx, 0);
    EVP_EncryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, key, iv);
    EVP_EncryptUpdate(ctx, out.data(), &n1, in.data(), int(in.size()));
    EVP_EncryptFinal_ex(ctx, out.data() + n1, &n2);
    EVP_CIPHER_CTX_free(ctx);
    out.resize(size_t(n1 + n2));
    return out;
}

Bytes aes_cbc_decrypt(const Bytes& in, const uint8_t* key, const uint8_t* iv) {
    if (in.size() % 16) throw std::runtime_error("AES input is not block aligned");
    Bytes out(in.size());
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) throw std::runtime_error("EVP_CIPHER_CTX_new failed");
    int n1 = 0, n2 = 0;
    EVP_CIPHER_CTX_set_padding(ctx, 0);
    EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, key, iv);
    EVP_DecryptUpdate(ctx, out.data(), &n1, in.data(), int(in.size()));
    EVP_DecryptFinal_ex(ctx, out.data() + n1, &n2);
    EVP_CIPHER_CTX_free(ctx);
    out.resize(size_t(n1 + n2));
    return out;
}

// ------------------------------------------------------------------ config --

std::string Config::default_path() {
    const char* xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) return std::string(xdg) + "/premo-linux/config";
    const char* home = getenv("HOME");
    return std::string(home ? home : ".") + "/.config/premo-linux/config";
}

static std::string trim(std::string s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

bool Config::load(std::string* err) {
    if (path.empty()) path = default_path();
    std::ifstream f(path);
    if (!f) {
        if (err) *err = "config not found: " + path;
        return false;
    }
    std::string line;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        std::string v = trim(line.substr(eq + 1));
        try {
            if (k == "host") host = v;
            else if (k == "port") port = std::stoi(v);
            else if (k == "platform") platform = v;
            else if (k == "nickname") nickname = v;
            else if (k == "resolution") resolution = v;
            else if (k == "ps3_mac") ps3_mac = v;
            else if (k == "psp_id") psp_id = hex_decode(v);
            else if (k == "pkey") pkey = hex_decode(v);
            else if (k == "psp_mac") psp_mac = hex_decode(v);
            else if (k == "bitrate") bitrate = std::stoi(v);
            else if (k == "refresh") refresh = std::stod(v);
            else if (k == "stream_delay") stream_delay = std::stod(v);
            else if (k == "find_timeout") find_timeout = std::stod(v);
            else if (k == "debug") debug = (v == "1" || v == "true" || v == "yes");
        } catch (...) {
            if (err) *err = "bad value for " + k + " in " + path;
            return false;
        }
    }
    for (auto& c : platform) c = char(toupper(static_cast<unsigned char>(c)));
    if (err) err->clear();
    return true;
}

bool Config::save(std::string* err) const {
    if (path.empty()) {
        if (err) *err = "no config path";
        return false;
    }
    mkdir_parents(path);
    std::ostringstream o;
    o << "# PS3 Remote Play native client settings (keep private)\n";
    o << "host=" << host << "\n";
    o << "port=" << port << "\n";
    o << "platform=" << platform << "\n";
    o << "nickname=" << nickname << "\n";
    o << "resolution=" << resolution << "\n";
    if (!ps3_mac.empty()) o << "ps3_mac=" << ps3_mac << "\n";
    o << "psp_id=" << hex_encode(psp_id) << "\n";
    o << "pkey=" << hex_encode(pkey) << "\n";
    o << "psp_mac=" << hex_encode(psp_mac) << "\n";
    o << "bitrate=" << bitrate << "\n";
    o << "refresh=" << refresh << "\n";
    o << "stream_delay=" << stream_delay << "\n";
    o << "find_timeout=" << find_timeout << "\n";
    std::string text = o.str();
    if (!write_file(path, Bytes(text.begin(), text.end()))) {
        if (err) *err = "cannot write " + path;
        return false;
    }
#ifndef _WIN32
    chmod(path.c_str(), 0600);
#endif
    if (err) err->clear();
    return true;
}

// ------------------------------------------------------------- xRegistry --

static uint16_t be16(const Bytes& b, size_t o) {
    return uint16_t((uint16_t(b.at(o)) << 8) | b.at(o + 1));
}

std::vector<XSlot> parse_xregistry(const Bytes& b) {
    static const uint8_t TERM[5] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE};
    auto is_term = [&](size_t p) {
        return p + 5 <= b.size() && memcmp(&b[p], TERM, 5) == 0;
    };
    if (b.size() < 0x10000 || b[0] != 0xBC || b[1] != 0xAD || b[2] != 0xAD || b[3] != 0xBC)
        throw std::runtime_error("not an xRegistry.sys file (bad magic)");
    std::map<uint16_t, std::string> names;
    size_t pos = 0x10;
    while (!is_term(pos)) {
        if (pos + 6 > b.size()) throw std::runtime_error("xRegistry key table truncated");
        uint16_t ln = be16(b, pos + 2);
        if (pos + 5 + ln > b.size() || b[pos + 5] != '/')
            throw std::runtime_error("bad xRegistry key entry");
        names[uint16_t(pos - 0x10)] = std::string(b.begin() + long(pos + 5), b.begin() + long(pos + 5 + ln));
        pos += 6 + ln;
    }
    size_t vstart = 0;
    if (b[0xFFF0] == 0x4D && b[0xFFF1] == 0x26) {
        vstart = 0xFFF2;
    } else {
        for (size_t i = pos + 5; i + 3 <= b.size(); ++i)
            if (b[i] == 0x4D && b[i + 1] == 0x26 && b[i + 2] == 0) {
                vstart = i + 2;
                break;
            }
        if (!vstart) throw std::runtime_error("xRegistry value table marker not found");
    }
    std::vector<XSlot> slots(8);
    for (int i = 0; i < 8; ++i) slots[i].number = i + 1;
    pos = vstart;
    while (!is_term(pos)) {
        if (pos + 10 > b.size()) throw std::runtime_error("xRegistry value table truncated");
        uint16_t flags = be16(b, pos);
        uint16_t key_off = be16(b, pos + 2);
        uint16_t ln = be16(b, pos + 6);
        // value type byte at pos + 8 is not needed
        if (pos + 10 + ln > b.size()) throw std::runtime_error("xRegistry value runs past end");
        const uint8_t* data = &b[pos + 9];
        auto it = names.find(key_off);
        if (it != names.end() && ((flags >> 8) != 0x7A)) {
            const std::string& name = it->second;
            const std::string prefix = "/setting/premo/psp";
            if (name.rfind(prefix, 0) == 0 && name.size() > prefix.size() + 3) {
                size_t p = prefix.size();
                if (name[p] >= '0' && name[p] <= '9' && name[p + 1] >= '0' && name[p + 1] <= '9' &&
                    name[p + 2] == '/') {
                    int n = (name[p] - '0') * 10 + (name[p + 1] - '0');
                    if (n >= 1 && n <= 8) {
                        std::string field = name.substr(p + 3);
                        XSlot& s = slots[size_t(n - 1)];
                        Bytes val(data, data + ln);
                        if (field == "nickname") {
                            size_t z = 0;
                            while (z < val.size() && val[z]) z++;
                            s.nickname.assign(val.begin(), val.begin() + long(z));
                        } else if (field == "macAddress") {
                            s.mac = val;
                        } else if (field == "id") {
                            s.id = val;
                        } else if (field == "key") {
                            s.key = val;
                        } else if (field == "keyType") {
                            uint32_t v = 0;
                            for (uint8_t x : val) v = (v << 8) | x;
                            s.key_type = v;
                        }
                    }
                }
            }
        }
        pos += 10 + ln;
    }
    for (auto& s : slots) {
        auto nonzero = [](const Bytes& v) {
            return v.size() == 16 && std::any_of(v.begin(), v.end(), [](uint8_t x) { return x != 0; });
        };
        s.registered = nonzero(s.id) && nonzero(s.key);
    }
    return slots;
}

// ------------------------------------------------------------- AES session --

namespace {
const uint8_t SKEY0[16] = {0xD1, 0xB2, 0x12, 0xEB, 0x73, 0x86, 0x6C, 0x7B,
                           0x12, 0xA7, 0x5E, 0x0C, 0x04, 0xC6, 0xB8, 0x91};
const uint8_t SKEY2[16] = {0x65, 0x2D, 0x8C, 0x90, 0xDE, 0x87, 0x17, 0xCF,
                           0x4F, 0xB3, 0xD8, 0xD3, 0x01, 0x79, 0x6B, 0x59};
}

SessionKeys SessionKeys::derive(const Bytes& pkey, const Bytes& nonce, const Bytes& mac) {
    if (pkey.size() != 16 || nonce.size() != 16)
        throw SessionError("bad key/nonce length");
    SessionKeys k;
    for (int i = 0; i < 16; ++i) {
        k.key[size_t(i)] = pkey[size_t(i)] ^ SKEY0[i];
        k.iv[size_t(i)] = nonce[size_t(i)] ^ SKEY2[i];
    }
    Bytes block(16, 0);
    for (size_t i = 0; i < 6 && i < mac.size(); ++i) block[i] = mac[i];
    k.auth = b64_encode(aes_cbc_encrypt(block, k.key.data(), k.iv.data()));
    return k;
}

void SessionKeys::decrypt(uint8_t* data, size_t len) const {
    size_t n = len - (len % 16);
    if (!n) return;
    Bytes in(data, data + n);
    Bytes out = aes_cbc_decrypt(in, key.data(), iv.data());
    memcpy(data, out.data(), n);
}

bool packet_is_encrypted(const uint8_t* h) {
    switch (h[1]) {
    case PKT_AVC_A:
    case PKT_AVC_B:
        return h[22] == 0x01 && h[23] == 0x04;
    case PKT_M4V:
        return h[22] == 0x01 && (h[23] == 0x00 || h[23] == 0x04);
    case PKT_AAC:
    case PKT_AT3:
        return h[26] != 0 || h[27] != 0;
    default:
        return false;
    }
}

Packet parse_packet(const uint8_t* chunk, size_t len, const SessionKeys& keys) {
    if (len < 32 || chunk[0] != 0x80)
        throw SessionError("invalid stream packet header");
    Packet p;
    p.header.assign(chunk, chunk + 32);
    p.type = chunk[1];
    p.clock = (uint32_t(chunk[4]) << 24) | (uint32_t(chunk[5]) << 16) |
              (uint32_t(chunk[6]) << 8) | chunk[7];
    size_t plen = len - 32;
    size_t hlen = (size_t(chunk[16]) << 8) | chunk[17];
    if (hlen > 0 && hlen < plen) plen = hlen;
    p.payload.assign(chunk + 32, chunk + 32 + plen);
    p.encrypted = packet_is_encrypted(chunk);
    if (p.encrypted) keys.decrypt(p.payload.data(), p.payload.size());
    return p;
}

ChunkReader::Result ChunkReader::next(Bytes& out) {
    for (;;) {
        while (buf_.size() - pos_ >= 2 && buf_[pos_] == '\r' && buf_[pos_ + 1] == '\n') pos_ += 2;
        size_t nl = pos_;
        while (nl + 1 < buf_.size() && !(buf_[nl] == '\r' && buf_[nl + 1] == '\n')) nl++;
        if (nl + 1 >= buf_.size()) {
            if (pos_ == buf_.size()) {
                buf_.clear();
                pos_ = 0;
            } else if (pos_ > 65536) {
                buf_.erase(buf_.begin(), buf_.begin() + long(pos_));
                pos_ = 0;
            }
            return Result::NeedMore;
        }
        size_t size = 0;
        bool any = false;
        for (size_t i = pos_; i < nl && buf_[i] != ';'; ++i) {
            char c = char(buf_[i]);
            int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                  : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (d < 0) throw SessionError("bad chunk size");
            size = size * 16 + size_t(d);
            any = true;
        }
        if (!any) throw SessionError("bad chunk size");
        if (size == 0) {
            buf_.clear();
            pos_ = 0;
            return Result::End;
        }
        if (buf_.size() < nl + 2 + size + 2) {
            if (pos_ > 65536) {
                buf_.erase(buf_.begin(), buf_.begin() + long(pos_));
                pos_ = 0;
            }
            return Result::NeedMore;
        }
        out.assign(buf_.begin() + long(nl + 2), buf_.begin() + long(nl + 2 + size));
        pos_ = nl + 2 + size + 2;
        return Result::Chunk;
    }
}

void ChunkReader::feed(const uint8_t* data, size_t len) {
    buf_.insert(buf_.end(), data, data + len);
}

// ---------------------------------------------------------------- network --

namespace {

#ifdef _WIN32
using SocketLength = int;
using PollFd = WSAPOLLFD;
constexpr int CONNECT_PENDING = WSAEWOULDBLOCK;
constexpr int INTERRUPTED = WSAEINTR;

void init_sockets() {
    static const int status = [] {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data);
    }();
    if (status != 0) throw SessionError("Winsock initialization failed: " + std::to_string(status));
}

int socket_error() { return WSAGetLastError(); }
std::string socket_error_text(int error) { return "Winsock error " + std::to_string(error); }
int poll_socket(PollFd* p, int ms) { return WSAPoll(p, 1, ms); }

bool set_nonblocking(Socket fd, bool enabled) {
    u_long mode = enabled ? 1 : 0;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
}
#else
using SocketLength = socklen_t;
using PollFd = pollfd;
constexpr int CONNECT_PENDING = EINPROGRESS;
constexpr int INTERRUPTED = EINTR;

void init_sockets() {}
int socket_error() { return errno; }
std::string socket_error_text(int error) { return strerror(error); }
int poll_socket(PollFd* p, int ms) { return ::poll(p, 1, ms); }

bool set_nonblocking(Socket fd, bool enabled) {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, enabled ? flags | O_NONBLOCK : flags & ~O_NONBLOCK) == 0;
}
#endif

void set_socket_option(Socket fd, int level, int name, int value) {
    setsockopt(fd, level, name, reinterpret_cast<const char*>(&value), sizeof value);
}

bool poll_fd(Socket fd, short events, double timeout) {
    PollFd p{fd, events, 0};
    int ms = timeout < 0 ? -1 : int(timeout * 1000);
    if (ms == 0 && timeout > 0) ms = 1;
    int r;
    do r = poll_socket(&p, ms); while (r < 0 && socket_error() == INTERRUPTED);
    return r > 0;
}

} // namespace

Socket connect_tcp(const std::string& host, int port, double timeout) {
    init_sockets();
    Socket fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd == INVALID_FD) throw SessionError("socket: " + socket_error_text(socket_error()));
    try {
#ifdef SO_NOSIGPIPE
        set_socket_option(fd, SOL_SOCKET, SO_NOSIGPIPE, 1);
#endif
        if (!set_nonblocking(fd, true))
            throw SessionError("socket: " + socket_error_text(socket_error()));
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(uint16_t(port));
        if (inet_pton(AF_INET, host.c_str(), &a.sin_addr) != 1)
            throw SessionError("bad IPv4 address: " + host);

        if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0) {
            int error = socket_error();
            if (error != CONNECT_PENDING) throw SessionError("connect: " + socket_error_text(error));
            if (!poll_fd(fd, POLLOUT, timeout)) throw SessionError("connect: timed out");
            SocketLength length = sizeof error;
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) < 0)
                error = socket_error();
            if (error) throw SessionError("connect: " + socket_error_text(error));
        }
        if (!set_nonblocking(fd, false))
            throw SessionError("socket: " + socket_error_text(socket_error()));
        return fd;
    } catch (...) {
        close_fd(fd);
        throw;
    }
}

void close_fd(Socket fd) {
#ifdef _WIN32
    if (fd != INVALID_FD) closesocket(fd);
#else
    if (fd != INVALID_FD) ::close(fd);
#endif
}

void send_all(Socket fd, const void* data, size_t len) {
    const char* p = static_cast<const char*>(data);
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    while (len) {
        if (!poll_fd(fd, POLLOUT, 10)) throw SessionError("send: timed out");
        auto n = ::send(fd, p, int(std::min(len, size_t(std::numeric_limits<int>::max()))), flags);
        if (n < 0 && socket_error() == INTERRUPTED) continue;
        if (n <= 0) throw SessionError("send: " + socket_error_text(socket_error()));
        p += n;
        len -= size_t(n);
    }
}

int read_http_head(Socket fd, std::map<std::string, std::string>& headers, Bytes& rest, double timeout) {
    std::string buf;
    size_t end;
    double deadline = now_s() + timeout;
    while ((end = buf.find("\r\n\r\n")) == std::string::npos) {
        double left = deadline - now_s();
        if (left <= 0 || !poll_fd(fd, POLLIN, left))
            throw SessionError("no response (timed out)");
        char tmp[4096];
        auto n = ::recv(fd, tmp, sizeof tmp, 0);
        if (n < 0 && socket_error() == INTERRUPTED) continue;
        if (n <= 0) throw SessionError("PS3 closed the connection");
        buf.append(tmp, size_t(n));
        if (buf.size() > 65536) throw SessionError("HTTP header too large");
    }
    headers.clear();
    rest.assign(buf.begin() + long(end + 4), buf.end());
    std::istringstream lines(buf.substr(0, end));
    std::string line;
    std::getline(lines, line);
    int status = 0;
    if (sscanf(line.c_str(), "HTTP/%*s %d", &status) != 1)
        throw SessionError("bad HTTP status line: " + line);
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t c = line.find(':');
        if (c == std::string::npos) continue;
        std::string k = line.substr(0, c);
        for (char& ch : k) ch = char(tolower(static_cast<unsigned char>(ch)));
        k = trim(k);
        std::string v = trim(line.substr(c + 1));
        headers[k] = v;
    }
    return status;
}

static Headers common_headers(const Config& cfg) {
    return {
        {"User-Agent", "premo/1.0.0 libhttp/1.0.0"},
        {"Accept", "*/*; q=0.01"},
        {"Accept-Encoding", ""},
        {"Accept-Charset", "iso-8859-1;q=0.01"},
        {"Host", cfg.host + ":" + std::to_string(cfg.port)},
    };
}

static std::string build_request(const std::string& method, const std::string& path, const Headers& h) {
    std::string r = method + " " + path + " HTTP/1.1\r\n";
    for (auto& kv : h) r += kv.first + ": " + kv.second + "\r\n";
    r += "\r\n";
    return r;
}

HttpResponse http_request(const Config& cfg, const std::string& method, const std::string& path,
                          const Headers& extra, bool keep_open, double timeout) {
    HttpResponse r;
    Socket fd = connect_tcp(cfg.host, cfg.port, timeout);
    Headers h = common_headers(cfg);
    h.insert(h.end(), extra.begin(), extra.end());
    h.emplace_back("Connection", "Keep-Alive");
    std::string req = build_request(method, path, h);
    try {
        send_all(fd, req.data(), req.size());
        r.status = read_http_head(fd, r.headers, r.rest, timeout);
    } catch (...) {
        close_fd(fd);
        throw;
    }
    if (g_debug) {
        std::string hs;
        for (auto& kv : r.headers)
            if (kv.first != "premo-nonce") hs += " " + kv.first + "=" + kv.second;
        logf("[debug] %s %s -> %d%s\n", method.c_str(), path.c_str(), r.status, hs.c_str());
    }
    if (keep_open) r.fd = fd;
    else close_fd(fd);
    return r;
}

// ------------------------------------------------------------- discovery ---

static bool make_sockaddr(const std::string& ip, int port, sockaddr_in* out) {
    memset(out, 0, sizeof(*out));
    out->sin_family = AF_INET;
    out->sin_port = htons(uint16_t(port));
    return inet_pton(AF_INET, ip.c_str(), &out->sin_addr) == 1;
}

static std::vector<std::string> broadcast_targets() {
    std::vector<std::string> out;
#ifdef _WIN32
    ULONG size = 15000;
    std::vector<uint8_t> adapters(size);
    auto list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(adapters.data());
    ULONG status = GetAdaptersAddresses(AF_INET, 0, nullptr, list, &size);
    if (status == ERROR_BUFFER_OVERFLOW) {
        adapters.resize(size);
        list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(adapters.data());
        status = GetAdaptersAddresses(AF_INET, 0, nullptr, list, &size);
    }
    if (status == NO_ERROR) {
        for (auto adapter = list; adapter; adapter = adapter->Next) {
            if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto address = adapter->FirstUnicastAddress; address; address = address->Next) {
                auto sa = address->Address.lpSockaddr;
                unsigned int prefix = address->OnLinkPrefixLength;
                if (!sa || sa->sa_family != AF_INET || prefix == 0 || prefix >= 31) continue;
                in_addr broadcast{};
                auto ip = reinterpret_cast<sockaddr_in*>(sa)->sin_addr.s_addr;
                broadcast.s_addr = ip | htonl(0xffffffffu >> prefix);
                char text[INET_ADDRSTRLEN];
                if (inet_ntop(AF_INET, &broadcast, text, sizeof text) &&
                    std::find(out.begin(), out.end(), text) == out.end()) out.emplace_back(text);
            }
        }
    }
#else
    struct ifaddrs* ifas = nullptr;
    if (getifaddrs(&ifas) == 0) {
        for (struct ifaddrs* i = ifas; i; i = i->ifa_next) {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
            if (!(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_BROADCAST)) continue;
            if (!i->ifa_broadaddr) continue;
            char ip[INET_ADDRSTRLEN];
            if (inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(i->ifa_broadaddr)->sin_addr, ip, sizeof ip)) {
                std::string s(ip);
                if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
            }
        }
        freeifaddrs(ifas);
    }
#endif
    if (std::find(out.begin(), out.end(), "255.255.255.255") == out.end())
        out.push_back("255.255.255.255");
    return out;
}

static bool parse_resp(const uint8_t* buf, size_t n, const sockaddr_in& from, Found* f) {
    if (n < 16 || memcmp(buf, "RESP", 4) != 0) return false;
    char ip[INET_ADDRSTRLEN];
    if (!inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip)) return false;
    f->ip = ip;
    f->mac.assign(buf + 10, buf + 16);
    std::string nick;
    for (size_t i = 16; i < n && i < 144 && buf[i]; ++i) nick += char(buf[i]);
    f->nickname = nick;
    return true;
}

static std::optional<Found> discover_targets(const Config& cfg, const std::vector<std::string>& targets,
                                             const std::string& only_ip, double timeout,
                                             const std::function<bool()>& cancelled) {
    init_sockets();
    Socket s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_FD) return std::nullopt;
    set_socket_option(s, SOL_SOCKET, SO_BROADCAST, 1);
    // Bind to an ephemeral port; responses come back to the same socket.
    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    bind_addr.sin_port = 0;
    if (::bind(s, reinterpret_cast<sockaddr*>(&bind_addr), sizeof bind_addr) < 0) {
        close_fd(s);
        return std::nullopt;
    }
    double deadline = now_s() + timeout;
    double next_send = 0;
    std::optional<Found> result;
    while (now_s() < deadline && !(cancelled && cancelled())) {
        if (now_s() >= next_send) {
            for (const auto& t : targets) {
                sockaddr_in dst;
                if (make_sockaddr(t, cfg.port, &dst))
                    (void)sendto(s, "SRCH", 4, 0, reinterpret_cast<sockaddr*>(&dst), sizeof dst);
            }
            next_send = now_s() + 0.5;
        }
        double left = std::min(deadline - now_s(), 0.2);
        if (left > 0 && poll_fd(s, POLLIN, left)) {
            uint8_t buf[1024];
            sockaddr_in from{};
            SocketLength fl = sizeof from;
            auto n = recvfrom(s, reinterpret_cast<char*>(buf), sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &fl);
            if (n > 0) {
                Found f;
                if (parse_resp(buf, size_t(n), from, &f)) {
                    if (!only_ip.empty() && f.ip != only_ip) continue;
                    if (!cfg.ps3_mac.empty()) {
                        Bytes want = hex_decode(cfg.ps3_mac);
                        if (want.size() == 6 && want != f.mac) continue;
                    }
                    result = f;
                    break;
                }
            }
        }
    }
    close_fd(s);
    return result;
}

bool find_ps3(Config& cfg, double timeout, const std::function<bool()>& cancelled) {
    std::optional<Found> f;
    if (!cfg.host.empty()) {
        if (g_debug) logf("[debug] searching for PS3 at %s\n", cfg.host.c_str());
        f = discover_targets(cfg, {cfg.host}, cfg.host, std::min(timeout, 4.0), cancelled);
        if (cancelled && cancelled()) return false;
        if (!f) logf("No answer from %s; broadcasting search...\n", cfg.host.c_str());
    }
    if (!f) {
        if (cfg.host.empty() && g_debug) logf("[debug] broadcasting Remote Play search\n");
        f = discover_targets(cfg, broadcast_targets(), "", timeout, cancelled);
    }
    if (!f) return false;
    logf("  found '%s' at %s (%s)\n", f->nickname.c_str(), f->ip.c_str(), hex_encode(f->mac, ":").c_str());
    bool changed = (cfg.host != f->ip) || (cfg.ps3_mac != hex_encode(f->mac, ":"));
    cfg.host = f->ip;
    cfg.ps3_mac = hex_encode(f->mac, ":");
    if (changed && !cfg.path.empty()) {
        std::string err;
        if (!cfg.save(&err) && g_debug) logf("[debug] could not save config: %s\n", err.c_str());
    }
    return true;
}

void wake_on_lan(const Config& cfg) {
    Bytes mac = hex_decode(cfg.ps3_mac);
    if (mac.size() != 6 || cfg.host.empty()) return;
    Bytes pkt(6, 0xFF);
    for (int i = 0; i < 16; ++i) pkt.insert(pkt.end(), mac.begin(), mac.end());
    pkt.resize(256, 0);
    init_sockets();
    Socket s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_FD) return;
    set_socket_option(s, SOL_SOCKET, SO_BROADCAST, 1);
    for (const std::string& t : {cfg.host, std::string("255.255.255.255")}) {
        sockaddr_in a;
        if (make_sockaddr(t, cfg.port, &a))
            (void)sendto(s, reinterpret_cast<const char*>(pkt.data()), int(pkt.size()), 0, reinterpret_cast<sockaddr*>(&a), sizeof a);
    }
    close_fd(s);
}

// ---------------------------------------------------------------- session --

void Session::open() {
    // Advertise the best Remote Play capabilities. In VSH the PS3 still chooses
    // 480x272; Vita 480p games (852x480, PARAM.SFO flag 0x80/0x85) can negotiate
    // the larger mode when Platform-Info is VITA.
    HttpResponse r = http_request(cfg_, "GET", "/sce/premo/session", {
        {"PREMO-PSPID", b64_encode(cfg_.psp_id)},
        {"PREMO-Version", "0.3"},
        {"PREMO-Mode", "PREMO"},
        {"PREMO-Platform-Info", cfg_.platform},
        {"PREMO-Pad-Info", "PSP-Pad"},
        {"PREMO-UserName", b64_encode(Bytes(cfg_.nickname.begin(), cfg_.nickname.end()))},
        {"PREMO-Trans", "capable"},
        {"PREMO-Video-Codec-Ability", "M4V, AVC/MP"},
        {"PREMO-Video-Resolution", cfg_.resolution},
        {"PREMO-Video-Framerate", "30"},
        {"PREMO-Video-Bitrate", std::to_string(cfg_.bitrate)},
        {"PREMO-Audio-Codec-Ability", "ATRAC,M4A"},
    }, false);
    if (r.status != 200) {
        std::string reason = r.headers.count("premo-application-reason") ? r.headers["premo-application-reason"] : "";
        throw SessionError("PS3 refused the session: HTTP " + std::to_string(r.status) + " " + reason +
                           " (not paired, wrong keys, or Remote Play not active on the PS3)");
    }
    info_ = r.headers;
    id_ = info_["sessionid"];
    nonce_ = b64_decode(info_["premo-nonce"]);
    if (nonce_.size() != 16 || id_.empty())
        throw SessionError("session response is missing the nonce or SessionID");
    keys_ = SessionKeys::derive(cfg_.pkey, nonce_, cfg_.psp_mac);
    const std::pair<const char*, std::array<uint8_t, 4>> tags[] = {
        {"change-bitrate", {{'c', 'h', 'a', uint8_t('n' + 17)}}},
        {"session-term", {{'s', 'e', 's', uint8_t('s' + 17)}}},
    };
    for (auto& tg : tags) {
        Bytes k = cfg_.pkey;
        for (int i = 0; i < 4; ++i) k[size_t(i)] ^= tg.second[size_t(i)];
        ctrl_auth_[tg.first] = SessionKeys::derive(k, nonce_, cfg_.psp_mac).auth;
    }
}

std::string Session::info(const std::string& key, const std::string& def) const {
    std::string k = key;
    for (char& c : k) c = char(tolower(static_cast<unsigned char>(c)));
    auto it = info_.find(k);
    return (it == info_.end() || it->second.empty()) ? def : it->second;
}

static std::string upper_str(std::string s) {
    for (char& c : s) c = char(toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string Session::video_codec() const { return upper_str(info("premo-video-codec", "AVC")); }
std::string Session::audio_codec() const { return upper_str(info("premo-audio-codec", "M4A")); }

std::string Session::ps3_nickname() const {
    Bytes b = b64_decode(info("premo-ps3-nickname"));
    if (b.empty()) return "PS3";
    return std::string(b.begin(), b.end());
}

int Session::ctrl(const std::string& mode, int bitrate) {
    Headers extra = {{"Mode", mode}};
    if (bitrate) {
        extra.emplace_back("Bitrate", std::to_string(bitrate));
        extra.emplace_back("Max-Bitrate", "1024000");
    }
    std::vector<std::string> auths;
    if (ctrl_auth_.count(mode)) auths.push_back(ctrl_auth_[mode]);
    auths.emplace_back(keys_.auth);
    auths.emplace_back("");
    int status = 0;
    for (const std::string& auth : auths) {
        Headers h = extra;
        if (!auth.empty()) h.emplace_back("PREMO-Auth", auth);
        h.emplace_back("SessionID", id_);
        status = http_request(cfg_, "GET", "/sce/premo/session/ctrl", h, false, 5).status;
        if (status != 403) break;
    }
    return status;
}

void Session::close() {
    try {
        ctrl("session-term");
    } catch (...) {
    }
}

HttpResponse Session::open_stream(const std::string& kind) {
    Headers extra;
    if (kind == "video") {
        extra = {{"PREMO-Video-Codec", video_codec()},
                 {"PREMO-Video-Resolution", info("premo-video-resolution", "480x272")}};
    } else {
        extra = {{"PREMO-Audio-Codec", audio_codec()}, {"PREMO-Audio-Bitrate", "128000"}};
    }
    extra.emplace_back("PREMO-Auth", keys_.auth);
    extra.emplace_back("SessionID", id_);
    HttpResponse r = http_request(cfg_, "GET", "/sce/premo/session/" + kind, extra, true);
    if (r.status != 200) {
        close_fd(r.fd);
        std::string reason = r.headers.count("premo-application-reason") ? r.headers["premo-application-reason"] : "";
        throw SessionError(kind + " stream refused: HTTP " + std::to_string(r.status) + " " + reason +
                           (r.status == 403 ? " (PREMO-Auth rejected)" : ""));
    }
    return r;
}

StreamReader::StreamReader(Session& s, const std::string& kind, std::atomic<bool>& stop)
    : sess_(s), kind_(kind), stop_(stop) {
    for (int attempt = 0;; ++attempt) {
        try {
            HttpResponse r = sess_.open_stream(kind_);
            fd_ = r.fd;
            reader_.feed(r.rest.data(), r.rest.size());
            return;
        } catch (const std::exception& e) {
            if (attempt >= 3 || stop_) throw;
            if (g_debug) logf("[debug] %s stream request failed (%s); retrying\n", kind_.c_str(), e.what());
            sleep_s(1.0);
        }
    }
}

StreamReader::~StreamReader() { close_fd(fd_); }

std::optional<Packet> StreamReader::next() {
    double idle_since = now_s();
    while (!stop_) {
        Bytes chunk;
        ChunkReader::Result res = reader_.next(chunk);
        if (res == ChunkReader::Result::Chunk)
            return parse_packet(chunk.data(), chunk.size(), sess_.keys());
        if (res == ChunkReader::Result::End)
            throw SessionError(kind_ + " stream ended");
        if (!poll_fd(fd_, POLLIN, 0.2)) {
            if (now_s() - idle_since > 15.0)
                throw SessionError(kind_ + " stream timed out");
            continue;
        }
        uint8_t buf[65536];
        auto n = ::recv(fd_, reinterpret_cast<char*>(buf), sizeof buf, 0);
        if (n < 0) {
            if (socket_error() == INTERRUPTED) continue;
            throw SessionError(kind_ + " stream: " + socket_error_text(socket_error()));
        }
        if (n == 0) throw SessionError(kind_ + " stream: PS3 closed the connection");
        reader_.feed(buf, size_t(n));
        idle_since = now_s();
    }
    return std::nullopt;
}

// -------------------------------------------------------------------- pad --

PadSender::PadSender(Session& s, std::atomic<bool>& stop) : sess_(s), stop_(stop) {
    state_.assign(PAD_LEN, 0);
    state_[3] = 0x74;
    for (int i = 0; i < 4; ++i) state_[9 + 2 * i] = 0x80;
    for (int i = 0; i < 4; ++i) state_[0x28 + 2 * i] = 2;
    state_[0x51] = 1;
    t0_ms_ = uint32_t(now_s() * 1000.0);
    th_ = std::thread([this] { run(); });
}

PadSender::~PadSender() {
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

uint32_t PadSender::ticks() const { return uint32_t(now_s() * 1000.0 - t0_ms_) / 16; }

static void put_be32(Bytes& s, size_t off, uint32_t v) {
    s[off] = uint8_t(v >> 24);
    s[off + 1] = uint8_t(v >> 16);
    s[off + 2] = uint8_t(v >> 8);
    s[off + 3] = uint8_t(v);
}

static Bytes pad_idle(bool home) {
    Bytes s(PAD_LEN, 0);
    s[1] = home ? 1 : 0;
    s[3] = 0x74;
    for (int i = 0; i < 4; ++i) s[size_t(8 + 2 * i + 1)] = 0x80;
    if (!home)
        for (int i = 0; i < 4; ++i) s[size_t(0x28 + 2 * i)] = 2;
    s[0x51] = 1;
    return s;
}

static Bytes pad_snapshot(Bytes state, uint32_t& event_id, uint32_t ticks, bool repeat) {
    if (!repeat) event_id++;
    put_be32(state, 0x40, ticks);
    put_be32(state, 0x48, event_id);
    return state;
}

void PadSender::button(Button b, bool down) {
    std::lock_guard<std::mutex> l(mu_);
    size_t off = size_t(b >> 8);
    uint8_t bit = uint8_t(b & 0xFF), before = state_[off];
    state_[off] = down ? uint8_t(before | bit) : uint8_t(before & ~bit);
    if (state_[off] != before) q_.push_back(pad_snapshot(state_, event_id_, ticks(), false));
    cv_.notify_one();
}

void PadSender::axis(Axis a, int value) {
    std::lock_guard<std::mutex> l(mu_);
    if (value < 0) value = 0;
    if (value > 255) value = 255;
    size_t off = size_t(a);
    uint8_t hi = 0, lo = uint8_t(value);
    bool changed = state_[off] != hi || state_[off + 1] != lo;
    state_[off] = hi;
    state_[off + 1] = lo;
    if (changed) q_.push_back(pad_snapshot(state_, event_id_, ticks(), false));
    cv_.notify_one();
}

void PadSender::home() {
    std::lock_guard<std::mutex> l(mu_);
    q_.push_back(pad_idle(true));
    q_.push_back(pad_snapshot(state_, event_id_, ticks(), false));
    cv_.notify_one();
}

void PadSender::update(uint8_t digital, uint8_t face, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry, bool home) {
    std::lock_guard<std::mutex> l(mu_);
    const std::pair<size_t, uint8_t> fields[] = {
        {5, digital}, {7, face}, {AXIS_LX + 1, lx}, {AXIS_LY + 1, ly}, {AXIS_RX + 1, rx}, {AXIS_RY + 1, ry}
    };
    bool changed = false;
    for (const auto& [offset, value] : fields) {
        if (state_[offset] != value) changed = true;
        state_[offset] = value;
    }
    if (!changed && !home) return;
    while (q_.size() >= PAD_BATCH * 2) q_.pop_front();
    if (home) q_.push_back(pad_idle(true));
    q_.push_back(pad_snapshot(state_, event_id_, ticks(), false));
    cv_.notify_one();
}

std::string PadSender::take_error() {
    std::lock_guard<std::mutex> l(mu_);
    std::string e;
    e.swap(error_);
    return e;
}

void PadSender::run() {
    Socket fd = INVALID_FD;
    int sent = 0;
    const Config& c = sess_.cfg();
    auto make_header = [&] {
        Headers h = common_headers(c);
        h.insert(h.end(), {{"PREMO-Pad-Index", "1"},
                           {"SessionID", sess_.id()},
                           {"Connection", "Keep-Alive"},
                           {"Content-Length", std::to_string(PAD_LEN * PAD_BATCH)}});
        return build_request("POST", "/sce/premo/session/pad", h);
    };
    while (!stop_) {
        Bytes state;
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_.wait_for(l, std::chrono::microseconds(16667), [&] { return !q_.empty() || stop_; });
            if (stop_) break;
            if (!q_.empty()) {
                state = std::move(q_.front());
                q_.pop_front();
            } else {
                state = pad_snapshot(state_, event_id_, ticks(), true);
            }
        }
        for (int attempt = 0; attempt < 2 && !stop_; ++attempt) {
            try {
                if (fd == INVALID_FD) {
                    fd = connect_tcp(c.host, c.port, 10);
                    set_socket_option(fd, IPPROTO_TCP, TCP_NODELAY, 1);
                    std::string h = make_header();
                    send_all(fd, h.data(), h.size());
                    sent = 0;
                } else if (sent == PAD_BATCH) {
                    std::map<std::string, std::string> hh;
                    Bytes rest;
                    read_http_head(fd, hh, rest, 10);
                    std::string h = make_header();
                    send_all(fd, h.data(), h.size());
                    sent = 0;
                }
                send_all(fd, state.data(), state.size());
                sent++;
                break;
            } catch (const std::exception& e) {
                close_fd(fd);
                fd = INVALID_FD;
                if (attempt == 1) {
                    std::lock_guard<std::mutex> l(mu_);
                    error_ = e.what();
                } else if (g_debug) {
                    logf("[debug] pad connection lost (%s); reconnecting\n", e.what());
                }
            }
        }
    }
    close_fd(fd);
}

}  // namespace premo
