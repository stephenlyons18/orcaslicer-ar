#include "bambu.h"
#include "rtsp.h"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <netdb.h>
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509_vfy.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace bambu {
namespace {
using Clock = std::chrono::steady_clock;
constexpr int kConnectMs = 5000, kAnswerMs = 15000, kKeepAliveS = 20, kSilentS = 45;
constexpr size_t kMaxPacket = 4 << 20;           // a full report is some 10 to 60 kB

int left(Clock::time_point until) { return std::max(0, (int)std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count()); }

struct Fd {
    int fd = -1;
    Fd() = default; explicit Fd(int f) : fd(f) {} Fd(const Fd&) = delete; Fd& operator=(const Fd&) = delete;
    ~Fd() { reset(); } void reset(int f = -1) { if (fd >= 0) ::close(fd); fd = f; }
};

Error dial(const std::string& host, int port, Fd* out) {
    addrinfo hint{}, *list = nullptr; hint.ai_family = AF_UNSPEC; hint.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hint, &list) != 0 || !list) return {Why::Unreachable, "There is no address \"" + host + "\"."};
    Error e{Why::Unreachable, "Nothing answers at " + host + ". Is the printer on, and in the same network?"};
    for (auto* a = list; a && e; a = a->ai_next) {
        Fd s(::socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol)); if (s.fd < 0) continue;
        fcntl(s.fd, F_SETFL, fcntl(s.fd, F_GETFL) | O_NONBLOCK); int one = 1; setsockopt(s.fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        unsigned unheard = 10000; setsockopt(s.fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &unheard, sizeof unheard);      // a command must not arrive long after it was given
        if (::connect(s.fd, a->ai_addr, a->ai_addrlen) != 0) {
            if (errno != EINPROGRESS) continue;
            pollfd q{s.fd, POLLOUT, 0}; if (::poll(&q, 1, kConnectMs) != 1) continue;
            int err = 0; socklen_t n = sizeof err; getsockopt(s.fd, SOL_SOCKET, SO_ERROR, &err, &n);
            if (err) { if (err == ECONNREFUSED) e.text = host + " refuses the connection. Are LAN Only mode and Developer Mode on?"; continue; }
        }
        out->reset(s.fd); s.fd = -1; e = {};
    }
    freeaddrinfo(list); return e;
}

SSL_CTX* context() {
    static SSL_CTX* c = [] {
        struct sigaction now{}; if (sigaction(SIGPIPE, nullptr, &now) == 0 && now.sa_handler == SIG_DFL) std::signal(SIGPIPE, SIG_IGN);   // a printer switched off must not end the app (Android ignores it already)
        SSL_CTX* x = SSL_CTX_new(TLS_client_method()); SSL_CTX_set_min_proto_version(x, TLS1_2_VERSION);
        // OpenSSL's own check cannot fit: the certificate's name is a serial number, not a host. Tls::open checks it instead.
        SSL_CTX_set_verify(x, SSL_VERIFY_NONE, nullptr); SSL_CTX_set_security_level(x, 1);
        SSL_CTX_set_mode(x, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER); return x;
    }();
    return c;
}
struct FreeCert { void operator()(X509* x) const { X509_free(x); } };
struct FreeSession { void operator()(SSL_SESSION* s) const { SSL_SESSION_free(s); } };
using Cert = std::unique_ptr<X509, FreeCert>;
using Session = std::unique_ptr<SSL_SESSION, FreeSession>;

std::string fingerprint(X509* x) {
    unsigned char d[EVP_MAX_MD_SIZE]; unsigned n = 0; std::string s; char b[3];
    if (x && X509_digest(x, EVP_sha256(), d, &n)) for (unsigned i = 0; i < n; ++i) { std::snprintf(b, sizeof b, "%02x", d[i]); s += b; }
    return s;
}

