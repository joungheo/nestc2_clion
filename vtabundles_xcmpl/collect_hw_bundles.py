#!/usr/bin/env python3
"""Collect every vta/bundles bundle into hw/<Dir> for the ZCU102 EVTA build (copy only, no compile).

Bundle sources/data are taken from the simulator build (Debug2_remote/vta/bundles/<Dir>, produced by
vtabundles_xcmpl/build_sim_bundles.sh) and from the source tree (vta/bundles/<Dir>); the build dir wins
when both have a file, except sources add_executable names from the source dir (as NEST-C compiles them). Files already in hw/<Dir> (executables, *_prof, logs, output.bin) are kept;
copied files overwrite older copies.

Compiling is done by CMake in this directory (CMakeLists.txt; vtalib is built once per build dir):
  cd build && make -j2 hw_bundles          (profiling: build_prof, -DNESTC_EVTA_PROFILE=ON)

Output: hw/<Dir>/ data + sources, and hw/script/run_all.sh (sudo) which reloads the bitstream,
runs each bundle and compares with the golden where the CMake test does (USE_DIFF).
#### JO changed (2026-10-27): run_all.sh / run_prof.sh are in <hw dir>/script/, the only part of a hw dir in git
#### (bundle dirs and run outputs stay in the hw dir itself).

usage: ./collect_hw_bundles.py [--set multievtax2|multievtax4] [Dir ...]

#### JO added: --set picks a bundle set (source dir, hw dir, bitstream). The default "single" is vta/bundles ->
#### hw/ for zcu102_1x16_*_16_16_19_18 (one executable per Dir). "multievtax2" is vta/multievtax2_bundles ->
#### hw_multievtax2/ for the 2-EVTA bitstream; every executable a test runs gets a run line, and hw/run_prof.sh
#### is copied there. Build those with a build dir configured with -DBUNDLE_SET=multievtax2.
#### JO added (2026-10-26): EXTRA dirs are not in the NEST-C bundle sets; their generator script makes them here
#### (MultiEVTAConv4Test from hw/Conv4Test, so collect the single set first) and they get a run line too.
#### JO added (2026-10-26): MultiEVTAResConv10Test from hw/ResConv10Test (same generator).
"""
import filecmp, os, re, shlex, shutil, subprocess, sys

