// A sliced print made ready to be drawn in every frame of a headset, however large it is. No OpenGL, no engine: tests/shell_test.cpp.
//
// A large print has millions of lines, nearly all of them inside it or finer than a pixel. Once per print, off the headset's frame loop:
//   1. which lines can be seen from outside: the print is filled into a grid of small cells, and air flows in from around it (Shell::find);
//   2. several levels of detail (Shell::build): lines that are straight to within a tolerance become one, and the walls of 2, 4 or 8 layers
//      become one line as high as all of them. Every level covers what the finest one covers: no holes.
// Then, for each frame, choose() takes for every block of the print the level whose details are still as small as a pixel.
// Where the layer slider cuts the print open its inside shows: near the cut the lines inside are drawn too.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

namespace ar {

/** One end of a line, as the G-code viewer has it: the line runs from this point to the next one. */
struct PrintPoint {
    enum Kind : uint8_t { None, Solid, Thin };   // Solid: extruded, hides what is behind it. Thin: a travel or wipe
    float p[3] = {}, height = 0, width = 0;       // mm; p: the middle of the line
    uint32_t color = 0;                           // RGB
    uint8_t kind = None, role = 0;
    bool line = false, shown = true;              // is there a line to the next point; is its kind switched on
    uint16_t layer = 0;
};

/** One line as the GPU gets it. */
struct PrintLine {
    uint16_t a[3], b[3];                          // ends, in units of Shell::unit from Shell::origin
    uint16_t ha, wa, hb, wb;                      // height and width at each end, 1/8192 mm
    int16_t ga, gb;                               // the turn to the line before and after, 1e-4 rad: the joint is mitred
    uint8_t ca[4], cb[4];                         // colours
    uint16_t layer, pad;
};
static_assert(sizeof(PrintLine) == 36, "packed for the GPU");

/** Something to draw: lines [first, first + count) of a level. */
struct PrintDraw { int level; uint32_t first, count; float distance; bool flat; };     // flat: its lines are finer than a pixel, one face each will do

class Shell {
public:
    // levels: seen from outside, from fine to coarse; then the lines inside, fine and coarse
    enum { Fine, Straight, By2, By4, By8, InsideFine, Inside, Levels };
    struct Block { float lo[3], hi[3]; uint32_t at[Levels][2]; float layer; };      // at: [first, end) in each level; layer: its usual layer height
    struct Level { std::vector<PrintLine> lines; std::vector<uint32_t> ids; };      // ids: the point each line starts at, rising within a block
    Level level[Levels];
    std::vector<Block> blocks;
    float origin[3] = {}, unit = 0.005f;
    std::vector<uint8_t> outside;                 // for each point: can its line be seen from outside
    size_t lines = 0, seen = 0;                   // shown lines, and how many of them can be seen

    static constexpr float kTolerance[Levels] = {0.01f, 0.06f, 0.15f, 0.30f, 0.60f, 0.03f, 0.20f};      // mm a line may leave its path
    static constexpr int kLayers[Levels] = {1, 1, 2, 4, 8, 1, 1};

    /** Which lines can be seen from outside. */
    void find(const std::vector<PrintPoint>& pts) {
        outside.assign(pts.size(), 0); lines = seen = 0;
        Grid g; if (!g.make(pts)) return;
        g.fill(pts); g.flow();
        const size_t n = pts.size(); const unsigned jobs = workers();
        std::vector<size_t> all(jobs), some(jobs);
        parallel(jobs, [&](unsigned k) {
            for (size_t i = n * k / jobs; i < n * (k + 1) / jobs; ++i) { if (!drawn(pts, i)) continue; ++all[k]; if (g.touches(pts[i], pts[i + 1])) { outside[i] = 1; ++some[k]; } }
        });
        for (unsigned k = 0; k < jobs; ++k) { lines += all[k]; seen += some[k]; }
        cells = std::move(g);
    }

    /** Can something small at this point be seen? After find(), until thin(). */
    bool visible(const PrintPoint& p) const { return cells.d && cells.touches(p, p); }
    /** The part of the grid that only find() and visible() need goes; build() needs the rest. */
    void thin() { cells.near.clear(); cells.near.shrink_to_fit(); }
    /** One line on its own, as the lists have them. */
    PrintLine line(const std::vector<PrintPoint>& p, size_t i) const { return pack(p, Found{uint32_t(i), uint32_t(i + 1), 0, 0}); }