/** A TLS connection with time limits. Nothing is sent over it before the certificate is known to be right. */
class Tls {
public:
    ~Tls() { close(); }
    /** pins null: take any certificate (probe only). */
    Error open(const std::string& host, int port, const std::vector<std::string>* pins, SSL_SESSION* resume = nullptr) {
        if (Error e = dial(host, port, &sock)) return e;
        ssl = SSL_new(context()); SSL_set_fd(ssl, sock.fd); if (resume) SSL_set_session(ssl, resume);
        const auto until = Clock::now() + std::chrono::milliseconds(kConnectMs * 2);
        for (;;) {
            ERR_clear_error(); const int r = SSL_connect(ssl); if (r == 1) break;
            if (!wait(SSL_get_error(ssl, r), left(until))) return {Why::NotAPrinter, host + " answers, but not like a Bambu printer in Developer Mode."};
        }
        cert.reset(SSL_get_peer_certificate(ssl));
        if (!cert) return {Why::NotAPrinter, host + " shows no certificate."};
        if (pins && std::find(pins->begin(), pins->end(), fingerprint(cert.get())) == pins->end())
            return {Why::WrongPrinter, "This is not the printer you connected to before: its certificate is a different one. If the printer was reset or replaced, connect to it anew."};
        return {};
    }
    /** Some bytes; 0: none within `ms`; -1: closed or broken. `also`: a descriptor that ends the wait. */
    int read(void* to, int n, int ms, int also = -1) {
        const auto until = Clock::now() + std::chrono::milliseconds(ms);
        for (;;) {
            ERR_clear_error(); const int r = SSL_read(ssl, to, n); if (r > 0) return r;
            const int e = SSL_get_error(ssl, r); if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) return -1;
            pollfd q[2] = {{sock.fd, short(e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT), 0}, {also, POLLIN, 0}};
            const int k = ::poll(q, also >= 0 ? 2 : 1, left(until)); if (k < 0 && errno != EINTR) return -1;
            if (k == 0 || (also >= 0 && q[1].revents)) return 0;
        }
    }
    bool write(const void* from, size_t n, int ms = kAnswerMs) {
        const char* c = (const char*)from; const auto until = Clock::now() + std::chrono::milliseconds(ms);
        while (n) {
            ERR_clear_error(); const int r = SSL_write(ssl, c, (int)std::min<size_t>(n, 1 << 14));
            if (r > 0) { c += r; n -= r; } else if (!wait(SSL_get_error(ssl, r), left(until))) return false;
        }
        return true;
    }
    /** Says that all is sent. Some printers never answer it, so nobody waits long. */
    void finish() { if (!ssl) return; ERR_clear_error(); if (SSL_shutdown(ssl) == 0) { char b[64]; for (int i = 0; i < 4 && read(b, sizeof b, 500) > 0; ++i) {} } }
    void close() { if (ssl) SSL_free(ssl); ssl = nullptr; sock.reset(); }
    Session session() const { return Session(SSL_get1_session(ssl)); }
    X509* peer() const { return cert.get(); }
    STACK_OF(X509)* chain() const { return SSL_get_peer_cert_chain(ssl); }
private:
    bool wait(int e, int ms) {
        if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) return false;
        pollfd q{sock.fd, short(e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT), 0}; int k;
        do k = ::poll(&q, 1, ms); while (k < 0 && errno == EINTR);
        return k == 1;
    }
    Fd sock; SSL* ssl = nullptr; Cert cert;
};

bool signedByBambu(const Tls& t, const std::string& roots) {
    if (roots.empty()) return false;
    X509_STORE* store = X509_STORE_new(); X509_STORE_CTX* c = X509_STORE_CTX_new(); bool ok = false;
    if (X509_STORE_load_locations(store, roots.c_str(), nullptr) == 1 && X509_STORE_CTX_init(c, store, t.peer(), t.chain()) == 1) {
        // a headset's or a printer's clock may be off; the pin is what counts afterwards
        X509_VERIFY_PARAM_set_flags(X509_STORE_CTX_get0_param(c), X509_V_FLAG_NO_CHECK_TIME | X509_V_FLAG_PARTIAL_CHAIN);
        ok = X509_verify_cert(c) == 1;
    }
    X509_STORE_CTX_free(c); X509_STORE_free(store); ERR_clear_error(); return ok;
}

// ---- MQTT 3.1.1, as much as a client needs
std::string str16(const std::string& s) { std::string r; r += char(s.size() >> 8); r += char(s.size() & 255); return r + s; }
std::string packet(int head, const std::string& body) {
    std::string r(1, char(head)); size_t n = body.size();
    do { r += char((n & 127) | (n > 127 ? 128 : 0)); n >>= 7; } while (n);
    return r + body;
}
/** One whole packet off the front of `in`. 1: got one; 0: more is needed; -1: this is not MQTT. */
int take(std::string& in, int* head, std::string* body) {
    size_t n = 0, i = 1; int shift = 0;
    for (;; ++i, shift += 7) { if (i > 4) return -1; if (i >= in.size()) return 0; n |= size_t(in[i] & 127) << shift; if (!(in[i] & 128)) break; }
    if (n > kMaxPacket) return -1;
    if (in.size() < i + 1 + n) return 0;
    *head = (unsigned char)in[0]; body->assign(in, i + 1, n); in.erase(0, i + 1 + n); return 1;
}
} // namespace

