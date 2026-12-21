// HLSL of compute_cull_bench.cpp. LEAF = triangles per leaf box (4, 8, 16).
#pragma once
static const char* kHlsl = R"H(
struct DrawRec { float3 T; uint tris; uint tri0; uint grp0; uint first; uint slot; float4 N; uint vb; uint vbNext; uint verts; float lod; };
cbuffer Frame : register(b0) { float4 X, Y, Wr; float4 lodZero; float4 sl[4]; uint G, nDraws, pad0, pad1; };
StructuredBuffer<DrawRec> draws : register(t0);
StructuredBuffer<uint2> chunks : register(t1);          // cluster arms: (draw, first group) for 64 groups; tri arm: 1 group
ByteAddressBuffer poolIdx : register(t2);               // cluster arms: 8 bytes a triangle (3 x 21 bits); tri arm: 12
ByteAddressBuffer boxes : register(t4);
struct SurfV { float3 P; uint next; float3 N; float maxEdge; float depth; };
StructuredBuffer<SurfV> verts : register(t5);
StructuredBuffer<uint2> vchunks : register(t6);
RWStructuredBuffer<uint> mask : register(u0);
RWStructuredBuffer<uint2> counts : register(u1);        // survivors, draw
globallycoherent RWStructuredBuffer<uint> goff : register(u2);
RWByteAddressBuffer args : register(u3);                // bytes 0-11: the scatter's dispatch; from 16: draw arguments
RWByteAddressBuffer outIB : register(u4);
RWStructuredBuffer<uint2> live : register(u5);          // (group, draw) with survivors
RWStructuredBuffer<float2> scr : register(u6);
#ifndef LEAF
#define LEAF 8
#endif
#define LEAVES (256/LEAF)
#define WORDS ((LEAVES+31)/32)
#define GBYTES (48+LEAVES*6)

