#!/usr/bin/env python3
# #### JO added (2026-11-29, MAC scaling study): upper bound of the EVTA time with a GEMM unit that does P pixels x C output
# channel blocks per step (P x C times the MACs of gemm_sa), whatever way it is built (DSP packing, two arrays, ...).
# usage: tests/gemm_scale_est.py <dump dir>...   (<dir> = EVTA_REPLAY_DUMP of one model, <dir>.runs = its EVTA_RUN lines of
#        EVTA_REPLAY_LOG=2; MHZ=400, F=17 (weight fill floor of a run), NINF=4 (inferences in the log: 2 for the stock mains of
#        Resnet18 / 50 / VGG16), CFG="1x1 2x1 ..." (P x C), V=1 prints per record)
# Model (as gemm_pair_est.py): the steps of a GEMM instruction in the HLS order (iter_out a, iter_in b, uop) are cut into weight
# runs as sa_ctrl.v does; a run of M issue slots takes max(M, F) cycles.
#   P pixels: the steps of a run reordered by dst (x innermost) issue P at a time when their dst and src are consecutive
#     (dst+1, src+1; reset steps: dst+1); a run of M steps with g groups takes max(g, F).
#   C channel blocks: iter_out iterations a = cC .. cC+C-1 of one instruction run together (the hardware pairs the filter blocks
#     of an instruction; vtalib puts all of a thread's blocks in one GEMM) when their runs have the same lengths and src order
#     (reset: any src) and dst / wgt at a fixed offset: one run of C x 16 channels (the blocks' weights filled in the same F
#     cycles). Depthwise (src changes with a), unmatched runs and the last odd iterations go alone.
# The saving (cycles / MHZ) is taken off the measured run time: an upper bound (GEMM on the critical path, DMA not exposed).
# Second number: no run below its loads / store at BW (DMA bytes per us, AXI read and write apart), its ALU steps at MHZ
# and its new GEMM cycles (still optimistic: DMA, ALU and GEMM overlap fully).
import sys, os, re, glob, collections, statistics
MHZ = float(os.environ.get("MHZ", "400")); F = float(os.environ.get("F", "17")); NINF = int(os.environ.get("NINF", "4"))
# #### JO added (2026-11-29): FB = the new base clock (MHz: ALU, GEMM issue, control); the run time measured at MHZ minus its
# GEMM part is scaled by MHZ / FB (pessimistic: the DMA part does not slow down with it), the new GEMM cycles are base cycles
# at FB (a double-pumped array is a pixel factor 2 in P: two steps per base cycle, its fill floor F in base cycles, e.g. 8.5).
# CFG entry "0x0": no GEMM time at all (the bound of an infinitely fast GEMM).
FB = float(os.environ.get("FB", str(MHZ)))
RS = int(os.environ.get("RS", "1"))   # 0: the run without its GEMM is not scaled by MHZ / FB (optimistic: only the GEMM clock changes)
V = int(os.environ.get("V", "0"))
BW = float(os.environ.get("BW", "4800"))   # DMA bytes per us (the most a run reached on the board: 4.8 GB/s, Resnet50)
CFG = [tuple(int(v) for v in c.split('x')) for c in os.environ.get(
    "CFG", "1x1 2x1 1x2 4x1 2x2 1x4 8x1 4x2 2x4 1x8").split()]
if (1, 1) not in CFG: CFG.insert(0, (1, 1))   # the measured GEMM part

def runs_of(steps):
    out = []; cur = []; last = None
    for st in steps:                       # st = (wgt, src, dst, reset, iter_out)
        if cur and st[0] != last: out.append(cur); cur = []
        cur.append(st); last = st[0]
    if cur: out.append(cur)
    return out

def groups(run, p):
    if p == 0: return 0
    if p == 1: return len(run)
    r = sorted(run, key=lambda x: x[2]); n = 0; i = 0
    while i < len(r):
        j = i + 1
        while j < len(r) and j - i < p and r[j][2] == r[j-1][2] + 1 and (r[j][3] or r[j][1] == r[j-1][1] + 1): j += 1
        n += 1; i = j
    return n

def same_shape(ra, rb):
    if len(ra) != len(rb): return False
    for x, y in zip(ra, rb):
        if len(x) != len(y): return False
        off = y[0][2] - x[0][2]
        if off == 0: return False
        for s, t in zip(x, y):
            if t[2] - s[2] != off or (not s[3] and t[1] != s[1]): return False
    return True

def insn_cycles(per_a, p, c):
    # per_a: the runs of each iter_out iteration; groups of c consecutive iterations with the same shape run together
    cyc = 0; a = 0
    while a < len(per_a):
        k = 1
        while k < c and a + k < len(per_a) and same_shape(per_a[a], per_a[a + k]): k += 1
        for r in per_a[a]: cyc += max(groups(r, p), F) if p else 0
        a += k
    return cyc