Error probe(const std::string& host, int mqtt, int ftps, const std::string& roots, Identity* who) {
    Identity id; id.genuine = true;
    for (int port : {mqtt, ftps}) {
        Tls t; if (Error e = t.open(host, port, nullptr)) return e;
        char cn[128] = {}; if (X509_NAME_get_text_by_NID(X509_get_subject_name(t.peer()), NID_commonName, cn, sizeof cn) <= 0) return {Why::NotAPrinter, "The certificate at " + host + " names no printer."};
        const std::string serial = cn, pin = fingerprint(t.peer());
        // it becomes part of an MQTT topic: letters and digits only
        if (serial.size() < 8 || !std::all_of(serial.begin(), serial.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }))
            return {Why::NotAPrinter, "The device at " + host + " is not a Bambu printer."};
        if (!id.serial.empty() && id.serial != serial) return {Why::NotAPrinter, "Two different devices answer at " + host + "."};
        id.serial = serial; id.genuine = id.genuine && signedByBambu(t, roots);
        if (std::find(id.pins.begin(), id.pins.end(), pin) == id.pins.end()) id.pins.push_back(pin);
    }
    *who = id; return {};
}

// ---- status and commands
Link::Link(Printer printer, OnState s, OnReport r) : p(std::move(printer)), onState(std::move(s)), onReport(std::move(r)) {
    if (::pipe2(wake, O_CLOEXEC | O_NONBLOCK) != 0) wake[0] = wake[1] = -1;
    thread = std::thread([this] { run(); });
}
Link::~Link() { stop = true; if (wake[1] >= 0) (void)!::write(wake[1], "x", 1); thread.join(); for (int f : wake) if (f >= 0) ::close(f); }

