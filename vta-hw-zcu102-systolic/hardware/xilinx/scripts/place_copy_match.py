#!/usr/bin/env python3
#### JO added (2026-12-10): the matching step of place_copy.tcl (a Tcl foreach over 200k cells in Vivado took hours): cells of the new
#### netlist with the same name and REF_NAME as a placed cell of the reference -> place_cell batches (<out>.tcl).
#### usage: place_copy_match.py <ref prefix> <new prefix> <out.tcl>   (<prefix>.name / .ref [/ .loc / .bel]: one value per line)
import sys
rp, np_, out = sys.argv[1:4]
rd = lambda p, k: open(f'{p}.{k}').read().split('\n')
rn, rr, rl, rb = rd(rp, 'name'), rd(rp, 'ref'), rd(rp, 'loc'), rd(rp, 'bel')
ref = {n: (r, l, b) for n, r, l, b in zip(rn, rr, rl, rb) if n and l and b}
nn, nr = rd(np_, 'name'), rd(np_, 'ref')
pairs = []
for n, r in zip(nn, nr):
    x = ref.get(n)
    if n and x and x[0] == r:
        pairs.append((n, f'{x[1]}/{x[2].split(".")[-1]}'))
cells = sum(1 for n in nn if n)
with open(out, 'w') as f:
    f.write(f'set copy_total {cells}\nset copy_match {len(pairs)}\nset copy_batches {{}}\n')
    for i in range(0, len(pairs), 2000):
        f.write('lappend copy_batches {' + ' '.join('{%s} {%s}' % p for p in pairs[i:i + 2000]) + '}\n')
print(f'reference placed {len(ref)}, new cells {cells}, matched {len(pairs)} ({100.0 * len(pairs) / max(cells, 1):.2f} %)')
