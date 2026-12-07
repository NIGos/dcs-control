// REVIEW-2 1.5 toy bench: ns per real D3D11 immediate-context call vs ns to write the same call into a ring.
// Kill rule: the submission-thread design dies when real / ring < 2.
//
//   d3d11ring.exe [--rounds 6] [--calls 200000] [--core 2] [--repeat 2] [--busy-flag <path>]
//
// One process, one thread pinned to --core (SetThreadAffinityMask), interleaved A B A B ... (--rounds pairs), the whole
// set repeated --repeat times. A = the real calls on a hardware D3D11 device's immediate context; B = the same call
// stream encoded into a 64-byte-record ring (op, slot, count, pointers) that a consumer would replay. The stream is
// DCS-shaped: per "draw" 2 PSSetShaderResources + 2 VSSetShaderResources + 1 VSSetConstantBuffers + 1 IASetVertexBuffers
// + 1 IASetIndexBuffer + 1 PSSetShader, then DrawIndexed (draws are counted as calls in both arms, so the driver's
// draw-time validation is inside A). Per round: ns per call of A and B, the ratio; CPU load of the machine during the
// round (GetSystemTimes: busy share of all cores) is printed beside it. Output lines are "round <r> <arm> ns/call=<x>
// load=<p>%", then "ratio median=<m> min=<a> max=<b> (repeat k)", then "verdict: KILL (ratio < 2)" or "verdict: keep".
// The GPU receives the draws (1x1 target, no shaders): a CPU bench. It needs no quiet machine (coordinator 2026-12-07:
// interleaved in one process, the load recorded beside each round) but refuses to start while the pilot-busy flag exists.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#pragma comment(lib, "d3d11.lib")

namespace {
struct Rec {   // one recorded call: what a replay thread needs
    uint32_t op, slot, count, pad;
    const void* p[6];
};
static_assert(sizeof(Rec) == 64, "64-byte records");

struct Ring {
    std::vector<Rec> buf;
    size_t head = 0, mask = 0;
    explicit Ring(size_t n) : buf(n), mask(n - 1) {}
    inline Rec& next() { Rec& r = buf[head & mask]; ++head; return r; }
};

double now_ns() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return c.QuadPart * 1e9 / f.QuadPart;
}

struct Load {
    ULONGLONG idle0 = 0, total0 = 0;
    static ULONGLONG u(FILETIME t) { return (ULONGLONG(t.dwHighDateTime) << 32) | t.dwLowDateTime; }
    void start() { FILETIME i, k, u_; GetSystemTimes(&i, &k, &u_); idle0 = u(i); total0 = u(k) + u(u_); }
    double busy() const {   // share of all cores busy since start, percent (kernel time includes idle)
        FILETIME i, k, u_; GetSystemTimes(&i, &k, &u_);
        double idle = double(u(i) - idle0), total = double(u(k) + u(u_) - total0);
        return total > 0 ? 100.0 * (1.0 - idle / total) : 0.0;
    }
};

struct Dev {
    ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr;
    std::vector<ID3D11ShaderResourceView*> srv;
    ID3D11Buffer *vb = nullptr, *ib = nullptr, *cb = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    bool make() {
        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &d, nullptr, &c))) return false;
        D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 4; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        for (int i = 0; i < 64; ++i) {
            ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* v = nullptr;
            if (FAILED(d->CreateTexture2D(&td, nullptr, &t)) || FAILED(d->CreateShaderResourceView(t, nullptr, &v))) return false;
            t->Release(); srv.push_back(v);
        }
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 4096; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        if (FAILED(d->CreateBuffer(&bd, nullptr, &vb))) return false;
        bd.BindFlags = D3D11_BIND_INDEX_BUFFER; if (FAILED(d->CreateBuffer(&bd, nullptr, &ib))) return false;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.ByteWidth = 256; if (FAILED(d->CreateBuffer(&bd, nullptr, &cb))) return false;
        td.BindFlags = D3D11_BIND_RENDER_TARGET; td.Width = td.Height = 1;
        ID3D11Texture2D* rt = nullptr;
        if (FAILED(d->CreateTexture2D(&td, nullptr, &rt)) || FAILED(d->CreateRenderTargetView(rt, nullptr, &rtv))) return false;
        rt->Release();
        c->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT vp{0, 0, 1, 1, 0, 1}; c->RSSetViewports(1, &vp);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        return true;
    }
};

constexpr int kPerDraw = 9;   // 8 state calls + 1 draw

// A: the real calls
double run_real(Dev& g, size_t calls) {
    const size_t draws = calls / kPerDraw;
    UINT stride = 16, off = 0;
    double t0 = now_ns();
    for (size_t i = 0; i < draws; ++i) {
        ID3D11ShaderResourceView* a[2] = {g.srv[i & 63], g.srv[(i + 7) & 63]};
        ID3D11ShaderResourceView* b[2] = {g.srv[(i + 13) & 63], g.srv[(i + 29) & 63]};
        g.c->PSSetShaderResources(0, 2, a);
        g.c->PSSetShaderResources(4, 2, b);
        g.c->VSSetShaderResources(0, 2, b);
        g.c->VSSetShaderResources(2, 2, a);
        g.c->VSSetConstantBuffers(1, 1, &g.cb);
        g.c->IASetVertexBuffers(0, 1, &g.vb, &stride, &off);
        g.c->IASetIndexBuffer(g.ib, DXGI_FORMAT_R16_UINT, 0);
        g.c->PSSetShader(nullptr, nullptr, 0);
        g.c->DrawIndexed(3, 0, 0);
    }
    double t1 = now_ns();
    g.c->Flush();
    return (t1 - t0) / double(draws * kPerDraw);
}