bool Link::send(std::string json) {
    std::lock_guard<std::mutex> l(m); if (!up) return false;
    out.push_back(std::move(json)); if (wake[1] >= 0) (void)!::write(wake[1], "x", 1); return true;
}
bool Link::pause(int ms) {
    const auto until = Clock::now() + std::chrono::milliseconds(ms);
    while (!stop && left(until) > 0) { pollfd q{wake[0], POLLIN, 0}; ::poll(&q, 1, left(until)); char b[16]; while (::read(wake[0], b, sizeof b) > 0) {} }
    return !stop;
}
void Link::run() {
    for (int wait = 1000; !stop; wait = std::min(wait * 2, 30000)) {
        onState(State::Connecting, {}); const auto t = Clock::now(); const Error e = session(); bool was;
        { std::lock_guard<std::mutex> l(m); was = up; up = false; out.clear(); }                                // what was not sent is dropped
        if (stop) break;
        // the same code or certificate would be refused again, and repeated wrong codes may lock the printer
        if (e.why == Why::WrongCode || e.why == Why::WrongPrinter) { onState(State::Failed, e); return; }
        if (was && Clock::now() - t > std::chrono::seconds(30)) wait = 1000;
        onState(State::Waiting, e); if (!pause(wait)) break;
    }
    onState(State::Off, {});
}
Error Link::session() {
    Tls t; if (Error e = t.open(p.host, p.mqtt, &p.pins)) return e;
    std::string id = "orcaslicer-ar-"; { unsigned char r[6]; FILE* f = std::fopen("/dev/urandom", "rb"); if (f) { if (std::fread(r, 1, 6, f) == 6) for (int c : r) { char b[3]; std::snprintf(b, 3, "%02x", c); id += b; } std::fclose(f); } }
    // clean session, user name, password
    const std::string hello = str16("MQTT") + std::string({char(4), char(0xC2), char(0), char(kKeepAliveS * 2)}) + str16(id) + str16("bblp") + str16(p.code);
    const Error lost{Why::Lost, "The connection to the printer was lost."};
    if (!t.write(packet(0x10, hello).data(), packet(0x10, hello).size())) return lost;
    std::string in, body; int head = 0; char buf[16384]; bool greeted = false; const std::string topic = "device/" + p.serial;
    auto heard = Clock::now(), pinged = heard; const auto start = heard;
    auto publish = [&](const std::string& json) { const std::string k = packet(0x30, str16(topic + "/request") + json); return t.write(k.data(), k.size()); };
    while (!stop) {
        const int n = t.read(buf, sizeof buf, 1000, wake[0]);
        if (n < 0) return greeted ? lost : Error{Why::Refused, "The printer closes the connection. Check the access code, and that Developer Mode is on."};
        if (n > 0) { in.append(buf, n); heard = Clock::now(); }
        for (int k; (k = take(in, &head, &body)) != 0;) {
            if (k < 0) return {Why::NotAPrinter, "The device at " + p.host + " sends something else than a printer does."};
            const int kind = head >> 4;
            if (kind == 2) {
                const int code = body.size() > 1 ? body[1] : 255;
                if (code == 4 || code == 5) return {Why::WrongCode, "The printer does not accept this access code. It is on the printer's screen, under LAN Only mode."};
                if (code) return {Why::Refused, "The printer refuses the connection (" + std::to_string(code) + ")."};
                const std::string sub = packet(0x82, std::string("\0\1", 2) + str16(topic + "/report") + std::string(1, '\0')); if (!t.write(sub.data(), sub.size())) return lost;
            } else if (kind == 9) {
                if (body.size() < 3 || (unsigned char)body[2] > 2) return {Why::Refused, "The printer does not give its status. Is Developer Mode on?"};
                greeted = true; { std::lock_guard<std::mutex> l(m); up = true; } onState(State::Connected, {});
                if (!publish(R"({"pushing":{"sequence_id":"0","command":"pushall"}})") || !publish(R"({"info":{"sequence_id":"0","command":"get_version"}})")) return lost;
            } else if (kind == 3) {
                size_t at = body.size() < 2 ? body.size() + 1 : 2 + ((unsigned char)body[0] << 8 | (unsigned char)body[1]); const int qos = head >> 1 & 3;
                if (qos && at + 2 <= body.size()) { const std::string ack = packet(0x40, body.substr(at, 2)); if (!t.write(ack.data(), ack.size())) return lost; }
                if (qos) at += 2;
                if (at <= body.size() && onReport) onReport(body.substr(at));
            }
        }
        const auto now = Clock::now();
        if (!greeted && now - start > std::chrono::milliseconds(kAnswerMs)) return {Why::Refused, "The printer does not answer."};
        if (now - heard > std::chrono::seconds(kSilentS)) return lost;
        if (now - pinged > std::chrono::seconds(kKeepAliveS)) { pinged = now; if (!t.write("\xC0\0", 2)) return lost; }
        std::vector<std::string> todo; { std::lock_guard<std::mutex> l(m); todo.swap(out); char b[16]; while (::read(wake[0], b, sizeof b) > 0) {} }
        for (auto& j : todo) if (!publish(j)) return lost;
    }
    (void)t.write("\xE0\0", 2, 200); return {};
}

