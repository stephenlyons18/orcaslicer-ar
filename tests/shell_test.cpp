// The sliced view for a headset (native/engine/print_shell.h): what is left out cannot be seen, and what can be seen is never left out.
// usage: shell_test [print.gcode]: with a G-code file also how much of it is left to draw, and how long it took
#include "../native/engine/print_shell.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
using namespace ar;

static int bad = 0;
#define CHECK(c, ...) do { if (!(c)) { ++bad; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct Maker {
    std::vector<PrintPoint> p; int layer = 0; float z = 0, h = 0.2f, w = 0.45f;
    void next() { ++layer; z += h; }
    void path(std::vector<std::pair<float, float>> v, int role, PrintPoint::Kind kind = PrintPoint::Solid) {
        for (size_t i = 0; i < v.size(); ++i) { PrintPoint q; q.p[0] = v[i].first; q.p[1] = v[i].second; q.p[2] = z - h / 2; q.height = kind == PrintPoint::Solid ? h : 0.1f; q.width = kind == PrintPoint::Solid ? w : 0.1f; q.kind = kind; q.role = uint8_t(role); q.line = i + 1 < v.size(); q.layer = uint16_t(layer); q.color = role * 0x203040; p.push_back(q); }
    }
    void ring(float cx, float cy, float r, int role, int n = 90) { std::vector<std::pair<float, float>> v; for (int i = 0; i <= n; ++i) v.push_back({cx + r * std::cos(i * 6.2831853f / n), cy + r * std::sin(i * 6.2831853f / n)}); path(v, role); }
    void disc(float cx, float cy, float r, int role, float step = 0.42f) { bool flip = false; std::vector<std::pair<float, float>> v; for (float y = -r + 0.2f; y < r; y += step) { const float x = std::sqrt(r * r - y * y); v.push_back({cx + (flip ? x : -x), cy + y}); v.push_back({cx + (flip ? -x : x), cy + y}); flip = !flip; } path(v, role); }
};
enum { Outer = 1, Inner, Skin, Infill, Travel };
// a cylinder: two walls, three solid layers at the foot and the top, lines 4 mm apart between them
static Maker cylinder(float r, int layers, bool lid = true) {
    Maker m; for (int k = 0; k < layers; ++k) { m.next(); m.ring(0, 0, r, Outer); m.ring(0, 0, r - 0.45f, Inner); if (k < 3 || (lid && k >= layers - 3)) m.disc(0, 0, r - 0.8f, Skin); else m.disc(0, 0, r - 0.8f, Infill, 4); }
    return m;
}
static size_t count(const Maker& m, const Shell& s, int role, bool outside) { size_t n = 0; for (size_t i = 0; i < m.p.size(); ++i) n += m.p[i].line && m.p[i].role == role && (s.outside[i] != 0) == outside; return n; }

static void closed() {
    Maker m = cylinder(20, 60); Shell s; s.find(m.p);
    CHECK(count(m, s, Outer, false) == 0, "%zu lines of the outer wall are left out", count(m, s, Outer, false));
    CHECK(count(m, s, Infill, true) < 30, "%zu lines of the infill would be drawn", count(m, s, Infill, true));      // (the skin leaves a small gap at its two ends)
    CHECK(count(m, s, Inner, true) < 90 * 12, "%zu lines of the inner wall would be drawn", count(m, s, Inner, true));
    // the skin on top and at the foot is seen, the skins under it are not
    size_t top = 0, under = 0; for (size_t i = 0; i < m.p.size(); ++i) if (m.p[i].line && m.p[i].role == Skin && s.outside[i]) { top += m.p[i].layer == 60; under += m.p[i].layer == 59; }
    size_t skin = 0; for (size_t i = 0; i < m.p.size(); ++i) skin += m.p[i].line && m.p[i].role == Skin && m.p[i].layer == 60;
    CHECK(top == skin, "%zu of %zu lines on top are seen", top, skin); CHECK(under < skin / 10, "%zu lines under the top are seen", under);
}
static void open() {       // without its lid the inside is seen; a deep narrow shaft only near the top would be too
    Maker m = cylinder(20, 60, false); Shell s; s.find(m.p);
    CHECK(count(m, s, Infill, false) == 0, "%zu lines of the open infill are left out", count(m, s, Infill, false));
}
static void hiddenWalls() {  // the legend's eye switches the outer wall off: then the inner one is the outside
    Maker m = cylinder(20, 30); for (PrintPoint& p : m.p) if (p.role == Outer) p.shown = false;
    Shell s; s.find(m.p); CHECK(count(m, s, Inner, false) == 0, "%zu lines of the inner wall are left out", count(m, s, Inner, false)); CHECK(count(m, s, Outer, true) == 0, "a wall that is switched off is drawn");
}
static void travels() {
    Maker m = cylinder(20, 30); m.z = 3; m.path({{-5, 0}, {5, 0}}, Travel, PrintPoint::Thin); m.path({{30, 0}, {35, 0}}, Travel, PrintPoint::Thin);
    Shell s; s.find(m.p); CHECK(!s.outside[m.p.size() - 4], "a travel inside the print is drawn"); CHECK(s.outside[m.p.size() - 2], "a travel beside the print is left out");
}
/** Every seen line of the finest level has to be covered by each coarser one: looked at from many sides along rays, no ray that met the
 *  print may pass through it, and it may meet it only a little further away. */
