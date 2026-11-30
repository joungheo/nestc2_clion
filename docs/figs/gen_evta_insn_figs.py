#!/usr/bin/env python3
# JO added (2026-11-30): the figures of docs/evta_insn_uop_guide.md. usage: python3 docs/figs/gen_evta_insn_figs.py docs/figs
# (the Fig class is the one of gen_evta_epi_figs.py)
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


# ---------------------------------------------------------------- I1: four levels
f = Fig('evta_insn_01_levels', 1400, 640, '그림 I1. 네 단계: call → run → instruction → uop (Resnet18 1×1 / 2 conv 하나의 실제 수)')
f.box(40, 70, 1320, 540, 'grey', [], r=10)
f.text(60, 100, 'call: bundle의 연산 호출 하나  convolution_wo_tr(...) = conv 층 하나', 16, INK, 'start', True)
f.box(70, 120, 1260, 470, 'blue', [], r=10)
f.text(90, 150, 'run: vtalib이 call을 펼친 명령 열 (이 conv는 instruction 130개 + FINISH). EVTA를 한 번 시작해 끝날 때까지', 15, INK, 'start', True)
# instruction strip
xs = 100
names = [('LOAD', 'green', 'bias'), ('LOAD', 'green', 'uop'), ('GEMM', 'orange', 'reset'), ('LOAD', 'green', 'inp tile'),
         ('LOAD', 'green', 'wgt'), ('LOAD', 'green', 'uop'), ('GEMM', 'orange', '784 step'), ('GEMM', 'orange', 'thread 1'),
         ('STORE', 'purple', 'tile 결과'), ('…', 'white', ''), ('FINISH', 'red', '')]
for i, (n, c, s) in enumerate(names):
    f.box(xs + i * 110, 175, 100, 60, c, [n, s] if s else [n], 13)
f.text(700, 262, 'instruction: 256-bit 하드웨어 명령 하나 (LOAD / GEMM / ALU / STORE / FINISH). tile 하나 = instruction 6–7개', 14, INK)
# zoom on GEMM
f.arrow([(810, 237), (560, 300)], 'o', 1.6, dash=True)
f.box(100, 300, 1200, 270, 'orange', [], r=8)
f.text(120, 330, 'GEMM instruction 하나: uop 범위 [2, 30)을 2중 루프로 (iter_out 4 kernel × iter_in 7 행 × uop 28 열 = 784 step)', 15, INK, 'start', True)
for k in range(4):
    for r in range(3):
        y0 = 350 + k * 52 + r * 15
        for c in range(12):
            f.add(f'<rect x="{130 + c * 22}" y="{y0}" width="18" height="11" fill="{C["orange"][0] if r else "#f7c99a"}" stroke="{C["orange"][1]}" stroke-width="0.8"/>')
    f.text(420, 350 + k * 52 + 20, f'kernel {k} (출력 채널 블록)', 12, INK, 'start')
f.text(270, 560, '칸 하나 = step 하나 = uop 하나를 실행', 12, INK)
f.box(620, 360, 640, 190, 'white', [], r=8)
f.lines(640, 390, ['uop = (dst, src, wgt) 주소 세 개', '',
                   'acc[dst] += inp[src] · wgt[wgt]',
                   '  inp entry: 입력 픽셀 하나의 16채널 (int8 × 16)',
                   '  wgt entry: 16×16 weight 블록 (int8 × 256)',
                   '  acc entry: 출력 픽셀 하나의 16채널 (int32 × 16)',
                   'systolic 배열이 cycle마다 한 step'], 14, INK, 'start', bold0=True)
f.save()