#### JO changed: this script now lives in nest-compiler/vtabundles_xcmpl -> NEST-C root is the parent dir
# R = '/home/xilinx/JO/npuprg/nestc2_clion/nest-compiler'
HERE = os.path.dirname(os.path.abspath(__file__))
R = os.path.dirname(HERE)
BOARD_R = os.environ.get('NESTC_BOARD_ROOT', '/home/xilinx/JO/npuprg/nestc2_clion/nest-compiler')
#### JO changed: per-set source/hw dirs and bitstream (see --set above)
# SRC = f'{R}/vta/bundles'
# BLD = f'{R}/Debug2_remote/vta/bundles'
# HW = f'{HERE}/hw'
SETS = {  # name: (bundle dir under the NEST-C root, hw dir here, bitstream in /lib/firmware, all test executables)
    #### JO changed (2026-10-26): the Y219 build of vta-hw-zcu102-single (same results as the etri bitstream,
    #### EVTA time 1-21 % shorter); the etri one stays usable with BIN=zcu102_1x16_i8w8a32_16_16_19_18.bin
    # 'single': ('vta/bundles', 'hw', 'zcu102_1x16_i8w8a32_16_16_19_18.bin', False),
    #### JO changed (2026-10-28): 380 MHz HLS GEMM, HP ports on 333 MHz (vta-hw-zcu102-systolic without SYSTOLIC=1)
    # 'single': ('vta/bundles', 'hw', 'vtahw_single_y219.bin', False),
    'single': ('vta/bundles', 'hw', 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_380mhz.bin', False),
    #### JO changed (2026-10-26): the lab board's Y219 build of vta-hw-zcu102-multi2 (etri bitstream: stuck cells)
    # 'multievtax2': ('vta/multievtax2_bundles', 'hw_multievtax2', 'zcu102_2_1x16_i8w8a32_16_15_18_17.bin', True),
    #### JO changed (2026-10-28): 380 MHz, HP ports on 333 MHz (vta-hw-zcu102-multi4 with NUM_EVTA=2; the
    #### ..._2evta_380mhz.bin of 2026-10-27 has the HP ports on 380 MHz, out of spec)
    # 'multievtax2': ('vta/multievtax2_bundles', 'hw_multievtax2', 'vtahw_multi2_y219.bin', True),
    'multievtax2': ('vta/multievtax2_bundles', 'hw_multievtax2', 'vtahw_zcu102_1x16_i8w8a32_16_15_18_17_2evta_380mhz_hp333.bin', True),
    #### JO added: 4 EVTAs (vta-hw-zcu102-multi4 on the lab board: the Y219 build, /lib/firmware/vtahw_multi4_y219.bin)
    #### JO changed (2026-10-28): 380 MHz, HP ports on 333 MHz (bit/evta_multi4_phaseA_261027)
    # 'multievtax4': ('vta/multievta_bundles', 'hw_multievtax4', 'vtahw_multi4_y219.bin', True),
    'multievtax4': ('vta/multievta_bundles', 'hw_multievtax4', 'vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_380mhz.bin', True),
}
#### JO added (2026-11-04): run_all.sh --help (with BIN / SYS_BIN of the file) and the header at the start of a run (bininfo.sh)
RUN_ALL_HELP = r'''#### JO added (2026-11-04): --help; the output starts with the bitstream and its features (../bininfo.sh)
case " $* " in *" -h "*|*" --help "*) echo "usage: sudo $0 [-t <threads>] [Dir ...]   (in hw*/script/; no Dir = every run line; Dir names are case-sensitive)"
  echo "  Reloads BIN (below; BIN=<file in /lib/firmware> in the environment wins) before each run line, runs the executable,"
  echo "  compares output.bin with the golden -> result/results.txt. HLS vtalib executables (build${PWD##*/hw}/)."
  echo "  Timing runs and the systolic bitstream (SYS_BIN): script/run_prof.sh --help"
  for v in BIN SYS_BIN; do d=$(sed -n 's/^'$v'=\${'$v':-\(.*\)}$/\1/p; s/^'$v'=\([^$].*\)$/\1/p' script/run_all.sh)
    [ -n "$d" ] && echo "  $v of script/run_all.sh: $d$([ -f /lib/firmware/$d ] || echo '  (not in /lib/firmware)')"; done
  [ -n "${BIN:-}" ] && echo "  BIN= in the environment: $BIN (used instead)"
  exit 0;; esac
[ -n "${BIN:-}" ] && BSRC="BIN= in the environment" || BSRC="BIN of $0"
'''
#### JO added (2026-11-10): -t <threads>; -s / -n / -l / -r point to run_prof.sh; a Dir that is not a run line stops before
#### any run (it ran nothing and said nothing) with the run lines that match it ignoring case
RUN_ALL_ARGS = r'''#### JO added (2026-11-10): -t <threads> = OMP_NUM_THREADS; other options (-s ...) belong to run_prof.sh; a Dir that is not a
#### run line stops before any run (it ran nothing and said nothing) and names the run lines that match it ignoring case
DIRS=()
while [ $# -gt 0 ]; do
  case $1 in
    -t) [ $# -ge 2 ] || { echo "-t needs a value"; exit 1; }; export OMP_NUM_THREADS=$2; shift 2;;
    -s|-n|-l|-r) echo "$1: an option of script/run_prof.sh (timing / systolic runs), e.g. sudo $(dirname $0)/run_prof.sh -s _systimed -t 4 DeiTTest"; exit 1;;
    -*) echo "unknown option $1 (run_all.sh takes -t <threads> and Dirs; see --help)"; exit 1;;
    *) DIRS+=("$1"); shift;;
  esac
done
ALLD=$(sed -n "s/^run \([^ ]*\) .*/\1/p" script/run_all.sh | uniq)
BAD=0
for D in "${DIRS[@]}"; do
  echo "$ALLD" | grep -qx -- "$D" && continue
  BAD=1; m=$(echo "$ALLD" | grep -ix -- "$D"); [ -n "$m" ] || m=$(echo "$ALLD" | grep -i -- "$D" | tr '\n' ' ')
  echo "$D: not a run line of script/run_all.sh${m:+ (did you mean: $m)}"
done
[ $BAD = 0 ] || exit 1
'''
RUN_ALL_HDR = r'''#### JO added (2026-11-04): what this run is, at the start of the output and of result/results.txt
. ../bininfo.sh
{ echo "== run_all.sh ${PWD##*/} $(date '+%F %T')"; echo "  bitstream from $BSRC"; bin_info $BIN
  echo "  OMP_NUM_THREADS: $OMP_NUM_THREADS   Dirs: ${ONLY:-every run line}"; } | tee -a result/results.txt; echo
'''
#### JO added (2026-10-28): systolic GEMM bitstream per set, for the _sys* executables (built with
#### -DVTALIB=<vtalib-zcu102-systolic>); run_all.sh gets SYS_BIN=, read by run_prof.sh -s _sys*
#### JO changed (2026-11-03): single -> the ALU imm II = 1 build (docs/evta_runtime_compare.md 7.15); was ..._sa_400mhz.bin
#### JO changed (2026-11-04): the requantize builds (docs/evta_isa_ext.md); were ..._sa_400mhz_alu1_epr.bin / ..._4evta_sa_400mhz.bin
#### JO added (2026-11-06): the earlier SYS_BIN lines (and their #### notes) that were kept by hand in the run_all.sh
#### files, here so run_all.sh is exactly what this script writes:
####   hw/script/run_all.sh:
####     JO changed (2026-11-04): SYS_BIN = the bias reset systolic bitstream (bit/evta_sys_bias_400MHz_pass_261104)
####     SYS_BIN=${SYS_BIN:-vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_400mhz_alu1_epr.bin}
####     JO changed (2026-11-04): SYS_BIN = the requantize build (bit/evta_sys_rq_400MHz_pass_261104, docs/evta_isa_ext.md)
####     SYS_BIN=${SYS_BIN:-vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_400mhz_bias.bin}
####   hw_multievtax4/script/run_all.sh:
####     JO changed (2026-11-04): SYS_BIN = the ALU imm II 1 systolic bitstream (bit/evta_multi4_alu1_400MHz_pass_261104)
####     SYS_BIN=${SYS_BIN:-vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_400mhz.bin}
####     JO changed (2026-11-04): SYS_BIN = the bias reset build (bit/evta_multi4_bias_400MHz_pass_261104)
####     SYS_BIN=${SYS_BIN:-vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_400mhz_alu1.bin}
####     JO changed (2026-11-04): SYS_BIN = the requantize build at 395.8 MHz (bit/evta_multi4_rq_396MHz_pass_261104; 400 MHz missed by 7 ps)
####     SYS_BIN=${SYS_BIN:-vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_400mhz_bias.bin}
####     SYS_BIN=${SYS_BIN:-vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_396mhz_rq.bin}
####     JO changed (2026-11-04): SYS_BIN = the requantize build at 400 MHz (bit/evta_multi4_rq_400MHz_pass_261104; placer ExtraNetDelay_high)
####   JO changed (2026-11-22): single = the ALU extension 3 build (docs/evta_isa_ext.md 5.1-5.3), was ..._sa_400mhz_rq.bin
####     (fd1a93b set it in hw/script/run_all.sh by hand only, so the next collect wrote the old one back)
SYS_BINS = {
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_400mhz_rq.bin',
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_alux3_400mhz_rq.bin',
    #### JO changed (2026-12-06): single = the 2-clock baseline B (EVTA 403 / GEMM 580 MHz, RTL DMA, wgt over 2 HP ports;
    #### docs/evta_gemm_2clk.md 10.1, 10.4). No ALU extension 3: DeiT's softmax / layer norm run on the CPU there (75.5 ms);
    #### DeiT with them on the EVTA: BIN=..._sa_alux3_dma2_400mhz_rq.bin
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clka9_dma2_w2_403mhz_g580_rq.bin',
    #### JO changed (2026-12-11): the current defaults (they had been set in run_all.sh by hand since 12-07): single = 2b + rq_acc +
    #### GEMM rq into acc + store on HP1 + inp over two HP ports (gsi, 395.6 / 568.8 MHz; docs/resnet50_optimization.md §5.10)
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_dma2_w2i_st1_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-12-11): + the residual add in the store (STRES, "_sr", 390.0 / 560.5 MHz; docs/resnet50_optimization.md §5.13)
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_dma2_w2i_st1_sr_390mhz_g560_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-12-12): + two out pages (OPG, "_opg", 378.2 / 543.8 MHz; docs/resnet50_optimization.md §5.17)
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_378mhz_g544_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-12-12): the same netlist placed with AltSpreadLogic_high (396.2 / 569.5 MHz; docs/resnet50_optimization.md §5.17)
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-12-12): + the bias in the first GEMM (BFOLD, "_bf", 392.5 / 564.3 MHz; docs/resnet50_optimization.md §5.18)
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_392mhz_g564_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-12-13): + the max pool in the store (SPOOL, "_sp"), placed incrementally from _bf: 403.1 / 579.4 MHz
    #### (docs/resnet50_optimization.md §5.22)
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-12-16): the store over the load's two HP ports (STALT=2, "_st03j"; docs/resnet50_optimization.md §5.34)
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-12-18): the weight buffer 2 x 512 entries (WCUT=1, "_wc512"; docs/evta_resource_shrink.md 6)
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_wc512_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-12-18): + the thin connection with read FIFOs instead of the SmartConnects (THINC=2, "_tcf"; docs/evta_resource_shrink.md 7)
    #'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_wc512_tcf_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-12-19): + compute and fetch in RTL (CRTL=1 FRTL=1, "_cr_fr"; docs/evta_resource_shrink.md 10-11)
    'single': 'vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin',
    #### JO changed (2026-11-24): multi4 = the ALU MUL immediate build, HP ports 321.7 MHz (docs/evta_isa_ext.md 5)
    #'multievtax4': 'vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_400mhz_rq.bin',
    #### JO changed (2026-11-26): + the depthwise window unit (_dw, HP 304.3 MHz; docs/evta_dw_unit.md 9)
    #'multievtax4': 'vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_400mhz_hp322_rq.bin',
    #### JO changed (2026-12-02): + RTL load / store (_dma2, 395.8 MHz, HP 333 MHz; docs/evta_dma.md 8)
    #'multievtax4': 'vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_400mhz_hp304_rq.bin',
    #'multievtax4': 'vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_dma2_396mhz_hp333_rq.bin',
    #### JO changed (2026-12-11): multi4 = g2b + rq_acc at EVTA 350 / GEMM 525 / HP 333 MHz (docs/evta_alu_rqacc.md; set by hand
    #### in hw_multievtax4/script/run_all.sh on 12-10)
    'multievtax4': 'vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_rqa_2clka9_dma2_350mhz_g525_bn_hp333_rq.bin',
}
#### JO added: per set, dirs made by a script here: (dir, executable, arguments, golden, generator command)
#### JO changed (2026-10-26): + the hw/ dir the generator copies from (ResConv10Test: the fastest conv shape)
CONV4_GEN = 'hw_multievtax4/MultiEVTAConv4TestSrc/make_multi4conv4.py'
# EXTRA = {
#     'multievtax2': [('MultiEVTAConv4Test', 'multi4conv4Bundle', '3 100', 'vtaConv4TestGolden.bin', CONV4_GEN)],
#     'multievtax4': [('MultiEVTAConv4Test', 'multi4conv4Bundle', '15 100', 'vtaConv4TestGolden.bin', CONV4_GEN)],
# }
EXTRA = {
    'multievtax2': [('MultiEVTAConv4Test', 'multi4conv4Bundle', '3 100', 'vtaConv4TestGolden.bin', CONV4_GEN, 'Conv4Test'),
                    ('MultiEVTAResConv10Test', 'multi4resconv10Bundle', '3 100', 'vtaResConv10TestGolden.bin', CONV4_GEN,
                     'ResConv10Test')],
    'multievtax4': [('MultiEVTAConv4Test', 'multi4conv4Bundle', '15 100', 'vtaConv4TestGolden.bin', CONV4_GEN, 'Conv4Test'),
                    ('MultiEVTAResConv10Test', 'multi4resconv10Bundle', '15 100', 'vtaResConv10TestGolden.bin', CONV4_GEN,
                     'ResConv10Test')],
}
SET = 'single'
if sys.argv[1:2] == ['--set']:
    SET = sys.argv[2]
    del sys.argv[1:3]
