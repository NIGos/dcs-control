"""The table tests/edge_lead_tests.cpp compares xrfg/edge_lead.hpp with: the same rule written a second time, in Python, over a
made-up head. Prints edge_lead_reference.inc: py -3 -I tests/edge_lead_reference.py > tests/edge_lead_reference.inc

One row per call: settings (0 designed, 1 calm), time of the call (ms), lead (ms), then the forecast as a rotation vector in the
head's own axes (degrees). The head's samples are 11 ms apart, the newest at the call, without noise. No recorded head is in here."""
import math

DEG = 180.0 / math.pi
SETTINGS = (dict(window=33.0, quiet=5.0, moving=15.0, brake=1.0, push=0.3), dict(window=55.0, quiet=15.0, moving=40.0, brake=0.5, push=0.0))
PUSH_MS, GAIN, CAP, STEP = 40.0, 0.9, 15.0, 11.0
# (start ms, length ms, degrees of yaw, pitch, roll): looks left and right, one turned back at once, a slow one, a nod
MOVES = ((200, 850, 70, -6, 8), (1150, 700, -80, 4, -10), (1800, 500, 40, 0, 5), (2400, 1300, 20, -15, 0), (3700, 500, 5, 30, -3), (4250, 300, -25, -20, 6))


def turn(t):
    """Yaw, pitch and roll at t ms: every move with a bell-shaped speed."""
    out = [0.0, 0.0, 0.0]
    for start, length, *by in MOVES:
        s = min(1.0, max(0.0, (t - start) / length))
        for i in range(3):
            out[i] += by[i] * s * s * s * (10.0 + s * (-15.0 + 6.0 * s))
    return out


def mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx, aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def about(axis, degrees):
    half = degrees / DEG / 2.0
    q = [0.0, 0.0, 0.0, math.cos(half)]
    q[axis] = math.sin(half)
    return tuple(q)


def head(t):
    yaw, pitch, roll = turn(t)
    return mul(mul(about(1, yaw), about(0, pitch)), about(2, roll))


def vector(q):
    x, y, z, w = q if q[3] >= 0.0 else tuple(-c for c in q)
    n = math.sqrt(x * x + y * y + z * z)
    s = 2.0 * math.atan2(n, w) / n if n > 1e-12 else 2.0
    return (x * s, y * s, z * s)


def forecast(t, lead, window, quiet, moving, brake, push):
    n = round(window / STEP)
    now = head(t)
    back = tuple(-c for c in now[:3]) + (now[3],)
    seen = [vector(mul(back, head(t - STEP * i))) for i in range(n + 1)]                       # the turn from now back to each sample
    rate = [[(seen[i][a] - seen[i + 1][a]) / STEP for a in range(3)] for i in range(n)]        # rad/ms, newest first
    mid = [-STEP * (i + 0.5) for i in range(n)]
    centre = sum(mid) / n
    spread = sum((m - centre) ** 2 for m in mid)
    slope = [sum((mid[i] - centre) * rate[i][a] for i in range(n)) / spread for a in range(3)]
    v = [sum(rate[i][a] for i in range(n)) / n - slope[a] * centre for a in range(3)]
    speed = max(1e-12, math.sqrt(sum(c * c for c in v)))
    half = max(1, n // 2)
    seen_speed = math.sqrt(sum((sum(rate[i][a] for i in range(half)) / half) ** 2 for a in range(3))) * DEG * 1e3
    along = sum(slope[a] * v[a] for a in range(3)) / speed
    if along < 0.0 and brake > 0.0:
        slow = -along * brake
        stop = min(lead, speed / slow)
        way = speed * stop - 0.5 * slow * stop * stop
    else:
        q = min(lead, PUSH_MS)
        way = speed * lead + max(0.0, along) * push * (q * lead - 0.5 * q * q)
    r = min(1.0, max(0.0, (seen_speed - quiet) / (moving - quiet)))
    angle = min(way * r * r * (3.0 - 2.0 * r) * GAIN * DEG, CAP)
    return [c / speed * angle for c in v]


if __name__ == '__main__':
    print('// Made by edge_lead_reference.py: settings, ms of the call, ms of lead, the forecast in degrees about x, y, z.')
    for kind, settings in enumerate(SETTINGS):
        for i in range(100):
            t, lead = 100.0 + 46.0 * i, (44.0, 74.0, 95.0)[i % 3]
            print('{%d, %.0f, %.0f, {%s}},' % (kind, t, lead, ', '.join('%.5f' % (c + 0.0) for c in forecast(t, lead, **settings))))