// ---- the camera: github.com/Doridian/OpenBambuAPI, video.md
Camera::Camera(Printer printer, std::string r, OnPicture picture, OnState state, OnVideo video) : p(std::move(printer)), roots(std::move(r)), onPicture(std::move(picture)), onState(std::move(state)), onVideo(std::move(video)) {
    if (::pipe2(wake, O_CLOEXEC | O_NONBLOCK) != 0) wake[0] = wake[1] = -1;
    thread = std::thread([this] { run(); });
}
Camera::~Camera() { stop = true; if (wake[1] >= 0) (void)!::write(wake[1], "x", 1); thread.join(); for (int f : wake) if (f >= 0) ::close(f); }
void Camera::run() {
    for (int wait = 2000; !stop; wait = std::min(wait * 2, 30000)) {
        seen = false; const Error e = onVideo ? stream() : pictures(); if (stop) return;
        onState(e); if (e.why == Why::WrongCode || e.why == Why::WrongPrinter || e.why == Why::Unsupported) return;
        if (seen) wait = 2000;
        pollfd q{wake[0], POLLIN, 0}; ::poll(&q, 1, wait);          // (only stopping wakes it)
    }
}
/** A connection to one of the camera's ports, once it is certain that it leads to this printer. */
static Error meet(Tls& t, const Printer& p, int port, const std::string& roots) {
    if (Error e = t.open(p.host, port, nullptr)) return {e.why, "The camera does not answer. Is LAN Only Liveview on, in the printer's settings?"};     // switched off, an H2D closes the connection at once
    char cn[128] = {}; X509_NAME_get_text_by_NID(X509_get_subject_name(t.peer()), NID_commonName, cn, sizeof cn);
    if (std::find(p.pins.begin(), p.pins.end(), fingerprint(t.peer())) == p.pins.end() && !(p.serial == cn && signedByBambu(t, roots)))
        return {Why::WrongPrinter, "The camera shows another certificate than the printer. The access code was not sent to it."};
    return {};
}
Error Camera::pictures() {
    Tls t; if (Error e = meet(t, p, p.camera, roots)) return e;
    if (p.code.size() > 32) return {Why::WrongCode, "The access code is too long."};
    std::string hello("\x40\0\0\0\0\x30\0\0\0\0\0\0\0\0\0\0", 16), user = "bblp", code = p.code; user.resize(32); code.resize(32); hello += user + code;
    const Error lost{Why::Lost, "The camera's picture is interrupted."};
    if (!t.write(hello.data(), hello.size())) return lost;
    const auto fill = [&](std::string& to, size_t n) {               // 1: all of it; 0: stopped or too slow; -1: closed
        to.resize(n); const auto until = Clock::now() + std::chrono::seconds(15);
        for (size_t at = 0; at < n;) { const int r = t.read(&to[at], (int)std::min<size_t>(n - at, 1 << 16), left(until), wake[0]); if (r <= 0) return r; at += r; }
        return 1;
    };
    for (std::string head, jpeg; !stop;) {
        const int r = fill(head, 16);
        if (r <= 0) return r < 0 && !seen ? Error{Why::Refused, "The camera closes the connection. Check the access code, and that LAN Liveview is on."} : lost;
        const auto byte = [&](int i) { return (size_t)(unsigned char)head[i]; }; const size_t n = byte(0) | byte(1) << 8 | byte(2) << 16 | byte(3) << 24;
        if (n < 4 || n > kMaxPacket) return {Why::NotAPrinter, "The camera sends something else than pictures."};
        if (fill(jpeg, n) <= 0) return lost;
        if (jpeg.compare(0, 2, "\xFF\xD8") != 0 || jpeg.compare(n - 2, 2, "\xFF\xD9") != 0) continue;      // not a whole picture
        if (!seen) { seen = true; onState({}); }
        onPicture(jpeg);
    }
    return {};
}
/** It only asks for the stream (OPTIONS, DESCRIBE, SETUP, PLAY) and ends it (TEARDOWN); the pictures come in the same connection. */
Error Camera::stream() {
    using namespace rtsp;
    Tls t; if (Error e = meet(t, p, p.video, roots)) return e;
    // the address never holds the user or the code: the camera asks for them
    std::string base = "rtsps://" + (p.host.find(':') == std::string::npos ? p.host : "[" + p.host + "]") + ":" + std::to_string(p.video) + "/streaming/live/1";
    const Error lost{Why::Lost, "The camera's picture is interrupted."}, odd{Why::NotAPrinter, "The camera sends something else than a video."};
    std::string in, session, once; Message m, wants; int count = 0, tries = 0; bool known = false; char buf[16384]; Error bad; std::unique_ptr<Pictures> video; int channel = 0; auto shown = Clock::now();
    { unsigned char r[8]; if (RAND_bytes(r, sizeof r) != 1) return lost; for (int c : r) { char b[3]; std::snprintf(b, 3, "%02x", c); once += b; } }
    const auto next = [&](Clock::time_point until) {                 // 1: a message; 0: none in time, or stopped; -1: closed; -2: not RTSP
        for (;;) {
            if (const int k = take(in, &m)) return k < 0 ? -2 : 1;
            const int n = stop ? 0 : t.read(buf, sizeof buf, left(until), wake[0]); if (n <= 0) return n; in.append(buf, n);
        }
    };
    const auto say = [&](const std::string& method, const std::string& to, const std::string& more, int ms) {
        std::string l = method + " " + to + " RTSP/1.0\r\nCSeq: " + std::to_string(++count) + "\r\nUser-Agent: OrcaSlicer AR\r\n";
        if (!wants.heads.empty()) l += "Authorization: " + signIn(wants, method, to, "bblp", p.code, ++tries, once) + "\r\n";
        if (!session.empty()) l += "Session: " + session + "\r\n";
        l += more + "\r\n"; return t.write(l.data(), l.size(), ms);
    };
    const auto packet = [&] { if (video && m.channel == channel) video->packet(m.body); };
    const auto ask = [&](const char* method, const std::string& to, const std::string& more = "") -> Error {
        for (int signedIn = wants.heads.empty() ? 0 : 1;;) {
            if (!say(method, to, more, kAnswerMs)) return lost;
            const auto until = Clock::now() + std::chrono::milliseconds(kAnswerMs); int k;
            while ((k = next(until)) == 1 && (m.status == 0 || (!m.head("cseq").empty() && std::atoi(m.head("cseq").c_str()) != count))) { packet(); if (bad) return bad; }
            if (k == -2) return odd;
            if (k < 0) return {Why::Refused, "The camera closes the connection. Check that LAN Only Liveview is on, and that no other program shows this camera."};
            if (k == 0) return {Why::Lost, "The camera does not answer."};
            if (m.status >= 200 && m.status < 300) return {};
            if (m.status == 401 && signIn(m, "", "", "", "").empty()) return {Why::Unsupported, "The camera asks for the access code in a way that this app does not know."};
            // once without the code, once with it; and once more if only the camera's question was too old
            const bool old = known || std::any_of(m.heads.begin(), m.heads.end(), [](auto& h) { return h.first == "www-authenticate" && lower(value(h.second, "stale")) == "true"; });
            if (m.status == 401 && (signedIn == 0 || (signedIn == 1 && old))) { ++signedIn; wants = m; tries = 0; continue; }
            if (m.status == 401 || m.status == 403) return {Why::WrongCode, "The camera does not accept this access code. It is on the printer's screen, under LAN Only mode."};
            if (m.status == 461) return {Why::Unsupported, "The camera does not send its video over this connection."};
            return {Why::Refused, "The camera gives no video (" + std::to_string(m.status) + "). Is LAN Only Liveview on, in the printer's settings?"};
        }
    };
    if (Error e = ask("OPTIONS", base)) return e;
    const std::string alive = m.head("public").find("GET_PARAMETER") != std::string::npos ? "GET_PARAMETER" : "OPTIONS";
    if (Error e = ask("DESCRIBE", base, "Accept: application/sdp\r\n")) return e;
    known = !wants.heads.empty();
    for (const char* h : {"content-location", "content-base"}) if (const std::string b = m.head(h); b.find("://") != std::string::npos && !resolve(b, "").empty()) base = b;
    const Track track = describe(m.body); if (!track.video) return odd;
    if (track.codec != "H264") return {Why::Unsupported, "The camera sends " + (track.codec == "?" ? "another kind of" : track.codec) + " video. This app shows only H.264."};
    const std::string whole = resolve(base, track.whole), one = resolve(base, track.control); if (whole.empty() || one.empty()) return odd;
    if (Error e = ask("SETUP", one, "Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n")) return e;
    const std::string way = m.head("transport"), s = m.head("session"); session = trim(s.substr(0, s.find(';'))); if (session.empty()) return odd;
    if (lower(way).find("tcp") == std::string::npos) return {Why::Unsupported, "The camera does not send its video over this connection."};
    if (const std::string c = value(way, "interleaved"); !c.empty()) channel = std::atoi(c.c_str());
    const int patience = std::atoi(value(s, "timeout").c_str()), every = std::max(1, std::min(30, (patience > 0 ? patience : 60) / 2));
    video = std::make_unique<Pictures>(track.type, track.sets, [&](const std::string& data, bool alone, Size size) {
        if (bad || stop) return;
        if ((alone && !size.w) || !onVideo(data, size.w, size.h)) { bad = {Why::Unsupported, "This headset cannot decode the camera's video."}; return; }
        shown = Clock::now(); if (!seen) { seen = true; onState({}); }
    });
    if (Error e = ask("PLAY", whole, "Range: npt=0.000-\r\n")) return e;
    for (auto told = Clock::now(); !stop && !bad;) {
        const int k = next(Clock::now() + std::chrono::seconds(1)); if (k < 0) return k == -2 ? odd : lost;
        if (k > 0) packet();
        const auto now = Clock::now(); if (now - shown > std::chrono::seconds(15)) { bad = lost; break; }
        if (now - told > std::chrono::seconds(every)) { told = now; if (!say(alive, whole, "", kAnswerMs)) return lost; }        // else the camera takes us for gone; what it answers does not matter
    }
    (void)say("TEARDOWN", whole, "", 200); return bad;              // some cameras serve only one viewer: make room for the next
}