    /** The lists to draw. After find(); again when only the colours changed. */
    void build(const std::vector<PrintPoint>& pts) {
        blocks.clear(); for (Level& l : level) { l.lines.clear(); l.ids.clear(); }
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f}; double heights = 0, count = 0;
        for (size_t i = 0; i + 1 < pts.size(); ++i) if (drawn(pts, i)) {
            for (int k = 0; k < 3; ++k) for (size_t j : {i, i + 1}) { lo[k] = std::min(lo[k], pts[j].p[k]); hi[k] = std::max(hi[k], pts[j].p[k]); }
            if (pts[i].kind == PrintPoint::Solid) { heights += pts[i].height; ++count; }
        }
        if (lo[0] > hi[0]) return;
        usual = count ? float(heights / count) : 0.2f;
        for (int k = 0; k < 3; ++k) origin[k] = lo[k];
        unit = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1.f}) / 65000.f;
        // blocks: tiles of the plate, and bands of layers a whole number of the coarsest level high
        tile = std::max(40.f, std::max(hi[0] - lo[0], hi[1] - lo[1]) / 6); nx = int((hi[0] - lo[0]) / tile) + 1; ny = int((hi[1] - lo[1]) / tile) + 1;
        band = usual * 8 * std::max(1.f, std::ceil(5.f / (usual * 8))); nz = int((hi[2] - lo[2] + usual) / band) + 1; base = lo[2] - usual * 0.5f;
        std::vector<Found> found[Levels];
        parallel(Levels, [&](unsigned l) { collect(pts, int(l), found[l]); });
        std::vector<std::vector<uint32_t>> starts(Levels);
        const size_t nb = size_t(nx) * ny * nz;
        parallel(Levels, [&](unsigned l) {
            std::vector<uint32_t>& s = starts[l]; s.assign(nb + 1, 0); for (const Found& f : found[l]) ++s[f.block + 1];
            for (size_t k = 0; k < nb; ++k) s[k + 1] += s[k];
            std::vector<uint32_t> next(s.begin(), s.end() - 1); level[l].lines.resize(found[l].size()); level[l].ids.resize(found[l].size());
            // (coarse walls were chosen from the top down: back into the order they are printed in)
            if (kLayers[l] > 1) std::sort(found[l].begin(), found[l].end(), [](const Found& a, const Found& b) { return a.id < b.id; });
            for (const Found& f : found[l]) { const uint32_t at = next[f.block]++; level[l].lines[at] = pack(pts, f); level[l].ids[at] = f.id; }
        });
        for (size_t b = 0; b < nb; ++b) {
            Block k; bool any = false; for (int l = 0; l < Levels; ++l) { k.at[l][0] = starts[l][b]; k.at[l][1] = starts[l][b + 1]; any = any || k.at[l][1] > k.at[l][0]; }
            if (!any) continue;
            for (int a = 0; a < 3; ++a) { k.lo[a] = 1e9f; k.hi[a] = -1e9f; }
            for (int l = 0; l < Levels; ++l) for (uint32_t i = k.at[l][0]; i < k.at[l][1]; ++i) {
                const PrintLine& e = level[l].lines[i]; const float r = std::max({e.ha, e.hb, e.wa, e.wb}) / 8192.f;
                for (int a = 0; a < 3; ++a) { const float u = origin[a] + e.a[a] * unit, v = origin[a] + e.b[a] * unit; k.lo[a] = std::min({k.lo[a], u - r, v - r}); k.hi[a] = std::max({k.hi[a], u + r, v + r}); }
            }
            k.layer = usual; blocks.push_back(k);
        }
    }
    bool ready() const { return !blocks.empty(); }
    /** The lists without the grid, which stays here for the next build(). */
    Shell take() {
        Shell s; for (int l = 0; l < Levels; ++l) s.level[l] = std::move(level[l]);
        s.blocks = std::move(blocks); std::copy(origin, origin + 3, s.origin); s.unit = unit; s.lines = lines; s.seen = seen; for (Level& l : level) l = Level{};
        blocks.clear(); thin(); return s;
    }

    struct View {
        float eye[3];                             // mm
        float planes[6][4]; int nplanes = 0;      // what both eyes see: inside where dot(plane, (p, 1)) >= 0
        float pixel = 0.0011f; bool parallel = false;      // the angle of a pixel, radians (larger: coarser); parallel: its size, mm
        uint32_t from = 0, to = ~0u;              // the points shown: [from, to)
        float cutTop = 1e9f, cutLow = -1e9f;      // mm: what was printed above and below is not shown, so the inside is seen there
        float deep = 20.f;                        // mm the inside is drawn below the cut
        float clip[4] = {0, 0, 0, 1}; bool clipped = false;      // the section view: cut away where dot(clip, (p, 1)) < 0
    };
    /** What to draw for a view, the nearest first; returns the number of lines. */
    size_t choose(const View& v, std::vector<PrintDraw>& out, uint32_t* last = nullptr) const {
        out.clear(); size_t total = 0;
        for (const Block& b : blocks) {
            bool hidden = false;
            const auto corner = [&](const float* q, bool most) { float s = q[3]; for (int a = 0; a < 3; ++a) s += q[a] * ((q[a] > 0) == most ? b.hi[a] : b.lo[a]); return s; };
            for (int k = 0; k < v.nplanes && !hidden; ++k) hidden = corner(v.planes[k], true) < 0;
            if (hidden || (v.clipped && corner(v.clip, true) < 0)) continue;
            float d2 = 0; for (int a = 0; a < 3; ++a) { const float d = std::max({b.lo[a] - v.eye[a], 0.f, v.eye[a] - b.hi[a]}); d2 += d * d; }
            const float d = std::max(std::sqrt(d2), 1.f), px = v.parallel ? v.pixel : d * v.pixel;
            // its inside shows where the slider or a section opens it
            const bool open = (b.hi[2] > v.cutTop - v.deep && b.lo[2] < v.cutTop + 1) || (b.lo[2] < v.cutLow + 2 && b.hi[2] > v.cutLow - 1) || (v.clipped && corner(v.clip, false) < v.deep);
            int l = Fine;
            if (px > kTolerance[Straight] * 3) l = Straight;
            // (at a cut the single layers stay: a wall of several could reach past it)
            const bool edge = (b.hi[2] > v.cutTop - b.layer * 8 && b.lo[2] < v.cutTop + 1) || (b.lo[2] < v.cutLow + b.layer * 8 && b.hi[2] > v.cutLow - 1);
            if (!edge) for (int k : {By2, By4, By8}) if (b.layer * kLayers[k] <= px) l = k;
            const bool flat = b.layer <= px && !v.clipped;
            total += add(b, l, v, d, flat, out);
            if (open) total += add(b, px > kTolerance[Inside] * 2 ? Inside : InsideFine, v, d, flat, out);
        }
        // The last line may run on past the end of what is shown, where it stands for several short ones: it is left out, and *last is
        // where it starts, so that the caller draws the short ones from there.
        if (last) {
            *last = ~0u; PrintDraw* at = nullptr;
            for (PrintDraw& d : out) { const uint32_t id = level[d.level].ids[d.first + d.count - 1]; if (!at || id > *last) { *last = id; at = &d; } }
            if (at) { --at->count; --total; }
        }
        out.erase(std::remove_if(out.begin(), out.end(), [](const PrintDraw& d) { return !d.count; }), out.end());
        // Every draw costs the driver time, hundreds of them more than the lines in them: blocks that lie next to each other in a list go
        // together. With everything shown also over a few lines that only the edge of the picture hides.
        const uint32_t gap = !v.from && v.to == ~0u && !v.clipped ? 400 : 0;
        std::sort(out.begin(), out.end(), [](const PrintDraw& a, const PrintDraw& b) { return a.level != b.level ? a.level < b.level : a.first < b.first; });
        size_t n = 0;
        for (const PrintDraw& d : out) {
            PrintDraw* p = n ? &out[n - 1] : nullptr;
            if (p && p->level == d.level && p->flat == d.flat && d.first - (p->first + p->count) <= gap) { total += d.first - (p->first + p->count); p->count = d.first + d.count - p->first; p->distance = std::min(p->distance, d.distance); }
            else out[n++] = d;
        }
        out.resize(n);
        std::sort(out.begin(), out.end(), [](const PrintDraw& a, const PrintDraw& b) { return a.distance < b.distance; });
        return total;
    }

