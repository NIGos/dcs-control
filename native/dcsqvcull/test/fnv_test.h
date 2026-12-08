// Known answers for the FNV-1a 64 call sites that went through src/fnv.h (qvfnv::Fnv64). The expected values were
// captured from the old per-file copies (git 71d9e2f2) on these inputs before any of them was switched: 256 bytes 0..255,
// the 9 bytes "DcsQvCull", and no bytes. rt_measure.h's qtwalk and empty_skip.h's Sig keep the short offset they always
// used (qvfnv::kOffsetShort), so their answers differ from the standard ones.
#pragma once

#include <cstdint>


namespace fnvtest {

void Run() {
  uint8_t a[256];
  for (int i = 0; i < 256; ++i) a[i] = static_cast<uint8_t>(i);
  const uint8_t s[] = {'D', 'c', 's', 'Q', 'v', 'C', 'u', 'l', 'l'};
  const uint64_t seed = 0x1234567890abcdefull;
  constexpr uint64_t kA = 0x4242dc5249c33625ull, kS = 0x0b14f1d4e289c26aull, kEmpty = 0xcbf29ce484222325ull;
  constexpr uint64_t kSeeded = 0x523aaf74659b7c18ull, kShortA = 0x16d173bdfcdae583ull, kShortEmpty = 0x14650fb0739d0383ull;
  constexpr uint64_t kShortS = 0x1fa40a30d8fcb1acull;
  // The shared function itself, standard and chained.
  Check(qvfnv::Fnv64(a, 256) == kA && qvfnv::Fnv64(s, 9) == kS && qvfnv::Fnv64(a, 0) == kEmpty && qvfnv::Fnv64(s, 9, seed) == kSeeded &&
            qvfnv::Fnv64(a + 100, 156, qvfnv::Fnv64(a, 100)) == kA && qvfnv::Fnv64(a, 256, qvfnv::kOffsetShort) == kShortA,
        "fnv.h: Fnv64 known answers, chained over two buffers = over their concatenation");
  // Each switched call site, on the same inputs as the old copy it replaced.
  Check(reloc::Fnv(a, 256) == kA && reloc::Fnv(s, 9) == kS && reloc::Fnv(a, 0) == kEmpty, "fnv known answers: reloc.h Fnv");
  Check(::fixdepth::ckipd::ocpu::Fnv(a, 256) == kA && ::fixdepth::ckipd::ocpu::Fnv(s, 9) == kS && ::fixdepth::ckipd::ocpu::Fnv(a, 0) == kEmpty, "fnv known answers: ovl_cpu.h Fnv");
  Check(chainfast::Fnv64(a, 256) == kA && chainfast::Fnv64(s, 9) == kS && chainfast::Fnv64(a, 0) == kEmpty, "fnv known answers: chain_fast.h Fnv64");
  Check(audhk::Fnv(a, 256) == kA && audhk::Fnv(s, 9) == kS && audhk::Fnv(a, 0) == kEmpty, "fnv known answers: audio_hooks.h Fnv");
  Check(rtm::qtwalk::Fnv(a, 256) == kShortA && rtm::qtwalk::Fnv(s, 9) == kShortS && rtm::qtwalk::Fnv(a, 0) == kShortEmpty,
        "fnv known answers: rt_measure.h rtm::qtwalk::Fnv (the short offset it always used)");
#if DCSQV_DEV_RESEARCH  // focus_twin_math.h is compiled only in the research build (FocusTwin is shelved)
  Check(ftwin::Fnv1a(a, 256) == kA && ftwin::Fnv1a(s, 9, seed) == kSeeded && ftwin::Fnv1a(a, 0) == kEmpty && ftwin::Fnv1a(a + 100, 156, ftwin::Fnv1a(a, 100)) == kA,
        "fnv known answers: focus_twin_math.h Fnv1a (seeded and chained)");
#endif
  Check(shadowinst::Fnv64(a, 256) == kA && shadowinst::Fnv64(s, 9, seed) == kSeeded && shadowinst::Fnv64(a, 0) == kEmpty,
        "fnv known answers: shadow_inst.h Fnv64");
  Check(gbcount::Fnv(a, 256) == kA && gbcount::Fnv(s, 9, seed) == kSeeded && gbcount::Fnv(a, 0) == kEmpty, "fnv known answers: gb_count.h Fnv");
  Check(eskip::Sig(a, 256) == kShortA && eskip::Sig(s, 9, seed) == kSeeded && eskip::Sig(a, 0) == kShortEmpty,
        "fnv known answers: empty_skip.h Sig (the short offset it always used)");
}

}  // namespace fnvtest