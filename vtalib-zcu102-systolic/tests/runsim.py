#!/usr/bin/env python3
"""EVTA run cost model (docs/evta_runsim.md).

Replays the instructions of every EVTA run of a model (EVTA_REPLAY_DUMP) through a timeline model of the hardware:
the load, compute and store modules each run their instructions in order and wait for the dependency tokens
(l2g, g2l, g2s, s2g) like the real queues; the load module and the store module share one AXI read and one write
channel. A GEMM costs the cycles of gemm_scale_est.py (weight runs of the systolic array, max(M, F) per run), an
ALU instruction 1 (immediate) or alu_ii (vector) cycles per step, a DMA row max(bytes / bw + rlat, rmin) + row cycles.
The run times measured on the board (EVTA_REPLAY_LOG=2, "EVTA_RUN" lines) calibrate the parameters (fit).

Inputs per model, made on the board by runsim_capture.sh:  <dir>/<Model>/rec_<r>_<s>.txt  and  <dir>/<Model>.runs

  runsim.py report <model dir> ...          measured vs simulated per model, the compute module's time split
  runsim.py runs <model dir>                the same per EVTA run
  runsim.py fit <model dir> ...             grid search of the parameters over all models -> runsim_params.json
  options: --params <json> (default: runsim_params.json next to this file), --pc PxC (GEMM P pixels x C channels
           per step, gemm_scale_est.py; default 1x1)

As a library: load_model(), simulate(), run_model() for what-if studies (change instructions or parameters).
Runs of record 0 are the first conv; with the input stream (EVTA_INPUT_STREAM) their time includes the CPU packing
of the next row, which the model does not see, so the fit leaves them out and the totals take max(sim, measured).
"""
import collections, glob, itertools, json, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
os.environ.setdefault('CFG', '1x1')
import gemm_scale_est as G  # noqa: E402

EB = {0: 4, 1: 256, 2: 16, 3: 64}   # entry bytes of uop, wgt, inp, acc (out: 16)
CLK = 400.0                          # MHz of the cycles below
CATS = ['gemm', 'alu', 'uop_load', 'acc_load', 'head_load', 'wait_load', 'wait_store', 'tail', 'finish', 'gap']
DEFAULT = dict(bw=5100, lat_rd=120, lat_wr=60, row=4, rmin=120, rlat=0, gemm_ov=20, alu_ov=40, alu_ii=2)


# ---------------------------------------------------------------------------------------------- dump parsing
def parse(lines, sram, cfgs):
    uops = {}
    for l in lines:
        t = l.split()
        if t and t[0] == 'uop':
            uops[int(t[1])] = (int(t[2]), int(t[3]), int(t[4]))
    base = None
    ins = []
    for l in lines:
        t = l.split()
        if len(t) < 2 or t[0] == 'uop':
            continue
        op = t[1]
        f = t[2]
        d = dict(op=op, pp=f[0] == '1', pn=f[1] == '1', sp=f[2] == '1', sn=f[3] == '1')
        if op in ('LOAD', 'STORE'):
            m, s, dr, y, x, st = (int(t[i]) for i in (4, 6, 8, 10, 12, 14))
            pads = [int(v) for v in t[16:20]]
            d.update(mem=m, sram=s, y=y, x=x, dram=dr, stride=st, n=y * x,
                     ent=(y + pads[0] + pads[1]) * (x + pads[2] + pads[3]))
            if op == 'LOAD' and m == 0 and x > 0:      # uop LOAD: remember which uops sit where
                if base is None:
                    base = dr
                for k in range(x):
                    sram[s + k] = uops.get(dr - base + k)
        elif op == 'GEMM':
            g = lambda name, j=1: int(t[t.index(name) + j])
            reset = g('reset')
            bgn, end = g('uop'), g('uop', 2)
            io, ii = g('iter'), g('iter', 2)
            dfo, dfi = g('dst'), g('dst', 2)
            sfo, sfi = g('src'), g('src', 2)
            wfo, wfi = g('wgt'), g('wgt', 2)
            steps = []
            for a in range(io):
                for b in range(ii):
                    for u in range(bgn, end):
                        e = sram.get(u)
                        if e is None:
                            continue
                        d0, s0, w0 = e
                        steps.append((w0 + a * wfo + b * wfi, s0 + a * sfo + b * sfi, d0 + a * dfo + b * dfi, reset, a))
            rl = G.runs_of(steps)
            per_a = collections.OrderedDict()
            span = False
            for r in rl:
                if r[0][4] != r[-1][4]:
                    span = True
                per_a.setdefault(r[0][4], []).append(r)
            per_a = [[r] for r in rl] if span else list(per_a.values())
            d['cyc'] = {pc: (G.insn_cycles(per_a, *pc) if not span else
                             sum(max(G.groups(r, pc[0]), G.F) if pc[0] else 0 for r in rl)) for pc in cfgs}
            d['steps'] = len(steps)
        elif op == 'ALU':
            g = lambda name, j=1: int(t[t.index(name) + j])
            d['steps'] = g('iter') * g('iter', 2) * (g('uop', 2) - g('uop'))
            d['imm'] = int(t[t.index('imm') + 1])
        ins.append(d)
    return ins


