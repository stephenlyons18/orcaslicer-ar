#include "PrintView.hpp"

#include <GLES3/gl3.h>
#include <android/log.h>
#include <algorithm>
#include <cmath>
#include <cstddef>

using ar::PrintDraw;
using ar::PrintLine;
using ar::Shell;

namespace orca {

std::atomic<float> PrintView::s_detail{1.f};
static std::atomic<int> s_lines{0}, s_triangles{0}, s_draws{0};
PrintView::Cost PrintView::cost() { return {s_lines, s_triangles, s_draws}; }

// The shading is Segments_Vertex_Shader_ES of libvgcode, see there. FLAT: a line finer than a pixel is one face, as bright as the two sides of
// it that are seen would be together. Every line is half a pixel wider all around: what is behind it is not drawn, so through a gap between two
// lines the room would show. SPECIAL: a section cuts it, or the realistic view's shadow falls on it.
static const char *LINE_VS = R"(
precision highp float;
precision highp int;
layout(location = 0) in vec3 at_a;
layout(location = 1) in vec3 at_b;
layout(location = 2) in vec4 size;
layout(location = 3) in vec2 turn;
layout(location = 4) in vec4 color_a;
layout(location = 5) in vec4 color_b;
layout(location = 6) in float layer;
uniform mat4 view_matrix;
uniform mat4 projection_matrix;
uniform vec3 camera_position;
uniform vec3 origin;
uniform float unit;
uniform vec2 pixel;
uniform vec3 light_top_dir;
uniform vec2 tone;
uniform ivec2 lit_layers;
uniform int grey_below_layer;
uniform float dim_brightness;
const vec3 light_front_dir = vec3(0.6985074, 0.1397015, 0.6985074);
const vec3 UP = vec3(0.0, 0.0, 1.0);
#ifdef SPECIAL
uniform vec4 clipping_plane;
out vec3 color_base;
out float color_direct;
out float cut_direct;
out vec3 world_position;
out vec3 eye_normal_;
flat out vec3 line_a;
flat out vec3 line_ab;
flat out vec4 line_size;
#else
out vec3 color;
#endif
vec3 base_color(vec3 c) {
  int l = int(layer);
  if (l == lit_layers.x || l == lit_layers.y) return c;
  if (dim_brightness >= 0.0) return floor(c * 255.0 * dim_brightness) / 255.0;
  return l < grey_below_layer ? vec3(64.0 / 255.0) : c;
}
float direct_lighting(vec3 eye_position, vec3 n) {
  return 0.48 * max(dot(n, light_top_dir), 0.0) + 0.18 * max(dot(n, light_front_dir), 0.0) +
         0.15 * pow(max(dot(-normalize(eye_position), reflect(-light_top_dir, n)), 0.0), 20.0);
}
#ifdef FLAT
const int CORNERS = 4;
#else
// which corners of the diamond a line's section is are seen: from its side, from above
const vec2 SIGNS[16] = vec2[](vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, 0.0), vec2(0.0, -1.0), vec2(0.0, -1.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, 0.0),
                              vec2(0.0, 1.0), vec2(-1.0, 0.0), vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(-1.0, 0.0), vec2(0.0, 0.0));
