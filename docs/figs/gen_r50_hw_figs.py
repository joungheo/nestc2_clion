#!/usr/bin/env python3
# JO added (2026-12-16): the figures of docs/resnet50_optimization.md (5.34 and the summary; 04 - 07: the earlier steps, 5.1 - 5.22)
# and dpu_cmp_01 / 02 of docs/evta_dpu_compare.md 2.2 (2026-12-17).
# usage: python3 docs/figs/gen_r50_hw_figs.py docs/figs        (style of gen_evta_stres_figs.py)
import sys, html
OUT = sys.argv[1]
INK, GREY = '#333333', '#888888'
C = {'blue': ('#e8f0fa', '#2f5f98'), 'green': ('#e9f5e7', '#3c8a35'), 'orange': ('#fdf0e2', '#c06a10'),
     'purple': ('#f1eaf8', '#6d4596'), 'red': ('#fbe9e7', '#c0392b'), 'grey': ('#f2f2f2', '#888888'), 'white': ('#ffffff', '#333333')}
MK = {'k': INK, 'b': '#2f5f98', 'o': '#c06a10', 'g': '#3c8a35', 'r': '#c0392b', 'p': '#6d4596', 'gr': GREY}
FONT = "'Noto Sans CJK KR', 'Noto Sans KR', 'Malgun Gothic', 'Apple SD Gothic Neo', sans-serif"


class Fig:
    def __init__(self, name, w, h, title):
        self.name, self.w, self.h, self.s, self.title = name, w, h, [], title

    def add(self, x):
        self.s.append(x)

    def text(self, x, y, t, size=14, color=INK, anchor='middle', bold=False):
        self.add(f'<text x="{x}" y="{y}" font-size="{size}" fill="{color}" text-anchor="{anchor}"'
                 f' font-weight="{"bold" if bold else "normal"}">{html.escape(t)}</text>')

    def box(self, x, y, w, h, col='blue', ls=(), size=13, dash=False, bold0=True):
        f, s = C[col]
        d = ' stroke-dasharray="6,4"' if dash else ''
        self.add(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="6" fill="{f}" stroke="{s}" stroke-width="1.6"{d}/>')
        gap = size * 1.35
        y0 = y + h / 2 - (len(ls) - 1) * gap / 2 + size * 0.35
        for i, t in enumerate(ls):
            self.text(x + w / 2, y0 + i * gap, t, size, INK, 'middle', bold0 and i == 0)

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
               f'<rect x="0" y="0" width="{self.w}" height="{self.h}" fill="#ffffff"/>',
               f'<text x="{self.w / 2}" y="32" font-size="19" fill="{INK}" text-anchor="middle" font-weight="bold">{html.escape(self.title)}</text>']
        open(f'{OUT}/{self.name}.svg', 'w').write('\n'.join(out + self.s + ['</svg>\n']))


# ---------------------------------------------------------------- 1. HP ports: _sp, _st03, _st03j
def ports():
    f = Fig('r50_hw_01_ports', 1180, 560, 'STORE를 LOAD의 두 HP 포트로: 세 구조')
    PW = 372

    def panel(i, name, sub, res, col):
        x = 16 + i * (PW + 16)
        f.add(f'<rect x="{x}" y="50" width="{PW}" height="496" rx="8" fill="#fafafa" stroke="#bbbbbb" stroke-width="1.2"/>')
        f.text(x + PW / 2, 76, name, 16, INK, 'middle', True)
        f.text(x + PW / 2, 97, sub, 12.5, GREY)
        f.box(x + 16, 486, PW - 32, 46, col, res, 12.5, bold0=False)
        return x

    def common(x, hp):
        f.box(x + 16, 120, 150, 58, 'blue', ['load', '입력 / weight 읽기'], 12.5)
        f.box(x + 206, 120, 150, 58, 'green', ['store', '쓰기, residual 읽기'], 12.5)
        for k, (hx, nm, ddr, used) in enumerate(hp):
            f.box(x + hx, 420, 100, 46, 'grey' if used else 'white', [nm, ddr], 12.5, dash=not used)

    # ---- _sp
    x = panel(0, '_sp (지금까지의 기본)', 'store가 자기 포트 HP1을 씀', ['HP 포트 3개', 'LUT 70,290 · FF 95,084'], 'grey')
    common(x, [(16, 'HP0', 'DDR 포트 3', 1), (136, 'HP3', 'DDR 포트 5', 1), (256, 'HP1', 'DDR 포트 4', 1)])
    f.box(x + 16, 280, 100, 76, 'orange', ['axi_smc0', '입력 4', '(fetch, compute 2,', 'load)'], 11.5)
    f.box(x + 136, 280, 100, 76, 'orange', ['axi_smc1', '입력 1', '(load)'], 11.5)
    f.box(x + 256, 280, 100, 76, 'orange', ['axi_smc2', '입력 1', '(store)'], 11.5)
    f.arrow([(x + 66, 178), (x + 66, 280)], 'b'); f.arrow([(x + 130, 178), (x + 186, 280)], 'b')
    f.arrow([(x + 306, 178), (x + 306, 280)], 'g', both=True)
    for hx in (66, 186, 306):
        f.arrow([(x + hx, 356), (x + hx, 420)], 'k')
    f.text(x + 90, 235, '읽기', 12, MK['b']); f.text(x + 332, 235, '쓰기', 12, MK['g']); f.text(x + 280, 235, '읽기', 12, MK['g'])

    # ---- _st03
    x = panel(1, 'A: _st03 (STALT=1)', 'store가 SmartConnect 입력을 둘 더 가짐', ['HP 포트 2개', 'LUT 76,776 (+6,486) · FF 103,712 (+8,628)'], 'red')
    common(x, [(16, 'HP0', 'DDR 포트 3', 1), (136, 'HP3', 'DDR 포트 5', 1), (256, 'HP1', '안 씀', 0)])
    f.box(x + 206, 196, 150, 40, 'green', ['store_dma_altx', 'burst마다 번갈아'], 11.5)
    f.arrow([(x + 281, 178), (x + 281, 196)], 'g')
    f.box(x + 16, 280, 100, 76, 'red', ['axi_smc0', '입력 5', '(+ store)'], 11.5)
    f.box(x + 136, 280, 100, 76, 'red', ['axi_smc1', '입력 2', '(+ store)'], 11.5)
    f.arrow([(x + 50, 178), (x + 50, 280)], 'b'); f.arrow([(x + 130, 178), (x + 170, 280)], 'b')
    f.arrow([(x + 230, 236), (x + 90, 280)], 'g', both=True); f.arrow([(x + 270, 236), (x + 212, 280)], 'g', both=True)
    for hx in (66, 186):
        f.arrow([(x + hx, 356), (x + hx, 420)], 'k')
    f.text(x + 300, 300, '입력 하나에', 12, MK['r']); f.text(x + 300, 318, 'LUT 약 2,000', 12, MK['r']); f.text(x + 300, 336, 'FF 약 2,300', 12, MK['r'])

    # ---- _st03j
    x = panel(2, 'mux판: _st03j (STALT=2, 새 기본)', 'store가 load의 SmartConnect 입력을 같이 씀', ['HP 포트 2개', 'LUT 69,694 (−596) · FF 94,348 (−736)'], 'green')
    common(x, [(16, 'HP0', 'DDR 포트 3', 1), (136, 'HP3', 'DDR 포트 5', 1), (256, 'HP1', '안 씀', 0)])
    f.box(x + 206, 190, 150, 30, 'green', ['store_dma_altx'], 11.5)
    f.arrow([(x + 281, 178), (x + 281, 190)], 'g')
    f.box(x + 16, 232, 100, 34, 'purple', ['sda_rjoin j0'], 11.5)
    f.box(x + 136, 232, 100, 34, 'purple', ['sda_rjoin j1'], 11.5)
    f.arrow([(x + 50, 178), (x + 50, 232)], 'b'); f.arrow([(x + 130, 178), (x + 170, 232)], 'b')
    f.arrow([(x + 206, 205), (x + 116, 240)], 'g', dash=True); f.arrow([(x + 240, 220), (x + 220, 232)], 'g', dash=True)
    f.box(x + 16, 290, 100, 66, 'orange', ['axi_smc0', '입력 4', '(그대로)'], 11.5)
    f.box(x + 136, 290, 100, 66, 'orange', ['axi_smc1', '입력 1', '(그대로)'], 11.5)
    f.arrow([(x + 66, 266), (x + 66, 290)], 'p', both=True); f.arrow([(x + 186, 266), (x + 186, 290)], 'p', both=True)
    for hx in (66, 186):
        f.arrow([(x + hx, 356), (x + hx, 420)], 'k')
    f.text(x + 300, 262, 'store의 쓰기는', 12, MK['g']); f.text(x + 300, 280, 'mux 없이 그대로,', 12, MK['g'])
    f.text(x + 300, 298, '읽기만 2 → 1', 12, MK['p'])
    f.text(x + 300, 336, 'axi_smc2 없음', 12, GREY)
    f.save()


