#!/usr/bin/env python3
# #### JO added (2026-12-06): EVTA time of a 32 x 32 GEMM block (32 input x 32 output channels per step, 1,024 MAC / cycle,
# 512 DSPs with two output channels packed per DSP, sa_pe_pk.v) against the 16 x 16 block of today and the p2c2 unit
# (2 pixels x 2 output blocks, gemm_scale_est.py 2x2), from the EVTA_REPLAY_DUMP of a 16 x 16 run (docs/evta_gemm_2clk.md 10.5).
#
# usage: tests/gemm32_est.py [--vt1 <capture root with vt 1 where a shape has an odd number of 32-channel blocks>] <dump dir> ...
#   (the vt 1 capture of model <dir> is <root>/<basename of dir>)
#   <dir>/rec_<r>_<s>.txt, <dir>.runs (EVTA_RUN lines), <dir>.map (EVTA_SCHED_CALL / EVTA_RUN / replay lines of
#   EVTA_SCHED_LOG=2: which conv shape each record is); env MHZ (GEMM clock of the dump, default 579.41 = B), F (fill floor
#   of a run, 17), F32 (of the 32 x 32 array: 17 = two weight rows a cycle, 33 = one), NINF, BW as gemm_scale_est.py,
#   OTHER (factor on the GEMM cycles of records that are not convs: pools, adds, fc; default 0.5), V=1 per record.
#
# Model (per GEMM instruction of a conv record; nbi / nbo = 16-channel input / output blocks of the shape, vt its threads):
#   K: the input blocks pair up: runs x ceil(nbi / 2) / nbi (a run keeps its length; an odd block is padded to 32)
#   N: the output blocks pair up, nbo32 = ceil(nbo / 2):
#      vt 1, or nbo32 even (the threads split 32-channel blocks):  runs x nbo32 / nbo
#      vt 2 and nbo32 odd:  'A' (buffers as today): one thread (the --vt1 dump of the model gives that run's time;
#                           without it as 'B');  'B' (2 x buffers): two threads over half the pixels each, runs of M / 2
#   depthwise (KN 0): only N (the window unit 32 lanes wide); reset GEMMs: the acc entries of a thread (x nbo32 / nbo).
#   A run's new GEMM time replaces its 16 x 16 GEMM time in the measured run time, never below the run's DMA / ALU floor
#   (gemm_scale_est.py: GEMM fully on the critical path before, fully overlapped after: an optimistic bound).
import sys, os, re, glob, collections, statistics, math
os.environ.setdefault('CFG', '1x1 2x2')
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gemm_scale_est as G  # noqa: E402

MHZ = float(os.environ.get('MHZ', '579.41')); F = float(os.environ.get('F', '17')); F32 = float(os.environ.get('F32', '17'))
ALUMHZ = float(os.environ.get('ALUMHZ', '403.07')); NINF = int(os.environ.get('NINF', '4'))
BW = float(os.environ.get('BW', '4800')); OTHER = float(os.environ.get('OTHER', '0.5')); WP = float(os.environ.get('WP', '2')); V = int(os.environ.get('V', '0'))
G.F = F
#CONFS = ['16x16', 'p2c2', '16x32', '32x32A', '32x32B']
#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.5 step 0): 32x16 = input blocks in pairs only (32 x 16 block, 512 MAC / cycle)
CONFS = ['16x16', 'p2c2', '32x16', '16x32', '32x32A', '32x32B']


def fl(t):
    # the run's floor: reads (uop, wgt, inp, acc bytes; wgt over WP ports, 2 on B), its store, its ALU steps
    u, w, i, a, s = (int(v) for v in t[8:13])
    return max((u + w / WP + i + a) / BW, s / BW, int(t[7]) / ALUMHZ)