#endif
void main() {
  vec3 pos_a = origin + at_a * unit;
  vec3 pos_b = origin + at_b * unit;
  vec4 hw = size * (1.0 / 8192.0);
  vec3 line = pos_b - pos_a;
  float line_len = length(line);
  vec3 line_dir = line_len < 1e-4 ? vec3(1.0, 0.0, 0.0) : line / line_len;
  vec3 right_dir = abs(line_dir.z) > 0.9 ? normalize(cross(vec3(1.0, 0.0, 0.0), line_dir)) : normalize(cross(line_dir, UP));
  vec3 up_dir = normalize(cross(right_dir, line_dir));
  vec3 to_a = camera_position - pos_a, to_b = camera_position - pos_b;
  bool a_closer = dot(to_a, to_a) < dot(to_b, to_b);
  vec3 to_eye = normalize(a_closer ? to_a : to_b);
  vec2 closer = a_closer ? hw.xy : hw.zw;
  float over = dot(to_eye, up_dir), beside = dot(to_eye, right_dir);
  bool vertical_view = abs(over) * closer.y > abs(beside) * closer.x;
#ifdef FLAT
  bool first = gl_VertexID < 2;
  vec2 half_size = 0.5 * ((first ? hw.xy : hw.zw) + pixel.x * length(first ? to_a : to_b) + pixel.y);
  float side = (gl_VertexID & 1) == 0 ? 1.0 : -1.0;
  float angle = (first ? turn.x : turn.y) * 1e-4;
  vec3 near_up = up_dir * (over < 0.0 ? -1.0 : 1.0), near_right = right_dir * (beside < 0.0 ? -1.0 : 1.0);
  vec3 pos = (first ? pos_a : pos_b) + side * (vertical_view ? half_size.y * right_dir : half_size.x * up_dir);
  pos += (first ? -1.0 : 1.0) * line_dir * half_size.y * (angle == 0.0 ? 0.5 : abs(sin(0.5 * angle)));
  vec3 eye_position = (view_matrix * vec4(pos, 1.0)).xyz;
  // its near corner, the far one on the side that is seen more of, and the one on the other side
  vec3 n = mat3(view_matrix) * (vertical_view ? near_up : near_right), m = mat3(view_matrix) * (vertical_view ? near_right : near_up);
  float skew = vertical_view ? abs(beside) * closer.x / max(abs(over) * closer.y, 1e-6) : abs(over) * closer.y / max(abs(beside) * closer.x, 1e-6);
  float direct = 0.5 * direct_lighting(eye_position, n) + 0.25 * (1.0 + skew) * direct_lighting(eye_position, m) + 0.25 * (1.0 - skew) * direct_lighting(eye_position, -m);
#else
  bool first = gl_VertexID < 4;
  vec2 half_size = 0.5 * ((first ? hw.xy : hw.zw) + pixel.x * length(first ? to_a : to_b) + pixel.y);
  vec2 signs = SIGNS[gl_VertexID + (vertical_view ? 8 : 0)];
  vec3 horizontal_dir = half_size.y * right_dir;
  vec3 pos = (first ? pos_a : pos_b) + signs.x * sign(beside) * horizontal_dir + signs.y * sign(over) * half_size.x * up_dir;
  if (gl_VertexID == 2 || gl_VertexID == 7) {
    float along = gl_VertexID == 2 ? -1.0 : 1.0;
    float angle = (first ? turn.x : turn.y) * 1e-4;
    if (angle == 0.0) pos += along * line_dir * half_size.y;
    else pos += along * line_dir * half_size.y * sin(abs(angle) * 0.5) + sign(angle) * horizontal_dir * cos(abs(angle) * 0.5);
  }
  vec3 eye_position = (view_matrix * vec4(pos, 1.0)).xyz;
  vec3 normal = mat3(view_matrix) * normalize(pos - (first ? pos_a : pos_b));
  float direct = direct_lighting(eye_position, normal);
#endif
  vec3 base = base_color((first ? color_a : color_b).rgb);
#ifdef SPECIAL
  color_base = base;
  color_direct = direct;
  cut_direct = clipping_plane.xyz == vec3(0.0) ? 0.0 : direct_lighting(eye_position, mat3(view_matrix) * -clipping_plane.xyz);
  world_position = pos;
#ifdef FLAT
  eye_normal_ = n;
#else
  eye_normal_ = normal;
#endif
  line_a = pos_a; line_ab = line; line_size = hw;
#else
  vec3 c = base * (0.45 + direct) * tone.x;
  color = mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, tone.y);
#endif
  gl_Position = projection_matrix * vec4(eye_position, 1.0);
}
)";

static const char *LINE_FS = R"(
precision mediump float;
in vec3 color;
out vec4 fragment_color;
void main() { fragment_color = vec4(color, 1.0); }
)";

