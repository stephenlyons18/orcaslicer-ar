#include "MeshTree.hpp"

#include <map>
#include <mutex>
#include <vector>

#include "libslic3r/AABBTreeIndirect.hpp"

using namespace Slic3r;

namespace orca {

namespace {

struct Tree : MeshTree
{
    std::weak_ptr<const TriangleMesh>   owner;
    const indexed_triangle_set         *its{nullptr};
    AABBTreeIndirect::Tree3f            tree;

    double ray(const Vec3d &o, const Vec3d &d, bool (*keep)(const Vec3d &, const void *), const void *with) const override
    {
        const std::shared_ptr<const TriangleMesh> alive = owner.lock();
        if (!alive) return -1;
        if (!keep) {
            igl::Hit<float> hit;
            return AABBTreeIndirect::intersect_ray_first_hit(its->vertices, its->indices, tree, o, d, hit) ? hit.t : -1;
        }
        std::vector<igl::Hit<float>> hits;
        if (!AABBTreeIndirect::intersect_ray_all_hits(its->vertices, its->indices, tree, o, d, hits)) return -1;
        double best = -1;
        for (const igl::Hit<float> &h : hits) if (h.t >= 0 && (best < 0 || h.t < best) && keep(o + double(h.t) * d, with)) best = h.t;
        return best;
    }
    Vec3d nearest(const Vec3d &p) const override
    {
        const std::shared_ptr<const TriangleMesh> alive = owner.lock();
        if (!alive) return Vec3d::Constant(1e9);
        size_t i = 0;
        Vec3f  at = Vec3f::Zero();
        const float d = AABBTreeIndirect::squared_distance_to_indexed_triangle_set(its->vertices, its->indices, tree, Vec3f(p.cast<float>()), i, at);
        return d < 0 ? Vec3d(Vec3d::Constant(1e9)) : Vec3d(at.cast<double>());
    }
    bool inside(const Vec3d &p) const override
    {
        // the side of what a ray meets first says it; three rays vote, for one that runs through an edge, or meshes with a hole
        const std::shared_ptr<const TriangleMesh> alive = owner.lock();
        if (!alive) return false;
        static const Vec3d ways[3] = {Vec3d(0.0312, 0.0177, 1).normalized(), Vec3d(1, 0.0213, 0.0291).normalized(), Vec3d(-0.0251, -1, 0.0193).normalized()};
        int in = 0;
        for (const Vec3d &d : ways) {
            igl::Hit<float> hit;
            if (!AABBTreeIndirect::intersect_ray_first_hit(its->vertices, its->indices, tree, p, d, hit)) continue;
            const Vec3i32 &f = its->indices[hit.id];
            const Vec3f n = (its->vertices[f[1]] - its->vertices[f[0]]).cross(its->vertices[f[2]] - its->vertices[f[0]]);
            in += n.cast<double>().dot(d) > 0;
        }
        return in >= 2;
    }
};

std::mutex g_mutex;
std::map<const TriangleMesh *, std::shared_ptr<const Tree>> g_trees;

} // namespace

std::shared_ptr<const MeshTree> MeshTree::of(const TriangleMesh *mesh)
{
    std::lock_guard<std::mutex> l(g_mutex);
    auto it = g_trees.find(mesh);
    return it == g_trees.end() || it->second->owner.expired() ? nullptr : it->second;
}

void MeshTree::prepare(const std::shared_ptr<const TriangleMesh> &mesh)
{
    if (!mesh || mesh->its.indices.empty() || of(mesh.get())) return;
    auto t = std::make_shared<Tree>();
    t->owner = mesh;
    t->its   = &mesh->its;
    t->tree  = AABBTreeIndirect::build_aabb_tree_over_indexed_triangle_set(mesh->its.vertices, mesh->its.indices);
    std::lock_guard<std::mutex> l(g_mutex);
    for (auto it = g_trees.begin(); it != g_trees.end();) if (it->second->owner.expired()) it = g_trees.erase(it); else ++it;
    g_trees[mesh.get()] = t;
}

} // namespace orca
