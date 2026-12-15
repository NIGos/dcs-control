"""Budget of an own terrain renderer for the G-buffer (OWN-RENDERER.md, section 4). Arithmetic only.

[M] measured, [E] estimate. Usage: py -3 -I budget.py
"""

ITEMS = 5433            # [M] G-buffer items per heavy frame, instr-diag census 2026-12-08 (749+802+778+804+411+720+438+731)
STOCK_US = 0.887        # [M] DCS's cost per item, net of the instrument, 16 windows (ledger row g-buffer-terrain-recorder-b1)
# [M] gbuffer_merge.py, frame 1 of the GpuDedup capture, four views: what our own draws still have to set.
DRAWS = 4278
CALLS = dict(srv=841 + 844 + 697 + 693 + 973 + 971 + 755 + 758, vb=471 + 475 + 312 + 310, ib=1104 + 1109 + 842 + 837,
             shaders=475 + 478 + 361 + 356, constants=830 + 830 + 695 + 692, draw=DRAWS)
# [M] ns per call on the calling thread, artifacts/d3d12-probe-2026-12-15/wrapper-1.log, native. Shaders and constants: VS and PS.
NS = dict(srv=36, vb=15.6, ib=13.4, shaders=15.6 + 26.8, constants=16.0 + 15.4, draw=9)
TEXTURES = 1414 + 1413 + 1211 + 1214  # [M] distinct PS textures, summed over the views

d3d = sum(CALLS[k] * NS[k] for k in CALLS) / DRAWS
tex = TEXTURES / DRAWS
# [M] the census's price of taking an item at its draw, tools/item_price_bench on dev/terrain-workers, with and without references held.
TAKE = (147, 238, 238)
CHECK = 710             # [M] ns per item, the archived shadow recorder's full check (W-3, terrain-workers-lifetime.md)
LEFT = (0.02, 0.05, 0.15)        # [E] share of items not known yet or not covered: DCS draws them, we take them
VERIFY = (0, 1 / 64, 1 / 16)     # [E] share of records checked in full each frame
# ns per item: low cost, central, high cost
COST = {
    'our D3D calls': (0.8 * d3d, d3d, 1.7 * d3d),                                     # [M] calls x bench; spread [E]
    'walk, hash, 256-byte record': (12, 46, 92),                                      # [M] walk_bench, cold; high = twice [E]
    # One cold line 21 ns, three dependent ones 65 ns [M walk_bench]. Patches need the item only (two lines), instancers also the
    # instance manager's presence and arguments. High [E].
    "item's and manager's live fields": (21, 74, 170),
    'texture request and view check': (20 * tex, 50 * tex, 100 * tex),                # [E] per distinct texture and view
    "state for DCS's next draw": (8, 20, 220),                                        # [E]; high = the shadow recorder, measured
    'rolling check': tuple(v * (CHECK + t) for v, t in zip(VERIFY, TAKE)),            # [M] prices x [E] share
    'items DCS still draws, taking': tuple(v * (887 + t) for v, t in zip(LEFT, TAKE)),
}


def main():
    print('our D3D calls: %.0f ns per draw; %.2f distinct textures per draw' % (d3d, tex))
    stock = ITEMS * STOCK_US / 1000
    total = [sum(v[i] for v in COST.values()) for i in range(3)]
    for k, v in COST.items():
        print('%-32s %s ns/item   %s ms' % (k, ' '.join('%5.0f' % x for x in v), ' '.join('%5.2f' % (x * ITEMS / 1e6) for x in v)))
    print('%-32s %s ns/item   %s ms' % ('total', ' '.join('%5.0f' % x for x in total), ' '.join('%5.2f' % (x * ITEMS / 1e6) for x in total)))
    print('stock %.2f ms; net %s ms' % (stock, ' '.join('%.2f' % (stock - x * ITEMS / 1e6) for x in total)))
    print('1.5 ms needs a total of at most %.2f us per item' % (STOCK_US - 1.5 / ITEMS * 1000))
    print('1.5 ms at the central cost needs a stock price of at least %.2f us per item' % (total[1] / 1000 + 1.5 / ITEMS * 1000))
    # The same with what the shadow recorder really paid per item [M: guard 0.29 us, state and requests 0.285 us] in place of our estimates.
    seen = 290 + 285 + d3d + 46 + COST['items DCS still draws, taking'][1]
    print("with the shadow recorder's measured check and restore: %.2f us per item, net %.2f ms" % (
        seen / 1000, stock - seen * ITEMS / 1e6))


if __name__ == '__main__':
    main()
