"""Static test of make_eif_miz.py (2026-12-21): the mission it writes is loaded as Lua (lupa) and checked: the group, its
route against the flight test's manoeuvres, the triggers, and its status script run against stand-ins of DCS's mission
scripting (Group, Unit, timer, land, env) on a flown-through route, which must give every phase in order.
  py -3 -I test_make_eif_miz.py [src.miz]
Skips (exit 0) without lupa or without the source mission."""
import math
import os
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_eif_miz as mk  # noqa: E402

SRC = sys.argv[1] if len(sys.argv) > 1 else r'E:\Storage\Code Projects\DCSControl\artifacts\fable-audit-2026-12-07\live\missions\qvbench_i23_f16_ap_nomap.miz'
fails = 0


def check(ok, what, *more):
    global fails
    fails += 0 if ok else 1
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok or not more else '  ' + repr(more)[:300]))


try:
    from lupa import LuaRuntime
except ImportError:
    print('SKIP: no lupa')
    sys.exit(0)
if not os.path.exists(SRC):
    print('SKIP: no source mission ' + SRC)
    sys.exit(0)

dst = os.path.join(tempfile.mkdtemp(prefix='eifmiz'), 'eif.miz')
gid, uid = mk.make(SRC, dst)
z = zipfile.ZipFile(dst)
check(sorted(z.namelist()) == sorted(zipfile.ZipFile(SRC).namelist()), 'the same files as the source')
text = z.read('mission').decode('utf-8')
L = LuaRuntime(unpack_returned_tuples=True)
L.execute('math.atan2 = math.atan2 or math.atan; loadstring = loadstring or load')
L.execute(text)
M = L.globals().mission
check(M is not None, 'the mission loads as Lua')


def items(t):
    return [t[k] for k in sorted(k for k in t.keys() if isinstance(k, int))] if t is not None else []


gids, uids, eif, player_country = [], [], None, None
for side in ('blue', 'red', 'neutrals'):
    co = M.coalition[side]
    if co is None:
        continue
    for c in items(co.country):
        for cat in ('plane', 'helicopter', 'vehicle', 'ship', 'static'):
            if c[cat] is None:
                continue
            for g in items(c[cat].group):
                gids.append(g.groupId)
                for u in items(g.units):
                    uids.append(u.unitId)
                    if u.skill == 'Player':
                        player_country = (side, c.name)
                if g.name == 'EIF':
                    eif = (side, c.name, cat, g)
check(len(gids) == len(set(gids)) and len(uids) == len(set(uids)), 'group and unit ids unique', len(gids), len(uids))
check(eif is not None and eif[:2] == player_country and eif[2] == 'plane', 'the EIF group: a plane group beside the player\'s', eif and eif[:3], player_country)
g = eif[3]
u = g.units[1]
check(u.name == 'EIF-1' and u.type == 'F-16C_50' and u.skill == 'High' and g.uncontrolled and not g.lateActivation and g.groupId == gid and u.unitId == uid,
      'one AI F-16C, uncontrolled (started by the script), active from the start')
P = items(g.route.points)
p1 = P[0]
check(p1.type == 'TakeOffParkingHot' and p1.airdromeId == 23 and u.parking == 4 and u.parking_id == '03', 'parked hot at Senaki, stand 4 / 03')
check(P[-1].type == 'Land' and P[-1].airdromeId == 23, 'the route ends with a landing at Senaki')

legs = [(p.name, p.x, p.y, p.alt, p.alt_type, p.speed) for p in P[1:-1]]
low = [x for x in legs if x[0] in ('lowpass1', 'lowpass2', 'lowpass2_90')]
check(low and all(x[4] == 'RADIO' and 100 <= x[3] <= 150 and abs(x[5] - 257) < 1 for x in low), 'the low passes: 100-150 m above ground, 257 m/s (500 kt)')
check(any(x[0] == 'climb' and x[3] == 6000 and x[4] == 'BARO' for x in legs), 'a climb to 6,000 m')
circ = [x for x in legs if x[0] == 'turn360']
cx, cz = mk.CIRCLE_C
rs = [math.hypot(x[1] - cx, x[2] - cz) for x in circ]
angs = [math.degrees(math.atan2(x[2] - cz, x[1] - cx)) for x in circ]
steps = [((b - a + 540) % 360) - 180 for a, b in zip(angs, angs[1:])]
g_level = mk.CIRCLE_V ** 2 / (9.81 * mk.CIRCLE_R)   # tan(bank); load factor = sqrt(1 + tan^2)
nz = math.sqrt(1 + g_level ** 2)
check(len(circ) == 9 and all(abs(r - mk.CIRCLE_R) < 1 for r in rs) and all(abs(s - 45) < 0.01 for s in steps) and all(x[3] == 600 for x in circ),
      'the 360: nine points on a circle of 2,400 m at 600 m, clockwise, back to the first', rs[:2], steps[:2])
check(1.9 <= nz <= 2.1, 'the 360 at 200 m/s on 2,400 m is a %.2f g level turn' % nz)
i = [x[0] for x in legs].index('lowpass2_90')
a, b, c = legs[i - 2], legs[i - 1], legs[i]
h1 = math.degrees(math.atan2(b[2] - a[2], b[1] - a[1]))
h2 = math.degrees(math.atan2(c[2] - b[2], c[1] - b[1]))
turn = ((h2 - h1 + 540) % 360) - 180
check(abs(abs(turn) - 90) < 1, 'the second low pass turns 90 deg', turn)
check(all(-320000 <= x[1] <= -265000 and 625000 <= x[2] <= 715000 for x in legs),
      'every point over the Kolkhida lowland box between Senaki and Kutaisi (terrain heights: checked by the first start)')
