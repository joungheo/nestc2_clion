#!/usr/bin/env python3
#### JO added (2026-12-24, docs/savta_performance_analysis.md 2): per image and per group of runs, the run time now and the time
#### of the load-only / store-only / compute-only runs measured by overlap_measure.sh, and how much of them overlaps.
#### usage: overlap_summary.py <log dir> [-g name:runs,name:runs,...] [-f <us per run taken off, 7.5>] [-m <GEMM MHz, 579.41>]
####                           [-v (a line per run)] [-l (the per-run list for docs/figs/src/make_evta_runtime_figs.py)]
#### EVTA_RUN line: evta, replay id, segment, instructions, us, GEMM steps, ALU steps, bytes uop / wgt / inp / acc / out.
#### -l: per run (now with the fixed part, load, compute, store, load + store together), us.
#### The image period is found from the repeating (id, segment, instructions) sequence; medians over the images after the first.
import sys, statistics as st
a = sys.argv[1:]
def opt(k, d):
    return a[a.index(k) + 1] if k in a else d
D, F, MHZ = a[0], float(opt("-f", 7.5)), float(opt("-m", 579.41))
def rows(n):
    try:
        return [l.split() for l in open(f"{D}/{n}.log", errors="replace") if l.startswith("EVTA_RUN")]
    except IOError:
        return None
R0 = rows("norm")
key = [(r[2], r[3], r[4]) for r in R0]
P = next(p for p in range(2, 4000) if key[-p:] == key[-2 * p:-p] == key[-3 * p:-2 * p])
def med(n):
    R = rows(n)
    if R is None:
        return None
    k = len(R) // P - 1
    t = R[-k * P:]
    return [st.median(float(t[i * P + j][5]) for i in range(k)) for j in range(P)]
V = {n: med(n) for n in ("norm", "norm2", "LS", "C", "S", "L", "Li", "Lw")}
cnt = [[int(x) for x in r[6:]] for r in R0[-P:]]
G = [(g.split(":")[0], int(g.split(":")[1])) for g in opt("-g", f"all:{P}").split(",")]
assert sum(n for _, n in G) == P, f"groups hold {sum(n for _, n in G)} runs, the image has {P}"
print(f"runs per image {P}; run sum ms: " + "  ".join(f"{n} {sum(v) / 1e3:.3f}" for n, v in V.items() if v))
print(f"per run {F} us taken off; GEMM = steps / {MHZ} MHz; overlap = load + store + compute - now; hidden % = overlap / (load + store)")
print("| group | runs | now | load | store | compute | sum | overlap | hidden % | load+store | GEMM | ALU steps | input | weight |")
print("|---|---|---|---|---|---|---|---|---|---|---|---|---|---|")
def line(name, idx):
    n = len(idx)
    s = lambda k: (sum(V[k][j] for j in idx) - n * F) / 1e3 if V[k] else float("nan")
    T, L, S, C = s("norm"), s("L"), s("S"), s("C")
    g = sum(cnt[j][0] for j in idx) / MHZ / 1e3
    print(f"| {name} | {n} | {T:.2f} | {L:.2f} | {S:.2f} | {C:.2f} | {L + S + C:.2f} | {L + S + C - T:.2f} | "
          f"{100 * (L + S + C - T) / (L + S):.0f} | {s('LS'):.2f} | {g:.2f} | {sum(cnt[j][1] for j in idx)} | {s('Li'):.2f} | {s('Lw'):.2f} |")
i = 0
for name, n in G:
    line(name, range(i, i + n)); i += n
if len(G) > 1:
    line("all", range(P))
if "-v" in a:
    for j in range(P):
        print(j, R0[-P + j][2], R0[-P + j][4], " ".join(f"{k} {V[k][j]:.0f}" for k in V if V[k]), "gemm", cnt[j][0], "alu", cnt[j][1],
              "bytes", cnt[j][2:])
if "-l" in a:
    print([(round(V["norm"][j]), max(0, round(V["L"][j] - F)), max(0, round(V["C"][j] - F)), max(0, round(V["S"][j] - F)),
            max(0, round(V["LS"][j] - F))) for j in range(P)])   #### JO changed (2026-12-24): + load and store together
