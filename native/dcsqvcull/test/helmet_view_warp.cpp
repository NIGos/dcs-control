// Standalone CPU + WARP only. Run scripts/test-helmet-view.ps1.
#include "../src/helmet_isolation.h"
#include "../src/helmet_colour.h"
#include "../src/helmet_raster.h"
#include "../src/color_grade.h"
#include <xrfg/helmet_view.hpp>
#include <d3dcompiler.h>
#include <DirectXPackedVector.h>
#include <wincodec.h>
#include <array>
#include <filesystem>
#include <cstdio>
#include <vector>
#include <stdexcept>
using namespace helmet_isolation;
using namespace DirectX::PackedVector;
using namespace xrfg::helmet_view;
using std::vector;
static void check(bool b,const char* why){ if(!b) throw std::runtime_error(why); }
static void hr(HRESULT h){ if(FAILED(h)){printf("HRESULT %08lx\n",h);throw std::runtime_error("D3D/WIC");} }
static constexpr int W=160,H=150; // R95 periphery
static constexpr double tolerance=.5; // source and composed pixels, no percentile
using Half=XMHALF4;
using Frame=vector<Half>;
static RGBA decode(Half p){
  return {XMConvertHalfToFloat(p.x),XMConvertHalfToFloat(p.y),XMConvertHalfToFloat(p.z),XMConvertHalfToFloat(p.w)};
}
static bool same(const Frame& a,const Frame& b){
  return a.size()==b.size() && !memcmp(a.data(),b.data(),a.size()*sizeof(Half));
}
// Feed the actual WARP coverage to a synchronous fake presenter. The handle
// here identifies a CPU test image, never an OpenXR object in a live process.
static void present(const vector<RGBA>& image){
  XrCompositionLayerProjectionView views[2]{};
  for(int i=0;i<2;++i){
    views[i].type=XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
    views[i].pose={{0,0,0,1},{i?.032f:-.032f,0,0}};
    views[i].fov={-.85f,.95f,.72f,-.79f};
  }
  XrCompositionLayerProjection p{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  p.viewCount=2; p.views=views;
  XrPosef base{{0,0,0,1},{}};
  XrSpace view=reinterpret_cast<XrSpace>(&p);
  std::array<EyeImage,2> stream{};
  for(int i=0;i<2;++i){
    stream[i].source=81;
    stream[i].image.swapchain=reinterpret_cast<XrSwapchain>(const_cast<RGBA*>(image.data()));
    stream[i].image.imageRect.extent={W,H};
  }
  Quads set;
  check(!set.prepare(view,81,3,1,p,base,stream) && !set.count,"partial binocular layers");
  stream[1].source=80;
  check(!set.prepare(view,81,3,2,p,base,stream) && !set.count,"mixed time");
  stream[1].source=81;
  for(unsigned mask:{1u,2u,3u}){
    check(set.prepare(view,81,mask,2,p,base,stream),"eye set");
    check(set.count==(mask==3?2u:1u),"wrong quad count");
    for(unsigned n=0;n<set.count;++n){
      const auto& q=set.eyes[n];
      int eye=mask==3?int(n):int(mask-1);
      check(q.eyeVisibility==(eye?XR_EYE_VISIBILITY_RIGHT:XR_EYE_VISIBILITY_LEFT) && q.space==view &&
            q.layerFlags==XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT,"wrong eye or blending");
      const auto data=reinterpret_cast<const RGBA*>(q.subImage.swapchain);
      const auto f=views[eye].fov;
      for(int y=0;y<H;++y) for(int x=0;x<W;++x){
        const double px=tan(double(f.angleLeft))+(tan(double(f.angleRight))-tan(double(f.angleLeft)))*(x+.5)/W;
        const double py=tan(double(f.angleUp))+(tan(double(f.angleDown))-tan(double(f.angleUp)))*(y+.5)/H;
        int col=int(floor(((px+views[eye].pose.position.x-q.pose.position.x)/q.size.width+.5)*W));
        int row=int(floor(((q.pose.position.y-py)/q.size.height+.5)*H));
        check(col==x && row==y && data[row*W+col].a==image[y*W+x].a,"composed coverage mismatch");
      }
    }
  }
}
static constexpr char shader[]=R"(
float4 VS(uint i : SV_VertexID) : SV_Position {
  return float4(i==2?3:-1,i==1?3:-1,.5,1);
}
float4 PS(float4 p:SV_Position):SV_Target {
  if(abs(p.x-80)>3 && abs(p.y-75)>3 && abs(length(p.xy-float2(80,75))-38)>2) discard;
  return float4(.125,1,.25,.5);
}
Texture2D<float4> viewLayer : register(t0);
float4 Over(float4 p:SV_Position):SV_Target { return viewLayer.Load(int3(p.xy,0)); }
)";
struct Warp {
  ComPtr<ID3D11Device> d;
  ComPtr<ID3D11DeviceContext> c;
  ComPtr<ID3D11Texture2D> scene,isolated,stage;
  ComPtr<ID3D11RenderTargetView> direct,layer;
  ComPtr<ID3D11BlendState> original,coverage;
  ComPtr<ID3D11DepthStencilView> ro,rw;
  ComPtr<ID3D11PixelShader> overPs;
  ComPtr<ID3D11BlendState> premul;
  ComPtr<ID3D11Texture2D> ldr,overlay,readback;
  ComPtr<ID3D11RenderTargetView> output;
  ComPtr<ID3D11ShaderResourceView> input;
  int peakCode=0,staleCode=0,flightPeak=0,flightStale=0;
  vector<unsigned char> clip;
  Warp(): clip(W*H) {
    hr(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c));
    D3D11_TEXTURE2D_DESC t{W,H,1,1,DXGI_FORMAT_R16G16B16A16_FLOAT,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET};
    hr(d->CreateTexture2D(&t,nullptr,&scene)); hr(d->CreateTexture2D(&t,nullptr,&isolated));
    hr(d->CreateRenderTargetView(scene.Get(),nullptr,&direct)); hr(d->CreateRenderTargetView(isolated.Get(),nullptr,&layer));
    t.Usage=D3D11_USAGE_STAGING; t.BindFlags=0; t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    hr(d->CreateTexture2D(&t,nullptr,&stage));
    vector<float> z(W*H);
    for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
      bool inside=std::hypot(x+.5-80,y+.5-75)<57;
      clip[x+y*W]=inside; z[x+y*W]=inside ? 1.f : .1f;
    }
    t.Format=DXGI_FORMAT_D32_FLOAT; t.Usage=D3D11_USAGE_DEFAULT; t.BindFlags=D3D11_BIND_DEPTH_STENCIL; t.CPUAccessFlags=0;
    D3D11_SUBRESOURCE_DATA init{z.data(),W*sizeof(float),0};
    ComPtr<ID3D11Texture2D> depth;
    hr(d->CreateTexture2D(&t,&init,&depth));
    hr(d->CreateDepthStencilView(depth.Get(),nullptr,&rw));
    D3D11_DEPTH_STENCIL_VIEW_DESC ds{t.Format,D3D11_DSV_DIMENSION_TEXTURE2D,D3D11_DSV_READ_ONLY_DEPTH};
    hr(d->CreateDepthStencilView(depth.Get(),&ds,&ro));
    D3D11_DEPTH_STENCIL_DESC depthState{};
    depthState.DepthEnable=TRUE; depthState.DepthFunc=D3D11_COMPARISON_LESS;
    depthState.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    ComPtr<ID3D11DepthStencilState> state;
    hr(d->CreateDepthStencilState(&depthState,&state)); c->OMSetDepthStencilState(state.Get(),7);
    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0]={TRUE,D3D11_BLEND_SRC_ALPHA,D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_OP_ADD,
                           D3D11_BLEND_ONE,D3D11_BLEND_ONE,D3D11_BLEND_OP_ADD,D3D11_COLOR_WRITE_ENABLE_ALL};
    hr(d->CreateBlendState(&blend,&original)); hr(makeCoverage(d.Get(),original.Get(),&coverage));
    ComPtr<ID3DBlob> vs,ps;
    hr(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"VS","vs_5_0",0,0,&vs,nullptr));
    hr(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"PS","ps_5_0",0,0,&ps,nullptr));
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    hr(d->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertex));
    hr(d->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&pixel));
    c->VSSetShader(vertex.Get(),nullptr,0); c->PSSetShader(pixel.Get(),nullptr,0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT viewport{0,0,W,H,0,1}; c->RSSetViewports(1,&viewport);
    blend.RenderTarget[0].SrcBlend=D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
    hr(d->CreateBlendState(&blend,&premul));
    hr(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"Over","ps_5_0",0,0,ps.ReleaseAndGetAddressOf(),nullptr));
    hr(d->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&overPs));
    t.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; t.BindFlags=D3D11_BIND_RENDER_TARGET;
    hr(d->CreateTexture2D(&t,nullptr,&ldr));
    hr(d->CreateRenderTargetView(ldr.Get(),nullptr,&output));
    t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    hr(d->CreateTexture2D(&t,nullptr,&overlay));
    hr(d->CreateShaderResourceView(overlay.Get(),nullptr,&input));
    t.BindFlags=0; t.Usage=D3D11_USAGE_STAGING; t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    hr(d->CreateTexture2D(&t,nullptr,&readback));
  }
  // Same-frame VIEW over a clean projection. Probe the common failure case
  // separately: reusing that release over a displaced background.
  void composite(const Frame& bg,const Frame& reference) {
    using namespace helmet_colour;
    static_assert(sizeof(Pixel)==4);
    Frame shifted(W*H);
    for (int i=0;i<W*H;++i) shifted[i]=bg[(i/W)*W+(i%W+20)%W];
    setup(shifted); draw();
    const Frame shiftedDirect=read(scene.Get());
    vector<Pixel> clean(W*H),full(W*H),layerPixels(W*H);
    auto ldrPixel=[](Half p) {
      const auto x=decode(p);
      auto q=[](float v){return uint8_t(std::lround(255*tone(v)));};
      return Pixel{{q(x.r),q(x.g),q(x.b)},255};
    };
    for (int i=0;i<W*H;++i) {
      clean[i]=ldrPixel(bg[i]); full[i]=ldrPixel(reference[i]);
      const auto p=layerPixels[i]=solve(full[i].rgb,clean[i].rgb);
      check(clip[i] || !p.alpha,"VIEW clip leak");
      for(int k=0;k<3;++k) check(linear(p.rgb[k])<=p.alpha/255.,"not premultiplied");
      if (decode(reference[i]).a==decode(bg[i]).a) continue;
      const auto moved=ldrPixel(shifted[i]),wanted=ldrPixel(shiftedDirect[i]);
      const auto channel=encode(linear(p.rgb[1])+(1.-p.alpha/255.)*linear(moved.rgb[1]));
      int delta=std::abs(int(channel)-int(wanted.rgb[1]));
      staleCode=std::max(staleCode,delta);
      if (frames>=6) flightStale=std::max(flightStale,delta);
    }
    c->UpdateSubresource(ldr.Get(),0,nullptr,clean.data(),4*W,0);
    c->UpdateSubresource(overlay.Get(),0,nullptr,layerPixels.data(),4*W,0);
    ComPtr<ID3D11PixelShader> old;
    c->PSGetShader(&old,nullptr,nullptr);
    c->OMSetRenderTargets(1,output.GetAddressOf(),nullptr);
    c->OMSetBlendState(premul.Get(),nullptr,~0u);
    c->PSSetShader(overPs.Get(),nullptr,0);
    c->PSSetShaderResources(0,1,input.GetAddressOf());
    c->Draw(3,0);
    c->PSSetShader(old.Get(),nullptr,0);
    ID3D11ShaderResourceView* none=nullptr;
    c->PSSetShaderResources(0,1,&none);
    c->OMSetRenderTargets(0,nullptr,nullptr);
    c->CopyResource(readback.Get(),ldr.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    hr(c->Map(readback.Get(),0,D3D11_MAP_READ,0,&map));
    for(int y=0;y<H;++y) {
      auto row=static_cast<const BYTE*>(map.pData)+y*map.RowPitch;
      for(int x=0;x<W;++x) for(int k=0;k<3;++k) {
        int delta=std::abs(int(row[4*x+k])-int(full[y*W+x].rgb[k]));
        peakCode=std::max(peakCode,delta);
        if (frames>=6) flightPeak=std::max(flightPeak,delta);
      }
    }
    c->Unmap(readback.Get(),0);
  }
  Frame read(ID3D11Texture2D* src){
    c->CopyResource(stage.Get(),src);
    D3D11_MAPPED_SUBRESOURCE m{}; Frame f(W*H);
    hr(c->Map(stage.Get(),0,D3D11_MAP_READ,0,&m));
    for(int y=0;y<H;++y) memcpy(f.data()+y*W,static_cast<char*>(m.pData)+m.RowPitch*y,W*sizeof(Half));
    c->Unmap(stage.Get(),0); return f;
  }
  void setup(const Frame& bg,bool writable=false){
    c->UpdateSubresource(scene.Get(),0,nullptr,bg.data(),W*sizeof(Half),0);
    const float clear[4]{};
    c->ClearRenderTargetView(layer.Get(),clear);
    c->OMSetRenderTargets(1,direct.GetAddressOf(),writable?rw.Get():ro.Get());
    const float factor[]={.25f,.5f,.75f,1};
    c->OMSetBlendState(original.Get(),factor,0x55555555);
  }
  void restored(bool writable=false){
    ComPtr<ID3D11RenderTargetView> rt; ComPtr<ID3D11DepthStencilView> ds; ComPtr<ID3D11BlendState> b;
    float f[4]; UINT mask;
    c->OMGetRenderTargets(1,&rt,&ds); c->OMGetBlendState(&b,f,&mask);
    check(rt.Get()==direct.Get() && ds.Get()==(writable?rw.Get():ro.Get()) && b.Get()==original.Get() &&
          mask==0x55555555 && f[0]==.25f && f[1]==.5f && f[2]==.75f && f[3]==1,"OM restoration");
  }
  void draw(){ c->Draw(3,0); c->Draw(3,0); } // two overlapping records, each drawn once
  void run(const Frame& bg){
    const Run good{true,2,1,2,Cue::fixed,true,true,true,true};
    setup(bg); draw(); const Frame reference=read(scene.Get());
    check(!same(reference,bg),"empty scene");
    for(int fault=0;fault<15;++fault){
      setup(bg,fault==10);
      Run r=good;
      switch(fault){
      case 0:r.enabled=false;break;
      case 1:r.eye=0;break;
      case 2:r.cue=Cue::mixed;break;
      case 3:r.cue=Cue::unknown;break;
      case 4:r.cue=Cue::conformal;break;
      case 5:r.cue=Cue::glass;break;
      case 6:r.immutableDraw=false;break;
      case 7:r.recoverable=false;break;
      case 8:r.registered=false;break;
      case 9:r.finalColour=false;break;
      case 14:r.indicator=1;break;
      }
      {
        Redirect guard;
        check(!guard.begin(r,c.Get(),direct.Get(),fault==11?nullptr:fault==12?direct.Get():layer.Get(),
                           fault==13?coverage.Get():original.Get(),coverage.Get()),"unsafe redirect");
        draw();
      }
      restored(fault==10);
      check(same(reference,read(scene.Get())),"fallback changed bytes");
    }
    setup(bg);
    try {
      Redirect guard;
      check(guard.begin(good,c.Get(),direct.Get(),layer.Get(),original.Get(),coverage.Get()),"guard");
      throw 1;
    } catch(int) {}
    restored();
    {
      Redirect guard;
      check(guard.begin(good,c.Get(),direct.Get(),layer.Get(),original.Get(),coverage.Get()),"divert");
      draw();
    }
    restored();
    check(same(bg,read(scene.Get())),"scene contamination");
    const auto actual=read(isolated.Get());
    vector<RGBA> linear; for(auto v:actual) linear.push_back(decode(v));
    check(linear[75*W+80].a==.75f,"overlap alpha");
    present(linear);
    Image image{linear.data(),W,H};
    for(int y=0;y<H;++y) for(int x=0;x<W;++x){
      const int i=y*W+x;
      const auto a=decode(bg[i]), b=decode(reference[i]), p=linear[i], h=halo(image,x,y,clip.data(),.25f);
      check((b.a!=a.a)==(p.a==.75f),"registration");
      check(clip[i] || (!p.a && !h.a && !h.g),"aperture leak");
      check(halo(image,x,y,clip.data(),0).g==p.g,"halo off");
      compare(a.r,b.r,p.r,p.a,h.r,h.a);
      compare(a.g,b.g,p.g,p.a,h.g,h.a);
      compare(a.b,b.b,p.b,p.a,h.b,h.a);
    }
    composite(bg,reference);
    ++frames;
  }
  unsigned frames{};
  double worst{},post{},separate{},glow{},haloDifference{};
  // Enhanced filmic curve at unit exposure. Excludes scene-dependent
  // adaptation, temporal effects, blur and glare (separate R95 tests).
  static double tone(double x){
    return std::clamp(cgrade::Filmic(float(std::log10(std::max(1.e-30,x))),.90f,.56f,.36f,0,.06f),0.f,1.f);
  }
  static double layerTone(double x,double alpha){return alpha ? alpha*tone(x/alpha) : 0;}
  void saturatedBackgrounds() {
    // Same texel, same two strokes. The clean projection codes collide,
    // but no background-independent layer can satisfy both direct outputs.
    int directCodes[2]{};
    for (int n=0;n<2;++n) {
      float green=n ? 16.f : 5.f;
      check(tone(green)==1.,"expected clipped background");
      setup(Frame(W*H,Half(0.f,green,0.f,0.f)));
      draw();
      const auto centre=decode(read(scene.Get())[75*W+80]);
      check(centre.g==.75f+.25f*green,"overlap reference");
      directCodes[n]=int(std::lround(255*tone(centre.g)));
    }
    printf("Clean green 255/255, direct %d/%d, unavoidable static peak >= %d codes\n",
           directCodes[0],directCodes[1],(directCodes[1]-directCodes[0]+1)/2);
    check(directCodes[1]-directCodes[0]>2,"static VIEW counterexample");
  }
  void compare(double bg,double directValue,double rgb,double alpha,double g,double ga){
    auto pre=rgb+bg*(1-alpha);
    worst=std::max(worst,std::abs(pre-directValue));
    post=std::max(post,std::abs(tone(pre)-tone(directValue)));
    const double separateValue=layerTone(rgb,alpha)+tone(bg)*(1-alpha);
    const double haloValue=layerTone(g,ga)+tone(bg)*(1-ga);
    separate=std::max(separate,std::abs(separateValue-tone(directValue)));
    glow=std::max(glow,std::abs(haloValue-tone(directValue)));
    haloDifference=std::max(haloDifference,std::abs(haloValue-separateValue));
  }
};
static Frame fixture(IWICImagingFactory* wic,const wchar_t* path){
  ComPtr<IWICBitmapDecoder> file;
  hr(wic->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&file));
  ComPtr<IWICBitmapFrameDecode> frame;
  hr(file->GetFrame(0,&frame)); UINT w,h; hr(frame->GetSize(&w,&h));
  check(w>=2*W && h>=H,"fixture too small");
  // A background patch from the real half only. It is not a clean ground truth.
  WICRect rect{int(w/10),int(h/5),W,H};
  ComPtr<IWICFormatConverter> convert; hr(wic->CreateFormatConverter(&convert));
  hr(convert->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
  vector<BYTE> bytes(W*H*4);
  hr(convert->CopyPixels(&rect,W*4,UINT(bytes.size()),bytes.data()));
  auto lin=[](float b){float v=b/255;return v<=.04045f?v/12.92f:std::pow((v+.055f)/1.055f,2.4f);};
  Frame out;
  for(size_t i=0;i<bytes.size();i+=4) out.emplace_back(lin(bytes[i]),lin(bytes[i+1]),lin(bytes[i+2]),0.f);
  return out;
}

