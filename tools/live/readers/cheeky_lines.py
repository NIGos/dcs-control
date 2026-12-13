"""Cheeky's own failure lines, one definition for every reader (rev13, 2026-12-09 night). Standard library only.

Readers that import it: readout_block5.py (cum_*), readout_block3.py (r_a1live), readout_block2.py (a1_arm, the a1worker /
A1 starts), readout_factorial.py (CK_STOP_RX: the factorial's DcsTransportWorker lever and readout_refly.py a1live). Each
reader keeps its own PLACE rule (whole start, inside the blocks, up to the window end); only WHAT is a worker failure and what
is the DLSS 5 latch is defined here.

The transport worker's failure lines, verbatim from Cheeky's source (f9-integ external/cheeky/src, = patches/cheeky):
  dcs_transport_worker.inc dcs_worker_latch             "DCS transport worker stopped for this session: %s (0x%llX); DLSS
                                                        evaluation is back on the render thread"
  dcs_transport_worker.inc dcs_worker_log_deferred_done "DCS transport worker: a deferred done waiter gave up after %lu s:
                                                        DCS's ready value never came (%llu)"   (logged from the worker's
                                                        ~1 s line, which runs only while the worker is used: so at the
                                                        next key-on period after the waiter ran its give-up s, never in a
                                                        key-off period; rev15. Readers attribute it to "a B block up to
                                                        N s before", not to one block)
  dcs_transport_worker.hpp dcs_worker_route_name(latched_off) via "DCS transport worker not used: %s; ..."
                                                        "DCS transport worker not used: stopped after a failure on the worker"
  The "a " of the give-up line is optional here: older fixtures write "DCS transport worker: deferred done waiter gave up".
NOT the worker: Cheeky's DLSS 5 (DLSS-NR) failure latch (dlss_nr.cpp, dcs_nr_failure_latch.hpp):
  "DLSS-NR stopped for this session after %u consecutive failed evaluations view=%llu result=0x%08X
   deviceRemovedReason=0x%08X; the game's DLSS image is used without DLSS 5"
  its skip reason "DLSS 5 stopped for this session after repeated evaluation failures" and the hotkey line "DLSS-NR hotkey
  ignored: DLSS 5 stopped for this session after repeated failures" (dcs_nr_hotkey.hpp: a refused toggle, not a latch event).
  The latch closes after 30 consecutive failures on a view, or at once when the NGX result or the device's removed reason
  is DXGI_ERROR_DEVICE_REMOVED / _HUNG / _RESET / _DRIVER_INTERNAL_ERROR (dcs_nr_device_lost): those codes = device lost.
"""
import re

WORKER_FAIL_RX = re.compile(r'DCS transport worker(?: stopped for this session|: (?:a )?deferred done waiter gave up'
                            r'| not used: stopped after a failure on the worker)')
GAVEUP_RX = re.compile(r'DCS transport worker: (?:a )?deferred done waiter gave up(?: after (\d+) s\b)?')
GAVEUP_DEFAULT_S = 60          # dcs_deferred_done_give_up_ms / 1000 in the deployed build (the line names it)
NR_LATCH_RX = re.compile(r'DLSS-NR stopped for this session|DLSS 5 stopped for this session')
NR_HOTKEY = 'hotkey ignored'   # "DLSS-NR hotkey ignored: DLSS 5 stopped ...": a refused toggle after the latch, not the latch
NR_CODES_RX = re.compile(r'\bresult=0x([0-9A-Fa-f]+)(?:.*?\b(?:deviceRemovedReason|removed)=0x([0-9A-Fa-f]+))?')
DEVICE_LOST = {0x887A0005, 0x887A0006, 0x887A0007, 0x887A0020}   # dcs_nr_device_lost


def worker_failure(line):
    """True when the line is one of the transport worker's own failure lines (never the DLSS 5 latch)."""
    return bool(WORKER_FAIL_RX.search(line or ''))


def gaveup_after_s(line):
    """The give-up delay of a "deferred done waiter gave up after N s" line (N, else GAVEUP_DEFAULT_S); None for other lines."""
    m = GAVEUP_RX.search(line or '')
    if not m:
        return None
    return int(m.group(1)) if m.group(1) else GAVEUP_DEFAULT_S


def nr_latch(line):
    """None, or dict(device_lost=bool, codes=[the device-lost codes, hex str]) for a DLSS 5 (DLSS-NR) latch line (result and
    deviceRemovedReason read). The hotkey's refusal line is not one."""
    l = line or ''
    if not NR_LATCH_RX.search(l) or NR_HOTKEY in l:
        return None
    m = NR_CODES_RX.search(l)
    lost = [g for g in (m.groups() if m else ()) if g and int(g, 16) in DEVICE_LOST]
    return dict(device_lost=bool(lost), codes=['0x' + c.upper() for c in lost])