def shapes(d):
    """record id -> (H, W, C, KN, KH, stride, vt, th, tw) from <dir>.map: a record is the conv whose EVTA_SCHED_CALL
    came last before the first line naming it (its EVTA_RUN or replay line)."""
    m = {}; last = None
    if not os.path.exists(d + '.map'): return m
    for l in open(d + '.map'):
        t = l.split()
        if not t: continue
        if t[0] == 'EVTA_SCHED_CALL':
            a, b = t[1].split(':'); last = tuple(int(v) for v in a.split(',')) + tuple(int(v) for v in b.split(','))
            continue
        if t[0] == 'EVTA_RUN': rec = int(t[2])
        elif len(t) > 3 and t[2] == 'replay': rec = int(t[3].rstrip(':'))
        else: continue
        if last is not None and rec not in m: m[rec] = last
        last = None
    return m


def insn_steps(t, sram):
    g = lambda name, j=1: int(t[t.index(name) + j])
    reset = g('reset'); bgn, end = g('uop'), g('uop', 2); io, ii = g('iter'), g('iter', 2)
    dfo, dfi = g('dst'), g('dst', 2); sfo, sfi = g('src'), g('src', 2); wfo, wfi = g('wgt'), g('wgt', 2)
    steps = []
    for a in range(io):
        for b in range(ii):
            for u in range(bgn, end):
                e = sram.get(u)
                if e is None: continue
                d0, s0, w0 = e
                steps.append((w0 + a * wfo + b * wfi, s0 + a * sfo + b * sfi, d0 + a * dfo + b * dfi, reset, a))
    return reset, steps


def seg_cycles(lines, sram, shp, mode_a_vt1):
    """GEMM cycles of one recorded run per configuration"""
    uops = {}
    for l in lines:
        t = l.split()
        if t and t[0] == 'uop': uops[int(t[1])] = (int(t[2]), int(t[3]), int(t[4]))
    base = None; cyc = collections.Counter()
    if shp:
        H, W, C, KN, KH, st, vt, th, tw = shp
        nbi = max(1, math.ceil(C / 16)); nbo = math.ceil(KN / 16) if KN else nbi
        rk = 1.0 if KN == 0 else math.ceil(nbi / 2) / nbi
        nbo32 = math.ceil(nbo / 2)
        if vt == 1 or nbo32 % 2 == 0: qa = qb = (nbo32 / nbo, 1.0)
        else:
            qb = (nbo32 / (nbo / 2), 0.5)
            qa = qb if not mode_a_vt1 else (nbo32 / nbo, 1.0)
    for l in lines:
        t = l.split()
        if len(t) < 2 or t[0] == 'uop': continue
        if t[1] == 'LOAD' and t[4] == '0' and int(t[12]) > 0:
            s, dr, x = int(t[6]), int(t[8]), int(t[12])
            if base is None: base = dr
            for k in range(x): sram[s + k] = uops.get(dr - base + k)
        elif t[1] == 'GEMM':
            reset, steps = insn_steps(t, sram)
            rl = G.runs_of(steps)
            c16 = sum(max(len(r), F) for r in rl)
            cyc['16x16'] += c16
            per_a = collections.OrderedDict(); span = False
            for r in rl:
                if r[0][4] != r[-1][4]: span = True
                per_a.setdefault(r[0][4], []).append(r)
            per_a = [[r] for r in rl] if span else list(per_a.values())
            cyc['p2c2'] += G.insn_cycles(per_a, 2, 2) if not span else sum(max(G.groups(r, 2), F) for r in rl)
            if not shp:
                for c in ('32x16', '16x32', '32x32A', '32x32B'): cyc[c] += c16 * OTHER
                continue
            for c, (q, s), kk in (('32x16', (1.0, 1.0), rk), ('16x32', qb, 1.0), ('32x32A', qa, rk), ('32x32B', qb, rk)):
                if reset: cyc[c] += c16 * q * s
                else: cyc[c] += sum(max(len(r) * s, F32) for r in rl) * q * kk
    return cyc