// ---- files
std::string modelOf(const std::string& serial) {      // wiki.bambulab.com/en/general/find-sn
    static const std::pair<const char*, const char*> known[] = {{"00M", "X1 Carbon"}, {"03W", "X1E"}, {"01S", "P1P"}, {"01P", "P1S"}, {"039", "A1"}, {"030", "A1 mini"}, {"094", "H2D"}, {"239", "H2D Pro"}};
    if (serial.size() == 15) for (auto& [start, model] : known) if (serial.compare(0, 3, start) == 0) return std::string("Bambu Lab ") + model;
    return "";
}

std::string safeName(const std::string& name) {
    std::string s; for (unsigned char c : name) s += c < 32 || c == 127 || std::strchr("/\\:*?\"<>|%#&'`$;", c) ? '_' : char(c);
    while (!s.empty() && (s[0] == '.' || s[0] == ' ' || s[0] == '-')) s.erase(0, 1);
    size_t dot = s.size();
    for (const char* e : {".gcode.3mf", ".3mf", ".gcode"}) { const size_t n = std::strlen(e); if (s.size() >= n && s.compare(s.size() - n, n, e) == 0) { dot = s.size() - n; break; } }
    std::string stem = s.substr(0, dot), end = s.substr(dot); size_t cut = std::min<size_t>(stem.size(), 100);
    while (cut < stem.size() && cut && ((unsigned char)stem[cut] & 0xC0) == 0x80) --cut;      // not inside a UTF-8 letter
    stem.resize(cut); return (stem.empty() ? "plate" : stem) + end;
}

