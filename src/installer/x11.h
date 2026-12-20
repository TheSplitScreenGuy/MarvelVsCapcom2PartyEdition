// A small X11 client for the Linux installer's window (2026-12-17): the X protocol spoken straight over the server's
// socket, so the program stays one static file (no libX11 needed). Works in KDE (Desktop Mode, also through Xwayland)
// and gamescope (Gaming Mode). Only what the window needs: connect (MIT-MAGIC-COOKIE-1 from $XAUTHORITY /
// ~/.Xauthority), a window with its title / class / icon / fixed size / close button, PutImage of the whole picture,
// the keyboard map, and the events. Everything is little-endian ('l').
#pragma once
#ifndef _WIN32
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace x11 {
using Packet = std::vector<uint8_t>;   // an event (32 bytes) or a reply (32 + more)

struct Req {
    std::vector<uint8_t> b;
    Req(uint8_t op, uint8_t data) { b = {op, data, 0, 0}; }
    Req& U8(uint8_t v) { b.push_back(v); return *this; }
    Req& U16(uint16_t v) { b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8)); return *this; }
    Req& U32(uint32_t v) { for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i))); return *this; }
    Req& Bytes(const void* p, size_t n) { const uint8_t* q = static_cast<const uint8_t*>(p); b.insert(b.end(), q, q + n); return *this; }
    Req& Pad() { while (b.size() % 4) b.push_back(0); return *this; }
};
inline uint16_t U16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
inline uint32_t U32(const uint8_t* p) { return uint32_t(p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24); }

class Conn {
    int fd_ = -1;
    std::vector<uint8_t> in_;
    uint16_t seq_ = 0;
    uint32_t idBase_ = 0, idMask_ = 0, nextId_ = 1;
    bool WriteAll(const uint8_t* p, size_t n) {
        while (n) {
            const ssize_t k = write(fd_, p, n);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) { dead = true; return false; }
            p += k; n -= size_t(k);
        }
        return true;
    }
    bool ReadMore(bool block) {
        uint8_t buf[65536];
        for (;;) {
            const ssize_t k = recv(fd_, buf, sizeof(buf), block ? 0 : MSG_DONTWAIT);
            if (k > 0) { in_.insert(in_.end(), buf, buf + k); return true; }
            if (k < 0 && errno == EINTR) continue;
            if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return false;
            dead = true;
            return false;
        }
    }
    bool ReadAtLeast(size_t n) { while (in_.size() < n) if (!ReadMore(true)) return false; return true; }
    // One whole packet out of in_ (false = not all there yet).
    bool Take(Packet& p) {
        if (in_.size() < 32) return false;
        const size_t need = 32 + (in_[0] == 1 ? size_t(U32(&in_[4])) * 4 : 0);
        if (in_.size() < need) return false;
        p.assign(in_.begin(), in_.begin() + long(need));
        in_.erase(in_.begin(), in_.begin() + long(need));
        return true;
    }
    static bool Cookie(int display, std::string& data) {   // MIT-MAGIC-COOKIE-1 for this display, from the Xauthority file
        std::string path;
        if (const char* x = getenv("XAUTHORITY")) path = x;
        else if (const char* h = getenv("HOME")) path = std::string(h) + "/.Xauthority";
        FILE* f = path.empty() ? nullptr : fopen(path.c_str(), "rb");
        if (!f) return false;
        std::vector<uint8_t> a;
        uint8_t buf[4096];
        size_t k;
        while ((k = fread(buf, 1, sizeof(buf), f)) > 0) a.insert(a.end(), buf, buf + k);
        fclose(f);
        size_t i = 0;
        auto field = [&](std::string& out) {
            if (i + 2 > a.size()) return false;
            const size_t n = size_t(a[i] << 8 | a[i + 1]);
            i += 2;
            if (i + n > a.size()) return false;
            out.assign(reinterpret_cast<const char*>(&a[i]), n);
            i += n;
            return true;
        };
        std::string any;
        while (i + 2 <= a.size()) {
            i += 2;   // family
            std::string addr, num, name, d;
            if (!field(addr) || !field(num) || !field(name) || !field(d)) break;
            if (name != "MIT-MAGIC-COOKIE-1") continue;
            if (num == std::to_string(display)) { data = d; return true; }
            if (num.empty() && any.empty()) any = d;
        }
        if (!any.empty()) { data = any; return true; }
        return false;
    }
    bool Setup(const std::string& cookie, std::string& why) {
        const std::string name = cookie.empty() ? "" : "MIT-MAGIC-COOKIE-1";
        Req r('l', 0);
        r.b.resize(1);
        r.U8(0).U16(11).U16(0).U16(uint16_t(name.size())).U16(uint16_t(cookie.size())).U16(0).Bytes(name.data(), name.size()).Pad().Bytes(cookie.data(), cookie.size()).Pad();
        if (!WriteAll(r.b.data(), r.b.size()) || !ReadAtLeast(8)) { why = "the X server closed the connection"; return false; }
        const size_t more = size_t(U16(&in_[6])) * 4;
        if (!ReadAtLeast(8 + more)) { why = "the X server closed the connection"; return false; }
        std::vector<uint8_t> s(in_.begin(), in_.begin() + long(8 + more));
        in_.erase(in_.begin(), in_.begin() + long(8 + more));
        if (s[0] != 1) { why = s[0] == 0 ? "the X server refused the connection: " + std::string(reinterpret_cast<const char*>(&s[8]), std::min<size_t>(s[1], more)) : "the X server wants more authentication"; return false; }
        const uint8_t* d = &s[8];
        idBase_ = U32(d + 4); idMask_ = U32(d + 8);
        const size_t vendor = U16(d + 16);
        maxReq = U16(d + 18);
        const size_t nFormats = d[21];
        imageLsb = d[22] == 0;
        minKey = d[26]; maxKey = d[27];
        const uint8_t* f = d + 32 + ((vendor + 3) & ~size_t(3));
        bool bpp32 = false;
        const uint8_t* scr = f + nFormats * 8;
        if (scr + 40 > s.data() + s.size()) { why = "a bad answer from the X server"; return false; }
        root = U32(scr); screenW = U16(scr + 20); screenH = U16(scr + 22); visual = U32(scr + 32); depth = scr[38];
        for (size_t i = 0; i < nFormats; i++) if (f[i * 8] == depth && f[i * 8 + 1] == 32) bpp32 = true;
        if ((depth != 24 && depth != 32) || !bpp32 || !imageLsb) { why = "the screen's colour format isn't one this window knows (depth " + std::to_string(depth) + ")"; return false; }
        return true;
    }

