/* Vtable slot indices of ID3D11DeviceContext1, taken from the SDK's C
   interface definitions so they never have to be hard-coded. */
#define CINTERFACE
#define COBJMACROS
#include <stddef.h>
#include <d3d11_1.h>
#include <d3d11_4.h> /* R123: the whole ID3D11DeviceContext4 table (focus_twin.h copies it) */

#define SLOT(name) (int)(offsetof(ID3D11DeviceContext1Vtbl, name) / sizeof(void*))

int DcsQv_ContextSlot(const char* name) {
  static const struct {
    const char* n;
    int s;
  } table[] = {
      {"VSSetConstantBuffers", SLOT(VSSetConstantBuffers)},
      {"PSSetShaderResources", SLOT(PSSetShaderResources)},
      {"PSSetShader", SLOT(PSSetShader)},
      {"PSSetSamplers", SLOT(PSSetSamplers)},
      {"VSSetShader", SLOT(VSSetShader)},
      {"DrawIndexed", SLOT(DrawIndexed)},
      {"Draw", SLOT(Draw)},
      {"PSSetConstantBuffers", SLOT(PSSetConstantBuffers)},
      {"IASetInputLayout", SLOT(IASetInputLayout)},
      {"IASetVertexBuffers", SLOT(IASetVertexBuffers)},
      {"IASetIndexBuffer", SLOT(IASetIndexBuffer)},
      {"DrawIndexedInstanced", SLOT(DrawIndexedInstanced)},
      {"DrawInstanced", SLOT(DrawInstanced)},
      {"IASetPrimitiveTopology", SLOT(IASetPrimitiveTopology)},
      {"VSSetShaderResources", SLOT(VSSetShaderResources)},
      {"VSSetSamplers", SLOT(VSSetSamplers)},
      {"GSSetShaderResources", SLOT(GSSetShaderResources)},
      {"HSSetShaderResources", SLOT(HSSetShaderResources)},
      {"DSSetShaderResources", SLOT(DSSetShaderResources)},
      {"CSSetShaderResources", SLOT(CSSetShaderResources)},
      {"OMSetRenderTargets", SLOT(OMSetRenderTargets)},
      {"OMSetRenderTargetsAndUnorderedAccessViews", SLOT(OMSetRenderTargetsAndUnorderedAccessViews)},
      {"OMSetBlendState", SLOT(OMSetBlendState)},
      {"OMSetDepthStencilState", SLOT(OMSetDepthStencilState)},
      {"RSSetState", SLOT(RSSetState)},
      {"CSSetUnorderedAccessViews", SLOT(CSSetUnorderedAccessViews)},
      {"ExecuteCommandList", SLOT(ExecuteCommandList)},
      {"ClearState", SLOT(ClearState)},
      {"VSSetConstantBuffers1", SLOT(VSSetConstantBuffers1)},
      {"PSSetConstantBuffers1", SLOT(PSSetConstantBuffers1)},
      {"SwapDeviceContextState", SLOT(SwapDeviceContextState)},
      {"SOSetTargets", SLOT(SOSetTargets)},
      {"FinishCommandList", SLOT(FinishCommandList)},
      {"CopyResource", SLOT(CopyResource)},
      {"CopySubresourceRegion", SLOT(CopySubresourceRegion)},
      {"ResolveSubresource", SLOT(ResolveSubresource)},
      {"UpdateSubresource", SLOT(UpdateSubresource)},
      {"ClearRenderTargetView", SLOT(ClearRenderTargetView)},
      {"ClearDepthStencilView", SLOT(ClearDepthStencilView)},
      {"ClearUnorderedAccessViewUint", SLOT(ClearUnorderedAccessViewUint)},
      {"ClearUnorderedAccessViewFloat", SLOT(ClearUnorderedAccessViewFloat)},
      {"GenerateMips", SLOT(GenerateMips)},
      {"Dispatch", SLOT(Dispatch)},
      {"DispatchIndirect", SLOT(DispatchIndirect)},
      /* gpu_dedup.h (R26 11) */
      {"Map", SLOT(Map)},
      {"Unmap", SLOT(Unmap)},
      {"DrawIndexedInstancedIndirect", SLOT(DrawIndexedInstancedIndirect)},
      {"DrawInstancedIndirect", SLOT(DrawInstancedIndirect)},
      {"CopyStructureCount", SLOT(CopyStructureCount)},
      {"UpdateSubresource1", SLOT(UpdateSubresource1)},
      {"CopySubresourceRegion1", SLOT(CopySubresourceRegion1)},
      {"ClearView", SLOT(ClearView)},
      {"DiscardResource", SLOT(DiscardResource)},
      {"DiscardView", SLOT(DiscardView)},
      {"DiscardView1", SLOT(DiscardView1)},
      {"CSSetShader", SLOT(CSSetShader)},
      /* fixation_depth.h: the viewport set with the G-buffer's depth target */
      {"RSSetViewports", SLOT(RSSetViewports)},
      /* fixation_depth.h: far depth pre-overlay copy point (draw entries) */
      {"DrawAuto", SLOT(DrawAuto)},
      /* fixation_depth.h: d3d11 toggles the draw / copy / update entries on Flush (repaired after it) */
      {"Flush", SLOT(Flush)},
      /* fixation_depth.h: GetData flushes (d3d11 toggles the same entries; repaired after it) */
      {"GetData", SLOT(GetData)},
      /* fixation_depth.h: further re-arm points of the in-pass arms (not toggled by d3d11) */
      {"Begin", SLOT(Begin)},
      {"End", SLOT(End)},
      {"GSSetShader", SLOT(GSSetShader)},
      /* fixation_depth.h (R32 4.5): more overlay-pass toggle points, none of them among d3d11's 22 toggled entries */
      {"RSSetScissorRects", SLOT(RSSetScissorRects)},
      {"GSSetConstantBuffers", SLOT(GSSetConstantBuffers)},
      {"GSSetSamplers", SLOT(GSSetSamplers)},
      {"GSSetConstantBuffers1", SLOT(GSSetConstantBuffers1)},
      /* focus_twin.h (R123): every other state setter it tracks or watches during its terrain windows */
      {"HSSetShader", SLOT(HSSetShader)},
      {"DSSetShader", SLOT(DSSetShader)},
      {"HSSetConstantBuffers", SLOT(HSSetConstantBuffers)},
      {"DSSetConstantBuffers", SLOT(DSSetConstantBuffers)},
      {"CSSetConstantBuffers", SLOT(CSSetConstantBuffers)},
      {"HSSetSamplers", SLOT(HSSetSamplers)},
      {"DSSetSamplers", SLOT(DSSetSamplers)},
      {"CSSetSamplers", SLOT(CSSetSamplers)},
      {"SetPredication", SLOT(SetPredication)},
  };
  for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
    const char* a = table[i].n;
    const char* b = name;
    while (*a && *a == *b) ++a, ++b;
    if (*a == 0 && *b == 0) return table[i].s;
  }
  return -1;
}