# ---------------------------------------------------------------- I2: software path
f = Fig('evta_insn_02_path', 1400, 700, '그림 I2. 명령이 만들어져 하드웨어에 가는 길: bundle → vtalib CommandQueue → driver → EVTA 모듈 넷')
f.box(40, 70, 300, 110, 'blue', ['bundle (생성 C++)', 'convolution_wo_tr(vtaCmdH, ...)', 'call 하나'], 14)
f.box(400, 70, 420, 200, 'green', [], 14)
f.lines(420, 100, ['vtalib Bundle 계층 (VTABundle.cpp)', 'conv_kernel: tile마다', ' VTALoadBuffer2D  → LOAD', ' VTAPushGEMMOp(gemmop_1x1)', '    → uop 목록 + GEMM', ' VTAStoreBuffer2D → STORE', ' VTADepPush / Pop → token 비트'], 14, INK, 'start', bold0=True)
f.box(880, 70, 480, 200, 'purple', [], 14)
f.lines(900, 100, ['CommandQueue (cmd_queue.h, EVTA마다 하나)', 'InsnQueue: 256-bit instruction 열 (CMA)', 'UopQueue : uop 목록 (CMA)', 'VTASynchronize = run 하나:', '  FINISH 붙이기, cache flush,', '  driver 실행, 끝날 때까지 polling, 비우기'], 14, INK, 'start', bold0=True)
f.arrow([(340, 125), (400, 125)], 'k')
f.arrow([(820, 170), (880, 170)], 'k')
f.box(880, 320, 480, 90, 'yellow', ['driver (pynq_driver.cc)', 'fetch에 명령 주소·개수, START → done polling'], 14)
f.arrow([(1120, 270), (1120, 320)], 'k')
# hardware
f.box(40, 470, 1320, 200, 'grey', [], r=10)
f.text(60, 498, 'EVTA 하드웨어 (bitstream)', 15, INK, 'start', True)
f.box(70, 520, 200, 120, 'yellow', ['fetch', 'DRAM의 명령을 읽어', '종류별 queue로'], 14)
f.box(380, 520, 230, 120, 'green', ['load', 'LOAD inp / wgt', 'DRAM → SRAM'], 14)
f.box(700, 520, 260, 120, 'orange', ['compute', 'GEMM (systolic), ALU,', 'LOAD uop / bias'], 14)
f.box(1050, 520, 260, 120, 'purple', ['store', 'STORE out', 'SRAM → DRAM'], 14)
f.arrow([(270, 560), (380, 560)], 'k'); f.arrow([(270, 600), (330, 600), (330, 655), (830, 655), (830, 640)], 'k')
f.arrow([(270, 580), (350, 580), (350, 505), (1180, 505), (1180, 520)], 'k')
f.arrow([(610, 570), (700, 570)], 'g', both=True); f.text(655, 562, 'token', 12, MK['g'])
f.arrow([(960, 570), (1050, 570)], 'p', both=True); f.text(1005, 562, 'token', 12, MK['p'])
f.arrow([(1120, 410), (1120, 440), (170, 440), (170, 520)], 'k')
f.box(40, 290, 780, 135, 'white', [], r=8, dash=True)
f.lines(60, 315, ['지금: call 하나 = run 하나, 동기 (CPU가 끝날 때까지 기다림)',
                  'record / replay: 같은 call의 두 번째부터는 기록한 InsnQueue / UopQueue 사본의',
                  '  buffer 주소만 고쳐 다시 실행 (명령을 새로 만들지 않음)',
                  'HAL의 command buffer (아직 없음): 여러 call의 명령을 기록해 두었다가',
                  '  한 번에 제출 → run 하나가 여러 층. 4단계(층 묶기)와 이어짐'], 14, INK, 'start', bold0=True)
f.save()

# ---------------------------------------------------------------- I3: GEMM loops
f = Fig('evta_insn_03_gemm', 1400, 630, '그림 I3. GEMM instruction 하나가 도는 루프와 uop 주소 계산 (1×1 / stride 2, tile 7행 × 28열)')
f.box(40, 70, 640, 215, 'white', [], r=8)
f.lines(60, 100, ['하드웨어 (src/vta.cc gemm, systolic은 RTL gemm_sa)',
                  'for it_out in [0, iter_out):          # kernel 4',
                  '  for it_in in [0, iter_in):          # 행 7',
                  '    for upc in [uop_bgn, uop_end):    # uop 28 = 열',
                  '      u   = uop_mem[upc]',
                  '      dst = u.dst + it_out*dst_out + it_in*dst_in',
                  '      src = u.src + it_out*src_out + it_in*src_in',
                  '      wgt = u.wgt + it_out*wgt_out + it_in*wgt_in',
                  '      acc[dst] += inp[src] · wgt[wgt]'], 14, INK, 'start', bold0=True, mono=True)
f.box(720, 70, 640, 215, 'white', [], r=8)
f.lines(740, 100, ['이 GEMM의 필드 (보드 dump)',
                   'uop 2 30   iter 4 7',
                   'dst 196 28   (kernel마다 +196, 행마다 +28)',
                   'src 0 110    (행마다 +110 = 입력 2행: stride 2)',
                   'wgt 4 0      (kernel마다 +4)',
                   '',
                   'uop (dst src wgt):',
                   '  2: 0 1024 0     3: 1 1026 0',
                   '  4: 2 1028 0 …   (열마다 dst +1, src +2)'], 14, INK, 'start', bold0=True, mono=True)