def load_model(d, cfgs=((1, 1),)):
    """d: dump dir of one model (rec_<r>_<s>.txt) with d + '.runs' next to it.
    Returns (segs {(rec, seg): instructions}, seq [(rec, seg)] of the last inference, meas {(rec, seg): median us})."""
    files = sorted(glob.glob(d + '/rec_*.txt'),
                   key=lambda f: tuple(int(x) for x in re.findall(r'\d+', os.path.basename(f))))
    segs = {}
    sram = {}
    prev = None
    for f in files:
        rec, seg = [int(x) for x in re.findall(r'\d+', os.path.basename(f))[:2]]
        if rec != prev:
            sram = {}
            prev = rec
        segs[(rec, seg)] = parse(open(f).read().split('\n'), sram, cfgs)
    times = collections.defaultdict(list)
    order = []
    for l in open(d + '.runs'):
        t = l.split()
        if len(t) < 6 or t[0] != 'EVTA_RUN':
            continue
        k = (int(t[2]), int(t[3]))
        times[k].append(float(t[5]))
        order.append(k)
    st = max(i for i, k in enumerate(order) if k == (0, 0))      # the last inference starts at run (0, 0)
    seq = [k for k in order[st:] if k in segs]
    meas = {k: statistics.median(v) for k, v in times.items()}
    return segs, seq, meas


# ---------------------------------------------------------------------------------------------- timeline
def module(d):
    if d['op'] == 'LOAD':
        return 'L' if d['mem'] in (1, 2) else 'C'
    if d['op'] == 'STORE':
        return 'S'
    return 'C'