# ---------------------------------------------------------------- 2. sda_rjoin
def rjoin():
    f = Fig('r50_hw_02_rjoin', 1000, 430, 'sda_rjoin: 읽기 채널 둘을 하나로 (포트 하나 몫)')
    f.box(30, 90, 170, 60, 'blue', ['load', '입력 / weight 읽기'], 13)
    f.box(30, 290, 170, 60, 'green', ['store_dma_altx', 'residual 읽기'], 13)
    f.box(260, 90, 120, 60, 'purple', ['받아 두는 레지스터', 'ready = 비어 있음'], 12)
    f.box(260, 290, 120, 60, 'purple', ['받아 두는 레지스터', 'ready = 비어 있음'], 12)
    f.arrow([(200, 120), (260, 120)], 'b'); f.arrow([(200, 320), (260, 320)], 'g')
    f.text(230, 110, 'AR', 12, MK['b']); f.text(230, 310, 'AR', 12, MK['g'])
    f.box(440, 180, 130, 80, 'purple', ['번갈아 고름', '둘 다 있으면', '지난번과 다른 쪽'], 12)
    f.arrow([(380, 120), (505, 120), (505, 180)], 'p'); f.arrow([(380, 320), (505, 320), (505, 260)], 'p')
    f.box(630, 190, 120, 60, 'purple', ['AR 레지스터'], 12)
    f.arrow([(570, 220), (630, 220)], 'p')
    f.box(820, 150, 150, 140, 'orange', ['SmartConnect', '입력 하나', '(클럭 건너기,', 'HP 포트로)'], 13)
    f.arrow([(750, 220), (820, 220)], 'p'); f.text(785, 210, 'AR', 12, MK['p'])
    f.box(440, 60, 130, 50, 'grey', ['순서 기록 (ring)', '0 = load, 1 = store'], 12)
    f.arrow([(505, 180), (505, 110)], 'gr', dash=True)
    f.box(630, 60, 120, 50, 'grey', ['맨 앞 주인', 'rlast에서 다음으로'], 12)
    f.arrow([(570, 85), (630, 85)], 'gr')
    f.arrow([(895, 150), (895, 85), (750, 85)], 'o'); f.text(840, 76, 'R (요청 순서대로)', 12, MK['o'])
    f.arrow([(690, 60), (690, 44), (115, 44), (115, 90)], 'b'); f.text(400, 38 + 18, '', 12)
    f.arrow([(690, 110), (690, 150), (600, 150), (600, 390), (115, 390), (115, 350)], 'g')
    f.text(330, 62, 'R: 주인이 load일 때만 valid', 12, MK['b'])
    f.text(360, 408, 'R: 주인이 store일 때만 valid (data는 둘에 같이 줌)', 12, MK['g'])
    f.save()