SRC = f'{R}/{SETS[SET][0]}'
BLD = f'{R}/Debug2_remote/{SETS[SET][0]}'
HW = f'{HERE}/{SETS[SET][1]}'
SCRIPT = f'{HW}/script'   #### JO added (2026-10-27): run_all.sh, run_prof.sh (in git)
RESULT = f'{HW}/result'   #### JO added (2026-10-27): results.txt, *_summary.txt, collect_report.txt (not in git)
BIN = SETS[SET][2]
ALL_EXES = SETS[SET][3]
SKIP = {'BinaryNet', 'BiRealNet', 'Resnet18RelayEVTAPartitionTest'}   # BNN / Relay(TVM)
DATA_EXT = ('.cpp', '.h', '.bin', '.o')


def copy(src, out):
    """Copy into dir out only if the content differs, with a fresh mtime so make rebuilds."""
    dst = f'{out}/{os.path.basename(src)}'
    if os.path.exists(dst) and filecmp.cmp(src, dst, shallow=False):
        return 0
    shutil.copy(src, dst)
    return 1


def parse(d):
    s = re.sub(r'#.*', '', open(f'{SRC}/{d}/CMakeLists.txt').read())
    #### JO changed: keep the first add_executable of a name (the generation branch); later ones are the
    #### precompiled-download (AWS) branch, e.g. Resnet18PartitionTest still lists p0.o there
    # exes = {n: srcs.split() for n, srcs in re.findall(r'add_executable\(\s*(\S+)\s+([^)]*)\)', s)}
    exes = {}
    for n, srcs in re.findall(r'add_executable\(\s*(\S+)\s+([^)]*)\)', s):
        exes.setdefault(n, srcs.split())
    tests = {}
    for t in re.findall(r'add_nestc_test\(([^)]*)\)', s):
        a = t.split()
        name = a[a.index('NAME') + 1]
        params = a[a.index('PARAMS') + 1] if 'PARAMS' in a else ''
        golden = a[a.index('DIFF_TARGET') + 1] if 'DIFF_TARGET' in a else ''
        tests[name] = (params, golden)
    return exes, tests


