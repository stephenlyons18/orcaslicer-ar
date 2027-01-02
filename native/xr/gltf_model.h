// The hand and controller models (glTF binary, from the WebXR input profiles: assets/models): a node tree of textured
// meshes whose nodes move with the controller's buttons, or a mesh skinned to the hand's joints.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "renderer.h"
#include "xmath.h"

namespace oxr {

class GltfModel {
public:
    /** Parses a .glb (no GL calls: those happen on the first draw). */
    bool load(const std::vector<uint8_t>& glb, std::string* error = nullptr);
    bool loaded() const { return !nodes.empty(); }

    /** The node of that name, -1 without one; and what a headset says about it: where it is below its parent, and whether it
     *  (with all below it) is seen. */
    int node(const std::string& name) const;
    void place(int node, const Pose& p, bool seen);

    /** A controller model at `pose` (its grip). Each "<name>_value" node is set between "<name>_min" and "<name>_max" by
     *  `value(name)` (0..1; the WebXR input profiles' visual responses: trigger, squeeze, thumbstick axes, buttons), if given. */
    void draw(Renderer& r, const Pose& pose, const M4& vp, V3 eye, const std::function<float(const std::string&)>& value);

    /** The whole model as one surface at rest, its corners' normals made smooth: pushed out (Renderer::grow) it is a line around the model, in one draw. */
    void drawShell(Renderer& r, const Pose& pose, const M4& vp, V3 eye);

    /** A skinned hand: each joint (by its WebXR name) placed at a pose (world; -Z along the bone, +Y the back of the hand);
     *  `jointPose(name, &pose)` returns false for one it has none for. */
    void drawSkinned(Renderer& r, const M4& vp, V3 eye, const std::function<bool(const std::string&, Pose*)>& jointPose, V3 color, float alpha);

private:
    struct Node { std::string name; int parent = -1; V3 t; Q r; V3 s{1, 1, 1}; int mesh = -1; bool seen = true; };
    struct Prim { std::vector<float> v; GpuMesh gpu; int material = -1; };       // x y z nx ny nz u v
    struct Material { V3 color{1, 1, 1}; std::vector<uint8_t> image; int w = 0, h = 0; GLuint tex = 0; };
    std::vector<Node> nodes;
    std::vector<std::vector<Prim>> meshes;
    std::vector<Material> materials;
    // skin: joints (node indices), their inverse bind matrices, and per vertex of mesh 0 / prim 0: 4 joints + weights
    std::vector<int> skinJoints; std::vector<M4> inverseBind;
    std::vector<uint16_t> vJoints; std::vector<float> vWeights; std::vector<float> skinned; unsigned skinVersion = 0;
    std::vector<float> fade;                                   // per vertex of the skinned mesh: its opacity (the cut-off forearm fades)
    M4 local(int i, const std::vector<Node>& ns) const;
    M4 world(int i, const std::vector<Node>& ns) const;
    void prepare(Renderer& r);
    GpuMesh shell; unsigned shellVersion = 0; std::string shellOf; std::vector<float> shellV; std::vector<uint16_t> shellI;
};

}  // namespace oxr
