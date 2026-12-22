#![allow(non_snake_case)]

use std::ffi::c_void;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::PathBuf;
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicI64, AtomicU64, AtomicU8, Ordering};
use std::sync::Mutex;

mod zlib_opt;

#[repr(C)]
#[derive(Default)]
struct GuardFailure {
    kind: u32,
    thread: u32,
    error: u32,
}

extern "C" {
    fn DcsCpuOpt_WriteGuardedPatch(target: *mut u8, bytes: *const u8, len: usize,
        expected_at: *const u8, expected: *const u8, expected_len: usize, failure: *mut GuardFailure) -> i32;
    fn DcsCpuOpt_AllocNearPatch(target: *const u8, len: usize) -> *mut u8;
}

unsafe fn write_guarded_patch<const N: usize, const M: usize>(
    target: *mut u8, bytes: &[u8; N], expected_at: *const u8, expected: &[u8; M],
) -> Result<(), String> {
    if !DLL_PINNED.load(Ordering::Acquire) {
        return Err("CPU optimization DLL was not pinned".into());
    }
    let mut failure = GuardFailure::default();
    if DcsCpuOpt_WriteGuardedPatch(target, bytes.as_ptr(), N, expected_at, expected.as_ptr(), M, &mut failure) != 0 {
        return Ok(());
    }
    Err(refusal_text(failure.kind, failure.thread, failure.error))
}

// A guarded patch's refusal as DcsCpuOpt.log writes it: the thread and the status only where they mean something (the
// thread walk and suspension: both; a thread inside the patch: its thread; the page protection: its status).
fn refusal_text(kind: u32, thread: u32, error: u32) -> String {
    let reason = match kind {
        1 => "thread walk failed",
        2 => "thread walk exceeded capacity",
        3 => "thread ID unavailable",
        4 => "thread suspension failed",
        5 => "thread context unavailable",
        6 => "instruction pointer inside patch",
        7 => "expected bytes changed",
        8 => "page protection change failed",
        9 => "another code write did not end in time",
        _ => "reason unavailable",
    };
    match kind {
        1..=5 => format!("{reason}, thread_id={thread}, status=0x{error:08x}"),
        6 => format!("{reason}, thread_id={thread}"),
        8 | 9 => format!("{reason}, status=0x{error:08x}"),
        _ => reason.to_string(),
    }
}

// Expected first 15 bytes of ed_sound.dll!SND_process (first read on DCS 2.9.31.29434; the content gate in install_sound
// hashes the whole function, these bytes included):
// 0x180004980: MOV [RSP+0x08], RBX  (48 89 5c 24 08)
// 0x180004985: MOV [RSP+0x10], RBP  (48 89 6c 24 10)
// 0x18000498a: MOV [RSP+0x18], RSI  (48 89 74 24 18)
const EXPECTED_SND_PROCESS_PROLOGUE: [u8; 15] = [
    0x48, 0x89, 0x5c, 0x24, 0x08,
    0x48, 0x89, 0x6c, 0x24, 0x10,
    0x48, 0x89, 0x74, 0x24, 0x18,
];

// Expected first 15 bytes of ed_sound.dll!FUN_180008d40 (RVA 0x8d40)
// 0x180008d40: MOV [RSP+0x08], RBX       (48 89 5c 24 08)
// 0x180008d45: PUSH RDI                  (57)
// 0x180008d46: SUB RSP, 0x50             (48 83 ec 50)
// 0x180008d4a: MOVAPS [RSP+0x40], XMM6   (0f 29 74 24 40)
const EXPECTED_UPDATE_SRC_PROLOGUE: [u8; 15] = [
    0x48, 0x89, 0x5c, 0x24, 0x08,
    0x57,
    0x48, 0x83, 0xec, 0x50,
    0x0f, 0x29, 0x74, 0x24, 0x40,
];

// Context struct layout (verified from SND_process in DCS 2.9.31.29434; the same RVAs and layout on 2.9.32.30490 and 2.9.33.31054)
const CTX_STRIDE: usize = 0x388;
const CTX_LISTENER_X: usize = 0x08;       // f64
const CTX_LISTENER_Z: usize = 0x18;       // f64
const CTX_LIST_OFF: usize = 0xb0;         // doubly-linked list head of sources
const CTX_IS_2D: usize = 0xe0;            // u8: non-zero for 2D contexts

// Source struct offsets (verified from FUN_180008d40 / FUN_180007de0 / SND_process)
const SRC_CTX_PTR: usize = 0x00;          // *const u8
const SRC_QTREE_ITEM: usize = 0x18;       // *const u8
const SRC_HOST_LINK: usize = 0x50;        // *const u8
const SRC_WORLD_X: usize = 0x68;          // f64
const SRC_WORLD_Z: usize = 0x78;          // f64
const SRC_MAX_RADIUS: usize = 0x148;      // f32
const SRC_LAST_FRAME: usize = 0x1b8;      // i32
const SRC_ACTIVE_FLAG: usize = 0x1bc;     // i32
const SRC_VOICE_PTR: usize = 0x1f0;       // *const u8

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct ResolvedAddrs {
    update_source: usize,
    frame_counter: usize,
    snd_state: Option<usize>,
    ctx_count: Option<usize>,
    ctx_array: Option<usize>,
    active_voices: Option<usize>,
    sorted_voices: Option<usize>,
}

/// Read `OptionalHeader.SizeOfImage` from a mapped PE64 image.
unsafe fn pe_image_size(base: usize) -> Option<usize> {
    let dos_magic = ptr::read_unaligned(base as *const u16);
    if dos_magic != 0x5A4D {
        return None;
    }
    let e_lfanew = ptr::read_unaligned((base + 0x3c) as *const i32);
    if e_lfanew <= 0 || e_lfanew > 0x1000 {
        return None;
    }
    let pe_hdr = base + e_lfanew as usize;
    let pe_sig = ptr::read_unaligned(pe_hdr as *const u32);
    if pe_sig != 0x0000_4550 {
        return None;
    }
    let size_of_image = ptr::read_unaligned((pe_hdr + 0x50) as *const u32) as usize;
    if !(0x10000..=0x1000_0000).contains(&size_of_image) {
        return None;
    }
    Some(size_of_image)
}

// The layout-sensitive hooks use offsets inside DCS objects. A matching instruction sequence alone does not establish
// those layouts on another build: the sound, terrain and route hooks take the content gates below (and the identities
// of the builds they were first proven on).
unsafe fn verified_image_size(base: usize, timestamp: u32, size: usize) -> Option<usize> {
    verified_image_size_of(base, &[(timestamp, size)])
}

/// The image's size when its PE identity (timestamp, SizeOfImage) is one of `builds`.
unsafe fn verified_image_size_of(base: usize, builds: &[(u32, usize)]) -> Option<usize> {
    let actual_size = pe_image_size(base)?;
    let pe = base + ptr::read_unaligned((base + 0x3c) as *const u32) as usize;
    let actual_timestamp = ptr::read_unaligned((pe + 8) as *const u32);
    builds.iter().any(|&(t, s)| actual_timestamp == t && actual_size == s).then_some(actual_size)
}

// ed_sound.dll builds the sound hooks were first proven on (by identity, as shipped in 0.7.5): DCS 2.9.32.30490
// (0x6ae7205a) and DCS 2.9.33.31054 (0x6b127b3f), a rebuild of 2.9.32's ed_sound: the same image size, SND_process and
// FUN_180008d40 at the same RVAs with the same prologues, and every global the SND_process scan resolves at 2.9.32's
// RVA (checked offline 2026-12-10, read-only). They keep that proof when the content gate (verify_sound_code) does not
// pass; any other build needs the content gate.
const ED_SOUND_BUILDS: [(u32, usize, &str); 2] =
    [(0x6ae7205a, 0xd0c4000, "build_2.9.32"), (0x6b127b3f, 0xd0c4000, "build_2.9.33")];

/// The name of the listed ed_sound.dll build the image at `base` is, if any.
unsafe fn ed_sound_listed_build(base: usize) -> Option<&'static str> {
    let builds: Vec<(u32, usize)> = ED_SOUND_BUILDS.iter().map(|&(t, s, _)| (t, s)).collect();
    verified_image_size_of(base, &builds)?;
    let pe = base + ptr::read_unaligned((base + 0x3c) as *const u32) as usize;
    let stamp = ptr::read_unaligned((pe + 8) as *const u32);
    ED_SOUND_BUILDS.iter().find(|b| b.0 == stamp).map(|b| b.2)
}

// The DCS 2.9.32.30490 Steam identity (TimeDateStamp, SizeOfImage) the terrain and route hooks were first proven on.
const EDTERRAIN4_2932: (u32, usize) = (0x6ae721cb, 0x14c2000);
const TRANSPORT_2932: (u32, usize) = (0x6afebf8b, 0x367000);

#[inline]
fn in_image(addr: usize, base: usize, image_size: usize) -> bool {
    addr >= base && addr < base.saturating_add(image_size)
}

#[inline]
unsafe fn read_rip_rel32(next_ip: usize, disp_ptr: *const u8) -> usize {
    let disp = ptr::read_unaligned(disp_ptr as *const i32) as isize;
    (next_ip as isize).wrapping_add(disp) as usize
}

/// Dynamically resolve `update_source` and engine globals by scanning `SND_process`.
/// Avoids hardcoding RVAs so the hook survives DCS patches when code layout shifts.
unsafe fn resolve_from_snd_process(
    base: usize,
    image_size: usize,
    snd_process: usize,
) -> Result<ResolvedAddrs, String> {
    if !in_image(snd_process, base, image_size) {
        return Err(format!("SND_process 0x{:x} outside image", snd_process));
    }
    let max_scan = (base + image_size).saturating_sub(snd_process).min(0x400);
    if max_scan < 0x100 {
        return Err("SND_process scan range too small".to_string());
    }
    let code = std::slice::from_raw_parts(snd_process as *const u8, max_scan);

    // 1. Resolve update_source (FUN_180008d40):
    //    Preferred: exact 0xb0 loop callsite `lea rcx,[rbx-8]; mov rbx,[rbx]; call rel32`
    //    (48 8d 4b f8 48 8b 1b e8 <rel32>) whose target matches EXPECTED_UPDATE_SRC_PROLOGUE.
    let mut update_source: Option<usize> = None;
    for i in 0..code.len().saturating_sub(12) {
        if code[i..i + 8] == [0x48, 0x8d, 0x4b, 0xf8, 0x48, 0x8b, 0x1b, 0xe8] {
            let target = read_rip_rel32(snd_process + i + 12, code.as_ptr().add(i + 8));
            if in_image(target, base, image_size)
                && target + 15 <= base + image_size
                && std::slice::from_raw_parts(target as *const u8, 15) == EXPECTED_UPDATE_SRC_PROLOGUE
            {
                update_source = Some(target);
                break;
            }
        }
    }
    //    Fallback: any direct E8 rel32 call inside SND_process whose target starts with
    //    EXPECTED_UPDATE_SRC_PROLOGUE (resilient to register reallocation in SND_process).
    if update_source.is_none() {
        for i in 0..code.len().saturating_sub(5) {
            if code[i] == 0xe8 {
                let target = read_rip_rel32(snd_process + i + 5, code.as_ptr().add(i + 1));
                if in_image(target, base, image_size)
                    && target + 15 <= base + image_size
                    && std::slice::from_raw_parts(target as *const u8, 15) == EXPECTED_UPDATE_SRC_PROLOGUE
                {
                    update_source = Some(target);
                    break;
                }
            }
        }
    }
    let update_source = update_source
        .ok_or_else(|| "could not resolve update_source call target from SND_process".to_string())?;

    // 2. Resolve frame_counter: `inc dword ptr [rip+disp32]` (ff 05 <disp32>)
    let mut frame_counter: Option<(usize, usize)> = None;
    for i in 0..code.len().min(0x300).saturating_sub(6) {
        if code[i] == 0xff && code[i + 1] == 0x05 {
            let addr = read_rip_rel32(snd_process + i + 6, code.as_ptr().add(i + 2));
            if in_image(addr, base, image_size) {
                frame_counter = Some((i, addr));
                break;
            }
        }
    }
    let (fc_off, frame_counter) = frame_counter
        .ok_or_else(|| "could not resolve frame_counter (ff 05) from SND_process".to_string())?;

    // 3. Optional telemetry globals (used only for stats logging; never block hooking).
    //    snd_state: `cmp dword ptr [rip+disp32], 1` (83 3d <disp32> 01) near top of SND_process.
    let mut snd_state = None;
    for i in 0..code.len().min(0x80).saturating_sub(7) {
        if code[i] == 0x83 && code[i + 1] == 0x3d && code[i + 6] == 0x01 {
            let addr = read_rip_rel32(snd_process + i + 7, code.as_ptr().add(i + 2));
            if in_image(addr, base, image_size) {
                snd_state = Some(addr);
                break;
            }
        }
    }

    //    ctx_count: `mov eax, dword ptr [rip+disp32]; test eax, eax` (8b 05 <disp32> 85 c0)
    let mut ctx_count = None;
    for i in 0..code.len().min(0x120).saturating_sub(8) {
        if code[i] == 0x8b && code[i + 1] == 0x05 && code[i + 6] == 0x85 && code[i + 7] == 0xc0 {
            let addr = read_rip_rel32(snd_process + i + 6, code.as_ptr().add(i + 2));
            if in_image(addr, base, image_size) {
                ctx_count = Some(addr);
                break;
            }
        }
    }

    //    ctx_array: `lea r13, [rip+disp32]` (4c 8d 2d <disp32>) near top of SND_process
    let mut ctx_array = None;
    for i in 0..code.len().min(0x100).saturating_sub(7) {
        if code[i] == 0x4c && code[i + 1] == 0x8d && code[i + 2] == 0x2d {
            let addr = read_rip_rel32(snd_process + i + 7, code.as_ptr().add(i + 3));
            if in_image(addr, base, image_size) {
                ctx_array = Some(addr);
                break;
            }
        }
    }

    //    sorted_voices: `mov [rip+disp32], eax` (89 05 <disp32>) immediately after frame_counter inc
    let mut sorted_voices = None;
    let sv_end = (fc_off + 24).min(code.len().saturating_sub(6));
    for i in (fc_off + 6)..sv_end {
        if code[i] == 0x89 && code[i + 1] == 0x05 {
            let addr = read_rip_rel32(snd_process + i + 6, code.as_ptr().add(i + 2));
            if in_image(addr, base, image_size) {
                sorted_voices = Some(addr);
                break;
            }
        }
    }

    //    active_voices: `cmp [rip+disp32], esi` (39 35 <disp32>) shortly after sorted_voices
    let mut active_voices = None;
    let av_end = (fc_off + 40).min(code.len().saturating_sub(6));
    for i in (fc_off + 6)..av_end {
        if code[i] == 0x39 && code[i + 1] == 0x35 {
            let addr = read_rip_rel32(snd_process + i + 6, code.as_ptr().add(i + 2));
            if in_image(addr, base, image_size) {
                active_voices = Some(addr);
                break;
            }
        }
    }

    Ok(ResolvedAddrs {
        update_source,
        frame_counter,
        snd_state,
        ctx_count,
        ctx_array,
        active_voices,
        sorted_voices,
    })
}

// Expected 38-byte frame-sync spin loop in Visualizer.dll (RVA 0xba8c0..0xba8e6 in 2.9.31.29434, 0xbac30 in 2.9.32.30490):
//   cmp byte ptr [rbx], dil; je +0x21; mov rcx, [rbp+0x38]; test rcx, rcx; je +0x08;
//   mov rax, [rcx]; call [rax+0x10]; jmp +0x06; pause x4; mov eax, [rbx+0x4]; nop;
//   cmp esi, eax; jae -0x26
const EXPECTED_VIS_SPIN_LOOP: [u8; 38] = [
    0x40, 0x38, 0x3b, 0x74, 0x21,
    0x48, 0x8b, 0x4d, 0x38,
    0x48, 0x85, 0xc9, 0x74, 0x08,
    0x48, 0x8b, 0x01, 0xff, 0x50, 0x10, 0xeb, 0x06,
    0xf3, 0x90, 0xf3, 0x90, 0xf3, 0x90, 0xf3, 0x90,
    0x8b, 0x43, 0x04, 0x90, 0x3b, 0xf0, 0x73, 0xda,
];

/// Check CPUID Fn8000_0001_ECX[29] for AMD user-mode MONITORX / MWAITX support.
fn cpu_supports_monitorx() -> bool {
    #[cfg(target_arch = "x86_64")]
    {
        let max_ext = std::arch::x86_64::__cpuid(0x8000_0000).eax;
        if max_ext < 0x8000_0001 {
            return false;
        }
        (std::arch::x86_64::__cpuid(0x8000_0001).ecx & (1 << 29)) != 0
    }
    #[cfg(not(target_arch = "x86_64"))]
    {
        false
    }
}

/// Scan a mapped PE image's executable `.text` range (first section) for `EXPECTED_VIS_SPIN_LOOP`.
/// Returns `Ok(addr)` only when there is a single unique match.
unsafe fn find_visualizer_spin_loop(base: usize, image_size: usize) -> Result<usize, String> {
    let e_lfanew = ptr::read_unaligned((base + 0x3c) as *const i32) as usize;
    let pe_hdr = base + e_lfanew;
    let num_sections = ptr::read_unaligned((pe_hdr + 6) as *const u16) as usize;
    let opt_hdr_size = ptr::read_unaligned((pe_hdr + 20) as *const u16) as usize;
    let first_sec = pe_hdr + 24 + opt_hdr_size;

    let mut found: Option<usize> = None;
    for s in 0..num_sections.min(32) {
        let sec = first_sec + s * 40;
        let virt_size = ptr::read_unaligned((sec + 8) as *const u32) as usize;
        let virt_addr = ptr::read_unaligned((sec + 12) as *const u32) as usize;
        let chars = ptr::read_unaligned((sec + 36) as *const u32);
        // IMAGE_SCN_MEM_EXECUTE (0x20000000)
        if (chars & 0x2000_0000) == 0 || virt_size < EXPECTED_VIS_SPIN_LOOP.len() {
            continue;
        }
        let end = virt_addr.saturating_add(virt_size).min(image_size);
        if end <= virt_addr + EXPECTED_VIS_SPIN_LOOP.len() {
            continue;
        }
        let slice = std::slice::from_raw_parts((base + virt_addr) as *const u8, end - virt_addr);
        for (i, win) in slice.windows(EXPECTED_VIS_SPIN_LOOP.len()).enumerate() {
            if win == EXPECTED_VIS_SPIN_LOOP {
                let addr = base + virt_addr + i;
                if found.is_some() {
                    return Err("multiple Visualizer.dll spin loop matches".to_string());
                }
                found = Some(addr);
            }
        }
    }
    found.ok_or_else(|| "Visualizer.dll spin loop pattern not found".to_string())
}

// Only the first three PAUSE instructions can be replaced. The original callback returns to 20,
// where a jump lands on the fourth PAUSE at 28. Neither address is inside the patch.
const VIS_PAUSE_OFFSET: usize = 22;
const VIS_RESUME_OFFSET: usize = 30;

fn build_mwaitx_pacer_stub(resume_addr: u64, timeout_cycles: u32) -> [u8; 56] {
    let mut code = [0u8; 56];
    let [t0, t1, t2, t3] = timeout_cycles.to_le_bytes();
    let body: [u8; 48] = [
        0x51, 0x52, 0x53, // preserve RCX, RDX and RBX; the stock continuation reloads EAX
        0x48, 0x8d, 0x43, 0x04, 0x31, 0xc9, 0x31, 0xd2, 0x0f, 0x01, 0xfa, // monitor [rbx+4]
        0x40, 0x38, 0x3b, 0x74, 0x14, // cmp byte [rbx], dil; je restore
        0x3b, 0x73, 0x04, 0x72, 0x0f, // cmp esi,[rbx+4]; jb restore
        0x31, 0xc0, 0xb9, 0x02, 0x00, 0x00, 0x00, 0xbb, t0, t1, t2, t3, // C1 with timeout
        0x0f, 0x01, 0xfb, // mwaitx
        0x5b, 0x5a, 0x59, // restore RBX, RDX and RCX
        0xff, 0x25, 0, 0, 0, 0, // jmp [rip], to the untouched stock counter check
    ];
    code[..body.len()].copy_from_slice(&body);
    code[body.len()..].copy_from_slice(&resume_addr.to_le_bytes());
    code
}

fn pacer_jump(site: usize, stub: usize) -> Option<[u8; 6]> {
    let displacement = i32::try_from(stub as i64 - (site as i64 + 5)).ok()?;
    let [b0, b1, b2, b3] = displacement.to_le_bytes();
    Some([0xe9, b0, b1, b2, b3, 0x90])
}

unsafe fn patch_vis_pacer(target: *mut u8, timeout_cycles: u32) -> Result<(), String> {
    let site = target.add(VIS_PAUSE_OFFSET);
    let resume = target.add(VIS_RESUME_OFFSET) as usize as u64;
    let code = build_mwaitx_pacer_stub(resume, timeout_cycles);
    let stub = DcsCpuOpt_AllocNearPatch(site, code.len());
    if stub.is_null() {
        return Err("no nearby executable allocation for Visualizer.dll".to_string());
    }
    let Some(patch) = pacer_jump(site as usize, stub as usize) else {
        VirtualFree(stub as *mut c_void, 0, MEM_RELEASE);
        return Err("Visualizer.dll wait stub is outside rel32 reach".to_string());
    };
    ptr::copy_nonoverlapping(code.as_ptr(), stub, code.len());
    FlushInstructionCache(GetCurrentProcess(), stub as *const c_void, code.len());
    if let Err(reason) = write_guarded_patch(site, &patch, target, &EXPECTED_VIS_SPIN_LOOP) {
        VirtualFree(stub as *mut c_void, 0, MEM_RELEASE);
        return Err(format!("guarded Visualizer.dll patch refused: {reason}"));
    }
    Ok(())
}

// ============================================================================
// Content gates for the two hooks that replace a DCS function (terrain lookup, ground routes)
// ============================================================================
//
// Both hooks run our own code instead of a DCS function, so what has to hold is that the function is the one the
// replacement was proven against, not that the DLL carries a known PE stamp. The gate (artifacts plan
// update-robust §2):
//   - finds the function by its signature, unique in the code sections (two matches refuse);
//   - takes its extent from .pdata: the RUNTIME_FUNCTION that starts there plus every entry chained to it, contiguous;
//   - hashes that extent with FNV-1a 64, the rel32 and RIP displacements zeroed: a relink that only moves constants,
//     globals or callees keeps the hash, any other changed byte (field offset, stride, branch, opcode) refuses;
//   - checks what every zeroed displacement points at (constant values, scratch globals, the sqrt import, the
//     set-insert callee and that callee's own hash).
// The PE stamp grants nothing on its own. The one exception is the exact 2.9.32.30490 identity of each DLL, the build
// the original proof was made on (identity + signature, as shipped in 0.7.5): it still accepts there when the content
// check does not, and the log says which proof was used. The hashes and masks below were taken on DCS 2.9.33.31054
// (Transport.dll 0x6b16b25b, edterrain4.dll 0x6b127b60) with a disassembler, read only; tools: capstone, pefile.

#[derive(Clone, Copy)]
struct FnGate {
    /// Extent from .pdata (chained entries merged), bytes.
    len: usize,
    /// FNV-1a 64 of the extent with the 4 bytes at every mask zeroed.
    hash: u64,
    /// Offsets of rel32 / RIP disp32 fields, from the function start.
    masks: &'static [u16],
}

fn masked_fnv(code: &[u8], masks: &[u16]) -> u64 {
    let mut h: u64 = 0xcbf2_9ce4_8422_2325;
    for (i, &b) in code.iter().enumerate() {
        let masked = masks.iter().any(|&m| i >= m as usize && i < m as usize + 4);
        h ^= if masked { 0 } else { b as u64 };
        h = h.wrapping_mul(0x0000_0100_0000_01b3);
    }
    h
}

const SCN_EXEC: u32 = 0x2000_0000;
const SCN_WRITE: u32 = 0x8000_0000;

#[derive(Clone, Copy, Debug)]
struct PeSection {
    va: usize,
    size: usize,
    chars: u32,
}

/// Section headers of a mapped PE image, clipped to the image.
unsafe fn pe_sections(base: usize, image_size: usize) -> Vec<PeSection> {
    let pe_hdr = base + ptr::read_unaligned((base + 0x3c) as *const i32) as usize;
    let num = ptr::read_unaligned((pe_hdr + 6) as *const u16) as usize;
    let opt_size = ptr::read_unaligned((pe_hdr + 20) as *const u16) as usize;
    let first = pe_hdr + 24 + opt_size;
    let mut out = Vec::new();
    for s in 0..num.min(96) {
        let sh = first + s * 40;
        let size = ptr::read_unaligned((sh + 8) as *const u32) as usize;
        let va = ptr::read_unaligned((sh + 12) as *const u32) as usize;
        let chars = ptr::read_unaligned((sh + 36) as *const u32);
        if va < image_size && size > 0 {
            out.push(PeSection { va, size: size.min(image_size - va), chars });
        }
    }
    out
}

fn section_at(secs: &[PeSection], rva: usize) -> Option<PeSection> {
    secs.iter().copied().find(|s| rva >= s.va && rva < s.va + s.size)
}

/// (rva, size) of data directory `index` of a mapped PE32+ image, inside the image.
unsafe fn data_directory(base: usize, image_size: usize, index: usize) -> Option<(usize, usize)> {
    let opt = base + ptr::read_unaligned((base + 0x3c) as *const i32) as usize + 24;
    if ptr::read_unaligned(opt as *const u16) != 0x20b {
        return None;
    }
    let count = ptr::read_unaligned((opt + 108) as *const u32) as usize;
    if index >= count {
        return None;
    }
    let rva = ptr::read_unaligned((opt + 112 + index * 8) as *const u32) as usize;
    let size = ptr::read_unaligned((opt + 116 + index * 8) as *const u32) as usize;
    (rva != 0 && size != 0 && rva.checked_add(size)? <= image_size).then_some((rva, size))
}

/// Begin RVA of the RUNTIME_FUNCTION at the root of an entry's unwind chain (the entry's own begin when it is not
/// chained).
unsafe fn unwind_chain_root(base: usize, image_size: usize, begin: u32, unwind: u32) -> Option<u32> {
    let (mut b, mut u) = (begin, unwind as usize);
    for _ in 0..8 {
        if u.checked_add(4)? > image_size {
            return None;
        }
        let flags = ptr::read((base + u) as *const u8) >> 3;
        let codes = ptr::read((base + u + 2) as *const u8) as usize;
        if flags & 0x4 == 0 {
            return Some(b);
        }
        let next = u + 4 + ((codes + 1) & !1) * 2;
        if next + 12 > image_size {
            return None;
        }
        b = ptr::read_unaligned((base + next) as *const u32);
        u = ptr::read_unaligned((base + next + 8) as *const u32) as usize;
    }
    None
}

/// Length of the function starting at `fn_rva`: its RUNTIME_FUNCTION plus every entry chained to it, which must be
/// contiguous. None without an entry or with a gap.
unsafe fn function_extent(base: usize, image_size: usize, fn_rva: usize) -> Option<usize> {
    let (dir, size) = data_directory(base, image_size, 3)?;
    let mut parts: Vec<(u32, u32)> = Vec::new();
    for i in 0..size / 12 {
        let e = base + dir + i * 12;
        let b = ptr::read_unaligned(e as *const u32);
        let end = ptr::read_unaligned((e + 4) as *const u32);
        let u = ptr::read_unaligned((e + 8) as *const u32);
        if end <= b || end as usize > image_size {
            continue;
        }
        if b as usize >= fn_rva && unwind_chain_root(base, image_size, b, u) == Some(fn_rva as u32) {
            parts.push((b, end));
        }
    }
    parts.sort_unstable();
    if parts.first()?.0 as usize != fn_rva {
        return None;
    }
    let mut end = parts[0].1;
    for &(b, e) in &parts[1..] {
        if b != end {
            return None;
        }
        end = e;
    }
    Some(end as usize - fn_rva)
}

/// Extent, then masked hash, of the function at `fn_addr`.
unsafe fn verify_function(base: usize, image_size: usize, fn_addr: usize, gate: &FnGate, what: &str) -> Result<(), String> {
    let rva = fn_addr.checked_sub(base).filter(|&r| r < image_size).ok_or_else(|| format!("{what}_outside_image"))?;
    let len = function_extent(base, image_size, rva).ok_or_else(|| format!("{what}_no_unwind_extent"))?;
    if len != gate.len || rva + len > image_size {
        return Err(format!("{what}_extent_0x{len:x}"));
    }
    let code = std::slice::from_raw_parts(fn_addr as *const u8, len);
    if masked_fnv(code, gate.masks) != gate.hash {
        return Err(format!("{what}_body_changed"));
    }
    Ok(())
}

