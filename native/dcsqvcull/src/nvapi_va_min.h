// Minimal NVAPI declarations for reading a D3D11 buffer's GPU virtual address (vb_pin.h: the billboard VB pinned at
// creation). Ids from NVIDIA's public NVAPI SDK (github.com/NVIDIA/nvapi, nvapi_interface.h, main branch read
// 2026-12-08): NvAPI_Initialize 0x0150e828, NvAPI_D3D11_GetResourceHandle 0x09d52986,
// NvAPI_D3D11_GetResourceGPUVirtualAddress 0x1819b423; signatures as in nvapi.h (NVDX_ObjectHandle is an opaque
// pointer-sized handle, NvAPI_Status an int, 0 = NVAPI_OK, -3 = NVAPI_NO_IMPLEMENTATION). Only what vb_pin.h calls is
// here, in the style of nvapi_vrs_min.h. Entry points are reached through nvapi64.dll's nvapi_QueryInterface;
// nvapi64.lib is never linked. Nothing here creates an NVAPI object or touches driver settings: both calls are
// queries on a resource that already exists. Whether the driver answers (and whether the address is the one the
// GPU fetches from) is checked on the hardware by test/vb_pin_hw_test.h (QV_VBPIN_HW=1).
//
// SPDX-FileCopyrightText: Copyright (c) 2019-2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
// SPDX-License-Identifier: MIT
//
// Permission is hereby granted, free of charge, to any person obtaining a
// copy of this software and associated documentation files (the "Software"),
// to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
// THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
// DEALINGS IN THE SOFTWARE.
#pragma once

#include <d3d11.h>
#include <stdint.h>

namespace nvva {

// nvapi_interface.h (an enum rather than constexpr constants: tools/src_scan.py lists those as DCS locations).
enum InterfaceId : uint32_t {
  kId_Initialize = 0x0150e828,
  kId_D3D11_GetResourceHandle = 0x09d52986,
  kId_D3D11_GetResourceGPUVirtualAddress = 0x1819b423,
};

enum Status : int { kOk = 0, kNoImplementation = -3 };

using Handle = void*;  // NVDX_ObjectHandle
using QueryFn = void*(__cdecl*)(uint32_t id);
using InitFn = int(__cdecl*)();
using GetHandleFn = int(__cdecl*)(ID3D11Device* dev, ID3D11Resource* res, Handle* out);
using GetVaFn = int(__cdecl*)(ID3D11Device* dev, Handle res, uint64_t* va);

}  // namespace nvva
