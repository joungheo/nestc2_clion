#!/usr/bin/env python3
#### JO added (2026-12-03, docs/evta_hw_versions.md §2): README.md of a bitstream archive dir (bit/<dir>/), so the dir alone tells
#### which bitstream it is, what it changed, how it was built and how to run it.
####   - the facts (files / md5, the name read piece by piece, build_info.txt, timing, resources) are written between the
####     "bit_readme" markers and rewritten on every run;
####   - the human part (what changed, how to run, board tests, docs) is above the markers: from --what / --base / --use / --test /
####     --doc on the first run, never overwritten later (an existing README without markers keeps its text, the facts go below it).
#### usage: bit_readme.py <dir> [--title T] [--what T] [--base T] [--use T] [--test T] [--doc T] [--print]
#### Python 3.6 (board) or later; no other modules.
import argparse, glob, hashlib, os, re, sys

BEGIN = '<!-- bit_readme begin: utils/hwver/bit_readme.py가 쓴다. 고치지 말 것 -->'
END = '<!-- bit_readme end -->'

#### name pieces (docs/evta_isa_ext.md §5 "bitstream 이름 읽는 법"), checked in this order on the part after the buffer sizes
PIECES = [
    (r'(\d+)evta', lambda m: 'EVTA %s개 (vtalib `CheckLoadedBitstream`이 EVTA 수를 본다)' % m.group(1)),
    (r'sa', lambda m: 'systolic GEMM `gemm_sa` (`SYSTOLIC=1`), 실행 파일은 vtalib-zcu102-systolic 빌드 (`_sys*`, `_pcsys*`)'),
    (r'alux(\d*)', lambda m: 'ALU 확장 %s단계까지 (`ALUX=1`; vtalib `VTAHasAluExt*`)' % (m.group(1) or '1')),
    (r'amul', lambda m: 'ALU MUL immediate만 (`ALUMUL=1`; vtalib `VTAHasAluMul`, avgpool)'),
    (r'bc', lambda m: 'broadcast vector ALU 연산 II 1 (`ALUBC=1`)'),
    (r'dw', lambda m: 'depthwise 창 유닛 `sa_dw` (`DWU=1`; vtalib `VTAHasDwUnit`, `EVTA_DWU`)'),
    (r'rqa', lambda m: 'ALU가 rq 결과(int8)를 acc에도 씀 (`RQACC=1`, ALU `rq_acc`; vtalib `evtaRqAcc`, `EVTA_RQ_ACC`: conv requantize SHR / MAX / MIN을 명령 하나로; docs/evta_alu_rqacc.md)'),
    (r'p2c2', lambda m: 'GEMM 4배 `gemm_sa_mx` (`GEMM=p2c2`; vtalib `_p2c2`, `EVTA_P2C2`)'),
    (r'2clka(\d+)', lambda m: 'GEMM을 자기 클럭에서, EVTA 클럭과 비동기 (`GEMM=2clka`, `gemm_2clka` 다리, acc 읽기 지연 %s; docs/evta_gemm_2clk.md §10.1)' % m.group(1)),
    (r'opg', lambda m: 'out 버퍼 두 page (`OPG=1`: GEMM 명령 `out_page`, out 반쪽마다 2 x 2048 entry; vtalib `evtaOutPage`, `EVTA_OUT_PAGE`: 이어지는 conv group이 out page를 번갈아 써 STORE와 다음 group의 GEMM이 겹침; docs/resnet50_optimization.md §5.17)'),
    (r'bf', lambda m: 'bias를 첫 GEMM에 (`BFOLD=1`: GEMM 명령 `bias_add` / `bias_base`, sa_rmw가 acc[dst] 대신 bias 줄을 읽음; vtalib `evtaBiasFold`, `EVTA_BIAS_FOLD`: 1 x 1 conv의 bias reset GEMM을 없앰; docs/resnet50_optimization.md §5.18)'),
    (r'2clk', lambda m: 'GEMM을 EVTA 클럭 2배에서 (`GEMM=2clk`, `gemm_2clk`; docs/evta_gemm_2clk.md)'),
    (r'dma2', lambda m: 'RTL load + store DMA (`DMA=2`)'),
    (r'w2i', lambda m: 'wgt와 inp LOAD를 HP 포트 2개로 (`LOAD2P=1 INP2P=1`, HP0 + HP3, inp는 burst마다 번갈아; docs/resnet50_optimization.md §5.10)'),
    (r'w2', lambda m: 'wgt LOAD를 HP 포트 2개로 (`LOAD2P=1`, HP0 + HP3; docs/evta_gemm_2clk.md §9)'),
    #### JO added (2026-12-16): st03 / st03j
    (r'st03j', lambda m: 'STORE를 load의 두 HP 포트로, load의 SmartConnect 입력을 같이 씀 (`STALT=2`: `store_dma_altx` burst마다 HP0 / HP3 번갈아 + `sda_rjoin` 읽기 2 -> 1, HP1과 axi_smc2 없음; docs/resnet50_optimization.md §5.34)'),
    (r'st03', lambda m: 'STORE를 load의 두 HP 포트로, SmartConnect 입력은 따로 (`STALT=1`: `store_dma_altx`; docs/resnet50_optimization.md §5.33)'),
    (r'st1', lambda m: 'STORE를 자기 HP 포트로 (`STHP1=1`, axi_smc2 -> HP1 = DDR 포트 4; docs/resnet50_optimization.md §5.10)'),
    (r'sr', lambda m: 'STORE가 residual을 읽어 더함 (`STRES=1`, store_dma RES: HP1 read 채널, byte마다 shift / round / clip; vtalib `evtaStoreRes`, `EVTA_STORE_RES`: residual conv의 inp LOAD와 단위 행렬 GEMM을 없앰; docs/resnet50_optimization.md §5.13)'),
    #### JO added (2026-12-18): wc<N>
    (r'wc(\d+)', lambda m: 'weight 버퍼 반쪽마다 %s entry (`WCUT=1`: BRAM 깊이 절반, entry 주소 bit 9를 뺌; vtalib-systolic `evtaWgtCap`이 이름을 읽는다, 2026-12-18 이후 빌드만; docs/evta_resource_shrink.md §6)' % m.group(1)),
    (r'tcf', lambda m: 'SmartConnect 대신 얇은 연결 + 포트마다 512 beat 읽기 FIFO (`THINC=2`; `_wc512`와 같은 속도, LUT 약 -10k; docs/evta_resource_shrink.md §7.7-7.8)'),
    (r'cr', lambda m: 'compute를 RTL로 (`CRTL=1`: `rtl/compute_rtl.v` + `alu_lane.v`, 16-lane ALU 경로 한 벌; HLS compute 20.1k LUT -> 9.3k; docs/evta_resource_shrink.md §10)'),
    (r'fr', lambda m: 'fetch를 RTL로 (`FRTL=1`: `rtl/fetch_rtl.v`; `_cr`과 함께면 HLS 블록이 없다; docs/evta_resource_shrink.md §11)'),
    (r'tc', lambda m: 'SmartConnect 대신 얇은 연결 (`THINC=1`: `rtl/axi_thin.v` 읽기 넷을 한 채널로 + `axi_clock_converter` 둘; LUT 약 -10k; docs/evta_resource_shrink.md §7)'),
    (r'sp', lambda m: 'STORE가 conv tile을 읽어 max pool (`SPOOL=1`, store_dma POOL: 3 x 3 / 2 · 2 x 2 / 2, 가로 max 3 + 줄 버퍼 64 entry로 세로 max; vtalib `evtaStorePool`, `EVTA_STORE_POOL`: conv + pool의 ALU MAX 패스와 pool 영역 reset을 없앰; docs/resnet50_optimization.md §5.22)'),
    (r'grqa', lambda m: 'GEMM rq round 3이면 requantize한 int8을 acc에도 씀 (`GRQA=1`, sa_rmw GRQA; vtalib `evtaGemmRqAcc`, `EVTA_GEMM_RQA`: 1 x 1 conv의 epilogue 앞 ALU 패스를 없앰; docs/resnet50_optimization.md §5.10)'),
    (r'w2u', lambda m: 'w2 + compute의 uop LOAD가 보낸 GEMM을 다 기다리지 않음 (`BUILD_TAG=w2u`; docs/evta_gemm_2clk.md §9.2)'),
    (r'g(\d+)', lambda m: 'GEMM 클럭 약 %s MHz (`GFREQ=`)' % m.group(1)),
    (r'k2', lambda m: '32 x 16 GEMM: 입력 블록 둘을 한 step에 (`K2=1`; inp entry 256 bit, uop bit 61 / wgt2; vtalib `evtaK2`, `EVTA_K2`; docs/evta_gemm_2clk.md §10.8)'),
    (r'o2(pkh?)?', lambda m: '32 x 32 GEMM: 출력 블록 둘을 한 step에 (`O2=1`; acc / out 두 반쪽, uop bit 60; vtalib `evtaO2`, `EVTA_O2`; docs/evta_gemm_2clk.md §10.9)' + ('. DSP 하나에 weight 둘 (`PK=1`, 2b; weight -127..127, vtalib가 -128을 -127로 `EVTA_WCLIP`; §10.10)' if m.group(1) else '') + ('; 하드웨어가 load에서 -128을 -127로 (load_dma WCLIP, vtalib clip 없음)' if m.group(1) == 'pkh' else '')),
    (r'dw2', lambda m: 'depthwise 채널 블록 둘을 한 step에 (`DW2=1`, O2 + DWU 필요; 둘째 창 유닛이 inp 위 반쪽 / wgt2, acc 위 반쪽으로; vtalib `evtaDw2`, `EVTA_DW2`; docs/evta_gemm_32x32.md §6)'),
    (r'bn', lambda m: 'gemm_2clka request ring의 acc B 쓰기를 128-bit lane 하나로 (`G2ABN=1`; docs/evta_gemm_2clk.md §10.7)'),
    (r'dma', lambda m: 'RTL load DMA (`DMA=1`)'),
    (r'(\d+)mhz', lambda m: 'EVTA 클럭 약 %s MHz (`FREQ=` 또는 배선 뒤 MMCM 조정)' % m.group(1)),
    (r'hp(\d+)', lambda m: 'HP 포트 클럭 약 %s MHz (multi)' % m.group(1)),
    (r'rq(\d*)', lambda m: 'requantize + bias reset (`BUILD_TAG=rq`; vtalib `EVTA_REQUANT`, `EVTA_BIAS_RESET`)'
        + ('. %s번째로 다시 합성한 판' % m.group(1) if m.group(1) else '')),
    (r'bias', lambda m: 'bias reset만 (옛 판)'),
    (r'alu1', lambda m: 'ALU immediate 연산 II 1 (옛 판)'),
    (r'epr', lambda m: 'Explore post-route phys_opt (옛 판)'),
    (r'y219', lambda m: '행 Y219를 피한 배선 (옛 판)'),
    (r'prof', lambda m: '`PROFILE=1`: compute 카운터 + AXI perf monitor'),
]


