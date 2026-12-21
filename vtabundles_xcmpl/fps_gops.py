#!/usr/bin/env python3
"""GOPS of a run without timing code (_sys / _pcsys* executables), printed by hw*/script/run_prof.sh.

The multi main prints "THROUGHPUT <k> copies ...: <n> images in <ms> ms = <fps> images/s (<ms> ms per image per copy)".
GOPS = fps x the ops of one inference (GOP); the ops come from the bundle .cpp's conv / fc calls as in the _timed
tables (timed_bundle.call_ops, 2 per MAC, the first conv with the model's shape). No rebuild needed: only the log
and the .cpp beside the executable are read.

usage: fps_gops.py <Dir> <log>        prints "SUM: ..." for the last THROUGHPUT line, nothing if there is none
"""
#### JO added (2026-12-22)
import glob, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from timed_bundle import RUN, call_name, call_ops, note_first_conv_input


def bundle_ops(cpp):
    """Ops of one inference: every statement of the bundle entry with literal conv / fc shapes."""
    ops, skip = 0.0, False
    for l in open(cpp):
        if re.match(r'^(extern "C" )?\w[\w\s\*]*_convonly\(', l):
            skip = True
        if skip:
            skip = l.rstrip() != '}'
            continue
        s = l.strip()
        if not s or s.startswith('//'):
            continue
        note_first_conv_input(s)         # also on lines that are not statements (prof_summary.py does the same)
        if not s.endswith(';'):
            continue
        ops += call_ops(s, call_name(s))
    return ops


def main():
    d, log = sys.argv[1], sys.argv[2]
    th = [l for l in open(log, errors='replace') if l.startswith('THROUGHPUT ')]
    if not th:
        return
    m = re.search(r'THROUGHPUT (\d+) copies.*= ([\d.]+) images/s \(([\d.]+) ms per image per copy\)', th[-1])
    cpps = [f for f in sorted(glob.glob(f'{d}/*.cpp'))
            if not os.path.basename(f).startswith('dump_') and any(RUN.match(l) for l in open(f))]
    if not m or not cpps:
        return
    k, fps, ms = int(m.group(1)), float(m.group(2)), float(m.group(3))
    ops = bundle_ops(cpps[0])            # the copies of a multi-EVTA Dir are the same model
    if ops <= 0:
        return
    print(f'SUM: {k} cop{"y" if k == 1 else "ies"}: {ms:.3f} ms per image, {fps:.1f} fps, '
          f'{fps * ops / 1e9:.1f} GOPS ({ops / 1e9:.3f} GOP)')


if __name__ == '__main__':
    main()