// Segments_Fragment_Shader_ES of libvgcode
static const char *SPECIAL_FS = R"(
precision highp float;
precision highp sampler2D;
uniform mat4 view_matrix;
uniform mat4 projection_matrix;
uniform vec3 camera_position;
uniform vec3 light_top_dir;
uniform vec2 tone;
uniform vec4 clipping_plane;
uniform sampler2D shadow_map;
uniform mat4 shadow_light_vp;
uniform vec2 shadow;
in vec3 color_base;
in float color_direct;
in float cut_direct;
in vec3 world_position;
in vec3 eye_normal_;
flat in vec3 line_a;
flat in vec3 line_ab;
flat in vec4 line_size;
out vec4 fragment_color;
const vec3 UP = vec3(0.0, 0.0, 1.0);
float shade(vec3 position, vec3 normal) {
  if (shadow.x <= 0.0) return 1.0;
  vec4 lp = shadow_light_vp * vec4(position, 1.0);
  vec3 p = lp.xyz / lp.w * 0.5 + 0.5;
  if (p.z > 1.0) return 1.0;
  float bias = mix(0.0004, 0.004, clamp(1.0 - dot(normalize(normal), light_top_dir), 0.0, 1.0)), sum = 0.0;
  for (int x = -2; x <= 2; ++x) for (int y = -2; y <= 2; ++y) sum += p.z - bias > texture(shadow_map, p.xy + vec2(float(x), float(y)) * shadow.y).r ? 1.0 : 0.0;
  return 1.0 - shadow.x * (sum / 25.0);
}
bool find_cut(out vec3 cut) {
  vec3 ray = projection_matrix[3][3] == 1.0 ? -vec3(view_matrix[0][2], view_matrix[1][2], view_matrix[2][2]) : normalize(world_position - camera_position);
  float approach = dot(clipping_plane.xyz, ray);
  if (approach <= 0.0) return false;
  cut = world_position - dot(vec4(world_position, 1.0), clipping_plane) / approach * ray;
  float length_sq = dot(line_ab, line_ab), along = length_sq < 1e-8 ? -1.0 : dot(cut - line_a, line_ab) / length_sq;
  if (along < 0.0 || along > 1.0) return false;
  vec3 line_dir = line_ab * inversesqrt(length_sq);
  vec3 right_dir = abs(line_dir.z) > 0.9 ? normalize(cross(vec3(1.0, 0.0, 0.0), line_dir)) : normalize(cross(line_dir, UP));
  vec3 offset = cut - line_a - along * line_ab;
  vec2 half_size = 0.5 * mix(line_size.xy, line_size.zw, along);
  return abs(dot(offset, right_dir)) / half_size.y + abs(dot(offset, cross(right_dir, line_dir))) / half_size.x <= 1.0;
}
void main() {
  vec3 c;
  if (dot(vec4(world_position, 1.0), clipping_plane) >= 0.0) c = color_base * (0.45 + color_direct * shade(world_position, eye_normal_));
  else {
    vec3 cut;
    if (!find_cut(cut)) discard;
    c = color_base * (0.45 + cut_direct * shade(cut, mat3(view_matrix) * -clipping_plane.xyz));
  }
  c *= tone.x;
  c = mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, tone.y);
  fragment_color = vec4(clamp(c, 0.0, 1.0), 1.0);
}
)";

static const char *CASTER_FS = R"(
precision highp float;
uniform vec4 clipping_plane;
in vec3 world_position;
void main() { if (dot(vec4(world_position, 1.0), clipping_plane) < 0.0) discard; }
)";

// Options_Vertex_Shader_ES of libvgcode
static const char *MARKER_VS = R"(
precision highp float;
precision highp int;
layout(location = 0) in vec3 at;
layout(location = 1) in vec2 size;
layout(location = 2) in vec4 color_;
layout(location = 3) in float layer;
layout(location = 4) in vec3 corner;
uniform mat4 view_matrix;
uniform mat4 projection_matrix;
uniform ivec2 lit_layers;
uniform int grey_below_layer;
uniform float dim_brightness;
uniform vec4 clipping_plane;
const vec3 light_top_dir = vec3(-0.4574957, 0.4574957, 0.7624929);
const vec3 light_front_dir = vec3(0.6985074, 0.1397015, 0.6985074);
out vec3 color;
out float clip_;
void main() {
  vec3 offset = at - vec3(0.0, 0.0, 0.5 * size.x);
  clip_ = dot(vec4(offset, 1.0), clipping_plane);
  vec3 p = (view_matrix * vec4(1.5 * size.yyx * corner + offset, 1.0)).xyz, n = mat3(view_matrix) * normalize(corner);
  vec3 c = color_.rgb;
  int l = int(layer);
  if (l != lit_layers.x && l != lit_layers.y) { if (dim_brightness >= 0.0) c = floor(c * 255.0 * dim_brightness) / 255.0; else if (l < grey_below_layer) c = vec3(64.0 / 255.0); }
  color = c * (0.55 + 0.48 * max(dot(n, light_top_dir), 0.0) + 0.18 * max(dot(n, light_front_dir), 0.0) + 0.075 * pow(max(dot(-normalize(p), reflect(-light_top_dir, n)), 0.0), 20.0));
  gl_Position = projection_matrix * vec4(p, 1.0);
}
)";
static const char *MARKER_FS = R"(
precision mediump float;
in vec3 color;
in float clip_;
out vec4 fragment_color;
void main() { if (clip_ < 0.0) discard; fragment_color = vec4(color, 1.0); }
)";