namespace {
const Error kLostFile{Why::Lost, "The connection was lost while the file was on its way."};
/** One FTPS session: logged in, ready for a transfer. */
struct Ftp {
    const Printer& p; Tls c; std::string in; char buf[16384];
    // an answer: "226 text", or "226-text" and more lines up to "226 text"
    int answer(std::string* text = nullptr, int ms = kAnswerMs) {
        const auto until = Clock::now() + std::chrono::milliseconds(ms); std::string first;
        for (;;) {
            size_t e; while ((e = in.find('\n')) != std::string::npos) {
                std::string l = in.substr(0, e); in.erase(0, e + 1); if (!l.empty() && l.back() == '\r') l.pop_back();
                const bool code = l.size() >= 3 && std::all_of(l.begin(), l.begin() + 3, [](char x) { return x >= '0' && x <= '9'; });
                if (first.empty()) { if (!code) return -1; first = l.substr(0, 3); if (l.size() > 3 && l[3] == '-') continue; }
                else if (!code || l.substr(0, 3) != first || (l.size() > 3 && l[3] == '-')) continue;
                if (text) *text = l;
                return std::atoi(first.c_str());
            }
            if (in.size() > 65536) return -1;
            const int n = c.read(buf, sizeof buf, left(until)); if (n <= 0) return -1; in.append(buf, n);
        }
    }
    int ask(const std::string& line, std::string* text = nullptr, int ms = kAnswerMs) { const std::string l = line + "\r\n"; return c.write(l.data(), l.size(), ms) ? answer(text, ms) : -1; }
    static Error refused(const std::string& what, int code, const std::string& text) {
        if (code < 0) return kLostFile;
        if (code == 452 || code == 552) return Error{Why::Full, "The printer's storage is full."};
        return Error{Why::Refused, what + " (" + (text.empty() ? std::to_string(code) : text) + ")."};
    }
    Error open() {
        if (Error e = c.open(p.host, p.ftps, &p.pins)) return e;
        const char* no = "The printer's storage cannot be used"; std::string text; int r = answer(&text); if (r != 220) return refused(no, r, text);
        r = ask("USER bblp", &text); if (r == 331) r = ask("PASS " + p.code, &text);
        if (r == 530) return {Why::WrongCode, "The printer does not accept this access code."};
        if (r != 230) return refused(no, r, "");
        for (const char* s : {"PBSZ 0", "PROT P", "TYPE I"}) if ((r = ask(s, &text)) != 200) return refused(no, r, text);
        return {};
    }
    /** Starts "STOR name" or "RETR name" with its data connection. */
    Error transfer(const std::string& command, Tls& d) {
        const char* no = "The printer's storage cannot be used"; std::string text; int r = ask("PASV", &text); if (r != 227) return refused(no, r, text);
        int v[6]; const size_t at = text.find('('); if (at == std::string::npos || std::sscanf(text.c_str() + at, "(%d,%d,%d,%d,%d,%d", v, v + 1, v + 2, v + 3, v + 4, v + 5) != 6 || v[4] < 0 || v[4] > 255 || v[5] < 0 || v[5] > 255) return refused(no, r, text);
        // the TCP connection first, then the command, then TLS: a server like vsftpd starts TLS only once it has the command.
        // It goes to the printer's address, whatever address it names; and with the first connection's session, which many demand.
        const std::string line = command + "\r\n"; Session resume = c.session();
        if (!c.write(line.data(), line.size())) return kLostFile;
        if (Error e = d.open(p.host, v[4] * 256 + v[5], &p.pins, resume.get())) { r = answer(&text, 2000); return r >= 400 ? refused("The printer refuses the file", r, text) : e; }
        return {};
    }
};
} // namespace