# time of each phase at the commanded speeds (straight legs; the climb and the descent at the AI's own rates)
t, per, prev = 0.0, {}, (p1.x, p1.y)
for x in legs:
    d = math.hypot(x[1] - prev[0], x[2] - prev[1])
    per[x[0]] = per.get(x[0], 0) + d / x[5]
    t += d / x[5]
    prev = (x[1], x[2])
print('      legs (s at the commanded speed): ' + ', '.join('%s %.0f' % kv for kv in per.items()) + '; route %.0f s after take-off' % t)
check(per['lowpass1'] >= 100 and per['lowpass2'] + per['lowpass2_90'] >= 100 and t - per['recover'] < 900,
      'each low pass at least 100 s, take-off to the end of the second low pass under 15 min')

# triggers: as many conditions as actions and funcs; the view commands gone; the new action runs
tr = M.trig
na, nc, nf = (len(items(tr[k])) for k in ('actions', 'conditions', 'func'))
check(na == nc == nf, 'the trigger tables line up', na, nc, nf)
acts = items(tr.actions)
check(not any('a_set_command(7)' in a or 'a_set_command(8)' in a for a in acts), 'the source\'s F1 / F2 view commands are gone')
L.execute('captured = nil; function a_do_script(s) captured = s end; mission = mission or {}; mission.trig = mission.trig or {}')
L.execute('mission.trig.func = mission.trig.func or {}')
L.execute(acts[-1])
script = L.globals().captured
check(script is not None and 'EIFPHASE' in script, 'the new trigger runs the status script')
check(items(tr.conditions)[-1] == 'return(c_time_after(2) )', 'at mission time 2 s')

# the status script on a flown route
L.execute(r'''
SIM = {t = 2, logs = {}, fns = {}, cmds = {}, opts = {}, pos = {x = 0, y = 13, z = 0}, vel = {x = 0, y = 0, z = 0}, hdg = 0, air = false, alive = true}
env = {info = function(m) table.insert(SIM.logs, m) end}
timer = {getTime = function() return SIM.t end, scheduleFunction = function(f, a, at) table.insert(SIM.fns, {f = f, a = a, at = at}) end}
land = {getHeight = function(p) return 20 end}
local ctl = {setCommand = function(_, c) table.insert(SIM.cmds, c.id) end, setOption = function(_, k, v) SIM.opts[k] = v end}
Group = {getByName = function(n) if n == 'EIF' then return {getController = function() return ctl end} end end}
local unit = {
  isExist = function() return SIM.alive end,
  getPoint = function() return {x = SIM.pos.x, y = SIM.pos.y, z = SIM.pos.z} end,
  getVelocity = function() return {x = SIM.vel.x, y = SIM.vel.y, z = SIM.vel.z} end,
  inAir = function() return SIM.air end,
  getPosition = function() local h = SIM.hdg return {x = {x = math.cos(h), y = 0, z = math.sin(h)}, y = {x = 0, y = 1, z = 0}, z = {x = -math.sin(h), y = 0, z = math.cos(h)}} end,
}
Unit = {getByName = function(n) if n == 'EIF-1' then return unit end end}
function SIM.run(to)
  while true do
    local nxt, at = nil, math.huge
    for i, e in ipairs(SIM.fns) do if e.at < at then nxt, at = i, e.at end end
    if not nxt or at > to then SIM.t = to return end
    local e = table.remove(SIM.fns, nxt)
    SIM.t = at
    local r = e.f(e.a, at)
    if r then table.insert(SIM.fns, {f = e.f, a = e.a, at = r}) end
  end
end
''')
S = L.globals().SIM
L.execute(script)
S.pos.x, S.pos.z = p1.x, p1.y
L.globals().SIM.run(60.5)
cmds = list(S.cmds.values())
check(cmds == ['SetInvisible', 'SetImmortal', 'Start'] and S.opts[0] == 4 and S.opts[1] == 0,
      'invisible, immortal, weapons hold, no reaction; started at 60 s', cmds)


def fly_to(x, zz, alt, v, dt=1.0):
    """Straight to the point at v (the stand-in aircraft turns at once); the script ticks each second."""
    while True:
        dx, dz = x - S.pos.x, zz - S.pos.z
        d = math.hypot(dx, dz)
        if d < v * dt:
            return
        S.hdg = math.atan2(dz, dx)
        S.vel.x, S.vel.z = v * dx / d, v * dz / d
        S.pos.x += S.vel.x * dt
        S.pos.z += S.vel.z * dt
        S.pos.y += (alt + (20 if alt < 1000 else 0) - S.pos.y) * 0.05
        L.globals().SIM.run(S.t + dt)


fly_to(-281700, 647000, 13, 8)          # taxi
S.air = True
for x in legs:
    fly_to(x[1], x[2], x[3], x[5])
    if x[0] == 'turn360':               # a circle, flown point by point, turns 45 deg per point: the script integrates the heading
        pass
fly_to(P[-1].x, P[-1].y, 13, 140)
logs = [str(x) for x in S.logs.values()]
phases = [x.split()[1] for x in logs if x.startswith('EIFPHASE')]
want = ['parked', 'taxi', 'takeoff', 'lowpass1', 'climb', 'high', 'descent', 'turn360', 'lowpass2', 'lowpass2_90', 'recover', 'land']
check(phases == want, 'every phase in order on the flown route', phases)
check(sum(1 for x in logs if x.startswith('EIFAP t=')) > 50, 'status lines every 5 s')
S.alive = False
L.globals().SIM.run(S.t + 2)
check(str(list(S.logs.values())[-1]).startswith('EIFPHASE lost'), 'a unit gone is told once')
print(f'{fails} failure(s)')
sys.exit(1 if fails else 0)
