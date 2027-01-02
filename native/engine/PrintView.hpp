// Draws a sliced print in every frame of a headset, or in the window: the lists of print_shell.h with instanced lines, shaded as
// libvgcode shades them. What differs from it: the lines come ready made from buffers, what cannot be seen is never sent, and nothing
// in the fragment shader keeps the GPU from skipping what is covered. OpenGL thread only, besides give() and clear().
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <Eigen/Geometry>

#include "print_shell.h"

namespace orca {

class PrintView
{
public:
    // a retraction, a seam, a tool change ...
    struct Marker { float p[3]; float height, width; uint8_t color[4]; uint32_t id; uint16_t layer, pad; };
    struct Print { ar::Shell shell; std::vector<Marker> seen, inside; };
    struct Look
    {
        uint32_t from{0}, to{0};                       // the points shown: [from, to)
        bool     whole{true};                          // nothing of the print is cut off by the sliders
        float    cut_top{1e9f}, cut_low{-1e9f};
        int      lit[2]{-1, -1}, grey_below{0};        // ViewerImpl::set_layer_colors
        float    dim{-1.f};
        std::vector<ar::PrintPoint> tail;              // the last points before `to`, the first one is tail_first
        uint32_t tail_first{0};
        float    clip[4]{0.f, 0.f, 0.f, 1.f};
        // set by the caller for each picture
        float    light_top[3]{-0.4574957f, 0.4574957f, 0.7624929f}, exposure{1.f}, saturation{1.15f};
        float    shadow{0.f}, shadow_texel{0.f};       // the shadow map is bound to texture unit 4
        float    shadow_vp[16]{};
    };
    void gl_created();
    void give(std::shared_ptr<Print> p);
    void clear();
    // false: nothing ready yet. first: the first eye (or the only picture) of a frame; the second one takes its levels of detail
    bool draw(const Eigen::Matrix4f &view, const Eigen::Matrix4f &proj, int width, const Look &look, bool first);
    // the same lines as depth only, for the realistic view's shadow map
    void draw_casters(const Eigen::Matrix4f &light_view, const Eigen::Matrix4f &light_proj, const Look &look);
    bool waiting() const { return m_waiting; }         // one more frame is needed
    bool failed() const { return m_failed; }
    // 1: as fine as the headset's pixels; less: coarser, for a headset that misses frames
    static void set_detail(float d) { s_detail = d; }
    struct Cost { int lines, triangles, draws; };
    static Cost cost();                                // of the last frame, both eyes

private:
    struct Gpu { std::shared_ptr<Print> print; unsigned vao{0}, buffers[ar::Shell::Levels + 2]{}; size_t sent[ar::Shell::Levels + 2]{}; bool ready{false}; };
    struct Program { unsigned id{0}; int view, proj, eye, origin, unit, pixel, light_top, tone, lit, grey, dim, clip, shadow_map, shadow_vp, shadow; };
    bool programs();
    void release(Gpu &g);
    void send();
    void lines(const Gpu &g, unsigned buffer, size_t first) const;
    void use(const Program &p, const Eigen::Matrix4f &view, const Eigen::Matrix4f &proj, const Look &look, const Eigen::Vector3f &eye, float pixel = 0.f) const;   // pixel: as Shell::View has it
    void draw_markers(const Eigen::Matrix4f &view, const Eigen::Matrix4f &proj, const Look &look, const Eigen::Vector3f &eye, float pixel);

    std::mutex             m_mutex;
    std::shared_ptr<Print> m_given;
    std::atomic<bool>      m_new{false}, m_gone{false}, m_waiting{false};
    Gpu                    m_now, m_next;
    Program                m_flat, m_full, m_special, m_caster, m_marker;
    unsigned               m_index{0}, m_ring_vao{0}, m_ring_vbo[2]{}, m_ring_ibo[2]{}, m_tail{0};
    bool                   m_tried{false}, m_failed{false};
    float                  m_eye[3]{};
    std::vector<ar::PrintDraw> m_draws;
    static std::atomic<float>  s_detail;
};

} // namespace orca
