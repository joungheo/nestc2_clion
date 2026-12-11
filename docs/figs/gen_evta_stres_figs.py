#!/usr/bin/env python3
# JO added (2026-12-12): the figures of docs/evta_store_residual_guide.md. usage: python3 docs/figs/gen_evta_stres_figs.py docs/figs
# (style and Fig class of gen_evta_epi_figs.py)
import sys, html
OUT = sys.argv[1]
INK, GREY, WHITE = '#333333', '#888888', '#ffffff'
C = {  # fill, stroke
    'blue': ('#e8f0fa', '#2f5f98'), 'green': ('#e9f5e7', '#3c8a35'), 'orange': ('#fdf0e2', '#c06a10'),
    'purple': ('#f1eaf8', '#6d4596'), 'red': ('#fbe9e7', '#c0392b'), 'yellow': ('#fbf6dc', '#9a7b00'),
    'grey': ('#f2f2f2', '#888888'), 'white': ('#ffffff', '#333333')}
MK = {'k': INK, 'b': '#2f5f98', 'o': '#c06a10', 'g': '#3c8a35', 'r': '#c0392b', 'p': '#6d4596', 'y': '#9a7b00', 'gr': GREY}
FONT = "'Noto Sans CJK KR', 'Noto Sans KR', 'Malgun Gothic', 'Apple SD Gothic Neo', sans-serif"