// Independent inverse projection in double precision. Deliberately use a
// non-commuting world rotation and eye cant. Compare every texel centre.
static void geometry(){
  double peak=0; unsigned long long tested=0;
  for(int eye:{-1,1}) for(float ipd:{.055f,.065f,.076f}) for(double cant:{-.12,0.,.14})
  for(int view=0;view<7;++view){
    if(view>=4 && (ipd!=.065f || cant!=.14)) continue;
    constexpr int widths[]={160,240,240,240,1076,1952,5424};
    constexpr int heights[]={150,220,220,220,1060,1928,5356};
    int w=widths[view],h=heights[view];
    bool focus=(view>=1 && view<=3) || view==5;
    double pitch=.32, yaw=cant*eye, gaze=focus?(view-2)*.24:0;
    XrPosef base{{float(sin(pitch/2)),0,0,float(cos(pitch/2))},{-.25f,.31f,-.1f}};
    XrCompositionLayerProjectionView v{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
    v.fov={float((focus?-.38:-.94)+gaze),float((focus?.41:.87)+gaze),focus?.34f:.8f,focus?-.37f:-.82f};
    v.pose={{0,float(sin(yaw/2)),0,float(cos(yaw/2))},{float(eye)*ipd*.5f,.007f,-.018f}};
    XrCompositionLayerQuad q{XR_TYPE_COMPOSITION_LAYER_QUAD};
    check(place(base,v,0,0,1,1,q),"valid frustum rejected");
    double l=tan(double(v.fov.angleLeft)),r=tan(double(v.fov.angleRight));
    double t=tan(double(v.fov.angleUp)),b=tan(double(v.fov.angleDown));
    for(int y=0;y<h;++y) for(int x=0;x<w;++x){
      auto p=point(q.pose,{((x+.5f)/w-.5f)*q.size.width,(.5f-(y+.5f)/h)*q.size.height,0});
      double dx=p.x-base.position.x,dy=p.y-base.position.y,dz=p.z-base.position.z;
      double xx=dx-v.pose.position.x, yy=dy*cos(pitch)+dz*sin(pitch)-v.pose.position.y;
      double zz=dz*cos(pitch)-dy*sin(pitch)-v.pose.position.z;
      double X=xx*cos(yaw)-zz*sin(yaw), Z=zz*cos(yaw)+xx*sin(yaw);
      double u=(X/-Z-l)/(r-l)*w, vv=(t-yy/-Z)/(t-b)*h;
      const double e=std::hypot(u-x-.5,vv-y-.5);
      check(e<=tolerance,"registration exceeds 0.5 px"); peak=std::max(peak,e); ++tested;
    }
    v.pose.orientation={}; check(!place(base,v,0,0,1,1,q),"invalid pose");
    v.pose.orientation.w=1; v.fov.angleRight=v.fov.angleLeft;
    check(!place(base,v,0,0,1,1,q),"invalid FOV");
  }
  printf("Projection: %llu texels, peak %.7f px (limit 0.5)\n",tested,peak);
}
static void seam(){
  // R95 sizes. Eight focus placements across a fixed angular cross. Compare
  // every destination pixel against a separately sampled direct reference.
  constexpr int fw=240,fh=220;
  vector<RGBA> peri(W*H),focus(fw*fh);
  auto stroke=[](double x,double y){
    return std::abs(x-.125)<.034 || std::abs(y+.125)<.023 ? 1.f:0.f;
  };
  auto paint=[&](vector<RGBA>& p,int w,int h,double l,double top,double width,double height) {
    for(int y=0;y<h;++y) for(int x=0;x<w;++x){
      float a=stroke(l+(x+.5)*width/w,top-(y+.5)*height/h);
      p[y*w+x]={0,a,0,a};
    }
  };
  auto sample=[](const vector<RGBA>& p,int w,int h,double x,double y){
    int i=int(floor(x)),j=int(floor(y)); double s=0;
    for(int a=i;a<=i+1;++a)for(int b=j;b<=j+1;++b)
      s+=p[std::clamp(b,0,h-1)*w+std::clamp(a,0,w-1)].a*(1-std::abs(a-x))*(1-std::abs(b-y));
    return s;
  };
  paint(peri,W,H,-1.25,1,2,2);
  unsigned count=0;
  for(int k=-4;k<4;++k){
    float left=k*.125f-.375f;
    paint(focus,fw,fh,left,.5,.75,1);
    for(int y=0;y<H*2;++y)for(int x=0;x<W*2;++x){
      double u=(x+.5)/(2*W),v=(y+.5)/(2*H);
      double fx=(-1.25+2*u-left)/.75,fy=2*v-.5;
      float weight=float(std::clamp(std::min({fx,1-fx,fy,1-fy})*12.,0.,1.));
      bool in=std::hypot(u-.5,v-.5)<.48;
      auto m=merge({peri.data(),W,H},{-1.25f,.75f,1,-1},{focus.data(),fw,fh},{left,left+.75f,.5f,-.5f},
                   float(u),float(v),weight,in);
      double direct=in ? sample(peri,W,H,u*W-.5,v*H-.5)*(1-weight)+
                         sample(focus,fw,fh,fx*fw-.5,fy*fh-.5)*weight : 0.;
      check(std::abs(m.a-direct)<.00015 && m.g==m.a,"seam position / alpha mismatch");
      ++count;
    }
  }
  printf("Moving seam: %u destination texels, no mismatches\n",count);
}
int wmain(int argc,wchar_t** argv){
  try{
    check(argc==2,"pass flight image directory");
    geometry(); seam();
    hr(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
    ComPtr<IWICImagingFactory> wic;
    hr(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic)));
    Warp gpu;
    gpu.saturatedBackgrounds();
    Frame ramp(W*H,Half(0.f,0.f,0.f,0.f));
    gpu.run(ramp);
    for(int i=0;i<W*H;++i) ramp[i]=Half((i%W)*.05f,(i/W)*.05f,.75f,0.f);
    gpu.run(ramp);
    // R95's sky/checker scene (r95_pipe_test.h:123-130), both eye phases.
    for (int eye=0;eye<2;++eye){
      for (int y=0;y<H;++y) for (int x=0;x<W;++x){
        float t=float(y)/H;
        bool tile=(x/5+y/5+eye)%2!=0;
        ramp[y*W+x]=y>H*.55f ? Half(tile?.07f:.03f,tile?.10f:.05f,.02f,0.f)
                             : Half(.10f+.1f*t,.18f+.1f*t,.40f-.1f*t,0.f);
      }
      gpu.run(ramp);
      // Tile R71's 64x60 colour pattern, including its nonzero alpha.
      for(int y=0;y<H;++y) for(int x=0;x<W;++x){
        auto ch=[&](int k){return ((x%64*7+y%60*3+k*50+eye*90+81*13)&255)/255.f;};
        ramp[y*W+x]=Half(ch(0),ch(1),ch(2),ch(3));
      }
      gpu.run(ramp);
    }
    for(auto& path:std::filesystem::directory_iterator(argv[1])){
      if(path.path().extension()==L".png" && path.path().stem().wstring().find(L"-composed")!=std::wstring::npos)
        gpu.run(fixture(wic.Get(),path.path().c_str()));
    }
    check(gpu.frames>=26,"missing real fixtures");
    printf("WARP: %u scenes, %u fallbacks identical. Peak errors linear %.6f combined-tone %.6f split-tone %.6f halo %.6f halo-change %.6f\n",
           gpu.frames,15*gpu.frames,gpu.worst,gpu.post,gpu.separate,gpu.glow,gpu.haloDifference);
    check(gpu.worst<=.008 && gpu.post<=.002,"HDR blend precision");
    printf("VIEW: %u WARP pixels, max error %d sRGB codes, displaced green counterexample %d codes\n",
           gpu.frames*W*H,gpu.peakCode,gpu.staleCode);
    printf("Flight backgrounds only: %d codes, displaced green %d codes\n",gpu.flightPeak,gpu.flightStale);
    check(gpu.peakCode<=1 && gpu.staleCode>1,"VIEW colour or stale-background sensitivity");
    return 0;
  }catch(const std::exception& e){printf("FAIL: %s\n",e.what());return 1;}
}