def resolve(p, d):
    """Map a CMake path to (kind, value): 'local' file name in hw/<d> or an absolute path."""
    #### JO changed (2026-11-22): run lines with the board's tree (BOARD_R) also when collected on the PC (they run on the board)
    p = p.replace('${GLOW_SOURCE_DIR}', f'{BOARD_R}/glow').replace('${NESTC_ROOT_DIR}', BOARD_R)
    for pre in ('${CMAKE_CURRENT_BINARY_DIR}/', '${CMAKE_CURRENT_SOURCE_DIR}/'):
        if p.startswith(pre):
            return os.path.basename(p)
    return p


def main():
    #### JO changed: EXTRA dirs are handled below, not parsed from SRC
    # dirs = sys.argv[1:] or sorted(x for x in os.listdir(SRC)
    #                               if os.path.isfile(f'{SRC}/{x}/CMakeLists.txt') and x not in SKIP)
    extra = [x for x in EXTRA.get(SET, []) if not sys.argv[1:] or x[0] in sys.argv[1:]]
    dirs = [x for x in sys.argv[1:] if x not in {e[0] for e in EXTRA.get(SET, [])}] if sys.argv[1:] else \
        sorted(x for x in os.listdir(SRC) if os.path.isfile(f'{SRC}/{x}/CMakeLists.txt') and x not in SKIP)
    dirs_all = dirs + [e[0] for e in extra]
    runs, report = [], []
    for d in dirs:
        exes, tests = parse(d)
        # the bundle executable is the one a test runs (skips the *Profiling variants)
        cand = [n for n in exes if n in tests] or list(exes)
        if not cand:
            continue
        #### JO changed: multi-EVTA sets run every test executable of a Dir (e.g. threaded + single-thread)
        # exe = cand[0]
        sel = cand if ALL_EXES else cand[:1]
        exe = sel[0]
        out = f'{HW}/{d}'
        os.makedirs(out, exist_ok=True)
        # Sources add_executable takes from the source dir come from there, as in the NEST-C build: e.g.
        # Resnet18PartitionTest/main.cpp (1 command handle) vs the generated one in the build dir
        # (4 handles x 64 MB CMA > the board's 128 MB). Everything else: the build dir wins.
        # src_owned = {s for s in exes[exe] if not s.startswith('${') and os.path.isfile(f'{SRC}/{d}/{s}')}
        src_owned = {s for e in sel for s in exes[e] if not s.startswith('${') and os.path.isfile(f'{SRC}/{d}/{s}')}
        pick = {}   # file name -> source path; decided first so each file is copied once
        for base in (f'{SRC}/{d}', f'{BLD}/{d}'):
            if os.path.isdir(base):
                for f in os.listdir(base):
                    if base.startswith(BLD) and f in src_owned:
                        continue
                    if f.endswith(DATA_EXT) and os.path.isfile(f'{base}/{f}'):
                        pick[f] = f'{base}/{f}'
        n = sum(copy(p, out) for p in pick.values())
        #### JO changed: check/report every selected executable
        for exe in sel:
            missing = [os.path.basename(s) for s in exes[exe] if not os.path.exists(f'{out}/{os.path.basename(s)}')]
            if missing:
                report.append(f'{d:30s} MISSING {", ".join(missing)}  (run vtabundles_xcmpl/build_sim_bundles.sh {exe})')
            else:
                report.append(f'{d:30s} OK   {n:3d} updated  {exe}')
                params, golden = tests.get(exe, ('', ''))
                runs.append((d, exe, resolve(params, d) if params else '', resolve(golden, d) if golden else ''))
            print(report[-1], flush=True)
    #### JO added: EXTRA dirs: run the generator, then a run line like the others
    # for d, exe, args, golden, gen in extra:
    #     r = subprocess.run([sys.executable, f'{HERE}/{gen}', f'{HERE}/hw/Conv4Test', f'{HW}/{d}'],
    for d, exe, args, golden, gen, gsrc in extra:
        r = subprocess.run([sys.executable, f'{HERE}/{gen}', f'{HERE}/hw/{gsrc}', f'{HW}/{d}'],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
        if r.returncode:
            report.append(f'{d:30s} MISSING (generator {gen} failed: {r.stdout.strip().splitlines()[-1:]})')
        else:
            report.append(f'{d:30s} OK   generated   {exe}')
            runs.append((d, exe, args, golden))
        print(report[-1], flush=True)

    #### JO added: with Dir arguments, keep the run lines of the other dirs already in run_all.sh
    #### (it used to be rewritten with only the given dirs)
    #### JO changed: keyed by "Dir exe" (a multi-EVTA Dir can have several executables)
    # lines = {d: f'run {d} {exe} {shlex.quote(inp)} {shlex.quote(gold)}' for d, exe, inp, gold in runs}
    lines = {f'{d} {exe}': f'run {d} {exe} {shlex.quote(inp)} {shlex.quote(gold)}' for d, exe, inp, gold in runs}
    #### JO changed (2026-10-27): {HW}/run_all.sh -> {SCRIPT}/run_all.sh
    if sys.argv[1:] and os.path.isfile(f'{SCRIPT}/run_all.sh'):
        for l in open(f'{SCRIPT}/run_all.sh').read().split('\n'):
            m = re.match(r'run (\S+) (\S+) ', l)
            if m and m.group(1) not in dirs_all:
                lines[f'{m.group(1)} {m.group(2)}'] = l
    #### JO added (2026-12-11): the SYS_BIN block of an existing run_all.sh (the lines between BIN= and the OMP_NUM_THREADS export:
    #### the SYS_BIN line and the #### / #SYS_BIN history above it) is kept as it is. SYS_BIN was changed by hand in run_all.sh
    #### (12-07 .. 12-11) while SYS_BINS below kept the 12-06 one, so a collect (bundles regenerated on 12-11) silently set the
    #### single default back to the 2-clock baseline B. SYS_BINS is only the value for a new run_all.sh; a different one is reported.
    sys_block = None
    if os.path.isfile(f'{SCRIPT}/run_all.sh'):
        old = open(f'{SCRIPT}/run_all.sh').read().split('\n')
        b = next((i for i, l in enumerate(old) if l.startswith('BIN=${BIN:-')), None)
        e = next((i for i, l in enumerate(old) if l.startswith('export OMP_NUM_THREADS=')), None)
        if b is not None and e is not None and b < e and any(l.startswith('SYS_BIN=') for l in old[b + 1:e]):
            sys_block = '\n'.join(old[b + 1:e]) + '\n'
            cur = [l for l in old[b + 1:e] if l.startswith('SYS_BIN=')][-1]
            if SET in SYS_BINS and SYS_BINS[SET] not in cur:
                print(f'note: kept {cur} of {SCRIPT}/run_all.sh (SYS_BINS has {SYS_BINS[SET]})')
    os.makedirs(SCRIPT, exist_ok=True)
    with open(f'{SCRIPT}/run_all.sh', 'w') as f:
        f.write('#!/bin/bash\n# Run all ZCU102 bundles (generated by collect_hw_bundles.py). usage: sudo ./run_all.sh [Dir ...]\n'
                #### JO changed: BIN can be overridden, e.g. sudo BIN=evta_zcu102_1evta.bin ./run_all.sh
                #### JO changed (2026-10-27): in <hw dir>/script/, runs in the hw dir
                # f'set -u\ncd "$(dirname "$0")"\nBIN=${{BIN:-{BIN}}}\n'
                #### JO changed (2026-11-04): + --help and where BIN came from (printed at the start)
                # f'set -u\ncd "$(dirname "$0")/.."\nBIN=${{BIN:-{BIN}}}\n'
                'set -u\ncd "$(dirname "$0")/.."\n' + RUN_ALL_HELP + f'BIN=${{BIN:-{BIN}}}\n'
                #### JO added (2026-10-28): systolic bitstream for run_prof.sh -s _sys*
                + (sys_block if sys_block is not None else
                   f'SYS_BIN=${{SYS_BIN:-{SYS_BINS[SET]}}}\n' if SET in SYS_BINS else '') +
                #### JO added (2026-10-31): OpenMP threads of the CPU ops, 1 by default for every set (as run_prof.sh -t)
                'export OMP_NUM_THREADS=${OMP_NUM_THREADS:-1}\n'
                #### JO added (2026-11-10): options and the Dir check (RUN_ALL_ARGS)
                + RUN_ALL_ARGS +
                '[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }\n'
                #### JO added (2026-10-26): one EVTA run at a time on the board (each run reloads the PL; two runs
                #### swap bitstreams under each other -> SError / bus errors); run_prof.sh takes the same lock
                'exec 9>/tmp/evta_run.lock; flock -n 9 || { echo "another EVTA run is active (/tmp/evta_run.lock)"; exit 1; }\n'
                #### JO changed (2026-10-27): results.txt in result/
                # 'ONLY="$*"\n: > results.txt\n'
                #### JO changed (2026-10-27): + trace/ for the sds_trace_data.dat libcma.so writes at exit
                # 'ONLY="$*"\nmkdir -p result; : > result/results.txt\n'
                # 'ONLY="$*"\nmkdir -p result trace; : > result/results.txt\n'
                #### JO changed (2026-11-10): the Dirs without the options
                'ONLY="${DIRS[*]}"\nmkdir -p result trace; : > result/results.txt\n'
                #### JO added (2026-11-04): header (../bininfo.sh)
                + RUN_ALL_HDR +
                #### JO changed: multi-EVTA sets have several executables per Dir -> one log/rc per executable
                f'LOG() {{ echo {"$1.log" if ALL_EXES else "run.log"}; }}  # log name for executable $1\n'
                'run() {  # dir exe input golden\n'
                '  [ -n "$ONLY" ] && [[ " $ONLY " != *" $1 "* ]] && return\n'
                '  echo "================ $1 ($2)"\n'
                #### JO changed (2026-11-01): record the loaded bitstream (vtalib pynq_driver.cc checks the EVTA count)
                # '  echo 0 > /sys/class/fpga_manager/fpga0/flags; echo $BIN > /sys/class/fpga_manager/fpga0/firmware\n'
                '  echo 0 > /sys/class/fpga_manager/fpga0/flags\n'
                '  if for i in $(seq 24); do echo $BIN > /sys/class/fpga_manager/fpga0/firmware 2>/dev/null && break; [ $i = 1 ] && ( mkdir -p /tmp/xlnk_trace && cd /tmp/xlnk_trace && python3 -c "from pynq import Xlnk; Xlnk().xlnk_reset()" 2>/dev/null ); sleep 5; false; done; then echo $BIN > /tmp/evta_bitstream\n'
                '  else echo "FAILED $BIN" > /tmp/evta_bitstream; echo "bitstream $BIN: load failed"; fi\n'
                #### JO changed (2026-10-27): in trace/ (libcma.so writes sds_trace_data.dat to the working dir)
                # '  python3 -c "from pynq import Xlnk; Xlnk().xlnk_reset()" 2>/dev/null\n'
                '  ( cd trace && python3 -c "from pynq import Xlnk; Xlnk().xlnk_reset()" 2>/dev/null )\n'
                '  ( cd $1 && rm -f output.bin && timeout -k 10 300 ./$2 $3 > $(LOG $2) 2>&1; echo $? > $(LOG $2).rc )\n'
                '  rc=$(cat $1/$(LOG $2).rc); chown -R --reference=. $1\n'
                '  if [ $rc = 124 ]; then res=TIMEOUT\n'
                '  elif [ $rc != 0 ]; then res="FAIL(rc=$rc)"\n'
                '  elif [ -n "$4" ]; then cmp -s $1/output.bin $1/$4 && res=PASS || res=MISMATCH\n'
                '  else res="RAN (no golden; see $1/$(LOG $2))"; fi\n'
                #### JO changed (2026-10-31): multi4conv4 bundles: every EVTA line and the RESULT line, RESULT on the summary line
                # '  tail -3 $1/$(LOG $2); printf "%-30s %-34s %s\\n" $1 $2 "$res" | tee -a result/results.txt\n}\n')
                "  r=$(grep -a '^RESULT mask' $1/$(LOG $2) | sed 's/^RESULT mask [^:]*: //; s/, all = golden//')\n"
                "  if [ -n \"$r\" ]; then grep -aE '^(EVTA[0-9]+: |RESULT mask)' $1/$(LOG $2); else tail -3 $1/$(LOG $2); fi\n"
                '  printf "%-30s %-34s %s\\n" $1 $2 "$res${r:+  $r}" | tee -a result/results.txt\n}\n')
        #### JO changed: write the merged lines, sorted by dir
        # for d, exe, inp, gold in runs:
        #     f.write(f'run {d} {exe} {shlex.quote(inp)} {shlex.quote(gold)}\n')
        for d in sorted(lines):
            f.write(lines[d] + '\n')
        f.write('echo; echo "== summary"; cat result/results.txt\n')
    os.chmod(f'{SCRIPT}/run_all.sh', 0o755)
    #### JO added: the profiling runner works from any hw dir (it reads BIN and the run lines from run_all.sh)
    if HW != f'{HERE}/hw':
        # copy(f'{HERE}/hw/run_prof.sh', HW)
        copy(f'{HERE}/hw/script/run_prof.sh', SCRIPT)
    # open(f'{HW}/collect_report.txt', 'w').write('\n'.join(report) + '\n')
    os.makedirs(RESULT, exist_ok=True)
    open(f'{RESULT}/collect_report.txt', 'w').write('\n'.join(report) + '\n')
    print('\n== collect report'); print('\n'.join(report))


if __name__ == '__main__':
    main()