static unsigned program(const char *name, const std::string &vs, const std::string &fs)
{
    const unsigned p = glCreateProgram();
    for (int k = 0; k < 2; ++k) {
        const unsigned s = glCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        const char *src = k ? fs.c_str() : vs.c_str();
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        glAttachShader(p, s);
        glDeleteShader(s);
    }
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (ok) return p;
    char log[800] = "";
    glGetProgramInfoLog(p, sizeof log, nullptr, log);
    __android_log_print(ANDROID_LOG_ERROR, "orcacore", "print view, %s: %s", name, log);
    glDeleteProgram(p);
    return 0;
}

bool PrintView::programs()
{
    if (m_tried) return !m_failed;
    m_tried = true;
    const std::string es = "#version 300 es\n", flat = "#define FLAT\n", special = "#define SPECIAL\n";
    auto make = [](Program &p, const char *name, const std::string &vs, const std::string &fs) {
        p.id = program(name, vs, fs);
        auto at = [&](const char *u) { return glGetUniformLocation(p.id, u); };
        p.view = at("view_matrix"); p.proj = at("projection_matrix"); p.eye = at("camera_position"); p.origin = at("origin"); p.unit = at("unit"); p.pixel = at("pixel");
        p.light_top = at("light_top_dir"); p.tone = at("tone"); p.lit = at("lit_layers"); p.grey = at("grey_below_layer"); p.dim = at("dim_brightness");
        p.clip = at("clipping_plane"); p.shadow_map = at("shadow_map"); p.shadow_vp = at("shadow_light_vp"); p.shadow = at("shadow");
        return p.id != 0;
    };
    m_failed = !(make(m_flat, "flat", es + flat + LINE_VS, es + LINE_FS) && make(m_full, "full", es + LINE_VS, es + LINE_FS) &&
                 make(m_special, "special", es + special + LINE_VS, es + SPECIAL_FS) && make(m_caster, "caster", es + flat + special + LINE_VS, es + CASTER_FS) &&
                 make(m_marker, "marker", es + MARKER_VS, es + MARKER_FS));
    if (m_failed) return false;
    // SegmentTemplate::INDEX_DATA
    static const uint16_t index[24] = {0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 5, 0, 5, 6, 0, 6, 1, 5, 4, 7, 5, 7, 6};
    glBindVertexArray(0);
    glGenBuffers(1, &m_index);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_index);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof index, index, GL_STATIC_DRAW);
    // a marker: a double cone (OptionTemplate), round or with few sides
    glGenVertexArrays(1, &m_ring_vao);
    glGenBuffers(2, m_ring_vbo);
    glGenBuffers(2, m_ring_ibo);
    for (int k = 0; k < 2; ++k) {
        const int n = k ? 6 : 16;
        std::vector<float> v{0.f, 0.f, 0.5f, 0.f, 0.f, -0.5f};
        std::vector<uint16_t> i;
        for (int a = 0; a < n; ++a) {
            v.insert(v.end(), {0.5f * std::cos(a * 2 * float(M_PI) / n), 0.5f * std::sin(a * 2 * float(M_PI) / n), 0.f});
            const uint16_t p = uint16_t(2 + a), q = uint16_t(2 + (a + 1) % n);
            for (uint16_t x : {uint16_t(0), p, q, uint16_t(1), q, p}) i.push_back(x);
        }
        glBindBuffer(GL_ARRAY_BUFFER, m_ring_vbo[k]);
        glBufferData(GL_ARRAY_BUFFER, v.size() * 4, v.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ring_ibo[k]);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, i.size() * 2, i.data(), GL_STATIC_DRAW);
    }
    glGenBuffers(1, &m_tail);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return true;
}

void PrintView::gl_created()
{
    m_now = m_next = Gpu{};
    m_flat = m_full = m_special = m_caster = m_marker = Program{};
    m_tried = m_failed = m_waiting = false;
}

