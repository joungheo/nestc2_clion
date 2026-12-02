#!/usr/bin/env python3
# #### JO added (2026-12-01, docs/evta_fusion_gemm_design.md §7 A2): which consecutive EVTA calls could run as one fused group
# (layer fusion: the intermediate tensor stays in on-chip SRAM, moved out -> inp instead of STORE + LOAD through DRAM) and what
# that saves, from the same inputs as runsim.py (EVTA_REPLAY_DUMP + EVTA_RUN lines, runsim_capture.sh).
#
# The graph comes from DRAM addresses, not from the bundle: a call = the runs of one replay record in a row; call P feeds the next
# call C when C's inp LOADs read bytes that P's STOREs wrote. Fusing P -> C (rule "whole"): the intermediate tensor (P's written
# bytes) fits in half the inp SRAM (the other half for P's own input tiles), so P moves its whole output into inp and C reads it there.
# Chains P -> C -> D fuse when every tensor fits. In the timeline (runsim.simulate) C's LOADs of that tensor take no DRAM time and
# P's STOREs of it become on-chip moves (16 B per cycle, no DRAM latency), unless a later call (not C) also reads the tensor: then
# the STORE stays. Readers on the CPU (between calls) are not seen: such a tensor is fused here but would keep its STORE.
#
# usage: tests/fusion_plan.py [--params runsim_params_dma.json] [--inp 64,128,256] [--pc 1x1,2x2] [--move 16|free] [-v] <dump dir> ...
#   --rule whole|group: pairs P -> P+1 whose tensor fits, or groups of consecutive calls whose live tensors fit (residuals too)
#   --move: bytes per cycle of the out -> inp move (16: through the store module; free: the GEMM reads its input in place)
import sys, os, json, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import runsim as R

EB = {1: 256, 2: 16}   # wgt, inp entry bytes; out (STORE) 16


def spans(d, eb):
    """the DRAM byte intervals [a, b) of a LOAD / STORE, one per row"""
    if not d['n']:
        return []
    base = d['dram'] * eb
    return [(base + y * d['stride'] * eb, base + y * d['stride'] * eb + d['x'] * eb) for y in range(d['y'])]


def merge(iv):
    iv = sorted(iv)
    out = []
    for a, b in iv:
        if out and a <= out[-1][1]:
            out[-1][1] = max(out[-1][1], b)
        else:
            out.append([a, b])
    return out


def overlap(x, y):
    """bytes in both merged interval lists"""
    i = j = s = 0
    while i < len(x) and j < len(y):
        a, b = max(x[i][0], y[j][0]), min(x[i][1], y[j][1])
        if a < b:
            s += b - a
        if x[i][1] < y[j][1]:
            i += 1
        else:
            j += 1
    return s


def inside(a, b, iv):
    for x, y in iv:
        if a < y and b > x:
            return True
    return False


def merge_uops(ins):
    """vtalib EVTA_UOP_MERGE (default since 2026-12-01): a uop LOAD contiguous with the run's previous one joins it"""
    out, head = [], None
    for d in ins:
        if d['op'] == 'LOAD' and d['mem'] == 0 and d['n']:
            if head is not None and d['sram'] == head['sram'] + head['x'] and d['dram'] == head['dram'] + head['x']:
                head['x'] += d['x']; head['n'] = head['ent'] = head['x']
                d = dict(d, n=0, x=0, ent=0)
            else:
                d = dict(d); head = d
        out.append(d)
    return out


def calls_of(model):
    """[(first run index, last + 1)] over seq; a call = consecutive runs of the same record"""
    segs, seq, meas = model
    calls = []
    for i, k in enumerate(seq):
        if calls and seq[calls[-1][1] - 1][0] == k[0]:
            calls[-1][1] = i + 1
        else:
            calls.append([i, i + 1])
    return calls


