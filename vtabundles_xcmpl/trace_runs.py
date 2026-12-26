#!/usr/bin/env python3
#### JO added (2026-12-26, docs/savta_performance_analysis.md 6.5): per run of one image, from an EVTA_TRACE file
#### (vtalib-zcu102-systolic pynq_driver.cc): the run's instruction count, the time from its start (S: RunStart, C: handed to
#### fetch in a chain) to the next run's start, and how much of that the CPU waited until fetch had read the run before (c -> C).
#### A chained run of more instructions than the command queues hold (512 each) keeps fetch busy, so the next run starts late.
#### usage: trace_runs.py <trace file>          medians over 9 images
####   board: sudo sh -c "env EVTA_TRACE=/tmp/tr hw/script/run_prof.sh -s _pcsystr -n 25 Resnet50TvTest"
import sys, statistics as st
ev = [(l[0], int(l.split()[1]), int(l.split()[2])) for l in open(sys.argv[1]) if l.strip()]
s = []
tc = 0
for k, t, n in ev:
    if k == 'c': tc = t
    if k == 'C': s.append((k, t, n, t - tc))
    if k == 'S': s.append((k, t, n, 0))
ns = [x[2] for x in s]
P = next(p for p in range(20, 400) if ns[-p:] == ns[-2 * p:-p] == ns[-3 * p:-2 * p])
im = [s[len(s) - (i + 1) * P:len(s) - i * P + 1] for i in range(3, 12)]
print(f"runs per image {P}")
print("run kind  insns  to the next start (us)  of it the CPU waits for fetch (us)")
tot = 0
for j in range(P):
    d = st.median(x[j + 1][1] - x[j][1] for x in im) / 1e3
    w = st.median(x[j + 1][3] for x in im) / 1e3
    tot += d
    print(f"{j:3d} {im[0][j][0]}    {im[0][j][2]:5d}  {d:10.1f}  {w:10.1f}")
print(f"sum {tot / 1e3:.3f} ms")
