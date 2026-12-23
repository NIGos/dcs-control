// The shaders of tree_cull.h: from tools/compute_cull_bench (tree_shaders.h, cull_shaders.h), for one batch. What the bench puts in
// constants of its own is read here from the buffers DCS has bound: b0 row 31 z the bucket, b10 row 9 the camera, b11 rows 20-23
// view-projection. ST4 = 1: for the shaders of speedtree4.1.fx: b0 row 32 z the bucket, b10 row 8 the camera, another flat card.
#pragma once

namespace tcull {

constexpr char kCutHlsl[] = R"H(
cbuffer C0 : register(b0) { uint4 c0[33]; };
cbuffer C10 : register(b1) { float4 c10[10]; };
cbuffer C11 : register(b2) { float4 c11[45]; };
cbuffer CBox : register(b3) { float4 card, flatc, pivot, shape; };  // shape.x: the indices of a packed instance
cbuffer CSlot : register(b4) { uint recAt; };
struct Inst { uint4 a,b,c,d; };
StructuredBuffer<Inst> inst : register(t8);
Buffer<uint> ids : register(t9);
Buffer<uint> offs : register(t10);
Buffer<uint> cnts : register(t11);
Texture2D<float> depthT : register(t12);
ByteAddressBuffer grp : register(t13);       // oDisp, read
Buffer<uint> packed : register(t14);         // the packed draws' arguments
RWBuffer<uint> oId : register(u0);
RWBuffer<uint> oOff : register(u1);
RWBuffer<uint> oCnt : register(u2);
RWByteAddressBuffer oArgs : register(u3);    // our draw
RWStructuredBuffer<uint> tMask : register(u4);
RWStructuredBuffer<uint> tPre : register(u5);
RWByteAddressBuffer oDisp : register(u6);    // dispatch arguments; from 16: the second draw
RWByteAddressBuffer stats : register(u7);    // batches, refused, trees, kept
#define X c11[20]
#define Y c11[21]
#define Z c11[22]
#define W c11[23]
#if ST4
#define BUCKET c0[32].z
#define EYE c10[8].xyz
#define OTHER_CAMERA (asuint(c11[44].x)!=0)
#else
#define BUCKET c0[31].z
#define EYE c10[9].xyz
#define OTHER_CAMERA (asuint(c11[44].x)==1)
#endif
static float VWF, VHF;
static const float EPS=1.0/1048576;          // 16 times the largest relative rounding error of one float operation
// What is bound must be what the cull was made for, else our draw is empty and the second one is the packed draw as it is: the
// arguments are for exactly the trees of the list, the lists lie inside their buffers and ours, the camera is the usual one.
// A batch that has become empty (the packing gives it no indices) has nothing to draw and is no refusal.
[numthreads(1,1,1)] void csArgs() {
  uint b=BUCKET, N, B, O, M, C; ids.GetDimensions(N); cnts.GetDimensions(B); offs.GetDimensions(O); oCnt.GetDimensions(M); oId.GetDimensions(C);
  uint4 r=uint4(packed[recAt],packed[recAt+1],packed[recAt+2],packed[recAt+3]); uint r4=packed[recAt+4], n=cnts[b], o=offs[b];
  bool ok=b<B && b<O && b<M && r.x==(uint)shape.x && r.y==(n+15)/16 && !r.z && !r.w && !r4 && n<=C && o<=N && n<=N-o && !OTHER_CAMERA;
  oDisp.Store4(0,uint4(ok?(n+255)/256:0,1,1,0)); oDisp.Store4(16,ok?0:r); oDisp.Store(32,ok?0:r4);
  uint was; stats.InterlockedAdd(0,1,was); if (!ok && (r.x|n)) stats.InterlockedAdd(4,1,was); else if (ok) stats.InterlockedAdd(8,n,was);
}
float o3(float3 a, float3 b) { precise float x=a.x*b.x; precise float y=x+a.y*b.y; precise float z=y+a.z*b.z; return z; }
bool side(float4 a, float3 c, float3 e, float org, float sc, float pos, float sgn) {
  precise float4 n = sc*a-(pos-org)*W; precise float m=o3(n.xyz,c)+n.w;
  float4 s=abs(sc*a)+abs((pos-org)*W);       // the sizes before they cancel: the rounding of DCS's own dot products
  precise float r=o3(abs(n.xyz),e)+EPS*(o3(s.xyz,abs(c)+e)+s.w);
  return isfinite(m) && isfinite(r) && sgn*m>r;
}
// The whole box lies between two neighbouring lines of sample centres, or past the first or last one.
bool gap(float4 a, float3 c, float3 e, float wc, float org, float sc, float size) {
  const float pad=1.0/64; precise float m=org+sc*(o3(a.xyz,c)+a.w)/wc;
  if (!isfinite(m)) return false;
  if (m<.5) return side(a,c,e,org,sc,.5-pad,-1);
  if (m>size-.5) return side(a,c,e,org,sc,size-.5+pad,1);
  float l=floor(m-.5)+.5; return side(a,c,e,org,sc,l+pad,1) && side(a,c,e,org,sc,l+1-pad,-1);
}
// lo, hi: the box about T. The vertex shader rounds at the size of its terms: each axis grows by EPS of their sum.
bool reject(float3 lo, float3 hi, float3 T) {
  float3 l=(lo+hi)*.5, e=(hi-lo)*.5, c=l+T;
  if (any(e<0) || !all(isfinite(e))) return false;
  e+=EPS*(2*(abs(l)+e)+abs(T));
  float wc=o3(W.xyz,c)+W.w, wr=o3(abs(W.xyz),e)+EPS*(o3(abs(W.xyz),abs(c)+e)+abs(W.w));
  if (!isfinite(wc)) return false;
  if (wc+wr<0) return true;                  // behind the camera
  if (wc-wr<=.1) return false;
  return gap(X,c,e,wc,VWF*.5,VWF*.5,VWF) || gap(Y,c,e,wc,VHF*.5,-VHF*.5,VHF);
}
// Up to 4 x 4 samples, all of them nearer than the nearest point of the box.
float reach(float4 a, float3 c, float3 e) { precise float r=o3(abs(a.xyz),e)+EPS*(o3(abs(a.xyz),abs(c)+e)+abs(a.w)); return r; }
bool hidden(float3 l0, float3 h0, float3 T) {
  float3 l=(l0+h0)*.5, e=(h0-l0)*.5, c=l+T; e+=EPS*(2*(abs(l)+e)+abs(T));
  float w=o3(W.xyz,c)+W.w, r=reach(W,c,e), x=o3(X.xyz,c)+X.w, y=o3(Y.xyz,c)+Y.w, ex=reach(X,c,e), ey=reach(Y,c,e);
  float wn=w-r, wf=w+r; if (!(wn>1) || !isfinite(wf+ex+ey)) return false;
  float x0=min((x-ex)/wn,(x-ex)/wf), x1=max((x+ex)/wn,(x+ex)/wf), y0=min((y-ey)/wn,(y-ey)/wf), y1=max((y+ey)/wn,(y+ey)/wf);
  float2 lo=float2((x0*.5+.5)*VWF,(.5-y1*.5)*VHF)-1.0/64, hi=float2((x1*.5+.5)*VWF,(.5-y0*.5)*VHF)+1.0/64;
  int2 a=max(int2(ceil(lo-.5)),0), b=min(int2(floor(hi-.5)),int2(VWF-1,VHF-1)); if (any(b-a>3)||any(b<a)) return false;
  float z=(o3(Z.xyz,c)+Z.w+reach(Z,c,e))/wn*1.0001;
  for (int j=a.y;j<=b.y;++j) for (int i=a.x;i<=b.x;++i) if (!(depthT.Load(int3(i,j,0))>z)) return false;
  return true;
}
// Every vertex of both cards as DCS's vertex shader moves them. Standing card (type 4): turned about its trunk towards
// the camera and pulled towards the pivot by a factor of 0..1, then scaled by the lengths of the axes: |sideways| <= reach
// x the larger scale, whatever the camera. Flat card (type 5): pulled by min(1, (|d.y| + .3)^8), d the direction from the
// camera: seen from the side it shrinks to its pivot; then the full matrix. The fade word scales all three axes when its
// flag is set. No wind on either (types 4 and 5 skip it). 1.0001: far above the rounding of these few operations.
// speedtree4.1: the standing card is pulled by min(1, (1.7 - |d.y|)^8), the flat one by min(1, (|d.y| + .3)^1.5), both with their
// height and towards the root, no pivot: the box reaches down to the root.
bool dropTree(uint key) {
  Inst t=inst[key]; if ((t.a.x&0xffffff)!=BUCKET) return false;
#if PLANT == 1
  if (key%64==0) return true;                // tests: a planted fault, trees dropped that can be seen
#endif
  uint4 ex=0x7f800000; if (any((t.b&ex)==ex) || any((uint4(t.a.zw,t.c.xy)&ex)==ex) || any((uint2(t.c.z,t.d.x)&ex.xy)==ex.xy)) return false;   // min and max hide a NaN
  float3 p=asfloat(uint3(t.a.zw,t.b.x)), ax=asfloat(t.b.yzw), az=asfloat(t.c.xyz), up=cross(az,ax); float lx=length(ax), lz=length(az), fw=abs(asfloat(t.d.x));
  bool flag=asfloat(t.d.x)<0||(t.d.w>>31); float f=1.0001*(flag?(card.w==1?fw:max(1,fw)):1), low=ST4||(flag&&card.w!=1)?0:1, pv=ST4?0:pivot.x;
  up*=lx/max(length(up),1e-20); if (!(up.y>=0) || !(min(lx,lz)>1e-6) || !(dot(up,up)>.5*lx*lx)) return false;
  float3 d=p-EYE; if (!(dot(d,d)>1)) return false; float k=min(1,pow(abs(d.y)/length(d)+.3001,ST4&&PLANT!=4?1.5:8)*1.001);
  float s=max(lx,lz)*card.x; float3 q=float3(k*flatc.x+pv,max(abs(flatc.z),abs(flatc.w)),k*flatc.y+pv);
  float gx=abs(ax.x)*q.x+abs(up.x)*q.y+abs(az.x)*q.z, gz=abs(ax.z)*q.x+abs(up.z)*q.y+abs(az.z)*q.z, gy=abs(ax.y)*q.x+abs(az.y)*q.z;
  float3 hi=f*float3(max(s,gx),max(lx*max(card.z,0),gy+up.y*max(flatc.w,0)),max(s,gz));
  float3 lo=-f*float3(max(s,gx),max(lx*max(-card.y,0),gy-up.y*low*max(flatc.z,0)+up.y*max(-flatc.z,0)),max(s,gz));
  if (!all(isfinite(p)) || !all(isfinite(hi)) || !all(isfinite(lo))) return false;
#if PLANT != 3
  if (reject(lo,hi,p)) return true;
#endif
#if PLANT != 2
  if (hidden(lo,hi,p)) return true;
#endif
  return false;
}
groupshared uint gw[8];
[numthreads(256,1,1)] void csTree(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  if (gi<8) gw[gi]=0; GroupMemoryBarrierWithGroupSync();
  uint vw, vh; depthT.GetDimensions(vw,vh); VWF=vw; VHF=vh;
  uint i=gid.x*256+gi;
  if (i<cnts[BUCKET] && !dropTree(ids[offs[BUCKET]+i])) InterlockedOr(gw[gi>>5],1u<<(gi&31));
  GroupMemoryBarrierWithGroupSync();
  if (gi<8) tMask[gid.x*8+gi]=gw[gi];
  if (gi==0) { uint n=0; for (uint k=0;k<8;++k) n+=countbits(gw[k]); tPre[gid.x]=n; }
}
groupshared uint ts[1024];
[numthreads(1024,1,1)] void csScan(uint gi:SV_GroupIndex) {
  uint G=grp.Load(0), chunk=max(1,(G+1023)/1024), b=gi*chunk, e=min(b+chunk,G), s=0, i;
  for (i=b;i<e;++i) s+=tPre[i];
  ts[gi]=s; GroupMemoryBarrierWithGroupSync();
  for (uint o=1;o<1024;o<<=1) { uint v=gi>=o?ts[gi-o]:0; GroupMemoryBarrierWithGroupSync(); ts[gi]+=v; GroupMemoryBarrierWithGroupSync(); }
  uint run=ts[gi]-s, total=ts[1023];
  for (i=b;i<e;++i) { uint n=tPre[i]; tPre[i]=run; run+=n; }
  if (gi==0) {
    uint B=BUCKET, M, was; oCnt.GetDimensions(M); if (B<M) { oOff[B]=0; oCnt[B]=total; }
    oArgs.Store4(0,uint4((uint)shape.x,(total+15)/16,0,0)); oArgs.Store(16,0); stats.InterlockedAdd(12,total,was);
  }
}
[numthreads(256,1,1)] void csScatter(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  uint w=gi>>5, m=tMask[gid.x*8+w], bit=1u<<(gi&31); if (!(m&bit)) return;
  uint at=tPre[gid.x]+countbits(m&(bit-1)); for (uint k=0;k<w;++k) at+=countbits(tMask[gid.x*8+k]);
  oId[at]=ids[offs[BUCKET]+gid.x*256+gi];
}
)H";

// Two textures of one size: how many samples differ, compared as bits. T: float4 or uint4.
constexpr char kCompareHlsl[] = R"H(
Texture2DArray<T> a : register(t8);  // one slice each: DCS's G-buffer targets are slices of one array
Texture2DArray<T> b : register(t9);
RWBuffer<uint> bad : register(u0);
[numthreads(8,8,1)] void csCompare(uint3 p:SV_DispatchThreadID) {
  uint w,h,n; a.GetDimensions(w,h,n); if (p.x>=w||p.y>=h) return;
  uint was; if (any(asuint(a.Load(int4(p.xy,0,0)))!=asuint(b.Load(int4(p.xy,0,0))))) InterlockedAdd(bad[0],1,was);
}
)H";

}  // namespace tcull