def graph(model):
    segs, seq, meas = model
    calls = calls_of(model)
    W, Rd = [], []
    for c0, c1 in calls:
        w, r = [], []
        for k in seq[c0:c1]:
            for d in segs[k]:
                if d['op'] == 'STORE':
                    w += spans(d, 16)
                elif d['op'] == 'LOAD' and d['mem'] == 2:
                    r += spans(d, 16)
        W.append(merge(w))
        Rd.append(merge(r))
    edges = []   # (P, bytes of the tensor, bytes C reads of it, other readers)
    for p in range(len(calls) - 1):
        ov = overlap(W[p], Rd[p + 1])
        if not ov:
            continue
        size = sum(b - a for a, b in W[p])
        later = any(overlap(W[p], Rd[q]) for q in range(p + 2, len(calls)))
        edges.append((p, size, ov, later))
    return calls, W, edges


def readers(W, Rd, p):
    return [q for q in range(p + 1, len(Rd)) if overlap(W[p], Rd[q])]


def groups(model, budget):
    """rule "group": consecutive calls joined greedily while the tensors made inside the group and still to be read inside it
    fit in half the inp SRAM at every call boundary (a residual read three calls later stays on chip). Returns
    [(first call, last call + 1)] of groups of two calls or more, with W, Rd."""
    calls, W, edges = graph(model)
    Rd = []
    segs, seq, meas = model
    for c0, c1 in calls:
        r = []
        for k in seq[c0:c1]:
            for d in segs[k]:
                if d['op'] == 'LOAD' and d['mem'] == 2:
                    r += spans(d, 16)
        Rd.append(merge(r))
    rd = [readers(W, Rd, p) for p in range(len(calls))]
    size = [sum(b - a for a, b in W[p]) for p in range(len(calls))]
    out, g0 = [], 0
    for c in range(1, len(calls) + 1):
        ok = c < len(calls) and any(q == c for q in rd[c - 1])       # c reads what c - 1 wrote
        if ok:
            for t in range(g0, c + 1):                                 # live at the boundary before c + 1
                live = sum(size[p] for p in range(g0, t) if any(t <= q <= c for q in rd[p]))
                if live > budget // 2:
                    ok = False
                    break
        if not ok:
            if c - g0 >= 2:
                out.append((g0, c))
            g0 = c
    return calls, W, Rd, rd, out


def apply_groups(model, calls, W, Rd, rd, grs, P, move=16.0):
    """C's inp LOADs of a tensor made in its group take no DRAM time; the STORE of a tensor read only inside its group
    becomes a move (or nothing with move 0)"""
    segs, seq, meas = model
    onchip = move / (P['bw'] / R.CLK) if move else 0
    gof = {}
    for gi, (a, b) in enumerate(grs):
        for c in range(a, b):
            gof[c] = (a, b)
    mods = {}
    saved = 0
    for ci, (c0, c1) in enumerate(calls):
        if ci not in gof:
            continue
        a, b = gof[ci]
        inner = [W[p] for p in range(a, ci) if ci in rd[p]]
        keep = [q for q in rd[ci] if q >= b]
        for i in range(c0, c1):
            k = seq[i]
            o = []
            for d in segs[k]:
                if d['op'] == 'LOAD' and d['mem'] == 2 and d['n']:
                    sp = spans(d, 16)
                    if sp and any(inside(sp[0][0], sp[-1][1], w) for w in inner):
                        saved += d['n'] * 16
                        d = dict(d, n=0)
                if d['op'] == 'STORE' and d['n'] and not keep and ci + 1 < b:
                    saved += d['n'] * 16
                    d = dict(d, x=d['x'] / onchip) if onchip else dict(d, n=0)
                o.append(d)
            mods[(i, k)] = o
    return mods, saved