static float meet(const Shell& s, int l, const float o[3], const float d[3], float from) {       // the nearest line as a box of its height and width
    float best = 1e9f; const Shell::Level& L = s.level[l];
    for (const PrintLine& e : L.lines) {
        float a[3], b[3]; for (int k = 0; k < 3; ++k) { a[k] = s.origin[k] + e.a[k] * s.unit; b[k] = s.origin[k] + e.b[k] * s.unit; }
        const float ux = b[0] - a[0], uy = b[1] - a[1], n = std::sqrt(ux * ux + uy * uy); if (n < 1e-4f) continue;
        const float ax[3][3] = {{ux / n, uy / n, 0}, {-uy / n, ux / n, 0}, {0, 0, 1}}, half[3] = {n / 2 + e.wa / 16384.f, e.wa / 16384.f + 0.02f, e.ha / 16384.f + 0.02f};
        float in = from, out = 1e9f;
        for (int k = 0; k < 3 && in <= out; ++k) { float oo = 0, dd = 0; for (int j = 0; j < 3; ++j) { oo += (o[j] - (a[j] + b[j]) / 2) * ax[k][j]; dd += d[j] * ax[k][j]; }
            if (std::fabs(dd) < 1e-7f) { if (std::fabs(oo) > half[k]) in = 1e9f, out = 0; continue; } const float p = (-half[k] - oo) / dd, q = (half[k] - oo) / dd; in = std::max(in, std::min(p, q)); out = std::min(out, std::max(p, q)); }
        if (in <= out) best = std::min(best, in);
    }
    return best;
}
static void levels() {
    Maker m; for (int k = 0; k < 64; ++k) { m.next(); const float r = 14 + 5 * std::sin(k * 0.12f); m.ring(0, 0, r, Outer); m.ring(0, 0, r - 0.45f, Inner); m.disc(0, 0, r - 0.8f, k < 3 || k > 60 ? Skin : Infill, k < 3 || k > 60 || std::fabs(5 * std::cos(k * 0.12f) * 0.12f) > 0.3f ? 0.42f : 4); }
    Shell s; s.find(m.p); s.build(m.p);
    for (int l = Shell::Straight; l <= Shell::By8; ++l) CHECK(s.level[l].lines.size() < s.level[l - 1].lines.size(), "level %d is no smaller", l);
    for (const Shell::Level& l : s.level) for (const Shell::Block& b : s.blocks) { const uint32_t* at = b.at[&l - s.level]; for (uint32_t i = at[0] + 1; i < at[1]; ++i) if (l.ids[i] <= l.ids[i - 1]) { CHECK(false, "ids do not rise"); return; } }
    unsigned r = 7; const auto rnd = [&] { r = r * 1103515245 + 12345; return float(r >> 8 & 0xffff) / 65535.f; }; int through[Shell::Levels] = {}, rays = 0; float off[Shell::Levels] = {};
    for (int n = 0; n < 1500; ++n) {
        const float u = rnd() * 6.2832f, e = rnd() * 1.3f - 0.1f, D = 80; const float o[3] = {D * std::cos(u) * std::cos(e), D * std::sin(u) * std::cos(e), 6 + D * std::sin(e)}, t[3] = {(rnd() - .5f) * 20, (rnd() - .5f) * 20, rnd() * 12.4f};
        float d[3] = {t[0] - o[0], t[1] - o[1], t[2] - o[2]}; const float L = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (float& v : d) v /= L;
        const float fine = meet(s, Shell::Fine, o, d, 0); if (fine > 1e8f) continue; ++rays;
        for (int l = Shell::Straight; l <= Shell::By8; ++l) { const float c = meet(s, l, o, d, 0); const float more = c - fine; if (more > 6) ++through[l]; else off[l] = std::max(off[l], std::fabs(more)); }
    }
    CHECK(rays > 1000, "only %d rays met the print", rays);
    for (int l = Shell::Straight; l <= Shell::By8; ++l) CHECK(through[l] <= rays / 200, "level %d: %d of %d rays pass through", l, through[l], rays);
    std::printf("rays %d, through %d %d %d %d\n", rays, through[1], through[2], through[3], through[4]);
}
static void choosing() {
    Maker m = cylinder(20, 200); Shell s; s.find(m.p); s.build(m.p); std::vector<PrintDraw> d; Shell::View v{}; v.eye[0] = -150; v.eye[2] = 60;
    const size_t near = s.choose(v, d); v.eye[0] = -700; const size_t far = s.choose(v, d); CHECK(far * 3 < near, "near %zu, far %zu lines", near, far);
    for (size_t i = 1; i < d.size(); ++i) CHECK(d[i - 1].distance <= d[i].distance, "not the nearest first");
    // cut at layer 100: nothing above it, and its inside is drawn
    uint32_t to = 0; while (m.p[to].layer <= 100) ++to;
    v.to = to; v.cutTop = 20; const size_t cut = s.choose(v, d); bool above = false; size_t in = 0;
    for (const PrintDraw& k : d) for (uint32_t i = k.first; i < k.first + k.count; ++i) { const PrintPoint& p = m.p[s.level[k.level].ids[i]]; above = above || p.layer > 100; in += p.role == Infill; }
    CHECK(cut > 0 && !above, "lines over the cut are drawn"); CHECK(in > 50, "only %zu lines of the inside", in);
    // a wall of several layers may not reach past the cut
    for (const PrintDraw& k : d) for (uint32_t i = k.first; i < k.first + k.count; ++i) { const PrintLine& e = s.level[k.level].lines[i]; CHECK(s.origin[2] + e.a[2] * s.unit + e.ha / 16384.f < 20.03f, "a line reaches over the cut"); }
    Shell::View w{}; w.eye[0] = -150; w.nplanes = 1; w.planes[0][0] = 1; w.planes[0][3] = -500; CHECK(s.choose(w, d) == 0, "what is out of view is drawn");
}