# ---------------------------------------------------------------- 3. Resnet50Tv 1 image ms, EVTA x 1
def progress():
    # JO changed (2026-12-17): + the first comparison value (2.0: the first version with conv0 on the EVTA, 632 ms) as a broken
    # bar: the axis (0 .. 70 ms) takes 1 / 3 of the width, the bar is cut (wavy break mark) and drawn 3 x the 68.39 bar.
    # The unpatched first version (1,757 ms, conv0 on the CPU) is in the text only: not a fair comparison.
    rows = [  # label, ms, kind (s = software, h = hardware, b = both, z = before this work)
        ('맨 처음 판 + 첫 conv를 EVTA로 (비교의 시작)', 632, 's'),
        ('torchvision 모델을 처음 돌림', 68.39, 's'), ('소프트웨어 정리', 61.73, 's'), ('RTL load / store DMA', 54.22, 'h'),
        ('GEMM 두 클럭 (B)', 41.34, 'h'), ('32 × 32 GEMM (2b)', 21.28, 'b'), ('ALU rq를 acc에도 (_rqa)', 19.70, 'b'),
        ('GRQA · STHP1 · INP2P, residual을 STORE에서 (_sr)', 14.24, 'b'), ('입력 LOAD 앞당기기, STORE ping-pong, out 두 page (_opg)', 11.76, 'b'),
        ('bias를 첫 GEMM에 (_bf), 1×1 weight 겹침', 11.10, 'b'), ('max pool을 STORE에서 (_sp), 403 / 580 MHz', 10.45, 'b'),
        ('STORE 포트 쓰기 QoS 0', 10.32, 's'), ('run 끝 STORE를 다음 run과 겹침', 10.09, 's'),
        ('conv0 입력 미리 묶기, 0인 탭, fc 짝 step', 9.84, 's'), ('STORE를 load의 두 포트로 (_st03j), HP 포트 3 → 2', 9.73, 'h')]
    col = {'s': '#2f5f98', 'h': '#c06a10', 'b': '#6d4596'}
    W, H, x0, y0, bh, gap = 1100, 60 + len(rows) * 30 + 70, 470, 64, 20, 30
    f = Fig('r50_hw_03_progress', W, H, 'Resnet50Tv 1장 시간, EVTA 1개')
    full = W - x0 - 110
    sc = full / 3.0 / 70.0
    xb = x0 + 100 * sc                     # where the long bar is cut
    dx = x0 + 12.5 * sc
    f.line(dx, y0 + gap - 8, dx, y0 + len(rows) * gap, 'r', 1.4, True)
    f.text(dx + 70, y0 + 11 * gap + 14, '점선: DPU S 12.5 ms (B4096 1개, 2,048 MAC)', 12.5, MK['r'], 'start')
    for i, (lb, ms, k) in enumerate(rows):
        y = y0 + i * gap
        f.text(x0 - 10, y + bh * 0.72, lb, 12.5, INK, 'end', i == 0)
        cut = ms > 70
        w = 3.0 * 68.39 * sc if cut else ms * sc
        f.add(f'<rect x="{x0}" y="{y}" width="{w:.1f}" height="{bh}" rx="3" fill="{col[k]}"/>')
        if cut:   # break mark: a white gap between two wavy lines
            ya, yb, q = y - 5, y + bh + 5, (bh + 10) / 4.0
            wave = lambda x: f'M{x:.1f},{ya} q8,{q / 2:.1f} 0,{q:.1f} t0,{q:.1f} t0,{q:.1f} t0,{q:.1f}'
            back = lambda x: f'L{x:.1f},{yb} q8,{-q / 2:.1f} 0,{-q:.1f} t0,{-q:.1f} t0,{-q:.1f} t0,{-q:.1f}'
            f.add(f'<path d="{wave(xb)} {back(xb + 12)} z" fill="#ffffff"/>')
            for x in (xb, xb + 12):
                f.add(f'<path d="{wave(x)}" fill="none" stroke="{INK}" stroke-width="1.4"/>')
        lab = f'{ms:,.0f} ms' if cut else f'{ms:.2f}'
        f.add(f'<text x="{x0 + w + 6:.1f}" y="{y + bh * 0.72}" font-size="12.5" fill="{INK}" text-anchor="start" paint-order="stroke" stroke="#ffffff" stroke-width="5"'
              f' font-weight="{"bold" if i in (0, len(rows) - 1) else "normal"}">{lab}</text>')
    yl = y0 + len(rows) * gap + 14
    f.line(x0, yl - 10, x0 + 70 * sc, yl - 10, 'gr', 1)
    for t in (0, 10, 20, 30, 40, 50, 60, 70):
        f.line(x0 + t * sc, yl - 10, x0 + t * sc, yl - 5, 'gr', 1); f.text(x0 + t * sc, yl + 8, str(t), 11.5, GREY)
    f.text(x0 + 70 * sc + 26, yl + 8, 'ms', 11.5, GREY)
    f.text(x0 + 70 * sc + 60, yl + 8, '(맨 윗줄은 눈금 밖: 끊어 그림)', 11.5, GREY, 'start')
    for j, (k, nm) in enumerate([('s', '소프트웨어 (컴파일러, vtalib)'), ('h', '하드웨어'), ('b', '하드웨어 + vtalib')]):
        lx = 60 + j * 250
        f.add(f'<rect x="{lx}" y="{yl + 22}" width="14" height="14" rx="3" fill="{col[k]}"/>')
        f.text(lx + 20, yl + 34, nm, 12.5, INK, 'start')
    f.save()