private:
    struct Found { uint32_t id, end, block; float low; };      // the line from point id to point end; low: how far it reaches down (0: its own height)
    float tile = 40, band = 5, base = 0, usual = 0.2f; int nx = 1, ny = 1, nz = 1;

    static bool drawn(const std::vector<PrintPoint>& p, size_t i) { return p[i].line && p[i].shown && p[i].kind != PrintPoint::None && i + 1 < p.size(); }
    static unsigned workers() { return std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u); }      // (never every core: the headset's frame needs one)
    template <class F> static void parallel(unsigned n, F f) {
        const unsigned w = std::min(n, workers()); std::vector<std::thread> t;
        const auto run = [&](unsigned k) { for (unsigned i = k; i < n; i += w) f(i); };
        for (unsigned k = 1; k < w; ++k) t.emplace_back(run, k);
        run(0); for (auto& x : t) x.join();
    }

    // ---- the cells: rows of bits, one grid of them for every slab of height
    struct Grid {
        float x0 = 0, y0 = 0, z0 = 0, c = 0.25f, dz = 0.2f; int w = 0, h = 0, d = 0, words = 0; size_t slab = 0;
        std::vector<uint64_t> solid, air, near;

        bool make(const std::vector<PrintPoint>& p) {
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f}, wide = 0, high = 0; std::vector<uint32_t> heights(200); size_t total = 0;
            for (size_t i = 0; i + 1 < p.size(); ++i) if (drawn(p, i)) {
                for (int k = 0; k < 3; ++k) for (size_t j : {i, i + 1}) { lo[k] = std::min(lo[k], p[j].p[k]); hi[k] = std::max(hi[k], p[j].p[k]); }
                wide = std::max({wide, p[i].width, p[i + 1].width}); high = std::max({high, p[i].height, p[i + 1].height});
                if (p[i].kind == PrintPoint::Solid) { ++heights[std::clamp(int(p[i].height * 100 + 0.5f), 0, 199)]; ++total; }
            }
            if (lo[0] > hi[0]) return false;
            // a slab is one layer of the print: two layers in one slab would hide one behind the other. With layers of several heights, a low one
            size_t sum = 0; int low = 0; while (low < 199 && (sum += heights[low]) <= total / 10) ++low;
            dz = total ? std::clamp(low * 0.01f, 0.06f, 1.f) : 0.2f; float middle = lo[2];
            for (size_t i = p.size() / 2; i + 1 < p.size(); ++i) if (drawn(p, i) && p[i].kind == PrintPoint::Solid && std::fabs(p[i].height - dz) < 0.006f) { middle = p[i].p[2]; break; }
            wide = std::min(wide, 4.f); high = std::min(high, 2.f);
            // memory for it is bounded: larger prints get larger cells
            const double vx = hi[0] - lo[0] + 2 * wide, vy = hi[1] - lo[1] + 2 * wide, vz = hi[2] - lo[2] + 2 * high, most = 4.5e8; c = 0.25f;
            while (vx / c * (vy / c) * (vz / dz) > most) { if (c < 0.6f) c *= 1.03f; else { c *= 1.03f; dz *= 1.03f; } }
            w = int(vx / c) + 6; h = int(vy / c) + 6; d = int(vz / dz) + 5; words = (w + 63) / 64; w = words * 64; slab = size_t(words) * h;
            x0 = lo[0] - wide - 3 * c; y0 = lo[1] - wide - 3 * c; z0 = lo[2] - high * 0.5f - 2 * dz;
            z0 = middle - (std::floor((middle - z0) / dz) + 0.5f) * dz;                               // (the layers in the middle of their slabs)
            solid.assign(slab * d, 0); return true;
        }
        // the slabs a line fills: its middle half, so that layers of any height lie over each other without a gap
        void slabs(float z, float height, int* a, int* b) const {
            *a = std::clamp(int((z - height * 0.25f - z0) / dz), 1, d - 2); *b = std::clamp(int((z + height * 0.25f - z0) / dz), *a, d - 2);
        }
        template <class F> void rows(const PrintPoint& p, const PrintPoint& q, float r, F f) const {       // the cells whose middle is within r of the line
            const float ax = (p.p[0] - x0) / c - 0.5f, ay = (p.p[1] - y0) / c - 0.5f, bx = (q.p[0] - x0) / c - 0.5f, by = (q.p[1] - y0) / c - 0.5f, R = r / c;
            const float dx = bx - ax, dy = by - ay, L = std::sqrt(dx * dx + dy * dy);
            const int y1 = std::max(0, int(std::ceil(std::min(ay, by) - R))), y2 = std::min(h - 1, int(std::floor(std::max(ay, by) + R)));
            for (int y = y1; y <= y2; ++y) {
                float lo = 1e9f, hi = -1e9f;
                for (int k = 0; k < 2; ++k) { const float cx = k ? bx : ax, cy = k ? by : ay, t = R * R - (y - cy) * (y - cy); if (t >= 0) { const float s = std::sqrt(t); lo = std::min(lo, cx - s); hi = std::max(hi, cx + s); } }
                if (L > 1e-4f) {        // the band between the two round ends: |cross| <= R, 0 <= along <= L
                    const float ux = dx / L, uy = dy / L; float l = -1e9f, g = 1e9f; bool none = false;
                    const auto cut = [&](float k, float from, float to) { if (std::fabs(k) < 1e-5f) { if (from > 0 || to < 0) none = true; return; } const float s = from / k, e = to / k; l = std::max(l, std::min(s, e)); g = std::min(g, std::max(s, e)); };
                    const float ry = y - ay; cut(-uy, -R - ux * ry, R - ux * ry); cut(ux, -uy * ry, L - uy * ry);
                    if (!none && l <= g) { lo = std::min(lo, ax + l); hi = std::max(hi, ax + g); }
                }
                const int a = std::max(0, int(std::ceil(lo))), b = std::min(w - 1, int(std::floor(hi))); if (a <= b) f(y, a, b);
            }
        }
        static void set(uint64_t* row, int a, int b) {
            const int i = a >> 6, j = b >> 6; const uint64_t m = ~0ull << (a & 63), n = ~0ull >> (63 - (b & 63));
            if (i == j) { row[i] |= m & n; return; }
            row[i] |= m; for (int k = i + 1; k < j; ++k) row[k] = ~0ull; row[j] |= n;
        }
        static bool any(const uint64_t* row, int a, int b) {
            const int i = a >> 6, j = b >> 6; const uint64_t m = ~0ull << (a & 63), n = ~0ull >> (63 - (b & 63));
            if (i == j) return row[i] & m & n;
            if ((row[i] & m) || (row[j] & n)) return true;
            for (int k = i + 1; k < j; ++k) if (row[k]) return true;
            return false;
        }
        void fill(const std::vector<PrintPoint>& p) {
            // each worker has its own slabs, so no two write to the same one
            const unsigned jobs = workers();
            parallel(jobs, [&](unsigned k) {
                const int from = int(int64_t(d) * k / jobs), to = int(int64_t(d) * (k + 1) / jobs);
                for (size_t i = 0; i + 1 < p.size(); ++i) {
                    if (!drawn(p, i) || p[i].kind != PrintPoint::Solid) continue;
                    int a, b; slabs((p[i].p[2] + p[i + 1].p[2]) * 0.5f, std::max(p[i].height, std::fabs(p[i].p[2] - p[i + 1].p[2])), &a, &b); a = std::max(a, from); b = std::min(b, to - 1); if (a > b) continue;
                    rows(p[i], p[i + 1], std::min(std::max(p[i].width, p[i + 1].width), 4.f) * 0.5f + 0.05f, [&](int y, int x1, int x2) { for (int s = a; s <= b; ++s) set(&solid[slab * s + size_t(words) * y], x1, x2); });
                }
            });
        }
        // out |= in spread by one cell to the four sides
        void spread(const uint64_t* in, uint64_t* out) const {
            for (int y = 0; y < h; ++y) { const uint64_t* r = in + size_t(words) * y; uint64_t* o = out + size_t(words) * y;
                for (int k = 0; k < words; ++k) {
                    uint64_t v = r[k] | (r[k] << 1) | (r[k] >> 1); if (k) v |= r[k - 1] >> 63; if (k + 1 < words) v |= r[k + 1] << 63;
                    if (y) v |= r[k - words];
                    if (y + 1 < h) v |= r[k + words];
                    o[k] |= v;
                } }
        }
        // the same, and to the corners
        void around(const uint64_t* in, uint64_t* out) const {
            for (int y = 0; y < h; ++y) for (int from = std::max(0, y - 1); from <= std::min(h - 1, y + 1); ++from) {
                const uint64_t* r = in + size_t(words) * from; uint64_t* o = out + size_t(words) * y;
                for (int k = 0; k < words; ++k) o[k] |= r[k] | (r[k] << 1) | (r[k] >> 1) | (k ? r[k - 1] >> 63 : 0) | (k + 1 < words ? r[k + 1] << 63 : 0);
            }
        }
        // along a row: every free run that holds some air is air (a carry runs through it, in both directions)
        static bool run(uint64_t* a, const uint64_t* e, int words) {
            bool changed = false; uint64_t carry = 0;
            for (int k = 0; k < words; ++k) {
                const uint64_t s = (a[k] & e[k]) | (carry & e[k]), sum = e[k] + s, n = ((sum ^ e[k]) & e[k]) | s; const uint64_t over = sum < e[k] ? 1 : 0;
                if (n & ~a[k]) { a[k] |= n; changed = true; }
                carry = over || (a[k] >> 63 & 1);
            }
            carry = 0;
            for (int k = words; k-- > 0;) {
                uint64_t v = a[k] | (carry << 63 & e[k]);                                                 // downwards: doubling steps
                uint64_t f = e[k]; v |= f & (v >> 1); f &= f >> 1; v |= f & (v >> 2); f &= f >> 2; v |= f & (v >> 4); f &= f >> 4; v |= f & (v >> 8); f &= f >> 8; v |= f & (v >> 16); f &= f >> 16; v |= f & (v >> 32);
                v &= e[k] | a[k]; if (v & ~a[k]) { a[k] |= v; changed = true; }
                carry = a[k] & 1;
            }
            return changed;
        }
        bool within(uint64_t* a, const uint64_t* e) const {
            bool ever = false;
            for (;;) {
                bool changed = false;
                for (int pass = 0; pass < 2; ++pass) for (int n = 0; n < h; ++n) {
                    const int y = pass ? h - 1 - n : n, from = pass ? y + 1 : y - 1; uint64_t* r = a + size_t(words) * y; const uint64_t* f = e + size_t(words) * y; bool grew = false;
                    if (from >= 0 && from < h) { const uint64_t* o = a + size_t(words) * from; for (int k = 0; k < words; ++k) { const uint64_t v = o[k] & f[k] & ~r[k]; if (v) { r[k] |= v; grew = true; } } }
                    if (grew || (!ever && !pass)) grew = run(r, f, words) || grew;
                    changed = changed || grew;
                }
                ever = ever || changed; if (!changed) return ever;
            }
        }
        void flow() {
            // wide openings first: air does not get in through a gap of less than three cells, or one pinhole would show all of the inside
            std::vector<uint64_t> freely(slab * d); air.assign(slab * d, 0);
            parallel(unsigned(d), [&](unsigned s) {
                uint64_t *f = &freely[slab * s], *a = &air[slab * s]; spread(&solid[slab * s], f); for (size_t k = 0; k < slab; ++k) f[k] = ~f[k];
                if (s == 0 || int(s) == d - 1) { std::copy(f, f + slab, a); return; }
                for (int y = 0; y < h; ++y) { uint64_t* r = a + size_t(words) * y; if (y == 0 || y == h - 1) std::copy(f + size_t(words) * y, f + size_t(words) * (y + 1), r); else { r[0] |= 1 & f[size_t(words) * y]; r[words - 1] |= (1ull << 63) & f[size_t(words) * y + words - 1]; } }
                within(a, f);
            });
            for (bool changed = true; changed;) {
                changed = false;
                for (int pass = 0; pass < 2; ++pass) for (int n = 1; n < d; ++n) {
                    const int s = pass ? d - 1 - n : n, from = pass ? s + 1 : s - 1; uint64_t* a = &air[slab * s]; const uint64_t *o = &air[slab * from], *f = &freely[slab * s]; bool grew = false;
                    for (size_t k = 0; k < slab; ++k) { const uint64_t v = o[k] & f[k] & ~a[k]; if (v) { a[k] |= v; grew = true; } }
                    if (grew) { within(a, f); changed = true; }
                }
            }
            // then a little way into the narrow ones: grooves, lettering
            std::vector<uint64_t> next(slab * d);
            for (int step = 0; step < 10; ++step) {
                parallel(unsigned(d), [&](unsigned s) {
                    uint64_t* o = &next[slab * s]; const uint64_t* a = &air[slab * s]; std::copy(a, a + slab, o); spread(a, o);
                    if (s) { const uint64_t* q = a - slab; for (size_t k = 0; k < slab; ++k) o[k] |= q[k]; }
                    if (int(s) + 1 < d) { const uint64_t* q = a + slab; for (size_t k = 0; k < slab; ++k) o[k] |= q[k]; }
                    const uint64_t* w_ = &solid[slab * s]; for (size_t k = 0; k < slab; ++k) o[k] &= ~w_[k];
                });
                air.swap(next);
            }
            // a cell beside (corners too), over or under air is where something can be seen
            parallel(unsigned(d), [&](unsigned s) {
                uint64_t* o = &next[slab * s]; const uint64_t* a = &air[slab * s]; std::fill(o, o + slab, 0); around(a, o);
                if (s) { const uint64_t* q = a - slab; for (size_t k = 0; k < slab; ++k) o[k] |= q[k]; }
                if (int(s) + 1 < d) { const uint64_t* q = a + slab; for (size_t k = 0; k < slab; ++k) o[k] |= q[k]; }
            });
            near.swap(next); air.clear(); air.shrink_to_fit();
        }
        bool touches(const PrintPoint& p, const PrintPoint& q) const {
            int a, b; slabs((p.p[2] + q.p[2]) * 0.5f, std::max(p.height, std::fabs(p.p[2] - q.p[2])), &a, &b); bool t = false;
            const float more = p.height < dz * 0.9f || p.height > dz * 1.1f ? c : 0;                 // (shares its slab with another layer, which may stand out further)
            rows(p, q, std::max(std::min(std::max(p.width, q.width), 4.f) * 0.5f + 0.05f, 0.71f * c) + more, [&](int y, int x1, int x2) { for (int s = a; s <= b && !t; ++s) t = any(&near[slab * s + size_t(words) * y], x1, x2); });
            return t;
        }
        bool at(const std::vector<uint64_t>& v, float x, float y, int s) const {
            const int i = int((x - x0) / c), j = int((y - y0) / c); return i >= 0 && j >= 0 && i < w && j < h && s >= 0 && s < d && (v[slab * s + size_t(words) * j + (i >> 6)] >> (i & 63) & 1);
        }
    } cells;

    uint32_t blockOf(const PrintPoint& p, const PrintPoint& q) const {
        const int x = std::clamp(int(((p.p[0] + q.p[0]) * 0.5f - origin[0]) / tile), 0, nx - 1), y = std::clamp(int(((p.p[1] + q.p[1]) * 0.5f - origin[1]) / tile), 0, ny - 1), z = std::clamp(int((p.p[2] - base) / band), 0, nz - 1);
        return uint32_t((z * ny + y) * nx + x);
    }
    static bool alike(uint32_t a, uint32_t b, int by) { for (int k = 0; k < 24; k += 8) if (std::abs(int(a >> k & 255) - int(b >> k & 255)) > by) return false; return true; }

    void collect(const std::vector<PrintPoint>& p, int l, std::vector<Found>& out) const {
        const float tol = kTolerance[l]; const bool inside = l >= InsideFine; const size_t n = p.size();
        const auto mine = [&](size_t i) { return drawn(p, i) && (outside[i] != 0) != inside; };
        for (size_t i = 0; i + 1 < n;) {
            if (!mine(i)) { ++i; continue; }
            // as far as one straight line stays within the tolerance of the path
            size_t end = i + 1; const PrintPoint& a = p[i];
            while (end < n && end - i < 96 && mine(end) && p[end].role == a.role && p[end].kind == a.kind && p[end].layer == a.layer) {
                const PrintPoint &e = p[end + 1], &m = p[end];
                if (std::fabs(e.width - a.width) > 0.1f * a.width || std::fabs(m.height - a.height) > 0.02f || std::fabs(e.p[2] - a.p[2]) > 1e-3f || !alike(m.color, a.color, 12) || !alike(e.color, a.color, 12)) break;
                const float dx = e.p[0] - a.p[0], dy = e.p[1] - a.p[1], L = std::sqrt(dx * dx + dy * dy); if (L < 1e-4f || L > tile * 0.5f) break;
                bool close = true; float before = 0;
                for (size_t k = i + 1; k <= end && close; ++k) { const float x = p[k].p[0] - a.p[0], y = p[k].p[1] - a.p[1], along = (x * dx + y * dy) / L; close = std::fabs(x * dy - y * dx) <= tol * L && along >= before - 1e-3f && along <= L + 1e-3f; before = along; }
                if (!close) break;
                ++end;
            }
            out.push_back({uint32_t(i), uint32_t(end), blockOf(a, p[end]), 0}); i = end;
        }
        if (kLayers[l] > 1) raise(p, l, out);
    }

    /** The walls of several layers as one: in each group of layers, from its top down, a line under one that is kept already goes, and
     *  the kept one reaches down to the group's foot wherever the print is solid under it. */
    void raise(const std::vector<PrintPoint>& p, int l, std::vector<Found>& f) const {
        const float high = usual * kLayers[l]; const auto group = [&](const Found& e) { return int((p[e.id].p[2] - base) / high); };
        std::vector<std::pair<int, uint32_t>> order(f.size()); for (uint32_t i = 0; i < f.size(); ++i) order[i] = {group(f[i]), i};
        std::sort(order.begin(), order.end(), [&](const auto& a, const auto& b) { if (a.first != b.first) return a.first < b.first; const float u = p[f[a.second].id].p[2], v = p[f[b.second].id].p[2]; return u != v ? u > v : a.second < b.second; });
        std::vector<uint64_t> kept(cells.slab); std::vector<Found> out; out.reserve(f.size() / 2); std::vector<uint32_t> layer; float at = -1e9f; int now = -1;
        const auto stamp = [&] { for (uint32_t i : layer) { const PrintPoint &a = p[f[i].id], &b = p[f[i].end]; cells.rows(a, b, std::max(0.3f * a.width, 0.71f * cells.c), [&](int y, int x1, int x2) { Grid::set(&kept[size_t(cells.words) * y], x1, x2); }); } layer.clear(); };
        for (const auto& [g, i] : order) {
            Found e = f[i]; const PrintPoint &a = p[e.id], &b = p[e.end];
            if (a.kind != PrintPoint::Solid || a.p[2] != b.p[2]) { out.push_back(e); continue; }
            if (g != now) { now = g; std::fill(kept.begin(), kept.end(), 0); layer.clear(); at = a.p[2]; }
            if (a.p[2] < at - 1e-3f) { stamp(); at = a.p[2]; }                                 // only lines of the layers above hide one
            const float dx = b.p[0] - a.p[0], dy = b.p[1] - a.p[1]; const int steps = std::max(1, int(std::sqrt(dx * dx + dy * dy) / cells.c)); bool covered = true;
            for (int k = 0; k <= steps && covered; ++k) covered = bit(kept, a.p[0] + dx * k / steps, a.p[1] + dy * k / steps);
            if (covered) continue;
            // down to the group's foot, as far as there is something under it
            const float foot = base + g * high, own = a.p[2] - a.height * 0.5f; float low = own; const int from = int((own - cells.dz * 0.5f - cells.z0) / cells.dz), to = std::max(0, int((foot + cells.dz * 0.3f - cells.z0) / cells.dz)); bool full = own > foot + 0.02f;
            for (int s = from; s >= to && full; --s) { for (int k = 0; k <= 4 && full; ++k) full = cells.at(cells.solid, a.p[0] + dx * k / 4, a.p[1] + dy * k / 4, s); if (full) low = std::max(foot, std::min(low, cells.z0 + s * cells.dz)); }
            e.low = own - low; out.push_back(e); layer.push_back(i);
        }
        f.swap(out);
    }
    bool bit(const std::vector<uint64_t>& v, float x, float y) const {
        const int i = int((x - cells.x0) / cells.c), j = int((y - cells.y0) / cells.c); return i >= 0 && j >= 0 && i < cells.w && j < cells.h && (v[size_t(cells.words) * j + (i >> 6)] >> (i & 63) & 1);
    }

    PrintLine pack(const std::vector<PrintPoint>& p, const Found& f) const {
        const PrintPoint &a = p[f.id], &b = p[f.end]; PrintLine o{};
        const auto put = [&](const PrintPoint& q, uint16_t* to) { for (int k = 0; k < 3; ++k) to[k] = uint16_t(std::clamp(std::lround((q.p[k] - (k == 2 ? f.low * 0.5f : 0) - origin[k]) / unit), 0l, 65535l)); };
        const auto size = [](float v) { return uint16_t(std::clamp(v * 8192.f, 0.f, 65535.f)); };
        put(a, o.a); put(b, o.b); o.ha = size(a.height + f.low); o.hb = size(b.height + f.low); if (!b.height) o.hb = o.ha; o.wa = size(a.width); o.wb = size(b.width ? b.width : a.width);
        // the joints: how far the path turns at each end, zero where it starts or stops
        const float dx = b.p[0] - a.p[0], dy = b.p[1] - a.p[1];
        const auto turn = [](float ux, float uy, float vx, float vy) { return int16_t(std::clamp(std::atan2(ux * vy - uy * vx, ux * vx + uy * vy), -3.2f, 3.2f) * 1e4f); };
        if (f.id > 0 && p[f.id - 1].line) o.ga = turn(a.p[0] - p[f.id - 1].p[0], a.p[1] - p[f.id - 1].p[1], dx, dy);
        if (b.line && f.end + 1 < p.size()) o.gb = turn(dx, dy, p[f.end + 1].p[0] - b.p[0], p[f.end + 1].p[1] - b.p[1]);
        for (int k = 0; k < 3; ++k) { o.ca[k] = uint8_t(a.color >> (16 - 8 * k)); o.cb[k] = uint8_t(b.color >> (16 - 8 * k)); }
        o.ca[3] = o.cb[3] = 255; o.layer = a.layer; return o;
    }

    size_t add(const Block& b, int l, const View& v, float d, bool flat, std::vector<PrintDraw>& out) const {
        const uint32_t* ids = level[l].ids.data(); const auto cut = [&](uint32_t id) { return id == ~0u ? b.at[l][1] : uint32_t(std::lower_bound(ids + b.at[l][0], ids + b.at[l][1], id) - ids); };
        const uint32_t first = v.from ? cut(v.from) : b.at[l][0], end = cut(v.to); if (end <= first) return 0;
        out.push_back({l, first, end - first, d, flat}); return end - first;
    }
};

}  // namespace ar