/** Rays from all around at a slice of the print: how many first meet a line that was left out, and how far behind it the next one that is drawn lies. */
static void rays(const std::vector<PrintPoint>& p, const Shell& s, float z1, float z2) {
    struct Box { float m[3], x[3][3], h[3]; bool in; }; std::vector<Box> v; float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (size_t i = 0; i + 1 < p.size(); ++i) if (p[i].line && p[i].p[2] > z1 && p[i].p[2] < z2) {
        const float ux = p[i + 1].p[0] - p[i].p[0], uy = p[i + 1].p[1] - p[i].p[1], n = std::sqrt(ux * ux + uy * uy); if (n < 1e-4f) continue;
        v.push_back({{(p[i].p[0] + p[i + 1].p[0]) / 2, (p[i].p[1] + p[i + 1].p[1]) / 2, p[i].p[2]}, {{ux / n, uy / n, 0}, {-uy / n, ux / n, 0}, {0, 0, 1}}, {n / 2 + p[i].width * 0.25f, p[i].width / 2, p[i].height / 2}, s.outside[i] != 0});
        for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], p[i].p[k]); hi[k] = std::max(hi[k], p[i].p[k]); }
    }
    unsigned r = 11; const auto rnd = [&] { r = r * 1103515245 + 12345; return float(r >> 8 & 0xffff) / 65535.f; }; int met = 0, wrong = 0, lost = 0; float off = 0; const float cx = (lo[0] + hi[0]) / 2, cy = (lo[1] + hi[1]) / 2, D = 300;
    for (int n = 0; n < 3000; ++n) {
        const float u = rnd() * 6.2832f, mid = (z1 + z2) / 2; const float o[3] = {cx + D * std::cos(u), cy + D * std::sin(u), mid}; float d[3] = {cx + (rnd() - .5f) * (hi[0] - lo[0]) * .8f - o[0], cy + (rnd() - .5f) * (hi[1] - lo[1]) * .8f - o[1], (rnd() - .5f) * (z2 - z1) * .5f}; const float L = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (float& k : d) k /= L;
        float all = 1e9f, drawn_ = 1e9f;
        for (const Box& b : v) { float in = 0, out = 1e9f; for (int k = 0; k < 3 && in <= out; ++k) { float oo = 0, dd = 0; for (int j = 0; j < 3; ++j) { oo += (o[j] - b.m[j]) * b.x[k][j]; dd += d[j] * b.x[k][j]; } if (std::fabs(dd) < 1e-7f) { if (std::fabs(oo) > b.h[k]) out = -1; continue; } const float a = (-b.h[k] - oo) / dd, c = (b.h[k] - oo) / dd; in = std::max(in, std::min(a, c)); out = std::min(out, std::max(a, c)); } if (in <= out) { all = std::min(all, in); if (b.in) drawn_ = std::min(drawn_, in); } }
        if (all > 1e8f) continue;
        ++met; if (drawn_ > all + 1e-3f) { ++wrong; if (drawn_ > all + 2) ++lost; else off = std::max(off, drawn_ - all); }
    }
    std::printf("  z %.0f to %.0f: %d rays met it, %d first a line that is left out (then at most %.2f mm deeper), %d a hole\n", z1, z2, met, wrong, off, lost);
    CHECK(lost == 0, "%d rays go through a hole", lost);
}

