// The camera's video without a network: messages in pieces, signing in, the stream's description, H.264 out of packets that are split, lost or made up. usage: rtsp_test <clip>
#include "../native/printer/rtsp.h"
#include <cstdio>
#include <fstream>
using namespace bambu::rtsp;

static int checks = 0, failed = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { ++failed; std::printf("FAIL line %d: %s  ", __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static std::string of(std::initializer_list<int> b) { std::string s; for (int c : b) s += char(c); return s; }

static void messages() {
    const std::string answer = "RTSP/1.0 401 Unauthorized\r\nCSeq: 2\r\nWWW-Authenticate: Digest realm=\"a, b\"\r\nwww-authenticate:Basic realm=\"x\"\r\nContent-Length: 5\r\n\r\nhello", data = std::string("$\0\0\3abc", 7), wish = "OPTIONS * RTSP/1.0\r\nCSeq: 9\r\n\r\n";
    const std::string all = answer + data + "\r\n" + wish + data;
    for (size_t step : {size_t(1), size_t(3), size_t(1000)}) {      // however it is cut, the same messages come out
        std::string in; Message m; std::vector<Message> got;
        for (size_t i = 0; i < all.size(); i += step) { in += all.substr(i, step); int k; while ((k = take(in, &m)) == 1) got.push_back(m); CHECK(k == 0, "%d at %zu", k, i); }
        CHECK(got.size() == 4 && in.empty(), "%zu messages", got.size()); if (got.size() != 4) continue;
        CHECK(got[0].status == 401 && got[0].body == "hello" && got[0].channel == -1 && got[0].head("cseq") == "2" && got[0].heads.size() == 4 && got[0].heads[2].second == "Basic realm=\"x\"", "the answer");
        CHECK(got[1].channel == 0 && got[1].body == "abc" && got[2].status == 0 && got[2].channel == -1 && got[3].body == "abc", "the rest");
    }
    const auto bad = [](std::string in) { Message m; return take(in, &m); };
    CHECK(bad("HTTP/1.0 400 no\r\n\r\n") == -1 && bad("HTTP/1.0 400 no\r\n") == -1, "HTTP"); CHECK(bad("RTSP/1.0 200 OK\r\nContent-Length: 99999999\r\n\r\n") == -1 && bad("RTSP/1.0 200 OK\r\nContent-Length: -1\r\n\r\n") == -1 && bad("RTSP/1.0 200 OK\r\nContent-Length: 70000\r\n\r\n") == -1, "lengths nobody needs");
    CHECK(bad(std::string(20000, 'x')) == -1 && bad("RTSP/1.0 200 OK\r\n" + std::string(20000, 'x')) == -1 && bad("RTSP/1.0\r\n\r\n") == -1 && bad("RTSP/1.0 7 x\r\n\r\n") == -1, "no end, no number"); CHECK(bad("RTSP/1.0 200 OK\r\nContent-Length: 5\r\n\r\nabc") == 0 && bad("$") == 0 && bad("") == 0 && bad("$\x01\xFF\xFFzz") == 0, "more is needed");
}

static void signing() {
    Message m; const std::string url = "rtsp://10.0.0.2/a"; const auto wants = [&](std::initializer_list<const char*> l) { m = {}; for (auto* s : l) m.heads.push_back({"www-authenticate", s}); return signIn(m, "DESCRIBE", url, "Mufasa", "Circle of Life", 1, "f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ"); };
    // RFC 7616, 3.9.1, with its method and address
    m.heads = {{"www-authenticate", "Digest realm=\"http-auth@example.org\", qop=\"auth, auth-int\", algorithm=MD5, nonce=\"7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v\", opaque=\"FQhe/qaU925kfnzjCev0ciny7QMkPqMAFRtzCUYo5tdS\""}};
    std::string a = signIn(m, "GET", "/dir/index.html", "Mufasa", "Circle of Life", 1, "f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ"); CHECK(a.find("response=\"8ca523f5e9506fed4657c9700eebdbec\"") != std::string::npos && a.find("nc=00000001") != std::string::npos && a.find("opaque=\"FQhe") != std::string::npos, "%s", a.c_str());
    m.heads[0].second.replace(m.heads[0].second.find("MD5"), 3, "SHA-256"); a = signIn(m, "GET", "/dir/index.html", "Mufasa", "Circle of Life", 1, "f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ"); CHECK(a.find("753927fa0e85d155564e2e272a28d1802ca10daf4496794697cf8db5856cb6c1") != std::string::npos, "%s", a.c_str());
    // the older kind without "qop": RFC 2069's own example, with the digest its erratum gives
    m.heads = {{"www-authenticate", "Digest realm=\"testrealm@host.com\", nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\""}}; a = signIn(m, "GET", "/dir/index.html", "Mufasa", "CircleOfLife"); CHECK(a.find("response=\"1949323746fe6a43ef61f9606e7febea\"") != std::string::npos && a.find("nc=") == std::string::npos, "%s", a.c_str());
    CHECK(wants({"Basic realm=\"x\""}) == "Basic TXVmYXNhOkNpcmNsZSBvZiBMaWZl", "basic"); CHECK(wants({"Basic realm=\"x\"", "Digest realm=\"x\", nonce=\"1\""}).compare(0, 7, "Digest ") == 0, "a digest before the code itself"); CHECK(wants({"Digest realm=\"x\", nonce=\"1\", algorithm=SHA-512", "Digest realm=\"y\", nonce=\"2\""}).find("realm=\"y\"") != std::string::npos, "the digest that is known");
    CHECK(wants({"Bearer x"}).empty() && wants({}).empty() && wants({"Digest realm=\"x\", nonce=\"1\", qop=\"auth-int\""}).empty(), "nothing known"); CHECK(wants({"Digest realm=\"a \\\"b\\\"\", nonce=\"1\""}).find("realm=\"a \\\"b\\\"\"") != std::string::npos && wants({"Digest realm=\"open"}).find("Circle") == std::string::npos, "quotes");
    CHECK(unbase64("TXVmYXNh") == "Mufasa" && unbase64("TWE=") == "Ma" && unbase64("TQ==") == "M" && unbase64("a b").empty(), "base64"); CHECK(value("Digest a=1, stale=TRUE ,b=\"x,y\"", "stale") == "TRUE" && value("RTP/AVP/TCP;unicast;interleaved=2-3", "interleaved") == "2-3" && value("5E55;timeout=60", "timeout") == "60" && value("=,;=\"", "x").empty(), "values");
}

static std::string sps, pps;                     // the clip's
static void descriptions() {
    const std::string sets = "sprop-parameter-sets=" + base64(sps) + "," + base64(pps);
    Track t = describe("v=0\r\na=control:*\r\nm=audio 0 RTP/AVP 97\r\na=control:track0\r\nm=video 0 RTP/AVP 96\r\na=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1;profile-level-id=64001E;" + sets + "\r\na=control:track1\r\n");
    CHECK(t.video && t.codec == "H264" && t.type == 96 && t.control == "track1" && t.whole == "*" && t.sets == mark() + sps + mark() + pps, "%s %d %s", t.codec.c_str(), t.type, t.control.c_str());
    t = describe("m=video 0 RTP/AVP 98\na=rtpmap:98 H265/90000\na=control:a\nm=video 0 RTP/AVP 99\na=rtpmap:99 h264/90000\na=fmtp:99 " + sets + "; x=1\na=control:b"); CHECK(t.codec == "H264" && t.control == "b" && t.sets.size() == 8 + sps.size() + pps.size(), "the video that can be shown, and plain line ends");
    CHECK(describe("m=video 0 RTP/AVP 98\r\na=rtpmap:98 H265/90000\r\n").codec == "H265" && describe("m=video 0 RTP/SAVP 96\r\na=rtpmap:96 H264/90000\r\n").codec == "RTP/SAVP" && describe("m=video 0 RTP/AVP 96\r\na=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=2\r\n").codec != "H264" && describe("m=video 0 RTP/AVP 26\r\n").codec == "?", "what cannot be shown");
    CHECK(!describe("").video && !describe("m=audio 0 RTP/AVP 0\r\na=rtpmap:0 H264/90000\r\n").video && describe("m=video\r\nm=video \r\nm=video 0\r\na=rtpmap:\r\na=fmtp:-1 x\r\n").codec != "H264", "half a description"); CHECK(describe("m=video 0 RTP/AVP 96\r\na=rtpmap:96 H264/90000\r\na=fmtp:96 sprop-parameter-sets=!!,,=,AA==").sets.empty(), "broken sets");
    const std::string b = "rtsps://h:322/live/1"; CHECK(resolve(b, "") == b && resolve(b, "*") == b && resolve(b, "track1") == b + "/track1" && resolve(b + "/", "track1") == b + "/track1" && resolve(b, "/x") == "rtsps://h:322/x" && resolve(b, "rtsp://h/y") == "rtsp://h/y" && resolve(b, "a b").empty() && resolve(b, std::string(2000, 'a')).empty(), "addresses");
}

struct Out { std::string data; bool alone; Size size; };
struct Rtp {                                     // makes packets
    int seq = 65533; uint32_t time = 4294967000u;
    std::string operator()(const std::string& body, bool last, int skip = 0) { seq = (seq + 1 + skip) & 0xFFFF; return of({0x80, 96 | (last ? 128 : 0), seq >> 8, seq & 255, int(time >> 24), int(time >> 16 & 255), int(time >> 8 & 255), int(time & 255), 0, 0, 0, 1}) + body; }
    std::vector<std::string> picture(const std::vector<std::string>& nals, size_t part) {
        std::vector<std::string> bodies, r; for (const auto& n : nals) { if (n.size() <= part) { bodies.push_back(n); continue; } for (size_t i = 1; i < n.size(); i += part) bodies.push_back(of({(n[0] & 0xE0) | 28, (n[0] & 31) | (i == 1 ? 128 : 0) | (i + part >= n.size() ? 64 : 0)}) + n.substr(i, part)); }
        for (size_t i = 0; i < bodies.size(); ++i) r.push_back((*this)(bodies[i], i + 1 == bodies.size()));
        time += 3000; return r;
    }
};

static void pictures(const std::vector<std::string>& nals) {
    std::vector<std::vector<std::string>> all; for (const auto& n : nals) { const int k = n[0] & 31; if (all.empty() || ((k == 7 || (k != 8 && (n[1] & 128))) && ((all.back().back()[0] & 31) == 1 || (all.back().back()[0] & 31) == 5))) all.push_back({}); all.back().push_back(n); }
    CHECK(all.size() == 20 && all[0].size() == 4 && all[1].size() == 2, "%zu pictures", all.size()); const auto join = [](const std::vector<std::string>& v) { std::string s; for (auto& n : v) s += mark() + n; return s; };
    std::vector<Out> out; const auto give = [&](const std::string& d, bool a, Size s) { out.push_back({d, a, s}); };
    for (size_t part : {size_t(1), size_t(100), size_t(1400), size_t(60000)}) {
        out.clear(); Pictures p(96, "", give); Rtp make; for (auto& v : all) for (auto& k : make.picture(v, part)) p.packet(k);
        bool same = out.size() == 20; for (size_t i = 0; i < out.size() && same; ++i) same = out[i].data == join(all[i]) && out[i].alone == (i % 10 == 0) && out[i].size.w == (i % 10 ? 0 : 640) && out[i].size.h == (i % 10 ? 0 : 360); CHECK(same, "in parts of %zu: %zu pictures", part, out.size());
    }
    // each packet lost once: never half a picture, and nothing that builds on what is missing
    std::vector<std::string> packets; std::vector<int> belongs; { Rtp make; for (size_t i = 0; i < all.size(); ++i) for (auto& k : make.picture(all[i], 700)) { packets.push_back(k); belongs.push_back((int)i); } }
    const std::string known = mark() + sps + mark() + pps; int wrong = 0, late = 0;
    for (size_t miss = 0; miss < packets.size(); ++miss) {
        out.clear(); Pictures p(96, known, give); for (size_t i = 0; i < packets.size(); ++i) if (i != miss) p.packet(packets[i]);
        const int hit = belongs[miss]; std::vector<int> want; const bool sets = (packets[miss][12] & 31) == 7 || (packets[miss][12] & 31) == 8;      // (known already: the picture is whole without them)
        for (int i = 0; i < 20; ++i) if (i < hit || i >= (hit / 10 + 1) * 10 || (sets && (packets[miss][12] & 31) == 7)) want.push_back(i);
        if ((packets[miss][12] & 31) == 8) { late += out.size() < 10; continue; }
        if (out.size() != want.size()) { ++wrong; continue; } for (size_t i = 0; i < want.size(); ++i) if (!(sets && want[i] == hit) && out[i].data != join(all[want[i]])) ++wrong;
    }
    CHECK(!wrong && !late, "%d and %d of %zu losses show a damaged picture, or drop a good one", wrong, late, packets.size());
    const auto one = [&](std::vector<std::string> k, const std::string& given) { out.clear(); Pictures p(96, given, give); for (auto& s : k) p.packet(s); return out.size(); };
    const std::string idr = all[0][2] + "", whole = idr; Rtp m; const std::string stap = of({0x78}) + of({0, (int)sps.size()}) + sps + of({0, (int)pps.size()}) + pps;
    CHECK(one({m(stap, false), m(idr, true)}, "") == 1 && out[0].data == known + mark() + idr && out[0].size.w == 640, "small ones in one packet"); CHECK(one({m(idr, true)}, known) == 1 && out[0].data == known + mark() + idr, "the sets from the description"); CHECK(one({m(idr, true)}, "") == 1 && out[0].size.w == 0, "no sets at all: no size");
    CHECK(one({m(all[1][0], true)}, known) == 0, "it starts in the middle"); { std::string i = m(idr, true); CHECK(one({i, i}, known) == 1, "the same packet twice"); }
    { Rtp n; std::vector<std::string> k = {n(idr, true), n(all[0][3], true)}; n.time += 3000; k.push_back(n(idr, true)); k.push_back(n(all[0][3], false)); n.time += 3000; k.push_back(n(idr, true)); CHECK(one(k, known) == 2 && out[1].data == known + join({idr, all[0][3]}), "a camera that marks every part: %zu", out.size()); }
    { std::string x = m(idr, true); x[0] = char(0xB2); std::string body = x.substr(12); x = x.substr(0, 12) + std::string(8, 'c') + of({0, 0, 0, 1, 9, 9, 9, 9}) + body + of({0, 0, 3}); CHECK(one({x}, known) == 1 && out[0].data == known + mark() + idr, "sources, an extension and padding"); }
    // made up
    CHECK(one({of({0x78}), m(of({0x78, 0}), true), m(of({0x78, 0, 0}), true), m(of({0x78, 255, 255, 1}), true), m(of({0x7C}), true), m(of({0x7C, 0x45, 1}), true), m(of({0x7D, 1}), true), m(of({0x79, 0, 0}), true), m("", true), m(of({5}), true), m(of({0}), true)}, known) == 0, "nonsense gives a picture");
    { std::string x = m(idr, true); x[0] = char(0x9F); CHECK(one({x.substr(0, 40)}, known) == 0, "sources beyond the end"); x[0] = char(0x90); x[12 + 2] = x[12 + 3] = char(0xFF); CHECK(one({x}, known) == 0, "an extension beyond the end"); x[0] = char(0xA0); x.back() = char(0xFF); one({x.substr(0, 20)}, known); }
    { Rtp n; std::vector<std::string> k = {n(of({0x7C, 0x85}) + std::string(1000, 1), false)}; std::string more = of({0x7C, 0x05}) + std::string(60000, 1); out.clear(); Pictures p(96, known, give); p.packet(k[0]); for (int i = 0; i < 100; ++i) p.packet(n(more, false)); p.packet(n(of({0x7C, 0x45, 1}), true)); CHECK(out.empty(), "a picture without end"); n.time += 3000; for (auto& s : n.picture({idr}, 700)) p.packet(s); CHECK(out.size() == 1, "and none after it"); }
    unsigned r = 7; const auto random = [&] { return (r = r * 1103515245 + 12345) >> 16 & 255; }; { Pictures p(96, known, give); for (int i = 0; i < 60000; ++i) { std::string x = packets[(size_t)i % packets.size()]; for (int j = 0; j < 3; ++j) x[random() * 256 % x.size()] = char(random()); x.resize(x.size() - random() % std::min<size_t>(x.size(), 40)); p.packet(x); } CHECK(true, "it survives"); }
}

static void sizes() {
    CHECK(sizeOf(sps).w == 640 && sizeOf(sps).h == 360, "%d x %d", sizeOf(sps).w, sizeOf(sps).h);
    // 1920 x 1080: 68 rows of blocks, cut by 8 lines; from ffmpeg -f lavfi -i color=s=1920x1080 -c:v libx264 -profile:v high (and baseline)
    CHECK(sizeOf(unbase64("Z2QAKKzZQHgCJ+XARAAAAwAEAAADAMg8YMZY")).h == 1080 && sizeOf(unbase64("Z2QAKKzZQHgCJ+XARAAAAwAEAAADAMg8YMZY")).w == 1920, "high");
    for (size_t n = 0; n < sps.size(); ++n) { const Size s = sizeOf(sps.substr(0, n)); CHECK((s.w == 0 && s.h == 0) || (s.w == 640 && s.h == 360), "cut after %zu", n); }
    CHECK(sizeOf("").w == 0 && sizeOf(std::string(1, 0x67)).w == 0 && sizeOf(std::string(3000, 0)).w == 0 && sizeOf(std::string(3000, char(0xFF))).w >= 0, "nonsense");
    unsigned r = 3; for (int i = 0; i < 200000; ++i) { std::string s = sps; for (int k = 0; k < 4; ++k) { r = r * 1103515245 + 12345; s[1 + (r >> 16) % (s.size() - 1)] = char(r >> 24); } const Size z = sizeOf(s); if (z.w < 0 || z.h < 0 || z.w > 8192 || z.h > 16384) { CHECK(false, "%d x %d", z.w, z.h); break; } }
}

int main(int n, char** v) {
    if (n < 2) return 2;
    std::ifstream f(v[1], std::ios::binary); const std::string d((std::istreambuf_iterator<char>(f)), {}); std::vector<std::string> nals;
    for (size_t at = d.find(std::string("\0\0\1", 3)); at != std::string::npos;) { const size_t e = d.find(std::string("\0\0\1", 3), at + 3); nals.push_back(d.substr(at + 3, e == std::string::npos ? e : e - at - 3)); if (e != std::string::npos && nals.back().back() == 0) nals.back().pop_back(); at = e; }
    if (nals.size() < 3) return 2;
    sps = nals[0]; pps = nals[1]; messages(); signing(); descriptions(); sizes(); pictures(nals);
    std::printf("%d checks, %d failed\n", checks, failed); return failed != 0;
}