def md5(p):
    h = hashlib.md5()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def read_name(base):
    """one row per name piece of vtahw_zcu102_1x16_i8w8a32_<u>_<i>_<w>_<a>_<rest>"""
    rows = []
    m = re.match(r'(vtahw_|)zcu102_1x16_i8w8a32_(\d+)_(\d+)_(\d+)_(\d+)_?(.*)$', base)
    if not m:
        return [('`%s`' % base, '이름 형식을 모름')]
    rows.append(('`%szcu102_1x16_i8w8a32`' % m.group(1), 'ZCU102, batch 1 x block 16, int8 입력 / 가중치, int32 acc'
                 + ('; `vtahw_` = 이 작업에서 합성한 판' if m.group(1) else '; etri 판')))
    sz = '_'.join(m.group(i) for i in range(2, 6))
    rows.append(('`%s`' % sz, 'uop / inp / wgt / acc 버퍼 log2 크기 (%s; vtalib `BUNDLE_SET`)'
                 % ('single' if sz == '16_16_19_18' else 'multi' if sz == '16_15_18_17' else '?')))
    if not m.group(6):
        return rows
    for p in m.group(6).split('_'):
        for rx, f in PIECES:
            mm = re.fullmatch(rx, p)
            if mm:
                rows.append(('`_%s`' % p, f(mm)))
                break
        else:
            rows.append(('`_%s`' % p, '빌드 tag (`BUILD_TAG=`) 또는 모르는 조각'))
    return rows