static void file(const char* name) {
    std::vector<PrintPoint> p; std::ifstream in(name); std::string line; float x = 0, y = 0, z = 0, h = 0.2f, w = 0.45f, e = 0; int layer = 0, role = 0; bool rel = true, before = false; const uint32_t colors[] = {0x808080, 0xff7d38, 0xffe64d, 0xf04040, 0xb03029, 0x9654cc, 0x4080ff, 0x66ff66}; std::vector<std::string> names;
    while (std::getline(in, line)) {
        if (line.rfind("; FEATURE: ", 0) == 0 || line.rfind(";TYPE:", 0) == 0) { const std::string n = line.substr(line.find(':') + 1); size_t i = 0; while (i < names.size() && names[i] != n) ++i; if (i == names.size()) names.push_back(n); role = int(i); }
        else if (line.rfind("; LINE_WIDTH: ", 0) == 0 || line.rfind(";WIDTH:", 0) == 0) w = std::strtof(line.c_str() + line.find(':') + 1, nullptr);
        else if (line.rfind("; LAYER_HEIGHT: ", 0) == 0 || line.rfind(";HEIGHT:", 0) == 0) h = std::strtof(line.c_str() + line.find(':') + 1, nullptr);
        else if (line.rfind("; CHANGE_LAYER", 0) == 0 || line.rfind(";LAYER_CHANGE", 0) == 0) ++layer;
        else if (line.rfind("M82", 0) == 0) rel = false; else if (line.rfind("M83", 0) == 0) rel = true;
        else if (line.rfind("G92", 0) == 0) e = 0;
        if (line.rfind("G1 ", 0) && line.rfind("G0 ", 0) && line.rfind("G2 ", 0) && line.rfind("G3 ", 0)) continue;
        const auto get = [&](char c, float* v) { const size_t k = line.find(std::string(" ") + c); if (k == std::string::npos || k > line.find(';')) return false; *v = std::strtof(line.c_str() + k + 2, nullptr); return true; };
        float nx = x, ny = y, nz = z, ne = rel ? 0 : e; get('X', &nx); get('Y', &ny); get('Z', &nz); const bool has = get('E', &ne); const float de = rel ? (has ? ne : 0) : ne - e; e = ne;
        const bool moves = nx != x || ny != y || nz != z, ex = de > 0 && (nx != x || ny != y);
        const auto put = [&](bool on) { PrintPoint q; q.p[0] = x; q.p[1] = y; q.p[2] = z - h / 2; q.height = h; q.width = w; q.kind = PrintPoint::Solid; q.role = uint8_t(role); q.layer = uint16_t(layer); q.color = colors[role % 8]; q.line = on; p.push_back(q); };
        if (ex) { if (!before) put(true); else p.back().line = true; x = nx; y = ny; z = nz; put(false); before = true; } else if (moves) { x = nx; y = ny; z = nz; before = false; }
    }
    const auto now = [] { return std::chrono::steady_clock::now(); }; const auto ms = [](auto a, auto b) { return (long)std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count(); };
    Shell s; const auto t0 = now(); s.find(p); const auto t1 = now(); s.build(p); const auto t2 = now();
    std::printf("%s: %zu lines in %d layers, %zu can be seen; found in %ld ms, lists in %ld ms, %zu blocks\n", name, s.lines, layer, s.seen, ms(t0, t1), ms(t1, t2), s.blocks.size());
    std::vector<size_t> all(names.size()), out(names.size()); for (size_t i = 0; i < p.size(); ++i) if (p[i].line) { ++all[p[i].role]; out[p[i].role] += s.outside[i]; }
    for (size_t k = 0; k < names.size(); ++k) std::printf("  %-26s %8zu lines, seen %8zu\n", names[k].c_str(), all[k], out[k]);
    for (int l = 0; l < Shell::Levels; ++l) std::printf("  level %d: %zu lines, %.1f MB\n", l, s.level[l].lines.size(), s.level[l].lines.size() * sizeof(PrintLine) / 1e6);
    std::vector<PrintDraw> d; float lo[3], hi[3]; for (int k = 0; k < 3; ++k) { lo[k] = 1e9f; hi[k] = -1e9f; for (const auto& b : s.blocks) { lo[k] = std::min(lo[k], b.lo[k]); hi[k] = std::max(hi[k], b.hi[k]); } }
    for (float z : {2.f, 50.f, 100.f, 120.f, 150.f}) if (hi[2] > z + 4) rays(p, s, z, z + 4);
    for (float far : {200.f, 400.f, 700.f, 1200.f}) for (int cut = 0; cut < 2; ++cut) {
        Shell::View v{}; v.eye[0] = (lo[0] + hi[0]) / 2; v.eye[1] = lo[1] - far * 0.8f; v.eye[2] = hi[2] * 0.5f + far * 0.5f;
        if (cut) { v.cutTop = (lo[2] + hi[2]) / 2; uint32_t i = 0; while (i < p.size() && p[i].p[2] < v.cutTop) ++i; v.to = i; }
        const auto a = now(); const size_t n = s.choose(v, d); const auto b = now();
        size_t faces = 0; for (const PrintDraw& k : d) faces += k.count * (k.flat ? 2 : 8);
        std::printf("  from %4.0f mm%s: %zu lines in %zu draws (%.1f%% of all), %zu triangles (%.1f%%), chosen in %ld us\n", far, cut ? ", cut in the middle" : "", n, d.size(), 100. * n / s.lines, faces, 100. * faces / (8. * s.lines), (long)std::chrono::duration_cast<std::chrono::microseconds>(b - a).count());
    }
}

int main(int argc, char** argv) {
    if (argc > 1) { file(argv[1]); return bad != 0; }
    closed(); open(); hiddenWalls(); travels(); levels(); choosing();
    std::printf(bad ? "%d failed\n" : "all ok\n", bad); return bad != 0;
}