# acc / inp pictures
f.text(330, 330, '입력 tile (inp SRAM, thread 0의 반쪽): 13행 × 55열', 14, INK)
for r in range(6):
    for c in range(14):
        hit = (r % 2 == 0) and (c % 2 == 0)
        f.add(f'<rect x="{80 + c * 34}" y="{350 + r * 26}" width="30" height="22" fill="{C["green"][0] if not hit else "#a9d8a3"}" stroke="{C["green"][1]}" stroke-width="0.8"/>')
f.text(330, 520, '진한 칸: 읽히는 입력 (stride 2: 두 칸마다, 두 행마다)', 13, INK)
f.text(1010, 330, 'acc (출력 tile): kernel 4 × 7행 × 28열', 14, INK)
for k in range(2):
    for r in range(3):
        for c in range(10):
            f.add(f'<rect x="{800 + c * 40}" y="{350 + k * 90 + r * 26}" width="36" height="22" fill="{C["orange"][0]}" stroke="{C["orange"][1]}" stroke-width="0.8"/>')
    f.text(1240, 390 + k * 90, f'kernel {k}', 13, INK, 'start')
f.arrow([(560, 361), (800, 361)], 'o', 1.6)
f.text(680, 352, 'uop 2', 12, MK['o'])
f.text(700, 570, 'CPU는 GEMM 명령 하나와 uop 28개만 만든다. 784 step의 반복은 하드웨어가 한다.', 15, MK['r'])
f.text(700, 600, '같은 tile 모양이면 uop 목록은 uop SRAM에 남겨 두고 다시 쓴다 (UopQueue의 kernel cache).', 14, INK)
f.save()

# ---------------------------------------------------------------- I4: one tile on the modules
f = Fig('evta_insn_04_tile', 1400, 620, '그림 I4. tile 하나의 instruction이 세 모듈에서 도는 모습과 token (virtual thread 2개)')
lanes = [('load', 'green', 110), ('compute', 'orange', 260), ('store', 'purple', 410)]
for n, c, y in lanes:
    f.text(60, y + 40, n, 16, INK, 'start', True)
    f.line(150, y + 80, 1360, y + 80, 'gr', 1, True)
def ev(x, w, lane, col, ls):
    y = dict(load=110, compute=260, store=410)[lane]
    f.box(x, y, w, 70, col, ls, 13)
ev(160, 170, 'load', 'green', ['LOAD inp', '13×55 (tile 입력)'])
ev(340, 120, 'load', 'green', ['LOAD wgt', 'thread 0'])
ev(470, 120, 'load', 'green', ['LOAD wgt', 'thread 1'])
ev(500, 110, 'compute', 'orange', ['LOAD uop', '28개'])
ev(620, 230, 'compute', 'orange', ['GEMM thread 0', '784 step'])
ev(860, 230, 'compute', 'orange', ['GEMM thread 1', '784 step'])
ev(1100, 200, 'store', 'purple', ['STORE', 'tile 결과 (int8)'])
ev(1100, 90, 'load', 'green', ['다음 tile', 'LOAD inp'])
f.arrow([(460, 180), (520, 260)], 'g'); f.text(520, 225, 'l2g', 12, MK['g'])
f.arrow([(1090, 330), (1150, 410)], 'p'); f.text(1150, 375, 'g2s', 12, MK['p'])
f.arrow([(850, 260), (1110, 180)], 'g', dash=True); f.text(1010, 246, 'g2l: thread 0 반쪽이 비었다', 12, MK['g'])
f.box(40, 500, 1320, 100, 'white', [], r=8)
f.lines(60, 528, ['명령 둘째 칸 4비트 = pop_prev pop_next push_prev push_next. 예: "LOAD 0101" = 앞 GEMM의 token을 받고(pop_next), 끝나면 GEMM에 알림(push_next)',
                  'virtual thread 2개: inp / acc / wgt SRAM을 반씩 써서, thread 0이 GEMM하는 동안 thread 1의 LOAD가 돈다 (DMA를 계산 뒤로 숨기는 원래 VTA 방식)',
                  'LOAD 앞당기기(EVTA_LOAD_AHEAD), DMA 묶기 같은 vtalib 기능은 이 명령 순서와 token을 바꾸는 일이다'], 13, INK, 'start')
f.save()