def model(d, vt1=None):
    sh = shapes(d)
    files = sorted(glob.glob(d + '/rec_*.txt'), key=lambda f: tuple(int(x) for x in re.findall(r'\d+', os.path.basename(f))))
    segs = {}; sram = {}; prev = None
    for f in files:
        rec, seg = [int(x) for x in re.findall(r'\d+', os.path.basename(f))[:2]]
        if rec != prev: sram = {}; prev = rec
        segs[(rec, seg)] = seg_cycles(open(f).read().split('\n'), sram, sh.get(rec), vt1 is not None)
    times = collections.defaultdict(list); floor = {}
    for l in open(d + '.runs'):
        t = l.split(); key = (int(t[2]), int(t[3]))
        times[key].append(float(t[5]))
        floor[key] = fl(t)
    # variant A: the runs of records whose shape goes to one thread are timed from the vt 1 capture
    alt = {}
    if vt1:
        sh1 = shapes(vt1); segs1 = {}; sram = {}; prev = None
        files1 = sorted(glob.glob(vt1 + '/rec_*.txt'), key=lambda f: tuple(int(x) for x in re.findall(r'\d+', os.path.basename(f))))
        for f in files1:
            rec, seg = [int(x) for x in re.findall(r'\d+', os.path.basename(f))[:2]]
            if rec != prev: sram = {}; prev = rec
            segs1[(rec, seg)] = seg_cycles(open(f).read().split('\n'), sram, sh1.get(rec), True)
        times1 = collections.defaultdict(list); floor1 = {}
        for l in open(vt1 + '.runs'):
            t = l.split(); key = (int(t[2]), int(t[3]))
            times1[key].append(float(t[5]))
            floor1[key] = fl(t)
        alt = dict(segs=segs1, times=times1, floor=floor1, sh=sh1)
    us = 0.0; est = collections.Counter(); gem = collections.Counter(); unmapped = set()

    def add(cyc, tl, fl, confs, k):
        tm = statistics.median(tl)
        for c in confs:
            rest = tm - cyc['16x16'] / MHZ
            e = max(rest + cyc[c] / MHZ, 0.0)
            est[c] += k * max(e, min(fl, tm), cyc[c] / MHZ); gem[c] += k * cyc[c] / MHZ   # a floor above the measured time is the floor's error

    for key, cyc in segs.items():
        tl = times.get(key, [])
        if not tl: continue
        k = (len(tl) + 1) // NINF or 1
        us += k * statistics.median(tl)
        if key[0] not in sh: unmapped.add(key[0])
        shp = sh.get(key[0])
        one = shp and shp[6] == 2 and shp[3] and math.ceil(math.ceil(shp[3] / 16) / 2) % 2 == 1
        confs = [c for c in CONFS if not (alt and one and c == '32x32A')]
        add(cyc, tl, floor.get(key, 0.0), confs, k)
    if alt:   # the one-thread records of variant A from the vt 1 capture (record ids may differ: match by shape)
        byshape = collections.defaultdict(list)
        for key in alt['segs']:
            s1 = alt['sh'].get(key[0])
            if s1: byshape[s1[:6]].append(key)
        done = set()
        for key in segs:
            shp = sh.get(key[0])
            if not shp or not times.get(key): continue
            one = shp[6] == 2 and shp[3] and math.ceil(math.ceil(shp[3] / 16) / 2) % 2 == 1
            if not one or shp[:6] in done: continue
            done.add(shp[:6])
            # all records of this shape in the main capture are replaced by all of that shape in the vt 1 capture
            for k1 in byshape.get(shp[:6], []):
                tl = alt['times'].get(k1, [])
                if tl: add(alt['segs'][k1], tl, alt['floor'].get(k1, 0.0), ['32x32A'], (len(tl) + 1) // NINF or 1)
    name = os.path.basename(d.rstrip('/'))
    print('%-18s EVTA runs %.2f ms per inference (records without a conv shape: %d)' % (name, us / 1e3, len(unmapped)))
    for c in CONFS:
        print('%-18s   %-7s GEMM model %6.2f ms  EVTA est. %6.2f ms (-%.2f)' % ('', c, gem[c] / 1e3, est[c] / 1e3, (us - est[c]) / 1e3))
    return us, est


if __name__ == '__main__':
    a = sys.argv[1:]; vt1 = None
    if a and a[0] == '--vt1': vt1 = a[1]; a = a[2:]
    for d in a:
        v = os.path.join(vt1, os.path.basename(d.rstrip('/'))) if vt1 else None
        model(d, v if v and os.path.exists(v + '.runs') else None)   # no vt 1 capture of a model: A as B