// B: the same stream written into the ring (what DCS's thread would pay; the replay runs elsewhere)
double run_ring(Dev& g, Ring& r, size_t calls) {
    const size_t draws = calls / kPerDraw;
    UINT stride = 16, off = 0;
    double t0 = now_ns();
    for (size_t i = 0; i < draws; ++i) {
        ID3D11ShaderResourceView* a0 = g.srv[i & 63], *a1 = g.srv[(i + 7) & 63];
        ID3D11ShaderResourceView* b0 = g.srv[(i + 13) & 63], *b1 = g.srv[(i + 29) & 63];
        { Rec& x = r.next(); x.op = 1; x.slot = 0; x.count = 2; x.p[0] = a0; x.p[1] = a1; }
        { Rec& x = r.next(); x.op = 1; x.slot = 4; x.count = 2; x.p[0] = b0; x.p[1] = b1; }
        { Rec& x = r.next(); x.op = 2; x.slot = 0; x.count = 2; x.p[0] = b0; x.p[1] = b1; }
        { Rec& x = r.next(); x.op = 2; x.slot = 2; x.count = 2; x.p[0] = a0; x.p[1] = a1; }
        { Rec& x = r.next(); x.op = 3; x.slot = 1; x.count = 1; x.p[0] = g.cb; }
        { Rec& x = r.next(); x.op = 4; x.slot = 0; x.count = 1; x.p[0] = g.vb; x.pad = stride; x.p[1] = reinterpret_cast<const void*>(uintptr_t(off)); }
        { Rec& x = r.next(); x.op = 5; x.slot = DXGI_FORMAT_R16_UINT; x.count = 0; x.p[0] = g.ib; }
        { Rec& x = r.next(); x.op = 6; x.slot = 0; x.count = 0; x.p[0] = nullptr; }
        { Rec& x = r.next(); x.op = 7; x.slot = 3; x.count = 0; }
    }
    double t1 = now_ns();
    volatile uint32_t sink = r.buf[(r.head - 1) & r.mask].op; (void)sink;
    return (t1 - t0) / double(draws * kPerDraw);
}

double median(std::vector<double> v) { std::sort(v.begin(), v.end()); return v.empty() ? 0 : v[v.size() / 2]; }
}  // namespace

int main(int argc, char** argv) {
    int rounds = 6, core = 2, repeat = 2; size_t calls = 200000; std::string flag;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string k = argv[i];
        if (k == "--rounds") rounds = std::max(5, atoi(argv[i + 1]));
        else if (k == "--calls") calls = size_t(_atoi64(argv[i + 1]));
        else if (k == "--core") core = atoi(argv[i + 1]);
        else if (k == "--repeat") repeat = std::max(1, atoi(argv[i + 1]));
        else if (k == "--busy-flag") flag = argv[i + 1];
    }
    if (!flag.empty() && GetFileAttributesA(flag.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::printf("refused: %s exists (the pilot is using the PC)\n", flag.c_str());
        return 2;
    }
    SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << core);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    Dev g;
    if (!g.make()) { std::printf("INVALID: no hardware D3D11 device\n"); return 3; }
    Ring ring(1 << 16);   // 4 MB: recycled, like a real ring drained by its consumer
    run_real(g, calls / 4); run_ring(g, ring, calls / 4);   // warm-up
    std::vector<double> all;
    for (int rep = 1; rep <= repeat; ++rep) {
        std::vector<double> ratios;
        for (int r = 1; r <= rounds; ++r) {
            Load la; la.start(); double a = run_real(g, calls); double pa = la.busy();
            Load lb; lb.start(); double b = run_ring(g, ring, calls); double pb = lb.busy();
            std::printf("round %d.%d A real ns/call=%.2f load=%.0f%%\n", rep, r, a, pa);
            std::printf("round %d.%d B ring ns/call=%.2f load=%.0f%%\n", rep, r, b, pb);
            ratios.push_back(a / b);
        }
        auto mm = std::minmax_element(ratios.begin(), ratios.end());
        std::printf("ratio median=%.2f min=%.2f max=%.2f (repeat %d, %d rounds, core %d)\n", median(ratios), *mm.first, *mm.second, rep, rounds, core);
        all.insert(all.end(), ratios.begin(), ratios.end());
    }
    double m = median(all);
    std::printf("verdict: %s (median real/ring %.2f over %zu rounds; kill below 2)\n", m < 2.0 ? "KILL" : "keep", m, all.size());
    return 0;
}
