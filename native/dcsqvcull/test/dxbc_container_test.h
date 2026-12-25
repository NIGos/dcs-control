// DXBC containers (src\dxbc_container.h), offline: the checksum against the compiler's own, a container taken apart and
// built again byte for byte, and what is refused.
#pragma once

namespace dxbctest {

const char kHlsl[] = R"(
cbuffer C : register(b0) { float4 k[4]; };
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs(float3 p : POSITION, float2 uv : TEXCOORD0) { V o; o.pos = mul(float4(p, 1), float4x4(k[0], k[1], k[2], k[3])); o.uv = uv; return o; }
float4 ps(V i) : SV_Target { return k[0] * i.uv.xyxy; }
[numthreads(8, 1, 1)] void cs(uint3 t : SV_DispatchThreadID) {}
)";

void Run() {
  printf("\n-- DXBC containers --\n");
  const HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
  const auto compile = dll ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dll, "D3DCompile")) : nullptr;
  if (!compile) return Check(false, "dxbc: compiler");
  const struct {
    const char *entry, *target;
  } shaders[] = {{"vs", "vs_5_0"}, {"vs", "vs_4_0"}, {"ps", "ps_5_0"}, {"cs", "cs_5_0"}};
  bool sums = true, same = true, refused = true;
  for (const auto& s : shaders) {
    ID3DBlob *code = nullptr, *err = nullptr;
    compile(kHlsl, sizeof(kHlsl) - 1, "dxbc", nullptr, nullptr, s.entry, s.target, 0, 0, &code, &err);
    if (err) err->Release();
    if (!code) {
      sums = same = refused = false;
      continue;
    }
    const uint8_t* const p = static_cast<const uint8_t*>(code->GetBufferPointer());
    std::vector<uint8_t> b(p, p + code->GetBufferSize());
    code->Release();
    std::vector<uint8_t> bad = b;
    bad[bad.size() - 9] ^= 0x40;
    sums = sums && pep::ChecksumOk(b.data(), b.size()) && !pep::ChecksumOk(bad.data(), bad.size());
    std::vector<pep::Chunk> at;
    std::vector<pep::ChunkData> data;
    same = same && pep::ParseContainer(b.data(), b.size(), at) && at.size() >= 3;
    for (const pep::Chunk& c : at) {
      pep::ChunkData d;
      d.fourcc = c.fourcc;
      d.data.assign(b.data() + c.off, b.data() + c.off + c.size);
      data.push_back(d);
    }
    same = same && pep::BuildContainer(data) == b;
    std::vector<pep::Chunk> none;
    refused = refused && !pep::ParseContainer(b.data(), b.size() - 1, none) && !pep::ParseContainer(b.data(), 20, none);
  }
  Check(sums, "dxbc: the checksum equals the compiler's on four shaders and notices a changed byte");
  Check(same, "dxbc: a container taken apart and built again is the same byte for byte");
  Check(refused, "dxbc: a container cut short is refused");
}

}  // namespace dxbctest