/// Target of the disp32 at `fn_addr + at` whose instruction ends `tail` bytes after it.
#[inline]
unsafe fn masked_target(fn_addr: usize, at: u16, tail: usize) -> usize {
    read_rip_rel32(fn_addr + at as usize + 4 + tail, (fn_addr + at as usize) as *const u8)
}

/// (dll, function) imported through the IAT slot at `slot_rva`, read from the import directory's name table (works on
/// a bound and on an unbound image).
unsafe fn import_of_iat_slot(base: usize, image_size: usize, slot_rva: usize) -> Option<(String, String)> {
    let (dir, size) = data_directory(base, image_size, 1)?;
    let cstr = |rva: usize| -> Option<String> {
        let mut s = Vec::new();
        for k in 0..256 {
            if rva + k >= image_size {
                return None;
            }
            let c = ptr::read((base + rva + k) as *const u8);
            if c == 0 {
                return String::from_utf8(s).ok();
            }
            s.push(c);
        }
        None
    };
    for d in 0..size / 20 {
        let desc = base + dir + d * 20;
        let names = ptr::read_unaligned(desc as *const u32) as usize;
        let dll = ptr::read_unaligned((desc + 12) as *const u32) as usize;
        let iat = ptr::read_unaligned((desc + 16) as *const u32) as usize;
        if names == 0 && dll == 0 && iat == 0 {
            break;
        }
        if names == 0 || slot_rva < iat || (slot_rva - iat) % 8 != 0 {
            continue;
        }
        let j = (slot_rva - iat) / 8;
        // The slot belongs to this descriptor only when its name table reaches entry j before its terminator.
        let reaches = (0..=j).all(|k| {
            names + k * 8 + 8 <= image_size && ptr::read_unaligned((base + names + k * 8) as *const u64) != 0
        });
        if !reaches {
            continue;
        }
        let entry = ptr::read_unaligned((base + names + j * 8) as *const u64);
        if entry & (1 << 63) != 0 || entry as usize + 2 >= image_size {
            return None;
        }
        return Some((cstr(dll)?.to_ascii_lowercase(), cstr(entry as usize + 2)?));
    }
    None
}

// edterrain4.dll lookup (FUN_15870 on 2.9.32 and 2.9.33, extent 0x15870..0x15a5c) and the set insert it calls
// (0x105f0..0x1089b). What the replacement relies on, all inside these hashed bytes:
//   - provider = [this+8]; first vt[0x178/8](provider), then vt[0xd0/8]([this+8]), in that order;
//   - chunk vector [r15+0xd8, +0xe0), stride 0x1b0 (the 0x04bda12f684bda13 / sar 3 divide); key range of a chunk
//     [chunk+0x110, +0x118), stride 0x40, key = u32 at +0;
//   - the map is MSVC unordered_map<u32, u32>: list head +0xb0, buckets +0xc0, mask +0xd8, FNV-1a of the 4 key
//     bytes; node prev +8, key +0x10, value +0x14; a missing key reads as 0xffffffff, compared zero-extended with
//     the 64-bit target;
//   - each key whose value equals the target calls insert(this+0x220, &ret, &chunk_index) (the call at +0x177);
//   - insert is the same MSVC hash template on int (list head +8, size +0x10, buckets +0x18, mask +0x30, node next
//     +0, prev +8): an existing key returns {node, false} and changes nothing, so one call per matching chunk (ours)
//     leaves the same set as one call per matching key (DCS). The same template puts the map's list size at
//     +0xb8 and its node's next pointer at +0, which the flat copy walks.
const TERRAIN_LOOKUP_GATE: FnGate = FnGate { len: 0x1ec, hash: 0xb44d_13fe_6512_db18, masks: &[0x177] };
const TERRAIN_INSERT_CALL_AT: u16 = 0x177;
const TERRAIN_INSERT_GATE: FnGate = FnGate {
    len: 0x2ab,
    hash: 0xb088_d038_4c45_8da1,
    masks: &[0xe6, 0xfa, 0x100, 0x17b, 0x185, 0x1e0, 0x2a1, 0x2a6],
};

/// The lookup and its set insert are the analysed code.
unsafe fn verify_terrain_lookup(base: usize, image_size: usize, fn_addr: usize, insert_addr: usize) -> Result<(), String> {
    verify_function(base, image_size, fn_addr, &TERRAIN_LOOKUP_GATE, "lookup")?;
    if masked_target(fn_addr, TERRAIN_INSERT_CALL_AT, 0) != insert_addr {
        return Err("lookup_insert_call_moved".to_string());
    }
    verify_function(base, image_size, insert_addr, &TERRAIN_INSERT_GATE, "insert")
}

// ed_sound.dll (SoundCull). The hooks replace no DCS code: they skip whole calls of SND_process (the rate cap) and of
// update_source (FUN_180008d40) for a quiet far source, and read the fields below. What has to hold is the code those
// skips and reads were proven against (DCS 2.9.33.31054, ed_sound 0x6b127b3f, read only with capstone and pefile):
//   - SND_process (the export, its signature unique in the code sections): ctx array stride 0x388, source list +0xb0,
//     listener x/z +8/+0x18, source active flag +0x1bc and voice +0x1f0; the frame counter increment (+0x1a5); both
//     source loops call update_source (+0x1e4, +0x2a8); the telemetry globals the scan resolves;
//   - update_source: the frame check at +0x1b8 against the same frame counter, host link +0x50, quadtree item +0x18,
//     world x/z +0x68/+0x78, max radius +0x148;
//   - the three functions a skipped update_source would have run (calls at +0x48, +0xc7, +0x102), the first of them
//     reading the same frame counter (+0x26d).
// Every function is hashed whole (extent from .pdata, displacements leaving it masked, as above).
const SND_PROCESS_SIGNATURE: [u8; 47] = [
    0x48, 0x89, 0x5c, 0x24, 0x08,       // mov [rsp+8], rbx
    0x48, 0x89, 0x6c, 0x24, 0x10,       // mov [rsp+0x10], rbp
    0x48, 0x89, 0x74, 0x24, 0x18,       // mov [rsp+0x18], rsi
    0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, // push rdi, r12-r15
    0x48, 0x83, 0xec, 0x60,             // sub rsp, 0x60
    0x0f, 0x29, 0x74, 0x24, 0x50,       // movaps [rsp+0x50], xmm6
    0x0f, 0x29, 0x7c, 0x24, 0x40,       // movaps [rsp+0x40], xmm7
    0x44, 0x0f, 0x29, 0x44, 0x24, 0x30, // movaps [rsp+0x30], xmm8
    0x48, 0x8d, 0x0d,                   // lea rcx, [rip+...]
];
const SND_PROCESS_GATE: FnGate = FnGate {
    len: 0x442,
    hash: 0xc395_0991_0f22_1b2b,
    masks: &[
        0x2f, 0x35, 0x3b, 0x47, 0x4c, 0x51, 0x5d, 0x66, 0x6c, 0x7b, 0x15b, 0x18d, 0x196, 0x1a5, 0x1ad, 0x1b6, 0x1bc,
        0x1c5, 0x1d4, 0x1e4, 0x1ec, 0x1f3, 0x1ff, 0x207, 0x213, 0x21f, 0x22e, 0x237, 0x249, 0x272, 0x2a8, 0x2b3, 0x2eb,
        0x323, 0x329, 0x336, 0x343, 0x34e, 0x354, 0x367, 0x387, 0x393, 0x39b, 0x3a0, 0x3a6, 0x3c1, 0x3d4, 0x3df, 0x3f5,
        0x401, 0x40a, 0x410,
    ],
};
const SND_UPDATE_SOURCE_CALLS: [u16; 2] = [0x1e4, 0x2a8];
const SND_FRAME_COUNTER_INC: u16 = 0x1a5;
/// Where the SND_process scan's globals sit in the hashed body: (disp32 offset, bytes after it in the instruction).
const SND_STATE_AT: (u16, usize) = (0x3b, 1);
const SND_CTX_COUNT_AT: u16 = 0x6c;
const SND_CTX_ARRAY_AT: u16 = 0x5d;
const SND_SORTED_VOICES_AT: u16 = 0x1ad;
const SND_ACTIVE_VOICES_AT: u16 = 0x1bc;
const UPDATE_SOURCE_GATE: FnGate = FnGate {
    len: 0x12a,
    hash: 0x5740_9ce0_1d79_c22d,
    masks: &[0x1a, 0x20, 0x29, 0x48, 0x5d, 0x72, 0xbc, 0xc7, 0x102, 0x10a, 0x110],
};
const UPDATE_SOURCE_FRAME_READ: u16 = 0x29;
const SOURCE_WORKER_GATE: FnGate = FnGate {
    len: 0x28b,
    hash: 0xc415_92fb_1b50_ae38,
    masks: &[0xc, 0x44, 0x89, 0x9e, 0xef, 0x26d, 0x280],
};
const SOURCE_WORKER_FRAME_READ: u16 = 0x26d;
const SOURCE_SCALE_GATE: FnGate = FnGate { len: 0x3c, hash: 0x6b19_7cb6_2944_4b3d, masks: &[0x16, 0x26, 0x32] };
const SOURCE_PLACE_GATE: FnGate = FnGate { len: 0x175, hash: 0x4658_3eab_aaac_35f8, masks: &[0xfa, 0x102] };
/// update_source's calls of the functions a skip leaves out (the first one is the worker).
const UPDATE_SOURCE_CALLEES: [(u16, &FnGate, &str); 3] = [
    (0x48, &SOURCE_WORKER_GATE, "source_worker"),
    (0xc7, &SOURCE_SCALE_GATE, "source_scale"),
    (0x102, &SOURCE_PLACE_GATE, "source_place"),
];

/// SND_process by its signature, unique in the code sections (two matches refuse).
unsafe fn find_snd_process_fn(base: usize, image_size: usize) -> Result<usize, String> {
    let mut hit: Option<usize> = None;
    for s in pe_sections(base, image_size).iter().filter(|s| s.chars & SCN_EXEC != 0) {
        if s.size < SND_PROCESS_SIGNATURE.len() {
            continue;
        }
        let code = std::slice::from_raw_parts((base + s.va) as *const u8, s.size);
        for (i, w) in code.windows(SND_PROCESS_SIGNATURE.len()).enumerate() {
            if w == SND_PROCESS_SIGNATURE {
                if hit.is_some() {
                    return Err("ambiguous_snd_process_match".to_string());
                }
                hit = Some(base + s.va + i);
            }
        }
    }
    hit.ok_or_else(|| "snd_process_pattern_not_found".to_string())
}

/// The sound code is the analysed code (see above): SND_process at `snd_export` is the one signature match, it and the
/// functions it reaches hash as analysed, and their shared globals agree. Returns the scan's addresses, each checked
/// against the hashed instruction it must come from.
unsafe fn verify_sound_code(base: usize, image_size: usize, snd_export: usize) -> Result<ResolvedAddrs, String> {
    if find_snd_process_fn(base, image_size)? != snd_export {
        return Err("snd_process_not_the_export".to_string());
    }
    verify_function(base, image_size, snd_export, &SND_PROCESS_GATE, "snd_process")?;
    let update_source = masked_target(snd_export, SND_UPDATE_SOURCE_CALLS[0], 0);
    if SND_UPDATE_SOURCE_CALLS.iter().any(|&at| masked_target(snd_export, at, 0) != update_source) {
        return Err("snd_update_source_calls_differ".to_string());
    }
    verify_function(base, image_size, update_source, &UPDATE_SOURCE_GATE, "update_source")?;
    for &(at, gate, what) in &UPDATE_SOURCE_CALLEES {
        verify_function(base, image_size, masked_target(update_source, at, 0), gate, what)?;
    }
    let worker = masked_target(update_source, UPDATE_SOURCE_CALLEES[0].0, 0);
    let frame_counter = masked_target(snd_export, SND_FRAME_COUNTER_INC, 0);
    if masked_target(update_source, UPDATE_SOURCE_FRAME_READ, 0) != frame_counter
        || masked_target(worker, SOURCE_WORKER_FRAME_READ, 0) != frame_counter
    {
        return Err("snd_frame_counter_differs".to_string());
    }
    let secs = pe_sections(base, image_size);
    let data = in_image(frame_counter, base, image_size)
        .then(|| section_at(&secs, frame_counter - base))
        .flatten()
        .filter(|s| s.chars & SCN_WRITE != 0 && s.chars & SCN_EXEC == 0 && frame_counter - base + 4 <= s.va + s.size);
    if data.is_none() {
        return Err("snd_frame_counter_not_data".to_string());
    }

    let addrs = resolve_from_snd_process(base, image_size, snd_export)?;
    let expected = (
        update_source,
        frame_counter,
        Some(masked_target(snd_export, SND_STATE_AT.0, SND_STATE_AT.1)),
        Some(masked_target(snd_export, SND_CTX_COUNT_AT, 0)),
        Some(masked_target(snd_export, SND_CTX_ARRAY_AT, 0)),
        Some(masked_target(snd_export, SND_ACTIVE_VOICES_AT, 0)),
        Some(masked_target(snd_export, SND_SORTED_VOICES_AT, 0)),
    );
    let got = (
        addrs.update_source,
        addrs.frame_counter,
        addrs.snd_state,
        addrs.ctx_count,
        addrs.ctx_array,
        addrs.active_voices,
        addrs.sorted_voices,
    );
    if got != expected {
        return Err("snd_scan_differs".to_string());
    }
    Ok(addrs)
}

// Transport.dll route projection (0xa1600..0xa1b90 on 2.9.33, 7 chained unwind entries). What the replacement
// relies on, all inside the hashed bytes: route vector [this+0x18, +0x20), stride 0x38 (the 0x4924924924924925 /
// sar 4 divide), node {s +0, seg_idx u32 +8, x +0x10, z +0x18, f4 +0x20, f5 +0x28, f6 +0x30}; upper_bound on s;
// fewer than 2 nodes -> {s -1, seg -1, x 0, z 0, f4 DBL_MAX, f5 0, f6 0}, distance DBL_MAX; the anchor rule (start_s
// > 0 and a later seg_idx: anchor.s + 1e-4); the interpolation ratio (s - a.s) / (b.s - a.s); out_dist from the best
// point; returns the out pointer. The masked displacements are checked one by one:
const TRANSPORT_ROUTE_GATE: FnGate = FnGate {
    len: 0x590,
    hash: 0x97af_0d9b_0d94_6f04,
    masks: &[
        0x164, 0x1d4, 0x292, 0x2a4, 0x2d1, 0x2dc, 0x2eb, 0x327, 0x32f, 0x337, 0x358, 0x363, 0x36e, 0x3a3, 0x3ca, 0x47c,
        0x4fd,
    ],
};
/// Constants the function loads: best distance DBL_MAX, 1.0 (the 1/len normalisation), the anchor step 1e-4.
const ROUTE_CONSTANTS: [(u16, u64); 3] = [(0x1d4, 0x7fef_ffff_ffff_ffff), (0x2a4, 0x3ff0_0000_0000_0000), (0x47c, 0x3f1a_36e2_eb1c_432d)];
/// Stores (and one reload) of the function's three scratch doubles {x, z, t} at G, G+8, G+0x10. The replacement does
/// not write them; that is exact only while nothing else reads them.
const ROUTE_SCRATCH: [(u16, usize); 10] = [
    (0x2d1, 0x10), (0x2dc, 0x10), (0x2eb, 0), (0x327, 0x10), (0x32f, 0), (0x337, 8), (0x358, 0x10), (0x363, 0x10),
    (0x36e, 0), (0x3a3, 0),
];
const ROUTE_SCRATCH_LEN: usize = 0x18;
/// Calls of the CRT sqrt for a negative argument (a sum of squares: never taken); they must reach the sqrt import.
const ROUTE_SQRT_CALLS: [u16; 4] = [0x164, 0x292, 0x3ca, 0x4fd];

/// The route function is the analysed code, its constants hold the analysed values, its scratch globals are written
/// only by it, and its sqrt calls reach the CRT sqrt.
unsafe fn verify_transport_route(base: usize, image_size: usize, fn_addr: usize) -> Result<(), String> {
    verify_function(base, image_size, fn_addr, &TRANSPORT_ROUTE_GATE, "route")?;
    let secs = pe_sections(base, image_size);
    let rva_of = |addr: usize| if in_image(addr, base, image_size) { Some(addr - base) } else { None };

    for &(at, bits) in &ROUTE_CONSTANTS {
        let t = masked_target(fn_addr, at, 0);
        let sec = rva_of(t).and_then(|r| section_at(&secs, r)).ok_or("route_constant_outside_image")?;
        if sec.chars & (SCN_EXEC | SCN_WRITE) != 0 || t - base + 8 > sec.va + sec.size {
            return Err("route_constant_not_read_only".to_string());
        }
        if ptr::read_unaligned(t as *const u64) != bits {
            return Err(format!("route_constant_changed@0x{:x}", at));
        }
    }

    let mut scratch = None;
    for &(at, off) in &ROUTE_SCRATCH {
        let g = masked_target(fn_addr, at, 0).wrapping_sub(off);
        if *scratch.get_or_insert(g) != g {
            return Err("route_scratch_inconsistent".to_string());
        }
    }
    let g = scratch.unwrap_or(0);
    let sec = rva_of(g).and_then(|r| section_at(&secs, r)).ok_or("route_scratch_outside_image")?;
    if sec.chars & SCN_WRITE == 0 || sec.chars & SCN_EXEC != 0 || g - base + ROUTE_SCRATCH_LEN > sec.va + sec.size {
        return Err("route_scratch_not_data".to_string());
    }
    // No other code reaches G, G+8 or G+0x10 through a RIP displacement (every disp32-shaped field whose target is one
    // of the three, ignoring the function's own sites). An instruction with an immediate after its displacement would
    // land 1-4 bytes early: off the 8-byte grid, so a flag byte just past the scratch does not refuse.
    let own: Vec<usize> = ROUTE_SCRATCH.iter().map(|&(at, _)| fn_addr + at as usize).collect();
    for s in secs.iter().filter(|s| s.chars & SCN_EXEC != 0 && s.size >= 4) {
        let code = std::slice::from_raw_parts((base + s.va) as *const u8, s.size);
        for p in 0..=code.len() - 4 {
            let disp = i32::from_le_bytes([code[p], code[p + 1], code[p + 2], code[p + 3]]) as isize;
            let t = ((base + s.va + p + 4) as isize).wrapping_add(disp) as usize;
            if t >= g && t < g + ROUTE_SCRATCH_LEN && (t - g) % 8 == 0 && !own.contains(&(base + s.va + p)) {
                return Err(format!("route_scratch_used_elsewhere@0x{:x}", s.va + p));
            }
        }
    }

    let thunk = masked_target(fn_addr, ROUTE_SQRT_CALLS[0], 0);
    if ROUTE_SQRT_CALLS.iter().any(|&at| masked_target(fn_addr, at, 0) != thunk) {
        return Err("route_sqrt_calls_differ".to_string());
    }
    let tsec = rva_of(thunk).and_then(|r| section_at(&secs, r)).ok_or("route_sqrt_outside_image")?;
    if tsec.chars & SCN_EXEC == 0 || thunk - base + 6 > tsec.va + tsec.size || ptr::read_unaligned(thunk as *const [u8; 2]) != [0xff, 0x25] {
        return Err("route_sqrt_not_a_thunk".to_string());
    }
    let slot = rva_of(masked_target(thunk, 2, 0)).ok_or("route_sqrt_slot_outside_image")?;
    match import_of_iat_slot(base, image_size, slot) {
        Some((dll, f)) if f == "sqrt" && (dll.starts_with("api-ms-win-crt-math-") || dll == "ucrtbase.dll") => Ok(()),
        _ => Err("route_sqrt_import".to_string()),
    }
}

const EXPECTED_TERRAIN_LOOKUP_PROLOGUE: [u8; 17] = [
    0x40, 0x55,                         // push rbp
    0x56,                               // push rsi
    0x41, 0x56,                         // push r14
    0x41, 0x57,                         // push r15
    0x48, 0x83, 0xec, 0x38,             // sub rsp, 0x38
    0x48, 0x8b, 0xf1,                   // mov rsi, rcx
    0x48, 0x8b, 0xea,                   // mov rbp, rdx
];

const FNV1A_PRIME_MOV: [u8; 10] = [0x49, 0xbc, 0xb3, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00];
const FNV1A_BASIS_MOV: [u8; 10] = [0x49, 0xbd, 0x25, 0x23, 0x22, 0x84, 0xe4, 0x9c, 0xf2, 0xcb];
const TERRAIN_INSERT_CALL_PREFIX: [u8; 18] = [
    0x48, 0x8d, 0x8e, 0x20, 0x02, 0x00, 0x00, // lea rcx, [rsi+0x220]
    0x4c, 0x8d, 0x44, 0x24, 0x60,             // lea r8, [rsp+0x60]
    0x48, 0x8d, 0x54, 0x24, 0x20,             // lea rdx, [rsp+0x20]
    0xe8,                                     // call rel32
];

/// Search a byte slice (representing code starting at `slice_addr`) for `FUN_15870` and its
/// `insert_set` callee. Returns `Ok((fn_addr, insert_set_addr))` on a unique match.
unsafe fn find_terrain_lookup_in_slice(
    slice: &[u8],
    slice_addr: usize,
    base: usize,
    image_size: usize,
) -> Result<Option<(usize, usize)>, String> {
    let mut found: Option<(usize, usize)> = None;
    if slice.len() < 0x190 {
        return Ok(None);
    }
    for i in 0..slice.len().saturating_sub(0x185) {
        if slice[i..i + 17] != EXPECTED_TERRAIN_LOOKUP_PROLOGUE {
            continue;
        }
        let window = &slice[i..i + 0x185];
        let has_prime = window[0x60..0xb0]
            .windows(FNV1A_PRIME_MOV.len())
            .any(|w| w == FNV1A_PRIME_MOV);
        let has_basis = window[0x60..0xb0]
            .windows(FNV1A_BASIS_MOV.len())
            .any(|w| w == FNV1A_BASIS_MOV);
        if !has_prime || !has_basis {
            continue;
        }
        let mut insert_addr = None;
        for j in 0x120..window.len().saturating_sub(TERRAIN_INSERT_CALL_PREFIX.len() + 4) {
            if window[j..j + TERRAIN_INSERT_CALL_PREFIX.len()] == TERRAIN_INSERT_CALL_PREFIX {
                let disp_off = j + TERRAIN_INSERT_CALL_PREFIX.len();
                let next_ip = slice_addr + i + disp_off + 4;
                let target = read_rip_rel32(next_ip, window.as_ptr().add(disp_off));
                if in_image(target, base, image_size) {
                    insert_addr = Some(target);
                    break;
                }
            }
        }
        if let Some(ins) = insert_addr {
            if found.is_some() {
                return Err("multiple edterrain4.dll lookup matches".to_string());
            }
            found = Some((slice_addr + i, ins));
        }
    }
    Ok(found)
}

unsafe fn find_terrain_lookup_fn(base: usize, image_size: usize) -> Result<(usize, usize), String> {
    let e_lfanew = ptr::read_unaligned((base + 0x3c) as *const i32) as usize;
    let pe_hdr = base + e_lfanew;
    let num_sections = ptr::read_unaligned((pe_hdr + 6) as *const u16) as usize;
    let opt_hdr_size = ptr::read_unaligned((pe_hdr + 20) as *const u16) as usize;
    let first_sec = pe_hdr + 24 + opt_hdr_size;

    let mut found: Option<(usize, usize)> = None;
    for s in 0..num_sections.min(32) {
        let sec = first_sec + s * 40;
        let virt_size = ptr::read_unaligned((sec + 8) as *const u32) as usize;
        let virt_addr = ptr::read_unaligned((sec + 12) as *const u32) as usize;
        let chars = ptr::read_unaligned((sec + 36) as *const u32);
        if (chars & 0x2000_0000) == 0 || virt_size < 0x200 {
            continue;
        }
        let end = virt_addr.saturating_add(virt_size).min(image_size);
        if end <= virt_addr + 0x200 {
            continue;
        }
        let slice = std::slice::from_raw_parts((base + virt_addr) as *const u8, end - virt_addr);
        if let Some(hit) = find_terrain_lookup_in_slice(slice, base + virt_addr, base, image_size)? {
            if found.is_some() {
                return Err("multiple edterrain4.dll lookup matches across sections".to_string());
            }
            found = Some(hit);
        }
    }
    found.ok_or_else(|| "edterrain4.dll lookup function not found".to_string())
}

#[derive(Clone, Copy)]
#[repr(C)]
struct FlatSlot {
    key: u32,
    val: u32,
}

#[derive(Default)]
struct FlatU32Map {
    slots: Vec<FlatSlot>,
    mask: usize,
    max_key_val: Option<u32>,
}

impl FlatU32Map {
    fn reset_with_capacity(&mut self, count: usize) {
        let cap = (count.saturating_mul(2).max(16)).next_power_of_two();
        self.slots.clear();
        self.slots.resize(cap, FlatSlot { key: u32::MAX, val: 0 });
        self.mask = cap - 1;
        self.max_key_val = None;
    }

    #[inline]
    fn insert(&mut self, key: u32, val: u32) {
        if key == u32::MAX {
            self.max_key_val = Some(val);
            return;
        }
        let mut idx = (key.wrapping_mul(0x9E37_79B1) as usize) & self.mask;
        loop {
            let slot = &mut self.slots[idx];
            if slot.key == u32::MAX || slot.key == key {
                slot.key = key;
                slot.val = val;
                return;
            }
            idx = (idx + 1) & self.mask;
        }
    }

    #[inline]
    fn get(&self, key: u32) -> u32 {
        if key == u32::MAX {
            return self.max_key_val.unwrap_or(u32::MAX);
        }
        if self.slots.is_empty() {
            return u32::MAX;
        }
        let mut idx = (key.wrapping_mul(0x9E37_79B1) as usize) & self.mask;
        loop {
            let slot = unsafe { *self.slots.get_unchecked(idx) };
            if slot.key == key {
                return slot.val;
            }
            if slot.key == u32::MAX {
                return u32::MAX;
            }
            idx = (idx + 1) & self.mask;
        }
    }
}

#[derive(Default)]
struct TerrainWorkspace {
    flat: FlatU32Map,
    matches: Vec<i32>,
}

impl TerrainWorkspace {
    /// Rebuild the lookup from the current MSVC map. The pointers and size can stay unchanged across edits.
    unsafe fn read_map(&mut self, map_obj: usize) -> bool {
        let head = ptr::read((map_obj + 0xb0) as *const usize);
        let size = ptr::read((map_obj + 0xb8) as *const usize);
        if head == 0 || size > 2_000_000 {
            return false;
        }
        self.flat.reset_with_capacity(size);
        let mut node = ptr::read(head as *const usize);
        for _ in 0..size {
            if node == 0 || node == head {
                return false;
            }
            let key = ptr::read((node + 0x10) as *const u32);
            let val = ptr::read((node + 0x14) as *const u32);
            self.flat.insert(key, val);
            node = ptr::read(node as *const usize);
        }
        node == head
    }

    /// Return chunks in the game's iteration order. Do not modify the game set until all inputs were checked.
    unsafe fn find_matches(&mut self, vec_begin: usize, count: usize, target: u32) -> bool {
        self.matches.clear();
        for i in 0..count {
            let entry = vec_begin + i * 0x1b0;
            let mut key = ptr::read((entry + 0x110) as *const usize);
            let end = ptr::read((entry + 0x118) as *const usize);
            if end < key || (end - key) % 0x40 != 0 || key == 0 && end != 0 {
                return false;
            }
            while key < end {
                if self.flat.get(ptr::read(key as *const u32)) == target {
                    self.matches.push(i as i32);
                    break;
                }
                key += 0x40;
            }
        }
        true
    }
}

thread_local! {
    // Reuse allocation capacity only. Map values and chunk matches belong to a single call.
    static TERRAIN_WORKSPACE: std::cell::RefCell<TerrainWorkspace> = Default::default();
}

type TerrainLookupFn = extern "C" fn(*mut u8, u64);
type TerrainInsertSetFn = extern "C" fn(*mut u8, *mut [usize; 2], *const i32) -> *mut [usize; 2];
type ProviderGetterFn = extern "C" fn(*mut u8) -> *mut u8;

static TERRAIN_TRAMP_PTR: AtomicU64 = AtomicU64::new(0);
static TERRAIN_INSERT_PTR: AtomicU64 = AtomicU64::new(0);
static TERRAIN_OPT_ACTIVE: AtomicBool = AtomicBool::new(false);
static TERRAIN_CALLS: AtomicU64 = AtomicU64::new(0);
static TERRAIN_QPC: AtomicU64 = AtomicU64::new(0);
static TERRAIN_HITS: AtomicU64 = AtomicU64::new(0);
static TERRAIN_REBUILDS: AtomicU64 = AtomicU64::new(0);
static TERRAIN_INV_REBUILDS: AtomicU64 = AtomicU64::new(0);