void PrintView::give(std::shared_ptr<Print> p)
{
    std::lock_guard<std::mutex> l(m_mutex);
    m_given = std::move(p);
    m_gone = false;
    m_new = m_waiting = true;
}

void PrintView::clear()
{
    std::lock_guard<std::mutex> l(m_mutex);
    m_given.reset();
    m_new = m_waiting = false;
    m_gone = true;
}

void PrintView::release(Gpu &g)
{
    if (g.vao) glDeleteVertexArrays(1, &g.vao);
    for (unsigned &b : g.buffers) if (b) glDeleteBuffers(1, &b);
    g = Gpu{};
}

// A large print is a hundred megabytes: a few of them with each frame, and the last print stays until the new one is complete.
void PrintView::send()
{
    if (m_gone.exchange(false)) { release(m_now); release(m_next); }
    if (m_new.exchange(false)) {
        release(m_next);
        std::lock_guard<std::mutex> l(m_mutex);
        m_next.print = std::move(m_given);
    }
    if (!m_next.print) { m_waiting = m_new.load(); return; }
    Gpu &g = m_next;
    size_t left = 6 << 20;
    if (!g.vao) glGenVertexArrays(1, &g.vao);
    glBindVertexArray(0);
    for (int k = 0; k < Shell::Levels + 2 && left; ++k) {
        const bool line = k < Shell::Levels;
        const std::vector<Marker> &m = k == Shell::Levels ? g.print->seen : g.print->inside;
        const char *data = line ? reinterpret_cast<const char *>(g.print->shell.level[k].lines.data()) : reinterpret_cast<const char *>(m.data());
        const size_t size = line ? g.print->shell.level[k].lines.size() * sizeof(PrintLine) : m.size() * sizeof(Marker);
        if (g.sent[k] >= size) continue;
        if (!g.buffers[k]) {
            glGenBuffers(1, &g.buffers[k]);
            glBindBuffer(GL_ARRAY_BUFFER, g.buffers[k]);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(size), nullptr, GL_STATIC_DRAW);
        } else glBindBuffer(GL_ARRAY_BUFFER, g.buffers[k]);
        const size_t n = std::min(left, size - g.sent[k]);
        glBufferSubData(GL_ARRAY_BUFFER, GLintptr(g.sent[k]), GLsizeiptr(n), data + g.sent[k]);
        g.sent[k] += n;
        left -= n;
        if (line && g.sent[k] >= size) std::vector<PrintLine>().swap(g.print->shell.level[k].lines);   // (only the ids are needed from now on)
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (!left) return;
    g.ready = true;
    release(m_now);
    std::swap(m_now, m_next);
    m_waiting = m_new.load();
}

void PrintView::lines(const Gpu &g, unsigned buffer, size_t first) const
{
    (void) g;
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    const char *at = reinterpret_cast<const char *>(first * sizeof(PrintLine));
    auto set = [&](unsigned i, int n, unsigned type, bool norm, size_t offset) { glVertexAttribPointer(i, n, type, norm, sizeof(PrintLine), at + offset); };
    set(0, 3, GL_UNSIGNED_SHORT, false, offsetof(PrintLine, a));
    set(1, 3, GL_UNSIGNED_SHORT, false, offsetof(PrintLine, b));
    set(2, 4, GL_UNSIGNED_SHORT, false, offsetof(PrintLine, ha));
    set(3, 2, GL_SHORT, false, offsetof(PrintLine, ga));
    set(4, 4, GL_UNSIGNED_BYTE, true, offsetof(PrintLine, ca));
    set(5, 4, GL_UNSIGNED_BYTE, true, offsetof(PrintLine, cb));
    set(6, 1, GL_UNSIGNED_SHORT, false, offsetof(PrintLine, layer));
}

