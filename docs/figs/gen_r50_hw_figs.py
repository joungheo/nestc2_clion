#!/usr/bin/env python3
# JO added (2026-12-16): the figures of docs/resnet50_optimization.md (5.34 and the summary).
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
    rows = [  # label, ms, kind (s = software, h = hardware, b = both)
        ('torchvision 모델을 처음 돌림', 68.39, 's'), ('소프트웨어 정리', 61.73, 's'), ('RTL load / store DMA', 54.22, 'h'),
        ('GEMM 두 클럭 (B)', 41.34, 'h'), ('32 × 32 GEMM (2b)', 21.28, 'b'), ('ALU rq를 acc에도 (_rqa)', 19.70, 'b'),
        ('GRQA · STHP1 · INP2P, residual을 STORE에서 (_sr)', 14.24, 'b'), ('입력 LOAD 앞당기기, STORE ping-pong, out 두 page (_opg)', 11.76, 'b'),
        ('bias를 첫 GEMM에 (_bf), 1×1 weight 겹침', 11.10, 'b'), ('max pool을 STORE에서 (_sp), 403 / 580 MHz', 10.45, 'b'),
        ('STORE 포트 쓰기 QoS 0', 10.32, 's'), ('run 끝 STORE를 다음 run과 겹침', 10.09, 's'),
        ('conv0 입력 미리 묶기, 0인 탭, fc 짝 step', 9.84, 's'), ('STORE를 load의 두 포트로 (_st03j), HP 포트 3 → 2', 9.73, 'h')]
    col = {'s': '#2f5f98', 'h': '#c06a10', 'b': '#6d4596'}
    W, H, x0, y0, bh, gap = 1100, 60 + len(rows) * 30 + 70, 470, 64, 20, 30
    f = Fig('r50_hw_03_progress', W, H, 'Resnet50Tv 1장 시간, EVTA 1개 (2,048 MAC)')
    sc = (W - x0 - 90) / 70.0
    dx = x0 + 12.5 * sc
    f.line(dx, y0 - 8, dx, y0 + len(rows) * gap, 'r', 1.4, True)
    f.text(x0 + 21 * sc, y0 + 10 * gap + 14, '점선: DPU S 12.5 ms (B4096 1개, 2,048 MAC)', 12.5, MK['r'], 'start')
    for i, (lb, ms, k) in enumerate(rows):
        y = y0 + i * gap
        f.text(x0 - 10, y + bh * 0.72, lb, 12.5, INK, 'end')
        f.add(f'<rect x="{x0}" y="{y}" width="{ms * sc:.1f}" height="{bh}" rx="3" fill="{col[k]}"/>')
        f.add(f'<text x="{x0 + ms * sc + 6:.1f}" y="{y + bh * 0.72}" font-size="12.5" fill="{INK}" text-anchor="start" paint-order="stroke" stroke="#ffffff" stroke-width="5"'
              f' font-weight="{"bold" if i == len(rows) - 1 else "normal"}">{ms:.2f}</text>')
    yl = y0 + len(rows) * gap + 14
    f.line(x0, yl - 10, x0 + 70 * sc, yl - 10, 'gr', 1)
    for t in (0, 10, 20, 30, 40, 50, 60, 70):
        f.line(x0 + t * sc, yl - 10, x0 + t * sc, yl - 5, 'gr', 1); f.text(x0 + t * sc, yl + 8, str(t), 11.5, GREY)
    f.text(x0 + 70 * sc + 26, yl + 8, 'ms', 11.5, GREY)
    for j, (k, nm) in enumerate([('s', '소프트웨어 (컴파일러, vtalib)'), ('h', '하드웨어'), ('b', '하드웨어 + vtalib')]):
        lx = 60 + j * 250
        f.add(f'<rect x="{lx}" y="{yl + 22}" width="14" height="14" rx="3" fill="{col[k]}"/>')
        f.text(lx + 20, yl + 34, nm, 12.5, INK, 'start')
    f.save()


ports(); rjoin(); progress()
