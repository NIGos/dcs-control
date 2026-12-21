#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>

// CPU reference for a premultiplied linear layer. Keep coverage and the
// authoritative combiner aperture separate. Do not infer the aperture by
// expanding the nonzero symbol pixels.
namespace helmet_isolation {
struct RGBA { float r,g,b,a; };
inline RGBA mix(RGBA a, RGBA b, float t) {
  return {a.r+(b.r-a.r)*t,a.g+(b.g-a.g)*t,a.b+(b.b-a.b)*t,a.a+(b.a-a.a)*t};
}
struct Image {
  const RGBA* p;
  int width,height;
  RGBA sample(float u,float v) const {
    float x=std::clamp(u*width-.5f,0.f,float(width-1));
    float y=std::clamp(v*height-.5f,0.f,float(height-1));
    int x0=int(x), y0=int(y), x1=std::min(x0+1,width-1), y1=std::min(y0+1,height-1);
    auto row=[&](int j){ return mix(p[j*width+x0],p[j*width+x1],x-x0); };
    return mix(row(y0),row(y1),y-y0);
  }
};
struct Frustum { float left,right,up,down; }; // tangents, common eye basis only
inline RGBA merge(Image periphery, Frustum a, Image focus, Frustum b,
                  float u,float v,float weight,bool inside) {
  if (!inside) return {};
  const RGBA base=periphery.sample(u,v);
  if (!focus.p || weight<=0 || !(b.right>b.left && b.up>b.down)) return base;
  float x=(a.left+u*(a.right-a.left)-b.left)/(b.right-b.left);
  float y=(a.up+v*(a.down-a.up)-b.up)/(b.down-b.up);
  if (!(x>=0 && x<=1 && y>=0 && y<=1)) return base;
  return mix(base,focus.sample(x,y),std::min(weight,1.f));
}
// Optional small, zero-padded halo in the layer only. Opacity is the union
// with the blurred stroke behind it. The hard mask is applied at destination.
inline RGBA halo(Image src,int x,int y,const unsigned char* aperture,float strength) {
  const int index=y*src.width+x;
  const RGBA d=src.p[index];
  if (!aperture || strength<=0) return d;
  if (!aperture[index]) return {};
  constexpr float k[]={1,4,6,4,1};
  RGBA s{};
  for(int j=-2;j<=2;++j) for(int i=-2;i<=2;++i) {
    if (x+i<0 || x+i>=src.width || y+j<0 || y+j>=src.height) continue;
    const int n=index+i+j*src.width;
    if (!aperture[n]) continue;
    const float w=k[i+2]*k[j+2]*(1-d.a)*std::min(1.f,strength)/256;
    const auto c=src.p[n];
    s.r+=c.r*w; s.g+=c.g*w; s.b+=c.b*w; s.a+=c.a*w;
  }
  return {d.r+s.r,d.g+s.g,d.b+s.b,d.a+s.a};
}
} // namespace helmet_isolation
