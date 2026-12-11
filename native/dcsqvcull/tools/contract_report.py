"""Reader of the payload's frame contract ([Contract] Enable; contract_frame.h, main/contract_tick.inc). Read only; runs
under py -3 -I.

Usage:
  py -3 -I contract_report.py <DcsQvCull.log> [--json] [--min-frames N]

Reads every "frame contract: sec=..." window line (one per [Contract] LogSec) and the start / stop / reader lines,
prints each window and the run's frame-weighted figures, then the self-check verdicts the live check judges:
  views      HMD views per frame (4 quad, 2 stereo), shadow and sensor views per frame, HMD views past the count
             (unknown), frames whose HMD views differ from the collect's (count_bad), depth identity learnt and the
             views whose CopyToHMDPass ordinal and DCS depth target disagreed (mismatch).
  passes     top-level passes per frame and those without a stable id (unknown_passes), HUD (OverlayHDRPass) per frame.
  content    frames whose content time came from DCS's own xrLocateViews (pose) vs the frame's first pass (begin),
             content / model time backwards, model time unchanged between frames (sim_same).
  judder     sd / p95 of d(display time) - d(content time) between consecutive frames (ms; the A2 model's per-frame
             judder, tools\\fgpace\\contract_ct.py), outliers (> 50 ms), and the model time's step against the pose
             clock (sim_step_sd).
  lua        ([Contract] LuaCrossCheck=1) the pairing's model time minus the Lua hook's newest DCS.getModelTime
             (onSimulationFrame, the official Export path), mean / sd in ms and the identical ones.
  raw        (frame contract revision 2, [Contract] RawModelTime) DCS's raw model time per frame against the pose clock:
             raw_n pairs, raw_back / raw_same (backwards / not moving), raw_step_mean / raw_step_sd of d(raw) - d(pose)
             in ms (the raw clock tracks the pose clock when the sd is under ~0.3 ms). Absent in older logs.
  cost       self_us: the contract's render-thread us per frame (the ship-on threshold is 2 us, SHIP_ON_US).
Verdict lines: PASS / FAIL per check with the thresholds below (live check thresholds of the round's LIVE_PLAN).
"""
import argparse
import json
import re
import sys

KV = re.compile(r'([A-Za-z_][\w]*)=([^\s|]+)')
SHIP_ON_US = 2.0
UNKNOWN_PASS_PCT = 5.0       # unknown passes / all passes
MISMATCH_PCT = 0.1           # depth mismatches / depth-checked views
COUNT_BAD_PCT = 1.0          # frames with a wrong HMD view count
POSE_PCT = 99.0              # frames with a paired content time (Framegen on: the xrLocateViews hook is in)
BACKWARDS = 0                # content time backwards between frames (no event between)


def num(v):
    try:
        return float(v)
    except ValueError:
        return v


def parse_line(line):
    """One "frame contract: sec=..." line -> dict of its fields (numbers as float), or None."""
    i = line.find('frame contract: sec=')
    if i < 0:
        return None
    body = line[i + len('frame contract: '):]
    if 'frames=0 (no frame ended)' in body:
        return {'sec': num(KV.search(body).group(2)), 'frames': 0.0, 'empty': True}
    out = {}
    section = ''
    for part in body.split('|'):
        part = part.strip()
        head = part.split(' ', 1)[0]
        if '=' not in head:  # "views hmd=..." / "content pose=..."
            section = head
        for k, v in KV.findall(part):
            key = k
            if section in ('views', 'content') and k in ('hmd', 'shadow', 'sensor', 'unknown', 'pose', 'begin', 'back'):
                key = section + '_' + k
            out[key] = num(v)
        section = ''
    return out


