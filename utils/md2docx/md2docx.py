#!/usr/bin/env python3
"""docs/*.md -> .docx for reports (docs/doc_writing_rules.md 1.2).

Tables fit the page text width: pandoc gives a pipe table the full text width when a source line is longer
than --columns, with column widths in the ratio of the dashes in the separator row. This script rewrites
each separator row so the dashes follow the widest line of each column (Hangul counts 2, markup 0,
lines split at <br>), then runs pandoc with br.lua (<br> -> line break) and reference.docx (A4, 2 cm
margins, cell borders, Malgun Gothic for Hangul).

usage: utils/md2docx/md2docx.py docs/x.md [out.docx]   (default: docs/docx/x.docx)
       -pdf: also write a PDF with LibreOffice (to look at the result)
"""
import os, re, subprocess, sys, tempfile, unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
MIN_W, MAX_W = 3, 30   # per-column content width limits (display columns), so one long cell does not take all
WORD_CAP = 8            # a non-number word longer than this may break inside
NUMERIC = re.compile(r'^[(]?[−+\-~]?[\d.,–→%]+[)]?$')
PAD = 2                # cell margins, in display columns
BUDGET = 95            # display columns of 9 pt text across the A4 text width (17 cm)


def dw(text):
    t = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', text).replace('**', '').replace('`', '')
    return sum(2 if unicodedata.east_asian_width(c) in 'WF' else 1 for c in t)


def split_cells(row):
    cells, cur, code = [], '', False
    body = row.strip()[1:]
    if body.endswith('|'):
        body = body[:-1]
    for ch in body:
        if ch == '`':
            code = not code
        if ch == '|' and not code:
            cells.append(cur.strip()); cur = ''
        else:
            cur += ch
    cells.append(cur.strip())
    return cells


def fix_tables(md):
    lines = md.split('\n'); out = []; i = 0
    while i < len(lines):
        if lines[i].startswith('|') and i + 1 < len(lines) and re.match(r'^\|[-:| ]+\|$', lines[i + 1]):
            j = i
            while j < len(lines) and lines[j].startswith('|'):
                j += 1
            rows = [split_cells(l) for l in lines[i:j] if not re.match(r'^\|[-:| ]+\|$', l)]
            n = len(rows[0])
            w = []
            need, want = [], []
            for k in range(n):
                cells = [r[k] for r in rows if k < len(r) and r[k]]
                full = max([dw(x) for c in cells for x in c.split('<br>')] or [0])
                # numbers must not break; long words / code names may (Word breaks them), so they count at most WORD_CAP
                word = max([dw(t) if NUMERIC.match(t.replace('*', '')) else min(WORD_CAP, dw(t))
                            for c in cells for x in c.split('<br>') for t in x.split()] or [0])
                need.append(max(MIN_W, word) + PAD)
                want.append(max(MIN_W, word, min(MAX_W, full)) + PAD)
            # every column gets its longest word (numbers never break); what is left of the text width goes
            # to the columns that can wrap, in proportion to how much more they want
            if sum(want) <= BUDGET:
                w = want
            else:
                spare = max(0, BUDGET - sum(need)); more = sum(b - a for a, b in zip(need, want)) or 1
                w = [a + round(spare * (b - a) / more) for a, b in zip(need, want)]
            seps = split_cells(lines[i + 1])
            new = []
            for k in range(n):
                s = seps[k] if k < len(seps) else '---'
                left, right = s.startswith(':'), s.endswith(':')
                new.append((':' if left else '') + '-' * w[k] + (':' if right else ''))
            out.append(lines[i]); out.append('|' + '|'.join(new) + '|')
            out += lines[i + 2:j]
            i = j
        else:
            out.append(lines[i]); i += 1
    return '\n'.join(out)


def main():
    args = [a for a in sys.argv[1:] if a != '-pdf']
    if not args:
        sys.exit(__doc__)
    src = args[0]
    out_dir = os.path.normpath(os.path.join(HERE, '..', '..', 'docs', 'docx'))
    dst = args[1] if len(args) > 1 else os.path.join(out_dir, os.path.splitext(os.path.basename(src))[0] + '.docx')
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    md = fix_tables(open(src, encoding='utf-8').read())
    with tempfile.NamedTemporaryFile('w', suffix='.md', delete=False, encoding='utf-8',
                                     dir=os.path.dirname(os.path.abspath(src))) as f:
        f.write(md); tmp = f.name
    try:
        subprocess.check_call(['pandoc', tmp, '-f', 'markdown+lists_without_preceding_blankline-tex_math_dollars-subscript-superscript',
                               '--columns=10', '--lua-filter', os.path.join(HERE, 'br.lua'),
                               '--reference-doc', os.path.join(HERE, 'reference.docx'),
                               '--resource-path', os.path.dirname(os.path.abspath(src)), '-o', dst])
    finally:
        os.unlink(tmp)
    print(dst)
    if '-pdf' in sys.argv:
        subprocess.check_call(['soffice', '--headless', '--convert-to', 'pdf', '--outdir',
                               os.path.dirname(os.path.abspath(dst)), dst], stdout=subprocess.DEVNULL)
        print(os.path.splitext(dst)[0] + '.pdf')


main()
