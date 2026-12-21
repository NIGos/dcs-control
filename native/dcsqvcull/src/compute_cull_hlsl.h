// The compute cull's shaders (compute_cull.h). From tools/compute_cull_bench/cull_shaders.h (arm c8), with three changes:
// the boxes are made on the GPU from DCS's own buffers (csBuild), a box code decodes to a value that is proven to hold the
// triangle whichever way a driver rounds (dec, csBuild), and the size of the grid comes from the viewport.
#pragma once

namespace ccull {
// Group of 256 triangles in the pool: 8 bytes a triangle (3 x 21 bits), and 240 bytes of boxes: 24 the group's two corners
// (floats), then 36 boxes of 6 bytes in 1/255 of it: 4 of 64 triangles, 32 of 8.
const char* const kCullHlsl = R"H(
#define LEAF 8
#define GBYTES 240
static const float EPS=1.0/1048576;   // 16 times the largest relative rounding error of one float operation
// A code's coordinate. 0 and 255 are the group's own corners, exactly.
float3 dec(uint3 q, float3 lo, float3 hi) {
  precise float3 st=(hi-lo)/255; precise float3 v=lo+st*float3(q);
  return q==0?lo:(q==255?hi:v);
}
#ifdef BUILD
struct SurfV { float3 P; uint next; float3 N; float maxEdge; float depth; };
StructuredBuffer<SurfV> va : register(t0);   // DCS's t0: this patch
StructuredBuffer<SurfV> vb : register(t1);   // DCS's t1: the next surface
ByteAddressBuffer ib : register(t2);
RWByteAddressBuffer outIdx : register(u0);
RWByteAddressBuffer outBox : register(u1);
RWByteAddressBuffer status : register(u2);   // 16 bytes a build: bad triangles, groups done, its number, 0
cbuffer B : register(b0) { float3 N; uint tris; uint grp0; uint at; uint number; uint pad; };
groupshared float3 L[256], H[256];
groupshared uint q0[36], q1[36];   // low corner's codes, high corner's, 8 bits each
groupshared float3 gl, gh;
groupshared uint bad;
bool fin3(float3 v) { return all((asuint(v)&0x7f800000)!=0x7f800000); }
uint pack(uint3 q) { return q.x|q.y<<8|q.z<<16; }
// The codes whose decoded box holds [l, h] with the pad to spare; a corner of the group where none does.
uint low(float3 l, float3 pad) {
  precise float3 st=(gh-gl)/255; uint3 q;
  [unroll] for (uint k=0;k<3;++k) {
    float f=st[k]>0?floor((l[k]-pad[k]-gl[k])/st[k]):0; uint c=f>0?(uint)min(f,254.0):0;
    [loop] for (uint i=0;i<4 && c>0;++i) { uint3 t=c; if (dec(t,gl,gh)[k]<=l[k]-pad[k]) break; --c; }
    uint3 t2=c; if (!(dec(t2,gl,gh)[k]<=l[k]-pad[k])) c=0;
    q[k]=c;
  }
  return pack(q);
}
uint high(float3 h, float3 pad) {
  precise float3 st=(gh-gl)/255; uint3 q;
  [unroll] for (uint k=0;k<3;++k) {
    float f=st[k]>0?ceil((h[k]+pad[k]-gl[k])/st[k]):255; uint c=f<255?(uint)max(f,1.0):255;
    [loop] for (uint i=0;i<4 && c<255;++i) { uint3 t=c; if (dec(t,gl,gh)[k]>=h[k]+pad[k]) break; ++c; }
    uint3 t2=c; if (!(dec(t2,gl,gh)[k]>=h[k]+pad[k])) c=255;
    q[k]=c;
  }
  return pack(q);
}
[numthreads(256,1,1)] void csBuild(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  uint g=gid.x, n=min(256u,tris-g*256), k;
  if (gi==0) bad=0;
  GroupMemoryBarrierWithGroupSync();
  float3 l=1e30, h=-1e30;
  if (gi<n) {
    uint t=g*256+gi, nv, ns, s; va.GetDimensions(nv,s); vb.GetDimensions(ns,s);
    uint3 id=ib.Load3(t*12); bool ok=all(id<min(nv,1u<<21));
    [loop] for (k=0;k<3 && ok;++k) {
      SurfV v=va[id[k]]; if (v.next>=ns) { ok=false; break; }
      precise float3 m=vb[v.next].P+N;            // the shader's own sum
      ok=fin3(v.P)&&fin3(m)&&all(abs(v.P)<1e15)&&all(abs(m)<1e15);
      l=min(l,min(v.P,m)); h=max(h,max(v.P,m));
    }
    if (!ok) { uint o; InterlockedAdd(bad,1,o); l=h=0; }
    outIdx.Store2((grp0+g)*2048+gi*8,uint2(id.x|id.y<<21,id.y>>11|id.z<<10));
  }
  L[gi]=l; H[gi]=h;
  GroupMemoryBarrierWithGroupSync();
  [loop] for (uint o=1;o<256;o<<=1) {              // boxes of 2, 4, 8 ... 256 triangles, each at its first triangle
    if ((gi&(o*2-1))==0) { L[gi]=min(L[gi],L[gi+o]); H[gi]=max(H[gi],H[gi+o]); }
    GroupMemoryBarrierWithGroupSync();
    if (o==4 && (gi&7)==0) { l=L[gi]; h=H[gi]; }     // the leaf's own, before it grows
    if (o==32 && (gi&63)==1) { l=L[gi-1]; h=H[gi-1]; }  // the 64s, kept by their second thread
    GroupMemoryBarrierWithGroupSync();
  }
  if (gi==0) { float3 p=EPS*(abs(L[0])+abs(H[0])); gl=L[0]-p; gh=H[0]+p; }
  GroupMemoryBarrierWithGroupSync();
  float3 pad=EPS*.25*(abs(gl)+abs(gh));
  if ((gi&7)==0 && gi<n) { q0[4+gi/8]=low(l,pad); q1[4+gi/8]=high(h,pad); }
  if ((gi&7)==0 && gi>=n) { q0[4+gi/8]=0; q1[4+gi/8]=0xffffff; }
  if ((gi&63)==1) { bool has=gi-1<n; q0[gi/64]=has?low(l,pad):0; q1[gi/64]=has?high(h,pad):0xffffff; }
  GroupMemoryBarrierWithGroupSync();
  uint to=(grp0+g)*GBYTES;
  if (gi<18) {                                       // two boxes are three words
    uint a=gi*2, b=a+1;
    outBox.Store3(to+24+gi*12,uint3(q0[a]|q1[a]<<24,q1[a]>>8|q0[b]<<16,q0[b]>>16|q1[b]<<8));
  }
  if (gi==0) {
    outBox.Store3(to,asuint(gl)); outBox.Store3(to+12,asuint(gh));
    uint x; if (bad || !fin3(gl) || !fin3(gh) || !fin3(gh-gl)) status.InterlockedAdd(at*16,1,x);
    status.InterlockedAdd(at*16+4,1,x); status.Store(at*16+8,number);
  }
}
#else
struct DrawRec { float3 T; uint tris; float3 N; uint grp0; uint first; uint3 pad; };
cbuffer Frame : register(b0) { uint G, nDraws; float2 size; };
cbuffer Cam : register(b1) { float4 cam[24]; };         // DCS's b11, bound as it is
#ifndef PLANT
#define PLANT(e)                                         // the tests plant a fault here
#endif
#define X cam[20]
#define Y cam[21]
#define Wr cam[23]
StructuredBuffer<DrawRec> draws : register(t0);
StructuredBuffer<uint2> chunks : register(t1);          // (draw, first group) for 64 groups
ByteAddressBuffer poolIdx : register(t2);
ByteAddressBuffer boxes : register(t3);
RWStructuredBuffer<uint> mask : register(u0);
RWStructuredBuffer<uint2> counts : register(u1);        // survivors, draw
globallycoherent RWStructuredBuffer<uint> goff : register(u2);
RWByteAddressBuffer args : register(u3);                // bytes 0-11: the scatter's dispatch; from 16: draw arguments
RWByteAddressBuffer outIB : register(u4);
RWStructuredBuffer<uint2> live : register(u5);          // (group, draw) with survivors

float o3(float3 a, float3 b) { precise float x=a.x*b.x; precise float y=x+a.y*b.y; precise float z=y+a.z*b.z; return z; }
bool side(float4 a, float3 c, float3 e, float org, float sc, float pos, float sgn) {
  precise float4 n = sc*a-(pos-org)*Wr; precise float m=o3(n.xyz,c)+n.w;
  float4 s=abs(sc*a)+abs((pos-org)*Wr);   // the sizes before they cancel: the rounding of DCS's own dot products
  precise float r=o3(abs(n.xyz),e)+EPS*(o3(s.xyz,abs(c)+e)+s.w);
  return isfinite(m) && isfinite(r) && sgn*m>r;
}
// the whole box lies between two neighbouring lines of sample centres, or past the first or last one
bool gap(float4 a, float3 c, float3 e, float wc, float org, float sc, float size) {
  const float pad=1.0/64; precise float m=org+sc*(o3(a.xyz,c)+a.w)/wc;
  if (!isfinite(m)) return false;
  if (m<.5) return side(a,c,e,org,sc,.5-pad,-1);
  if (m>size-.5) return side(a,c,e,org,sc,size-.5+pad,1);
  float l=floor(m-.5)+.5; return side(a,c,e,org,sc,l+pad,1) && side(a,c,e,org,sc,l+1-pad,-1);
}
// lo, hi: box in the patch's space. The vertex shader rounds at the size of its terms: each axis grows by EPS of their sum.
bool reject(float3 lo, float3 hi, float3 T, float3 N) {
  float3 l=(lo+hi)*.5, e=(hi-lo)*.5, c=l+T;
  if (any(e<0) || !all(isfinite(e))) return false;
  e+=EPS*(2*(abs(l)+e)+2*abs(N)+abs(T));
  PLANT(e)
  float wc=o3(Wr.xyz,c)+Wr.w, wr=o3(abs(Wr.xyz),e)+EPS*(o3(abs(Wr.xyz),abs(c)+e)+abs(Wr.w));
  if (!isfinite(wc)) return false;
  if (wc+wr<0) return true;       // behind the camera
  if (wc-wr<=.1) return false;
  return gap(X,c,e,wc,size.x*.5,size.x*.5,size.x) || gap(Y,c,e,wc,size.y*.5,-size.y*.5,size.y);
}
void child(uint at, float3 lo, float3 hi, out float3 a, out float3 b) {   // 6 bytes: 3 low corners, 3 high corners
  uint s=at&2; uint2 d=boxes.Load2(at&~3u); uint x=s?((d.x>>16)|(d.y<<16)):d.x, y=s?(d.y>>16):(d.y&0xffff);
  a=dec(uint3(x&255,(x>>8)&255,(x>>16)&255),lo,hi); b=dec(uint3(x>>24,y&255,y>>8),lo,hi);
}
[numthreads(64,1,1)] void csCluster(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  uint2 ch=chunks[gid.x]; DrawRec d=draws[ch.x]; uint lg=ch.y+gi; if (lg*256>=d.tris) return;
  uint n=min(256u,d.tris-lg*256), g=d.first+lg, at=(d.grp0+lg)*GBYTES, m=0, cnt=0;
  float3 lo=asfloat(boxes.Load3(at)), hi=asfloat(boxes.Load3(at+12));
  [branch] if (!reject(lo,hi,d.T,d.N)) {
    [loop] for (uint j=0;j<4 && j*64<n;++j) {
      float3 a,b; child(at+24+j*6,lo,hi,a,b);
      [branch] if (!reject(a,b,d.T,d.N)) {
        [loop] for (uint i=0;i<8;++i) {
          uint k=j*8+i; if (k*LEAF>=n) break;
          child(at+48+k*6,lo,hi,a,b);
          if (!reject(a,b,d.T,d.N)) { m|=1u<<k; cnt+=min((uint)LEAF,n-k*LEAF); }
        }
      }
    }
  }
  mask[g]=m;
  counts[g]=uint2(cnt,ch.x);
  if (cnt) { uint s; args.InterlockedAdd(0,1,s); live[s]=uint2(g,ch.x); }
}
// Only a draw's last leaf can be short, so every leaf before k holds LEAF triangles.
[numthreads(256,1,1)] void csScatter(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  uint2 q=live[gid.x]; uint g=q.x, k=gi/LEAF, w=mask[g], bit=1u<<k; if (!(w&bit)) return;
  DrawRec d=draws[q.y]; uint t=(g-d.first)*256+gi; if (t>=d.tris) return;
  uint2 x=poolIdx.Load2(d.grp0*2048+t*8); uint3 id=uint3(x.x&0x1fffff,(x.x>>21)|((x.y&0x3ff)<<11),x.y>>10);
  outIB.Store3((goff[g]+countbits(w&(bit-1))*LEAF+gi%LEAF)*12,id);
}
groupshared uint sh[1024];
[numthreads(1024,1,1)] void csScan(uint gi:SV_GroupIndex) {
  uint chunk=(G+1023)/1024, b=min(gi*chunk,G), e=min(b+chunk,G), s=0, i;
  for (i=b;i<e;++i) s+=counts[i].x;
  sh[gi]=s; GroupMemoryBarrierWithGroupSync();
  for (uint o=1;o<1024;o<<=1) { uint v=gi>=o?sh[gi-o]:0; GroupMemoryBarrierWithGroupSync(); sh[gi]+=v; GroupMemoryBarrierWithGroupSync(); }
  uint run=sh[gi]-s; for (i=b;i<e;++i) { goff[i]=run; run+=counts[i].x; }
  uint total=sh[1023]; DeviceMemoryBarrierWithGroupSync();
  for (uint d=gi;d<nDraws;d+=1024) {
    DrawRec r=draws[d]; uint st=goff[r.first], eg=r.first+(r.tris+255)/256, en=eg<G?goff[eg]:total;
    args.Store4(16+d*20,uint4(3*(en-st),1,3*st,0)); args.Store(32+d*20,0);
  }
}
#endif
)H";
}  // namespace ccull