void PrintView::use(const Program &p, const Eigen::Matrix4f &view, const Eigen::Matrix4f &proj, const Look &look, const Eigen::Vector3f &eye, float pixel) const
{
    const Shell &s = m_now.print->shell;
    glUseProgram(p.id);
    glUniformMatrix4fv(p.view, 1, GL_FALSE, view.data());
    glUniformMatrix4fv(p.proj, 1, GL_FALSE, proj.data());
    glUniform3f(p.eye, eye.x(), eye.y(), eye.z());
    glUniform3fv(p.origin, 1, s.origin);
    glUniform1f(p.unit, s.unit);
    if (p.pixel >= 0) { const bool flat = proj(3, 3) == 1.f; glUniform2f(p.pixel, flat ? 0.f : pixel, flat ? pixel : 0.f); }
    glUniform3fv(p.light_top, 1, look.light_top);
    glUniform2f(p.tone, look.exposure, look.saturation);
    glUniform2i(p.lit, look.lit[0], look.lit[1]);
    glUniform1i(p.grey, look.grey_below);
    glUniform1f(p.dim, look.dim);
    glUniform4fv(p.clip, 1, look.clip);
    if (p.shadow_map >= 0) {
        glUniform1i(p.shadow_map, 4);
        glUniformMatrix4fv(p.shadow_vp, 1, GL_FALSE, look.shadow_vp);
        glUniform2f(p.shadow, look.shadow, look.shadow_texel);
    }
}

static bool clipped(const PrintView::Look &l) { return l.clip[0] != 0.f || l.clip[1] != 0.f || l.clip[2] != 0.f; }

// what a picture shows: inside where dot(plane, (p, 1)) >= 0 (Gribb / Hartmann); the near and far planes are left to the GPU
static void planes(const Eigen::Matrix4f &vp, Shell::View &v)
{
    v.nplanes = 4;
    for (int k = 0; k < 4; ++k) {
        Eigen::Vector4f q = vp.row(3).transpose() + (k & 1 ? -1.f : 1.f) * vp.row(k / 2).transpose();
        for (int i = 0; i < 4; ++i) v.planes[k][i] = q[i];
    }
}

static Shell::View view_of(const PrintView::Look &look)
{
    Shell::View v{};
    v.from    = look.from;
    v.to      = look.whole ? ~0u : look.to;
    v.cutTop  = look.cut_top;
    v.cutLow  = look.cut_low;
    v.clipped = clipped(look);
    std::copy(look.clip, look.clip + 4, v.clip);
    return v;
}

bool PrintView::draw(const Eigen::Matrix4f &view, const Eigen::Matrix4f &proj, int width, const Look &look, bool first)
{
    if (!programs()) return false;
    if (first) { send(); s_lines = s_triangles = s_draws = 0; }
    if (!m_now.ready) return false;
    const Shell &s = m_now.print->shell;
    const Eigen::Matrix3f rot = view.block<3, 3>(0, 0);
    const Eigen::Vector3f eye = -(rot.transpose() * view.block<3, 1>(0, 3));
    if (first) for (int k = 0; k < 3; ++k) m_eye[k] = eye[k];   // both eyes: the same levels of detail
    const float detail = std::max(0.1f, s_detail.load());
    Shell::View v = view_of(look);
    planes(proj * view, v);
    std::copy(m_eye, m_eye + 3, v.eye);
    v.deep *= detail;
    v.pixel = 2.f / (std::max(1e-6f, proj(0, 0)) * std::max(1, width)) / detail;   // its angle, or in an orthographic view its size in mm
    v.parallel = proj(3, 3) == 1.f;
    uint32_t last = ~0u;
    int total = int(s.choose(v, m_draws, look.whole ? nullptr : &last)), triangles = 0;
    const bool special = look.shadow > 0.f || v.clipped;
    const GLboolean cull = glIsEnabled(GL_CULL_FACE);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(m_now.vao);
    for (unsigned k = 0; k < 7; ++k) { glEnableVertexAttribArray(k); glVertexAttribDivisor(k, 1); }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_index);
    const Program *now = nullptr;
    auto one = [&](unsigned buffer, size_t from, size_t count, bool flat) {
        const Program *p = special ? &m_special : flat ? &m_flat : &m_full;
        if (p != now) { use(*p, view, proj, look, eye, v.pixel * detail); now = p; }
        lines(m_now, buffer, from);
        if (p == &m_flat) { glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(count)); triangles += int(2 * count); }
        else { glDrawElementsInstanced(GL_TRIANGLES, 24, GL_UNSIGNED_SHORT, nullptr, GLsizei(count)); triangles += int(8 * count); }
    };
    for (const PrintDraw &d : m_draws) one(m_now.buffers[d.level], d.first, d.count, d.flat);
    // the moves slider: exactly up to the move it shows
    if (!look.whole && last != ~0u && last >= look.tail_first) {
        std::vector<PrintLine> t;
        for (size_t i = last - look.tail_first; i + 1 < look.tail.size() && look.tail_first + i < look.to; ++i)
            if (look.tail[i].line && look.tail[i].shown) t.push_back(s.line(look.tail, i));
        if (!t.empty()) {
            glBindBuffer(GL_ARRAY_BUFFER, m_tail);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(t.size() * sizeof(PrintLine)), t.data(), GL_STREAM_DRAW);
            one(m_tail, 0, t.size(), false);
            total += int(t.size());
        }
    }
    s_draws += int(m_draws.size());
    draw_markers(view, proj, look, eye, v.pixel);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
    if (cull) glEnable(GL_CULL_FACE);
    s_lines += total;
    s_triangles += triangles;
    return true;
}