def simulate(ins, P, pc=(1, 1), ev=None):
    """One EVTA run. P: bw (B/us), lat_rd / lat_wr (cycles), row (cycles per DMA row), rmin (cycles, floor of a row), rlat (cycles added to every row),
    gemm_ov / alu_ov (cycles per instruction), alu_ii (cycles per vector ALU step). Returns (cycles, attribution of
    the compute module's time in cycles). ev: list to append (module, op, start, end, token waited for)."""
    bpc = P['bw'] / CLK
    q = {'L': [], 'C': [], 'S': []}
    for i, d in enumerate(ins):
        q[module(d)].append(i)
    ptr = {'L': 0, 'C': 0, 'S': 0}
    free = {'L': 0.0, 'C': 0.0, 'S': 0.0}
    tok = {'l2g': collections.deque(), 'g2l': collections.deque(), 'g2s': collections.deque(), 's2g': collections.deque()}
    pops = {'L': (None, 'g2l'), 'C': ('l2g', 's2g'), 'S': ('g2s', None)}
    pushes = {'L': (None, 'l2g'), 'C': ('g2l', 'g2s'), 'S': ('s2g', None)}
    rd_free = 0.0
    wr_free = 0.0
    att = collections.Counter()
    cend = 0.0
    first_gemm = None
    while any(ptr[m] < len(q[m]) for m in q):
        best = None
        for m in q:
            if ptr[m] >= len(q[m]):
                continue
            d = ins[q[m][ptr[m]]]
            need = []
            if d['pp']:
                need.append(pops[m][0])
            if d['pn']:
                need.append(pops[m][1])
            if any(n is None or not tok[n] for n in need):
                continue
            st = max([free[m]] + [tok[n][0] for n in need])
            if best is None or st < best[0]:
                best = (st, m, need)
        if best is None:
            raise RuntimeError('deadlock')
        st, m, need = best
        d = ins[q[m][ptr[m]]]
        why = None
        if need:
            last = max(need, key=lambda n: tok[n][0])
            if tok[last][0] > free[m]:
                why = last
        for n in need:
            tok[n].popleft()
        op = d['op']
        if op in ('LOAD', 'STORE'):
            eb = 16 if op == 'STORE' else EB[d['mem']]
            if m != 'C' and 'dma_row' in P:                # RTL load / store (rtl/load_dma.v, store_dma.v; docs/evta_dma.md):
                xfer = d['y'] * (d['x'] * eb / (P.get('bw_dma', P['bw']) / CLK) + P['dma_row']) if d['n'] else 0.0   # rows back to back
            else:
                xfer = d['y'] * (max(d['x'] * eb / bpc + P['rlat'], P['rmin']) + P['row']) if d['n'] else 0.0
            if op == 'LOAD' and m == 'C':                 # uop / acc LOAD of the compute module
                s0 = st + P['lat_rd']
                fin = max(s0 + xfer, st + d['ent'])
            elif op == 'LOAD':
                s0 = max(st + P['lat_rd'], rd_free)
                rd_free = s0 + xfer
                fin = max(s0 + xfer, st + d['ent'])      # SRAM write of the padded entries, one per cycle
            else:
                s0 = max(st + P['lat_wr'], wr_free)
                wr_free = s0 + xfer
                fin = s0 + xfer
        elif op == 'GEMM':
            fin = st + d['cyc'][pc] + P['gemm_ov']
        elif op == 'ALU':
            fin = st + d['steps'] * (1 if d['imm'] else P['alu_ii']) + P['alu_ov']
        else:
            fin = st + 1
        if m == 'C':
            gap = st - free['C']
            if gap > 0:
                k = 'wait_load' if why == 'l2g' else 'wait_store' if why == 's2g' else 'gap'
                if first_gemm is None and k == 'wait_load':
                    k = 'head_load'
                att[k] += gap
            busy = fin - st
            if op == 'GEMM':
                att['gemm'] += busy
                first_gemm = first_gemm or st
            elif op == 'ALU':
                att['alu'] += busy
            elif op == 'LOAD':
                att['uop_load' if d['mem'] == 0 else 'acc_load'] += busy
            else:
                att['finish'] += busy
            cend = fin
        if ev is not None:
            ev.append((m, op if op not in ('LOAD', 'STORE') else op + str(d['mem']), st, fin, why))
        free[m] = fin
        ptr[m] += 1
        if d['sp'] and pushes[m][0]:
            tok[pushes[m][0]].append(fin)
        if d['sn'] and pushes[m][1]:
            tok[pushes[m][1]].append(fin)
    end = max(free.values())
    att['tail'] += end - cend
    return end, att


def run_model(model, P, pc=(1, 1), mod=None):
    """model = load_model(...). mod(key, instructions) -> instructions for what-if studies.
    Returns {(rec, seg): (sim us, {category: us})}."""
    segs, seq, meas = model
    res = {}
    for k in set(seq):
        ins = segs[k] if mod is None else mod(k, segs[k])
        e, a = simulate(ins, P, pc=pc)
        res[k] = (e / CLK, {c: a[c] / CLK for c in CATS})
    return res


def totals(model, res):
    """Per inference, in ms: measured, simulated (record 0 runs: max(sim, measured)), abs error of the other runs."""
    segs, seq, meas = model
    m = sum(meas[k] for k in seq) / 1e3
    s = sum(max(res[k][0], meas[k]) if k[0] == 0 else res[k][0] for k in seq) / 1e3
    e = sum(abs(res[k][0] - meas[k]) for k in seq if k[0] != 0) / 1e3
    m1 = sum(meas[k] for k in seq if k[0] != 0) / 1e3
    att = collections.Counter()
    for k in seq:
        for c, v in res[k][1].items():
            att[c] += v / 1e3
    return dict(meas=m, sim=s, err=e, meas_no0=m1, att=att, runs=len(seq))