def plan(model, budget):
    """the edges fused under the rule "whole" with half the inp SRAM (bytes) for the tensor"""
    calls, W, edges = graph(model)
    return calls, W, [e for e in edges if e[1] <= budget // 2]


def apply(model, calls, W, fused, P, move=16.0):
    segs, seq, meas = model
    run_call = {}
    for ci, (c0, c1) in enumerate(calls):
        for i in range(c0, c1):
            run_call[i] = ci
    prod = {e[0]: e for e in fused}               # producer call -> edge
    cons = {e[0] + 1: W[e[0]] for e in fused}     # consumer call -> tensor
    onchip = move / (P['bw'] / R.CLK) if move else 0   # a move: <move> B per cycle (0: free, GEMM reads it in place)
    mods = {}
    for i, k in enumerate(seq):
        ci = run_call[i]
        ins = segs[k]
        if ci not in prod and ci not in cons:
            continue
        out = []
        for d in ins:
            if ci in cons and d['op'] == 'LOAD' and d['mem'] == 2 and d['n']:
                sp = spans(d, 16)
                if sp and inside(sp[0][0], sp[-1][1], cons[ci]):
                    d = dict(d, n=0)
            if ci in prod and d['op'] == 'STORE' and d['n'] and not prod[ci][3]:
                d = dict(d, x=d['x'] / onchip, rmove=True) if onchip else dict(d, n=0)
            out.append(d)
        mods[(i, k)] = out
    return mods


def run(model, P, pc, mods):
    """runsim totals with per-run instruction overrides (mods keyed by (seq index, key))"""
    segs, seq, meas = model
    tot = 0.0
    for i, k in enumerate(seq):
        ins = mods.get((i, k), segs[k])
        e, _ = R.simulate(ins, P, pc=pc)
        tot += max(e / R.CLK, meas[k]) if k[0] == 0 else e / R.CLK   # first call as runsim.totals
    return tot / 1e3


def main():
    argv = sys.argv[1:]
    here = os.path.dirname(os.path.abspath(__file__))
    pf = os.path.join(here, 'runsim_params_dma.json')
    inps, pcs, verbose, move, rule = [64, 128, 256], [(1, 1), (2, 2)], False, 16.0, 'whole'
    while argv and argv[0].startswith('-'):
        o = argv.pop(0)
        if o == '--params':
            pf = argv.pop(0)
        elif o == '--inp':
            inps = [int(v) for v in argv.pop(0).split(',')]
        elif o == '--pc':
            pcs = [tuple(int(v) for v in c.split('x')) for c in argv.pop(0).split(',')]
        elif o == '--move':
            v = argv.pop(0)
            move = 0.0 if v == 'free' else float(v)
        elif o == '--rule':
            rule = argv.pop(0)
        elif o == '-v':
            verbose = True
    P = json.load(open(pf))
    budgets = [('%d KB' % k, k * 1024) for k in inps] + [('all', 1 << 40)]
    print('model             pc   ' + ''.join('%16s' % b for b, _ in budgets) + '     (fused edges or groups / MB per image saved / ms)')
    for d in argv:
        name = os.path.basename(d.rstrip('/'))
        model = R.load_model(d.rstrip('/'), cfgs=sorted(set(pcs)))
        model = ({k: merge_uops(v) for k, v in model[0].items()}, model[1], model[2])
        calls, W, edges = graph(model)
        for pc in pcs:
            base = run(model, P, pc, {})
            cols = []
            for b, by in budgets:
                calls, W, fused = plan(model, by)
                mods = apply(model, calls, W, fused, P, move)
                saved = sum(e[2] + (0 if e[3] else e[1]) for e in fused) / 1e6
                if rule == 'group':
                    calls, W, Rd, rd, grs = groups(model, by)
                    mods, sv = apply_groups(model, calls, W, Rd, rd, grs, P, move)
                    fused, saved = [g for g in grs], sv / 1e6
                cols.append('%2d %4.1f %6.2f' % (len(fused), saved, run(model, P, pc, mods)))
            print('%-17s %dx%d  base %6.2f ' % (name[:17], pc[0], pc[1], base) + ''.join('%16s' % c for c in cols))
        if verbose:
            print('  calls %d, edges %d (P -> P+1: tensor KB, read KB, other readers):' % (len(calls), len(edges)))
            for p, size, ov, later in edges:
                print('    %3d -> %3d  %8.1f %8.1f  %s' % (p, p + 1, size / 1024, ov / 1024, 'yes' if later else ''))


if __name__ == '__main__':
    main()
