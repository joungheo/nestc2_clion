#!/usr/bin/env python3
#### JO added (2026-12-24): per image, where the time of an EVTA_TRACE file (vtalib-zcu102-systolic pynq_driver.cc) goes.
#### usage: trace_gaps.py <trace file> [-v]
####   idle    D -> the next S / C: the EVTA has run its FINISH and has no instruction, it waits for the CPU
####   wait    W -> D: the CPU polls for the done (the EVTA works)
####   fetch   c -> C: the CPU waits until fetch has read the run before
####   other   the rest: the CPU works while the EVTA runs
#### The image period is found from the repeating (kind, instruction count) sequence; medians over the images after the first 3.
import sys, statistics as st
ev = [(l[0], int(l.split()[1]), int(l.split()[2])) for l in open(sys.argv[1]) if l.strip()]
key = [(k, n) for k, _, n in ev]
P = next(p for p in range(20, 2000) if key[-p:] == key[-2 * p:-p] == key[-3 * p:-2 * p])
nimg = len(ev) // P - 3
rows, segs = [], []
for i in range(nimg):
    e = ev[len(ev) - (i + 1) * P - 1:len(ev) - i * P]   # one event before the period: the gap into its first event
    idle = wait = fetch = 0
    seg = []
    for (k0, t0, _), (k1, t1, n1) in zip(e, e[1:]):
        d = t1 - t0
        if k0 == 'D' and k1 in 'ScCF': idle += d; seg.append(d)
        elif k0 == 'W' and k1 == 'D': wait += d
        elif k0 == 'c' and k1 == 'C': fetch += d
    rows.append((e[-1][1] - e[0][1], idle, wait, fetch)); segs.append(seg)
med = [st.median(r[j] for r in rows) / 1e6 for j in range(4)]
print(f"events per image {P}, images {nimg}")
print(f"per image ms: wall {med[0]:.3f}  idle (EVTA waits for the CPU) {med[1]:.3f}  CPU waits for done {med[2]:.3f}  "
      f"CPU waits for fetch {med[3]:.3f}  CPU works while the EVTA runs {med[0] - sum(med[1:]):.3f}")
print(f"EVTA has instructions: {med[0] - med[1]:.3f} ms")
if "-v" in sys.argv:
    n = len(segs[0])
    print("idle pieces (us, median):", [round(st.median(s[j] for s in segs) / 1e3, 1) for j in range(n)])
    e = ev[-P:]
    print("".join(k for k, _, _ in e))