def timing(rpt):
    """WNS / WHS / WPWS and the clocks of a report_timing_summary file"""
    t = open(rpt, errors='replace').read()
    out = {}
    m = re.search(r'WNS\(ns\)\s+TNS\(ns\).*?\n\s*-+.*?\n\s*(\S+)\s+\S+\s+\S+\s+\S+\s+(\S+)\s+\S+\s+\S+\s+\S+\s+(\S+)', t)
    if m:
        out['WNS'], out['WHS'], out['WPWS'] = m.groups()
    clocks = []
    m = re.search(r'\| Clock Summary\n.*?\n\n(.*?)\n\n\n', t, re.S)
    if m:
        for ln in m.group(1).splitlines():
            c = ln.split()
            if len(c) >= 5 and re.fullmatch(r'[\d.]+', c[-1]) and not c[0].startswith(('Clock', '-')):
                name = c[0]
                if any(k in name for k in ('pll_clk', 'hp_pll', 'clk_pl_0')) and 'clkfbout' not in name and 'clk_in' not in name:
                    clocks.append((name, float(c[-1])))
    out['clocks'] = clocks
    return out


def util(rpt):
    t = open(rpt, errors='replace').read()
    out = []
    for key, lab in (('CLB LUTs', 'LUT'), ('CLB Registers', 'FF'), ('Block RAM Tile', 'BRAM'), ('DSPs', 'DSP')):
        m = re.search(r'^\|\s*%s\*?\s*\|\s*([\d.]+)\s*\|\s*\d+\s*\|\s*(?:\d+\s*\|\s*)?([\d.]+)\s*\|\s*([\d.]+)\s*\|' % re.escape(key), t, re.M)
        if m:
            used = float(m.group(1))
            out.append('%s %s (%s %%)' % (lab, ('%.1fk' % (used / 1000)) if used >= 10000 else m.group(1), m.group(3)))
    return ', '.join(out)