# ---------------------------------------------------------------------------------------------- fit
GRID = dict(rlat=[0, 40, 80, 120, 160], rmin=[0, 40, 80, 100, 120, 140, 160, 200], row=[0, 2, 4, 8, 12, 20], lat_rd=[60, 120, 180, 250],
            lat_wr=[30, 60, 120], bw=[4400, 4800, 5100, 5600], gemm_ov=[0, 10, 20, 30, 40],
            alu_ov=[10, 20, 30, 40, 60], alu_ii=[1, 1.5, 2])
_MODELS = {}


def _err_one(args):
    nm, Q = args
    t = totals(_MODELS[nm], run_model(_MODELS[nm], Q))
    return t['err'] / t['meas_no0']


def fit(models, P, rounds=3):
    """Coordinate descent over GRID: each parameter in turn takes the value with the lowest mean relative abs error
    per run over the models (every model counts the same), until nothing changes."""
    import multiprocessing as mp
    _MODELS.update(models)
    names = list(models)
    with mp.Pool(min(len(names), os.cpu_count() or 1)) as pool:
        def cost(Q):
            return sum(pool.map(_err_one, [(nm, Q) for nm in names])) / len(names)
        best = cost(P)
        print('start: mean relative abs error %.2f %%' % (100 * best))
        for r in range(rounds):
            changed = False
            for k, vals in GRID.items():
                for v in vals:
                    if v == P.get(k):
                        continue
                    Q = dict(P, **{k: v})
                    e = cost(Q)
                    if e < best - 1e-6:
                        best, P, changed = e, Q, True
                print('round %d %-8s = %-6s  error %.2f %%' % (r, k, P[k], 100 * best))
            if not changed:
                break
    return P

# ---------------------------------------------------------------------------------------------- command line
def params_file(argv):
    if '--params' in argv:
        i = argv.index('--params')
        p = argv[i + 1]
        del argv[i:i + 2]
        return p
    return os.path.join(HERE, 'runsim_params.json')


def pc_arg(argv):
    if '--pc' in argv:
        i = argv.index('--pc')
        p, c = (int(v) for v in argv[i + 1].split('x'))
        del argv[i:i + 2]
        return (p, c)
    return (1, 1)


def main():
    argv = sys.argv[1:]
    if not argv or argv[0] not in ('report', 'runs', 'fit'):
        sys.exit(__doc__)
    cmd = argv.pop(0)
    pf = params_file(argv)
    pc = pc_arg(argv)
    P = dict(DEFAULT)
    if os.path.exists(pf):
        P.update(json.load(open(pf)))
    models = {os.path.basename(d.rstrip('/')): load_model(d.rstrip('/'), cfgs=sorted({(1, 1), pc})) for d in argv}
    if cmd == 'fit':
        P = fit(models, P)
        json.dump(P, open(pf, 'w'), indent=1, sort_keys=True)
        print('params', json.dumps(P, sort_keys=True), '->', pf)
    print('%-20s %5s %9s %9s %7s  ' % ('model', 'runs', 'meas ms', 'sim ms', 'err %') +
          ' '.join('%9s' % c for c in CATS))
    for nm, model in models.items():
        res = run_model(model, P, pc=pc)
        t = totals(model, res)
        print('%-20s %5d %9.2f %9.2f %7.1f  ' % (nm, t['runs'], t['meas'], t['sim'], 100 * t['err'] / t['meas_no0']) +
              ' '.join('%9.2f' % t['att'][c] for c in CATS))
        if cmd == 'runs':
            segs, seq, meas = model
            print('  %3s %8s %9s %9s  ' % ('i', 'rec.seg', 'meas us', 'sim us') + ' '.join('%9s' % c for c in CATS))
            for i, k in enumerate(seq):
                print('  %3d %8s %9.1f %9.1f  ' % (i, '%d.%d' % k, meas[k], res[k][0]) +
                      ' '.join('%9.1f' % res[k][1][c] for c in CATS))
    print('err %: sum over runs of |sim - measured| / measured, record 0 (first conv) left out. Categories: the compute '
          'module\'s time per inference in ms (wait_load / wait_store: waiting for a token of the load / store module)')


if __name__ == '__main__':
    main()