/* R123: the number of entries of an ID3D11DeviceContext4 table (focus_twin.h's copy of the immediate context's). */
int DcsQv_ContextSlotCount(void) { return (int)(sizeof(ID3D11DeviceContext4Vtbl) / sizeof(void*)); }

/* Vtable slot indices of ID3D11Device (chain_fast.h, R34: CreateComputeShader). */
int DcsQv_DeviceSlot(const char* name) {
  static const struct {
    const char* n;
    int s;
  } table[] = {
      {"CreateComputeShader", (int)(offsetof(ID3D11DeviceVtbl, CreateComputeShader) / sizeof(void*))},
      {"CreateBuffer", (int)(offsetof(ID3D11DeviceVtbl, CreateBuffer) / sizeof(void*))},
      /* early_shaders.h (0.7): the census's creation record */
      {"CreateVertexShader", (int)(offsetof(ID3D11DeviceVtbl, CreateVertexShader) / sizeof(void*))},
      {"CreatePixelShader", (int)(offsetof(ID3D11DeviceVtbl, CreatePixelShader) / sizeof(void*))},
      {"CreateGeometryShader", (int)(offsetof(ID3D11DeviceVtbl, CreateGeometryShader) / sizeof(void*))},
      /* shcat_capture.h ([Diag] ShaderCatalog): tessellation stages */
      {"CreateHullShader", (int)(offsetof(ID3D11DeviceVtbl, CreateHullShader) / sizeof(void*))},
      {"CreateDomainShader", (int)(offsetof(ID3D11DeviceVtbl, CreateDomainShader) / sizeof(void*))},
  };
  for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
    const char* a = table[i].n;
    const char* b = name;
    while (*a && *a == *b) ++a, ++b;
    if (*a == 0 && *b == 0) return table[i].s;
  }
  return -1;
}
