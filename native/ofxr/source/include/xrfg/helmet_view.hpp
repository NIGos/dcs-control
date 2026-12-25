#pragma once
#include <openxr/openxr.h>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdint>

// 0243. The application's projection pose is relative to the projection space,
// NOT VIEW. Transform it at source time, never at the presenter's replacement time.
namespace xrfg::helmet_view {
// The third position leaves the standard helmet intact under a test cross.
constexpr unsigned advance(unsigned& step) noexcept {
    step=(step+1)%3;
    return step==1 ? 3u : 1u;
}
inline bool valid(XrPosef p) noexcept {
    const auto q = p.orientation;
    return std::abs(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w - 1.f) < 1.e-5f &&
        std::isfinite(p.position.x) && std::isfinite(p.position.y) && std::isfinite(p.position.z);
}
inline XrQuaternionf mul(XrQuaternionf a, XrQuaternionf b) noexcept {
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y, a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w, a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
inline XrVector3f point(XrPosef a, XrVector3f b) noexcept {
    const auto q = a.orientation;
    const auto v = mul(mul(q, {b.x,b.y,b.z,0}), {-q.x,-q.y,-q.z,q.w});
    return {v.x+a.position.x,v.y+a.position.y,v.z+a.position.z};
}
// Pixel edges in the source rectangle, normalized. A plane one metre along
// the eye's -Z axis has exactly the same pinhole rays as this off-axis frustum.
inline bool place(const XrPosef& base, const XrCompositionLayerProjectionView& v,
                  float u0, float v0, float u1, float v1, XrCompositionLayerQuad& out) noexcept {
    if (!valid(base) || !valid(v.pose) || !(0 <= u0 && u0 < u1 && u1 <= 1 &&
        0 <= v0 && v0 < v1 && v1 <= 1)) return false;
    const auto f = v.fov;
    if (!(f.angleLeft > -1.5707f && f.angleLeft < f.angleRight && f.angleRight < 1.5707f &&
          f.angleDown > -1.5707f && f.angleDown < f.angleUp && f.angleUp < 1.5707f)) return false;
    const float l = std::tan(f.angleLeft), t = std::tan(f.angleUp);
    const float w = std::tan(f.angleRight)-l, h = t-std::tan(f.angleDown);
    out.pose = {mul(base.orientation,v.pose.orientation), point(base,v.pose.position)};
    out.size = {w*(u1-u0), h*(v1-v0)};
    out.pose.position = point(out.pose,{l+w*(u0+u1)*.5f,t-h*(v0+v1)*.5f,-1});
    return valid(out.pose) && out.size.width > 0 && out.size.height > 0;
}
inline const XrCompositionLayerProjection* first(const XrFrameEndInfo* info) noexcept {
    if (!info || info->type != XR_TYPE_FRAME_END_INFO || !info->layers || !info->layerCount ||
        !info->layers[0] || info->layers[0]->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) return nullptr;
    auto p = reinterpret_cast<const XrCompositionLayerProjection*>(info->layers[0]);
    return p->space && p->viewCount == 2 && p->views &&
        p->views[1].type == XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW ? p : nullptr;
}
// A submitted image is immutable until the presenter retires its source.
// Validate the entire stereo set before publishing any pointers. The caller
// owns the released swapchains, their formats and the VIEW space.
struct EyeImage {
    XrSwapchainSubImage image{};
    XrTime source{};
    float left{}, top{}, right{1}, bottom{1};
};
struct Quads {
    std::array<XrCompositionLayerQuad,2> eyes{};
    unsigned count{};
    bool prepare(XrSpace view, XrTime source, unsigned mask, unsigned room,
                 const XrCompositionLayerProjection& projection, const XrPosef& base,
                 const std::array<EyeImage,2>& images) noexcept {
        count = 0;
        if (!view || source<=0 || !mask || mask>3 || room<(mask==3?2u:1u) ||
            projection.viewCount!=2 || !projection.views) return false;
        unsigned n=0;
        for (unsigned eye=0;eye<2;++eye) {
            if (!(mask & (1u<<eye))) continue;
            const auto& src=images[eye];
            const auto rect=src.image.imageRect;
            if (src.source!=source || !src.image.swapchain || rect.extent.width<=0 || rect.extent.height<=0 ||
                rect.offset.x<0 || rect.offset.y<0 ||
                projection.views[eye].type!=XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW) return false;
            auto& out=eyes[n++];
            out={XR_TYPE_COMPOSITION_LAYER_QUAD};
            out.space=view;
            out.layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            out.eyeVisibility=eye ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_LEFT;
            out.subImage=src.image;
            if (!place(base,projection.views[eye],src.left,src.top,src.right,src.bottom,out)) return false;
        }
        count=n;
        return true;
    }
};
// 0244. Save the complete accepted VIEW quad, never the old world-to-VIEW
// transform. An XR swapchain handle alone does NOT identify an image. The
// owner must invalidate this on release/recreation, switch, or clip change.
// The probe releases its cross exactly once. A changing symbol stream needs
// an independently retained release, or must leave its draws in the scene.
struct LastGood {
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrSpace projection_space{};
    std::uint64_t release{};
    XrFovf fov{};
    XrPosef relative{};

    static bool stereo(const XrCompositionLayerProjection& p, XrPosef& out) noexcept {
        const auto& l=p.views[0].pose;
        const auto& r=p.views[1].pose;
        if (p.views[0].type!=XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW ||
            !valid(l) || !valid(r)) return false;
        const auto q=l.orientation;
        const XrQuaternionf inverse{-q.x,-q.y,-q.z,q.w};
        out={mul(inverse,r.orientation),point({inverse,{}},
             {r.position.x-l.position.x,r.position.y-l.position.y,r.position.z-l.position.z})};
        return valid(out);
    }
    void accept(const XrFrameEndInfo* info, const XrCompositionLayerQuad& accepted,
                std::uint64_t image_release) noexcept {
        projection_space=XR_NULL_HANDLE;
        const auto* p=first(info);
        if (!p || !image_release || !stereo(*p,relative)) return;
        release=image_release;
        quad=accepted;
        projection_space=p->space;
        fov=p->views[accepted.eyeVisibility==XR_EYE_VISIBILITY_LEFT ? 0 : 1].fov;
    }
    bool reuse(const XrFrameEndInfo* info, XrCompositionLayerQuad& out,
               std::uint64_t image_release) const noexcept {
        const auto* p=first(info);
        const unsigned eye=out.eyeVisibility==XR_EYE_VISIBILITY_LEFT ? 0 : 1;
        XrPosef rig{};
        if (!p || info->displayTime<=0 || p->space!=projection_space || release!=image_release ||
            quad.space!=out.space || quad.eyeVisibility!=out.eyeVisibility ||
            quad.subImage.swapchain!=out.subImage.swapchain || quad.subImage.imageArrayIndex!=out.subImage.imageArrayIndex ||
            std::memcmp(&quad.subImage.imageRect,&out.subImage.imageRect,sizeof(out.subImage.imageRect)) ||
            std::memcmp(&p->views[eye].fov,&fov,sizeof(fov)) || !stereo(*p,rig)) return false;
        // Compare optics in left-eye coordinates. Rigid head motion cancels.
        // Ignore numerical jitter (<10 micrometres, <20 microradians).
        const auto delta=mul({-relative.orientation.x,-relative.orientation.y,
                              -relative.orientation.z,relative.orientation.w},rig.orientation);
        const float dx=rig.position.x-relative.position.x;
        const float dy=rig.position.y-relative.position.y;
        const float dz=rig.position.z-relative.position.z;
        if (dx*dx+dy*dy+dz*dz>=1.e-10f ||
            delta.x*delta.x+delta.y*delta.y+delta.z*delta.z>=1.e-10f) return false;
        out=quad;
        return true;
    }
};

// Diagnostic only. Match the submitted projection rather than assuming a FIFO
// offset. No app image handles or extension chains retained.
struct Samples {
    struct Sample {
        XrSpace space{};
        XrPosef source{};
        XrFovf fov{};
        XrPosef base{};
        XrTime time{};
        bool ok{};
    };
    std::array<Sample,16> entries{};
    unsigned next{};
    void remember(const XrCompositionLayerProjection& p, const XrSpaceLocation& base, XrTime time) noexcept {
        const auto& eye = p.views[1];
        constexpr auto both = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        const bool ok = (base.locationFlags & both) == both;
        entries[next++ % entries.size()] = {p.space,eye.pose,eye.fov,base.pose,time,ok};
    }
    bool resolve(const XrFrameEndInfo* info, XrCompositionLayerQuad& out) const noexcept {
        auto p = first(info);
        if (!p || info->displayTime<=0) return false;
        const auto& eye = p->views[1];
        for (unsigned i=0; i<entries.size(); ++i) {
            const auto& s = entries[(next-1-i)%entries.size()];
            if (s.space != p->space || std::memcmp(&s.source,&eye.pose,sizeof(s.source)) ||
                std::memcmp(&s.fov,&eye.fov,sizeof(s.fov))) continue;
            if (!s.ok) return false;
            // Off-centre cross at (9/16,7/16), spanning 1/32 in each axis.
            std::array<EyeImage,2> images{};
            images[1]={out.subImage,s.time,35.f/64,27.f/64,37.f/64,29.f/64};
            Quads layers;
            if (!layers.prepare(out.space,s.time,2,1,*p,s.base,images)) return false;
            out=layers.eyes[0];
            return true;
        }
        return false;
    }
};
} // namespace xrfg::helmet_view