# ---------------------------------------------------------------- 4. the GEMM grown: A, B, K2, 2b  (5.1 - 5.4)
def gemm():
    f = Fig('r50_hw_04_gemm', 1180, 500, 'GEMM 키우기: 클럭당 MAC 256 → 2,048')
    PW = 275
    P = [('A: 16 × 16, 한 클럭', '밖 = GEMM 400 MHz', 1, 0, ['클럭당 256 MAC', 'DSP 256개', ''], '56.48 ms', '', 'grey'),
         ('B: GEMM만 빠른 클럭', '밖 403 / GEMM 579 MHz', 1, 0, ['클럭당 512 MAC', 'DSP 256개 (그대로)', '점선 안: GEMM 클럭 579 MHz'], '41.34 ms', '−27 %', 'blue'),
         ('K2: 32 × 16', '입력 블록 둘을 한 step에', 2, 0, ['클럭당 1,024 MAC', 'DSP 512개', '배열 둘이 입력 블록 짝을 계산'], '27.85 ms', '−33 %', 'green'),
         ('2b: 32 × 32', 'DSP 하나에 weight 둘', 2, 1, ['클럭당 2,048 MAC', 'DSP 512개 (그대로)', '겹친 네모: 커널 k와 k + 1'], '21.28 ms', '−24 %', 'purple')]
    for i, (nm, sub, na, pk, facts, ms, pc, col) in enumerate(P):
        x = 16 + i * (PW + 16)
        f.add(f'<rect x="{x}" y="50" width="{PW}" height="436" rx="8" fill="#fafafa" stroke="#bbbbbb" stroke-width="1.2"/>')
        f.text(x + PW / 2, 76, nm, 16, INK, 'middle', True)
        f.text(x + PW / 2, 97, sub, 12.5, GREY)
        cx = x + PW / 2
        if i >= 1:   # the GEMM clock domain
            f.add(f'<rect x="{x + 22}" y="168" width="{PW - 44}" height="150" rx="8" fill="none" stroke="{MK["o"]}" stroke-width="1.4" stroke-dasharray="6,4"/>')
        f.box(cx - 70, 116, 140, 34, 'grey', [f'inp: 입력 {16 * na}채널'], 12.5, bold0=False)
        aw = 92
        xs = [cx - aw / 2] if na == 1 else [cx - aw - 10, cx + 10]
        for ax in xs:
            if pk:
                f.add(f'<rect x="{ax + 7}" y="183" width="{aw}" height="{aw}" rx="5" fill="{C["orange"][0]}" stroke="{C["orange"][1]}" stroke-width="1.4"/>')
            f.box(ax, 190, aw, aw, col, ['16 × 16', '배열'], 12.5)
            f.arrow([(ax + aw / 2, 150), (ax + aw / 2, 188)], 'k')
            f.arrow([(ax + aw / 2, 282), (ax + aw / 2, 336)], 'k')
        f.box(cx - 100, 338, 200, 34, 'grey', [f'acc: 출력 {32 if pk else 16}채널'], 12.5, bold0=False)
        for j, t in enumerate(facts):
            f.text(cx, 396 + j * 19, t, 13 if j < 2 else 12, INK if j < 2 else GREY)
        f.text(cx - (26 if pc else 0), 470, ms, 17, INK, 'middle', True)
        if pc:
            f.text(cx + 52, 470, pc, 13.5, MK['g'], 'start', True)
        if i < 3:
            f.arrow([(x + PW + 1, 250), (x + PW + 15, 250)], 'gr', 2.2)
    f.save()


