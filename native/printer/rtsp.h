// The video stream of a printer's camera, as far as it needs no network: the messages of RTSP 1.0 (RFC 2326), signing in (RFC 7616, 7617), the
// description of the stream (SDP), and H.264 out of RTP (RFC 6184). All of it comes from outside: no length in it is believed.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <openssl/evp.h>
#include <string>
#include <utility>
#include <vector>

namespace bambu::rtsp {

constexpr size_t kMaxHead = 16 << 10, kMaxBody = 64 << 10, kMaxPicture = 4 << 20;

inline std::string lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A'; return s; }
inline std::string trim(const std::string& s) { const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t"); return a == std::string::npos ? "" : s.substr(a, b - a + 1); }
/** The lines of a text, without their ends; anything else that is no letter becomes a space. */
inline std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> r; for (size_t a = 0; a < text.size();) { const size_t e = std::min(text.find('\n', a), text.size()); r.push_back(text.substr(a, e - a)); a = e + 1; }
    for (auto& l : r) { if (!l.empty() && l.back() == '\r') l.pop_back(); for (char& c : l) if ((unsigned char)c < 32 || c == 127) c = ' '; }
    return r;
}

/** What the camera sends: an answer (status), a request of its own (status 0), or a packet of a channel. */
struct Message {
    int channel = -1, status = 0; std::vector<std::pair<std::string, std::string>> heads; std::string body;
    std::string head(const char* name) const { for (auto& [k, v] : heads) if (k == name) return v; return ""; }
};
/** One whole message off the front of `in`. 1: got one; 0: more is needed; -1: this is not RTSP. */
inline int take(std::string& in, Message* m) {
    in.erase(0, std::min(in.find_first_not_of("\r\n"), in.size())); *m = {}; if (in.empty()) return 0;
    if (in[0] == '$') {
        if (in.size() < 4) return 0;
        const size_t n = (size_t)(unsigned char)in[2] << 8 | (unsigned char)in[3]; if (in.size() < 4 + n) return 0;
        m->channel = (unsigned char)in[1]; m->body.assign(in, 4, n); in.erase(0, 4 + n); return 1;
    }
    const size_t end = in.find("\r\n\r\n"); if (end == std::string::npos ? in.size() > kMaxHead : end > kMaxHead) return -1;
    if (end == std::string::npos) return in.find_first_of("\r\n") == std::string::npos || in.find("RTSP/1.") < in.find_first_of("\r\n") ? 0 : -1;
    const auto l = lines(in.substr(0, end)); size_t n = 0;
    if (l[0].compare(0, 7, "RTSP/1.") == 0) { const size_t s = l[0].find(' '); m->status = s == std::string::npos ? 0 : std::atoi(l[0].c_str() + s); if (m->status < 100 || m->status > 999) return -1; }
    else if (l[0].find(" RTSP/1.") == std::string::npos) return -1;
    for (size_t i = 1; i < l.size(); ++i) if (const size_t c = l[i].find(':'); c != std::string::npos) m->heads.push_back({lower(trim(l[i].substr(0, c))), trim(l[i].substr(c + 1))});
    if (const std::string s = m->head("content-length"); !s.empty()) {
        if (s.size() > 6 || s.find_first_not_of("0123456789") != std::string::npos || (n = std::strtoul(s.c_str(), nullptr, 10)) > kMaxBody) return -1;
    }
    if (in.size() < end + 4 + n) return 0;
    m->body.assign(in, end + 4, n); in.erase(0, end + 4 + n); return 1;
}

// ---- signing in
inline std::string hash(const EVP_MD* how, const std::string& s) {
    unsigned char d[EVP_MAX_MD_SIZE]; unsigned n = 0; std::string r; if (EVP_Digest(s.data(), s.size(), d, &n, how, nullptr) != 1) return "";
    for (unsigned i = 0; i < n; ++i) { r += "0123456789abcdef"[d[i] >> 4]; r += "0123456789abcdef"[d[i] & 15]; }
    return r;
}
inline std::string base64(const std::string& s) { std::string r((s.size() + 2) / 3 * 4 + 1, 0); r.resize(EVP_EncodeBlock((unsigned char*)&r[0], (const unsigned char*)s.data(), (int)s.size())); return r; }
inline std::string unbase64(const std::string& s) {
    std::string r; unsigned v = 0; int bits = 0; static const std::string set = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (char c : s) { if (c == '=') break; const size_t i = set.find(c); if (i == std::string::npos) return ""; v = v << 6 | (unsigned)i; if ((bits += 6) >= 8) r += char(v >> (bits -= 8) & 255); }
    return r;
}
/** name=value, name="value", ... */
inline std::string value(const std::string& s, const std::string& name) {
    for (size_t i = 0; i < s.size();) {
        i = s.find_first_not_of(" ,;\t", i); if (i == std::string::npos) break;
        const size_t e = s.find_first_of("=,;", i); if (e == std::string::npos) break;
        const std::string k = lower(trim(s.substr(i, e - i))); std::string v; i = e + 1; if (s[e] != '=') continue;
        if (i < s.size() && s[i] == '"') { for (++i; i < s.size() && s[i] != '"'; ++i) { if (s[i] == '\\' && i + 1 < s.size()) ++i; v += s[i]; } ++i; }
        else { const size_t f = std::min(s.find_first_of(",;", i), s.size()); v = trim(s.substr(i, f - i)); i = f; }
        if (k == name) return v;
    }
    return "";
}
/** The "Authorization" for one request, from what the camera wants (its 401). A digest if it takes one. Empty: it wants something else. */
inline std::string signIn(const Message& wants, const std::string& method, const std::string& url, const std::string& user, const std::string& code, int count = 1, const std::string& once = "0a4f113b") {
    const auto quote = [](const std::string& s) { std::string r = "\""; for (char c : s) { if (c == '"' || c == '\\') r += '\\'; r += c; } return r + '"'; };
    bool basic = false; const EVP_MD* how = nullptr; std::string digest;
    for (auto& [k, v] : wants.heads) if (k == "www-authenticate") {
        const std::string kind = lower(v.substr(0, v.find(' '))); if (kind == "basic") basic = true;
        if (kind != "digest" || how) continue;
        const std::string d = v.substr(6), a = lower(value(d, "algorithm")), q = "," + lower(value(d, "qop")) + ","; std::string qop = q; qop.erase(std::remove(qop.begin(), qop.end(), ' '), qop.end());
        how = a.empty() || a == "md5" ? EVP_md5() : a == "sha-256" ? EVP_sha256() : nullptr; if (!how || (qop != ",," && qop.find(",auth,") == std::string::npos)) { how = nullptr; continue; }
        const std::string realm = value(d, "realm"), nonce = value(d, "nonce"), one = hash(how, user + ":" + realm + ":" + code), two = hash(how, method + ":" + url);
        char nc[9]; std::snprintf(nc, sizeof nc, "%08x", count); const bool plain = qop == ",,";
        digest = "Digest username=" + quote(user) + ", realm=" + quote(realm) + ", nonce=" + quote(nonce) + ", uri=" + quote(url) + ", response=\"" + hash(how, one + ":" + nonce + ":" + (plain ? "" : std::string(nc) + ":" + once + ":auth:") + two) + "\"";
        if (!a.empty()) digest += ", algorithm=" + value(d, "algorithm");
        if (!plain) digest += std::string(", qop=auth, nc=") + nc + ", cnonce=\"" + once + "\"";
        if (const std::string o = value(d, "opaque"); !o.empty()) digest += ", opaque=" + quote(o);
    }
    return !digest.empty() ? digest : basic ? "Basic " + base64(user + ":" + code) : "";
}

// ---- the description of the stream
/** Where a track is asked for. Empty: that is no address. */
inline std::string resolve(const std::string& base, const std::string& control) {
    if (control.size() > 1024 || base.size() > 1024 || control.find(' ') != std::string::npos || base.find(' ') != std::string::npos) return "";
    if (control.empty() || control == "*") return base;
    if (control.find("://") != std::string::npos) return control;
    if (control[0] == '/') { const size_t at = base.find('/', base.find("://") + 3); return base.substr(0, at) + control; }
    return base + (!base.empty() && base.back() == '/' ? "" : "/") + control;
}
/** The first H.264 video, else the first video of another kind. sets: its parameter sets, with start codes. */
struct Track { bool video = false; std::string codec, control, sets, whole = "*"; int type = -1; };
inline const std::string& mark() { static const std::string s("\0\0\0\1", 4); return s; }
inline Track describe(const std::string& sdp) {
    std::vector<Track> all; std::string whole = "*"; bool head = true, video = false;
    for (const std::string& l : lines(sdp)) {
        const auto of = [&](const char* start) { const std::string s = start; return l.compare(0, s.size(), s) == 0 ? l.substr(s.size()) : ""; };
        if (l.compare(0, 2, "m=") == 0) {                       // m=video 0 RTP/AVP 96
            head = false; video = l.compare(0, 8, "m=video ") == 0; if (!video) continue;
            Track t; t.video = true; const size_t a = l.find(' ', 8), b = a == std::string::npos ? a : l.find(' ', a + 1);
            t.codec = a == std::string::npos ? "?" : l.substr(a + 1, b == std::string::npos ? b : b - a - 1); if (t.codec == "RTP/AVP" || t.codec == "RTP/AVP/TCP") t.codec = "?"; else video = false;     // (another way to send it)
            t.type = b == std::string::npos ? -1 : std::atoi(l.c_str() + b); all.push_back(t); continue;
        }
        const std::string c = trim(of("a=control:")); if (head && !c.empty()) whole = c;
        if (!video) continue;
        Track& t = all.back(); if (!c.empty()) t.control = c;
        if (const std::string m = of("a=rtpmap:"); !m.empty() && std::atoi(m.c_str()) == t.type) if (const size_t s = m.find(' '); s != std::string::npos) { t.codec = m.substr(s + 1, m.find('/', s) - s - 1); for (char& k : t.codec) if (k >= 'a' && k <= 'z') k -= 'a' - 'A'; }
        if (const std::string f = of("a=fmtp:"); !f.empty() && std::atoi(f.c_str()) == t.type) if (const size_t s = f.find(' '); s != std::string::npos) {
            const std::string given = f.substr(s); if (value(given, "packetization-mode") == "2") t.codec = "interleaved H.264";
            std::string sets; const size_t p = lower(given).find("sprop-parameter-sets="); if (p != std::string::npos) sets = given.substr(p + 21, given.find_first_of("; ", p) - p - 21);
            for (size_t i = 0; i < sets.size();) { const size_t e = std::min(sets.find(',', i), sets.size()); const std::string n = unbase64(sets.substr(i, e - i)); if (!n.empty() && ((n[0] & 31) == 7 || (n[0] & 31) == 8)) t.sets += mark() + n; i = e + 1; }
        }
    }
    Track r; for (const Track& t : all) if (!r.video || (r.codec != "H264" && t.codec == "H264")) r = t;
    r.whole = whole; return r;
}

// ---- H.264
class Bits {
public:
    /** The bits of a unit, without the bytes that only keep start codes out of it. */
    Bits(const std::string& nal, size_t most) { int zeros = 0; for (size_t i = 1; i < nal.size() && b.size() < most; ++i) { if (zeros >= 2 && nal[i] == 3) { zeros = 0; continue; } zeros = nal[i] ? 0 : zeros + 1; b += nal[i]; } }
    unsigned u(int n) { unsigned r = 0; for (; n > 0; --n, ++at) { if (at / 8 >= b.size()) { over = true; return 0; } r = r << 1 | ((unsigned char)b[at / 8] >> (7 - at % 8) & 1); } return r; }
    unsigned ue() { int z = 0; while (!over && z < 32 && !u(1)) ++z; if (over || z >= 32) { over = true; return 0; } return z ? (1u << z) - 1 + u(z) : 0; }
    int se() { const unsigned v = ue(); return v & 1 ? (int)(v / 2 + 1) : -(int)(v / 2); }
    bool over = false;
private:
    std::string b; size_t at = 0;
};
struct Size { int w = 0, h = 0; };
/** The size of the pictures, from a sequence parameter set (H.264, 7.3.2.1). Zero: not readable, or nothing a camera sends. */
inline Size sizeOf(const std::string& sps) {
    Bits b(sps, 512); const unsigned profile = b.u(8); b.u(16); b.ue(); unsigned chroma = 1;
    for (unsigned p : {100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135}) if (p == profile) {
        chroma = b.ue(); if (chroma == 3) b.u(1); b.ue(); b.ue(); b.u(1);
        if (b.u(1)) for (int i = 0; i < (chroma != 3 ? 8 : 12); ++i) if (b.u(1)) for (int j = 0, last = 8, next = 8; j < (i < 6 ? 16 : 64) && !b.over; ++j) { if (next) next = (last + b.se() % 256 + 256) % 256; last = next ? next : last; }
        break;
    }
    b.ue(); const unsigned order = b.ue();
    if (order == 0) b.ue(); else if (order == 1) { b.u(1); b.se(); b.se(); const unsigned n = b.ue(); if (n > 255) return {}; for (unsigned i = 0; i < n; ++i) b.se(); }
    b.ue(); b.u(1); const unsigned w = b.ue(), h = b.ue(), frames = b.u(1); if (!frames) b.u(1);
    b.u(1); unsigned cut[4] = {}; if (b.u(1)) for (unsigned& c : cut) c = b.ue();
    if (b.over || chroma > 3 || w >= 512 || h >= 512) return {};
    for (unsigned c : cut) if (c > 8192) return {};
    const int x = chroma == 1 || chroma == 2 ? 2 : 1, y = (chroma == 1 ? 2 : 1) * (2 - (int)frames), wide = 16 * ((int)w + 1), tall = 16 * ((int)h + 1) * (2 - (int)frames);
    const Size s{wide - x * (int)(cut[0] + cut[1]), tall - y * (int)(cut[2] + cut[3])}; return s.w < 16 || s.h < 16 ? Size{} : s;
}

/** Whole pictures out of RTP packets, as a decoder takes them (with start codes). One that misses a part is left out, and so are those that build on it: all up to the next that stands alone. */
class Pictures {
public:
    /** alone: this picture needs no other; only then its size is given (zero: not readable). */
    using OnPicture = std::function<void(const std::string& data, bool alone, Size size)>;
    Pictures(int type, std::string sets, OnPicture f) : type(type), sets(std::move(sets)), give(std::move(f)) { for (size_t at = 0; at < this->sets.size() && sps.empty();) { const size_t a = at + 4, e = std::min(this->sets.find(mark(), a), this->sets.size()); if ((this->sets[a] & 31) == 7) sps = this->sets.substr(a, e - a); at = e; } }
    void packet(const std::string& p) {
        const auto* b = (const unsigned char*)p.data(); size_t n = p.size(), at = 12; if (n < 12 || b[0] >> 6 != 2 || (b[1] & 127) != type) return;
        const int seq = b[2] << 8 | b[3]; const uint32_t time = (uint32_t)b[4] << 24 | b[5] << 16 | b[6] << 8 | b[7]; const bool gap = last >= 0 && seq != ((last + 1) & 0xFFFF);
        if (seq == last) return;                                                // the same one again
        last = seq; if (gap) broken = wait = true;
        if (time != now) { end(); now = time; done = false; } else if (done) marks = false;      // (its "last packet" was not the last: some mark every part)
        at += (b[0] & 15) * 4; if (b[0] & 16) { if (at + 4 > n) { broken = true; return; } at += 4 + 4 * ((size_t)b[at + 2] << 8 | b[at + 3]); }
        if (b[0] & 32) n -= std::min<size_t>(n, b[n - 1]);                      // padding
        if (at < n) payload(b + at, n - at); else if (at > n) broken = true;
        if (b[1] & 128 && marks && slices) { end(); done = true; }              // the picture's last packet
    }
private:
    void payload(const unsigned char* b, size_t n) {
        const int kind = b[0] & 31; if (open && kind != 28) { broken = true; open = false; }
        if (kind >= 1 && kind <= 23) nal(std::string((const char*)b, n));
        else if (kind == 24) for (size_t i = 1; i < n;) {                       // several small ones
            const size_t k = i + 2 <= n ? (size_t)b[i] << 8 | b[i + 1] : 0; if (!k || i + 2 + k > n) { broken = true; return; }
            nal(std::string((const char*)b + i + 2, k)); i += 2 + k;
        } else if (kind == 28 && n >= 2) {                                      // a part of a big one
            if (b[1] & 128) { if (open) broken = true; open = true; part.assign(1, char((b[0] & 0xE0) | (b[1] & 31))); } else if (!open) { broken = true; return; }
            if (part.size() + n > kMaxPicture) { broken = true; open = false; part.clear(); return; }
            part.append((const char*)b + 2, n - 2); if (b[1] & 64) { open = false; nal(part); }
        } else broken = true;                                                   // nothing that packetization modes 0 and 1 have
    }
    void nal(const std::string& n) {
        const int kind = n[0] & 31; if (kind == 9 || kind == 12) return;        // delimiter, filler
        if (kind == 7) { if (n != sps) { sps = n; sets = mark() + n; } own = true; }
        if (kind == 8 && sets.find(mark() + n) == std::string::npos && sets.size() + n.size() < 65536) sets += mark() + n;
        if (kind >= 1 && kind <= 5) {
            Bits b(n, 16); if (!slices++) { if (b.ue() != 0) broken = true; alone = kind == 5 || (own && b.ue() % 5 == 2); }        // it starts at the first block, or its beginning is lost; an I picture after its sets
        }
        if (unit.size() + n.size() + 4 > kMaxPicture) { broken = true; unit.clear(); return; }
        unit += mark() + n;
    }
    void end() {
        const bool good = slices && !broken && !open;
        if (good && (alone || !wait)) { wait = false; give(alone && !own ? sets + unit : unit, alone, alone ? sizeOf(sps) : Size{}); }
        else if (slices || broken || open) wait = true;
        unit.clear(); part.clear(); slices = 0; open = broken = own = alone = false;
    }
    const int type; std::string sets, sps; OnPicture give;
    std::string unit, part; int last = -1, slices = 0; uint32_t now = 0; bool open = false, broken = false, own = false, alone = false, wait = true, done = false, marks = true;
};

} // namespace bambu::rtsp