class Fig:
    def __init__(self, name, w, h, title):
        self.name, self.w, self.h, self.s = name, w, h, []
        self.title = title

    def add(self, x):
        self.s.append(x)

    def text(self, x, y, t, size=14, color=INK, anchor='middle', bold=False, mono=False, italic=False):
        f = ' font-family="DejaVu Sans Mono, Consolas, monospace" xml:space="preserve"' if mono else ''
        st = ' font-style="italic"' if italic else ''
        self.add(f'<text x="{x}" y="{y}" font-size="{size}" fill="{color}" text-anchor="{anchor}"'
                 f' font-weight="{"bold" if bold else "normal"}"{f}{st}>{html.escape(t)}</text>')

    def lines(self, x, y, ls, size=14, color=INK, anchor='middle', gap=None, bold0=False, mono=False):
        gap = gap or size * 1.35
        for i, t in enumerate(ls):
            self.text(x, y + i * gap, t, size, color, anchor, bold0 and i == 0, mono)

    def box(self, x, y, w, h, col='blue', ls=(), size=14, r=6, dash=False, bold0=True, sw=1.6, mono=False, align='middle'):
        f, s = C[col]
        d = ' stroke-dasharray="6,4"' if dash else ''
        self.add(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{f}" stroke="{s}" stroke-width="{sw}"{d}/>')
        if ls:
            gap = size * 1.35
            y0 = y + h / 2 - (len(ls) - 1) * gap / 2 + size * 0.35
            tx = x + w / 2 if align == 'middle' else x + 10
            self.lines(tx, y0, ls, size, INK, align if align == 'middle' else 'start', gap, bold0, mono)

    def arrow(self, pts, c='k', w=1.8, dash=False, both=False):
        p = ' '.join(f'{a},{b}' for a, b in pts)
        d = ' stroke-dasharray="6,4"' if dash else ''
        ms = f' marker-start="url(#a{c})"' if both else ''
        self.add(f'<polyline points="{p}" fill="none" stroke="{MK[c]}" stroke-width="{w}"{d}{ms} marker-end="url(#a{c})"/>')

    def line(self, x1, y1, x2, y2, c='gr', w=1.2, dash=False):
        d = ' stroke-dasharray="5,4"' if dash else ''
        self.add(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="{MK[c]}" stroke-width="{w}"{d}/>')

    def save(self):
        defs = ''.join(f'<marker id="a{k}" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" '
                       f'orient="auto-start-reverse"><path d="M0,0 L10,5 L0,10 z" fill="{v}"/></marker>' for k, v in MK.items())
        out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{self.w}" height="{self.h}" viewBox="0 0 {self.w} {self.h}" font-family="{FONT}">',
               f'<title>{html.escape(self.title)}</title>', f'<defs>{defs}</defs>',
               f'<rect x="0" y="0" width="{self.w}" height="{self.h}" fill="#ffffff"/>']
        out.append(f'<text x="{self.w / 2}" y="34" font-size="19" fill="{INK}" text-anchor="middle" font-weight="bold">{html.escape(self.title)}</text>')
        open(f'{OUT}/{self.name}.svg', 'w').write('\n'.join(out + self.s + ['</svg>\n']))




def row(f, y, items, h=64, w=160, x0=30, gap=36, labels=(), lc='k'):
    # boxes left to right, arrows between them with labels above
    xs = []
    for i, (col, ls) in enumerate(items):
        x = x0 + i * (w + gap)
        f.box(x, y, w, h, col, ls, 13)
        xs.append(x)
    for i in range(len(items) - 1):
        a, b = xs[i] + w, xs[i + 1]
        f.arrow([(a, y + h / 2), (b, y + h / 2)], lc, 2)
        if i < len(labels) and labels[i]:
            f.text((a + b) / 2, y + h / 2 - 8, labels[i], 11, MK[lc])
    return xs


# ---------------------------------------------------------------- S1: where the residual is added
f = Fig('evta_stres_01_path', 1400, 640, '그림 S1. residual add 자리: gsi(compute 안) vs _sr(STORE 안)')
W, G = 160, 36
f.text(30, 78, '① gsi: residual을 inp로 LOAD하고 단위 행렬 GEMM으로 acc에 더한다', 16, INK, 'start', True)
xs = row(f, 100, [('grey', ['DRAM', '입력 x · weight']), ('blue', ['inp / wgt', 'SRAM']), ('blue', ['acc', 'int32']),
                  ('blue', ['ALU / GEMM rq', 'requantize · relu']), ('blue', ['out', 'int8']), ('grey', ['DRAM', '출력'])],
         w=W, gap=G + 40, labels=['LOAD', 'GEMM', '', '', 'STORE'])
y2 = 210
f.box(xs[0], y2, W, 64, 'orange', ['DRAM', 'residual r'], 13)
f.box(xs[1], y2, W, 64, 'orange', ['inp 위쪽 entry', '+ 단위 행렬 weight'], 13)
f.arrow([(xs[0] + W, y2 + 32), (xs[1], y2 + 32)], 'o', 2)
f.text((xs[0] + W + xs[1]) / 2, y2 + 24, 'LOAD', 11, MK['o'])
f.arrow([(xs[1] + W, y2 + 32), (xs[2] + W / 2, y2 + 32), (xs[2] + W / 2, 164)], 'o', 2)
f.text(xs[2] + W / 2 + 8, y2 + 24, '단위 행렬 GEMM: acc += r', 11, MK['o'], 'start')
f.box(xs[3] - 20, y2 + 4, 560, 56, 'red', ['tile마다 residual LOAD가 그 tile의 GEMM 뒤에 시작(inp 자리를 같이 씀)',
                                           '→ compute가 기다리고, residual 자리 때문에 schedule도 좁아진다'], 13, bold0=False)
f.line(30, 300, 1370, 300, 'gr', 1, True)
f.text(30, 338, '② _sr (STRES=1): conv는 그냥 conv, STORE가 DRAM에 쓰기 직전에 residual을 읽어 더한다', 16, INK, 'start', True)
xs = row(f, 360, [('grey', ['DRAM', '입력 x · weight']), ('blue', ['inp / wgt', 'SRAM']), ('blue', ['acc', 'int32']),
                  ('blue', ['GEMM rq', 'requantize']), ('blue', ['out', 'int8 v']), ('green', ['STORE', '+ residual 더하기'])],
         w=W, gap=G + 40, labels=['LOAD', 'GEMM', '', '', ''])
f.box(xs[5], 520, W, 64, 'grey', ['DRAM', '출력 z'], 13)
f.arrow([(xs[5] + W / 2, 424), (xs[5] + W / 2, 520)], 'g', 2)
f.text(xs[5] + W / 2 + 8, 476, 'HP1 W', 11, MK['g'], 'start')
f.box(xs[3], 520, W, 64, 'orange', ['DRAM', 'residual r'], 13)
f.arrow([(xs[3] + W, 552), (xs[5] - 22, 552), (xs[5] - 22, 410), (xs[5], 410)], 'o', 2)
f.text(xs[4] + 20, 544, 'HP1 R (같은 offset을 burst로)', 11, MK['o'], 'start')
f.text((xs[4] + W + xs[5]) / 2, 384, 'v', 12, MK['k'])
f.text(xs[5] - 30, 470, 'r', 12, MK['o'], 'end')
f.box(30, 470, 620, 120, 'green', ['compute는 residual을 모른다',
                                   '· residual LOAD · 단위 행렬 GEMM · ALU pass가 없다',
                                   '· 다음 tile의 GEMM을 바로 이어 간다',
                                   '· STORE 명령의 빈 비트에 residual 주소와 인자'], 13, align='start')
f.save()

# ---------------------------------------------------------------- S2: inside the store DMA
f = Fig('evta_stres_02_store', 1400, 640, '그림 S2. store_dma.v RES: burst 두 개를 같은 순서로 보내고 FIFO로 맞춘다')
f.box(30, 70, 300, 150, 'purple', ['issuer (STORE 명령 하나)', '행마다 burst 길이 L =', 'min(남은 행, out 4 KB 경계,',
                                   '      residual 4 KB 경계)', 'AW와 AR을 같은 사이클에 같이'], 13)
f.box(480, 70, 260, 60, 'grey', ['HP1 AW (쓰기 주소)', 'out 주소, 길이 L'], 13)
f.box(480, 160, 260, 60, 'grey', ['HP1 AR (읽기 주소)', 'residual 주소, 길이 L'], 13)
f.arrow([(330, 100), (480, 100)], 'p', 2)
f.arrow([(330, 190), (480, 190)], 'p', 2)
f.box(800, 70, 570, 150, 'white', ['· 진행 중인 burst 최대 16개(MAX_OUT): AR이 데이터보다 먼저 나가',
                                   '  DDR 읽기 지연(수십~100여 사이클)을 미리 흡수',
                                   '· 같은 ID의 R은 AR 순서대로, W는 AW 순서대로',
                                   '  → rf의 k번째 beat = fq의 k번째 beat (주소 비교 없음)',
                                   '· beat = 128 bit = out 한 줄 = int8 16개'], 13, bold0=False, align='start')
y = 300
f.box(30, y, 170, 64, 'blue', ['out SRAM', '(conv 결과 v)'], 13)
f.box(250, y, 150, 64, 'blue', ['fq', '8칸'], 13)
f.box(30, y + 130, 170, 64, 'grey', ['HP1 R', '(residual r)'], 13)
f.box(250, y + 130, 150, 64, 'orange', ['rf', '16칸'], 13)
f.arrow([(200, y + 32), (250, y + 32)], 'b', 2)
f.arrow([(200, y + 162), (250, y + 162)], 'o', 2)
f.box(460, y + 40, 150, 84, 'yellow', ['pop', '둘 다 head에', '있을 때만'], 13)
f.arrow([(400, y + 32), (430, y + 32), (430, y + 70), (460, y + 70)], 'b', 2)
f.arrow([(400, y + 162), (430, y + 162), (430, y + 96), (460, y + 96)], 'o', 2)
f.box(670, y - 10, 400, 214, 'green', ['6단 pipeline, 16 byte 동시', 's = (v ≪ shlV) + (r ≪ shlT)',
                                      'y = clip((s + rnd) ≫ shift, lo, hi)', '  rnd 1: +2^(shift−1)',
                                      '  rnd 2: 음수면 1 더 뺌 (rq와 같다)',
                                      'z = clip(m2 ? (y + 2^(q2−1)) ≫ q2', '          : y ≪ q2, a2, b2)'], 13)
f.arrow([(610, y + 82), (670, y + 82)], 'k', 2)
f.box(1120, y + 40, 100, 84, 'blue', ['cq', '16칸'], 13)
f.arrow([(1070, y + 82), (1120, y + 82)], 'g', 2)
f.box(1260, y + 40, 110, 84, 'grey', ['HP1 W', '→ DDR'], 13)
f.arrow([(1220, y + 82), (1260, y + 82)], 'g', 2)
f.box(30, 540, 1340, 80, 'red', ['멈춤(backpressure): rf가 12칸 이상이면 rready = 0 (DDR 읽기 멈춤) · cq가 차면 pop 멈춤 · residual이 늦으면 W만 늦어지고 값은 어긋나지 않는다',
                                 '읽기가 같은 주소의 쓰기보다 먼저 끝나므로 residual이 출력 자신(in place)이어도 맞다'], 13, bold0=False)
f.save()

# ---------------------------------------------------------------- S3: tile timeline
f = Fig('evta_stres_03_tiles', 1400, 560, '그림 S3. tile 두 개의 시간 (개념도: 길이는 실제 비율이 아님)')
X0, U = 190, 42


def bar(y, a, b, col, t, dash=False):
    f.box(X0 + a * U, y, (b - a) * U, 40, col, [t], 12, r=3, dash=dash, bold0=False)


def lanes(y0, title, n):
    f.text(30, y0 - 14, title, 15, INK, 'start', True)
    for i, t in enumerate(['LOAD', 'compute', 'STORE']):
        f.text(30, y0 + 26 + i * 52, t, 13, INK, 'start')
        f.line(X0, y0 + 46 + i * 52, X0 + n * U, y0 + 46 + i * 52, 'gr', 0.6, True)


y0 = 90
lanes(y0, '① gsi', 27)
bar(y0, 0, 3, 'blue', 'x·w 1')
bar(y0, 3, 6, 'blue', 'x·w 2')
bar(y0, 9, 11, 'orange', 'r 1')
bar(y0, 18.5, 20.5, 'orange', 'r 2')
bar(y0 + 52, 3, 9, 'blue', 'GEMM 1')
bar(y0 + 52, 9, 11, 'red', '기다림', True)
bar(y0 + 52, 11, 12.5, 'orange', 'I-GEMM')
bar(y0 + 52, 12.5, 18.5, 'blue', 'GEMM 2')
bar(y0 + 52, 18.5, 20.5, 'red', '기다림', True)
bar(y0 + 52, 20.5, 22, 'orange', 'I-GEMM')
bar(y0 + 104, 12.5, 15.5, 'blue', 'STORE 1')
bar(y0 + 104, 22, 25, 'blue', 'STORE 2')
f.text(X0 + 25.3 * U, y0 + 130, '끝', 13, MK['r'], 'start', True)
y0 = 330
lanes(y0, '② _sr', 27)
bar(y0, 0, 3, 'blue', 'x·w 1')
bar(y0, 3, 6, 'blue', 'x·w 2')
bar(y0 + 52, 3, 9, 'blue', 'GEMM 1')
bar(y0 + 52, 9, 15, 'blue', 'GEMM 2')
bar(y0 + 104, 9, 12.5, 'green', 'STORE 1 + r 1')
bar(y0 + 104, 15, 18.5, 'green', 'STORE 2 + r 2')
f.text(X0 + 18.8 * U, y0 + 130, '끝', 13, MK['g'], 'start', True)
f.text(30, 530, 'r = residual 읽기, I-GEMM = 단위 행렬 GEMM. _sr에서는 residual 읽기가 STORE 안에 숨고 compute는 GEMM만 이어 한다. '
       'STORE가 residual을 읽는 만큼 조금 느려진다.', 13, INK, 'start')
f.save()

# ---------------------------------------------------------------- S4: order of the two paths
f = Fig('evta_stres_04_order', 1400, 600, '그림 S4. 두 path 중 나중에 계산되는 conv가 add를 맡는다')


def panel(x, title, seq, carrier, res, note):
    f.box(x, 60, 430, 400, 'white', [], 13, sw=1)
    f.text(x + 215, 90, title, 15, INK, 'middle', True)
    for i, (t, kind) in enumerate(seq):
        col = 'green' if kind == carrier else 'orange' if kind == res else 'blue'
        yy = 110 + i * 62
        f.box(x + 40, yy, 350, 48, col, [f'{i + 1}. {t}'], 13, bold0=False)
    f.lines(x + 215, 110 + len(seq) * 62 + 18, note, 13, INK, 'middle')


panel(30, '(a) downsample을 먼저', [('x: block 입력 (DRAM)', 'x'), ('downsample conv → DRAM', 'ds'), ('conv1', 'c'),
                                     ('conv2', 'c'), ('conv3 + add + relu', 'c3')], 'c3', 'ds',
      ['conv3가 add를 맡음', 'r = downsample 출력'])
panel(485, '(b) downsample을 나중에', [('x: block 입력 (DRAM)', 'x'), ('conv1', 'c'), ('conv2', 'c'), ('conv3 → DRAM', 'c3'),
                                     ('downsample conv + add + relu', 'ds')], 'ds', 'c3',
      ['downsample conv가 add를 맡음', 'r = conv3 출력'])
panel(940, '(c) identity shortcut', [('x: block 입력 (DRAM)', 'x'), ('conv1', 'c'), ('conv2', 'c'), ('conv3 + add + relu', 'c3')],
      'c3', 'x', ['한 가지뿐', 'r = block 입력 x'])
f.box(30, 480, 1340, 100, 'yellow', ['s = (v ≪ shlV) + (r ≪ shlT)는 v와 r에 대칭이다. 순서를 바꾸면 shlV ↔ shlT만 바뀌고 출력 byte는 같다. 비용도 같다(먼저 끝난 텐서를 DRAM에서 한 번 읽음).',
                                     '어느 쪽이 나중인지는 Glow IR 순서다(VTASave findResidualFusions: add 바로 앞의 conv). 범위만 대칭이 아니다:',
                                     '컴파일러는 conv 쪽 shift ≤ 8, residual 쪽 ≤ 6, STORE 필드는 둘 다 0–7. 벗어나면 그 conv는 전처럼 단위 행렬 GEMM으로 간다.'],
      13, bold0=False, align='start')
f.save()