public:
    uint32_t root = 0, visual = 0;
    uint8_t depth = 0, minKey = 8, maxKey = 255;
    uint16_t screenW = 0, screenH = 0, maxReq = 0;
    bool imageLsb = true, dead = false;
    int keysPerCode = 0;
    std::vector<uint32_t> keymap;
    std::deque<Packet> events;

    int Fd() const { return fd_; }
    ~Conn() { if (fd_ >= 0) close(fd_); }
    bool Open(std::string& why) {
        const char* disp = getenv("DISPLAY");
        if (!disp || !*disp) { why = "no DISPLAY"; return false; }
        const std::string d = disp;
        const size_t colon = d.rfind(':');
        if (colon == std::string::npos || (colon > 0 && d.substr(0, colon) != "unix" && d.substr(0, colon) != "localhost" && d[0] != '/')) { why = "DISPLAY " + d + " isn't a local display"; return false; }
        const int num = atoi(d.c_str() + colon + 1);
        std::string cookie;
        const bool haveCookie = Cookie(num, cookie);
        for (int attempt = 0; attempt < (haveCookie ? 2 : 1); attempt++) {
            const std::string path = "/tmp/.X11-unix/X" + std::to_string(num);
            bool connected = false;
            for (int abstract = 0; abstract < 2 && !connected; abstract++) {
                if (fd_ >= 0) close(fd_);
                fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
                if (fd_ < 0) { why = "no socket"; return false; }
                sockaddr_un a{};
                a.sun_family = AF_UNIX;
                socklen_t len;
                if (abstract) { a.sun_path[0] = 0; memcpy(a.sun_path + 1, path.data(), path.size()); len = socklen_t(offsetof(sockaddr_un, sun_path) + 1 + path.size()); }
                else { memcpy(a.sun_path, path.data(), path.size()); len = socklen_t(offsetof(sockaddr_un, sun_path) + path.size() + 1); }
                connected = connect(fd_, reinterpret_cast<sockaddr*>(&a), len) == 0;
            }
            if (!connected) { why = "can't reach the X server " + path; return false; }
            in_.clear();
            dead = false;
            if (Setup(attempt == 0 && haveCookie ? cookie : std::string(), why)) return true;
        }
        return false;
    }
    uint32_t NewId() { return idBase_ | ((nextId_++ << __builtin_ctz(idMask_ ? idMask_ : 1)) & idMask_); }
    uint16_t Send(Req& r) {
        r.Pad();
        const size_t words = r.b.size() / 4;
        r.b[2] = uint8_t(words); r.b[3] = uint8_t(words >> 8);
        WriteAll(r.b.data(), r.b.size());
        return ++seq_;
    }
    // Waits for the reply to request `seq` (events that come first are kept for later). false = an error.
    bool Reply(uint16_t seq, Packet& out) {
        for (;;) {
            Packet p;
            while (!Take(p)) if (!ReadMore(true)) return false;
            if (p[0] == 1 && U16(&p[2]) == seq) { out = p; return true; }
            if (p[0] == 0 && U16(&p[2]) == seq) return false;
            if (p[0] != 0 && p[0] != 1) events.push_back(p);
        }
    }
    uint32_t Atom(const char* name) {
        Req r(16, 0);
        const uint16_t n = uint16_t(strlen(name));
        r.U16(n).U16(0).Bytes(name, n);
        Packet p;
        return Reply(Send(r), p) ? U32(&p[8]) : 0;
    }
    void Prop(uint32_t win, uint32_t prop, uint32_t type, int format, const void* data, uint32_t count) {
        Req r(18, 0);
        r.U32(win).U32(prop).U32(type).U8(uint8_t(format)).U8(0).U16(0).U32(count).Bytes(data, size_t(count) * size_t(format / 8));
        Send(r);
    }
    bool LoadKeymap() {
        Req r(101, 0);
        r.U8(minKey).U8(uint8_t(maxKey - minKey + 1)).U16(0);
        Packet p;
        if (!Reply(Send(r), p)) return false;
        keysPerCode = p[1];
        keymap.resize((p.size() - 32) / 4);
        for (size_t i = 0; i < keymap.size(); i++) keymap[i] = U32(&p[32 + i * 4]);
        return true;
    }
    uint32_t Keysym(uint8_t code, bool shift) const {
        if (code < minKey || !keysPerCode) return 0;
        const size_t i = size_t(code - minKey) * size_t(keysPerCode);
        if (i + 1 >= keymap.size()) return 0;
        uint32_t s0 = keymap[i], s1 = keysPerCode > 1 ? keymap[i + 1] : 0;
        if (!s1 && s0 >= 'a' && s0 <= 'z') s1 = s0 - 32;
        if (!s1) s1 = s0;
        return shift ? s1 : s0;
    }
    // The whole window picture (0x00RRGGBB rows), in strips that fit a request.
    void PutImage(uint32_t win, uint32_t gc, const uint32_t* px, int w, int h) {
        const size_t maxBytes = (size_t(maxReq ? maxReq : 65535) - 8) * 4;
        int rows = int(maxBytes / (size_t(w) * 4));
        if (rows < 1) rows = 1;
        for (int y = 0; y < h; y += rows) {
            const int n = std::min(rows, h - y);
            Req r(72, 2);
            r.U32(win).U32(gc).U16(uint16_t(w)).U16(uint16_t(n)).U16(0).U16(uint16_t(y)).U8(0).U8(depth).U16(0);
            const size_t at = r.b.size();
            r.b.resize(at + size_t(w) * size_t(n) * 4);
            uint8_t* o = &r.b[at];
            for (int j = 0; j < n; j++)
                for (int i = 0; i < w; i++) {
                    const uint32_t v = px[size_t(y + j) * size_t(w) + size_t(i)] | 0xFF000000u;
                    memcpy(o, &v, 4);
                    o += 4;
                }
            Send(r);
        }
    }
    // Reads what has come (waiting up to `ms`): events go to `events`.
    void Poll(int ms) {
        pollfd p{fd_, POLLIN, 0};
        if (events.empty() && poll(&p, 1, ms) > 0) ReadMore(false);
        Packet q;
        while (Take(q)) if (q[0] != 1 && q[0] != 0) events.push_back(q);
    }
};
}  // namespace x11
#endif
