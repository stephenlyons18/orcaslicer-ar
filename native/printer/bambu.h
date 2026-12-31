// A Bambu printer on the local network, in LAN Only + Developer Mode: status and commands over MQTT, files over FTPS, both
// inside TLS. Bambu's own network plug-in has no Android build. Plain C++ and OpenSSL: the PC build uses the same file.
//
// The access code is only ever sent to a printer whose certificate is one of `pins`: probe() asks who is there without it.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace bambu {

enum class Why { None, Unreachable, NotAPrinter, WrongPrinter, WrongCode, Lost, Refused, Full, Cancelled, File };
struct Error { Why why = Why::None; std::string text; explicit operator bool() const { return why != Why::None; } };

/** Who answered: the certificate's name is the serial number. `genuine`: Bambu Lab's own root signed it. */
struct Identity { std::string serial; std::vector<std::string> pins; bool genuine = false; };

struct Printer {
    std::string host, serial, code;
    std::vector<std::string> pins;               // SHA-256 of the certificates it may show, as hex
    int mqtt = 8883, ftps = 990, camera = 6000;
};

/** Asks both services for their certificates. Sends nothing secret. roots: Bambu's root certificates (PEM), may be missing. */
Error probe(const std::string& host, int mqtt, int ftps, const std::string& roots, Identity* who);

enum class State { Off, Connecting, Connected, Waiting /* lost, tries again */, Failed /* tries no more: the user must act */ };

/** The connection to one printer, on a thread of its own. The callbacks come on that thread. */
class Link {
public:
    using OnState = std::function<void(State, const Error&)>;
    using OnReport = std::function<void(const std::string& json)>;
    Link(Printer p, OnState s, OnReport r);
    ~Link();
    Link(const Link&) = delete;
    /** Only while connected, else false. Never kept for later: a command must not reach the printer long after it was given. */
    bool send(std::string json);
    const std::string& serial() const { return p.serial; }
private:
    void run();
    Error session();
    bool pause(int ms);                          // false: stop
    Printer p; OnState onState; OnReport onReport;
    std::atomic<bool> stop{false}; bool up = false; int wake[2] = {-1, -1};
    std::mutex m; std::vector<std::string> out;
    std::thread thread;
};

/** The camera of a P1 or A1: a JPEG picture every now and then, on a thread of its own (the callbacks too). The others stream video (RTSP): not here.
 *  roots: Bambu's root certificates. The access code goes only to the known printer: a pinned certificate, or one that Bambu signed for this serial. */
class Camera {
public:
    using OnPicture = std::function<void(const std::string& jpeg)>;
    using OnState = std::function<void(const Error&)>;      // none: it sends pictures; else why not (it tries again, except after a refusal)
    Camera(Printer p, std::string roots, OnPicture picture, OnState state);
    ~Camera();
    Camera(const Camera&) = delete;
private:
    void run();
    Error session();
    Printer p; std::string roots; OnPicture onPicture; OnState onState;
    std::atomic<bool> stop{false}; int wake[2] = {-1, -1}; bool seen = false; std::thread thread;
};

/** Puts a file on the printer's storage under `name` and checks that all of it arrived. Blocks; progress (0..1) returns false to cancel. */
Error upload(const Printer& p, const std::string& file, const std::string& name, const std::function<bool(double)>& progress);

/** Reads a file from the printer's storage into `to`: the one of `names` that exists. Refuses when the names lead to different files, or above `most` bytes. */
Error download(const Printer& p, const std::vector<std::string>& names, const std::string& to, long long most, std::string* found = nullptr);

/** The printer model a serial number belongs to, named as Orca's profiles name it. Empty: a number not known here. */
std::string modelOf(const std::string& serial);

/** A file name the printer and FTP take: no path, no control characters, not too long. Keeps the ending. */
std::string safeName(const std::string& name);

} // namespace bambu
