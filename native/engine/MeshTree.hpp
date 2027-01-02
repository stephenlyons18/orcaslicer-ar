// Where a ray meets a mesh, and how far a hand is from it, in microseconds also for a mesh of a million triangles: a search tree over
// its triangles, made in the background when the mesh first appears.
#pragma once
#include <memory>

#include "libslic3r/Point.hpp"
#include "libslic3r/TriangleMesh.hpp"

namespace orca {

class MeshTree
{
public:
    // The tree of this mesh; null while it is not ready (nobody asked prepare() for it, or that is still at work)
    static std::shared_ptr<const MeshTree> of(const Slic3r::TriangleMesh *mesh);
    // Makes it, where there is none. Not on the headset's thread: a large mesh takes a while
    static void prepare(const std::shared_ptr<const Slic3r::TriangleMesh> &mesh);

    virtual ~MeshTree() = default;
    // In the mesh's own coordinates. The nearest hit that `keep` (may be null) accepts, as t of o + t * d; < 0: none
    virtual double ray(const Slic3r::Vec3d &o, const Slic3r::Vec3d &d, bool (*keep)(const Slic3r::Vec3d &, const void *), const void *with) const = 0;
    // The surface's point nearest to p
    virtual Slic3r::Vec3d nearest(const Slic3r::Vec3d &p) const = 0;
    virtual bool inside(const Slic3r::Vec3d &p) const = 0;
};

} // namespace orca