# ---------------------------------------------------------------- 5. one conv run before / after the overlaps  (5.8 - 5.19, 5.27)
def overlap():
    f = Fig('r50_hw_05_overlap', 1180, 640, 'GEMM 밖의 일을 GEMM과 겹치기: 1 × 1 conv의 group 둘')
    X0, LH = 150, 34

    def lanes(y, name, sub):
        f.text(20, y - 14, name, 15, INK, 'start', True)
        f.text(20 + len(name) * 15 + 6, y - 14, sub, 12.5, GREY, 'start')
        for k, nm in enumerate(['load 모듈', 'compute 모듈', 'store 모듈']):
            yy = y + k * (LH + 8)
            f.add(f'<rect x="{X0}" y="{yy}" width="1010" height="{LH}" fill="#f7f7f7" stroke="#dddddd" stroke-width="1"/>')
            f.text(X0 - 10, yy + LH * 0.64, nm, 12.5, INK, 'end')

    def seg(y, lane, a, b, col, t, size=11.5):
        f.box(X0 + a, y + lane * (LH + 8) + 3, b - a, LH - 6, col, [t], size, bold0=False)

    def mark(x, y, n):
        f.add(f'<circle cx="{x}" cy="{y}" r="10" fill="{MK["r"]}"/>')
        f.text(x, y + 4.5, str(n), 12.5, '#ffffff', 'middle', True)

    # ---- before: everything in a row
    y = 96
    lanes(y, '앞 (2b)', '한 group의 일이 차례로 돌고, 다음 group은 STORE가 끝난 뒤에 시작')
    for g, o in ((0, 0), (1, 500)):
        n = 'n' if g == 0 else 'n + 1'
        seg(y, 0, o, o + 86, 'blue', 'weight LOAD'); seg(y, 0, o + 88, o + 150, 'blue', '입력 LOAD')
        seg(y, 1, o + 152, o + 200, 'orange', 'reset'); seg(y, 1, o + 202, o + 330, 'green', f'GEMM {n}')
        seg(y, 1, o + 332, o + 408, 'orange', 'ALU rq 3단계'); seg(y, 2, o + 410, o + 496, 'purple', f'STORE {n}')
    f.line(X0 + 498, y - 4, X0 + 498, y + 3 * (LH + 8), 'gr', 1.2, True)
    f.text(X0 + 250, y + 3 * (LH + 8) + 12, 'group n', 12, GREY); f.text(X0 + 750, y + 3 * (LH + 8) + 12, 'group n + 1', 12, GREY)

    # ---- now: overlapped
    y = 292
    lanes(y, '지금', '같은 일이 겹쳐 돌고, compute 모듈은 GEMM만 잇달아 돈다')
    G = [(0, 150, 'n'), (152, 302, 'n + 1'), (304, 454, 'n + 2')]
    for a, b, n in G:
        seg(y, 1, a, b, 'green', f'GEMM {n} (bias, rq 포함)')
    seg(y, 0, 0, 70, 'blue', '입력'); seg(y, 0, 72, 150, 'blue', 'weight n + 1')
    seg(y, 0, 152, 222, 'blue', '입력'); seg(y, 0, 224, 302, 'blue', 'weight n + 2')
    seg(y, 0, 304, 374, 'blue', '입력')
    seg(y, 2, 152, 240, 'purple', 'STORE n'); seg(y, 2, 304, 392, 'purple', 'STORE n + 1'); seg(y, 2, 456, 544, 'purple', 'STORE n + 2')
    seg(y, 0, 456, 544, 'grey', '다음 run의 LOAD'); seg(y, 1, 546, 640, 'grey', '다음 run의 GEMM')
    f.line(X0 + 455, y - 4, X0 + 455, y + 3 * (LH + 8), 'gr', 1.2, True)
    f.text(X0 + 462, y + 3 * (LH + 8) + 12, 'run의 끝', 12, GREY, 'start')
    mark(X0 + 35, y - 2, 1); mark(X0 + 111, y - 2, 2); mark(X0 + 14, y + LH + 8, 3); mark(X0 + 140, y + LH + 8, 4)
    mark(X0 + 196, y + 2 * (LH + 8) + LH + 2, 5); mark(X0 + 500, y - 2, 6)
    f.add(f'<rect x="{X0 + 660}" y="{y}" width="350" height="{3 * LH + 16}" rx="6" fill="#ffffff" stroke="#bbbbbb" stroke-width="1"/>')
    f.text(X0 + 835, y + 34, '같은 시간에 group 둘 → 셋쯤', 13.5, INK, 'middle', True)
    f.text(X0 + 835, y + 58, 'compute 모듈이 기다리던 시간이', 12.5, INK)
    f.text(X0 + 835, y + 77, 'load / store와 겹쳐 사라졌다', 12.5, INK)
    f.text(X0 + 835, y + 102, '(시간 축은 개념도, 비례가 아님)', 11.5, GREY)

    # ---- legend
    L = [(1, '입력 LOAD를 한 블록 더 앞서 보냄 (EVTA_INP2, vtalib)', '14.24 → 13.48 ms'),
         (2, '1 × 1 conv의 weight를 GEMM 도는 동안 받음 (EVTA_WGT_PP, vtalib)', '아래 3과 합쳐'),
         (3, 'bias를 첫 GEMM이 더함: reset 바퀴 없음 (_bf)', '11.76 → 11.10 ms'),
         (4, 'requantize를 GEMM / ALU 한 번에: ALU 3단계 없음 (_rqa, _grqa)', '21.28 → 19.70 ms'),
         (5, 'STORE를 다음 group의 GEMM과 겹침 (acc ping-pong, out 두 page _opg)', '13.48 → 11.76 ms'),
         (6, 'run 끝의 STORE를 다음 run의 LOAD와 겹침 (EVTA_RUN_TAIL, vtalib)', '10.32 → 10.09 ms')]
    yl = 478
    f.text(60, yl - 8, '무엇으로 겹쳤나', 13.5, INK, 'start', True)
    f.text(870, yl - 8, 'Resnet50Tv 1장', 13.5, INK, 'start', True)
    for k, (n, t, ms) in enumerate(L):
        yy = yl + 14 + k * 24
        mark(42, yy - 4, n)
        f.text(60, yy, t, 13, INK, 'start'); f.text(870, yy, ms, 13, INK, 'start')
    f.save()


# ---------------------------------------------------------------- 6. residual add and max pool in the store DMA  (5.13, 5.22)
def store_ops():
    f = Fig('r50_hw_06_store_ops', 1180, 610, 'ALU가 하던 일을 STORE DMA로: residual 더하기, max pool')

    def chain(y, items, x=200, h=46):
        px = None
        for (w, col, ls, gap) in items:
            if px is not None:
                f.arrow([(px, y + h / 2), (x - 1, y + h / 2)], 'k')
            f.box(x, y, w, h, col, ls, 12, bold0=False)
            px = x + w
            x += w + gap
        return px

    def row(y, title, a, b, note_a, note_b, res):
        f.add(f'<rect x="16" y="{y}" width="1148" height="252" rx="8" fill="#fafafa" stroke="#bbbbbb" stroke-width="1.2"/>')
        f.text(34, y + 26, title, 15.5, INK, 'start', True)
        f.text(1146, y + 26, res, 13.5, MK['g'], 'end', True)
        f.text(34, y + 78, '앞', 14, INK, 'start', True); f.text(34, y + 96, note_a, 11.5, GREY, 'start')
        chain(y + 50, a)
        f.line(34, y + 128, 1146, y + 128, 'gr', 1, True)
        f.text(34, y + 172, '지금', 14, INK, 'start', True); f.text(34, y + 190, note_b, 11.5, GREY, 'start')
        return chain(y + 150, b)

    D, S, G, A, ST = 'grey', 'white', 'green', 'orange', 'purple'
    row(50, 'residual 더하기 (bottleneck의 마지막 1 × 1 conv)',
        [(92, D, ['DRAM', 'residual'], 22), (96, 'blue', ['load', '→ inp SRAM'], 22), (112, G, ['GEMM', '단위 행렬'], 22),
         (116, A, ['ALU', 'ADD, rq'], 22), (86, S, ['out', 'SRAM'], 22), (96, ST, ['store', '쓰기만'], 22), (86, D, ['DRAM', '출력'], 0)],
        [(112, G, ['conv GEMM', 'rq → out'], 22), (86, S, ['out', 'SRAM'], 22),
         (330, ST, ['store DMA: out을 읽으며 byte마다', 'residual을 더하고 requantize'], 22), (86, D, ['DRAM', '출력'], 0)],
        'compute 줄을 3번 지남', 'compute 줄은 conv만', '15.06 → 14.24 ms (_sr)')
    # the residual read of the store DMA
    f.box(452, 272, 150, 22, D, ['DRAM residual'], 11.5, bold0=False)
    f.arrow([(527, 272), (527, 248)], 'p')
    f.text(612, 288, 'store가 HP 포트로 직접 읽음: residual LOAD와 단위 행렬 GEMM이 없다', 12, MK['p'], 'start')

    row(318, 'max pool 3 × 3 / 2 (conv0 뒤)',
        [(112, G, ['conv0 GEMM'], 22), (86, S, ['acc', 'SRAM'], 22), (250, A, ['ALU MAX 패스 5개', '(가로 2, 세로 3), 장당 0.42 ms'], 22),
         (86, S, ['out', 'SRAM'], 22), (96, ST, ['store', '쓰기만'], 22), (86, D, ['DRAM', '출력'], 0)],
        [(112, G, ['conv0 GEMM', 'rq → out'], 22), (86, S, ['out', 'SRAM'], 22),
         (370, ST, ['store DMA: conv tile을 줄 순서로 읽으며', '가로 max 3 → 세로 max (줄 버퍼) → 1/4 크기로 씀'], 22), (86, D, ['DRAM', '출력'], 0)],
        'ALU가 tile을 5번 읽고 씀', 'ALU 패스 없음', '11.10 → 10.45 ms (_sp, 클럭 403 / 580 포함)')
    f.text(590, 590, 'max와 requantize는 둘 다 단조라 순서를 바꿔도 출력 byte가 같다. 두 경우 모두 STORE가 GEMM과 겹쳐 돈다.', 12.5, GREY)
    f.save()