float o3(float3 a, float3 b) { precise float x=a.x*b.x; precise float y=x+a.y*b.y; precise float z=y+a.z*b.z; return z; }
static const float EPS=1.0/1048576;   // 16 times the largest relative rounding error of one float operation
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
  float wc=o3(Wr.xyz,c)+Wr.w, wr=o3(abs(Wr.xyz),e)+EPS*(o3(abs(Wr.xyz),abs(c)+e)+abs(Wr.w));
  if (!isfinite(wc)) return false;
  if (wc+wr<0) return true;       // behind the camera
  if (wc-wr<=.1) return false;
  return gap(X,c,e,wc,312,312,624) || gap(Y,c,e,wc,308,-308,616);
}
struct FuzzBox { float3 lo, hi, T, N; };
StructuredBuffer<FuzzBox> fuzz : register(t3);
[numthreads(64,1,1)] void csFuzz(uint3 i:SV_DispatchThreadID) { FuzzBox b=fuzz[i.x]; mask[i.x]=reject(b.lo,b.hi,b.T,b.N); }
void child(uint at, float3 lo, float3 st, out float3 a, out float3 b) {   // 6 bytes: 3 low corners, 3 high corners
  uint s=at&2; uint2 d=boxes.Load2(at&~3u); uint x=s?((d.x>>16)|(d.y<<16)):d.x, y=s?(d.y>>16):(d.y&0xffff);
  a=lo+st*float3(x&255,(x>>8)&255,(x>>16)&255); b=lo+st*float3(x>>24,y&255,y>>8);
}
[numthreads(64,1,1)] void csCluster(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  uint2 ch=chunks[gid.x]; DrawRec d=draws[ch.x]; uint lg=ch.y+gi; if (lg*256>=d.tris) return;
  uint n=min(256u,d.tris-lg*256), g=d.first+lg, at=(d.grp0+lg)*GBYTES, k;
  uint m[2]={0,0};
  float3 lo=asfloat(boxes.Load3(at)), hi=asfloat(boxes.Load3(at+12)), st=(hi-lo)/255; uint cnt=0;
  [branch] if (!reject(lo,hi,d.T,d.N.xyz)) {
    [loop] for (uint j=0;j<4 && j*64<n;++j) {
      float3 a,b; child(at+24+j*6,lo,st,a,b);
      [branch] if (!reject(a,b,d.T,d.N.xyz)) {
        [loop] for (uint i=0;i<64/LEAF;++i) {
          k=j*(64/LEAF)+i; if (k*LEAF>=n) break;
          child(at+48+k*6,lo,st,a,b);
          if (!reject(a,b,d.T,d.N.xyz)) { if (k<32) m[0]|=1u<<k; else m[1]|=1u<<(k-32); cnt+=min((uint)LEAF,n-k*LEAF); }
        }
      }
    }
  }
  mask[g*2]=m[0]; mask[g*2+1]=m[1];
  counts[g]=uint2(cnt,ch.x);
  if (cnt) { uint s; args.InterlockedAdd(0,1,s); live[s]=uint2(g,ch.x); }
}
// Only a draw's last leaf can be short, so every leaf before k holds LEAF triangles.
[numthreads(256,1,1)] void csScatterC(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  uint2 q=live[gid.x]; uint g=q.x, k=gi/LEAF, w=mask[g*2+(k>>5)], bit=1u<<(k&31); if (!(w&bit)) return;
  DrawRec d=draws[q.y]; uint t=(g-d.first)*256+gi; if (t>=d.tris) return;
  uint before=countbits(w&(bit-1)); if (k>=32) before+=countbits(mask[g*2]);
  uint2 x=poolIdx.Load2((d.tri0+t)*8); uint3 id=uint3(x.x&0x1fffff,(x.x>>21)|((x.y&0x3ff)<<11),x.y>>10);
  outIB.Store3((goff[g]+before*LEAF+gi%LEAF)*12,id);
}
)H"
R"H(
groupshared uint sh[1024];
[numthreads(1024,1,1)] void csScan(uint gi:SV_GroupIndex) {
  uint chunk=(G+1023)/1024, b=gi*chunk, e=min(b+chunk,G), s=0, i;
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
// ---- per-triangle method: screen position of every vertex (same arithmetic as DCS's vertex shader), then every triangle
bool fin(float4 p) { uint4 u=asuint(p)&0x7f800000; return all(u!=0x7f800000); }
[numthreads(256,1,1)] void csVert(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  uint2 ch=vchunks[gid.x]; DrawRec d=draws[ch.x]; uint i=ch.y+gi; if (i>=d.verts) return;
  SurfV c=verts[d.vb+i], x=verts[d.vbNext+c.next]; float3 nl=x.P+d.N.xyz, nw=nl+d.T-lodZero.xyz; float dn=length(nw);
  float4 s=sl[clamp((int)d.lod,0,3)]; float lo=max(s.x,s.z-x.maxEdge), hi=max((s.w-s.x)*.1+s.x,s.w-x.maxEdge);
  float f=1-saturate((dn-lo)/(hi-lo));
  float4 w=float4(f*(c.P-nl)+nl+d.T,1), p=float4(dot(w,X),dot(w,Y),0,dot(w,Wr));
  float2 o=asfloat(uint2(0x7fc00000,0x7fc00000));
  if (fin(p) && p.w>1e-6) o=float2((p.x/p.w*.5+.5)*624,(.5-p.y/p.w*.5)*616);
  scr[d.vb+i]=o;
}
static const float MG=.05;
float cr2(float2 a,float2 b){return a.x*b.y-a.y*b.x;}
bool nan2(float2 s){uint2 u=asuint(s)&0x7fffffff;return any(u>0x7f800000);}
bool keepTri(float2 a,float2 b,float2 c) {
  float2 mn=min(a,min(b,c))-MG, mx=max(a,max(b,c))+MG, k0=max(ceil(mn-.5),0), k1=min(floor(mx-.5),float2(623,615));
  if (any(k0>k1)) return false;
  if (all(k1-k0<=1)) {
    float ar=cr2(b-a,c-a); if (abs(ar)<1e-6) return true; float sg=ar>0?1:-1; float2 q[3]={a,b,c};
    for (float y=k0.y;y<=k1.y;y+=1) for (float x=k0.x;x<=k1.x;x+=1) {
      float2 p=float2(x,y)+.5; bool inside=true;
      [unroll] for (int e=0;e<3;++e) { float2 ed=q[(e+1)%3]-q[e]; inside=inside&&(sg*cr2(ed,p-q[e])/max(length(ed),1e-20)>=-MG); }
      if (inside) return true;
    }
    return false;
  }
  return true;
}
groupshared uint gb[8]; groupshared uint gc;
[numthreads(256,1,1)] void csTri(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  uint2 ch=chunks[gid.x]; DrawRec d=draws[ch.x]; if (gi<8) gb[gi]=0; if (gi==0) gc=0; GroupMemoryBarrierWithGroupSync();
  uint t=ch.y*256+gi, g=d.first+ch.y;
  if (t<d.tris) { uint3 id=poolIdx.Load3((d.tri0+t)*12)+d.vb; float2 a=scr[id.x],b=scr[id.y],c=scr[id.z];
    if (nan2(a)||nan2(b)||nan2(c)||keepTri(a,b,c)) { InterlockedOr(gb[gi>>5],1u<<(gi&31)); InterlockedAdd(gc,1); } }
  GroupMemoryBarrierWithGroupSync();
  if (gi<8) mask[g*8+gi]=gb[gi];
  if (gi==0) { counts[g]=uint2(gc,ch.x); if (gc) { uint s; args.InterlockedAdd(0,1,s); live[s]=uint2(g,ch.x); } }
}
[numthreads(256,1,1)] void csScatterT(uint3 gid:SV_GroupID, uint gi:SV_GroupIndex) {
  uint2 q=live[gid.x]; uint g=q.x, w=mask[g*8+(gi>>5)]; if (!((w>>(gi&31))&1)) return;
  uint p=countbits(w&((1u<<(gi&31))-1)); for (uint k=0;k<(gi>>5);++k) p+=countbits(mask[g*8+k]);
  DrawRec d=draws[q.y]; outIB.Store3((goff[g]+p)*12,poolIdx.Load3((d.tri0+(g-d.first)*256+gi)*12));
}
float4 psMain(float4 c:COLOR0, float4 p:SV_POSITION, float3 n:TEXCOORD0):SV_Target { return float4(frac(c.xyz*.00123),saturate(n.y*.5+.5)); }
)H";