// TerrainLookupOpt=2 (measure only, for the A/B against mode 1): the hook runs DCS's original and times it in the same
// TERRAIN_CALLS / TERRAIN_QPC counters as mode 1, so the interval line's terr_us / terr_calls compare the two directly.
// Around the original it reads the size of DCS's target set (unordered_set<int> at this+0x220, size at +0x10: see the
// lookup's notes above) and, after it, counts the chunks our scan would match, without inserting (the correctness check
// of mode 1's hits=0: DCS can only grow the set by at most that count). The scan runs after the timed region, on every
// call where the set grew and on one call in TERRAIN_SHADOW_SAMPLE otherwise (a full scan per call would add mode 1's
// own cost to mode 2's frames and bias the fps comparison); terr_shadow_miss counts calls where the set grew by more than
// our scan found, which covers every growing call.
const TERRAIN_SET_SIZE_OFF: usize = 0x220 + 0x10;
const TERRAIN_SHADOW_SAMPLE: u64 = 16;
/// 1 = our flat-hash replacement, 2 = DCS's original, measured. Set once before the hook is installed.
static TERRAIN_MODE: AtomicU8 = AtomicU8::new(1);
static TERRAIN_MEASURE_SEQ: AtomicU64 = AtomicU64::new(0);
static TERRAIN_SET_GROW: AtomicU64 = AtomicU64::new(0);
static TERRAIN_GROW_CALLS: AtomicU64 = AtomicU64::new(0);
static TERRAIN_SHADOW_CALLS: AtomicU64 = AtomicU64::new(0);
static TERRAIN_SHADOW_MATCHES: AtomicU64 = AtomicU64::new(0);
static TERRAIN_SHADOW_MISS: AtomicU64 = AtomicU64::new(0);
static TERRAIN_SHADOW_FAIL: AtomicU64 = AtomicU64::new(0);

/// TerrainLookupOpt's ini value: 1 and 2 as given, anything else off (0), as "1" alone was before.
fn parse_terrain_mode(val: &str) -> u8 {
    match val.trim() {
        "1" => 1,
        "2" => 2,
        _ => 0,
    }
}

/// The mode the hook runs in: the environment's DCSC_CPU_OPT_TERRAIN_MODE (1 or 2; the test rig sets it per DCS start
/// in the launch environment) overrides the ini, but only when the ini already turns the hook on: it never installs it.
/// Returns (mode, taken from the environment).
fn terrain_mode_with_env(ini_mode: u8, env: Option<&str>) -> (u8, bool) {
    if ini_mode == 0 {
        return (0, false);
    }
    match env.map(parse_terrain_mode) {
        Some(m) if m != 0 => (m, true),
        _ => (ini_mode, false),
    }
}

/// What one measured call saw (mode 2).
#[derive(Debug, PartialEq)]
struct TerrainMeasure {
    qpc: u64,
    set_grow: u64,
    /// None = not scanned this call; Some(None) = the scan could not read the inputs; Some(Some(n)) = n matching chunks.
    shadow: Option<Option<u64>>,
}

/// DCS's lookup inputs as the original reads them: (map object r14, chunk vector begin, chunk count).
unsafe fn terrain_inputs(self_ptr: *mut u8) -> Option<(usize, usize, usize)> {
    let provider = ptr::read(self_ptr.add(0x08) as *const *mut u8);
    if provider.is_null() {
        return None;
    }
    let vtbl = ptr::read(provider as *const *const usize);
    let get_a: ProviderGetterFn = std::mem::transmute(ptr::read(vtbl.add(0x178 / 8)));
    let r15 = get_a(provider);
    let provider2 = ptr::read(self_ptr.add(0x08) as *const *mut u8);
    let vtbl2 = ptr::read(provider2 as *const *const usize);
    let get_b: ProviderGetterFn = std::mem::transmute(ptr::read(vtbl2.add(0xd0 / 8)));
    let r14 = get_b(provider2);
    if r15.is_null() || r14.is_null() {
        return None;
    }
    let vec_begin = ptr::read(r15.add(0xd8) as *const usize);
    let vec_end = ptr::read(r15.add(0xe0) as *const usize);
    if vec_end < vec_begin || (vec_end - vec_begin) % 0x1b0 != 0 || vec_begin == 0 && vec_end != 0 {
        return None;
    }
    Some((r14 as usize, vec_begin, (vec_end - vec_begin) / 0x1b0))
}

/// The chunks mode 1's scan would insert for this call, inserting nothing. None when the inputs cannot be read (mode 1
/// would fall back to the original there).
unsafe fn terrain_shadow_count(workspace: &mut TerrainWorkspace, self_ptr: *mut u8, target_val: u64) -> Option<u64> {
    if target_val > u32::MAX as u64 {
        return Some(0);
    }
    let (map_obj, vec_begin, count) = terrain_inputs(self_ptr)?;
    if count == 0 {
        return Some(0);
    }
    if !workspace.read_map(map_obj) || !workspace.find_matches(vec_begin, count, target_val as u32) {
        return None;
    }
    Some(workspace.matches.len() as u64)
}

/// One mode-2 call: DCS's original timed, the set size around it, the shadow scan after it when `scan_anyway` or the
/// set grew.
unsafe fn terrain_measure_once(
    orig: TerrainLookupFn,
    self_ptr: *mut u8,
    target_val: u64,
    scan_anyway: bool,
    workspace: Option<&mut TerrainWorkspace>,
) -> TerrainMeasure {
    let set_size = |p: *mut u8| ptr::read_volatile(p.add(TERRAIN_SET_SIZE_OFF) as *const usize);
    let before = set_size(self_ptr);
    let t0 = qpc_now();
    orig(self_ptr, target_val);
    let qpc = (qpc_now() - t0).max(0) as u64;
    let set_grow = set_size(self_ptr).saturating_sub(before) as u64;
    let shadow = if set_grow > 0 || scan_anyway {
        Some(match workspace {
            Some(ws) => terrain_shadow_count(ws, self_ptr, target_val),
            None => None,
        })
    } else {
        None
    };
    TerrainMeasure { qpc, set_grow, shadow }
}

fn measure_terrain_lookup(self_ptr: *mut u8, target_val: u64, tramp: u64) {
    if tramp == 0 {
        return;
    }
    let orig: TerrainLookupFn = unsafe { std::mem::transmute(tramp) };
    let scan_anyway = TERRAIN_MEASURE_SEQ.fetch_add(1, Ordering::Relaxed) % TERRAIN_SHADOW_SAMPLE == 0;
    let m = TERRAIN_WORKSPACE.with(|cell| match cell.try_borrow_mut() {
        Ok(mut ws) => unsafe { terrain_measure_once(orig, self_ptr, target_val, scan_anyway, Some(&mut *ws)) },
        Err(_) => unsafe { terrain_measure_once(orig, self_ptr, target_val, scan_anyway, None) },
    });
    TERRAIN_CALLS.fetch_add(1, Ordering::Relaxed);
    TERRAIN_QPC.fetch_add(m.qpc, Ordering::Relaxed);
    if m.set_grow > 0 {
        TERRAIN_SET_GROW.fetch_add(m.set_grow, Ordering::Relaxed);
        TERRAIN_GROW_CALLS.fetch_add(1, Ordering::Relaxed);
    }
    match m.shadow {
        None => {}
        Some(None) => {
            TERRAIN_SHADOW_CALLS.fetch_add(1, Ordering::Relaxed);
            TERRAIN_SHADOW_FAIL.fetch_add(1, Ordering::Relaxed);
        }
        Some(Some(n)) => {
            TERRAIN_SHADOW_CALLS.fetch_add(1, Ordering::Relaxed);
            TERRAIN_SHADOW_MATCHES.fetch_add(n, Ordering::Relaxed);
            if m.set_grow > n {
                TERRAIN_SHADOW_MISS.fetch_add(1, Ordering::Relaxed);
            }
        }
    }
}

extern "C" fn hook_terrain_lookup(self_ptr: *mut u8, target_val: u64) {
    let tramp = TERRAIN_TRAMP_PTR.load(Ordering::Acquire);
    let ins_ptr = TERRAIN_INSERT_PTR.load(Ordering::Acquire);
    if !TERRAIN_OPT_ACTIVE.load(Ordering::Acquire)
        || self_ptr.is_null()
        || ins_ptr == 0
    {
        if tramp != 0 {
            let orig: TerrainLookupFn = unsafe { std::mem::transmute(tramp) };
            orig(self_ptr, target_val);
        }
        return;
    }
    if TERRAIN_MODE.load(Ordering::Relaxed) == 2 {
        measure_terrain_lookup(self_ptr, target_val, tramp);
        return;
    }

    let t0 = qpc_now();
    // Original compares zero-extended 32-bit `eax` against 64-bit `rbp` (`target_val`):
    // if target_val > u32::MAX, no match is possible.
    if target_val > u32::MAX as u64 {
        TERRAIN_CALLS.fetch_add(1, Ordering::Relaxed);
        return;
    }
    let target_u32 = target_val as u32;

    let ok = unsafe {
        let provider = ptr::read(self_ptr.add(0x08) as *const *mut u8);
        if provider.is_null() {
            false
        } else {
            let vtbl = ptr::read(provider as *const *const usize);
            let get_a: ProviderGetterFn = std::mem::transmute(ptr::read(vtbl.add(0x178 / 8)));
            let r15 = get_a(provider);
            let provider2 = ptr::read(self_ptr.add(0x08) as *const *mut u8);
            let vtbl2 = ptr::read(provider2 as *const *const usize);
            let get_b: ProviderGetterFn = std::mem::transmute(ptr::read(vtbl2.add(0xd0 / 8)));
            let r14 = get_b(provider2);

            if r15.is_null() || r14.is_null() {
                false
            } else {
                let vec_begin = ptr::read(r15.add(0xd8) as *const usize);
                let vec_end = ptr::read(r15.add(0xe0) as *const usize);
                if vec_end < vec_begin || (vec_end - vec_begin) % 0x1b0 != 0 || vec_begin == 0 && vec_end != 0 {
                    false
                } else {
                    let count = (vec_end - vec_begin) / 0x1b0;
                    if count == 0 {
                        true
                    } else {
                        let insert_set: TerrainInsertSetFn = std::mem::transmute(ins_ptr);
                        let set_ptr = self_ptr.add(0x220);
                        let mut local_hits = 0u64;
                        let synced = TERRAIN_WORKSPACE.with(|cell| {
                            let Ok(mut workspace) = cell.try_borrow_mut() else { return false };
                            if !workspace.read_map(r14 as usize) {
                                return false;
                            }
                            TERRAIN_REBUILDS.fetch_add(1, Ordering::Relaxed);
                            if !workspace.find_matches(vec_begin, count, target_u32) {
                                return false;
                            }
                            TERRAIN_INV_REBUILDS.fetch_add(1, Ordering::Relaxed);
                            for index in &workspace.matches {
                                let mut tmp = [0usize; 2];
                                insert_set(set_ptr, &mut tmp, index);
                                local_hits += 1;
                            }
                            true
                        });
                        if local_hits > 0 {
                            TERRAIN_HITS.fetch_add(local_hits, Ordering::Relaxed);
                        }
                        synced
                    }
                }
            }
        }
    };

    if !ok && tramp != 0 {
        let orig: TerrainLookupFn = unsafe { std::mem::transmute(tramp) };
        orig(self_ptr, target_val);
    }

    let dt = (qpc_now() - t0).max(0) as u64;
    TERRAIN_CALLS.fetch_add(1, Ordering::Relaxed);
    TERRAIN_QPC.fetch_add(dt, Ordering::Relaxed);
}

// ============================================================================
// Transport.dll route projection (RVA 0xa1600 on 2.9.31 / 2.9.32 / 2.9.33)
// ============================================================================
//
// The function finds the point of a ground vehicle's route (std::vector<PathNode>, stride 0x38) closest to a query
// point, from std::upper_bound(start_s) on. DCS scans every remaining segment with two sqrt, two divisions and three
// scratch-global stores each. The replacement computes the same thing bit for bit, NaN payloads and signs included:
// it runs DCS's arithmetic, in DCS's order, on every segment that could win, and skips a segment only when it is
// proven that DCS's own distance for it cannot be below the best one (see RouteBounds). verify_transport_route checks
// the body.
//
// DCS's arithmetic (2.9.33.31054, offsets from the function start). x, z are the node coordinates, q the query point,
// "a + b" is addsd with a as destination: when both operands are NaN, x86 keeps the destination's (quieted).
//   - n = (end - begin) / 0x38 (signed). upper_bound (+0x70): advance while !(mid.s > start_s), so NaN advances.
//   - n < 2 (+0xa4): out = {s -1, seg 0xffffffff, x +0, z +0, f4 DBL_MAX, f5 +0, f6 +0}, dist DBL_MAX; pad untouched.
//   - upper_bound == end (+0xfa): out = the last node, dist = sqrt((last.x-qx)^2 + (last.z-qz)^2).
//   - otherwise start = ub-1 (ub>0) or node 0, anchor = start+1; best_d = best_s = DBL_MAX, best (x, z) = (+0, +0),
//     f4 = start_s, f5 = f6 = +0, seg source = *end* (+0x1ed: the node pointer starts at end). Per segment a -> b
//     (+0x240), all scalars:
//       dx = b.x-a.x, dz = b.z-a.z, wx = qx-a.x, wz = qz-a.z; len = sqrt(dz*dz + dx*dx)
//       if len > 0: inv = 1.0/len; dx = dx*inv; dz = dz*inv           (NaN or 0 len: not normalised)
//       proj = dz*wz + dx*wx
//       if proj < 0:  p = a, ds = +0                                     (+0x2d5)
//       else:         c = (dx*proj + a.x, dz*proj + a.z); r = proj/len; seg_ds = b.s-a.s; frac = seg_ds*r
//                     if frac > seg_ds: p = b, ds = seg_ds               (+0x35c)
//                     else:             p = c, ds = frac (NaN too)       (+0x38b)
//       d = sqrt((qz-p.z)^2 + (qx-p.x)^2)                                (+0x3ab)
//       if d < best_d:                                                   (+0x3ce)
//         if start_s > 0 and a.seg > anchor.seg (unsigned): result = anchor with s = anchor.s + 1e-4; stop (+0x46f)
//         best_d = d, best_s = a.s + ds, ratio = (best_s - a.s) / (b.s - a.s),
//         f_k = (b.f_k - a.f_k)*ratio + a.f_k (k = 4, 5, 6), (x, z) = p, seg source = a
//   - dist = sqrt((x-qx)^2 + (z-qz)^2) (+0x4ba; note the x term first here, the z term first in the loop), written
//     before the node; seg = seg source's seg_idx: when no segment won, the u32 at end+8, past the vector.
//   - Every sqrt is sqrtsd unless its argument is < 0 (+0x155, +0x286, +0x3be, +0x4ee), where DCS calls the CRT sqrt
//     instead (-nan(ind) and errno EDOM). The argument is always a sum of two squares (>= +0, +inf or NaN; NaN takes
//     sqrtsd), so that path is never taken; dcs_sqrt keeps it anyway.
//   - The out pad (+0xc) gets a stack slot DCS never wrote (+0x176, +0x52b): no defined value; the replacement leaves
//     the caller's bytes.
// Degenerate routes therefore give, in DCS and here: a winning zero-length segment (len 0, proj 0) -> p = a, r = 0/0
// = NaN, so s and f4..f6 are the default NaN; two nodes with the same s -> frac = 0 <= 0, so p is the projection on
// the infinite line (past b too) and f4..f6 are NaN; s decreasing -> frac > seg_ds clamps to b early.

const EXPECTED_TRANSPORT_ROUTE_PROLOGUE: [u8; 15] = [
    0x48, 0x89, 0x5c, 0x24, 0x18, // mov [rsp+0x18], rbx
    0x4c, 0x89, 0x4c, 0x24, 0x20, // mov [rsp+0x20], r9
    0x56,                         // push rsi
    0x41, 0x54,                   // push r12
    0x41, 0x55,                   // push r13
];

const TRANSPORT_ROUTE_SIGNATURE: [u8; 47] = [
    0x48, 0x89, 0x5c, 0x24, 0x18,
    0x4c, 0x89, 0x4c, 0x24, 0x20,
    0x56, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
    0x48, 0x81, 0xec, 0x10, 0x01, 0x00, 0x00,
    0x48, 0x8b, 0x71, 0x18,
    0x4d, 0x8b, 0xf1,
    0x4c, 0x8b, 0x59, 0x20,
    0x48, 0xb8, 0x25, 0x49, 0x92, 0x24, 0x49, 0x92, 0x24, 0x49,
];

#[repr(C)]
#[derive(Clone, Copy, Debug)]
struct PathNode {
    s: f64,       // +0x00 cumulative arc-length
    seg_idx: u32, // +0x08 waypoint/segment index
    _pad: u32,    // +0x0c padding
    x: f64,       // +0x10 world X
    z: f64,       // +0x18 world Z
    f4: f64,      // +0x20 interpolated parameter 4
    f5: f64,      // +0x28 interpolated parameter 5
    f6: f64,      // +0x30 interpolated parameter 6
}

type TransportRouteFn = extern "C" fn(
    *const u8,
    *mut PathNode,
    *const [f64; 2],
    *mut f64,
    f64,
) -> *mut PathNode;

static ROUTE_TRAMP_PTR: AtomicU64 = AtomicU64::new(0);
static ROUTE_OPT_ACTIVE: AtomicBool = AtomicBool::new(false);
static ROUTE_CALLS: AtomicU64 = AtomicU64::new(0);
static ROUTE_QPC: AtomicU64 = AtomicU64::new(0);

unsafe fn find_transport_route_fn(base: usize, image_size: usize) -> Result<usize, String> {
    let pe_hdr = base + ptr::read_unaligned((base + 0x3c) as *const i32) as usize;
    let num_sections = ptr::read_unaligned((pe_hdr + 6) as *const u16) as usize;
    let opt_hdr_size = ptr::read_unaligned((pe_hdr + 20) as *const u16) as usize;
    let sec_table = pe_hdr + 24 + opt_hdr_size;

    let mut hit: Option<usize> = None;
    for s in 0..num_sections {
        let sh = sec_table + s * 40;
        let chars = ptr::read_unaligned((sh + 36) as *const u32);
        if (chars & 0x2000_0000) == 0 {
            continue;
        }
        let va = ptr::read_unaligned((sh + 12) as *const u32) as usize;
        let vsize = ptr::read_unaligned((sh + 8) as *const u32) as usize;
        if va >= image_size || vsize < TRANSPORT_ROUTE_SIGNATURE.len() {
            continue;
        }
        let len = vsize.min(image_size - va);
        let code = std::slice::from_raw_parts((base + va) as *const u8, len);
        for i in 0..=code.len() - TRANSPORT_ROUTE_SIGNATURE.len() {
            if code[i] == 0x48
                && code[i + 1] == 0x89
                && code[i + 37] == 0x48
                && code[i + 38] == 0xb8
                && code[i..i + TRANSPORT_ROUTE_SIGNATURE.len()] == TRANSPORT_ROUTE_SIGNATURE
            {
                let addr = base + va + i;
                if hit.is_some() {
                    return Err("ambiguous_route_match".to_string());
                }
                hit = Some(addr);
            }
        }
    }
    hit.ok_or_else(|| "route_pattern_not_found".to_string())
}

// IEEE operations with the operand order pinned. LLVM may swap the operands of a commutative fadd / fmul (and the
// NaN it returns is unspecified), while x86 returns the first operand's NaN when both are NaN: DCS's choice is kept
// only with the instruction written out.
#[inline(always)]
fn sd_add(a: f64, b: f64) -> f64 {
    let mut r = a;
    unsafe { std::arch::asm!("addsd {r}, {b}", r = inout(xmm_reg) r, b = in(xmm_reg) b, options(pure, nomem, nostack, preserves_flags)) };
    r
}
#[inline(always)]
fn sd_sub(a: f64, b: f64) -> f64 {
    let mut r = a;
    unsafe { std::arch::asm!("subsd {r}, {b}", r = inout(xmm_reg) r, b = in(xmm_reg) b, options(pure, nomem, nostack, preserves_flags)) };
    r
}
#[inline(always)]
fn sd_mul(a: f64, b: f64) -> f64 {
    let mut r = a;
    unsafe { std::arch::asm!("mulsd {r}, {b}", r = inout(xmm_reg) r, b = in(xmm_reg) b, options(pure, nomem, nostack, preserves_flags)) };
    r
}
#[inline(always)]
fn sd_div(a: f64, b: f64) -> f64 {
    let mut r = a;
    unsafe { std::arch::asm!("divsd {r}, {b}", r = inout(xmm_reg) r, b = in(xmm_reg) b, options(pure, nomem, nostack, preserves_flags)) };
    r
}

extern "C" {
    #[link_name = "sqrt"]
    fn crt_sqrt(x: f64) -> f64;
}

#[cold]
#[inline(never)]
fn crt_sqrt_negative(x: f64) -> f64 {
    unsafe { crt_sqrt(x) }
}

/// DCS's sqrt: sqrtsd, or the CRT sqrt for an argument below zero (never a sum of squares; kept for the record).
#[inline(always)]
fn dcs_sqrt(x: f64) -> f64 {
    if 0.0 > x {
        return crt_sqrt_negative(x);
    }
    let mut r = x;
    unsafe { std::arch::asm!("sqrtsd {r}, {r}", r = inout(xmm_reg) r, options(pure, nomem, nostack, preserves_flags)) };
    r
}

/// sqrt(a*a + b*b) with the a term as the addition's destination.
#[inline(always)]
fn dcs_hypot(a: f64, b: f64) -> f64 {
    dcs_sqrt(sd_add(sd_mul(a, a), sd_mul(b, b)))
}

/// What one segment gives in DCS: its distance d, its point p and the s offset ds.
struct SegmentPoint {
    d: f64,
    px: f64,
    pz: f64,
    ds: f64,
}

#[inline(always)]
fn dcs_segment(a: &PathNode, b: &PathNode, qx: f64, qz: f64) -> SegmentPoint {
    let mut dx = sd_sub(b.x, a.x);
    let mut dz = sd_sub(b.z, a.z);
    let wx = sd_sub(qx, a.x);
    let wz = sd_sub(qz, a.z);
    let len = dcs_sqrt(sd_add(sd_mul(dz, dz), sd_mul(dx, dx)));
    if len > 0.0 {
        let inv = sd_div(1.0, len);
        dx = sd_mul(dx, inv);
        dz = sd_mul(dz, inv);
    }
    let proj = sd_add(sd_mul(dz, wz), sd_mul(dx, wx));
    let (px, pz, ds, ex, ez) = if proj < 0.0 {
        (a.x, a.z, 0.0, wx, wz)
    } else {
        let cx = sd_add(sd_mul(dx, proj), a.x);
        let cz = sd_add(sd_mul(dz, proj), a.z);
        let seg_ds = sd_sub(b.s, a.s);
        let frac = sd_mul(seg_ds, sd_div(proj, len));
        if frac > seg_ds {
            (b.x, b.z, seg_ds, sd_sub(qx, b.x), sd_sub(qz, b.z))
        } else {
            (cx, cz, frac, sd_sub(qx, cx), sd_sub(qz, cz))
        }
    };
    SegmentPoint { d: dcs_hypot(ez, ex), px, pz, ds }
}

// How the replacement stays exact without DCS's arithmetic on every segment.
//
// A regular segment is one whose b.s - a.s is a positive normal finite number. For it DCS's point p is a, b, NaN (a
// NaN d, which never wins) or c with frac <= seg_ds, which bounds r = proj/len by 1 + 4 eps: c is the point of [a, b]
// at r, moved by at most 10 eps |b - a| + eps |c| per axis (+ a subnormal step), and the a / b choices are the
// clamps of the same r. So p lies within a few eps (|q| + |w| + |b - a|) (w = q - a) of the point of [a, b] closest
// to q. For any segment, whatever its s step, p is a, b, NaN or a + dir * proj with proj >= 0: on each axis p is a,
// or beyond a in b's direction, or b.
//
//   - Bands (RouteBounds::skips): both nodes lie, on one axis, beyond q +- (pad + slack), with pad >= best_d (1 +
//     2^-30) for an upper bound best_d of the winner's exact distance. Heading away from q on that axis (b no nearer
//     than a), p is beyond the bound too, for any s step. Heading towards q, the segment must be regular and a (the
//     far node) inside a band of width w = 2^17 q1 (q1 = |qx| + |qz| + 1): then |b - a| < w and |c| < 2 sq + w keep
//     p's error below 2^-31 sq, inside slack = 2^-30 sq (sq = q1 + pad; the bounds' own rounding, 2 eps sq, too).
//     Either way |q - p| >= pad on that axis in exact arithmetic, and rounding is monotonic: DCS's e = fl(q - p) has
//     |e| >= pad, fl(e*e) >= fl(pad*pad) >= S, the sum >= S, and d >= fl(sqrt(S)) = best_d, where S is the sum best_d
//     came from (pad^2 > S). d < best_d is false. A NaN or overflowing scale turns the bands off.
//   - Cheap distance (route_cheap): the old fast path's distance d' from q to [a, b] (t = dot/len_sq clamped to
//     [0, 1]: a 1-Lipschitz clamp, so p' is within 5 eps (|w|1 + |ab|1) + eps |p'| of the closest point). With p's
//     error and the roundings of both distances (each a few eps of |w| + |ab|, which bounds d), |d - d'| <= m =
//     2^-40 (q1 + |w|1 + |ab|1): 2^-40 is 2^8 times the sum of those eps terms, and far above any subnormal effect.
//     Only for regular segments with len_sq >= 2^-900 (DCS's len and r then carry relative errors) and |w|1 + |ab|1
//     <= reach = q1 + 2^20, so m <= m_call = 2^-40 (q1 + reach) (and nothing overflows); otherwise, or for a NaN,
//     DCS's arithmetic. Squared: |d^2 - d'^2| <= 2 m_call max(1, d'^2) + m_call^2.
//     The winner so far is kept as [lo2, hi2] around its exact squared distance (exact: lo2 = hi2 up to fl(d*d)).
//     A segment whose d'^2 minus that bound is >= hi2 loses for sure, one whose d'^2 plus it is < lo2 wins for sure;
//     anything between runs DCS's arithmetic for it and, once, for the winner so far, and compares the exact values.
//     The bound is taken twice for the roundings, and the thresholds carry a 2^-40 margin of their own.
//   - A segment that does not win changes nothing (DCS's scratch globals are read by no one, gate-checked); the
//     winner's outputs are computed at the end with DCS's arithmetic, so they are DCS's bits. Skipping a test is
//     always exact (DCS's arithmetic decides then), so the bands are rebuilt lazily after a run of winners.
/// The bands, as (x, z) pairs: a node is below on an axis when v < lo, above when v > hi; lo_far / hi_far limit the
/// band width for segments heading towards q.
#[derive(Clone, Copy)]
struct RouteBounds {
    lo: std::arch::x86_64::__m128d,
    hi: std::arch::x86_64::__m128d,
    lo_far: std::arch::x86_64::__m128d,
    hi_far: std::arch::x86_64::__m128d,
}

const TWO_POW_M30: f64 = 1.0 / 1_073_741_824.0;
const TWO_POW_M40: f64 = TWO_POW_M30 / 1024.0;

/// b.s - a.s in [DBL_MIN, DBL_MAX] (negative, subnormal, NaN and inf fall outside).
#[inline(always)]
fn route_step_regular(a: &PathNode, b: &PathNode) -> bool {
    let ds = b.s - a.s;
    ds >= f64::MIN_POSITIVE && ds <= f64::MAX
}

impl RouteBounds {
    #[inline(always)]
    fn none() -> RouteBounds {
        use std::arch::x86_64::_mm_set1_pd;
        // SSE2 is baseline on x86_64.
        unsafe {
            let (n, p) = (_mm_set1_pd(f64::NEG_INFINITY), _mm_set1_pd(f64::INFINITY));
            RouteBounds { lo: n, hi: p, lo_far: n, hi_far: p }
        }
    }

    /// The query's part of the bands, once per call: q -+ slack0 (slack0 = 2^-30 q1, q1 = |qx| + |qz| + 1) and the
    /// band width w = 2^17 q1; None when that scale is NaN or overflows (no bands then).
    #[inline(always)]
    fn query(qx: f64, qz: f64, q1: f64) -> Option<[f64; 5]> {
        let (slack0, w) = (q1 * TWO_POW_M30, q1 * 131_072.0);
        if w < f64::INFINITY { Some([qx - slack0, qx + slack0, qz - slack0, qz + slack0, w]) } else { None }
    }