void PrintView::draw_markers(const Eigen::Matrix4f &view, const Eigen::Matrix4f &proj, const Look &look, const Eigen::Vector3f &eye, float pixel)
{
    const Print &p = *m_now.print;
    if (p.seen.empty() && p.inside.empty()) return;
    use(m_marker, view, proj, look, eye);
    glBindVertexArray(m_ring_vao);
    // (each is about 0.7 mm: with few sides once that is a few pixels)
    const int k = pixel * (eye - Eigen::Vector3f(p.shell.origin[0], p.shell.origin[1], p.shell.origin[2])).norm() > 0.1f || p.seen.size() > 5000 ? 1 : 0;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ring_ibo[k]);
    glBindBuffer(GL_ARRAY_BUFFER, m_ring_vbo[k]);
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
    glVertexAttribDivisor(4, 0);
    glEnable(GL_CULL_FACE);
    auto draw = [&](const std::vector<Marker> &m, unsigned buffer, uint32_t from, uint32_t to) {
        const auto at = [&](uint32_t id) { return size_t(std::lower_bound(m.begin(), m.end(), id, [](const Marker &a, uint32_t b) { return a.id < b; }) - m.begin()); };
        const size_t a = at(from), b = at(to);
        if (b <= a) return;
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        const char *o = reinterpret_cast<const char *>(a * sizeof(Marker));
        for (unsigned i = 0; i < 4; ++i) { glEnableVertexAttribArray(i); glVertexAttribDivisor(i, 1); }
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Marker), o);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Marker), o + offsetof(Marker, height));
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Marker), o + offsetof(Marker, color));
        glVertexAttribPointer(3, 1, GL_UNSIGNED_SHORT, GL_FALSE, sizeof(Marker), o + offsetof(Marker, layer));
        const int n = k ? 36 : 96;
        glDrawElementsInstanced(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, nullptr, GLsizei(b - a));
        s_triangles += int(n / 3 * (b - a));
        ++s_draws;
    };
    draw(p.seen, m_now.buffers[Shell::Levels], look.from, look.to);
    // inside the print they show where it is cut open: those of the last layers
    if (!look.whole || clipped(look)) {
        uint32_t from = look.from;
        if (!clipped(look)) for (auto it = p.inside.rbegin(); it != p.inside.rend(); ++it) if (it->id < look.to && it->p[2] < look.cut_top - 20.f) { from = std::max(from, it->id); break; }
        draw(p.inside, m_now.buffers[Shell::Levels + 1], from, look.to);
    }
    glDisable(GL_CULL_FACE);
}

void PrintView::draw_casters(const Eigen::Matrix4f &light_view, const Eigen::Matrix4f &light_proj, const Look &look)
{
    if (!programs() || !m_now.ready) return;
    Shell::View v = view_of(look);
    v.parallel = true;
    v.pixel = 2.f / (std::max(1e-6f, light_proj(0, 0)) * 2048.f);
    std::vector<PrintDraw> draws;
    m_now.print->shell.choose(v, draws);
    const Eigen::Matrix3f rot = light_view.block<3, 3>(0, 0);
    const Eigen::Vector3f eye = -(rot.transpose() * light_view.block<3, 1>(0, 3)) + 1e5f * rot.row(2).transpose();   // (the light is far away: every line turns its side to it)
    glDisable(GL_CULL_FACE);
    glBindVertexArray(m_now.vao);
    for (unsigned k = 0; k < 7; ++k) { glEnableVertexAttribArray(k); glVertexAttribDivisor(k, 1); }
    use(m_caster, light_view, light_proj, look, eye);
    for (const PrintDraw &d : draws) { lines(m_now, m_now.buffers[d.level], d.first); glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(d.count)); }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

} // namespace orca