def build_info(p):
    """commit, dirty, VTA_* make variables that are set, and later lines (step / test / role / exe / note)"""
    lines = open(p, errors='replace').read().splitlines()
    commits, dirty, mk, extra = [], [], [], []
    for ln in lines:
        if ln.startswith('commit:'):
            c = ln.split()
            s = '`%s` %s %s' % (c[2], c[3], ' '.join(c[5:])[:90]) if len(c) > 5 else ln[7:].strip()
            if s not in commits:
                commits.append(s)
        elif ln.startswith('dirty:'):
            dirty.append(ln[6:].strip())
        elif re.match(r'VTA_\w+=', ln):
            k, v = ln.split('=', 1)
            if v not in ('', '0') and k not in ('VTA_SA_RTL',):
                mk.append('%s=%s' % (k, v))
        elif re.match(r'(step|test|role|exe|note|board)\b', ln):
            extra.append(ln)
    return commits, sorted(set(dirty)), mk, extra


def facts(d):
    out = [BEGIN, '', '## 기계가 모은 사실 (`utils/hwver/bit_readme.py`)', '']
    files = sorted(os.listdir(d))
    bins = [f for f in files if f.endswith('.bin')]
    out += ['**파일**', '', '| 파일 | 크기<br>MB | md5 |', '|---|---|---|']
    for f in files:
        p = os.path.join(d, f)
        if os.path.isfile(p) and f != 'README.md':
            big = f.endswith(('.bin', '.bit'))
            out.append('| `%s` | %.1f | %s |' % (f, os.path.getsize(p) / 1e6, md5(p)[:8] if big else ''))
    for b in bins:
        stem = b[:-4]
        miss = [e for e in ('.bit', '.hwh') if not any(x.endswith(e) for x in files)]
        if miss:
            out.append('')
            out.append('- 없는 것: %s (fpga_manager는 `.bin`만 쓴다; PYNQ Overlay / 다시 보기에는 `.bit` + `.hwh`가 필요)' % ', '.join(miss))
        fw = '/lib/firmware/' + b
        if os.path.exists(fw):
            out.append('- `%s`: %s' % (fw, 'md5 같음' if md5(fw) == md5(os.path.join(d, b)) else '**md5 다름**'))
        out += ['', '**이름 풀이** `%s`' % b, '', '| 조각 | 뜻 |', '|---|---|']
        out += ['| %s | %s |' % r for r in read_name(stem)]
    infos = [f for f in files if f.endswith('build_info.txt')]
    for f in infos:
        commits, dirty, mk, extra = build_info(os.path.join(d, f))
        out += ['', '**빌드 기록** `%s`' % f, '']
        out += ['- 소스 commit: %s' % c for c in commits]
        if dirty:
            out.append('- 커밋 안 된 변경: %s (diff는 `*.diff`)' % '; '.join(dirty))
        if mk:
            out.append('- make 변수: `%s`' % ' '.join(mk))
        out += ['- %s' % e for e in extra]
    if not infos:
        out += ['', '- `build_info.txt` 없음 (2026-11-27 전 판; 소스는 날짜와 docs/evta_hw_versions.md, evta_isa_ext.md §5로 찾는다)']
    for f in files:
        if f.endswith('timing.rpt'):
            t = timing(os.path.join(d, f))
            ck = ', '.join('%s %.1f MHz' % c for c in t['clocks'])
            out.append('- 타이밍 `%s`: WNS %s, WHS %s, WPWS %s ns%s' % (f, t.get('WNS', '?'), t.get('WHS', '?'), t.get('WPWS', '?'),
                                                                   ('; ' + ck) if ck else ''))
        elif re.search(r'util(ization)?\.rpt$', f):
            out.append('- 자원 `%s`: %s' % (f, util(os.path.join(d, f))))
    out += ['', END, '']
    return '\n'.join(out)


