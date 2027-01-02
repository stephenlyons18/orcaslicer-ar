// The headset's own models of the controllers in use (XR_EXT_interaction_render_model): right also for controllers nobody
// here has seen. Loading one can be slow, so it happens on its own thread; until then, and without the extension, the
// caller draws what it always did.
#pragma once
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <openxr/openxr.h>
#include "gltf_model.h"

namespace oxr {

class RenderModels {
public:
    ~RenderModels() { stop(); }
    bool start(XrInstance instance, XrSession session, const XrPath hands[2]);
    /** The set of devices changed (its event; the first one comes with the first xrSyncActions). */
    void changed();
    /** Once per frame, after xrSyncActions. */
    void locate(XrSpace base, XrTime t);
    /** Draws the models of this hand; false: there is none now. */
    void drawShell(Renderer& r, int hand, const M4& vp, V3 eye) { for (auto& m : models) if (m->shown && m->hand == hand) m->gltf.drawShell(r, m->pose, vp, eye); }
    bool has(int hand) const { for (const auto& m : models) if (m->shown && m->hand == hand) return true; return false; }
    bool draw(Renderer& r, int hand, const M4& vp, V3 eye);
    /** Before the session ends. */
    void stop();

private:
    struct Model {
        XrRenderModelIdEXT id = 0; XrRenderModelEXT handle = XR_NULL_HANDLE; XrSpace space = XR_NULL_HANDLE; GltfModel gltf;
        std::vector<int> nodes; std::vector<XrRenderModelNodeStateEXT> states;      // what the runtime moves, in its order
        int hand = -1; Pose pose; bool shown = false;
    };
    std::unique_ptr<Model> load(XrRenderModelIdEXT id);
    void release(Model& m);
    XrInstance instance = XR_NULL_HANDLE; XrSession session = XR_NULL_HANDLE; XrPath hands[2] = {};
    std::vector<std::unique_ptr<Model>> models;                                     // the frame's thread
    std::vector<XrRenderModelIdEXT> known;                                          // asked for once, also when it failed
    std::thread loader; std::mutex lock; std::vector<std::unique_ptr<Model>> ready; bool loading = false, again = false;
#define ORCA_XR_FN(n) PFN_xr##n##EXT n = nullptr;
#define ORCA_XR_RENDER_MODEL_FNS(X) X(EnumerateInteractionRenderModelIds) X(GetRenderModelPoseTopLevelUserPath) X(CreateRenderModel) X(DestroyRenderModel) \
    X(GetRenderModelProperties) X(CreateRenderModelSpace) X(CreateRenderModelAsset) X(DestroyRenderModelAsset) X(GetRenderModelAssetData) X(GetRenderModelAssetProperties) X(GetRenderModelState)
    ORCA_XR_RENDER_MODEL_FNS(ORCA_XR_FN)
#undef ORCA_XR_FN
};

}  // namespace oxr
