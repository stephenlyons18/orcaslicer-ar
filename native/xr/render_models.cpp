#include "render_models.h"
#include <algorithm>
#include <cstdio>
#ifdef __ANDROID__
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "orca-ar", __VA_ARGS__)
#else
#define LOG(...) (std::printf(__VA_ARGS__), std::printf("\n"))
#endif

namespace oxr {

bool RenderModels::start(XrInstance i, XrSession s, const XrPath h[2]) {
    instance = i; session = s; hands[0] = h[0]; hands[1] = h[1]; bool all = true;
#define ORCA_XR_GET(n) all = XR_SUCCEEDED(xrGetInstanceProcAddr(i, "xr" #n "EXT", (PFN_xrVoidFunction*)&n)) && n && all;
    ORCA_XR_RENDER_MODEL_FNS(ORCA_XR_GET)
#undef ORCA_XR_GET
    if (!all) session = XR_NULL_HANDLE;
    return all;
}

void RenderModels::changed() {
    if (!session) return;
    { std::lock_guard<std::mutex> l(lock); if (loading) { again = true; return; } loading = true; }
    if (loader.joinable()) loader.join();                                          // it is done: `loading` was false
    uint32_t n = 0; XrInteractionRenderModelIdsEnumerateInfoEXT ei{XR_TYPE_INTERACTION_RENDER_MODEL_IDS_ENUMERATE_INFO_EXT};
    std::vector<XrRenderModelIdEXT> ids, fresh;
    if (XR_SUCCEEDED(EnumerateInteractionRenderModelIds(session, &ei, 0, &n, nullptr))) { ids.resize(n); if (n && XR_FAILED(EnumerateInteractionRenderModelIds(session, &ei, n, &n, ids.data()))) ids.clear(); }
    for (auto id : ids) if (std::find(known.begin(), known.end(), id) == known.end()) { known.push_back(id); fresh.push_back(id); }
    loader = std::thread([this, fresh] {
        for (auto id : fresh) if (auto m = load(id)) { std::lock_guard<std::mutex> l(lock); ready.push_back(std::move(m)); }
        std::lock_guard<std::mutex> l(lock); loading = false;
    });
}

std::unique_ptr<RenderModels::Model> RenderModels::load(XrRenderModelIdEXT id) {
    auto m = std::make_unique<Model>(); m->id = id; const char* step = "";
    auto ok = [&](XrResult r, const char* what) { if (XR_FAILED(r)) step = what; return XR_SUCCEEDED(r); };
    XrRenderModelCreateInfoEXT ci{XR_TYPE_RENDER_MODEL_CREATE_INFO_EXT}; ci.renderModelId = id;       // no glTF extensions: plain PNG or JPEG pictures
    XrRenderModelPropertiesGetInfoEXT pi{XR_TYPE_RENDER_MODEL_PROPERTIES_GET_INFO_EXT}; XrRenderModelPropertiesEXT props{XR_TYPE_RENDER_MODEL_PROPERTIES_EXT};
    XrRenderModelAssetCreateInfoEXT ai{XR_TYPE_RENDER_MODEL_ASSET_CREATE_INFO_EXT}; XrRenderModelAssetEXT asset = XR_NULL_HANDLE;
    XrRenderModelAssetDataGetInfoEXT di{XR_TYPE_RENDER_MODEL_ASSET_DATA_GET_INFO_EXT}; XrRenderModelAssetDataEXT data{XR_TYPE_RENDER_MODEL_ASSET_DATA_EXT}; std::vector<uint8_t> glb;
    XrRenderModelAssetPropertiesGetInfoEXT ni{XR_TYPE_RENDER_MODEL_ASSET_PROPERTIES_GET_INFO_EXT}; XrRenderModelAssetPropertiesEXT names{XR_TYPE_RENDER_MODEL_ASSET_PROPERTIES_EXT};
    XrRenderModelSpaceCreateInfoEXT si{XR_TYPE_RENDER_MODEL_SPACE_CREATE_INFO_EXT};
    bool good = ok(CreateRenderModel(session, &ci, &m->handle), "model") && ok(GetRenderModelProperties(m->handle, &pi, &props), "properties");
    if (good) { ai.cacheId = props.cacheId; good = ok(CreateRenderModelAsset(session, &ai, &asset), "asset") && ok(GetRenderModelAssetData(asset, &di, &data), "size"); }
    if (good) { glb.resize(data.bufferCountOutput); data.bufferCapacityInput = (uint32_t)glb.size(); data.buffer = glb.data(); good = ok(GetRenderModelAssetData(asset, &di, &data), "data"); }
    std::vector<XrRenderModelAssetNodePropertiesEXT> nodes(good ? props.animatableNodeCount : 0);
    if (good && !nodes.empty()) { names.nodePropertyCount = (uint32_t)nodes.size(); names.nodeProperties = nodes.data(); good = ok(GetRenderModelAssetProperties(asset, &ni, &names), "nodes"); }
    if (asset) DestroyRenderModelAsset(asset);
    if (good) { si.renderModel = m->handle; good = ok(CreateRenderModelSpace(session, &si, &m->space), "space"); }
    std::string why; if (good && !m->gltf.load(glb, &why)) { good = false; step = why.c_str(); }
    if (!good) { LOG("controller model: not loaded (%s)", step); release(*m); return nullptr; }
    for (auto& n : nodes) m->nodes.push_back(m->gltf.node(n.uniqueName));
    m->states.resize(nodes.size()); LOG("controller model: loaded, %zu moving parts", nodes.size());
    return m;
}

void RenderModels::locate(XrSpace base, XrTime t) {
    if (!session) return;
    bool more = false;
    { std::lock_guard<std::mutex> l(lock); for (auto& m : ready) models.push_back(std::move(m)); ready.clear(); if (again && !loading) { again = false; more = true; } }
    if (more) changed();
    for (auto& m : models) {
        XrSpaceLocation at{XR_TYPE_SPACE_LOCATION}; const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
        m->shown = XR_SUCCEEDED(xrLocateSpace(m->space, base, t, &at)) && (at.locationFlags & need) == need;
        if (!m->shown) continue;                                                   // also a device that is gone
        m->pose = Pose{V3{at.pose.position.x, at.pose.position.y, at.pose.position.z}, Q{at.pose.orientation.x, at.pose.orientation.y, at.pose.orientation.z, at.pose.orientation.w}, 1};
        XrInteractionRenderModelTopLevelUserPathGetInfoEXT hi{XR_TYPE_INTERACTION_RENDER_MODEL_TOP_LEVEL_USER_PATH_GET_INFO_EXT}; hi.topLevelUserPathCount = 2; hi.topLevelUserPaths = hands; XrPath top = XR_NULL_PATH;
        m->hand = XR_FAILED(GetRenderModelPoseTopLevelUserPath(m->handle, &hi, &top)) || top == XR_NULL_PATH ? -1 : top == hands[0] ? 0 : top == hands[1] ? 1 : -1;
        XrRenderModelStateGetInfoEXT gi{XR_TYPE_RENDER_MODEL_STATE_GET_INFO_EXT}; gi.displayTime = t;
        XrRenderModelStateEXT st{XR_TYPE_RENDER_MODEL_STATE_EXT}; st.nodeStateCount = (uint32_t)m->states.size(); st.nodeStates = m->states.data();
        if (m->states.empty() || XR_FAILED(GetRenderModelState(m->handle, &gi, &st))) continue;
        for (size_t i = 0; i < m->states.size(); ++i) {
            const XrPosef& p = m->states[i].nodePose;
            m->gltf.place(m->nodes[i], Pose{V3{p.position.x, p.position.y, p.position.z}, Q{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, 1}, m->states[i].isVisible);
        }
    }
}

bool RenderModels::draw(Renderer& r, int hand, const M4& vp, V3 eye) {
    bool any = false;
    for (auto& m : models) if (m->shown && m->hand == hand) { m->gltf.draw(r, m->pose, vp, eye, nullptr); any = true; }
    return any;
}

void RenderModels::release(Model& m) {
    if (m.space) xrDestroySpace(m.space); if (m.handle) DestroyRenderModel(m.handle);
    m.space = XR_NULL_HANDLE; m.handle = XR_NULL_HANDLE;
}

void RenderModels::stop() {
    if (loader.joinable()) loader.join();
    for (auto* l : {&models, &ready}) { for (auto& m : *l) release(*m); l->clear(); }
    known.clear(); session = XR_NULL_HANDLE; loading = again = false;
}

}  // namespace oxr