def seg_cycles(lines, sram):
    uops = {}
    for l in lines:
        t = l.split()
        if t and t[0] == 'uop': uops[int(t[1])] = (int(t[2]), int(t[3]), int(t[4]))
    base = None; cyc = collections.Counter(); unm = 0
    for l in lines:
        t = l.split()
        if len(t) < 2 or t[0] == 'uop': continue
        if t[1] == 'LOAD' and t[4] == '0' and int(t[12]) > 0:
            s, dr, x = int(t[6]), int(t[8]), int(t[12])
            if base is None: base = dr
            for k in range(x): sram[s + k] = uops.get(dr - base + k)
        elif t[1] == 'GEMM':
            g = lambda name, j=1: int(t[t.index(name) + j])
            reset = g('reset'); bgn, end = g('uop'), g('uop', 2); io, ii = g('iter'), g('iter', 2)
            dfo, dfi = g('dst'), g('dst', 2); sfo, sfi = g('src'), g('src', 2); wfo, wfi = g('wgt'), g('wgt', 2)
            steps = []
            for a in range(io):
                for b in range(ii):
                    for u in range(bgn, end):
                        e = sram.get(u)
                        if e is None: unm += 1; continue
                        d0, s0, w0 = e
                        steps.append((w0 + a * wfo + b * wfi, s0 + a * sfo + b * sfi, d0 + a * dfo + b * dfi, reset, a))
            # the runs as sa_ctrl.v cuts them over the whole instruction (a run may go on across iter_out with the same wgt:
            # then the instruction is not grouped by channel blocks)
            rl = runs_of(steps)
            per_a = collections.OrderedDict(); span = False
            for r in rl:
                if r[0][4] != r[-1][4]: span = True
                per_a.setdefault(r[0][4], []).append(r)
            per_a = [[r] for r in rl] if span else list(per_a.values())
            for pc in CFG: cyc[pc] += insn_cycles(per_a, *pc) if not span else sum(max(groups(r, pc[0]), F) if pc[0] else 0 for r in rl)
    return cyc, unm

def model(d):
    files = sorted(glob.glob(d + '/rec_*.txt'), key=lambda f: tuple(int(x) for x in re.findall(r'\d+', os.path.basename(f))))
    segs = {}; sram = {}; prev = None; unm = 0
    for f in files:
        rec, seg = [int(x) for x in re.findall(r'\d+', os.path.basename(f))[:2]]
        if rec != prev: sram = {}; prev = rec
        segs[(rec, seg)], u = seg_cycles(open(f).read().split('\n'), sram); unm += u
    times = collections.defaultdict(list); floor = {}
    if os.path.exists(d + '.runs'):
        for l in open(d + '.runs'):
            t = l.split()
            times[(int(t[2]), int(t[3]))].append(float(t[5]))
            # floor of the run: its loads (uop, wgt, inp, acc) and its store at BW each (AXI read / write), its ALU steps
            floor[(int(t[2]), int(t[3]))] = max(sum(int(v) for v in t[8:12]) / BW, int(t[12]) / BW, int(t[7]) / FB)
    us = 0.0; gem = collections.Counter(); est = collections.Counter(); est2 = collections.Counter()
    for key, cyc in segs.items():
        c = len(times.get(key, [])); k = (c + 1) // NINF if c else 1
        tm = statistics.median(times[key]) if c else 0.0
        us += k * tm
        for pc in CFG:
            gem[pc] += k * cyc[pc] / FB
            rest = tm - cyc[(1, 1)] / MHZ                      # the run without its GEMM (negative: GEMM overlapped)
            e = max((rest * (MHZ / FB if RS else 1.0) if rest > 0 else rest) + cyc[pc] / FB, 0.0); est[pc] += k * e
            est2[pc] += k * max(e, floor.get(key, 0.0), cyc[pc] / FB) if c else 0.0
    name = os.path.basename(d.rstrip('/'))
    print('%-18s EVTA runs %.2f ms per inference%s' % (name, us / 1e3, '  unmapped %d' % unm if unm else ''))
    for pc in CFG:
        print('%-18s   P %d x C %d (MAC x%d): GEMM model %6.2f ms, EVTA est. %6.2f ms (-%.2f), with the DMA / ALU floor %6.2f ms (-%.2f)' % (
            '', pc[0], pc[1], pc[0] * pc[1], gem[pc] / 1e3, est[pc] / 1e3, (us - est[pc]) / 1e3, est2[pc] / 1e3, (us - est2[pc]) / 1e3))

if __name__ == '__main__':
    for d in sys.argv[1:]: model(d)