    /// Bands for a winner whose exact distance is at most `best_hi`: q -+ (pad + slack) with pad = best_hi (1 + 2^-30)
    /// and slack = 2^-30 (q1 + pad), i.e. slack0 + best_hi (1 + 2^-30)^2, taken as best_hi (1 + 2^-29 + 2^-52).
    #[inline(always)]
    fn new(q: &Option<[f64; 5]>, best_hi: f64) -> RouteBounds {
        use std::arch::x86_64::{_mm_add_pd, _mm_set1_pd, _mm_setr_pd, _mm_sub_pd};
        let Some([x0, x1, z0, z1, w]) = *q else { return RouteBounds::none() };
        unsafe {
            let off = _mm_set1_pd(best_hi * (1.0 + 2.0 * TWO_POW_M30 + f64::EPSILON));
            let w = _mm_set1_pd(w);
            let lo = _mm_sub_pd(_mm_setr_pd(x0, z0), off);
            let hi = _mm_add_pd(_mm_setr_pd(x1, z1), off);
            RouteBounds { lo, hi, lo_far: _mm_sub_pd(lo, w), hi_far: _mm_add_pd(hi, w) }
        }
    }

    /// True when the segment lies in a band and cannot win, both axes at once. Heading away from q on the band's axis
    /// needs nothing more: DCS's point is a + dir * proj with proj >= 0 (a NaN anywhere gives a NaN d, never a win),
    /// so on that axis it is a or further out, or b. Heading towards q needs a regular s step and the start inside the
    /// band width (the error bound above).
    #[inline(always)]
    fn skips(&self, a: &PathNode, b: &PathNode) -> bool {
        use std::arch::x86_64::*;
        unsafe {
            let va = _mm_loadu_pd(ptr::addr_of!(a.x));
            let vb = _mm_loadu_pd(ptr::addr_of!(b.x));
            // Away: a beyond the bound and b no nearer (so b is beyond it too).
            let (a_lo, a_hi) = (_mm_cmplt_pd(va, self.lo), _mm_cmpgt_pd(va, self.hi));
            let away = _mm_or_pd(_mm_and_pd(a_lo, _mm_cmple_pd(vb, va)), _mm_and_pd(a_hi, _mm_cmpge_pd(vb, va)));
            if _mm_movemask_pd(away) != 0 {
                return true;
            }
            // Towards q: both beyond the bound, the start a (the far node) inside the band width.
            let below = _mm_and_pd(_mm_and_pd(a_lo, _mm_cmplt_pd(vb, self.lo)), _mm_cmpgt_pd(va, self.lo_far));
            let above = _mm_and_pd(_mm_and_pd(a_hi, _mm_cmpgt_pd(vb, self.hi)), _mm_cmplt_pd(va, self.hi_far));
            _mm_movemask_pd(_mm_or_pd(below, above)) != 0 && route_step_regular(a, b)
        }
    }
}

/// The cheap squared distance d'^2 from q to [a, b], or None where |d - d'| <= m_call is not proven (DCS's arithmetic
/// decides there): a segment whose s step is not regular, len_sq < 2^-900, or max(d'^2, len_sq) above `reach2` =
/// (reach / 5)^2. Since |w| <= d' + |ab| (1 + eps), that keeps |w|1 + |ab|1 <= sqrt(2) 3 reach / 5 < reach, so the
/// segment's own m is at most m_call = 2^-40 (q1 + reach); reach < 2^460 keeps every square, product and dot finite
/// (an overflow gives inf, which fails the test). A NaN d'^2 passes here and decides nothing below (both compares
/// false): DCS's arithmetic then.
#[inline(always)]
fn route_cheap(a: &PathNode, b: &PathNode, qx: f64, qz: f64, reach2: f64) -> Option<f64> {
    let (abx, abz, wx, wz) = (b.x - a.x, b.z - a.z, qx - a.x, qz - a.z);
    let len_sq = abx * abx + abz * abz;
    let dot = wx * abx + wz * abz;
    let t = if dot <= 0.0 {
        0.0
    } else if dot >= len_sq {
        1.0
    } else {
        dot / len_sq
    };
    let (ex, ez) = (qx - (a.x + t * abx), qz - (a.z + t * abz));
    let d2 = ex * ex + ez * ez;
    if !(len_sq >= 1.1830521861667747e-271 && d2.max(len_sq) <= reach2) || !route_step_regular(a, b) {
        return None;
    }
    Some(d2)
}

/// Where the result's seg_idx comes from.
#[derive(Clone, Copy, Debug, PartialEq)]
enum RouteSeg {
    /// In the returned node.
    Node,
    /// No segment won: DCS reads the u32 at end + 8, just past the vector.
    PastEnd,
}

const ROUTE_TOO_SHORT: PathNode = PathNode { s: -1.0, seg_idx: u32::MAX, _pad: 0, x: 0.0, z: 0.0, f4: f64::MAX, f5: 0.0, f6: 0.0 };

/// DCS's route projection on `nodes` (the vector [begin, end)), bit for bit; the pad of the returned node means
/// nothing.
#[inline]
fn find_closest_point_fast(nodes: &[PathNode], qx: f64, qz: f64, start_s: f64) -> (PathNode, f64, RouteSeg) {
    let n = nodes.len();
    if n < 2 {
        return (ROUTE_TOO_SHORT, f64::MAX, RouteSeg::Node);
    }

    // std::upper_bound(start_s): advance while !(start_s < s), so a NaN on either side advances.
    let mut lo = 0usize;
    let mut rem = n;
    while rem > 0 {
        let half = rem >> 1;
        let mid = lo + half;
        if !(nodes[mid].s > start_s) {
            lo = mid + 1;
            rem -= half + 1;
        } else {
            rem = half;
        }
    }

    if lo == n {
        let last = nodes[n - 1];
        return (last, dcs_hypot(sd_sub(last.x, qx), sd_sub(last.z, qz)), RouteSeg::Node);
    }

    let (start_i, anchor_i) = if lo == 0 { (0, 1) } else { (lo - 1, lo) };
    let anchor = &nodes[anchor_i];
    let q1 = qx.abs() + qz.abs() + 1.0;
    let bands = RouteBounds::query(qx, qz, q1);
    // The cheap distance's bound for this call: segments with |w|1 + |ab|1 <= reach have |d - d'| <= m_call, so
    // |d^2 - d'^2| <= 2 m_call max(1, d'^2) + m_call^2, taken twice for the roundings: e2(d'^2) <= c1 (1 + d'^2) + c2.
    // A query too far out (m_call >= 1/16, or a NaN) turns the cheap test off: reach2 = -1.
    let reach = q1 + 1_048_576.0;
    let m_call = (q1 + reach) * TWO_POW_M40;
    let (reach2, c1, c2) = if m_call < 0.0625 { ((reach / 5.0) * (reach / 5.0), 4.0 * m_call, 2.0 * m_call * m_call) } else { (-1.0, 0.0, 0.0) };
    let e2 = |d2: f64| c1 * d2.max(1.0) + c2;
    // d'^2 >= lose_at -> d'^2 - e2 >= best_hi2: loses for sure; d'^2 < win_below -> d'^2 + e2 < best_lo2: wins for
    // sure (solved for d'^2 with e2 <= c1 (1 + d'^2) + c2, and a 2^-40 margin for the thresholds' own rounding).
    // 1/(1 - c1) <= 1 + c1 + 2 c1^2 and 1/(1 + c1) >= 1 - c1 for c1 <= 1/4: no division per call.
    let (k_lose, k_win) = ((1.0 + TWO_POW_M40) * (1.0 + c1 + 2.0 * c1 * c1), (1.0 - TWO_POW_M40) * (1.0 - c1));
    let thresholds = |lo2: f64, hi2: f64| ((lo2 - c1 - c2) * k_win, (hi2 + c1 + c2) * k_lose);

    // The winner so far: its segment start (none yet: DCS's DBL_MAX), [best_lo2, best_hi2] around the square of its
    // exact distance (kept squared, so no sqrt sits between one decision and the next), and that distance once
    // computed. None yet: lo2 = DBL_MAX <= DBL_MAX^2, hi2 = inf.
    let mut best_i = usize::MAX;
    let (mut win_below, mut lose_at) = thresholds(f64::MAX, f64::INFINITY);
    let mut best_exact = Some(f64::MAX);
    // The bands follow the winner lazily: after a win the next segment usually wins too, so it goes straight to the
    // cheap test (skipping the band test is always exact) and the bands are rebuilt at the first segment that loses.
    let mut bounds = RouteBounds::none();
    let (mut best_hi2, mut bands_stale) = (f64::INFINITY, false);
    macro_rules! lose {
        () => {{
            if bands_stale {
                bounds = RouteBounds::new(&bands, best_hi2.sqrt());
                bands_stale = false;
            }
            continue;
        }};
    }

    // Read the current route on every call. The game may change a path in place.
    for (k, segment) in nodes[start_i..].windows(2).enumerate() {
        let (a, b) = (&segment[0], &segment[1]);
        if !bands_stale && bounds.skips(a, b) {
            continue; // in a band: cannot win
        }
        let mut sure_win = None;
        if let Some(d2) = route_cheap(a, b, qx, qz, reach2) {
            if d2 >= lose_at {
                lose!(); // loses for sure: d >= the winner's
            }
            if d2 < win_below {
                sure_win = Some(d2); // wins for sure: d < the winner's
            }
        }
        let exact = match sure_win {
            Some(_) => None,
            None => {
                // Too close to call (or not a regular segment): DCS's arithmetic for both.
                let best_d = *best_exact.get_or_insert_with(|| dcs_segment(&nodes[best_i], &nodes[best_i + 1], qx, qz).d);
                let d = dcs_segment(a, b, qx, qz).d;
                if !(d < best_d) {
                    lose!();
                }
                Some(d)
            }
        };
        // A win.
        if start_s > 0.0 && a.seg_idx > anchor.seg_idx {
            let best = PathNode { s: sd_add(anchor.s, 0.0001), ..*anchor };
            return (best, dcs_hypot(sd_sub(best.x, qx), sd_sub(best.z, qz)), RouteSeg::Node);
        }
        best_i = start_i + k;
        best_exact = exact;
        let (lo2, hi2) = match (exact, sure_win) {
            (Some(d), _) => {
                if d == 0.0 {
                    break; // d is never below +0: nothing after can win.
                }
                // fl(d*d) is within 2^-53 of d^2 (relative; a subnormal square is far below c2).
                let d2 = d * d;
                (d2 * (1.0 - 4.0 * f64::EPSILON), d2 * (1.0 + 4.0 * f64::EPSILON))
            }
            (None, Some(d2)) => (d2 - e2(d2), d2 + e2(d2)),
            (None, None) => unreachable!(),
        };
        (win_below, lose_at) = thresholds(lo2, hi2);
        (best_hi2, bands_stale) = (hi2, true);
    }

    let (best, seg) = if best_i == usize::MAX {
        (PathNode { s: f64::MAX, seg_idx: 0, _pad: 0, x: 0.0, z: 0.0, f4: start_s, f5: 0.0, f6: 0.0 }, RouteSeg::PastEnd)
    } else {
        // The winner's outputs with DCS's arithmetic.
        let (a, b) = (&nodes[best_i], &nodes[best_i + 1]);
        let p = dcs_segment(a, b, qx, qz);
        let s = sd_add(a.s, p.ds);
        let ratio = sd_div(sd_sub(s, a.s), sd_sub(b.s, a.s));
        let node = PathNode {
            s,
            seg_idx: a.seg_idx,
            _pad: 0,
            x: p.px,
            z: p.pz,
            f4: sd_add(sd_mul(sd_sub(b.f4, a.f4), ratio), a.f4),
            f5: sd_add(sd_mul(sd_sub(b.f5, a.f5), ratio), a.f5),
            f6: sd_add(sd_mul(sd_sub(b.f6, a.f6), ratio), a.f6),
        };
        (node, RouteSeg::Node)
    };
    let dist = dcs_hypot(sd_sub(best.x, qx), sd_sub(best.z, qz));
    (best, dist, seg)
}

/// The replacement on DCS's arguments. False (nothing written) when the vector is not one DCS's code can be modelled
/// on (end before begin, a length that is not whole nodes, a null begin with nodes): the caller runs DCS's function.
unsafe fn transport_route_fast(this_ptr: *const u8, out_node: *mut PathNode, query_xz: *const [f64; 2], out_dist: *mut f64, start_s: f64) -> bool {
    let begin = ptr::read((this_ptr.add(0x18)) as *const *const PathNode);
    let end = ptr::read((this_ptr.add(0x20)) as *const *const PathNode);
    let byte_len = (end as isize).wrapping_sub(begin as isize);
    let stride = std::mem::size_of::<PathNode>() as isize;
    if byte_len < 0 || byte_len % stride != 0 || (begin.is_null() && byte_len != 0) {
        return false;
    }
    let nodes = if byte_len == 0 { &[][..] } else { std::slice::from_raw_parts(begin, (byte_len / stride) as usize) };
    let q = *query_xz;
    let (node, dist, seg) = find_closest_point_fast(nodes, q[0], q[1], start_s);
    // DCS's order: the distance, then the node (whose seg_idx may come from end + 8). The pad is not written.
    *out_dist = dist;
    let seg_idx = match seg {
        RouteSeg::Node => node.seg_idx,
        RouteSeg::PastEnd => ptr::read_unaligned((end as *const u8).add(8) as *const u32),
    };
    let o = out_node;
    ptr::addr_of_mut!((*o).s).write(node.s);
    ptr::addr_of_mut!((*o).seg_idx).write(seg_idx);
    ptr::addr_of_mut!((*o).x).write(node.x);
    ptr::addr_of_mut!((*o).z).write(node.z);
    ptr::addr_of_mut!((*o).f4).write(node.f4);
    ptr::addr_of_mut!((*o).f5).write(node.f5);
    ptr::addr_of_mut!((*o).f6).write(node.f6);
    true
}

extern "C" fn hook_transport_route(
    this_ptr: *const u8,
    out_node: *mut PathNode,
    query_xz: *const [f64; 2],
    out_dist: *mut f64,
    start_s: f64,
) -> *mut PathNode {
    let tramp = ROUTE_TRAMP_PTR.load(Ordering::Acquire);
    let t0 = qpc_now();
    if ROUTE_OPT_ACTIVE.load(Ordering::Acquire)
        && !this_ptr.is_null()
        && !out_node.is_null()
        && !query_xz.is_null()
        && !out_dist.is_null()
        && unsafe { transport_route_fast(this_ptr, out_node, query_xz, out_dist, start_s) }
    {
        let dt = (qpc_now() - t0).max(0) as u64;
        ROUTE_CALLS.fetch_add(1, Ordering::Relaxed);
        ROUTE_QPC.fetch_add(dt, Ordering::Relaxed);
        return out_node;
    }
    if tramp != 0 {
        let orig: TransportRouteFn = unsafe { std::mem::transmute(tramp) };
        return orig(this_ptr, out_node, query_xz, out_dist, start_s);
    }
    out_node
}

fn try_install_transport_route_opt() -> Option<(*mut u8, String)> {
    let hmod = unsafe { GetModuleHandleA(b"Transport.dll\0".as_ptr()) };
    if hmod.is_null() {
        return None;
    }
    let base = hmod as usize;
    let Some(sz) = (unsafe { pe_image_size(base) }) else {
        return Some((ptr::null_mut(), "skip(bad_pe_image)".to_string()));
    };
    let fn_addr = match unsafe { find_transport_route_fn(base, sz) } {
        Ok(a) => a,
        Err(e) => return Some((ptr::null_mut(), format!("skip({})", e))),
    };
    // By content (any build); the exact 2.9.32.30490 identity keeps its original proof.
    let proof = match unsafe { verify_transport_route(base, sz, fn_addr) } {
        Ok(()) => "content".to_string(),
        Err(e) if unsafe { verified_image_size(base, TRANSPORT_2932.0, TRANSPORT_2932.1) }.is_some() => {
            format!("build_2.9.32[{e}]")
        }
        Err(e) => return Some((ptr::null_mut(), format!("skip({e})"))),
    };
    let tt = fn_addr as *mut u8;
    let detour = hook_transport_route as *const () as usize as u64;
    match unsafe { patch_inline(tt, &EXPECTED_TRANSPORT_ROUTE_PROLOGUE, detour, &ROUTE_TRAMP_PTR) } {
        Ok(()) => {
            ROUTE_OPT_ACTIVE.store(true, Ordering::Release);
            Some((tt, format!("fast_route@0x{:x}(by={})", fn_addr - base, proof)))
        }
        Err(e) => Some((ptr::null_mut(), format!("err({})", e))),
    }
}

const PAGE_EXECUTE_READWRITE: u32 = 0x40;
const MEM_COMMIT: u32 = 0x1000;
const MEM_RESERVE: u32 = 0x2000;
const MEM_RELEASE: u32 = 0x8000;
const GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS: u32 = 0x04;
const GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT: u32 = 0x02;
const GET_MODULE_HANDLE_EX_FLAG_PIN: u32 = 0x01;

#[link(name = "kernel32")]
extern "system" {
    fn GetModuleHandleA(lpModuleName: *const u8) -> *mut c_void;
    fn GetModuleHandleExW(
        dwFlags: u32,
        lpModuleName: *const c_void,
        phModule: *mut *mut c_void,
    ) -> i32;
    fn GetModuleFileNameW(hModule: *mut c_void, lpFilename: *mut u16, nSize: u32) -> u32;
    fn GetProcAddress(hModule: *mut c_void, lpProcName: *const u8) -> *mut c_void;
    fn VirtualProtect(
        lpAddress: *mut c_void,
        dwSize: usize,
        flNewProtect: u32,
        lpflOldProtect: *mut u32,
    ) -> i32;
    fn VirtualAlloc(
        lpAddress: *mut c_void,
        dwSize: usize,
        flAllocationType: u32,
        flProtect: u32,
    ) -> *mut c_void;
    fn VirtualFree(lpAddress: *mut c_void, dwSize: usize, dwFreeType: u32) -> i32;
    fn FlushInstructionCache(
        hProcess: *mut c_void,
        lpBaseAddress: *const c_void,
        dwSize: usize,
    ) -> i32;
    fn GetCurrentProcess() -> *mut c_void;
    fn QueryPerformanceCounter(lpPerformanceCount: *mut i64) -> i32;
    fn QueryPerformanceFrequency(lpFrequency: *mut i64) -> i32;
}

type SndProcessFn = extern "C" fn();
type UpdateSrcFn = extern "C" fn(*mut u8);

#[derive(Clone, Copy, PartialEq, Eq)]
enum CullMode {
    Measure,
    Cull,
    Cull60,
}

impl CullMode {
    fn as_str(self) -> &'static str {
        match self {
            CullMode::Measure => "measure",
            CullMode::Cull => "cull",
            CullMode::Cull60 => "cull60",
        }
    }

    fn uses_cull(self) -> bool {
        matches!(self, CullMode::Cull | CullMode::Cull60)
    }
}

struct Config {
    enabled: bool,
    mode: CullMode,
    max_hz: i64,
    cull_mask: i32,
    safe_margin_m: f64,
    log_interval_sec: i64,
    low_power_pacer: bool,
    pacer_timeout_cycles: u32,
    terrain_lookup_opt: u8,
    /// The terrain mode came from DCSC_CPU_OPT_TERRAIN_MODE (logged in the init line).
    terrain_mode_from_env: bool,
    transport_route_opt: bool,
    zlib_inflate_opt: bool,
    sound_cull: bool,
    ini_path: PathBuf,
    log_path: PathBuf,
}

struct HookState {
    mode: CullMode,
    log_interval_sec: i64,
    log_path: PathBuf,
    addrs: Option<ResolvedAddrs>,
    terrain_opt_wanted: bool,
    terrain_last_probe_qpc: i64,
    terrain_target: *mut u8,
    route_opt_wanted: bool,
    route_last_probe_qpc: i64,
    route_target: *mut u8,
    zlib_opt_wanted: bool,
    zlib_last_probe_qpc: i64,
    zlib_installed: bool,
    qpc_freq: i64,
    window_start_qpc: i64,
    /// The sound counters at the last log line (they only grow; a line reports the difference).
    seen: SndCounters,
    /// This window's engine sample has been asked of the sound thread.
    sample_requested: bool,
}

unsafe impl Send for HookState {}

static STATE: Mutex<Option<HookState>> = Mutex::new(None);
static INIT_LOCK: Mutex<()> = Mutex::new(());
static SND_TRAMP_PTR: AtomicU64 = AtomicU64::new(0);
static UPD_TRAMP_PTR: AtomicU64 = AtomicU64::new(0);
static FRAME_COUNTER_ADDR: AtomicU64 = AtomicU64::new(0);
static HOOK_ACTIVE: AtomicBool = AtomicBool::new(false);
static CULL_ENABLED: AtomicBool = AtomicBool::new(false);
static IN_SND_PROCESS: AtomicBool = AtomicBool::new(false);
/// True once this DLL has pinned itself in memory (it can then never be unloaded while patches point into it).
static DLL_PINNED: AtomicBool = AtomicBool::new(false);
/// Number of `luaopen_dcs_cpu_opt` calls seen in this process (one per Lua state that loads the hook).
static INIT_CALLS: AtomicU64 = AtomicU64::new(0);
/// Number of `DcsCpuOpt_Shutdown` calls seen in this process (one per Lua state close / guard GC).
static LUA_CLOSE_CALLS: AtomicU64 = AtomicU64::new(0);
// Blind-spot audit 2026-11-29 B2: the SND_process hook takes no lock and writes no file. Its counters are atomics
// written by the one thread that runs SND_process (plain loads and stores, no locked instruction) and only ever grow;
// DcsCpuOpt_Tick (DCS's Lua thread, once a second) writes the periodic line from their differences.
#[derive(Clone, Copy, Default, Debug, PartialEq)]
struct SndCounters {
    exec: u64,
    skip: u64,
    total_qpc: u64,
    src_exec: u64,
    src_cull: u64,
}
static SND_CALLS_EXEC: AtomicU64 = AtomicU64::new(0);
static SND_CALLS_SKIP: AtomicU64 = AtomicU64::new(0);
static SND_TOTAL_QPC: AtomicU64 = AtomicU64::new(0);
static SRC_EXEC_COUNT: AtomicU64 = AtomicU64::new(0);
static SRC_CULL_COUNT: AtomicU64 = AtomicU64::new(0);
/// Cull60: the shortest time between two SND_process runs (QPC ticks); 0 = every call runs.
static SND_MIN_DT_QPC: AtomicI64 = AtomicI64::new(0);
static SND_LAST_EXEC_QPC: AtomicI64 = AtomicI64::new(0);

/// One counter step from its only writer thread (no read-modify-write instruction needed).
#[inline]
fn bump(counter: &AtomicU64, n: u64) {
    counter.store(counter.load(Ordering::Relaxed).wrapping_add(n), Ordering::Relaxed);
}

fn snd_counters() -> SndCounters {
    SndCounters {
        exec: SND_CALLS_EXEC.load(Ordering::Relaxed),
        skip: SND_CALLS_SKIP.load(Ordering::Relaxed),
        total_qpc: SND_TOTAL_QPC.load(Ordering::Relaxed),
        src_exec: SRC_EXEC_COUNT.load(Ordering::Relaxed),
        src_cull: SRC_CULL_COUNT.load(Ordering::Relaxed),
    }
}

impl SndCounters {
    fn since(self, before: SndCounters) -> SndCounters {
        SndCounters {
            exec: self.exec.wrapping_sub(before.exec),
            skip: self.skip.wrapping_sub(before.skip),
            total_qpc: self.total_qpc.wrapping_sub(before.total_qpc),
            src_exec: self.src_exec.wrapping_sub(before.src_exec),
            src_cull: self.src_cull.wrapping_sub(before.src_cull),
        }
    }
}

/// Cull60's rate cap at a call: true = skip this call (counted). No lock, no allocation.
fn snd_gate(now: i64) -> bool {
    let min_dt = SND_MIN_DT_QPC.load(Ordering::Relaxed);
    if min_dt <= 0 {
        return false;
    }
    if now - SND_LAST_EXEC_QPC.load(Ordering::Relaxed) < min_dt {
        bump(&SND_CALLS_SKIP, 1);
        return true;
    }
    SND_LAST_EXEC_QPC.store(now, Ordering::Relaxed);
    false
}

/// A run of SND_process: counted with its duration.
fn snd_account(dt_qpc: u64) {
    bump(&SND_CALLS_EXEC, 1);
    bump(&SND_TOTAL_QPC, dt_qpc);
}
static mut CACHED_FRAME: i32 = 0;
static mut CULL_MASK: i32 = 15;
static mut SAFE_MARGIN_M: f64 = 2000.0;

fn qpc_now() -> i64 {
    let mut v: i64 = 0;
    unsafe { QueryPerformanceCounter(&mut v) };
    v
}

fn qpc_freq() -> i64 {
    let mut v: i64 = 1;
    unsafe { QueryPerformanceFrequency(&mut v) };
    v.max(1)
}

fn self_dll_dir() -> PathBuf {
    unsafe {
        let mut hmod: *mut c_void = ptr::null_mut();
        let ok = GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            self_dll_dir as *const () as *const c_void,
            &mut hmod,
        );
        if ok != 0 && !hmod.is_null() {
            let mut buf = [0u16; 1024];
            let len = GetModuleFileNameW(hmod, buf.as_mut_ptr(), buf.len() as u32) as usize;
            if len > 0 && len < buf.len() {
                let path = PathBuf::from(String::from_utf16_lossy(&buf[..len]));
                if let Some(parent) = path.parent() {
                    return parent.to_path_buf();
                }
            }
        }
    }
    PathBuf::from(".")
}

/// Pins this DLL for the life of the process so `FreeLibrary` (e.g. from a closing Lua state) can never unload
/// code that live patches jump into. Idempotent; returns true when the module is pinned.
fn pin_self_module() -> bool {
    if DLL_PINNED.load(Ordering::Acquire) {
        return true;
    }
    let mut hmod: *mut c_void = ptr::null_mut();
    let ok = unsafe {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            pin_self_module as *const () as *const c_void,
            &mut hmod,
        )
    };
    let pinned = ok != 0 && !hmod.is_null();
    if pinned {
        DLL_PINNED.store(true, Ordering::Release);
    }
    pinned
}

fn append_log(path: &PathBuf, line: &str) {
    if let Ok(mut f) = OpenOptions::new().create(true).append(true).open(path) {
        let _ = writeln!(f, "{}", line);
    }
}

/// DcsCpuOpt.log is trimmed at init when it has grown past this (it was never trimmed; one line every 30 s adds up over
/// many sessions). The file is emptied, not rotated (a session is a few hundred lines).
const LOG_TRIM_BYTES: u64 = 4 * 1024 * 1024;

fn trim_log(path: &PathBuf) {
    trim_log_over(path, LOG_TRIM_BYTES);
}

fn trim_log_over(path: &PathBuf, limit: u64) {
    if let Ok(meta) = fs::metadata(path) {
        if meta.len() > limit {
            let _ = fs::write(path, format!("event=log_trimmed was_bytes={}\n", meta.len()));
        }
    }
}

type LogSender = std::sync::mpsc::Sender<(PathBuf, String)>;

/// The lines written from DCS's Lua thread (the periodic line every few seconds, the probes' events in `DcsCpuOpt_Tick`):
/// queued for a small writer thread, so the Lua thread never opens, appends and closes a file (overhead audit
/// 2026-12-08, item 3). If that thread cannot start, the line is written here as before. Lines of the init and shutdown
/// calls stay synchronous (the process may end right after them).
fn append_log_deferred(path: &PathBuf, line: String) {
    static WRITER: std::sync::OnceLock<Option<Mutex<LogSender>>> = std::sync::OnceLock::new();
    let writer = WRITER.get_or_init(|| {
        let (tx, rx) = std::sync::mpsc::channel::<(PathBuf, String)>();
        let spawned = std::thread::Builder::new().name("dcs-cpu-opt-log".into()).spawn(move || {
            while let Ok((path, line)) = rx.recv() {
                append_log(&path, &line);
            }
        });
        spawned.ok().map(|_| Mutex::new(tx))
    });
    if let Some(tx) = writer {
        if let Ok(tx) = tx.lock() {
            if tx.send((path.clone(), line.clone())).is_ok() {
                return;
            }
        }
    }
    append_log(path, &line);
}

fn read_config() -> Config {
    let dll_dir = self_dll_dir();
    let ini_path = dll_dir.join("DcsCpuOpt.ini");
    let log_path = dll_dir.join("DcsCpuOpt.log");
    let text = fs::read_to_string(&ini_path).ok();
    let env_mode = std::env::var("DCSC_CPU_OPT_TERRAIN_MODE").ok();
    parse_config(text.as_deref(), env_mode.as_deref(), ini_path, log_path)
}