def human(d, a):
    bins = [f for f in sorted(os.listdir(d)) if f.endswith('.bin')]
    title = a.title or (bins[0][:-4] if bins else os.path.basename(os.path.normpath(d)))
    todo = '(적을 것)'
    return '\n'.join([
        '# %s' % title, '',
        '- **바뀐 것:** %s' % (a.what or todo),
        '- **이전 판:** %s' % (a.base or todo),
        '- **쓰는 법:** %s' % (a.use or 'vtabundles_xcmpl `BIN=<.bin> hw*/script/run_prof.sh -s _pcsys* ...` (`/lib/firmware`에 있어야 한다)'),
        '- **보드 확인:** %s' % (a.test or todo),
        '- **자세히:** %s' % (a.doc or 'nest-compiler docs/evta_hw_versions.md'), '', ''])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dir')
    for k in ('title', 'what', 'base', 'use', 'test', 'doc'):
        ap.add_argument('--' + k)
    ap.add_argument('--print', action='store_true', help='print, do not write')
    a = ap.parse_args()
    rd = os.path.join(a.dir, 'README.md')
    old = open(rd).read() if os.path.exists(rd) else None
    f = facts(a.dir)
    if old is None:
        new = human(a.dir, a) + f
    elif BEGIN in old and END in old:
        new = old[:old.index(BEGIN)] + f + old[old.index(END) + len(END) + 1:]
    else:
        new = old.rstrip('\n') + '\n\n' + f
    if a.print:
        sys.stdout.write(new)
    else:
        open(rd, 'w').write(new)
        print('wrote %s' % rd)


if __name__ == '__main__':
    main()
