// DCS Control: the soft edge of "Fast head-turn compensation" (docs/EDGE_LEAD.md) where Quad Views composes the picture itself: whole extra
// pixels at the left and right side of the picture handed to the runtime, painted by dcsvr_edge_rim_ps.hlsl. The picture's own
// pixels stay where they were, so it stays as sharp and as large. OFXR does the same with its composed picture
// (native/ofxr/source/include/xrfg/edge_rim.hpp and src/d3d12/edge_rim.hlsl): the two must look the same.
// Copied into Quad-Views-Foveated by scripts/build-quadviews.ps1; tested by tests/quadviews-composition and
// tests/quadviews-frame.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace dcsvr::rim {

struct Pixels {
    int32_t left{}, right{};
    int32_t Both() const { return left + right; }
};

// A picture's borders as tangents.
struct Borders {
    float left{}, right{}, up{}, down{};
};

// The pixels for `degrees` more at either side of a picture `width` pixels wide. None for a picture that already reaches
// beyond 80 degrees or whose borders are no borders.
inline Pixels Measure(const Borders& picture, int32_t width, double degrees) {
    const double left = picture.left, right = picture.right, more = degrees / 57.29577951308232;
    if (!(degrees > 0.0) || width <= 0 || !(right > left) || !std::isfinite(left) || !std::isfinite(right)) return {};
    const double low = std::atan(left) - more, high = std::atan(right) + more;
    if (low < -1.396 || high > 1.396) return {};
    const double pitch = (right - left) / width;
    return {(int32_t)std::lround((left - std::tan(low)) / pitch), (int32_t)std::lround((std::tan(high) - right) / pitch)};
}

// The borders with exactly these pixels more.
inline Borders Widened(const Borders& picture, int32_t width, const Pixels& rim) {
    const double pitch = ((double)picture.right - picture.left) / (std::max)(width, 1);
    return {(float)(picture.left - rim.left * pitch), (float)(picture.right + rim.right * pitch), picture.up, picture.down};
}

// dcsvr_edge_rim_ps.hlsl's cbuffer.
struct Constants {
    float picture[4], output[4];
    float size[2];
    uint32_t encoded, paint;
};
static_assert(sizeof(Constants) == 48);

// Paints both strips of one eye's picture: a small copy of the periphery first, then the strips from it.
class Painter {
  public:
    // vertex: draws one triangle over the viewport; clamp: linear, clamped. The picture lies in `target` from rim.left on.
    // encoded: the shader sees stored bytes, not light, through these views. False: nothing was painted.
    bool Paint(ID3D11Device* device, ID3D11DeviceContext* context, const void* code, size_t codeSize, ID3D11VertexShader* vertex,
               ID3D11SamplerState* clamp, ID3D11ShaderResourceView* periphery, ID3D11RenderTargetView* target, const Borders& picture,
               int32_t width, int32_t height, const Pixels& rim, bool encoded) {
        if (!Prepare(device, code, codeSize)) return false;
        const Borders wide = Widened(picture, width, rim);
        Constants constants{{picture.left, picture.right, picture.up, picture.down}, {wide.left, wide.right, wide.up, wide.down}, {Reduced, Reduced}, encoded, 0};
        ID3D11ShaderResourceView* sources[2] = {periphery, nullptr};
        ID3D11Buffer* buffer = m_constants.Get();
        context->VSSetShader(vertex, nullptr, 0);
        context->PSSetShader(m_shader.Get(), nullptr, 0);
        context->PSSetConstantBuffers(0, 1, &buffer);
        context->PSSetSamplers(0, 1, &clamp);
        context->PSSetShaderResources(0, 2, sources);
        context->UpdateSubresource(buffer, 0, nullptr, &constants, 0, 0);
        Draw(context, m_reducedRtv.Get(), 0, Reduced, Reduced);

        constants.size[0] = (float)(width + rim.Both());
        constants.size[1] = (float)height;
        constants.paint = 1;
        context->UpdateSubresource(buffer, 0, nullptr, &constants, 0, 0);
        context->OMSetRenderTargets(1, &target, nullptr);
        sources[1] = m_reducedSrv.Get();
        context->PSSetShaderResources(0, 2, sources);
        if (rim.left > 0) Draw(context, target, 0, rim.left, height);
        if (rim.right > 0) Draw(context, target, rim.left + width, rim.right, height);
        ID3D11ShaderResourceView* none[2] = {};
        context->PSSetShaderResources(0, 2, none);
        return true;
    }

  private:
    // The small copy's side. Its pixels are as wide as the blur's taps are apart (0.6 degrees on a Pimax Crystal Super).
    static constexpr int32_t Reduced = 160;

    static void Draw(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, int32_t x, int32_t width, int32_t height) {
        const D3D11_VIEWPORT viewport{(float)x, 0.f, (float)width, (float)height, 0.f, 1.f};
        context->OMSetRenderTargets(1, &target, nullptr);
        context->RSSetViewports(1, &viewport);
        context->Draw(3, 0);
    }
    bool Prepare(ID3D11Device* device, const void* code, size_t codeSize) {
        if (m_device.Get() == device) return m_ready;
        *this = {};
        m_device = device;
        const CD3D11_BUFFER_DESC buffer(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
        const CD3D11_TEXTURE2D_DESC texture(DXGI_FORMAT_R16G16B16A16_FLOAT, Reduced, Reduced, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> reduced;
        m_ready = SUCCEEDED(device->CreatePixelShader(code, codeSize, nullptr, &m_shader)) && SUCCEEDED(device->CreateBuffer(&buffer, nullptr, &m_constants)) &&
                  SUCCEEDED(device->CreateTexture2D(&texture, nullptr, &reduced)) &&
                  SUCCEEDED(device->CreateRenderTargetView(reduced.Get(), nullptr, &m_reducedRtv)) &&
                  SUCCEEDED(device->CreateShaderResourceView(reduced.Get(), nullptr, &m_reducedSrv));
        return m_ready;
    }

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_shader;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_constants;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_reducedRtv;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_reducedSrv;
    bool m_ready{false};
};

} // namespace dcsvr::rim