/// The Config from DcsCpuOpt.ini's text (None: no ini). Every hook is off unless the ini turns it on; the terrain
/// lookup too (TerrainLookupOpt=1 measured slower than DCS's own lookup in the 2026-12-10 A/B, so it stays opt-in).
fn parse_config(text: Option<&str>, env_mode: Option<&str>, ini_path: PathBuf, log_path: PathBuf) -> Config {
    let mut enabled = false;
    let mut sound_cull = false;
    let mut mode = CullMode::Cull60;
    let mut max_hz: i64 = 60;
    let mut divisor_opt: Option<u32> = None;
    let mut safe_margin_m: f64 = 2000.0;
    let mut log_interval_sec: i64 = 30;
    let mut low_power_pacer = false;
    let mut pacer_timeout_cycles: u32 = 200_000;
    let mut terrain_lookup_opt: u8 = 0;
    let mut transport_route_opt = false;
    let mut zlib_inflate_opt = false;

    if let Some(text) = text {
        // A BOM (an ini saved by hand in an editor that adds one) would hide the first key (audit 2026-12-13).
        let text = text.strip_prefix('\u{feff}').unwrap_or(text);
        for raw in text.lines() {
            let line = raw.trim();
            if line.is_empty() || line.starts_with(';') || line.starts_with('#') || line.starts_with('[') {
                continue;
            }
            if let Some((k, v)) = line.split_once('=') {
                let key = k.trim().to_ascii_lowercase();
                let val = v.trim();
                match key.as_str() {
                    "enabled" => enabled = val == "1",
                    "soundcull" => sound_cull = val == "1",
                    "mode" => {
                        mode = match val.to_ascii_lowercase().as_str() {
                            "measure" => CullMode::Measure,
                            "cull" => CullMode::Cull,
                            _ => CullMode::Cull60,
                        };
                    }
                    "maxhz" => {
                        if let Ok(n) = val.parse::<i64>() {
                            max_hz = n.clamp(30, 240);
                        }
                    }
                    "culldivisor" => {
                        if let Ok(n) = val.parse::<u32>() {
                            divisor_opt = Some(n);
                        }
                    }
                    "safemarginmeters" => {
                        if let Ok(n) = val.parse::<f64>() {
                            safe_margin_m = n.clamp(500.0, 20000.0);
                        }
                    }
                    "logintervalsec" => {
                        if let Ok(n) = val.parse::<i64>() {
                            log_interval_sec = n.clamp(0, 3600);
                        }
                    }
                    "lowpowerpacer" => {
                        low_power_pacer = val == "1";
                    }
                    "pacertimeoutcycles" => {
                        if let Ok(n) = val.parse::<u32>() {
                            pacer_timeout_cycles = n.clamp(10_000, 10_000_000);
                        }
                    }
                    "terrainlookupopt" => {
                        terrain_lookup_opt = parse_terrain_mode(val);
                    }
                    "transportrouteopt" => {
                        transport_route_opt = val == "1";
                    }
                    "zlibinflateopt" => {
                        zlib_inflate_opt = val == "1";
                    }
                    _ => {}
                }
            }
        }
    }

    let default_div = if mode == CullMode::Cull60 { 16 } else { 32 };
    let div = divisor_opt
        .unwrap_or(default_div)
        .clamp(2, 64)
        .next_power_of_two()
        .min(64);
    let cull_mask = (div - 1) as i32;
    let (terrain_lookup_opt, terrain_mode_from_env) = terrain_mode_with_env(terrain_lookup_opt, env_mode);

    Config {
        enabled,
        mode,
        max_hz,
        cull_mask,
        safe_margin_m,
        log_interval_sec,
        low_power_pacer,
        pacer_timeout_cycles,
        terrain_lookup_opt,
        terrain_mode_from_env,
        transport_route_opt,
        zlib_inflate_opt,
        sound_cull,
        ini_path,
        log_path,
    }
}

// The engine sample in the periodic line (state, contexts, voices, sources). Its walk reads the sound engine's source
// lists, which SND_process changes, so only SND_process's own thread may walk them: right after the original returns
// (review 2026-11-29 #1; B2 had moved it to the Lua thread). DcsCpuOpt_Tick asks for a sample with SAMPLE_WANTED, the
// hook takes it and stores it here, and the next line prints the last one stored. No lock and no file in the hook.
type EngineSample = (i32, i32, i32, i32, usize);
/// The addresses the hook walks, set once when the sound hook is installed (a plain atomic load to read).
static SAMPLE_ADDRS: std::sync::OnceLock<ResolvedAddrs> = std::sync::OnceLock::new();
static SAMPLE_WANTED: AtomicBool = AtomicBool::new(false);
/// Even = the values below are whole, odd = being written; 0 = no sample yet.
static SAMPLE_SEQ: AtomicU64 = AtomicU64::new(0);
static SAMPLE_STATE: AtomicI64 = AtomicI64::new(-1);
static SAMPLE_CTX: AtomicI64 = AtomicI64::new(-1);
static SAMPLE_ACTIVE: AtomicI64 = AtomicI64::new(-1);
static SAMPLE_SORTED: AtomicI64 = AtomicI64::new(-1);
static SAMPLE_SOURCES: AtomicU64 = AtomicU64::new(0);

/// Lua thread: ask the sound thread for a sample at its next run.
fn sample_request() {
    SAMPLE_WANTED.store(true, Ordering::Release);
}

/// Sound thread, after SND_process: take a sample if one was asked for. Returns true when it did.
fn sample_serve(walk: impl FnOnce() -> EngineSample) -> bool {
    if !SAMPLE_WANTED.load(Ordering::Acquire) {
        return false;
    }
    SAMPLE_WANTED.store(false, Ordering::Relaxed);
    let (state, ctx, active, sorted, sources) = walk();
    // The only writer: plain stores around an odd sequence number, so a reader can tell a half-written sample.
    let seq = SAMPLE_SEQ.load(Ordering::Relaxed);
    SAMPLE_SEQ.store(seq | 1, Ordering::Relaxed);
    std::sync::atomic::fence(Ordering::Release);
    SAMPLE_STATE.store(state as i64, Ordering::Relaxed);
    SAMPLE_CTX.store(ctx as i64, Ordering::Relaxed);
    SAMPLE_ACTIVE.store(active as i64, Ordering::Relaxed);
    SAMPLE_SORTED.store(sorted as i64, Ordering::Relaxed);
    SAMPLE_SOURCES.store(sources as u64, Ordering::Relaxed);
    SAMPLE_SEQ.store((seq | 1) + 1, Ordering::Release);
    true
}

/// Lua thread: the last sample the sound thread stored, or None when there is none yet (or it is being written).
fn sample_last() -> Option<EngineSample> {
    for _ in 0..3 {
        let s1 = SAMPLE_SEQ.load(Ordering::Acquire);
        if s1 == 0 {
            return None;
        }
        if s1 & 1 == 1 {
            std::hint::spin_loop();
            continue;
        }
        let v = (
            SAMPLE_STATE.load(Ordering::Relaxed) as i32,
            SAMPLE_CTX.load(Ordering::Relaxed) as i32,
            SAMPLE_ACTIVE.load(Ordering::Relaxed) as i32,
            SAMPLE_SORTED.load(Ordering::Relaxed) as i32,
            SAMPLE_SOURCES.load(Ordering::Relaxed) as usize,
        );
        std::sync::atomic::fence(Ordering::Acquire);
        if SAMPLE_SEQ.load(Ordering::Relaxed) == s1 {
            return Some(v);
        }
    }
    None
}

/// Count total nodes across all context 0xb0 source lists. Only on SND_process's thread (see SAMPLE_WANTED).
unsafe fn sample_engine_counts(addrs: &ResolvedAddrs) -> (i32, i32, i32, i32, usize) {
    let state = addrs
        .snd_state
        .map(|a| ptr::read_volatile(a as *const i32))
        .unwrap_or(-1);
    let ctx_count = addrs
        .ctx_count
        .map(|a| ptr::read_volatile(a as *const i32).clamp(0, 8))
        .unwrap_or(0);
    let active_voices = addrs
        .active_voices
        .map(|a| ptr::read_volatile(a as *const i32))
        .unwrap_or(0);
    let sorted_voices = addrs
        .sorted_voices
        .map(|a| ptr::read_volatile(a as *const i32))
        .unwrap_or(0);
    let mut total_sources: usize = 0;
    if let Some(ctx_array) = addrs.ctx_array {
        for i in 0..(ctx_count as usize) {
            let head = (ctx_array + i * CTX_STRIDE + CTX_LIST_OFF) as *const usize;
            let mut cur = ptr::read_volatile(head) as *const usize;
            let mut guard = 0usize;
            while !cur.is_null() && cur != head && guard < 100_000 {
                total_sources += 1;
                cur = ptr::read_volatile(cur) as *const usize;
                guard += 1;
            }
        }
    }
    (state, ctx_count, active_voices, sorted_voices, total_sources)
}

fn flush_window(st: &mut HookState, now_qpc: i64, reason: &str) {
    let now_counters = snd_counters();
    let d = now_counters.since(st.seen);
    st.seen = now_counters;
    let elapsed_s = (now_qpc - st.window_start_qpc) as f64 / st.qpc_freq as f64;
    let total_ms = (d.total_qpc as f64 * 1000.0) / st.qpc_freq as f64;
    let pct_core = if elapsed_s > 0.0 {
        (total_ms / (elapsed_s * 1000.0)) * 100.0
    } else {
        0.0
    };
    let mean_us = if d.exec > 0 {
        (total_ms * 1000.0) / d.exec as f64
    } else {
        0.0
    };
    // Without the sound hook there is no sample (as before); with it, the last one the sound thread took.
    let (snd_state, ctx_count, active_voices, sorted_voices, total_sources) = if st.addrs.is_some() {
        sample_last().unwrap_or((-1, -1, -1, -1, 0))
    } else {
        (-1, -1, -1, -1, 0)
    };
    st.sample_requested = false;
    let (src_exec, src_cull) = (d.src_exec, d.src_cull);
    let cull_pct = if src_exec + src_cull > 0 {
        (src_cull as f64 * 100.0) / ((src_exec + src_cull) as f64)
    } else {
        0.0
    };

    let terr_calls = TERRAIN_CALLS.swap(0, Ordering::Relaxed);
    let terr_qpc = TERRAIN_QPC.swap(0, Ordering::Relaxed);
    let terr_hits = TERRAIN_HITS.swap(0, Ordering::Relaxed);
    let terr_rebuilds = TERRAIN_REBUILDS.swap(0, Ordering::Relaxed);
    let terr_inv_rebuilds = TERRAIN_INV_REBUILDS.swap(0, Ordering::Relaxed);
    let terr_suffix = if !st.terrain_target.is_null() || terr_calls > 0 {
        let terr_ms = (terr_qpc as f64 * 1000.0) / st.qpc_freq as f64;
        let terr_core = if elapsed_s > 0.0 {
            (terr_ms / (elapsed_s * 1000.0)) * 100.0
        } else {
            0.0
        };
        // terr_mode / terr_us (2026-12-10, the A/B of mode 1 against DCS's original): the same counters in both modes,
        // terr_us their exact total (terr_core is rounded to 0.01 %).
        let terr_us = (terr_qpc as f64 * 1_000_000.0) / st.qpc_freq as f64;
        let mode = TERRAIN_MODE.load(Ordering::Relaxed);
        let measure = if mode == 2 {
            format!(
                " terr_set_grow={} terr_grow_calls={} terr_shadow_calls={} terr_shadow={} terr_shadow_miss={} terr_shadow_fail={}",
                TERRAIN_SET_GROW.swap(0, Ordering::Relaxed),
                TERRAIN_GROW_CALLS.swap(0, Ordering::Relaxed),
                TERRAIN_SHADOW_CALLS.swap(0, Ordering::Relaxed),
                TERRAIN_SHADOW_MATCHES.swap(0, Ordering::Relaxed),
                TERRAIN_SHADOW_MISS.swap(0, Ordering::Relaxed),
                TERRAIN_SHADOW_FAIL.swap(0, Ordering::Relaxed),
            )
        } else {
            String::new()
        };
        format!(
            " terr_calls={} terr_core={:.2}% terr_hits={} terr_rebuilds={}/{} terr_mode={} terr_us={:.0}{}",
            terr_calls, terr_core, terr_hits, terr_rebuilds, terr_inv_rebuilds, mode, terr_us, measure
        )
    } else {
        String::new()
    };

    let route_calls = ROUTE_CALLS.swap(0, Ordering::Relaxed);
    let route_qpc = ROUTE_QPC.swap(0, Ordering::Relaxed);
    let route_suffix = if !st.route_target.is_null() || route_calls > 0 {
        let route_ms = (route_qpc as f64 * 1000.0) / st.qpc_freq as f64;
        let route_core = if elapsed_s > 0.0 {
            (route_ms / (elapsed_s * 1000.0)) * 100.0
        } else {
            0.0
        };
        format!(
            " route_calls={} route_core={:.2}%",
            route_calls, route_core
        )
    } else {
        String::new()
    };

    let zlib_fast = zlib_opt::ZLIB_FAST.swap(0, Ordering::Relaxed);
    let zlib_bytes = zlib_opt::ZLIB_FAST_BYTES.swap(0, Ordering::Relaxed);
    let zlib_qpc = zlib_opt::ZLIB_FAST_QPC.swap(0, Ordering::Relaxed);
    let zlib_fallback = zlib_opt::ZLIB_FALLBACK.swap(0, Ordering::Relaxed);
    let zlib_pass = zlib_opt::ZLIB_PASS.swap(0, Ordering::Relaxed);
    let zlib_suffix = if st.zlib_installed || zlib_fast > 0 {
        format!(
            " zlib_fast={} zlib_fast_mb={:.1} zlib_fast_ms={:.1} zlib_fallback={} zlib_pass={}",
            zlib_fast,
            zlib_bytes as f64 / 1_048_576.0,
            (zlib_qpc as f64 * 1000.0) / st.qpc_freq as f64,
            zlib_fallback,
            zlib_pass
        )
    } else {
        String::new()
    };

    let line = format!(
        "event={} mode={} dt_s={:.1} exec={} skip={} snd_core={:.2}% mean_us={:.0} snd_state={} ctx={} voices={}/{} sources={} culled={:.1}%{}{}{}",
        reason,
        st.mode.as_str(),
        elapsed_s,
        d.exec,
        d.skip,
        pct_core,
        mean_us,
        snd_state,
        ctx_count,
        active_voices,
        sorted_voices,
        total_sources,
        cull_pct,
        terr_suffix,
        route_suffix,
        zlib_suffix,
    );
    append_log_deferred(&st.log_path, line);

    st.window_start_qpc = now_qpc;
}

extern "C" fn hook_update_source(src: *mut u8) {
    let tramp = UPD_TRAMP_PTR.load(Ordering::Acquire);
    if tramp == 0 {
        return;
    }

    if CULL_ENABLED.load(Ordering::Acquire)
        && IN_SND_PROCESS.load(Ordering::Relaxed)
        && !src.is_null()
    {
        unsafe {
            let cur_frame = CACHED_FRAME;
            let mask = CULL_MASK;
            let slot = (((src as usize) >> 6) as i32).wrapping_add(cur_frame) & mask;
            if slot != 0 {
                let voice_ptr = ptr::read((src.add(SRC_VOICE_PTR)) as *const *const u8);
                let active_flag = ptr::read((src.add(SRC_ACTIVE_FLAG)) as *const i32);
                let last_frame = ptr::read((src.add(SRC_LAST_FRAME)) as *const i32);
                if voice_ptr.is_null()
                    && active_flag == 0
                    && last_frame != 0
                    && cur_frame.wrapping_sub(last_frame) <= mask
                {
                    let qtree_item = ptr::read((src.add(SRC_QTREE_ITEM)) as *const *const u8);
                    let host_link = ptr::read((src.add(SRC_HOST_LINK)) as *const *const u8);
                    let ctx = ptr::read((src.add(SRC_CTX_PTR)) as *const *const u8);
                    if !qtree_item.is_null()
                        && !host_link.is_null()
                        && !ctx.is_null()
                        && ptr::read(ctx.add(CTX_IS_2D)) == 0
                    {
                        let lx = ptr::read(ctx.add(CTX_LISTENER_X) as *const f64);
                        let lz = ptr::read(ctx.add(CTX_LISTENER_Z) as *const f64);
                        let sx = ptr::read(src.add(SRC_WORLD_X) as *const f64);
                        let sz = ptr::read(src.add(SRC_WORLD_Z) as *const f64);
                        let max_r = ptr::read(src.add(SRC_MAX_RADIUS) as *const f32) as f64;
                        let dx = sx - lx;
                        let dz = sz - lz;
                        let safe_r = (max_r * 4.0).max(500.0) + SAFE_MARGIN_M;
                        if dx * dx + dz * dz > safe_r * safe_r {
                            bump(&SRC_CULL_COUNT, 1);
                            return;
                        }
                    }
                }
            }
            bump(&SRC_EXEC_COUNT, 1);
        }
    }

    let orig: UpdateSrcFn = unsafe { std::mem::transmute(tramp) };
    orig(src);
}

extern "C" fn hook_snd_process() {
    let tramp = SND_TRAMP_PTR.load(Ordering::Acquire);
    if tramp == 0 || !HOOK_ACTIVE.load(Ordering::Acquire) {
        if tramp != 0 {
            let orig: SndProcessFn = unsafe { std::mem::transmute(tramp) };
            orig();
        }
        return;
    }

    // No lock and no file here (blind-spot audit B2): the rate cap and the counters are atomics; the log line is
    // written by DcsCpuOpt_Tick.
    if snd_gate(qpc_now()) {
        return;
    }

    unsafe {
        let fc_addr = FRAME_COUNTER_ADDR.load(Ordering::Relaxed) as usize;
        if fc_addr != 0 {
            CACHED_FRAME = ptr::read(fc_addr as *const i32).wrapping_add(1);
        }
    }
    IN_SND_PROCESS.store(true, Ordering::Relaxed);
    let t0 = qpc_now();
    let orig: SndProcessFn = unsafe { std::mem::transmute(tramp) };
    orig();
    let t1 = qpc_now();
    IN_SND_PROCESS.store(false, Ordering::Relaxed);
    snd_account((t1 - t0).max(0) as u64);
    // The engine sample, on this thread and after the original, when the Lua thread asked for one.
    if let Some(addrs) = SAMPLE_ADDRS.get() {
        sample_serve(|| unsafe { sample_engine_counts(addrs) });
    }
}

unsafe fn patch_inline<const N: usize>(
    target: *mut u8,
    expected: &[u8; N],
    detour: u64,
    original: &AtomicU64,
) -> Result<(), String> {
    let tramp = VirtualAlloc(
        ptr::null_mut(),
        64,
        MEM_COMMIT | MEM_RESERVE,
        PAGE_EXECUTE_READWRITE,
    ) as *mut u8;
    if tramp.is_null() {
        return Err("VirtualAlloc failed for the trampoline".to_string());
    }
    let jmp: [u8; 6] = [0xff, 0x25, 0, 0, 0, 0];
    let resume_addr = (target as usize + N) as u64;
    ptr::copy_nonoverlapping(expected.as_ptr(), tramp, N);
    ptr::copy_nonoverlapping(jmp.as_ptr(), tramp.add(N), jmp.len());
    ptr::copy_nonoverlapping(resume_addr.to_le_bytes().as_ptr(), tramp.add(N + jmp.len()), 8);
    FlushInstructionCache(GetCurrentProcess(), tramp as *const c_void, 64);

    let mut patch = [0x90u8; N];
    patch[..6].copy_from_slice(&jmp);
    patch[6..14].copy_from_slice(&detour.to_le_bytes());
    // Threads can run as soon as the guarded write returns. Publish the callable original first.
    original.store(tramp as u64, Ordering::Release);
    if let Err(reason) = write_guarded_patch(target, &patch, target, expected) {
        // A refused single-site write installed no jump, so no caller can use this trampoline.
        original.store(0, Ordering::Release);
        VirtualFree(tramp as *mut c_void, 0, MEM_RELEASE);
        return Err(format!("guarded patch refused at 0x{:x}: {reason}", target as usize));
    }
    Ok(())
}

/// Attempt to locate and hook `edterrain4.dll` lookup loop (`FUN_15870`).
/// Returns `Some((target, tramp, status_msg))` when `edterrain4.dll` is loaded and patched,
/// or `None` if `edterrain4.dll` is not loaded yet (will be retried lazily).
fn try_install_terrain_opt() -> Option<(*mut u8, String)> {
    let hterr = unsafe { GetModuleHandleA(b"edterrain4.dll\0".as_ptr()) };
    if hterr.is_null() {
        return None;
    }
    let tbase = hterr as usize;
    let Some(tsz) = (unsafe { pe_image_size(tbase) }) else {
        return Some((ptr::null_mut(), "skip(bad_pe_image)".to_string()));
    };
    let (fn_addr, ins_addr) = match unsafe { find_terrain_lookup_fn(tbase, tsz) } {
        Ok(pair) => pair,
        Err(e) => return Some((ptr::null_mut(), format!("skip({})", e))),
    };
    // By content (any build); the exact 2.9.32.30490 identity keeps its original proof.
    let proof = match unsafe { verify_terrain_lookup(tbase, tsz, fn_addr, ins_addr) } {
        Ok(()) => "content".to_string(),
        Err(e) if unsafe { verified_image_size(tbase, EDTERRAIN4_2932.0, EDTERRAIN4_2932.1) }.is_some() => {
            format!("build_2.9.32[{e}]")
        }
        Err(e) => return Some((ptr::null_mut(), format!("skip({e})"))),
    };
    let tt = fn_addr as *mut u8;
    let detour = hook_terrain_lookup as *const () as usize as u64;
    match unsafe { patch_inline(tt, &EXPECTED_TERRAIN_LOOKUP_PROLOGUE, detour, &TERRAIN_TRAMP_PTR) } {
        Ok(()) => {
            TERRAIN_INSERT_PTR.store(ins_addr as u64, Ordering::Release);
            TERRAIN_OPT_ACTIVE.store(true, Ordering::Release);
            // Mode 1 keeps its status text; mode 2 (DCS's original, measured) names itself.
            Some((
                tt,
                if TERRAIN_MODE.load(Ordering::Relaxed) == 2 {
                    format!("measure_orig@0x{:x}(ins=0x{:x},by={})", fn_addr - tbase, ins_addr - tbase, proof)
                } else {
                    format!("flat_hash@0x{:x}(ins=0x{:x},by={})", fn_addr - tbase, ins_addr - tbase, proof)
                },
            ))
        }
        Err(e) => Some((ptr::null_mut(), format!("err({})", e))),
    }
}

/// Attempt to redirect edCore.dll's zlib1.dll inflate imports (`ZlibInflateOpt`).
/// Returns `None` while edCore.dll / zlib1.dll are not loaded yet (retried lazily), otherwise the installed
/// state (if any) and a status string for the log.
fn try_install_zlib_opt() -> Option<(bool, String)> {
    match zlib_opt::try_install() {
        Ok(None) => None,
        Ok(Some(msg)) => Some((true, msg)),
        Err(e) => Some((false, format!("skip({})", e))),
    }
}

/// The sound hooks' addresses and the proof they were taken by: the content gate (any build), or the identity of a
/// build in ED_SOUND_BUILDS when the content gate does not pass there. Refuses otherwise.
unsafe fn resolve_sound(base: usize, snd_export: usize) -> Result<(ResolvedAddrs, String), String> {
    let image_size = pe_image_size(base).ok_or_else(|| "bad_pe_image".to_string())?;
    match verify_sound_code(base, image_size, snd_export) {
        Ok(addrs) => Ok((addrs, "content".to_string())),
        Err(e) => match ed_sound_listed_build(base) {
            Some(build) => Ok((resolve_from_snd_process(base, image_size, snd_export)?, format!("{build}[{e}]"))),
            None => Err(e),
        },
    }
}

fn install_sound(cfg: &Config) -> Result<(ResolvedAddrs, String), String> {
    let hmod = unsafe { GetModuleHandleA(b"ed_sound.dll\0".as_ptr()) };
    if hmod.is_null() {
        return Err("ed_sound.dll not loaded".to_string());
    }
    let base = hmod as usize;

    let snd_target = unsafe { GetProcAddress(hmod, b"SND_process\0".as_ptr()) } as *mut u8;
    if snd_target.is_null() {
        return Err("SND_process export not found".to_string());
    }

    // By content (any build); the 2.9.32 / 2.9.33 identities keep their original proof.
    let (addrs, proof) = unsafe { resolve_sound(base, snd_target as usize)? };
    FRAME_COUNTER_ADDR.store(addrs.frame_counter as u64, Ordering::Release);
    let _ = SAMPLE_ADDRS.set(addrs);

    if cfg.mode.uses_cull() {
        unsafe {
            CULL_MASK = cfg.cull_mask;
            SAFE_MARGIN_M = cfg.safe_margin_m;
            let target = addrs.update_source as *mut u8;
            let detour = hook_update_source as *const () as usize as u64;
            patch_inline(target, &EXPECTED_UPDATE_SRC_PROLOGUE, detour, &UPD_TRAMP_PTR)?;
        }
    }

    let detour = hook_snd_process as *const () as usize as u64;
    // If this second patch is refused, the first stays a pass-through for the rest of the process.
    // Restoring it here would race callers already executing its trampoline.
    unsafe { patch_inline(snd_target, &EXPECTED_SND_PROCESS_PROLOGUE, detour, &SND_TRAMP_PTR)? };
    CULL_ENABLED.store(cfg.mode.uses_cull(), Ordering::Release);
    Ok((addrs, proof))
}

fn install_hook() -> Result<String, String> {
    let cfg = read_config();
    trim_log(&cfg.log_path);
    if !cfg.enabled {
        let msg = format!(
            "event=disabled ini={}",
            cfg.ini_path.display()
        );
        append_log(&cfg.log_path, &msg);
        return Ok(msg);
    }

    if !pin_self_module() {
        return Err("could not pin the module".into());
    }

    let now = qpc_now();
    let (addrs, sound_status) = if cfg.sound_cull {
        match install_sound(&cfg) {
            Ok((addrs, proof)) => (Some(addrs), format!("on(by={proof})")),
            Err(e) => (None, format!("skip({e})")),
        }
    } else {
        (None, "disabled".to_string())
    };

    let pacer_status = if !cfg.low_power_pacer {
        "disabled".to_string()
    } else if !cpu_supports_monitorx() {
        "no_monitorx".to_string()
    } else {
        let hvis = unsafe { GetModuleHandleA(b"Visualizer.dll\0".as_ptr()) };
        if hvis.is_null() {
            "no_visualizer".to_string()
        } else {
            let vbase = hvis as usize;
            match unsafe { pe_image_size(vbase) }
                .ok_or_else(|| "bad_pe".to_string())
                .and_then(|vsz| unsafe { find_visualizer_spin_loop(vbase, vsz) })
            {
                Ok(vaddr) => match unsafe { patch_vis_pacer(vaddr as *mut u8, cfg.pacer_timeout_cycles) } {
                    Ok(()) => format!("mwaitx@0x{:x}(cycles={})", vaddr - vbase, cfg.pacer_timeout_cycles),
                    Err(e) => format!("err({e})"),
                },
                Err(e) => format!("skip({e})"),
            }
        }
    };

    let (terrain_target, terrain_opt_wanted, terrain_status) = if cfg.terrain_lookup_opt != 0 {
        TERRAIN_MODE.store(cfg.terrain_lookup_opt, Ordering::Relaxed);
        match try_install_terrain_opt() {
            Some((tt, msg)) => (tt, false, msg),
            None => (ptr::null_mut(), true, "deferred".to_string()),
        }
    } else {
        (ptr::null_mut(), false, "disabled".to_string())
    };

    let (route_target, route_opt_wanted, route_status) = if cfg.transport_route_opt {
        match try_install_transport_route_opt() {
            Some((rt, msg)) => (rt, false, msg),
            None => (ptr::null_mut(), true, "deferred".to_string()),
        }
    } else {
        (ptr::null_mut(), false, "disabled".to_string())
    };

    let (zlib_installed, zlib_opt_wanted, zlib_status) = if cfg.zlib_inflate_opt {
        match try_install_zlib_opt() {
            Some((inst, msg)) => (inst, false, msg),
            None => (false, true, "deferred".to_string()),
        }
    } else {
        (false, false, "disabled".to_string())
    };

    {
        let mut guard = STATE.lock().unwrap();
        *guard = Some(HookState {
            mode: cfg.mode,
            log_interval_sec: cfg.log_interval_sec,
            log_path: cfg.log_path.clone(),
            addrs,
            terrain_opt_wanted,
            terrain_last_probe_qpc: now,
            terrain_target,
            route_opt_wanted,
            route_last_probe_qpc: now,
            route_target,
            zlib_opt_wanted,
            zlib_last_probe_qpc: now,
            zlib_installed,
            qpc_freq: qpc_freq(),
            window_start_qpc: now,
            seen: snd_counters(),
            sample_requested: false,
        });
    }
    SND_MIN_DT_QPC.store(
        if cfg.mode == CullMode::Cull60 { qpc_freq() / cfg.max_hz.max(1) } else { 0 },
        Ordering::Relaxed,
    );
    HOOK_ACTIVE.store(true, Ordering::Release);

    let msg = format!(
        "event=init version={} sound={} mode={} max_hz={} cull_div={} safe_margin_m={:.0} log_interval_s={} pacer={} terrain={} terrain_mode={}{} route={} zlib={}",
        env!("CARGO_PKG_VERSION"),
        sound_status,
        cfg.mode.as_str(),
        cfg.max_hz,
        cfg.cull_mask + 1,
        cfg.safe_margin_m,
        cfg.log_interval_sec,
        pacer_status,
        terrain_status,
        cfg.terrain_lookup_opt,
        if cfg.terrain_mode_from_env { "(env)" } else { "" },
        route_status,
        zlib_status,
    );
    append_log(&cfg.log_path, &msg);
    Ok(msg)
}

