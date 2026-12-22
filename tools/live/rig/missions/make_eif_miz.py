"""make_eif_miz.py (2026-12-21): the rig mission of the empty items flight test (native/dcsqvcull/notes/empty-items-flight.md §8).
Nobody flies it: an AI F-16 (group "EIF", unit "EIF-1") flies the test's manoeuvres on its own route and the rig's camera rides
at its cockpit (rig_orbit.lua mode follow, F11). Made from qvbench_i23_f16_ap_nomap.miz (Caucasus; the player's F-16 on
autopilot at 3,962 m, as the leverson soak flies it), with:
  - the group EIF, parked hot and uncontrolled at Senaki (airdromeId 23, parking 4 / "03": the stand ED's own
    "F-16C Caucasus Cold and Dark" mission puts its Senaki C-130 on), invisible, immortal, weapons hold, no reaction to
    threats (its own mission script at 2 s), started at mission time 60 s: parked 60 s, taxi, take-off;
  - its route over the Kolkhida lowland (Senaki 13 m, Kutaisi 45 m): low pass 120-150 m above ground (RADIO) at 257 m/s
    (500 kt) east to Kutaisi, climb to 6,000 m, back west at 6,000 m, descent to 600 m, a 360 deg turn at 600 m on a
    circle of 2,400 m (2 g level at 200 m/s: r = v^2 / (g tan 60 deg) = 2,354 m), a second low pass at 257 m/s with a
    90 deg turn (west, then north), back to Senaki;
  - a status script: "EIFAP ..." in dcs.log every 5 s (phase, height, height above ground, speed, climb, heading, bank,
    turn rate, place) and "EIFPHASE <name> t=<mission s>" at each phase change: parked, taxi, takeoff, lowpass1, climb,
    high, descent, turn360, lowpass2, lowpass2_90, recover, land; "lost" when the unit is gone. dcs.log stamps are UTC;
  - the source's own view commands (F1 / F2 / F1 at 60 / 85 / 87 s) taken out: the rig moves the views.
  py -3 -I make_eif_miz.py <src.miz> <dst.miz>
Read only on the source; the destination is written whole. Standard library only."""
import math
import re
import sys
import zipfile

BS = chr(92)
SENAKI = {'airdromeId': 23, 'parking': 4, 'parking_id': '03', 'x': -281562.28044481, 'y': 646425.05699916, 'heading': 3.1259767089899}
SENAKI_RWY = (-281782.46875, 647279.46875)   # the field's point of ED's own routes (Land)
KT500, LOWAGL = 257.0, 120.0
CIRCLE_C, CIRCLE_R, CIRCLE_V = (-300000.0, 652000.0), 2400.0, 200.0

# (label of the leg that ends here, x, y(=z east), alt, alt_type, speed m/s)
ROUTE = [
    ('takeoff', -283500, 660000, 150, 'RADIO', 230),
    ('lowpass1', -286000, 670000, LOWAGL, 'RADIO', KT500),
    ('lowpass1', -290000, 690000, LOWAGL, 'RADIO', KT500),
    ('climb', -300000, 712000, 6000, 'BARO', 230),
    ('high', -312000, 685000, 6000, 'BARO', 230),
    ('descent', -304000, 662000, 600, 'BARO', 210),
]
EXIT = [
    ('lowpass2', -296000, 640000, LOWAGL, 'RADIO', KT500),
    ('lowpass2', -296000, 632000, LOWAGL, 'RADIO', KT500),     # the 90 deg corner: west, then north
    ('lowpass2_90', -270000, 632000, LOWAGL, 'RADIO', KT500),
    ('recover', -282000, 640000, 600, 'BARO', 180),
]


def circle(entry):
    """9 points (the first again at the end: a whole turn) on the circle, clockwise seen from above, from the point nearest the entry."""
    cx, cz = CIRCLE_C
    a0 = math.atan2(entry[1] - cz, entry[0] - cx)
    pts = []
    for i in range(9):
        a = a0 + i * math.pi / 4    # x north, z east: increasing angle = north -> east = clockwise
        pts.append(('turn360', cx + CIRCLE_R * math.cos(a), cz + CIRCLE_R * math.sin(a), 600, 'BARO', CIRCLE_V))
    return pts


def waypoints():
    return ROUTE + circle(ROUTE[-1][1:3]) + EXIT


def lua(v, ind=0):
    t = '\t' * ind
    if isinstance(v, bool):
        return 'true' if v else 'false'
    if isinstance(v, (int, float)):
        return repr(v) if isinstance(v, int) else ('%.6f' % v)
    if isinstance(v, str):
        return '"' + v.replace(BS, BS + BS).replace('"', BS + '"') + '"'
    if isinstance(v, dict):
        if not v:
            return '{}'
        out = '\n' + t + '{\n'
        for k, x in v.items():
            key = '[%d]' % k if isinstance(k, int) else '["%s"]' % k
            out += t + '\t' + key + ' = ' + lua(x, ind + 1) + ',\n'
        return out + t + '}'
    raise TypeError(type(v))