# ---------------------------------------------------------------- 7. acc ping-pong and the two out pages  (5.16, 5.17)
def pages():
    f = Fig('r50_hw_07_pages', 1180, 486, 'STORE와 다음 group의 GEMM이 부딪치지 않게: out 두 page')
    PW = 566
    for i, (nm, sub) in enumerate([('앞: out 한 벌', '다음 group의 GEMM이 STORE가 읽는 자리에 쓴다 → 기다림'),
                                   ('지금: out 두 page (_opg)', 'group마다 page를 바꿔 쓴다 → STORE와 GEMM이 같이 돈다')]):
        x = 16 + i * (PW + 16)
        f.add(f'<rect x="{x}" y="50" width="{PW}" height="330" rx="8" fill="#fafafa" stroke="#bbbbbb" stroke-width="1.2"/>')
        f.text(x + PW / 2, 76, nm, 16, INK, 'middle', True)
        f.text(x + PW / 2, 97, sub, 12.5, GREY)
        f.box(x + 24, 190, 130, 60, 'green', ['GEMM', 'group n + 1'], 13)
        f.box(x + 412, 190, 130, 60, 'purple', ['STORE', 'group n'], 13)
        f.box(x + 218, 120, 130, 46, 'white', ['acc (int32)', '한 벌'], 12.5)
        f.arrow([(x + 154, 205), (x + 190, 205), (x + 190, 143), (x + 216, 143)], 'g')
        if i == 0:
            f.box(x + 218, 196, 130, 70, 'red', ['out (int8)', '한 벌', 'group n의 결과'], 12.5)
            f.arrow([(x + 348, 222), (x + 410, 222)], 'p')
            f.arrow([(x + 154, 236), (x + 216, 236)], 'r', 1.8, True)
            f.text(x + 186, 284, '쓰면 안 됨', 12, MK['r'])
            f.text(x + PW / 2, 330, 'STORE n이 끝날 때까지 GEMM n + 1이 기다린다', 13, INK)
            f.text(x + PW / 2, 352, '1장에서 STORE 기다림 약 1.6 ms', 12.5, GREY)
        else:
            f.box(x + 218, 186, 130, 46, 'purple', ['out page 0', 'group n의 결과'], 12.5)
            f.box(x + 218, 244, 130, 46, 'green', ['out page 1', 'group n + 1이 씀'], 12.5)
            f.arrow([(x + 348, 209), (x + 410, 209)], 'p')
            f.arrow([(x + 154, 236), (x + 190, 236), (x + 190, 267), (x + 216, 267)], 'g')
            f.text(x + PW / 2, 330, 'GEMM 명령의 out_page bit가 page를 고른다', 13, INK)
            f.text(x + PW / 2, 352, 'out 2 × 2,048 entry, BRAM 287 → 303개', 12.5, GREY)
    f.box(16, 396, 566, 74, 'blue', ['acc ping-pong (EVTA_ST_PP, vtalib만)', '1 × 1 conv: thread의 acc 몫을 반으로 나눠 group이 번갈아 씀', '13.48 → 12.27 ms'], 12.5)
    f.box(598, 396, 566, 74, 'blue', ['out 두 page (_opg, EVTA_OUT_PAGE)', 'acc는 통째로 쓰므로 3 × 3 conv와 layer3 · 4도 겹친다', '12.27 → 11.76 ms'], 12.5)
    f.save()


# ---------------------------------------------------------------- 8, 9. DPU B4096 GEMM and the single EVTA GEMM (evta_dpu_compare.md 2.2)
def _gemm_frame(f, wl, il, ol, tot, dsp_title, dsp_in, dsp_mid, dsp_out, facts, yo=116):
    f.box(390, 56, 340, 54, 'orange', wl, 13)
    f.box(30, 205, 250, 112, 'green', il, 13)
    f.box(850, 205, 240, 112, 'purple', ol, 13)
    f.text(560, 432 + yo, tot, 15, INK, 'middle', True)
    f.add(f'<rect x="30" y="{456 + yo}" width="520" height="190" rx="8" fill="#fafafa" stroke="#bbbbbb" stroke-width="1.2"/>')
    f.text(290, 480 + yo, dsp_title, 13.5, INK, 'middle', True)
    cols = ['green', 'green', 'orange'] if dsp_in[2].startswith('weight') else ['orange', 'orange', 'green']
    for j, t in enumerate(dsp_in):
        f.box(46, 496 + yo + j * 46, 150, 36, cols[j], [t], 12, bold0=False)
        f.arrow([(196, 514 + yo + j * 46), (218, 514 + yo + j * 46), (218, 560 + yo), (232, 560 + yo)], 'k', 1.4)
    f.box(234, 518 + yo, 168, 84, 'blue', dsp_mid, 12)
    f.arrow([(402, 560 + yo), (420, 560 + yo)], 'k', 1.4)
    f.box(422, 518 + yo, 116, 84, 'purple', dsp_out, 11.5, bold0=False)
    f.add(f'<rect x="570" y="{456 + yo}" width="520" height="190" rx="8" fill="#fafafa" stroke="#bbbbbb" stroke-width="1.2"/>')
    for j, t in enumerate(facts):
        f.text(586, 482 + yo + j * 24, t, 12.5, INK if not t.startswith('  ') else GREY, 'start')