/// Returns true when the hooks are currently installed in this process.
fn hooks_installed() -> bool {
    match STATE.lock() {
        Ok(guard) => guard.is_some(),
        Err(_) => HOOK_ACTIVE.load(Ordering::Acquire),
    }
}

/// Lua C entry point: package.loadlib(dll, 'luaopen_dcs_cpu_opt')()
///
/// Idempotent per process: a second call (a new or re-run Lua state) never patches twice; it only logs
/// `event=init_again`.
#[no_mangle]
pub extern "C" fn luaopen_dcs_cpu_opt(_lua_state: *mut c_void) -> i32 {
    let Ok(_init) = INIT_LOCK.try_lock() else { return 0; };
    let n = INIT_CALLS.fetch_add(1, Ordering::AcqRel) + 1;
    if hooks_installed() {
        let cfg = read_config();
        append_log(
            &cfg.log_path,
            &format!(
                "event=init_again version={} call={} pinned={} hooks_kept=1",
                env!("CARGO_PKG_VERSION"),
                n,
                DLL_PINNED.load(Ordering::Acquire) as u8
            ),
        );
        return 0;
    }
    if let Err(e) = install_hook() {
        let cfg = read_config();
        append_log(&cfg.log_path, &format!("event=init_error msg={}", e));
    }
    0
}

/// Called on DCS's Lua thread by the managed hook. An independent optimization never needs the audio hook.
#[no_mangle]
pub extern "C" fn DcsCpuOpt_Tick(_lua_state: *mut c_void) -> i32 {
    if let Ok(mut state) = STATE.try_lock() {
        if let Some(st) = state.as_mut() {
            let t1 = qpc_now();
            if st.terrain_opt_wanted
                && st.terrain_target.is_null()
                && (t1 - st.terrain_last_probe_qpc) >= st.qpc_freq * 5
            {
                st.terrain_last_probe_qpc = t1;
                if let Some((tt, msg)) = try_install_terrain_opt() {
                    st.terrain_target = tt;
                    st.terrain_opt_wanted = false;
                    append_log_deferred(&st.log_path, format!("event=terrain_init {}", msg));
                }
            }
            if st.route_opt_wanted
                && st.route_target.is_null()
                && (t1 - st.route_last_probe_qpc) >= st.qpc_freq * 5
            {
                st.route_last_probe_qpc = t1;
                if let Some((rt, msg)) = try_install_transport_route_opt() {
                    st.route_target = rt;
                    st.route_opt_wanted = false;
                    append_log_deferred(&st.log_path, format!("event=route_init {}", msg));
                }
            }
            if st.zlib_opt_wanted
                && !st.zlib_installed
                && (t1 - st.zlib_last_probe_qpc) >= st.qpc_freq * 5
            {
                st.zlib_last_probe_qpc = t1;
                if let Some((inst, msg)) = try_install_zlib_opt() {
                    st.zlib_installed = inst;
                    st.zlib_opt_wanted = false;
                    append_log_deferred(&st.log_path, format!("event=zlib_init {}", msg));
                }
            }
            // The periodic line, with or without the sound hook (B2: never from inside SND_process any more). Two
            // seconds before it, once per window, the sound thread is asked for the engine sample the line prints.
            if st.addrs.is_some()
                && !st.sample_requested
                && st.log_interval_sec > 0
                && (t1 - st.window_start_qpc) >= st.qpc_freq * (st.log_interval_sec - 2).max(0)
            {
                st.sample_requested = true;
                sample_request();
            }
            if st.log_interval_sec > 0 && (t1 - st.window_start_qpc) >= st.qpc_freq * st.log_interval_sec {
                flush_window(st, t1, "interval");
            }
        }
    }
    0
}

/// Lua C hook called from the loader's `__gc` guard: package.loadlib(dll, 'DcsCpuOpt_Shutdown')()
///
/// A Lua state closing (or its guard being collected) must not unpatch: the patches stay for the whole process
/// lifetime and this DLL is pinned, so process exit needs no cleanup. It only logs `event=lua_state_closed`.
/// No hooks are installed when pinning fails.
#[no_mangle]
pub extern "C" fn DcsCpuOpt_Shutdown(_lua_state: *mut c_void) -> i32 {
    let n = LUA_CLOSE_CALLS.fetch_add(1, Ordering::AcqRel) + 1;
    let pinned = DLL_PINNED.load(Ordering::Acquire);
    let log_path = match STATE.try_lock() {
        Ok(guard) => guard.as_ref().map(|st| st.log_path.clone()),
        Err(_) => None,
    };
    let log_path = log_path.unwrap_or_else(|| read_config().log_path);
    append_log(
        &log_path,
        &format!(
            "event=lua_state_closed call={} pinned={} hooks_kept={}",
            n,
            pinned as u8,
            pinned as u8
        ),
    );
    0
}

/// A test against the real DCS binaries that cannot run here: said on stderr and, when DCSC_CPU_OPT_SKIP_LOG names a
/// file, appended to it, so scripts/build-dcs-cpu-opt.ps1 lists it as SKIP (not a silent pass).
#[cfg(test)]
fn test_skip(test: &str, why: &str) {
    eprintln!("SKIP {test}: {why}");
    if let Some(log) = std::env::var_os("DCSC_CPU_OPT_SKIP_LOG") {
        if let Ok(mut f) = OpenOptions::new().create(true).append(true).open(log) {
            // One write per line: the tests run in parallel and each appends its own.
            let _ = f.write_all(format!("{test}: {why}\n").as_bytes());
        }
    }
}

/// The DCS install's bin\<name> (DCSC_CPU_OPT_DCS = the install folder; the build script sets it from the app's
/// draft or the Steam / registry install; DCS_ROOT when that is not set), or None after a SKIP when there is none.
#[cfg(test)]
fn test_dcs_file(test: &str, name: &str) -> Option<Vec<u16>> {
    use std::os::windows::ffi::OsStrExt;
    let Some(root) = std::env::var_os("DCSC_CPU_OPT_DCS").or_else(|| std::env::var_os("DCS_ROOT")) else {
        test_skip(test, "no DCS install (DCSC_CPU_OPT_DCS / DCS_ROOT not set)");
        return None;
    };
    let root = PathBuf::from(root);
    let path = root.join("bin").join(name);
    assert!(path.is_file(), "Missing DCS test binary: {}", path.display());
    Some(path.as_os_str().encode_wide().chain([0]).collect())
}

#[cfg(test)]
mod tests {
    // Overhead audit 2026-12-08 (item 3): the Lua thread's log lines go to a writer thread, and a log past the limit is
    // trimmed at init.
    #[test]
    fn deferred_log_lines_reach_the_file_in_order_and_an_oversize_log_is_trimmed() {
        use std::time::{Duration, Instant};
        let dir = std::env::temp_dir().join(format!("dcs_cpu_opt_log_test_{}", std::process::id()));
        let _ = std::fs::create_dir_all(&dir);
        let path = dir.join("DcsCpuOpt.log");
        let _ = std::fs::remove_file(&path);
        for i in 0..5 {
            super::append_log_deferred(&path, format!("event=test n={}", i));
        }
        let want = "event=test n=0\nevent=test n=1\nevent=test n=2\nevent=test n=3\nevent=test n=4\n";
        let start = Instant::now();
        loop {
            let text = std::fs::read_to_string(&path).unwrap_or_default();
            if text == want {
                break;
            }
            assert!(start.elapsed() < Duration::from_secs(5), "the writer thread wrote the five lines in order, got {:?}", text);
            std::thread::sleep(Duration::from_millis(5));
        }
        // Under the limit: untouched. Over it: one line naming the old size.
        super::trim_log_over(&path, 1000);
        assert_eq!(std::fs::read_to_string(&path).unwrap(), want, "a small log is kept");
        super::trim_log_over(&path, 10);
        let trimmed = std::fs::read_to_string(&path).unwrap();
        assert_eq!(trimmed, format!("event=log_trimmed was_bytes={}\n", want.len()), "an oversize log is emptied");
        super::trim_log_over(&dir.join("absent.log"), 0);  // no file: nothing happens
        let _ = std::fs::remove_dir_all(&dir);
    }

    // Blind-spot audit B2: the SND_process hook's gate and counters never wait on STATE (held here by "Tick" writing
    // its line), and the periodic line reports the counters' differences.
    #[test]
    fn snd_hook_takes_no_lock_and_tick_reports_differences() {
        use std::sync::mpsc;
        use std::time::Duration;
        let saved = super::SND_MIN_DT_QPC.load(super::Ordering::Relaxed);
        super::SND_MIN_DT_QPC.store(1000, super::Ordering::Relaxed);
        super::SND_LAST_EXEC_QPC.store(0, super::Ordering::Relaxed);
        let before = super::snd_counters();
        let held = super::STATE.lock().unwrap_or_else(|e| e.into_inner());
        let (tx, rx) = mpsc::channel();
        std::thread::spawn(move || {
            // The sound thread: run at 10_000, skip 10_500, run 11_000, skip 11_999.
            let r = [super::snd_gate(10_000), super::snd_gate(10_500), super::snd_gate(11_000), super::snd_gate(11_999)];
            super::snd_account(30);
            super::snd_account(40);
            super::bump(&super::SRC_EXEC_COUNT, 5);
            super::bump(&super::SRC_CULL_COUNT, 3);
            let _ = tx.send(r);
        });
        let r = rx.recv_timeout(Duration::from_secs(5)).expect("the SND_process path waited on STATE");
        drop(held);
        assert_eq!(r, [false, true, false, true], "Cull60 gate: one run per min_dt");
        let d = super::snd_counters().since(before);
        assert_eq!(d, super::SndCounters { exec: 2, skip: 2, total_qpc: 70, src_exec: 5, src_cull: 3 });
        // Wrapping differences stay right across a counter wrap.
        let a = super::SndCounters { exec: u64::MAX, ..Default::default() };
        let b = super::SndCounters { exec: 1, ..Default::default() };
        assert_eq!(b.since(a).exec, 2);
        super::SND_MIN_DT_QPC.store(0, super::Ordering::Relaxed);
        assert!(!super::snd_gate(1) && !super::snd_gate(2), "no rate cap: every call runs");
        super::SND_MIN_DT_QPC.store(saved, super::Ordering::Relaxed);
    }

    // Review 2026-11-29 #1: the engine sample is walked on the sound thread only when the Lua thread asked for it,
    // without waiting on STATE, and the line prints the last sample stored.
    #[test]
    fn engine_sample_is_walked_on_the_sound_thread_only_when_asked() {
        use std::sync::mpsc;
        use std::time::Duration;
        let held = super::STATE.lock().unwrap_or_else(|e| e.into_inner());
        let start_seq = super::SAMPLE_SEQ.load(super::Ordering::Acquire);
        let (tx, rx) = mpsc::channel();
        let (go_tx, go_rx) = mpsc::channel::<()>();
        let (ready_tx, ready_rx) = mpsc::channel::<()>();
        let sound = std::thread::spawn(move || {
            let me = std::thread::current().id();
            // No request yet: the walk does not run.
            let walked_unasked = super::sample_serve(|| panic!("walked without a request"));
            ready_tx.send(()).unwrap();
            go_rx.recv().unwrap();
            let mut walk_thread = None;
            let served = super::sample_serve(|| {
                walk_thread = Some(std::thread::current().id());
                (1, 2, 3, 4, 567)
            });
            // Served once: the next run without a new request does not walk again.
            let again = super::sample_serve(|| panic!("walked twice for one request"));
            let _ = tx.send((walked_unasked, served, again, walk_thread == Some(me)));
        });
        ready_rx.recv_timeout(Duration::from_secs(5)).expect("the sound thread did not start");
        super::sample_request();
        go_tx.send(()).unwrap();
        let r = rx.recv_timeout(Duration::from_secs(5)).expect("the sample hand-off waited on STATE");
        drop(held);
        sound.join().unwrap();
        assert_eq!(r, (false, true, false, true));
        assert_eq!(super::sample_last(), Some((1, 2, 3, 4, 567)), "the line prints the last sample stored");
        let seq = super::SAMPLE_SEQ.load(super::Ordering::Acquire);
        assert!(seq > start_seq && seq % 2 == 0, "a whole sample has an even sequence number");
    }

    #[test]
    fn refusal_reasons_name_the_thread_and_status_only_where_they_apply() {
        assert_eq!(super::refusal_text(4, 1234, 5), "thread suspension failed, thread_id=1234, status=0x00000005");
        assert_eq!(super::refusal_text(6, 77, 0), "instruction pointer inside patch, thread_id=77");
        assert_eq!(super::refusal_text(7, 0, 0), "expected bytes changed");
        assert_eq!(super::refusal_text(8, 0, 0x57), "page protection change failed, status=0x00000057");
        assert_eq!(super::refusal_text(9, 0, 0x102), "another code write did not end in time, status=0x00000102");
        assert_eq!(super::refusal_text(99, 1, 2), "reason unavailable");
    }

    // Review 2026-12-22: the engine and this DLL both suspend every other thread to write code. Two that suspend each
    // other never run again, so both take the process's one lock (patch_threads.h WriterLock) first.
    #[test]
    fn a_guarded_patch_waits_for_the_engines_code_write() {
        use std::sync::mpsc::channel;
        use std::time::{Duration, Instant};
        #[link(name = "kernel32")]
        extern "system" {
            fn CreateMutexW(attributes: *const c_void, owner: i32, name: *const u16) -> *mut c_void;
            fn ReleaseMutex(mutex: *mut c_void) -> i32;
            fn WaitForSingleObject(object: *mut c_void, ms: u32) -> u32;
            fn CloseHandle(object: *mut c_void) -> i32;
        }
        let (held, is_held) = channel();
        let engine = std::thread::spawn(move || unsafe {
            let name: Vec<u16> = format!("Local\\DcsControl.CodeWriter.{}\0", std::process::id()).encode_utf16().collect();
            let mutex = CreateMutexW(ptr::null(), 0, name.as_ptr());
            assert!(!mutex.is_null());
            assert_eq!(WaitForSingleObject(mutex, 10_000), 0);
            held.send(Instant::now()).unwrap();
            std::thread::sleep(Duration::from_millis(300));
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        });
        let since = is_held.recv().unwrap();
        let mut code = [0u8; 16];
        let expected = [0u8; 2];
        let mut failure = super::GuardFailure::default();
        let done = unsafe {
            super::DcsCpuOpt_WriteGuardedPatch(code.as_mut_ptr(), [0x90u8, 0x90].as_ptr(), 2, code.as_ptr(), expected.as_ptr(), 2, &mut failure)
        };
        let waited = since.elapsed();
        engine.join().unwrap();
        assert_eq!((done, code[0]), (1, 0x90), "kind {}", failure.kind);
        assert!(waited >= Duration::from_millis(250), "the patch was written after {waited:?}, inside the engine's write");
    }

    use super::*;

    const DONT_RESOLVE_DLL_REFERENCES: u32 = 0x0000_0001;

    #[link(name = "kernel32")]
    extern "system" {
        fn LoadLibraryExW(lpLibFileName: *const u16, hFile: *mut c_void, dwFlags: u32) -> *mut c_void;
        fn FreeLibrary(hLibModule: *mut c_void) -> i32;
    }