def point(label, x, y, alt, alt_type, speed, **more):
    p = {'alt': alt, 'action': 'Turning Point', 'alt_type': alt_type, 'speed': float(speed),
         'task': {'id': 'ComboTask', 'params': {'tasks': {}}}, 'type': 'Turning Point', 'ETA': 0, 'ETA_locked': False,
         'y': float(y), 'x': float(x), 'name': label, 'speed_locked': True, 'formation_template': ''}
    p.update(more)
    return p


def group(gid, uid):
    pts = {1: point('parked', SENAKI['x'], SENAKI['y'], 13, 'BARO', 0, action='From Parking Area Hot', type='TakeOffParkingHot',
                    ETA_locked=True, airdromeId=SENAKI['airdromeId'])}
    for i, w in enumerate(waypoints(), 2):
        pts[i] = point(*w)
    pts[len(pts) + 1] = point('land', SENAKI_RWY[0], SENAKI_RWY[1], 13, 'BARO', 140, action='Landing', type='Land', airdromeId=23)
    unit = {'alt': 13, 'alt_type': 'BARO', 'skill': 'High', 'parking': SENAKI['parking'], 'parking_id': SENAKI['parking_id'],
            'speed': 0.0, 'type': 'F-16C_50', 'unitId': uid, 'psi': -SENAKI['heading'], 'onboard_num': '091',
            'x': SENAKI['x'], 'y': SENAKI['y'], 'name': 'EIF-1',
            'payload': {'pylons': {}, 'fuel': 3249, 'flare': 60, 'chaff': 60, 'gun': 100},
            'heading': SENAKI['heading'], 'callsign': {1: 1, 2: 9, 3: 1, 'name': 'Enfield91'}}
    return {'lateActivation': False, 'tasks': {}, 'radioSet': False, 'task': 'Nothing', 'uncontrolled': True, 'taskSelected': True,
            'route': {'routeRelativeTOT': True, 'points': pts}, 'groupId': gid, 'hidden': False, 'units': {1: unit},
            'y': SENAKI['y'], 'x': SENAKI['x'], 'name': 'EIF', 'communication': True, 'start_time': 0, 'modulation': 0, 'frequency': 305}


def status_script():
    """The mission's own script (mission scripting environment): settings of the group, its start at 60 s, the status lines."""
    legs = [(w[0], w[1], w[2]) for w in waypoints()]
    tab = ','.join('{"%s",%.0f,%.0f}' % l for l in legs)
    return (
        "local W={" + tab + "} "
        "local function ctl() local g=Group.getByName('EIF') return g and g:getController() end "
        "local c=ctl() if c then pcall(function() c:setCommand({id='SetInvisible',params={value=true}}) end) "
        "pcall(function() c:setCommand({id='SetImmortal',params={value=true}}) end) "
        "pcall(function() c:setOption(0,4) end) pcall(function() c:setOption(1,0) end) end "
        "env.info('EIFAP settings '..tostring(c~=nil)) "
        "timer.scheduleFunction(function() local c2=ctl() local ok,e=pcall(function() c2:setCommand({id='Start',params={}}) end) "
        "env.info('EIFAP start '..tostring(ok)..' '..tostring(e)) return nil end,nil,timer.getTime()+58) "
        "local ph,leg,best,turned,lastH,n,lt='parked',1,1e18,0,nil,0,nil "
        "local function say(p,t) ph=p env.info(string.format('EIFPHASE %s t=%.1f',p,t)) end "
        "env.info('EIFPHASE parked t=0.0') "
        "local function tick() local t=timer.getTime() local u=Unit.getByName('EIF-1') "
        "if not u or not u:isExist() then if ph~='lost' then say('lost',t) end return t+1 end "
        "local p=u:getPoint() local v=u:getVelocity() local s=math.sqrt(v.x*v.x+v.y*v.y+v.z*v.z) "
        "local agl=p.y-land.getHeight({x=p.x,y=p.z}) local o=u:getPosition() "
        "local hdg=math.deg(math.atan2(o.x.z,o.x.x))%360 local bank=math.deg(math.atan2(-o.z.y,o.y.y)) "
        "local rate=0 if lastH and lt and t>lt then rate=((hdg-lastH+540)%360-180)/(t-lt) end lastH,lt=hdg,t "
        "local air=u:inAir() "
        "if ph=='parked' and s>1 then say(air and 'takeoff' or 'taxi',t) end "
        "if ph=='taxi' and air then say('takeoff',t) end "
        "if air and ph~='parked' and ph~='taxi' and ph~='lost' and leg<=#W then "
        "local w=W[leg] local d=math.sqrt((p.x-w[2])^2+(p.z-w[3])^2) "
        "local pass=d<2500 or (best<6000 and d>best+50) "
        "if w[1]=='turn360' then turned=turned+math.abs(rate) pass=(turned>=330) or (d<600) end "
        "if pass then best=1e18 local done=w[1] leg=leg+1 "
        "if w[1]=='turn360' and turned>=330 then while W[leg] and W[leg][1]=='turn360' do leg=leg+1 end end "
        "local nx=W[leg] and W[leg][1] or 'land' if nx~=ph then say(nx,t) end "
        "else best=math.min(best,d) end end "
        "n=n+1 if n%5==1 then env.info(string.format('EIFAP t=%.1f phase=%s leg=%d alt=%.0f agl=%.0f spd=%.1f vy=%.1f hdg=%.0f bank=%.0f rate=%.1f turned=%.0f x=%.0f z=%.0f air=%s',"
        "t,ph,leg,p.y,agl,s,v.y,hdg,bank,rate,turned,p.x,p.z,tostring(air))) end "
        "return t+1 end "
        "timer.scheduleFunction(tick,nil,timer.getTime()+1)")