# JO added (2026-12-17): the clocks on one time axis, 880 px = one DPU data clock period (1 / 281 MHz = 3.559 ns).
# rows: (label, period ns, colour, [text of period 0, 1, ...]); a period that does not fit is cut at the right edge
def _gemm_clocks(f, rows):
    X0, W, T = 210, 880, 1000 / 281.0
    f.text(X0, 440, '시간 →', 12, GREY, 'start')
    f.text(X0 + W, 440, 'DPU의 데이터 클럭 한 주기 3.56 ns (281 MHz)', 12, GREY, 'end')
    f.line(X0, 446, X0 + W, 446)
    for x in (X0, X0 + W):
        f.line(x, 441, x, 451)
    for j, (lab, per, col, ts) in enumerate(rows):
        y, pw = 454 + j * 40, W * per / T
        f.text(X0 - 10, y + 21, lab, 12.5, INK, 'end', True)
        for i, t in enumerate(ts):
            x, w = X0 + i * pw, min(pw, W - i * pw)
            if w <= 1:
                break
            fc, sc = C[col]
            f.add(f'<rect x="{x:.1f}" y="{y}" width="{w:.1f}" height="32" fill="{fc}" stroke="{sc}" stroke-width="1.4"/>')
            if w > 120:
                f.text(x + w / 2, y + 21, t, 12.5)


# JO changed (2026-12-17): each real 16 x 16 DSP array drawn as two 16 x 16 GEMMs side by side: the left one the DSPs,
# the right one (dashed) the second product packed into the same DSPs. rows: [(left lines, right lines), ...]
def _gemm_arrays(f, rows, plus):
    for j, (y, (ll, rl)) in enumerate(zip((158, 278), rows)):
        f.box(384, y, 176, 104, 'blue', ll, 12)
        f.add(f'<rect x="560" y="{y}" width="176" height="104" rx="6" fill="{C["orange"][0]}" stroke="{C["orange"][1]}" stroke-width="1.6" stroke-dasharray="6,4"/>')
        for i, t in enumerate(rl):
            f.text(648, y + 52 - (len(rl) - 1) * 8.1 + 4.2 + i * 16.2, t, 12, INK, 'middle', i == 0)
        f.arrow([(280, 261), (330, 261), (330, y + 52), (382, y + 52)], 'g')
        f.arrow([(737, y + 52), (790, y + 52), (790, 261)] if j == 0 else [(737, y + 52), (790, y + 52), (790, 261), (848, 261)], 'p')
    if plus:
        f.add(f'<circle cx="790" cy="261" r="13" fill="#ffffff" stroke="{MK["p"]}" stroke-width="1.6"/>')
        f.text(790, 267, '+', 18, MK['p'], 'middle', True)
        f.arrow([(803, 261), (848, 261)], 'p')
    f.arrow([(560, 110), (560, 126)], 'o')
    f.text(560, 402, '파란 칸: 실제 DSP 256개.  점선 칸: 같은 DSP의 둘째 곱(packing)', 11.5, GREY)