    // A PE header with the given identity, for the build gate.
    fn fake_pe(timestamp: u32, size: u32) -> Vec<u8> {
        let mut b = vec![0u8; 0x200];
        b[0] = b'M';
        b[1] = b'Z';
        b[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        b[0x80..0x84].copy_from_slice(b"PE  ");
        b[0x88..0x8c].copy_from_slice(&timestamp.to_le_bytes());
        b[0xd0..0xd4].copy_from_slice(&size.to_le_bytes());
        b
    }

    // The identities that keep their original proof when the content gate does not pass.
    #[test]
    fn ed_sound_listed_builds_are_2932_and_2933_only() {
        let build = |t: u32, s: u32| unsafe { ed_sound_listed_build(fake_pe(t, s).as_ptr() as usize) };
        assert_eq!(build(0x6ae7205a, 0xd0c4000), Some("build_2.9.32"), "DCS 2.9.32.30490");
        assert_eq!(build(0x6b127b3f, 0xd0c4000), Some("build_2.9.33"), "DCS 2.9.33.31054");
        assert_eq!(build(0x6b127b3f, 0xd0c5000), None, "2.9.33's stamp with another size");
        assert_eq!(build(0x6b127b40, 0xd0c4000), None, "another build");
        assert_eq!(build(0x6acb8057, 0xd0c4000), None, "2.9.31: never checked for these hooks");
    }

    // The SND_process signature is taken when found once; two copies refuse, none refuses.
    #[test]
    fn snd_process_signature_found_once_and_two_copies_refuse() {
        unsafe {
            let mut img = fake_image(&[]);
            assert_eq!(find_snd_process_fn(img.as_ptr() as usize, img.len()), Err("snd_process_pattern_not_found".to_string()));
            img[0x1180..0x1180 + SND_PROCESS_SIGNATURE.len()].copy_from_slice(&SND_PROCESS_SIGNATURE);
            let base = img.as_ptr() as usize;
            assert_eq!(find_snd_process_fn(base, img.len()), Ok(base + 0x1180));
            // Without its whole-function check (no .pdata here) the gate refuses even the one match.
            assert_eq!(verify_sound_code(base, img.len(), base + 0x1180).err(), Some("snd_process_no_unwind_extent".to_string()));
            img[0x2380..0x2380 + SND_PROCESS_SIGNATURE.len()].copy_from_slice(&SND_PROCESS_SIGNATURE);
            let base = img.as_ptr() as usize;
            assert_eq!(find_snd_process_fn(base, img.len()), Err("ambiguous_snd_process_match".to_string()));
            assert_eq!(verify_sound_code(base, img.len(), base + 0x1180).err(), Some("ambiguous_snd_process_match".to_string()));
        }
    }

    // The content gate on the installed ed_sound.dll: it passes on the analysed build and finds the same addresses the
    // scan (and, on 2.9.32 / 2.9.33, the identity path) uses; a changed copy refuses, and on an unlisted identity the
    // refusal stands.
    #[test]
    fn sound_gate_on_the_installed_ed_sound_dll() {
        const TEST: &str = "sound_gate_on_the_installed_ed_sound_dll";
        let Some(path) = test_dcs_file(TEST, "ed_sound.dll") else { return };
        unsafe {
            let hmod = LoadLibraryExW(path.as_ptr(), ptr::null_mut(), DONT_RESOLVE_DLL_REFERENCES);
            assert!(!hmod.is_null(), "LoadLibraryExW failed for ed_sound.dll");
            let live = hmod as usize;
            let snd_rva = GetProcAddress(hmod, b"SND_process\0".as_ptr()) as usize - live;
            assert!(snd_rva > 0 && snd_rva < 0x100_0000, "SND_process export not found");
            let live_size = pe_image_size(live).unwrap();
            let live_gate = verify_sound_code(live, live_size, live + snd_rva);
            let live_scan = resolve_from_snd_process(live, live_size, live + snd_rva);
            let mut img = copy_image(live);
            FreeLibrary(hmod);
            let size = img.len();
            let base = img.as_ptr() as usize;
            let snd = base + snd_rva;
            let rel = |a: ResolvedAddrs, b: usize| (a.update_source - b, a.frame_counter - b, a.snd_state.map(|x| x - b),
                a.ctx_count.map(|x| x - b), a.ctx_array.map(|x| x - b), a.active_voices.map(|x| x - b), a.sorted_voices.map(|x| x - b));
            let addrs = match verify_sound_code(base, size, snd) {
                Ok(a) => a,
                Err(e) => {
                    assert_ne!(stamp_of(&img), 0x6b127b3f, "DCS 2.9.33.31054 ed_sound.dll refused: {e}");
                    return test_skip(TEST, &format!("the installed ed_sound.dll is not the analysed code: {e}"));
                }
            };
            assert_eq!(live_gate.map(|a| rel(a, live)), Ok(rel(addrs, base)), "the copy reads as the module");
            assert_eq!(live_scan.map(|a| rel(a, live)), Ok(rel(addrs, base)), "the gate finds the scan's targets");
            assert_eq!(find_snd_process_fn(base, size), Ok(snd));
            println!("SND_process RVA 0x{snd_rva:x}, update_source RVA 0x{:x}, stamp 0x{:x}", addrs.update_source - base, stamp_of(&img));
            if ed_sound_listed_build(base).is_some() {
                // The targets the identity path took on 2.9.32 / 2.9.33 (0.7.5): the content path takes the same.
                assert_eq!(
                    rel(addrs, base),
                    (0x8d40, 0x3ad68, Some(0x3ad70), Some(0x3ad74), Some(0x3d370), Some(0x3ad80), Some(0x3ad84)),
                    "the analysed RVAs"
                );
                assert_eq!(resolve_sound(base, snd).map(|(a, p)| (rel(a, base), p)), Ok((rel(addrs, base), "content".to_string())));
            }

            let check = |img: &Vec<u8>| verify_sound_code(img.as_ptr() as usize, size, img.as_ptr() as usize + snd_rva).err();
            let upd = addrs.update_source - base;
            let worker = masked_target(addrs.update_source, UPDATE_SOURCE_CALLEES[0].0, 0) - base;
            let flip = |img: &mut Vec<u8>, at: usize, want: &str| {
                img[at] ^= 0x08;
                assert_eq!(check(img).as_deref(), Some(want), "byte 0x{at:x}");
                img[at] ^= 0x08;
                assert_eq!(check(img), None);
            };
            // Hashed bytes: the context stride (imul rbp, rax, 0x388 at +0x8f), the source frame field (+0x1b8 in
            // update_source's cmp at +0x2d), a byte of the worker.
            assert_eq!(img[snd_rva + 0x92..snd_rva + 0x94], [0x88, 0x03]);
            flip(&mut img, snd_rva + 0x92, "snd_process_body_changed");
            assert_eq!(img[upd + 0x2f..upd + 0x31], [0xb8, 0x01]);
            flip(&mut img, upd + 0x2f, "update_source_body_changed");
            flip(&mut img, worker + 0x10, "source_worker_body_changed");
            if let Some(build) = ed_sound_listed_build(base) {
                // On its own identity a changed copy keeps the original proof, and says so (as in 0.7.5).
                img[snd_rva + 0x92] ^= 0x08;
                let b = img.as_ptr() as usize;
                assert_eq!(resolve_sound(b, b + snd_rva).map(|(_, p)| p), Ok(format!("{build}[snd_process_body_changed]")));
                img[snd_rva + 0x92] ^= 0x08;
            }

            // A displacement moved: one update_source call elsewhere, the frame counter read elsewhere.
            let bump = |img: &mut Vec<u8>, at: usize, by: i32, want: &str| {
                let d = i32::from_le_bytes(img[at..at + 4].try_into().unwrap());
                img[at..at + 4].copy_from_slice(&(d + by).to_le_bytes());
                assert_eq!(check(img).as_deref(), Some(want), "disp 0x{at:x}");
                img[at..at + 4].copy_from_slice(&d.to_le_bytes());
                assert_eq!(check(img), None);
            };
            bump(&mut img, snd_rva + SND_UPDATE_SOURCE_CALLS[0] as usize, 0x10, "snd_update_source_calls_differ");
            bump(&mut img, upd + UPDATE_SOURCE_FRAME_READ as usize, 4, "snd_frame_counter_differs");

            // A second copy of SND_process's signature refuses (ambiguous).
            let copy: Vec<u8> = img[snd_rva..snd_rva + SND_PROCESS_SIGNATURE.len()].to_vec();
            let other = snd_rva + 0x10000;
            let saved: Vec<u8> = img[other..other + copy.len()].to_vec();
            img[other..other + copy.len()].copy_from_slice(&copy);
            assert_eq!(check(&img).as_deref(), Some("ambiguous_snd_process_match"));
            img[other..other + copy.len()].copy_from_slice(&saved);

            // Another build (an unlisted identity): the content gate alone decides. Unchanged code passes; a changed
            // byte refuses, where the listed identity would keep its original proof.
            let pe = u32::from_le_bytes(img[0x3c..0x40].try_into().unwrap()) as usize;
            img[pe + 8..pe + 12].copy_from_slice(&0x7000_0001u32.to_le_bytes());
            let base = img.as_ptr() as usize;
            assert_eq!(ed_sound_listed_build(base), None);
            assert_eq!(resolve_sound(base, base + snd_rva).map(|(_, p)| p), Ok("content".to_string()));
            img[snd_rva + 0x92] ^= 0x08;
            let base = img.as_ptr() as usize;
            assert_eq!(resolve_sound(base, base + snd_rva).err().as_deref(), Some("snd_process_body_changed"));
        }
    }

    #[test]
    fn find_real_visualizer_spin_loop() {
        let Some(path) = test_dcs_file("find_real_visualizer_spin_loop", "Visualizer.dll") else { return };
        unsafe {
            let hmod = LoadLibraryExW(path.as_ptr(), ptr::null_mut(), DONT_RESOLVE_DLL_REFERENCES);
            assert!(!hmod.is_null(), "LoadLibraryExA failed for Visualizer.dll");
            let base = hmod as usize;
            let image_size = pe_image_size(base).expect("pe_image_size failed for Visualizer.dll");
            let addr = find_visualizer_spin_loop(base, image_size)
                .expect("find_visualizer_spin_loop failed");
            assert!([0xba8c0, 0xbac30].contains(&(addr - base)), "Unexpected Visualizer wait site: 0x{:x}", addr - base);
            FreeLibrary(hmod);
        }
    }

    #[test]
    fn pacer_stub_jump_targets_exact() {
        let resume = 0x1122_3344_5566_7788;
        let stub = build_mwaitx_pacer_stub(resume, 200_000);
        assert_eq!(19isize + (stub[18] as i8) as isize, 39); // je restore
        assert_eq!(24isize + (stub[23] as i8) as isize, 39); // jb restore
        assert_eq!(&stub[39..42], &[0x5b, 0x5a, 0x59]);
        assert_eq!(&stub[42..48], &[0xff, 0x25, 0, 0, 0, 0]);
        assert_eq!(u64::from_le_bytes(stub[48..].try_into().unwrap()), resume);
        let mut loop_bytes = EXPECTED_VIS_SPIN_LOOP;
        let base = 0x1_0000_0000;
        let near_stub = base - 0x1_0000;
        let jump = pacer_jump(base + VIS_PAUSE_OFFSET, near_stub).unwrap();
        let displacement = i32::from_le_bytes(jump[1..5].try_into().unwrap());
        assert_eq!((base + VIS_PAUSE_OFFSET + 5) as i64 + displacement as i64, near_stub as i64);
        assert!(pacer_jump(base + VIS_PAUSE_OFFSET, base + 0x9000_0000).is_none());
        loop_bytes[VIS_PAUSE_OFFSET..VIS_PAUSE_OFFSET + jump.len()].copy_from_slice(&jump);
        let callback_return = 20;
        let callback_landing = (callback_return + 2) as i8 + (loop_bytes[callback_return + 1] as i8);
        assert_eq!(callback_landing, 28);
        assert_eq!(&loop_bytes[..VIS_PAUSE_OFFSET], &EXPECTED_VIS_SPIN_LOOP[..VIS_PAUSE_OFFSET]);
        assert_eq!(&loop_bytes[callback_landing as usize..], &EXPECTED_VIS_SPIN_LOOP[28..]);
        assert_eq!(VIS_RESUME_OFFSET, 30);
    }

    #[test]
    fn guarded_write_checks_full_signature_before_touching_the_patch() {
        let expected = EXPECTED_VIS_SPIN_LOOP;
        let patch = [0x90u8; 6];
        unsafe {
            let mem = VirtualAlloc(ptr::null_mut(), 64, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE) as *mut u8;
            assert!(!mem.is_null());
            ptr::copy_nonoverlapping(expected.as_ptr(), mem, expected.len());
            // Change a byte outside the overwritten range.
            *mem.add(17) = 0x90;
            let site = mem.add(VIS_PAUSE_OFFSET);
            let mut failure = GuardFailure::default();
            let refused = DcsCpuOpt_WriteGuardedPatch(site, patch.as_ptr(), patch.len(), mem, expected.as_ptr(), expected.len(), &mut failure);
            let refusal_kind = failure.kind;
            let unchanged = std::slice::from_raw_parts(site, patch.len()) == &expected[VIS_PAUSE_OFFSET..VIS_PAUSE_OFFSET + patch.len()];
            *mem.add(17) = expected[17];
            let accepted = DcsCpuOpt_WriteGuardedPatch(site, patch.as_ptr(), patch.len(), mem, expected.as_ptr(), expected.len(), &mut failure);
            let applied = std::slice::from_raw_parts(site, patch.len()) == patch;
            VirtualFree(mem as *mut c_void, 0, MEM_RELEASE);
            assert_eq!(refused, 0);
            assert_eq!(refusal_kind, 7);
            assert!(unchanged);
            assert_eq!(accepted, 1);
            assert!(applied);
        }
    }

    #[test]
    fn flat_u32_map_handles_edge_keys_and_collisions() {
        let mut m = FlatU32Map::default();
        m.reset_with_capacity(64);
        for k in 0..64u32 {
            m.insert(k * 7, k + 100);
        }
        m.insert(u32::MAX, 42);
        for k in 0..64u32 {
            assert_eq!(m.get(k * 7), k + 100);
            assert_eq!(m.get(k * 7 + 1), u32::MAX);
        }
        assert_eq!(m.get(u32::MAX), 42);
    }

    #[test]
    fn find_terrain_lookup_from_dumped_bytes() {
        let Some(dump) = std::env::var_os("DCSC_CPU_OPT_TERRAIN_DUMP") else { return };
        let bytes = fs::read(dump).expect("read terrain test dump");
        let base = 0x1_8000_0000usize;
        let hit = unsafe {
            find_terrain_lookup_in_slice(&bytes, base + 0x15860, base, 0x50_0000)
                .expect("scan failed")
                .expect("pattern not found")
        };
        assert_eq!(hit.0 - base, 0x15870, "FUN_15870 RVA");
        assert_eq!(hit.1 - base, 0x105f0, "insert_set RVA");
    }

    // --- Content gates (terrain lookup, ground routes) ---

    /// A copy of a mapped image: every readable page, zeros elsewhere (edterrain4's packer leaves some pages closed).
    unsafe fn copy_image(base: usize) -> Vec<u8> {
        #[repr(C)]
        struct Mbi {
            base: usize,
            alloc_base: usize,
            alloc_protect: u32,
            partition: u16,
            region: usize,
            state: u32,
            protect: u32,
            kind: u32,
        }
        extern "system" {
            fn VirtualQuery(addr: *const c_void, info: *mut Mbi, len: usize) -> usize;
        }
        let size = pe_image_size(base).expect("PE image");
        let mut out = vec![0u8; size];
        let mut at = 0usize;
        while at < size {
            let mut mbi: Mbi = std::mem::zeroed();
            assert!(VirtualQuery((base + at) as *const c_void, &mut mbi, std::mem::size_of::<Mbi>()) != 0);
            let end = (mbi.base + mbi.region - base).min(size);
            if mbi.state == 0x1000 && mbi.protect & 0x101 == 0 && mbi.protect != 0 {
                ptr::copy_nonoverlapping((base + at) as *const u8, out.as_mut_ptr().add(at), end - at);
            }
            at = end;
        }
        out
    }

    fn stamp_of(img: &[u8]) -> u32 {
        let pe = u32::from_le_bytes(img[0x3c..0x40].try_into().unwrap()) as usize;
        u32::from_le_bytes(img[pe + 8..pe + 12].try_into().unwrap())
    }

    // Every masked displacement of the route function is one the gate checks, and the lookup's only mask is its insert
    // call: a mask without a check would let a relink point it anywhere.
    #[test]
    fn content_gate_masks_are_all_checked() {
        let mut checked: Vec<u16> = ROUTE_CONSTANTS.iter().map(|c| c.0)
            .chain(ROUTE_SCRATCH.iter().map(|s| s.0))
            .chain(ROUTE_SQRT_CALLS.iter().copied())
            .collect();
        checked.sort_unstable();
        assert_eq!(checked, TRANSPORT_ROUTE_GATE.masks);
        assert_eq!(TERRAIN_LOOKUP_GATE.masks, [TERRAIN_INSERT_CALL_AT]);
        assert_eq!(f64::from_bits(ROUTE_CONSTANTS[0].1), f64::MAX);
        assert_eq!(f64::from_bits(ROUTE_CONSTANTS[1].1), 1.0);
        assert_eq!(f64::from_bits(ROUTE_CONSTANTS[2].1), 0.0001);
    }

    #[test]
    fn masked_fnv_ignores_only_the_masked_bytes() {
        let code: Vec<u8> = (0u8..32).collect();
        let h = masked_fnv(&code, &[4, 20]);
        let mut moved = code.clone();
        moved[4..8].copy_from_slice(&[9, 9, 9, 9]);
        moved[20..24].copy_from_slice(&[1, 2, 3, 4]);
        assert_eq!(masked_fnv(&moved, &[4, 20]), h, "displacements may move");
        for i in [0, 3, 8, 19, 24, 31] {
            let mut changed = code.clone();
            changed[i] ^= 1;
            assert_ne!(masked_fnv(&changed, &[4, 20]), h, "byte {i} is hashed");
        }
        assert_eq!(masked_fnv(&[], &[]), 0xcbf2_9ce4_8422_2325);
    }

    /// A minimal PE32+ image: one code section at 0x1000 (0x3000 bytes), .pdata `entries` at 0x4000 and their unwind
    /// infos at 0x5000.
    fn fake_image(entries: &[(u32, u32, Option<u32>)]) -> Vec<u8> {
        let mut b = vec![0u8; 0x6000];
        b[0] = b'M';
        b[1] = b'Z';
        b[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        b[0x80..0x84].copy_from_slice(b"PE\0\0");
        b[0x86..0x88].copy_from_slice(&1u16.to_le_bytes()); // sections
        b[0x94..0x96].copy_from_slice(&0xf0u16.to_le_bytes()); // optional header size
        let opt = 0x98;
        b[opt..opt + 2].copy_from_slice(&0x20bu16.to_le_bytes());
        b[opt + 56..opt + 60].copy_from_slice(&0x6000u32.to_le_bytes()); // SizeOfImage
        b[opt + 108..opt + 112].copy_from_slice(&16u32.to_le_bytes());
        b[opt + 112 + 24..opt + 116 + 24].copy_from_slice(&0x4000u32.to_le_bytes());
        b[opt + 116 + 24..opt + 120 + 24].copy_from_slice(&((entries.len() * 12) as u32).to_le_bytes());
        let sh = opt + 0xf0;
        b[sh..sh + 5].copy_from_slice(b".text");
        b[sh + 8..sh + 12].copy_from_slice(&0x3000u32.to_le_bytes());
        b[sh + 12..sh + 16].copy_from_slice(&0x1000u32.to_le_bytes());
        b[sh + 36..sh + 40].copy_from_slice(&0x6000_0020u32.to_le_bytes());
        for (i, &(begin, end, parent)) in entries.iter().enumerate() {
            let u = 0x5000 + i * 0x20;
            let e = 0x4000 + i * 12;
            b[e..e + 4].copy_from_slice(&begin.to_le_bytes());
            b[e + 4..e + 8].copy_from_slice(&end.to_le_bytes());
            b[e + 8..e + 12].copy_from_slice(&(u as u32).to_le_bytes());
            match parent {
                None => b[u] = 1,
                Some(p) => {
                    b[u] = 1 | (4 << 3); // UNW_FLAG_CHAININFO, no codes: the parent follows at +4
                    let pi = entries.iter().position(|x| x.0 == p).unwrap();
                    let pu = 0x5000 + pi * 0x20;
                    b[u + 4..u + 8].copy_from_slice(&p.to_le_bytes());
                    b[u + 8..u + 12].copy_from_slice(&entries[pi].1.to_le_bytes());
                    b[u + 12..u + 16].copy_from_slice(&(pu as u32).to_le_bytes());
                }
            }
        }
        b
    }

    #[test]
    fn function_extent_merges_chained_entries_and_refuses_gaps() {
        unsafe {
            let img = fake_image(&[(0x1000, 0x1040, None), (0x1040, 0x1080, Some(0x1000)), (0x1080, 0x10a0, Some(0x1040)),
                (0x10a0, 0x10c0, None)]);
            let base = img.as_ptr() as usize;
            assert_eq!(function_extent(base, img.len(), 0x1000), Some(0xa0), "chain of chains merged, next function not");
            assert_eq!(function_extent(base, img.len(), 0x10a0), Some(0x20));
            assert_eq!(function_extent(base, img.len(), 0x1040), None, "a chained piece is not a function");
            let gap = fake_image(&[(0x1000, 0x1040, None), (0x1050, 0x1080, Some(0x1000))]);
            assert_eq!(function_extent(gap.as_ptr() as usize, gap.len(), 0x1000), None, "a gap refuses");
            let gate = FnGate { len: 0xa0, hash: masked_fnv(&img[0x1000..0x10a0], &[]), masks: &[] };
            assert!(verify_function(base, img.len(), base + 0x1000, &gate, "f").is_ok());
            let short = FnGate { len: 0x40, ..gate };
            assert_eq!(verify_function(base, img.len(), base + 0x1000, &short, "f"), Err("f_extent_0xa0".to_string()));
        }
    }

    // Two copies of a signature refuse: the gate never picks one.
    #[test]
    fn ambiguous_signatures_refuse() {
        unsafe {
            let mut img = fake_image(&[]);
            img[0x1100..0x1100 + TRANSPORT_ROUTE_SIGNATURE.len()].copy_from_slice(&TRANSPORT_ROUTE_SIGNATURE);
            let base = img.as_ptr() as usize;
            assert_eq!(find_transport_route_fn(base, img.len()), Ok(base + 0x1100));
            img[0x2100..0x2100 + TRANSPORT_ROUTE_SIGNATURE.len()].copy_from_slice(&TRANSPORT_ROUTE_SIGNATURE);
            assert_eq!(find_transport_route_fn(img.as_ptr() as usize, img.len()), Err("ambiguous_route_match".to_string()));

            let mut img = fake_image(&[]);
            let lookup = |img: &mut Vec<u8>, at: usize| {
                img[at..at + 17].copy_from_slice(&EXPECTED_TERRAIN_LOOKUP_PROLOGUE);
                img[at + 0x70..at + 0x7a].copy_from_slice(&FNV1A_PRIME_MOV);
                img[at + 0x90..at + 0x9a].copy_from_slice(&FNV1A_BASIS_MOV);
                img[at + 0x165..at + 0x177].copy_from_slice(&TERRAIN_INSERT_CALL_PREFIX);
                img[at + 0x177..at + 0x17b].copy_from_slice(&(-0x200i32).to_le_bytes());
            };
            lookup(&mut img, 0x1400);
            let base = img.as_ptr() as usize;
            assert_eq!(find_terrain_lookup_fn(base, img.len()), Ok((base + 0x1400, base + 0x1400 + 0x17b - 0x200)));
            lookup(&mut img, 0x2400);
            assert!(find_terrain_lookup_fn(img.as_ptr() as usize, img.len()).is_err());
        }
    }

    #[test]
    fn route_gate_on_the_installed_transport_dll() {
        let Some(path) = test_dcs_file("route_gate_on_the_installed_transport_dll", "Transport.dll") else { return };
        unsafe {
            let hmod = LoadLibraryExW(path.as_ptr(), ptr::null_mut(), DONT_RESOLVE_DLL_REFERENCES);
            assert!(!hmod.is_null(), "LoadLibraryExW failed for Transport.dll");
            let mut img = copy_image(hmod as usize);
            FreeLibrary(hmod);
            let size = img.len();
            let base = img.as_ptr() as usize;
            let fn_addr = find_transport_route_fn(base, size).expect("route signature");
            if let Err(e) = verify_transport_route(base, size, fn_addr) {
                // The analysed build must pass; another one is reported (the gate keeps the hook off there).
                assert_ne!(stamp_of(&img), 0x6b16b25b, "DCS 2.9.33.31054 Transport.dll refused: {e}");
                return test_skip("route_gate_on_the_installed_transport_dll", &format!("the installed Transport.dll is not the analysed code: {e}"));
            }
            let f = fn_addr - base;
            println!("route RVA 0x{f:x}, stamp 0x{:x}", stamp_of(&img));
            let at = |o: u16| f + o as usize;
            let check = |img: &Vec<u8>| verify_transport_route(img.as_ptr() as usize, size, img.as_ptr() as usize + f);

            // A hashed byte: the node stride in `add rbx, 0x38` (+0x8e).
            assert_eq!(img[f + 0x8e], 0x38);
            img[f + 0x8e] = 0x40;
            assert_eq!(check(&img), Err("route_body_changed".to_string()));
            img[f + 0x8e] = 0x38;
            assert_eq!(check(&img), Ok(()));

            // A constant's value (1.0 -> 2.0) refuses; the same value at another .rdata address passes (a relink).
            let disp_at = at(0x2a4);
            let one = masked_target(base + f, 0x2a4, 0) - base;
            img[one + 7] = 0x40;
            assert_eq!(check(&img), Err("route_constant_changed@0x2a4".to_string()));
            img[one + 7] = 0x3f;
            let secs = pe_sections(base, size);
            let rdata = section_at(&secs, one).unwrap();
            let other = (rdata.va..rdata.va + rdata.size - 8).step_by(8)
                .find(|&r| r != one && img[r..r + 8] == 1.0f64.to_le_bytes()).expect("another 1.0 in .rdata");
            let saved: [u8; 4] = img[disp_at..disp_at + 4].try_into().unwrap();
            let disp = other as i64 - (disp_at + 4) as i64;
            img[disp_at..disp_at + 4].copy_from_slice(&(disp as i32).to_le_bytes());
            assert_eq!(check(&img), Ok(()), "a moved constant with the same value passes");
            img[disp_at..disp_at + 4].copy_from_slice(&saved);

            // One scratch store moved off the group refuses.
            let s = at(0x337);
            let d = i32::from_le_bytes(img[s..s + 4].try_into().unwrap());
            img[s..s + 4].copy_from_slice(&(d + 8).to_le_bytes());
            assert_eq!(check(&img), Err("route_scratch_inconsistent".to_string()));
            img[s..s + 4].copy_from_slice(&d.to_le_bytes());

            // Another function reading a scratch double refuses.
            let g = masked_target(base + f, 0x2eb, 0) - base;
            let site = f + 0x10000;
            let saved: [u8; 4] = img[site..site + 4].try_into().unwrap();
            img[site..site + 4].copy_from_slice(&((g + 8) as i64 - (site + 4) as i64).to_le_bytes()[..4]);
            assert_eq!(check(&img), Err(format!("route_scratch_used_elsewhere@0x{site:x}")));
            img[site..site + 4].copy_from_slice(&saved);

            // A second copy of the function refuses (ambiguous signature).
            let copy: Vec<u8> = img[f..f + 0x590].to_vec();
            img[f + 0x20000..f + 0x20590].copy_from_slice(&copy);
            assert_eq!(find_transport_route_fn(base, size), Err("ambiguous_route_match".to_string()));
        }
    }

    #[test]
    fn terrain_gate_on_the_installed_edterrain4_dll() {
        let Some(path) = test_dcs_file("terrain_gate_on_the_installed_edterrain4_dll", "edterrain4.dll") else { return };
        unsafe {
            // A normal load, as in DCS: edterrain4's own loader maps its code before the scan. Only the mapped image is
            // read, in memory.
            let module = LoadLibraryExW(path.as_ptr(), ptr::null_mut(), 0x1100);
            assert!(!module.is_null(), "LoadLibraryExW failed for edterrain4.dll");
            let live = module as usize;
            let live_size = pe_image_size(live).unwrap();
            let live_found = find_terrain_lookup_fn(live, live_size);
            let mut img = copy_image(live);
            FreeLibrary(module);
            let size = img.len();
            let base = img.as_ptr() as usize;
            let (lookup, insert) = find_terrain_lookup_fn(base, size).expect("terrain lookup signatures");
            assert_eq!(live_found.map(|(l, i)| (l - live, i - live)), Ok((lookup - base, insert - base)), "the copy reads as the module");
            if let Err(e) = verify_terrain_lookup(base, size, lookup, insert) {
                assert_ne!(stamp_of(&img), 0x6b127b60, "DCS 2.9.33.31054 edterrain4.dll refused: {e}");
                return test_skip("terrain_gate_on_the_installed_edterrain4_dll", &format!("the installed edterrain4.dll is not the analysed code: {e}"));
            }
            let (l, i) = (lookup - base, insert - base);
            println!("terrain lookup RVA 0x{l:x}, set insert RVA 0x{i:x}, stamp 0x{:x}", stamp_of(&img));
            let check = |img: &Vec<u8>| {
                let b = img.as_ptr() as usize;
                verify_terrain_lookup(b, size, b + l, b + i)
            };

            // The chunk stride in `imul rcx, rax, 0x1b0` (+0xa6).
            assert_eq!(img[l + 0xa6..l + 0xa8], [0xb0, 0x01]);
            img[l + 0xa6] = 0xb8;
            assert_eq!(check(&img), Err("lookup_body_changed".to_string()));
            img[l + 0xa6] = 0xb0;
            // The insert's "already there" result byte, `mov byte [r14+8], 0` (+0xb1).
            assert_eq!(img[i + 0xad..i + 0xb3], [0x41, 0xc6, 0x46, 0x08, 0x00, 0xe9]);
            img[i + 0xb1] = 1;
            assert_eq!(check(&img), Err("insert_body_changed".to_string()));
            img[i + 0xb1] = 0;
            assert_eq!(check(&img), Ok(()));

            // A second copy of the lookup refuses (ambiguous signature).
            let copy: Vec<u8> = img[l..l + 0x1ec].to_vec();
            img[l + 0x100000..l + 0x1001ec].copy_from_slice(&copy);
            assert!(find_terrain_lookup_fn(base, size).is_err());
        }
    }

    // The reference model: DCS's route function as its instructions run (2.9.33, offsets in the comments), on DCS's
    // own arguments, without any skipping. Written apart from find_closest_point_fast on purpose.
    unsafe fn route_reference(this: *const u8, out: *mut PathNode, q: *const [f64; 2], out_dist: *mut f64, start_s: f64) {
        let begin = ptr::read(this.add(0x18) as *const *const u8);
        let end = ptr::read(this.add(0x20) as *const *const u8);
        let nd = |p: *const u8| ptr::read(p as *const PathNode);
        let n = (end as isize - begin as isize) / 0x38;
        // +0x70 upper_bound: `comisd mid.s, start_s; jbe advance`.
        let (mut first, mut count) = (begin, n);
        while count > 0 {
            let half = count >> 1;
            let mid = first.offset(half * 0x38);
            if !(nd(mid).s > start_s) {
                first = mid.add(0x38);
                count -= half + 1;
            } else {
                count = half;
            }
        }
        let put = |out: *mut PathNode, s: f64, seg: u32, x: f64, z: f64, f4: f64, f5: f64, f6: f64| {
            ptr::addr_of_mut!((*out).s).write(s);
            ptr::addr_of_mut!((*out).seg_idx).write(seg);
            ptr::addr_of_mut!((*out).x).write(x);
            ptr::addr_of_mut!((*out).z).write(z);
            ptr::addr_of_mut!((*out).f4).write(f4);
            ptr::addr_of_mut!((*out).f5).write(f5);
            ptr::addr_of_mut!((*out).f6).write(f6);
        };
        // +0xa4: `cmp r9, 2; jae` (unsigned).
        if (n as usize) < 2 {
            *out_dist = f64::MAX;
            put(out, -1.0, u32::MAX, 0.0, 0.0, f64::MAX, 0.0, 0.0);
            return;
        }
        let (qx, qz) = ((*q)[0], (*q)[1]);
        // +0xfa: upper_bound at end -> the last node.
        if first == end {
            let l = nd(end.sub(0x38));
            let (ex, ez) = (sd_sub(l.x, qx), sd_sub(l.z, qz));
            *out_dist = dcs_sqrt(sd_add(sd_mul(ex, ex), sd_mul(ez, ez)));
            put(out, l.s, l.seg_idx, l.x, l.z, l.f4, l.f5, l.f6);
            return;
        }
        // +0x1c0: rdi = segment start, rbx = anchor.
        let (mut ap, anchor) = if first == begin { (begin, begin.add(0x38)) } else { (first.sub(0x38), first) };
        let anc = nd(anchor);
        let (mut best_d, mut bs, mut bx, mut bz, mut f4, mut f5, mut f6) = (f64::MAX, f64::MAX, 0.0, 0.0, start_s, 0.0, 0.0);
        let mut src = end; // +0x1ed: rsi = end
        loop {
            let (a, b) = (nd(ap), nd(ap.add(0x38)));
            // +0x240
            let mut dx = sd_sub(b.x, a.x);
            let mut dz = sd_sub(b.z, a.z);
            let wx = sd_sub(qx, a.x);
            let wz = sd_sub(qz, a.z);
            let len = dcs_sqrt(sd_add(sd_mul(dz, dz), sd_mul(dx, dx)));
            if len > 0.0 {
                let inv = sd_div(1.0, len); // +0x2a0
                dx = sd_mul(dx, inv);
                dz = sd_mul(dz, inv);
            }
            let proj = sd_add(sd_mul(dz, wz), sd_mul(dx, wx));
            let (px, pz, ds, ex, ez);
            if 0.0 > proj {
                // +0x2d7
                (px, pz, ds) = (a.x, a.z, 0.0);
                (ex, ez) = (sd_sub(qx, a.x), sd_sub(qz, a.z));
            } else {
                // +0x30c
                let cx = sd_add(sd_mul(dx, proj), a.x);
                let cz = sd_add(sd_mul(dz, proj), a.z);
                let r = sd_div(proj, len);
                let seg_ds = sd_sub(b.s, a.s);
                let frac = sd_mul(seg_ds, r);
                if frac > seg_ds {
                    // +0x35e
                    (px, pz, ds) = (b.x, b.z, seg_ds);
                    (ex, ez) = (sd_sub(qx, b.x), sd_sub(qz, b.z));
                } else {
                    // +0x38b
                    (px, pz, ds) = (cx, cz, frac);
                    (ex, ez) = (sd_sub(qx, cx), sd_sub(qz, cz));
                }
            }
            let d = dcs_sqrt(sd_add(sd_mul(ez, ez), sd_mul(ex, ex))); // +0x3ab
            if best_d > d {
                if start_s > 0.0 && a.seg_idx > anc.seg_idx {
                    // +0x46f
                    bs = sd_add(anc.s, 0.0001);
                    (bx, bz, f4, f5, f6) = (anc.x, anc.z, anc.f4, anc.f5, anc.f6);
                    src = anchor;
                    break;
                }
                // +0x3e9
                best_d = d;
                bs = sd_add(a.s, ds);
                let ratio = sd_div(sd_sub(bs, a.s), sd_sub(b.s, a.s));
                f4 = sd_add(sd_mul(sd_sub(b.f4, a.f4), ratio), a.f4);
                f5 = sd_add(sd_mul(sd_sub(b.f5, a.f5), ratio), a.f5);
                f6 = sd_add(sd_mul(sd_sub(b.f6, a.f6), ratio), a.f6);
                (bx, bz) = (px, pz);
                src = ap;
            }
            ap = ap.add(0x38);
            if ap.add(0x38) == ptr::read(this.add(0x20) as *const *const u8) {
                break; // +0x463
            }
        }
        // +0x4ba
        let (ex, ez) = (sd_sub(bx, qx), sd_sub(bz, qz));
        *out_dist = dcs_sqrt(sd_add(sd_mul(ex, ex), sd_mul(ez, ez)));
        let seg = ptr::read_unaligned(src.add(8) as *const u32); // +0x506
        put(out, bs, seg, bx, bz, f4, f5, f6);
    }

    // One call of a route function on DCS's arguments: the vector [begin, begin + n nodes) inside `mem` (which keeps
    // a node past the end: DCS reads end+8 when no segment wins), out and out_dist pre-filled with a pattern.
    // Returns the out node's bytes without the pad (DCS leaves stack bytes there) and the distance's bits.
    type RouteImpl<'a> = &'a dyn Fn(*const u8, *mut PathNode, *const [f64; 2], *mut f64, f64);
    fn route_call(imp: RouteImpl, mem: &[PathNode], n: usize, q: [f64; 2], start_s: f64) -> ([u8; 52], u64) {
        assert!(mem.len() > n);
        let begin = if n == 0 && mem.len() == 1 && mem[0].seg_idx == 0 { 0 } else { mem.as_ptr() as usize };
        let this = [0usize, 0, 0, begin, begin + n * 0x38];
        let mut out = [0xa5u8; 0x38];
        let mut dist = f64::from_bits(0x5a5a_5a5a_5a5a_5a5a);
        imp(this.as_ptr() as *const u8, out.as_mut_ptr() as *mut PathNode, &q as *const [f64; 2], &mut dist as *mut f64, start_s);
        let mut r = [0u8; 52];
        r[..12].copy_from_slice(&out[..12]);
        r[12..].copy_from_slice(&out[16..]);
        (r, dist.to_bits())
    }

    fn route_fast_impl(this: *const u8, out: *mut PathNode, q: *const [f64; 2], d: *mut f64, s: f64) {
        assert!(unsafe { transport_route_fast(this, out, q, d, s) }, "a vector shape the fast path refuses");
    }
    fn route_reference_impl(this: *const u8, out: *mut PathNode, q: *const [f64; 2], d: *mut f64, s: f64) {
        unsafe { route_reference(this, out, q, d, s) }
    }

    // Route cases: random ground routes, then the degenerate ones (zero-length and equal-s segments, s going back, a
    // single node, NaN / inf / signed-zero / subnormal / huge values in every field, ties around the query point).
    struct RouteCase {
        mem: Vec<PathNode>,
        n: usize,
        q: [f64; 2],
        start_s: f64,
    }

    struct RouteGen(u64);
    impl RouteGen {
        fn u(&mut self) -> u64 {
            self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            let mut z = self.0;
            z = (z ^ (z >> 33)).wrapping_mul(0xff51_afd7_ed55_8ccd);
            z ^ (z >> 29)
        }
        fn f(&mut self) -> f64 {
            ((self.u() >> 11) as f64) / ((1u64 << 53) as f64)
        }
        fn pick(&mut self, k: usize) -> usize {
            (self.u() % k as u64) as usize
        }
        fn special(&mut self) -> f64 {
            const V: [u64; 22] = [
                0x0000_0000_0000_0000, 0x8000_0000_0000_0000, 0x7ff0_0000_0000_0000, 0xfff0_0000_0000_0000,
                0x7ff8_0000_0000_0000, 0xfff8_0000_0000_0000, 0x7ff8_0000_dead_beef, 0xfff8_1234_5678_9abc,
                0x7ff0_0000_0000_0001, 0xfff4_0000_0000_0abc, 0x7fef_ffff_ffff_ffff, 0xffef_ffff_ffff_ffff,
                0x0010_0000_0000_0000, 0x0000_0000_0000_0001, 0x8000_0000_0000_0003, 0x000f_ffff_ffff_ffff,
                0x5fe0_0000_0000_0000, 0x1fe0_0000_0000_0000, 0x7e37_e43c_8800_759c, 0xfe37_e43c_8800_759c,
                0x3ff0_0000_0000_0000, 0xbff0_0000_0000_0000,
            ];
            f64::from_bits(V[self.pick(V.len())])
        }
    }

    fn route_case(g: &mut RouteGen, case: usize) -> RouteCase {
        let kind = case % 8;
        let n = match g.pick(10) {
            0 => g.pick(4),
            1..=6 => 2 + g.pick(30),
            7 | 8 => 2 + g.pick(300),
            _ => 2 + g.pick(1500),
        };
        // Scale: ordinary metres, tiny (squares underflow), huge (squares overflow).
        let scale = match g.pick(12) {
            0 => 1e-160,
            1 => 1e150,
            2 => 1e300,
            3 => 1e-300,
            _ => 1.0,
        };
        let step = scale * (1.0 + g.f() * 99.0);
        let (mut x, mut z, mut s) = ((g.f() - 0.5) * 1e5 * scale.min(1.0), (g.f() - 0.5) * 1e5 * scale.min(1.0), 0.0f64);
        let mut seg = g.pick(3) as u32;
        let mut heading = g.f() * std::f64::consts::TAU;
        let circle = kind == 7;
        let (cx, cz) = (x, z);
        let radius = step * 10.0;
        let p_degen = if kind < 3 { 0.0 } else { [0.02, 0.1, 0.3][g.pick(3)] };
        let mut mem: Vec<PathNode> = Vec::with_capacity(n + 1);
        for i in 0..n {
            if i > 0 {
                if circle {
                    let a = std::f64::consts::TAU * i as f64 / n as f64;
                    x = cx + radius * a.cos();
                    z = cz + radius * a.sin();
                } else {
                    heading += (g.f() - 0.5) * 2.0;
                    x += heading.cos() * step;
                    z += heading.sin() * step;
                }
                s += step * (0.5 + g.f());
                match g.pick(4) {
                    0 => seg += 1,
                    1 if g.pick(8) == 0 => seg = seg.wrapping_sub(1),
                    _ => {}
                }
            }
            let mut nd = PathNode { s, seg_idx: seg, _pad: 0x1111_1111, x, z, f4: g.f() * 30.0, f5: g.f() * 3.0, f6: g.f() * 100.0 };
            if i > 0 && g.f() < p_degen {
                let prev = mem[i - 1];
                match g.pick(9) {
                    0 => (nd.x, nd.z) = (prev.x, prev.z),            // zero-length segment
                    1 => nd.s = prev.s,                               // equal distances, different positions
                    2 => (nd.x, nd.z, nd.s) = (prev.x, prev.z, prev.s), // both
                    3 => nd.s = prev.s - step,                        // s going back
                    4 => nd.x = g.special(),
                    5 => nd.z = g.special(),
                    6 => nd.s = g.special(),
                    7 => {
                        let v = g.special();
                        match g.pick(3) {
                            0 => nd.f4 = v,
                            1 => nd.f5 = v,
                            _ => nd.f6 = v,
                        }
                    }
                    _ => (nd.x, nd.z) = (prev.x + g.special() * 1e-3, prev.z),
                }
            }
            mem.push(nd);
        }
        // The node past the end: its seg_idx is what DCS returns when no segment wins.
        mem.push(PathNode { s: 7.0, seg_idx: 0xc0de_0000 | case as u32 & 0xffff, _pad: 0, x: 1.0, z: 2.0, f4: 3.0, f5: 4.0, f6: 5.0 });
        if n == 0 && g.pick(2) == 0 {
            mem[0].seg_idx = 0; // route_call: a null begin
        }
        let near = if n > 0 { mem[g.pick(n)] } else { mem[0] };
        let mut q = if circle {
            [cx + (g.f() - 0.5) * step * 1e-9, cz]
        } else {
            [near.x + (g.f() - 0.5) * step * 3.0, near.z + (g.f() - 0.5) * step * 3.0]
        };
        if kind == 6 {
            q[g.pick(2)] = g.special();
        }
        let start_s = match g.pick(10) {
            0 => 0.0,
            1 => -0.0,
            2 => -10.0,
            3 => g.special(),
            4 if n > 0 => mem[g.pick(n)].s, // exactly a node's s
            5 => s + step,
            _ => g.f() * s,
        };
        RouteCase { mem, n, q, start_s }
    }

    fn route_mismatch(what: &str, case: usize, c: &RouteCase, a: ([u8; 52], u64), b: ([u8; 52], u64)) -> String {
        let fields = |r: &[u8; 52]| {
            let f = |o: usize| format!("{:016x}", u64::from_le_bytes(r[o..o + 8].try_into().unwrap()));
            let seg = u32::from_le_bytes(r[8..12].try_into().unwrap());
            format!("s {} seg {seg:08x} x {} z {} f4 {} f5 {} f6 {}", f(0), f(12), f(20), f(28), f(36), f(44))
        };
        format!(
            "{what} case {case}: n {} q {:?} start_s {:?}\n  {}  dist {:016x}\n  {}  dist {:016x}",
            c.n, c.q, c.start_s, fields(&a.0), a.1, fields(&b.0), b.1
        )
    }

    #[test]
    fn transport_route_sees_an_in_place_edit() {
        let mut nodes: Vec<_> = (0..193)
            .map(|i| PathNode {
                s: i as f64,
                seg_idx: 0,
                _pad: 0,
                x: 0.0,
                z: if i < 64 { 10.0 } else { 100.0 },
                f4: 0.0,
                f5: 0.0,
                f6: 0.0,
            })
            .collect();
        assert_eq!(find_closest_point_fast(&nodes, 0.0, 0.0, 0.0).1, 10.0);
        nodes[70].z = 0.0;
        assert_eq!(find_closest_point_fast(&nodes, 0.0, 0.0, 0.0).1, 0.0);
    }

    #[test]
    fn terrain_workspace_reads_in_place_map_and_chunk_edits() {
        let mut head = [0usize; 2];
        let mut node = [head.as_mut_ptr() as usize, 0, (4usize << 32) | 9];
        head[0] = node.as_mut_ptr() as usize;
        let mut map = [0usize; 24];
        map[0xb0 / 8] = head.as_ptr() as usize;
        map[0xb8 / 8] = 1;
        let mut keys = [0usize; 16];
        keys[8] = 9;
        let mut chunk = [0usize; 0x1b0 / 8];
        chunk[0x110 / 8] = keys.as_mut_ptr() as usize;
        chunk[0x118 / 8] = chunk[0x110 / 8] + 0x80;
        let mut workspace = TerrainWorkspace::default();
        unsafe {
            assert!(workspace.read_map(map.as_ptr() as usize));
            assert!(workspace.find_matches(chunk.as_ptr() as usize, 1, 4));
            assert_eq!(workspace.matches, [0]);
            node[2] = (7usize << 32) | 9;
            assert!(workspace.read_map(map.as_ptr() as usize));
            assert!(workspace.find_matches(chunk.as_ptr() as usize, 1, 4));
            assert!(workspace.matches.is_empty());
            assert!(workspace.find_matches(chunk.as_ptr() as usize, 1, 7));
            assert_eq!(workspace.matches, [0]);
            keys[8] = 10;
            assert!(workspace.find_matches(chunk.as_ptr() as usize, 1, 7));
            assert!(workspace.matches.is_empty());
            std::hint::black_box((node, keys, head));
        }
    }

    #[test]
    fn terrain_mode_parse_and_env_override() {
        assert_eq!(parse_terrain_mode("1"), 1);
        assert_eq!(parse_terrain_mode(" 2 "), 2);
        for v in ["0", "", "3", "yes", "12"] {
            assert_eq!(parse_terrain_mode(v), 0, "{v:?}");
        }
        assert_eq!(terrain_mode_with_env(1, None), (1, false));
        assert_eq!(terrain_mode_with_env(2, None), (2, false));
        assert_eq!(terrain_mode_with_env(1, Some("2")), (2, true));
        assert_eq!(terrain_mode_with_env(2, Some("1")), (1, true));
        assert_eq!(terrain_mode_with_env(1, Some("1")), (1, true));
        // an unusable value leaves the ini's mode; the environment never turns an off hook on
        assert_eq!(terrain_mode_with_env(1, Some("x")), (1, false));
        assert_eq!(terrain_mode_with_env(1, Some("0")), (1, false));
        assert_eq!(terrain_mode_with_env(0, Some("2")), (0, false));
        assert_eq!(terrain_mode_with_env(0, Some("1")), (0, false));
    }

    #[test]
    fn terrain_lookup_off_unless_ini_turns_it_on() {
        let cfg = |text: Option<&str>, env: Option<&str>| {
            parse_config(text, env, PathBuf::from("DcsCpuOpt.ini"), PathBuf::from("DcsCpuOpt.log")).terrain_lookup_opt
        };
        // no ini, an ini without the key, and the app's ini with the option off: the hook is not installed
        assert_eq!(cfg(None, None), 0);
        assert_eq!(cfg(None, Some("1")), 0);
        assert_eq!(cfg(Some("[DcsCpuOpt]\nEnabled=1\nZlibInflateOpt=1\nTransportRouteOpt=1\n"), None), 0);
        assert_eq!(cfg(Some("[DcsCpuOpt]\nEnabled=1\nTerrainLookupOpt=0\n"), Some("2")), 0);
        // opt-in stays available, and mode 2 (measure only) with it
        assert_eq!(cfg(Some("[DcsCpuOpt]\nEnabled=1\nTerrainLookupOpt=1\n"), None), 1);
        assert_eq!(cfg(Some("[DcsCpuOpt]\nTerrainLookupOpt=2\n"), None), 2);
    }

    // A fake ITerrainContext for the mode-2 path: this+8 = provider, provider's vtable slots 0x178 / 0xd0 return the
    // chunk owner (r15) and the map (r14) kept in the provider's words 1 and 2; the set size at this+0x230.
    extern "C" fn fake_get_r15(p: *mut u8) -> *mut u8 {
        unsafe { ptr::read((p as *const usize).add(1)) as *mut u8 }
    }
    extern "C" fn fake_get_r14(p: *mut u8) -> *mut u8 {
        unsafe { ptr::read((p as *const usize).add(2)) as *mut u8 }
    }
    // DCS's lookup as the fake sees it: target 4 matches the one chunk, which goes into the set once.
    extern "C" fn fake_orig(this: *mut u8, target: u64) {
        unsafe {
            let size = this.add(TERRAIN_SET_SIZE_OFF) as *mut usize;
            if target == 4 && ptr::read(this.add(0x238) as *const usize) == 0 {
                *size += 1;
                *(this.add(0x238) as *mut usize) = 1;
            }
        }
    }
    // An original that inserts two chunks our scan does not see: the miss case.
    extern "C" fn fake_orig_grows_two(this: *mut u8, _target: u64) {
        unsafe { *(this.add(TERRAIN_SET_SIZE_OFF) as *mut usize) += 2 }
    }

    #[test]
    fn terrain_measure_mode_counts_set_growth_and_shadow_matches_without_inserting() {
        let mut head = [0usize; 2];
        let mut node = [head.as_mut_ptr() as usize, 0, (4usize << 32) | 9];
        head[0] = node.as_mut_ptr() as usize;
        let mut map = [0usize; 24];
        map[0xb0 / 8] = head.as_ptr() as usize;
        map[0xb8 / 8] = 1;
        let mut keys = [0usize; 16];
        keys[8] = 9;
        let mut chunk = [0usize; 0x1b0 / 8];
        chunk[0x110 / 8] = keys.as_mut_ptr() as usize;
        chunk[0x118 / 8] = chunk[0x110 / 8] + 0x80;
        let mut r15 = [0usize; 0xe8 / 8];
        r15[0xd8 / 8] = chunk.as_ptr() as usize;
        r15[0xe0 / 8] = chunk.as_ptr() as usize + 0x1b0;
        let mut vtbl = [0usize; 0x180 / 8];
        vtbl[0x178 / 8] = fake_get_r15 as *const () as usize;
        vtbl[0xd0 / 8] = fake_get_r14 as *const () as usize;
        let provider = [vtbl.as_ptr() as usize, r15.as_ptr() as usize, map.as_ptr() as usize];
        let mut this = [0usize; 0x240 / 8];
        this[1] = provider.as_ptr() as usize;
        let tp = this.as_mut_ptr() as *mut u8;
        let mut ws = TerrainWorkspace::default();
        unsafe {
            assert_eq!(terrain_shadow_count(&mut ws, tp, 4), Some(1));
            assert_eq!(terrain_shadow_count(&mut ws, tp, 7), Some(0));
            assert_eq!(terrain_shadow_count(&mut ws, tp, u32::MAX as u64 + 4), Some(0));
            assert_eq!(ptr::read(tp.add(TERRAIN_SET_SIZE_OFF) as *const usize), 0, "the shadow scan inserts nothing");

            // the set grows: always scanned, even when not sampled
            let m = terrain_measure_once(fake_orig, tp, 4, false, Some(&mut ws));
            assert_eq!((m.set_grow, m.shadow), (1, Some(Some(1))));
            assert_eq!(ptr::read(tp.add(TERRAIN_SET_SIZE_OFF) as *const usize), 1);
            // already in the set: no growth, our scan still finds the chunk (mode 1's insert would change nothing)
            let m = terrain_measure_once(fake_orig, tp, 4, true, Some(&mut ws));
            assert_eq!((m.set_grow, m.shadow), (0, Some(Some(1))));
            // no growth and not sampled: not scanned
            let m = terrain_measure_once(fake_orig, tp, 7, false, Some(&mut ws));
            assert_eq!((m.set_grow, m.shadow), (0, None));
            let m = terrain_measure_once(fake_orig, tp, 7, true, Some(&mut ws));
            assert_eq!((m.set_grow, m.shadow), (0, Some(Some(0))));
            // DCS inserts what our scan does not see: grow 2 > shadow 0 (counted as terr_shadow_miss by the hook)
            let m = terrain_measure_once(fake_orig_grows_two, tp, 7, false, Some(&mut ws));
            assert_eq!((m.set_grow, m.shadow), (2, Some(Some(0))));
            // the workspace busy (re-entry): the growing call is still reported, its scan as failed
            let m = terrain_measure_once(fake_orig_grows_two, tp, 7, false, None);
            assert_eq!((m.set_grow, m.shadow), (2, Some(None)));
            // unreadable inputs (no provider): the scan fails, the original still ran
            ptr::write(tp.add(8) as *mut usize, 0);
            let m = terrain_measure_once(fake_orig_grows_two, tp, 7, true, Some(&mut ws));
            assert_eq!((m.set_grow, m.shadow), (2, Some(None)));
            std::hint::black_box((node, keys, head, provider, r15, vtbl, chunk, map, this));
        }
    }

    // DCS's route function from the installed Transport.dll, mapped without running its DllMain or resolving its
    // imports. The function needs neither: it reads its arguments, writes its own scratch globals and reaches the CRT
    // sqrt import only for a negative argument, which a sum of squares never is. None (after a SKIP) when there is no
    // DCS here or the installed function is not the analysed code. The module stays mapped for the process.
    fn dcs_route_fn(test: &str) -> Option<TransportRouteFn> {
        let path = test_dcs_file(test, "Transport.dll")?;
        unsafe {
            let hmod = LoadLibraryExW(path.as_ptr(), ptr::null_mut(), DONT_RESOLVE_DLL_REFERENCES);
            assert!(!hmod.is_null(), "LoadLibraryExW failed for Transport.dll");
            let base = hmod as usize;
            let size = pe_image_size(base).unwrap();
            let f = find_transport_route_fn(base, size).expect("route signature");
            if let Err(e) = verify_transport_route(base, size, f) {
                let stamp = ptr::read_unaligned((base + ptr::read_unaligned((base + 0x3c) as *const u32) as usize + 8) as *const u32);
                FreeLibrary(hmod);
                assert_ne!(stamp, 0x6b16b25b, "DCS 2.9.33.31054 Transport.dll refused: {e}");
                test_skip(test, &format!("the installed Transport.dll is not the analysed code: {e}"));
                return None;
            }
            Some(std::mem::transmute::<usize, TransportRouteFn>(f))
        }
    }

    // The two degenerate routes where the fast path used to differ: fast path, model and (when installed) DCS.
    #[test]
    fn transport_route_degenerate_segments_match_dcs_arithmetic() {
        let dcs = dcs_route_fn("transport_route_degenerate_segments_match_dcs_arithmetic");
        let nd = |s: f64, x: f64, z: f64, f: f64| PathNode { s, seg_idx: 3, _pad: 0, x, z, f4: f, f5: f, f6: f };
        let run = |mem: &[PathNode], n: usize, q: [f64; 2], start_s: f64| {
            let fast = route_call(&route_fast_impl, mem, n, q, start_s);
            assert_eq!(fast, route_call(&route_reference_impl, mem, n, q, start_s));
            if let Some(f) = dcs {
                let call = move |t: *const u8, o: *mut PathNode, q: *const [f64; 2], d: *mut f64, s: f64| {
                    f(t, o, q, d, s);
                };
                assert_eq!(fast, route_call(&call, mem, n, q, start_s), "DCS");
            }
            let node: PathNode = unsafe { ptr::read_unaligned([&fast.0[..12], &[0u8; 4][..], &fast.0[12..]].concat().as_ptr() as *const PathNode) };
            (node, f64::from_bits(fast.1))
        };
        // (a) A winning zero-length segment (nodes 1-2, first from start_s 10): p = a, r = 0/0, so s and f4..f6 are
        // the default NaN 0xfff8... (the old fast path returned node 2's s and values).
        let mem = [nd(0.0, 0.0, 0.0, 1.0), nd(10.0, 10.0, 0.0, 2.0), nd(20.0, 10.0, 0.0, 3.0), nd(30.0, 20.0, 0.0, 4.0), nd(0.0, 0.0, 0.0, 0.0)];
        let (o, d) = run(&mem, 4, [10.0, 5.0], 10.0);
        assert_eq!((o.x, o.z, d), (10.0, 0.0, 5.0));
        for v in [o.s, o.f4, o.f5, o.f6] {
            assert_eq!(v.to_bits(), 0xfff8_0000_0000_0000);
        }
        // (b) Two nodes with the same s: frac = 0 <= 0, so the point is the projection past b (the old fast path
        // stopped at b), s = a.s, f4..f6 NaN.
        let mem = [nd(0.0, 0.0, 0.0, 1.0), nd(10.0, 10.0, 0.0, 2.0), nd(10.0, 20.0, 0.0, 3.0), nd(0.0, 0.0, 0.0, 0.0)];
        let (o, d) = run(&mem, 3, [35.0, 1.0], 0.0);
        assert_eq!((o.s, o.x, o.z, d), (10.0, 35.0, 0.0, 1.0));
        assert!(o.f4.is_nan() && o.f5.is_nan() && o.f6.is_nan());
    }

    // The fast path against the reference model, bit for bit, on random and degenerate routes (no DCS needed).
    #[test]
    fn transport_route_fast_matches_reference() {
        assert_eq!(std::mem::size_of::<PathNode>(), 0x38);
        let mut g = RouteGen(0x1234_5678_9abc_def0);
        for case in 0..60_000 {
            let c = route_case(&mut g, case);
            let f = route_call(&route_fast_impl, &c.mem, c.n, c.q, c.start_s);
            let r = route_call(&route_reference_impl, &c.mem, c.n, c.q, c.start_s);
            assert!(f == r, "{}", route_mismatch("fast vs reference", case, &c, f, r));
        }
        // Vectors the fast path cannot model (end before begin, a partial node) go to DCS's own function.
        let mem = [PathNode { s: 0.0, seg_idx: 0, _pad: 0, x: 0.0, z: 0.0, f4: 0.0, f5: 0.0, f6: 0.0 }; 3];
        let base = mem.as_ptr() as usize;
        for (b, e) in [(base + 0x38, base), (base, base + 0x40)] {
            let this = [0usize, 0, 0, b, e];
            let (mut out, mut d) = (mem[0], 0.0);
            assert!(!unsafe { transport_route_fast(this.as_ptr() as *const u8, &mut out, &[0.0, 0.0], &mut d, 0.0) });
        }
    }

    // The differential test: DCS's own function (dcs_route_fn) against the fast path and the reference model, bit for
    // bit, on the same random and degenerate routes.
    #[test]
    fn transport_route_fast_matches_dcs_bit_for_bit() {
        let Some(dcs_fn) = dcs_route_fn("transport_route_fast_matches_dcs_bit_for_bit") else { return };
        let dcs = move |this: *const u8, out: *mut PathNode, q: *const [f64; 2], d: *mut f64, s: f64| {
            dcs_fn(this, out, q, d, s);
        };
        let mut g = RouteGen(0x0bad_cafe_f00d_d00d);
        let (mut cases, mut no_win, mut nan_out) = (0usize, 0usize, 0usize);
        for case in 0..120_000 {
            let c = route_case(&mut g, case);
            let want = route_call(&dcs, &c.mem, c.n, c.q, c.start_s);
            let fast = route_call(&route_fast_impl, &c.mem, c.n, c.q, c.start_s);
            assert!(fast == want, "{}", route_mismatch("fast vs DCS", case, &c, fast, want));
            let model = route_call(&route_reference_impl, &c.mem, c.n, c.q, c.start_s);
            assert!(model == want, "{}", route_mismatch("reference vs DCS", case, &c, model, want));
            cases += 1;
            no_win += (u32::from_le_bytes(want.0[8..12].try_into().unwrap()) >> 16 == 0xc0de) as usize;
            nan_out += want.0.chunks(4).any(|w| w == [0, 0, 0xf8, 0xff]) as usize;
        }
        println!("route vs DCS: {cases} cases bit-exact ({no_win} with no winning segment, {nan_out} with a default NaN out)");
    }

    // The fast path as it was before the exact rewrite (fb4d194f), for the bench's before/after only: it differs
    // from DCS on degenerate routes.
    fn old_fast_for_bench(
        nodes: &[PathNode],
        qx: f64,
        qz: f64,
        start_s: f64,
    ) -> (PathNode, f64) {
        let n = nodes.len();
        if n < 2 {
            return (
                PathNode {
                    s: -1.0,
                    seg_idx: u32::MAX,
                    _pad: 0,
                    x: 0.0,
                    z: 0.0,
                    f4: f64::MAX,
                    f5: 0.0,
                    f6: 0.0,
                },
                f64::MAX,
            );
        }

        // std::upper_bound on PathNode::s for start_s
        let mut lo = 0usize;
        let mut rem = n;
        while rem > 0 {
            let half = rem >> 1;
            let mid = lo + half;
            if nodes[mid].s <= start_s {
                lo = mid + 1;
                rem -= half + 1;
            } else {
                rem = half;
            }
        }

        if lo == n {
            let last = nodes[n - 1];
            let dx = last.x - qx;
            let dz = last.z - qz;
            return (last, (dx * dx + dz * dz).sqrt());
        }

        let (start_i, anchor_i) = if lo == 0 { (0, 1) } else { (lo - 1, lo) };
        let anchor = nodes[anchor_i];
        let anchor_seg_idx = anchor.seg_idx;

        let mut best_dist_sq = f64::MAX;
        let mut qx_lo = f64::NEG_INFINITY;
        let mut qx_hi = f64::INFINITY;
        let mut qz_lo = f64::NEG_INFINITY;
        let mut qz_hi = f64::INFINITY;

        let mut best_s = f64::MAX;
        let mut best_seg_idx = anchor_seg_idx;
        let mut best_x = 0.0f64;
        let mut best_z = 0.0f64;
        let mut best_f4 = start_s;
        let mut best_f5 = 0.0f64;
        let mut best_f6 = 0.0f64;

        // Read the current route on every call. The game may change a path in place.
        for segment in nodes[start_i..].windows(2) {
            let a = &segment[0];
            let b = &segment[1];
            let ax = a.x;
            let bx = b.x;
            if (ax < qx_lo && bx < qx_lo) || (ax > qx_hi && bx > qx_hi) {
                continue;
            }
            let az = a.z;
            let bz = b.z;
            if (az < qz_lo && bz < qz_lo) || (az > qz_hi && bz > qz_hi) {
                continue;
            }

            let abx = bx - ax;
            let abz = bz - az;
            let len_sq = abx * abx + abz * abz;
            let (t, px, pz) = if len_sq > 0.0 {
                let dot = (qx - ax) * abx + (qz - az) * abz;
                if dot <= 0.0 {
                    (0.0, ax, az)
                } else if dot >= len_sq {
                    (1.0, bx, bz)
                } else {
                    let t = dot / len_sq;
                    (t, ax + t * abx, az + t * abz)
                }
            } else {
                (1.0, bx, bz)
            };

            let dx = qx - px;
            let dz = qz - pz;
            let d_sq = dx * dx + dz * dz;
            if d_sq < best_dist_sq {
                if start_s > 0.0 && a.seg_idx > anchor_seg_idx {
                    best_s = anchor.s + 0.0001;
                    best_seg_idx = anchor.seg_idx;
                    best_x = anchor.x;
                    best_z = anchor.z;
                    best_f4 = anchor.f4;
                    best_f5 = anchor.f5;
                    best_f6 = anchor.f6;
                    break;
                }
                best_dist_sq = d_sq;
                let pad = d_sq.sqrt() * 1.000000000001;
                qx_lo = qx - pad;
                qx_hi = qx + pad;
                qz_lo = qz - pad;
                qz_hi = qz + pad;

                best_seg_idx = a.seg_idx;
                best_s = a.s + (b.s - a.s) * t;
                best_x = px;
                best_z = pz;
                best_f4 = a.f4 + (b.f4 - a.f4) * t;
                best_f5 = a.f5 + (b.f5 - a.f5) * t;
                best_f6 = a.f6 + (b.f6 - a.f6) * t;
                if d_sq == 0.0 {
                    break;
                }
            }
        }

        let dx = best_x - qx;
        let dz = best_z - qz;
        let out_dist = (dx * dx + dz * dz).sqrt();
        (
            PathNode {
                s: best_s,
                seg_idx: best_seg_idx,
                _pad: 0,
                x: best_x,
                z: best_z,
                f4: best_f4,
                f5: best_f5,
                f6: best_f6,
            },
            out_dist,
        )
    }

    // Route bench (not a check): ns per call of the fast path, of the fast path as it was before the exact rewrite and
    // of DCS's own function, on the same random-walk ground routes (50 m steps; 16-node routes 200 m), queries within
    // 30 m of a node. "at the vehicle": start_s just before the query's node (a vehicle on its route); "from the
    // start": start_s 0, so the scan runs from the first node with a new winner at most segments on the way.
    // cargo test --release --lib route_bench -- --ignored --nocapture (under the quiet lock).
    fn bench_fast(nodes: &[PathNode], qx: f64, qz: f64, start_s: f64) -> f64 {
        find_closest_point_fast(nodes, qx, qz, start_s).1
    }

    #[test]
    #[ignore]
    fn route_bench() {
        let mut seed: u64 = 0x9e37_79b9_7f4a_7c15;
        let mut rnd = move || {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            ((seed >> 11) as f64) / ((1u64 << 53) as f64)
        };
        let dcs = dcs_route_fn("route_bench");
        for &(n, step) in &[(2000usize, 50.0f64), (200, 50.0), (16, 200.0)] {
            let routes: Vec<Vec<PathNode>> = (0..8)
                .map(|r| {
                    let (mut x, mut z, mut s, mut h) = (r as f64 * 1000.0 - 300_000.0, 600_000.0 - r as f64 * 700.0, 0.0, rnd() * 6.28);
                    (0..n + 1)
                        .map(|i| {
                            if i > 0 {
                                h += (rnd() - 0.5) * 0.6;
                                x += h.cos() * step;
                                z += h.sin() * step;
                                s += step;
                            }
                            PathNode { s, seg_idx: (i / 4) as u32, _pad: 0, x, z, f4: rnd(), f5: rnd(), f6: rnd() }
                        })
                        .collect()
                })
                .collect();
            for from_start in [false, true] {
                let queries: Vec<(usize, f64, f64, f64)> = (0..4096)
                    .map(|k| {
                        let r = k % routes.len();
                        let i = (rnd() * (n - 1) as f64) as usize;
                        let nd = routes[r][i];
                        let start_s = if from_start { 0.0 } else { routes[r][i.saturating_sub(2)].s + rnd() * step };
                        (r, nd.x + (rnd() - 0.5) * 60.0, nd.z + (rnd() - 0.5) * 60.0, start_s)
                    })
                    .collect();
                let reps = (2_000_000 / (n * queries.len() / 16 + 1)).max(1);
                let mut acc = 0.0;
                let mut time = |f: &mut dyn FnMut(usize, f64, f64, f64) -> f64| {
                    let t = std::time::Instant::now();
                    for _ in 0..reps {
                        for &(r, qx, qz, st) in &queries {
                            acc += f(r, qx, qz, st);
                        }
                    }
                    t.elapsed().as_nanos() as f64 / (reps * queries.len()) as f64
                };
                let fast_ns = time(&mut |r, qx, qz, st| bench_fast(&routes[r][..n], qx, qz, st));
                let old_ns = time(&mut |r, qx, qz, st| old_fast_for_bench(&routes[r][..n], qx, qz, st).1);
                let mut line = format!(
                    "{n:>4} nodes, {}: fast {fast_ns:.1} ns/call (before {old_ns:.1})",
                    if from_start { "from the start " } else { "at the vehicle " }
                );
                if let Some(f) = dcs {
                    let mut out = PathNode { s: 0.0, seg_idx: 0, _pad: 0, x: 0.0, z: 0.0, f4: 0.0, f5: 0.0, f6: 0.0 };
                    let dcs_ns = time(&mut |r, qx, qz, st| {
                        let v = &routes[r];
                        let this = [0usize, 0, 0, v.as_ptr() as usize, v.as_ptr() as usize + n * 0x38];
                        let mut d = 0.0;
                        f(this.as_ptr() as *const u8, &mut out, &[qx, qz], &mut d, st);
                        d
                    });
                    line += &format!(", DCS {dcs_ns:.1}: {:.1}x faster than DCS (before {:.1}x)", dcs_ns / fast_ns, dcs_ns / old_ns);
                }
                println!("{line} [{acc:e}]");
            }
        }
    }
}