def q(s):
    return '"' + s.replace(BS, BS + BS).replace('"', BS + '"') + '"'


def add_trigger(m, cond, action, once=True):
    """One more trigger (condition, action) in the mission's trig tables (the same way as artifacts\\empty-draws\\missions\\make_ap_miz_any.py)."""
    trig0, trig1 = m.index('\t["trig"] = '), m.index('-- end of ["trig"]')
    head, trig, tail = m[:trig0], m[trig0:trig1], m[trig1:]

    def body(section):
        rx = re.compile(r'(\t\t\["%s"\] = \n\t\t\{\n)(.*?)(\t\t\}, -- end of \["%s"\])' % (section, section), re.S)
        mm = rx.search(trig)
        assert mm, section
        return mm, len(re.findall(r'^\t\t\t\[\d+\] = ', mm.group(2), re.M))
    mm, n = body('actions')
    k = n + 1
    trig = trig[:mm.end(2)] + '\t\t\t[%d] = %s,\n' % (k, q(action + (' mission.trig.func[%d]=nil;' % k if once else ''))) + trig[mm.end(2):]
    for sec, text in (('conditions', cond), ('func', 'if mission.trig.conditions[%d]() then mission.trig.actions[%d]() end' % (k, k))):
        mm, n2 = body(sec)
        assert n2 == n, (sec, n2, n)
        trig = trig[:mm.end(2)] + '\t\t\t[%d] = %s,\n' % (k, q(text)) + trig[mm.end(2):]
    mm, n2 = body('flag')    # DCS runs a trigger only with its flag: without it the flight of 2026-12-22 stayed parked
    assert n2 == n, ('flag', n2, n)
    trig = trig[:mm.end(2)] + '\t\t\t[%d] = true,\n' % k + trig[mm.end(2):]
    return head + trig + tail


def make(src, dst):
    zin = zipfile.ZipFile(src)
    m = zin.read('mission').decode('utf-8')
    # the source's view commands (F1 / F2 / F1 at 60 / 85 / 87 s): the rig moves the views
    n_views = 0
    for k in (10, 11, 12):
        rx = re.compile(r'a_set_command\([78]\); mission\.trig\.func\[%d\]=nil;' % k)
        m, c = rx.subn('mission.trig.func[%d]=nil;' % k, m)
        n_views += c
    assert n_views == 3, n_views
    gid = max(map(int, re.findall(r'\["groupId"\] = (\d+)', m))) + 1
    uid = max(map(int, re.findall(r'\["unitId"\] = (\d+)', m))) + 1
    # the blue plane groups (USA): the player's own list
    at = m.index('"Player"')
    p0 = m.rfind('["plane"] = ', 0, at)
    g0 = m.index('["group"] = ', p0)
    end = m.index('-- end of ["group"]', g0)
    close = m.rfind('}', g0, end)              # "}, -- end of ["group"]"
    ind = m[m.rfind('\n', 0, close) + 1:close]
    entries = re.findall(r'^%s\t\[(\d+)\] = ' % re.escape(ind), m[g0:close], re.M)
    k = max(map(int, entries)) + 1
    text = '%s\t[%d] = %s, -- EIF (make_eif_miz.py)\n' % (ind, k, lua(group(gid, uid), len(ind) + 1).lstrip('\n').lstrip('\t'))
    m = m[:close] + text + m[close:]
    m = add_trigger(m, 'return(c_time_after(2) )', 'a_do_script(' + q(status_script()) + ');')
    zout = zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED)
    for it in zin.infolist():
        zout.writestr(it, m.encode('utf-8') if it.filename == 'mission' else zin.read(it.filename))
    zout.close()
    return gid, uid


if __name__ == '__main__':
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(2)
    g, u = make(sys.argv[1], sys.argv[2])
    print('written %s: group EIF id %d, unit EIF-1 id %d, %d route points' % (sys.argv[2], g, u, len(waypoints()) + 2))