Error upload(const Printer& p, const std::string& file, const std::string& given, const std::function<bool(double)>& progress) {
    std::unique_ptr<FILE, int (*)(FILE*)> f(std::fopen(file.c_str(), "rb"), std::fclose); struct stat st{};
    if (!f || ::fstat(fileno(f.get()), &st) != 0 || st.st_size <= 0) return {Why::File, "The sliced file cannot be read."};
    const std::string name = safeName(given); const Error lost = kLostFile;
    Ftp x{p, {}, {}, {}}; if (Error e = x.open()) return e;
    Tls d; if (Error e = x.transfer("STOR " + name, d)) return e;
    std::string text; int r = 0;
    double done = 0; Error bad; std::vector<char> part(1 << 16);
    while (!bad) {
        const size_t n = std::fread(part.data(), 1, part.size(), f.get()); if (n == 0) { if (std::ferror(f.get())) bad = {Why::File, "The sliced file cannot be read."}; break; }
        if (!d.write(part.data(), n)) bad = lost;
        else if (done += n; progress && !progress(std::min(done / st.st_size, 0.999))) bad = {Why::Cancelled, "The upload was cancelled."};
    }
    if (!bad) d.finish();
    d.close();
    // 150 "send it", then 226 "got it"; a refusal (full, no card) may come instead of either
    r = x.answer(&text, bad ? 3000 : kAnswerMs); if (r == 150 || r == 125) r = x.answer(&text, bad ? 3000 : 60000);
    if (r >= 400 && bad.why != Why::Cancelled) bad = Ftp::refused("The printer does not take the file", r, text);
    else if (!bad && r != 226 && r != 250) bad = lost;
    if (!bad) {
        std::string size; r = x.ask("SIZE " + name, &size);
        if (r == 213 && std::atoll(size.c_str() + 4) != (long long)st.st_size) bad = {Why::Lost, "Only a part of the file arrived."};
    }
    if (bad) (void)x.ask("DELE " + name, nullptr, 3000);              // no half file that could be printed from the printer's screen
    (void)x.c.write("QUIT\r\n", 6, 500);
    if (!bad && progress && !progress(1)) return {Why::Cancelled, "Cancelled. " + name + " is on the printer, nothing was started."};
    return bad;
}

Error download(const Printer& p, const std::vector<std::string>& names, const std::string& to, long long most, std::string* found) {
    Ftp x{p, {}, {}, {}}; if (Error e = x.open()) return e;
    std::string name, text; long long size = -1;                    // the only one of the names that is there; two files of different size leave open which one is meant
    for (const std::string& n : names) {
        if (n.empty() || n.find_first_of("\r\n") != std::string::npos) continue;
        const int r = x.ask("SIZE " + n, &text); if (r < 0) return kLostFile;
        if (r != 213) continue;
        const long long is = std::atoll(text.c_str() + 4);
        if (size >= 0 && is != size) return {Why::File, "The printer holds several files of this name."};
        if (size < 0) { name = n; size = is; }
    }
    if (size < 0) return {Why::File, "The file is not on the printer's storage."};
    if (size == 0 || size > most) return {Why::File, "The file on the printer cannot be read from here."};
    std::unique_ptr<FILE, int (*)(FILE*)> f(std::fopen(to.c_str(), "wb"), std::fclose); if (!f) return {Why::File, "There is no room for the file."};
    Tls d; if (Error e = x.transfer("RETR " + name, d)) return e;
    std::vector<char> part(1 << 16); long long got = 0;
    while (got < size) { const int n = d.read(part.data(), (int)part.size(), kAnswerMs); if (n <= 0) return kLostFile; if (std::fwrite(part.data(), 1, n, f.get()) != (size_t)n) return {Why::File, "There is no room for the file."}; got += n; }
    if (got != size || std::fflush(f.get()) != 0) return {Why::File, "Only a part of the file arrived."};
    d.close(); (void)x.c.write("QUIT\r\n", 6, 500); if (found) *found = name;
    return {};
}

} // namespace bambu