# JO changed (2026-12-17): DPU drawn as DSP 512 x packing 2 x two DSP clocks (was eight stacked 16 x 16 planes),
# the same shape as ours, both with the clocks on one time axis
def dpu_gemm():
    f = Fig('dpu_cmp_01_dpu_gemm', 1120, 778, 'DPU B4096의 conv 계산부: 픽셀마다 따로 도는 16 × 16 GEMM 넷 = 1,024 MAC / GEMM 클럭 562 MHz')
    f.add(f'<rect x="372" y="128" width="376" height="284" rx="8" fill="none" stroke="{MK["o"]}" stroke-width="1.4" stroke-dasharray="6,4"/>')
    f.text(560, 146, 'GEMM 클럭 562 MHz (데이터 클럭 281 MHz의 2배)', 12.5, MK['o'])
    # JO changed (2026-12-17): four independent 16 x 16 GEMMs in a column, one per pixel (no sum across them);
    # blue = a real DSP array, dashed = the second product packed into the DSPs of the box above
    for j, nm in enumerate(['픽셀 p', '픽셀 p + 1', '픽셀 p + 2', '픽셀 p + 3']):
        y, yc = 156 + j * 60, 182 + j * 60
        ls = ['16 × 16 GEMM: ' + nm, '× weight 16 × 16' if j == 0 else '× 같은 weight' + (' (위 칸과 같은 DSP)' if j % 2 else '')]
        if j % 2 == 0:
            f.box(408, y, 304, 52, 'blue', ls, 12)
        else:
            f.add(f'<rect x="408" y="{y}" width="304" height="52" rx="6" fill="{C["orange"][0]}" stroke="{C["orange"][1]}" stroke-width="1.6" stroke-dasharray="6,4"/>')
            f.text(560, y + 22, ls[0], 12, INK, 'middle', True)
            f.text(560, y + 38, ls[1], 12)
        f.arrow([(280, 261), (330, 261), (330, yc), (406, yc)], 'g')
        f.arrow([(713, yc), (790, yc), (790, 261), (848, 261)], 'p')
    f.arrow([(560, 110), (560, 126)], 'o')
    f.text(560, 404, '파란 칸: 실제 DSP 256개.  점선 칸: 같은 DSP의 둘째 곱(packing)', 11.5, GREY)
    _gemm_clocks(f, [('데이터 클럭 281 MHz', 3.5587, 'grey', ['한 주기: 픽셀 8개 × 입력 16채널이 들어오고, 8 픽셀 × 출력 16채널이 나간다']),
                     ('GEMM 클럭 562 MHz', 1.7794, 'blue', ['GEMM 클럭 1번째: 1,024 MAC (픽셀 0 – 3)',
                                                          'GEMM 클럭 2번째: 1,024 MAC (픽셀 4 – 7)'])])
    _gemm_frame(f, ['weight 16 × 16 = 256개 / 데이터 클럭', '두 배열과 두 GEMM 클럭이 같은 weight를 쓴다'],
                ['입력', '데이터 클럭마다 픽셀 8개', '× 입력 16채널 = 128개 값', '(GEMM 클럭마다 픽셀 4개분)'],
                ['출력', '데이터 클럭마다 8 픽셀', '× 출력 16채널 = 128개 합', '(픽셀끼리는 더하지 않는다)'],
                'DSP 512개 × 곱 2개(packing) = 1,024 MAC / GEMM 클럭 (562 MHz)',
                'DSP 하나 (INT8 packing WP486, 묶는 방향은 추정)',
                ['입력 a[p]', '입력 a[p + 1]', 'weight w (같이 씀)'],
                ['DSP48E2', '(a[p]·2^18 + a[p + 1]) × w', 'GEMM 클럭 562 MHz'],
                ['곱 2개', '/ GEMM 클럭', '픽셀 p와', 'p + 1'],
                ['· 1,024 MAC / GEMM 클럭 562 MHz (AMD 문서의 DSP 2배 클럭)',
                 '· 곱셈 DSP 512개(셈한 값), core 전체 DSP 562개',
                 '· 데이터 클럭으로 세면 GEMM 클럭 2번 = 픽셀 8개, 2,048 MAC',
                 '· weight 하나가 픽셀 8개에 쓰인다: weight 읽기는 256개 / 클럭',
                 '· 폭이 8보다 좁은 층은 다 못 쓴다 (7 × 7은 7 / 8)',
                 '· 공개된 것: 병렬도 PP 8 / ICP 16 / OCP 16, DSP 2배 클럭(PG338),',
                 '  packing(WP486). 배열 둘로 나눈 것과 픽셀 순서는 추정이다'])
    f.save()


def evta_gemm():
    f = Fig('dpu_cmp_02_evta_gemm', 1120, 778, 'EVTA 1개(_st03j)의 GEMM: 16 × 16 GEMM 넷 = 32 × 32, 1,024 MAC / GEMM 클럭 579.4 MHz')
    f.add(f'<rect x="372" y="128" width="376" height="284" rx="8" fill="none" stroke="{MK["o"]}" stroke-width="1.4" stroke-dasharray="6,4"/>')
    f.text(560, 146, 'GEMM 클럭 579.4 MHz (밖 403.1 MHz와 비동기)', 12.5, MK['o'])
    _gemm_arrays(f, [(['16 × 16 GEMM', '입력 블록 c', '× 출력 블록 k'], ['16 × 16 GEMM', '입력 블록 c (같은 값)', '× 출력 블록 k + 1']),
                     (['16 × 16 GEMM', '입력 블록 c + 1', '× 출력 블록 k'], ['16 × 16 GEMM', '입력 블록 c + 1 (같은 값)', '× 출력 블록 k + 1'])], True)
    _gemm_clocks(f, [('EVTA 클럭 403.1 MHz', 2.4808, 'grey', ['한 주기 2.48 ns: LOAD / STORE / ALU (GEMM과 비동기)', '']),
                     ('GEMM 클럭 579.4 MHz', 1.7259, 'blue', ['GEMM 클럭 1번째: 1,024 MAC (픽셀 n)',
                                                             'GEMM 클럭 2번째: 1,024 MAC (픽셀 n + 1)', ''])])
    _gemm_frame(f, ['weight 32 × 32 = 1,024개', '배열에 넣어 두고 픽셀을 흘린다 (weight-stationary)'],
                ['입력', '픽셀 1개 × 입력 32채널', '= 32개 값 / GEMM 클럭', '(inp 반쪽 둘: 블록 c, c + 1)'],
                ['출력 (acc에 쌓음)', '1 픽셀 × 출력 32채널', '= 32개 합 / GEMM 클럭', '(위아래 배열을 채널마다 더함)'],
                'DSP 512개 × 곱 2개(packing) = 1,024 MAC / GEMM 클럭 (579.4 MHz)',
                'DSP 하나 (DSP packing, sa_pe_pk)',
                ['weight w[k]', 'weight w[k + 1]', '입력 x (같이 씀)'],
                ['DSP48E2', '(w[k + 1]·2^19 + w[k]) × x', 'GEMM 클럭 579.4 MHz'],
                ['곱 2개', '/ GEMM 클럭', '아래 19 bit: k', '그 위: k + 1'],
                ['· 1,024 MAC / GEMM 클럭 579.4 MHz (EVTA 클럭 403.1 MHz와 비동기)',
                 '  (표의 "클럭당 2,048"은 DPU의 데이터 클럭 기준으로 맞춰 센 값)',
                 '· 실제 배열은 위아래 둘(DSP 512개). 좌우는 packing. 전체 DSP 605개',
                 '· 입력 하나가 출력 32채널에 쓰인다: 픽셀은 한 클럭에 1개',
                 '· weight는 DSP마다 다르다: 배열에 넣는 데 약 21 클럭',
                 '· 채널이 32의 배수가 아닌 곳은 다 못 쓴다 (conv0, depthwise)',
                 '· weight −128은 −127로 자른다 (packing의 bit 폭 때문)'])
    f.save()


ports(); rjoin(); progress(); gemm(); overlap(); store_ops(); pages(); dpu_gemm(); evta_gemm()