def parse(path):
    wins, events = [], []
    with open(path, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            if 'frame contract:' not in line:
                continue
            w = parse_line(line)
            if w is not None:
                wins.append(w)
            else:
                events.append(line.split('frame contract:', 1)[1].strip())
    return wins, events


def summarize(wins):
    full = [w for w in wins if not w.get('empty') and w.get('frames', 0) > 0]
    frames = sum(w['frames'] for w in full)
    if not frames:
        return {'windows': len(wins), 'frames': 0}

    def fw(k):  # frame-weighted mean of a per-frame figure
        return sum(w.get(k, 0) * w['frames'] for w in full) / frames

    def tot(k):
        return sum(w.get(k, 0) for w in full)

    jn = tot('judder_n')
    sn = tot('sim_n')
    s = {
        'windows': len(wins), 'frames': frames, 'sec': sum(w.get('sec', 0) for w in full),
        'hmd_per_frame': fw('views_hmd'), 'shadow_per_frame': fw('views_shadow'), 'sensor_per_frame': fw('views_sensor'),
        'unknown_views': tot('views_unknown'), 'count_bad': tot('count_bad'),
        'depth_learnt': any(w.get('depth') == 'learnt' for w in full), 'depth_views': tot('depth_views'),
        'mismatch': tot('mismatch'), 'passes_per_frame': fw('passes'), 'unknown_passes': tot('unknown_passes'),
        'hud_per_frame': fw('hud'), 'content_pose': tot('content_pose'), 'content_begin': tot('content_begin'),
        'content_back': tot('content_back'), 'sim_back': tot('sim_back'), 'sim_same': tot('sim_same'),
        # sd pooled by sample count (windows' own sd; the window means are ~0)
        'judder_sd': (sum(w.get('judder_sd', 0) ** 2 * w.get('judder_n', 0) for w in full) / jn) ** 0.5 if jn else None,
        'judder_p95_max': max((w.get('judder_p95', 0) for w in full), default=None), 'judder_n': jn,
        'outliers': tot('outliers'),
        'sim_step_sd': (sum(w.get('sim_step_sd', 0) ** 2 * w.get('sim_n', 0) for w in full) / sn) ** 0.5 if sn else None,
        'xr_end': tot('xr_end'), 'events': tot('events'), 'self_us': fw('self_us'),
        'reader_windows': sum(1 for w in full if w.get('reader') == 1.0),
        # [Contract] LuaCrossCheck: pairing model time - the Lua hook's DCS.getModelTime (ms), sample-weighted
        'lua_n': tot('lua_n'), 'lua_same': tot('lua_same'),
        'lua_dsim': (sum(w.get('lua_dsim', 0) * w.get('lua_n', 0) for w in full) / tot('lua_n')) if tot('lua_n') else None,
        # frame contract revision 2: DCS's raw model time against the pose clock (pooled by pair count)
        'raw_n': tot('raw_n'), 'raw_back': tot('raw_back'), 'raw_same': tot('raw_same'),
        'raw_step_mean': (sum(w.get('raw_step_mean', 0) * w.get('raw_n', 0) for w in full) / tot('raw_n')) if tot('raw_n') else None,
        'raw_step_sd': (sum(w.get('raw_step_sd', 0) ** 2 * w.get('raw_n', 0) for w in full) / tot('raw_n')) ** 0.5 if tot('raw_n') else None,
    }
    s['fps'] = frames / s['sec'] if s['sec'] else 0
    return s


def verdicts(s):
    """(ok, text) per self-check; None ok = not judged (no data)."""
    out = []
    if not s.get('frames'):
        return [(False, 'no frame contract window with frames')]
    allp = s['passes_per_frame'] * s['frames']
    pct = lambda a, b: 100.0 * a / b if b else 0.0  # noqa: E731
    out.append((pct(s['unknown_passes'], allp) <= UNKNOWN_PASS_PCT,
                f"unknown passes {pct(s['unknown_passes'], allp):.2f} % of top-level passes (<= {UNKNOWN_PASS_PCT} %)"))
    hmd = s['hmd_per_frame']
    out.append((abs(hmd - 4) < 0.05 or abs(hmd - 2) < 0.05, f'HMD views per frame {hmd:.2f} (4 quad / 2 stereo)'))
    out.append((s['unknown_views'] == 0, f"HMD views past the count {s['unknown_views']:.0f} (0)"))
    out.append((pct(s['count_bad'], s['frames']) <= COUNT_BAD_PCT,
                f"frames with a wrong HMD view count {pct(s['count_bad'], s['frames']):.2f} % (<= {COUNT_BAD_PCT} %)"))
    if s['depth_views']:
        out.append((pct(s['mismatch'], s['depth_views']) <= MISMATCH_PCT,
                    f"ordinal vs depth identity mismatches {pct(s['mismatch'], s['depth_views']):.3f} % of "
                    f"{s['depth_views']:.0f} views (<= {MISMATCH_PCT} %)"))
    else:
        out.append((None, 'depth identity: no depth-checked view (Depth boost off or no clean QV frame)'))
    if s['xr_end']:
        out.append((pct(s['content_pose'], s['frames']) >= POSE_PCT,
                    f"frames with DCS's own content time {pct(s['content_pose'], s['frames']):.2f} % (>= {POSE_PCT} %)"))
        out.append((s['content_back'] <= BACKWARDS, f"content time backwards {s['content_back']:.0f} (0)"))
    else:
        out.append((None, 'content time: no xrEndFrame seen (cockpit mask export off: Framegen off)'))
    out.append((s['self_us'] <= SHIP_ON_US, f"own cost {s['self_us']:.2f} us per frame (<= {SHIP_ON_US} us to ship on)"))
    return out


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('log')
    ap.add_argument('--json', action='store_true')
    ap.add_argument('--min-frames', type=int, default=1)
    a = ap.parse_args(argv)
    wins, events = parse(a.log)
    s = summarize(wins)
    v = verdicts(s) if s.get('frames', 0) >= a.min_frames else [(False, f'fewer than {a.min_frames} frames')]
    if a.json:
        print(json.dumps({'windows': wins, 'events': events, 'summary': s,
                          'verdicts': [{'ok': ok, 'text': t} for ok, t in v]}, indent=1))
        return 0 if all(ok is not False for ok, _ in v) else 1
    for e in events:
        print('event:', e)
    for i, w in enumerate(wins):
        if w.get('empty'):
            print(f'window {i}: no frame ended')
            continue
        print(f"window {i}: {w.get('frames', 0):.0f} frames fps={w.get('fps', 0):.1f} hmd={w.get('views_hmd', 0):.2f} "
              f"pose={w.get('content_pose', 0):.0f}/{w.get('frames', 0):.0f} judder_sd={w.get('judder_sd', 0):.3f} "
              f"self_us={w.get('self_us', 0):.2f}")
    if s.get('frames'):
        print(f"run: {s['frames']:.0f} frames in {s['sec']:.1f} s ({s['fps']:.1f} fps), views/frame hmd "
              f"{s['hmd_per_frame']:.2f} shadow {s['shadow_per_frame']:.2f} sensor {s['sensor_per_frame']:.2f}, "
              f"passes/frame {s['passes_per_frame']:.1f}, events {s['events']:.0f}")
        js = '-' if s['judder_sd'] is None else f"{s['judder_sd']:.3f}"
        ss = '-' if s['sim_step_sd'] is None else f"{s['sim_step_sd']:.3f}"
        if s['lua_n']:
            print(f"     Lua cross-check: {s['lua_n']:.0f} samples, model time minus DCS.getModelTime "
                  f"{s['lua_dsim']:.3f} ms mean, {s['lua_same']:.0f} identical")
        if s.get('raw_n'):
            print(f"     raw model time: {s['raw_n']:.0f} pairs, step minus pose step mean {s['raw_step_mean']:.3f} ms, "
                  f"sd {s['raw_step_sd']:.3f} ms, backwards {s['raw_back']:.0f}, not moving {s['raw_same']:.0f}")
        print(f"     judder sd {js} ms (n {s['judder_n']:.0f}, outliers {s['outliers']:.0f}), model time step sd "
              f"vs pose {ss} ms, sim_same {s['sim_same']:.0f}")
    for ok, t in v:
        print(('PASS ' if ok else 'SKIP ' if ok is None else 'FAIL ') + t)
    return 0 if all(ok is not False for ok, _ in v) else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
