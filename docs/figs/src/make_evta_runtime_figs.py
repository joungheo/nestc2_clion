#!/usr/bin/env python3
# EVTA runtime / driver figures for docs/evta_runtime_arch.md (docs/figs/evta_rt_NN_*.svg): the software layers from the
# generated bundle down to the registers, the programming model the runtime drives, one EVTA call in time, the
# instructions of one conv tile, one inference on the CPU and the EVTA, and the multi-EVTA / memory layout.
# usage: python3 docs/figs/src/make_evta_runtime_figs.py [NN ...]   (no argument: every figure)
# Sources: vtalib-zcu102-systolic (lib/zcu102/pynq_driver.cc, lib/zcu102/api.cc, include/zcu102/cmd_queue.h,
# lib/Bundle/VTABundle.cpp), a generated bundle (vtabundles_xcmpl/hw/Resnet18Test), docs/evta_runtime_compare.md §7.
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from svglib import Svg, C, tw  # noqa: E402

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
FIGS = {}


def fig(num, name):
    def deco(f):
        FIGS[num] = (name, f)
        return f
    return deco


#### JO added (2026-12-23): the five layers with their functions / files, and the steps of one conv beside them
@fig(0, "five_layers")
def f0():
    s = Svg(1240, 1104, "Vertune 소프트웨어 / 하드웨어 5층 구조와 conv 하나의 실행 순서",
            ["왼쪽: 다섯 층이 맡은 일과 대표 함수 / 파일.  오른쪽: 번들의 conv 하나가 각 층에서 거치는 단계 (①~⑧).",
             "runtime 계열 파일은 vtalib-zcu102-systolic/ 기준이다."])
    LX, LW, RX, RW = 84, 656, 780, 400
    s.text(LX, 112, "층: 역할, 함수, 파일", 15, weight="bold", color="#333333")
    s.text(RX, 112, "conv 하나가 실행되는 순서", 15, weight="bold", color="#333333")
    H, GAP, Y0 = 142, 34, 124
    layers = [
        ("cpu", "1. 컴파일러", "Glow + NEST-C VTA backend",
         ["모델(ONNX)을 int8로 양자화하고 연산을 합친 뒤(fusion),",
          "어떤 커널을 어떤 인자로 부를지 정해 C++ 번들로 쓴다."],
         "findResidualFusions,  findPoolFusions   (실행 파일: model-compiler)",
         "lib/Backends/VTA/VTA.cpp,  VTASave.cpp,  VTASchedules.h",
         "번들: <net>.cpp (함수 호출과 인자)  +  <net>.weights.bin"),
        ("new", "2. 커널 라이브러리", "번들 라이브러리 = 연산 커널",
         ["연산 하나(conv, pool, add …)를 SAVTA에서 돌리는 함수 모음.",
          "SRAM 크기에 맞게 타일로 나누고 명령의 순서를 정한다."],
         "convolution_wo_tr,  maxpool_evta,  elemadd_evta,  conv_kernel",
         "lib/Bundle/VTABundle.cpp,  include/Bundle/VTABundle.h",
         "low level API 호출"),
        ("evta", "3. VTA runtime", "low level API (TVM VTA에서 온 C API)",
         ["API 호출을 256비트 명령과 uop(명령이 반복하는 작은 연산)로",
          "바꿔 큐에 쌓는다. 버퍼 관리와 명령 재사용(replay)도 맡는다."],
         "VTALoadBuffer2D,  VTAPushGEMMOp,  VTAPushALUOp,  VTASynchronize",
         "include/zcu102/vta/runtime.h,  cmd_queue.h,  lib/zcu102/api.cc",
         "명령 열의 물리 주소와 개수"),
        ("mem", "4. 드라이버", "사용자 공간 드라이버 (커널 모듈 아님)",
         ["레지스터를 써서 SAVTA를 시작하고 끝났는지 확인한다.",
          "연속 메모리(CMA) 할당과 cache flush / invalidate를 맡는다."],
         "VTADeviceRun,  VTAMemAlloc,  VTAFlushCache",
         "include/zcu102/vta/driver.h,  lib/zcu102/pynq_driver.cc",
         "레지스터 쓰기 (AXI-Lite),  명령과 데이터는 DRAM으로"),
        ("hls", "5. SAVTA", "NPU 하드웨어 (FPGA)",
         ["fetch / load / compute / store 네 블록이 따로 돌며 token으로",
          "순서를 맞춘다. compute = 32×32 systolic GEMM + 16-lane ALU."],
         "fetch,  load,  compute (GEMM, ALU),  store",
         "vta-hw-zcu102-systolic/hardware/xilinx/rtl/*.v", None),
    ]
    steps = [
        [("①", "PC에서 한 번: conv의 타일 크기와 shift를 정해"), ("", "번들에 convolution_wo_tr(...) 호출문을 쓴다."),
         ("", "번들은 vtalib과 함께 보드용 실행 파일로 빌드한다.")],
        [("②", "추론마다 번들이 convolution_wo_tr을 부른다."),
         ("③", "출력을 타일로 나누고, conv_kernel이 타일마다"), ("", "LOAD → GEMM → (ALU) → STORE 순서를 정한다."),
         ("", "relu, 잔차 add, max pool도 이 안에서 처리한다.")],
        [("④", "명령과 uop을 큐(CMA 메모리)에 쌓는다."), ("", "VTADepPush / Pop이 블록 사이 token을 넣는다."),
         ("⑤", "VTASynchronize: 끝에 FINISH 명령을 붙이고"), ("", "큐를 cache flush한 뒤 드라이버를 부른다.")],
        [("⑥", "VTADeviceRun: fetch 레지스터에 명령 주소와"), ("", "개수를 쓰고 START를 쓴다."),
         ("", "그 뒤 done 레지스터를 읽으며 기다린다(polling).")],
        [("⑦", "fetch가 명령을 읽어 세 블록에 나눠 준다."), ("", "load: 입력과 weight를 DRAM → SRAM"),
         ("", "compute: 곱셈 누적, int8로 변환   store: → DRAM"), ("⑧", "FINISH에서 done이 켜지고 CPU가 다음으로 간다.")],
    ]
    ys = [Y0 + i * (H + GAP) for i in range(5)]
    for (kind, name, sub, desc, fn, files, down), st, y in zip(layers, steps, ys):
        fill, stroke = C[kind]
        s.rect(LX, y, LW, H, fill, stroke, 1.6, 8)
        s.text(LX + 14, y + 26, name, 17, weight="bold", color="#111111")
        s.text(LX + LW - 14, y + 26, sub, 13.5, anchor="end", weight="bold", color=stroke if kind != "mem" else "#555555")
        s.lines(LX + 14, y + 51, desc, 13.5, lh=20)
        s.line(LX + 14, y + 82, LX + LW - 14, y + 82, color=stroke, sw=0.8)
        s.text(LX + 14, y + 104, "함수" if kind != "hls" else "블록", 12.5, weight="bold", color="#555555")
        s.text(LX + 54, y + 104, fn, 12.5, mono=True)
        s.text(LX + 14, y + 127, "파일", 12.5, weight="bold", color="#555555")
        s.text(LX + 54, y + 127, files, 12.5, mono=True)
        if down:
            s.arrow(LX + 60, y + H, LX + 60, y + H + GAP - 2, "a", 2)
            s.text(LX + 74, y + H + 22, down, 12.5, color="#333333")
        # the steps of the conv beside the layer
        s.rect(RX, y, RW, H, "#ffffff", stroke, 1.4, 8)
        s.line(LX + LW, y + H / 2, RX, y + H / 2, color=stroke, sw=1.2, dash="4,3")
        lh = 27
        ty = y + H / 2 - (len(st) - 1) * lh / 2 + 5
        for i, (n, t) in enumerate(st):
            if n:
                s.text(RX + 12, ty + i * lh, n, 17, weight="bold", color="#c0392b")
            s.text(RX + 38, ty + i * lh, t, 13.5)
        if down:
            s.arrow(RX + 60, y + H, RX + 60, y + H + GAP - 2, "a", 2)
    # where each layer runs
    for y1, y2, label in [(ys[0], ys[0] + H, "PC"), (ys[1], ys[3] + H, "보드 CPU (Arm A53)"), (ys[4], ys[4] + H, "FPGA (PL)")]:
        s.rect(36, y1, 32, y2 - y1, "#f3f6fa", "#8a99ab", 1.2, 4)
        cy = (y1 + y2) / 2
        s.add(f'<g transform="rotate(-90 57 {cy:.1f})">')
        s.text(57, cy, label, 13.5, anchor="middle", weight="bold", color="#44505e")
        s.add('</g>')
    # replay: from the second call with the same arguments
    R = RX + RW
    a, b = ys[1] + 30, ys[3] + 45
    s.path(f"M{R},{a} H{R + 24} V{b} H{R + 3}", "g", 2.2, arrow="g", dash="7,4")
    s.add(f'<g transform="rotate(90 {R + 34} {(a + b) / 2:.1f})">')
    s.text(R + 34, (a + b) / 2, "같은 인자의 두 번째 호출부터: ③~⑤를 건너뜀 (replay)", 13, anchor="middle", weight="bold",
           color="#3c8a35")
    s.add('</g>')
    y = ys[4] + H + 22
    s.rect(36, y, R - 36, 92, "#f6fbf4", "#3c8a35", 1.2, 6)
    s.text(50, y + 25, "반복 호출은 더 짧다 (replay)", 14, weight="bold", color="#3c8a35")
    s.lines(50, y + 48, [
        "첫 호출이 만든 명령을 기록해 두고, 같은 인자로 다시 부르면 버퍼 주소만 맞춰 그대로 실행한다 (cmd_queue.h, VTAReplayBegin).",
        "EVTA가 하나인 bitstream에서는 ⑧을 기다리지 않고 다음 연산의 명령을 이어서 넘긴다 (EVTA_ASYNC, EVTA_CHAIN 기본 켜짐)."],
        13, lh=22)
    return s


@fig(1, "layers")
def f1():
    s = Svg(1240, 1010, "그림 1. EVTA software 계층: 생성된 bundle부터 레지스터까지",
            ["위에서 아래로 호출한다. 파일은 vtalib-zcu102-systolic 기준 (vta/vtalib도 같은 구조).",
             "주황 = CPU에서 도는 코드, 파랑 = EVTA를 움직이는 코드, 회색 = 메모리, 보라 = 하드웨어."])
    X, W = 40, 760
    rows = [
        ("cpu", "application main (예: mxnet_exported_resnet18BundleMain.cpp, multi_threads_main.cpp)",
         ["PNG 읽기 → 입력 float 텐서, initVTARuntime(), <net>_load_module(weights),",
          "<net>(constantWeight, mutableWeight, activations) 를 추론마다 호출, destroy"], 92),
        ("cpu", "생성된 bundle  <net>.cpp  (NEST-C VTASave.cpp가 만든 C++; graph executor 없음)",
         ["load_module: weight / bias를 VTAConstBufferAlloc (CMA, EVTA layout으로 이미 변환됨)",
          "추론 함수: IR 명령 순서대로 호출이 펼쳐진 직선 코드: VTABufferAlloc, preprocess_*, convolution_wo_tr*,",
          "maxpool_evta, fullyconnected_evta_packed, VTABufferFlush / Invalidate, CPU 연산(elemadd, avgpool, transpose …)"], 112),
        ("evta", "Bundle 계층  lib/Bundle/VTABundle.cpp (EVTA 연산), CPUBundle_generic.cpp (CPU 연산)",
         ["conv / maxpool / fc 한 번 = 'EVTA call': schedule(tile, virtual thread) → tile마다 conv_kernel이",
          "LOAD / GEMM / ALU / STORE 명령을 쌓음 → VTASynchronize.  record / replay 키 확인 (VTAReplayBegin)",
          "uop kernel cache (vGemmUOpHandle[evta] …), VTAConstBufferAlloc 공유, InputStream (conv0 입력 겹치기)"], 112),
        ("evta", "runtime API  include/zcu102/vta/runtime.h, lib/zcu102/api.cc  (TVM VTA runtime에서 온 C API)",
         ["VTABufferAlloc/Free (CMA pool), VTABufferFlush/Invalidate, VTATLSCommandHandle(i),",
          "VTALoadBuffer2D, VTAStoreBuffer2D, VTAPushGEMMOp, VTAPushALUOp, VTADepPush/Pop, VTARequant, VTASynchronize"], 92),
        ("evta", "CommandQueue  include/zcu102/cmd_queue.h, dat_queue.h, uop_kernel.h  (EVTA 하나에 하나)",
         ["InsnQueue (256비트 명령), UopQueue (uop + uop LOAD) : CMA 버퍼에 쌓음, 물리 주소를 명령에 직접 기록",
          "Synchronize: dependence 정리 + FINISH → cache flush → 드라이버 Run → 끝까지 대기 → 큐 비움",
          "Replay: 같은 키의 호출은 저장해 둔 명령 사본을 주소만 고쳐 다시 실행 (segment hook)"], 112),
        ("evta", "driver  lib/zcu102/pynq_driver.cc  (사용자 공간; 커널 드라이버 없음)",
         ["CMA: PYNQ libcma (cma_alloc / cma_flush_cache / cma_invalidate_cache + dsb)",
          "레지스터: /dev/mem mmap (sudo).  RunStart: insn 주소·개수 쓰고 START  →  RunWait: done을 폴링 (인터럽트 없음)"], 92),
    ]
    y = 100
    boxes = []
    for kind, title, lines, h in rows:
        s.box(X, y, W, h, kind, lines=lines, title=title, size=12.5, tsize=13.5, align="left")
        boxes.append((y, h))
        y += h + 26
    for (y0, h0), (y1, _) in zip(boxes, boxes[1:]):
        s.arrow(X + W / 2, y0 + h0, X + W / 2, y1 - 2, "a")
    # hardware
    hy = y
    s.box(X, hy, W, 70, "hls", title="EVTA 하드웨어 (PL)",
          lines=["fetch → load / compute (GEMM, ALU) / store, SRAM inp·wgt·acc·out·uop, dependence token 큐",
                 "레지스터: PS HPM0 → AXI-Lite (0xA0000000 + i·0x10000),  DRAM: S_AXI_HP<i>_FPD"], size=12.5, tsize=13.5,
          align="left")
    s.arrow(X + W / 2, boxes[-1][0] + boxes[-1][1], X + W / 2, hy - 2, "a")
    # right column: memory
    MX = 840
    s.box(MX, 100, 360, 300, "dram", title="DRAM (CMA, 128 MB, 물리 연속)", size=12.5, tsize=13.5, align="left",
          lines=["명령 큐 / uop 큐 (EVTA마다 2개)",
                 "  single: 32 MB × 2,  multi: 4 MB × 2",
                 "weight / bias  (load_module, 공유)",
                 "activation (VTABufferAlloc, 크기별 pool)",
                 "replay 사본 (명령 + uop)",
                 "",
                 "CPU는 cache로 접근, EVTA는 물리 주소로",
                 "→ 일관성 없음: CPU가 쓴 뒤 Flush,",
                 "   EVTA가 쓴 뒤 Invalidate (명시적)"])
    s.box(MX, 430, 360, 150, "mem", title="일반 CPU 메모리 (malloc)", size=12.5, tsize=13.5, align="left",
          lines=["입력 float 텐서 (mutableWeight)",
                 "CPU 연산만 쓰는 activation",
                 "uop kernel 정의 (UopKernel), replay 표",
                 "명령 생성 중의 임시 구조"])
    s.box(MX, 610, 360, 150, "note", title="계층마다 공개 범위", size=12.5, tsize=13.5, align="left",
          lines=["bundle → Bundle 계층: VTABundle.h",
                 "Bundle → runtime: vta/runtime.h",
                 "runtime → driver: vta/driver.h",
                 "  (VTADeviceAlloc/Run/RunStart/RunWait,",
                 "   VTAMemAlloc, VTAFlushCache …)"])
    s.arrow(X + W + 4, 330, MX - 4, 250, "k", dash="5,4")
    s.arrow(X + W + 4, 560, MX - 4, 300, "k", dash="5,4")
    s.arrow(X + W + 4, 760, MX - 4, 360, "k", dash="5,4")
    s.legend(X, 990, [("cpu", "CPU 코드"), ("evta", "EVTA 제어 코드"), ("dram", "CMA"), ("hls", "하드웨어")])
    return s


@fig(2, "programming_model")
def f2():
    s = Svg(1240, 820, "그림 2. runtime이 다루는 EVTA 프로그래밍 모델 (원래 VTA의 decoupled access-execute)",
            ["CPU는 DRAM에 명령 열을 쓰고 fetch에게 주소와 개수만 알려준다. 모듈 넷은 따로 돌고 token으로만 순서를 맞춘다."])
    # CPU and fetch
    s.box(40, 100, 300, 150, "cpu", title="CPU (A53, vtalib)", size=12.5, tsize=13.5, align="left",
          lines=["① 명령·uop를 CMA에 씀", "② cache flush (+ dsb)", "③ 레지스터: insn 주소·개수, START",
                 "④ compute의 done을 폴링"])
    s.rect(380, 90, 820, 520, "#f7f9fc", "#2f5f98", 1.4, 8)
    s.text(394, 112, "EVTA (하나, 레지스터 0xA0000000 + i·0x10000)", 14, weight="bold", color="#2f5f98")
    s.box(410, 130, 170, 80, "hls", title="fetch", lines=["명령을 읽어", "종류별 큐로"], size=12.5)
    s.arrow(342, 170, 406, 170, "o")
    s.text(350, 160, "③", 12, color="#c06a10")
    # modules
    M = [("load", 620, ["DRAM → SRAM", "(pad 0 채움)"]), ("compute", 830, ["GEMM 16×16", "ALU MIN MAX ADD SHR"]),
         ("store", 1030, ["SRAM → DRAM"])]
    for n, x, l in M:
        s.box(x, 250, 150, 80, "hls", title=n, lines=l, size=12.5)
        s.box(x + 20, 160, 110, 34, "mem", lines=[n + " 큐"], size=12)
        s.arrow(x + 75, 196, x + 75, 246, "b")
    s.path("M582,170 L602,170 L602,140 L1105,140 L1105,156", "b", arrow="b")
    s.path("M695,140 L695,156", "b", arrow="b")
    s.path("M905,140 L905,156", "b", arrow="b")
    # SRAMs
    s.box(620, 370, 150, 70, "mem", title="inp SRAM", lines=["4096 × 16 B (multi 2048)"], size=11.5)
    s.box(620, 455, 150, 70, "mem", title="wgt SRAM", lines=["2048 × 256 B (multi 1024)"], size=11.5)
    s.box(830, 370, 150, 70, "mem", title="acc SRAM (int32)", lines=["4096 × 64 B (multi 2048)"], size=11.5)
    s.box(830, 455, 150, 70, "mem", title="uop SRAM", lines=["64 KB"], size=11.5)
    s.box(1030, 370, 150, 70, "mem", title="out SRAM (int8)", lines=["acc를 줄인 값"], size=11.5)
    s.arrow(695, 332, 695, 366, "a")
    s.path("M612,332 L612,490 L616,490", "a", arrow="a")
    s.arrow(772, 405, 826, 405, "a")
    s.arrow(772, 490, 826, 415, "a")
    s.arrow(982, 405, 1026, 405, "a")
    s.arrow(1105, 366, 1105, 334, "a")
    s.box(410, 545, 770, 50, "note", size=12, lines=[("dependence token 큐 (VTADepPush / VTADepPop)", "bold"),
          "load→compute: 데이터 도착 (RAW)   compute→load: SRAM 반쪽이 비었음 (WAR)   compute→store, store→compute"])
    # DRAM
    s.box(40, 640, 1160, 120, "dram", title="DRAM (CMA, 물리 연속)", size=12.5, tsize=13.5, align="left", lines=[
        "명령 열 (256비트 × N, 끝은 FINISH)  ·  uop 열 (GEMM/ALU 루프 몸통)  ·  inp (int8, N·C/16·H·W·16)  ·  wgt (int8 16×16 블록)",
        "bias (int32, acc로 LOAD)  ·  out (int8, inp와 같은 layout)",
        "주소는 명령 안에 물리 주소로 들어간다 (base 레지스터는 모두 0). CPU 쪽 cache와 일관성 없음 → flush / invalidate."])
    s.path("M495,636 L495,214", "k", arrow="k", dash="5,4")
    s.text(502, 628, "명령 읽기", 11.5, color="#666666")
    s.path("M700,636 L700,620 L600,620 L600,300 L616,300", "k", arrow="k", dash="5,4")
    s.text(606, 632, "inp·wgt·bias·uop", 11.5, color="#666666")
    s.path("M1185,290 L1215,290 L1215,700 L1204,700", "k", arrow="k", dash="5,4")
    s.text(1140, 632, "out 쓰기", 11.5, color="#666666")
    s.path("M190,252 L190,636", "o", arrow="o")
    s.text(198, 450, "① ②", 12, color="#c06a10")
    s.text(40, 790, "명령 종류: LOAD / STORE / GEMM / ALU / FINISH (256비트, docs/evta_isa_ext.md). GEMM·ALU 명령은 uop 범위와 2중 루프를 가진다.",
           12.5, color="#444444")
    return s


@fig(3, "one_call")
def f3():
    s = Svg(1240, 800, "그림 3. EVTA call 하나 (convolution_wo_tr) 의 순서",
            ["처음 보는 인자: 명령을 만들며 기록(record). 같은 인자로 다시 오면: 기록을 주소만 고쳐 실행(replay).",
             "위에서 아래로 시간 순서. 실행 중 CPU는 done 레지스터를 폴링하며 기다린다 (yield)."])
    cols = [("bundle (.cpp)", "cpu"), ("VTABundle.cpp", "evta"), ("CommandQueue", "evta"), ("driver", "evta"),
            ("EVTA", "hls")]
    xs = [110, 340, 590, 830, 1080]
    for (n, k), x in zip(cols, xs):
        s.box(x - 90, 100, 180, 40, k, lines=[(n, "bold")], size=13)
        s.line(x, 140, x, 780, "#bbbbbb", 1.2, "4,4")
    D = 34

    def msg(y, a, b, text, color="a", dash=None):
        x1, x2 = xs[a], xs[b]
        if a == b:
            if a == len(xs) - 1:
                s.path(f"M{x1},{y - 6} l-40,0 l0,14 l38,0", color, arrow=color)
                s.text(x1 - 48, y + 5, text, 12, anchor="end")
            else:
                s.path(f"M{x1},{y - 6} l40,0 l0,14 l-38,0", color, arrow=color)
                s.text(x1 + 48, y + 5, text, 12)
        else:
            s.arrow(x1, y, x2 + (-4 if x2 > x1 else 4), y, color, dash=dash)
            s.text((x1 + x2) / 2, y - 6, text, 12, anchor="middle")

    msg(176, 0, 1, "convolution_wo_tr(in, w, b, out, shape, tile, vtaCmdH, nVT, idEVTA)", "b")
    msg(210, 1, 2, "VTAReplayBegin(key = 인자 28개, bufs)  → 기록이 있으면 replay", "b")
    # record
    r0 = 232
    rec = [(1, 1, "tile × 출력채널묶음 × 입력채널묶음 × virtual thread 루프 (conv_kernel)", "a"),
           (1, 2, "VTALoadBuffer2D / VTAPushGEMMOp / VTAPushALUOp / VTADepPush·Pop / VTAStoreBuffer2D", "b"),
           (2, 2, "256비트 명령을 InsnQueue에, uop를 UopQueue에 (물리 주소 기록, 재배치 표)", "a"),
           (1, 2, "VTASynchronize", "b"),
           (2, 2, "FINISH 추가, cache flush, 명령·uop 사본 저장 (RecordSegment)", "a"),
           (2, 3, "VTADeviceRun → RunStart(insn 주소, 개수)", "b")]
    s.rect(20, r0, 1200, 30 + D * len(rec), "#fbfbf3", "#9a7b00", 1, 4, dash="6,4")
    s.text(28, r0 + 18, "기록 (처음 한 번)", 12.5, weight="bold", color="#9a7b00")
    y = r0 + 44
    for a_, b_, t, c in rec:
        msg(y, a_, b_, t, c)
        y += D
    # replay
    p0 = y + 6
    rep = [(2, 2, "버퍼 주소가 바뀌었으면 사본 명령의 dram_base만 고치고 flush", "a"),
           (2, 3, "segment(run)마다 RunStart;  hook: 실행 중 CPU 일 (예: 다음 입력 행 pack)", "g")]
    s.rect(20, p0, 1200, 30 + D * len(rep), "#f3f8f2", "#3c8a35", 1, 4, dash="6,4")
    s.text(28, p0 + 18, "replay (두 번째부터; Resnet18 추론의 모든 call)", 12.5, weight="bold", color="#3c8a35")
    y = p0 + 44
    for a_, b_, t, c in rep:
        msg(y, a_, b_, t, c)
        y += D
    y += 14
    s.text(28, y - 4, "공통", 12.5, weight="bold", color="#555555")
    y += 14
    msg(y, 3, 4, "insn count / addr, base 0, START (fetch), AUTORESTART (load·compute·store)", "o")
    y += D
    msg(y, 4, 4, "fetch → 큐 → load / compute / store, token으로 맞물림 … FINISH")
    y += D
    msg(y, 3, 4, "RunWait: done_o_ap_vld → done_o == 1 까지 폴링 (5 s 넘으면 상태 덤프, 종료)", "o", dash="5,4")
    y += D
    msg(y, 3, 1, "return 0", "a")
    y += D
    msg(y, 1, 0, "return: 출력은 out 버퍼 (EVTA layout).  CPU가 읽을 때만 VTABufferInvalidate", "a")
    return s


@fig(4, "conv_tile")
def f4():
    s = Svg(1240, 700, "그림 4. conv tile 하나의 명령 (conv_kernel, virtual thread 2개)",
            ["SRAM을 반으로 나눈 두 '가상 스레드'(VT0, VT1)가 번갈아 load와 GEMM을 해서 load가 계산 뒤에 숨는다.",
             "화살표는 dependence token. 같은 모듈의 명령은 순서대로 실행된다."])
    lanes = [("load", 150), ("compute", 300), ("store", 450)]
    for n, y in lanes:
        s.text(40, y + 30, n, 15, weight="bold", color="#6d4596")
        s.line(130, y + 60, 1200, y + 60, "#cccccc", 1)
    x = 140

    def blk(lane, w, text, kind, vt=None):
        nonlocal x
        y = dict(lanes)[lane]
        s.box(x, y, w, 50, kind, lines=[text] + ([vt] if vt else []), size=11.5)
        r = (x, y, w)
        return r

    # load inp/wgt for VT0, VT1 ; compute GEMM VT0, VT1 ; repeated per input channel block; then ALU; store
    pos = {}
    x = 140
    pos["l0"] = blk("load", 120, "LOAD inp+wgt", "evta", "VT0, c0")
    x = 270
    pos["l1"] = blk("load", 120, "LOAD inp+wgt", "evta", "VT1, c0")
    x = 280
    pos["g0"] = blk("compute", 120, "GEMM", "rtl", "VT0, c0")
    x = 400
    pos["l2"] = blk("load", 120, "LOAD inp+wgt", "evta", "VT0, c1")
    x = 410
    pos["g1"] = blk("compute", 120, "GEMM", "rtl", "VT1, c0")
    x = 530
    pos["l3"] = blk("load", 120, "LOAD inp+wgt", "evta", "VT1, c1")
    x = 540
    pos["g2"] = blk("compute", 120, "GEMM", "rtl", "VT0, c1")
    x = 670
    pos["g3"] = blk("compute", 120, "GEMM", "rtl", "VT1, c1")
    x = 800
    pos["a"] = blk("compute", 150, "ALU / requantize", "rtl", "bias·shift·relu")
    x = 960
    pos["s0"] = blk("store", 110, "STORE", "evta", "VT0")
    x = 1080
    pos["s1"] = blk("store", 110, "STORE", "evta", "VT1")

    def tok(a, b, col="g"):
        xa, ya, wa = pos[a]
        xb, yb, wb = pos[b]
        s.arrow(xa + wa - 10, ya + 50, xb + 10, yb - 2, col)

    tok("l0", "g0")
    tok("l1", "g1")
    tok("l2", "g2")
    tok("l3", "g3")
    s.arrow(pos["g0"][0] + 100, 300, pos["l2"][0] + 20, 202, "r", dash="4,3")
    s.arrow(pos["g1"][0] + 100, 300, pos["l3"][0] + 20, 202, "r", dash="4,3")
    tok("a", "s0", "b")
    s.box(140, 540, 1060, 140, "note", size=12.5, align="left", title="루프 구조 (lib/Bundle/VTABundle.cpp conv_kernel)", lines=[
        "for 출력채널묶음 (nFilterinLoop × 16 × nVT):  acc reset (bias reset bitstream: bias LOAD 후 GEMM reset이 bias로 채움)",
        "  for 입력채널묶음 c (16채널씩):  VT마다 [pop c→l] LOAD inp tile(+halo, pad) · LOAD wgt (KH·KW 블록) [push l→c]",
        "                                   VT마다 [pop l→c] GEMM (uop: KH·KW·출력픽셀 루프) [push c→l]",
        "  VT마다 ALU: bias ADD, SHR, MAX/MIN (또는 _rq bitstream: GEMM이 out에 쓸 때 requantize)  [push c→s]",
        "  VT마다 [pop c→s] STORE (출력 행마다 또는 한 번) [push s→c]       … tile이 끝나도 Synchronize는 call당 한 번",
        "초록 = load→compute (RAW), 빨강 점선 = compute→load (WAR: SRAM 반쪽이 비었음), 파랑 = compute→store"])
    return s


@fig(5, "inference_timeline")
def f5():
    s = Svg(1240, 560, "그림 5. 추론 한 번: CPU와 EVTA의 시간 (Resnet18, single systolic _rq, OMP 1)",
            ["2026-11-06 측정: 24.07 ms (EVTA call 약 23.4 ms). 대부분 EVTA가 일하고 CPU는 기다린다 (폴링).",
             "bundle은 call을 하나씩 동기적으로 부른다: call 사이에만 CPU 일(입력 pack, invalidate, elemadd 없음 – fused)."])
    X0, X1 = 140, 1200
    T = 24.07

    def tx(t):
        return X0 + (X1 - X0) * t / T

    s.text(40, 170, "CPU", 15, weight="bold", color="#c06a10")
    s.text(40, 270, "EVTA", 15, weight="bold", color="#2f5f98")
    # conv0 with stream: CPU packing overlapped
    segs = [(0.0, 1.9, "conv0+pool", "evta"), (1.9, 6.6, "stage1 (4 conv)", "evta"), (6.6, 11.6, "stage2", "evta"),
            (11.6, 16.8, "stage3", "evta"), (16.8, 22.9, "stage4", "evta"), (22.9, 23.4, "fc", "evta")]
    for a, b, t, k in segs:
        s.box(tx(a), 240, tx(b) - tx(a) - 2, 50, k, lines=[t], size=11.5)
    s.box(tx(0), 140, tx(1.9) - tx(0) - 2, 50, "cpu", lines=["입력 행 pack", "(conv0과 겹침)"], size=10.5)
    s.box(tx(23.4), 140, tx(24.07) - tx(23.4), 50, "cpu", lines=["출력"], size=10.5)
    for a in [1.9, 6.6, 11.6, 16.8, 22.9]:
        s.line(tx(a), 195, tx(a), 236, "#c06a10", 1, "3,3")
    s.rect(tx(1.9), 150, tx(23.4) - tx(1.9), 30, "#ffffff", "#c06a10", 1, 3, dash="3,3")
    s.text((tx(1.9) + tx(23.4)) / 2, 170, "done 폴링 (yield) — call 사이에 짧은 CPU 일: 다음 call의 인자, 필요한 invalidate", 12,
           anchor="middle", color="#c06a10")
    for t in [0, 5, 10, 15, 20, 24.07]:
        s.line(tx(t), 300, tx(t), 310, "#555555", 1)
        s.text(tx(t), 326, f"{t:g} ms", 11.5, anchor="middle", color="#555555")
    s.box(140, 360, 1060, 170, "note", size=12.5, align="left", title="숫자 (docs/evta_runtime_compare.md §7.14, §7.18, §7.19)", lines=[
        "EVTA 안: GEMM ~18 ms, ALU(pool MAX) 소량, LOAD/STORE 대기·run 시작 비용 나머지. run 하나 시작+끝 비용 수십 µs.",
        "replay 전 (11-02 이전): call마다 명령 생성(JIT)이 CPU에서 2.6 ms → replay로 사라짐.",
        "conv0 입력 pack 1.3 ms는 tile 행 단위 run으로 나눠 EVTA 계산 뒤에 숨김 (InputStream, 11-06): 25.4 → 24.1 ms.",
        "층 사이 activation은 EVTA layout 그대로 CMA에 남고, CPU를 거치지 않는다 (-vta-keep-layout).",
        "구간 경계는 그림을 위한 근사다 (stage별 정확한 값은 _sysprof 로그)."])
    return s


@fig(6, "multi_evta_memory")
def f6():
    s = Svg(1240, 760, "그림 6. EVTA 4개 (multi4): thread, 명령 큐, 장치, 메모리",
            ["bundle copy i 는 EVTA i 만 쓴다 (model-compiler -index-multi-evta=2^i). copy마다 pthread 하나, 서로 공유하는 것은 weight뿐."])
    for i in range(4):
        x = 40 + i * 300
        s.box(x, 110, 260, 60, "cpu", lines=[(f"pthread {i}: copy {i}", "bold"), f"<net>_{i}(…) , vtaCmdH{i if i else ''}"], size=12)
        s.box(x, 200, 260, 70, "evta", lines=[(f"CommandQueue {i}", "bold"), "VTATLSCommandHandle(" + str(i) + ")",
                                               "insn 4 MB + uop 4 MB (CMA)"], size=11.5)
        s.box(x, 300, 260, 60, "evta", lines=[(f"VTADevice {i}", "bold"), f"regs 0xA00{i}0000 (fetch/load/compute/store)"],
              size=11.5)
        s.box(x, 400, 260, 60, "hls", lines=[(f"EVTA {i}", "bold"), f"S_AXI_HP{i}_FPD → DDR"], size=12)
        s.arrow(x + 130, 172, x + 130, 196, "b")
        s.arrow(x + 130, 272, x + 130, 296, "b")
        s.arrow(x + 130, 362, x + 130, 396, "o")
    s.box(40, 500, 1160, 110, "dram", title="CMA 128 MB", size=12.5, tsize=13.5, align="left", lines=[
        "명령·uop 큐 4 × 8 MB = 32 MB   |   weight / bias: 같은 바이트면 copy들이 버퍼 하나를 공유 (VTAConstBufferAlloc, refcount)",
        "activation: copy마다 VTABufferAlloc (크기별 pool, 기본 32 MB까지 보관)   |   replay 사본: copy마다",
        "Resnet50 × 4: 공유 없이는 weight만 102 MB → 공유로 실행 중 여유 85 MB"])
    for i in range(4):
        s.arrow(40 + i * 300 + 130, 462, 40 + i * 300 + 130, 496, "k", dash="4,3")
    s.box(40, 630, 1160, 100, "note", size=12.5, align="left", title="동시 실행이 느려지는 이유 (§7.19 ⑧)", lines=[
        "copy 0 혼자: multi4 bitstream의 HP register slice 때문에 single bitstream보다 +1.1 %.",
        "EVTA 둘이 같이: DDR 컨트롤러 공유로 copy마다 +0.9 ms (HP1+HP2는 같은 DDR 포트라 +1.25 ms). 대역폭이 아니라 지연.",
        "CPU 쪽: 폴링 thread 4개가 A53 4코어를 나눔 (OMP_NUM_THREADS=1 권장)."])
    return s


#### JO added (2026-12-23): five_layers in short, 16:9 for slides (no figure number in the title: the user's rule since 12-23)
@fig(7, "five_layers_short")
def f7():
    s = Svg(1200, 675, "Vertune 5층 구조와 conv 하나의 실행 순서")
    LX, LW, RX, RW, H, GAP, Y0 = 80, 640, 752, 384, 102, 16, 84
    s.text(LX, 73, "층: 하는 일과 대표 함수", 14.5, weight="bold", color="#555555")
    s.text(RX, 73, "conv 하나의 실행 순서", 14.5, weight="bold", color="#555555")
    rows = [
        ("cpu", "컴파일러", "Glow + NEST-C VTA backend", "모델을 int8로 양자화하고 연산을 합쳐 C++ 번들과 weight 파일로 쓴다",
         "model-compiler, VTASave.cpp", "①", "conv를 커널 호출문으로 쓴다", "타일 크기와 shift도 이때 정한다 (한 번)"),
        ("new", "커널 라이브러리", "번들 라이브러리", "conv, pool, add 같은 연산을 SRAM 크기에 맞게 나눠 실행한다",
         "convolution_wo_tr, maxpool_evta, elemadd_evta", "②", "타일로 나누고 순서를 정한다",
         "relu, 잔차 add, pool도 함께 처리한다"),
        ("evta", "VTA runtime", "low level API", "API 호출을 256비트 명령과 uop으로 바꾸고, 만든 명령을 재사용한다",
         "VTALoadBuffer2D, VTAPushGEMMOp, VTASynchronize", "③", "명령을 만들어 큐에 쌓는다", "블록 사이 순서를 맞추는 token도 넣는다"),
        ("mem", "드라이버", "사용자 공간", "레지스터로 시작시키고 끝을 확인한다. 연속 메모리(CMA)를 관리한다",
         "VTADeviceRun, VTAMemAlloc, VTAFlushCache", "④", "명령 주소와 개수를 주고 시작시킨다", "done 레지스터를 읽어 끝을 확인한다"),
        ("hls", "SAVTA", "NPU 하드웨어", "네 블록이 동시에 돈다. 32×32 systolic GEMM과 16-lane ALU로 계산한다",
         "fetch, load, compute, store", "⑤", "LOAD → GEMM / ALU → STORE", "입력, weight는 DRAM에서, 결과는 DRAM으로"),
    ]
    ys = [Y0 + i * (H + GAP) for i in range(5)]
    for i, ((kind, name, sub, role, fn, n, step, more), y) in enumerate(zip(rows, ys)):
        fill, stroke = C[kind]
        s.rect(LX, y, LW, H, fill, stroke, 1.8, 8)
        s.text(LX + 16, y + 32, f"{i + 1}. {name}", 20, weight="bold", color="#111111")
        s.text(LX + LW - 16, y + 31, sub, 15, anchor="end", weight="bold", color=stroke if kind != "mem" else "#555555")
        s.text(LX + 16, y + 60, role, 15, color="#222222")
        s.text(LX + 16, y + 86, fn, 14, mono=True, color="#333333")
        s.line(LX + LW, y + H / 2, RX, y + H / 2, color=stroke, sw=1.2, dash="4,3")
        s.rect(RX, y, RW, H, "#ffffff", stroke, 1.6, 8)
        s.text(RX + 14, y + H / 2 + 9, n, 25, weight="bold", color="#c0392b")
        s.text(RX + 52, y + 45, step, 17, weight="bold", color="#111111")
        s.text(RX + 52, y + 73, more, 14.5, color="#444444")
        if i < 4:
            s.arrow(LX + LW / 2, y + H, LX + LW / 2, y + H + GAP - 1, "a", 2.2)
            s.arrow(RX + RW / 2, y + H, RX + RW / 2, y + H + GAP - 1, "a", 2.2)
    for y1, y2, label in [(ys[0], ys[0] + H, "PC"), (ys[1], ys[3] + H, "보드 CPU (Arm A53)"), (ys[4], ys[4] + H, "FPGA")]:
        s.rect(30, y1, 36, y2 - y1, "#f3f6fa", "#8a99ab", 1.2, 4)
        cy = (y1 + y2) / 2
        s.add(f'<g transform="rotate(-90 54 {cy:.1f})">')
        s.text(54, cy, label, 15, anchor="middle", weight="bold", color="#44505e")
        s.add('</g>')
    # replay: the recorded instructions go straight to the driver
    R, a, b = RX + RW, ys[1] + 24, ys[3] + H / 2
    s.path(f"M{R},{a} H{R + 20} V{b} H{R + 3}", "g", 2.4, arrow="g", dash="7,4")
    s.add(f'<g transform="rotate(90 {R + 32} {(a + b) / 2:.1f})">')
    s.text(R + 32, (a + b) / 2, "두 번째 호출부터 명령 재사용 (replay)", 14, anchor="middle", weight="bold", color="#3c8a35")
    s.add('</g>')
    return s


#### JO added (2026-12-24): ResNet50 on the default single bitstream: per stage the run time now and the time load / store /
#### compute take alone (time-only runs: EVTA_TIME_NO_LG / EVTA_MEMEXP with EVTA_ASYNC=0 EVTA_REPLAY_LOG=2, 7.5 us per run
#### taken off as start / end). Colors: Okabe-Ito blue / orange / green (apart for color-blind readers), values as labels.
@fig(8, "resnet50_overlap")
def f8():
    s = Svg(1200, 675, "ResNet50 한 장: load, store, compute가 겹치는 정도 (SAVTA 기본판)")
    X0, PX, Y0, GH, BH = 250, 262.0, 104, 84, 13
    COL = {"load": "#0072B2", "store": "#E69F00", "compute": "#009E73"}
    rows = [  # name, sub, now, load, store, compute, their sum, overlap (ms; sum / overlap from the unrounded values)
        #### conv0: measured with EVTA_INPUT_STREAM=0 (the CPU packs the input before the one run); its pooling STORE cannot be
        #### shrunk, so the load is only known as <= the load + store run (0.17) and compute is the GEMM-only run with the store
        #### JO changed (2026-12-26): measured again with the conv schedules of 2026-12-26 (VTASchedules.h, conv0 2 threads);
        #### the values of 2026-12-24 were 0.52, 0.17, 0.17, 0.43, 0.76, 0.24 / 1.63, 0.55, 0.77, 1.17, 2.49, 0.86 /
        #### 1.96, 0.80, 0.51, 1.76, 3.07, 1.11 / 2.92, 1.34, 0.43, 2.52, 4.28, 1.37 / 2.17, 1.96, 0.35, 1.39, 3.70, 1.53 /
        #### 0.28, 0.23, 0.04, 0.13, 0.40, 0.12
        ("conv0 + max pool", "conv 1개, run 1개 (입력을 미리 묶음)", 0.44, 0.17, 0.17, 0.43, 0.78, 0.34),
        ("layer1", "conv 10개, run 10개", 1.62, 0.54, 0.75, 1.16, 2.44, 0.82),
        ("layer2", "conv 13개, run 13개", 1.92, 1.04, 0.52, 1.77, 3.33, 1.41),
        ("layer3", "conv 19개, run 19개", 2.89, 1.61, 0.41, 2.50, 4.53, 1.64),
        ("layer4", "conv 10개, run 10개", 2.16, 1.95, 0.32, 1.38, 3.65, 1.50),
        ("avg pool + fc", "fc 1개, run 2개", 0.28, 0.23, 0.04, 0.13, 0.40, 0.12),
    ]
    # legend and axis
    lx = X0
    for k, lab in (("now", "지금 걸리는 시간"), ("load", "load만 (입력, weight 읽기)"), ("store", "store만 (결과 쓰기, 잔차 add, pool)"),
                   ("compute", "compute만 (GEMM, ALU)")):
        s.rect(lx, 62, 16, 12, "#c9ced6" if k == "now" else COL[k], "none", 0, 2)
        s.text(lx + 22, 73, lab, 13.5, color="#333333")
        lx += 40 + tw(lab, 13.5)
    s.text(1170, 73, "겹친 시간", 13.5, anchor="end", weight="bold", color="#333333")
    yb = Y0 + GH * len(rows) - 6
    for i in range(7):
        x = X0 + i * 0.5 * PX
        s.line(x, Y0 - 8, x, yb, "#e3e6ea", 1)
        s.text(x, yb + 17, f"{i * 0.5:.1f}", 12.5, anchor="middle", color="#666666")
    s.text(X0 + 3.0 * PX + 26, yb + 17, "ms", 12.5, color="#666666")
    for r, (name, sub, now, ld, st, cp, tot, ov) in enumerate(rows):
        y = Y0 + r * GH
        s.text(30, y + 26, name, 16, weight="bold")
        s.text(30, y + 46, sub, 12.5, color="#666666")
        s.rect(X0, y, now * PX, BH, "#c9ced6", "none", 0, 3)
        s.text(X0 + now * PX + 7, y + 11, f"{now:.2f}", 13, weight="bold", color="#333333")
        if now > 0.5:
            s.line(X0 + now * PX, y + BH, X0 + now * PX, y + 4 * (BH + 3) - 3, "#8a929c", 1, dash="3,3")
        for j, (k, v) in enumerate((("load", ld), ("store", st), ("compute", cp))):
            yy = y + (j + 1) * (BH + 3)
            s.rect(X0, yy, max(v * PX, 2), BH, COL[k], "none", 0, 3)
            s.text(X0 + v * PX + 7, yy + 11, ("≤ " if r == 0 and k == "load" else "") + f"{v:.2f}", 12.5, color="#333333")
        s.text(1170, y + 22, ("≤ " if r == 0 else "") + f"{ov:.2f} ms", 16, anchor="end", weight="bold")
        s.text(1170, y + 41, f"셋의 합 {tot:.2f} − 지금 {now:.2f}", 12, anchor="end", color="#666666")
    s.text(30, 656, "run 55개의 합: 지금 9.30 ms, load 5.54 + store 2.21 + compute 7.37 = 15.12 ms, 겹친 시간 5.83 ms. "
           "막대는 각 모듈만 남긴 run의 시간이다. conv0의 load는 store와 나눌 수 없어 위쪽 한계다.", 13, color="#333333")
    return s


#### JO added (2026-12-24): the same measurement as a time line: the 55 runs of one image in order (EVTA_INPUT_STREAM=0
#### EVTA_ASYNC=0: conv0 one run, runs one after another), per run the run time and the time of the load-only / compute-only /
#### store-only run (us, 7.5 us per run taken off). Only the lengths are measured: inside a run the load is drawn from the
#### run's start, the store up to its end and the compute in the middle.
#### JO changed (2026-12-26): measured again with the conv schedules of 2026-12-26 (overlap_summary.py -l)
RN50_RUNS = [(445, 174, 435, 167, 174), (53, 28, 21, 30, 49), (223, 44, 204, 31, 55), (142, 30, 88, 127,
             139), (178, 32, 88, 146, 168), (148, 124, 85, 31, 124), (223, 44, 205, 31, 56), (177, 32,
             88, 146, 167), (148, 124, 85, 31, 124), (223, 44, 205, 31, 56), (177, 32, 88, 146, 168),
             (199, 127, 173, 65, 127), (221, 122, 205, 21, 123), (106, 24, 87, 62, 68), (210, 109, 174,
             71, 144), (109, 67, 85, 16, 66), (213, 129, 203, 18, 135), (106, 24, 87, 67, 84), (109, 66,
             85, 16, 67), (213, 129, 203, 18, 136), (106, 24, 87, 67, 83), (109, 66, 85, 16, 66), (213,
             129, 203, 18, 135), (106, 24, 88, 67, 83), (200, 82, 173, 36, 88), (214, 141, 199, 10,
             143), (110, 52, 88, 31, 60), (240, 198, 175, 49, 222), (126, 56, 86, 10, 57), (212, 120,
             199, 10, 123), (115, 52, 89, 39, 79), (126, 56, 86, 10, 57), (212, 120, 199, 10, 123),
             (114, 52, 89, 37, 76), (126, 56, 86, 10, 57), (213, 120, 199, 10, 123), (114, 52, 89, 38,
             77), (126, 56, 86, 10, 57), (212, 120, 199, 10, 123), (114, 52, 89, 37, 77), (126, 56, 86,
             10, 57), (212, 120, 199, 10, 123), (115, 52, 89, 39, 78), (191, 108, 173, 25, 111), (261,
             241, 196, 4, 243), (141, 122, 88, 27, 124), (424, 397, 175, 55, 416), (207, 187, 90, 70,
             190), (252, 232, 196, 4, 234), (148, 121, 88, 30, 137), (207, 188, 91, 70, 190), (251, 232,
             196, 4, 234), (149, 121, 89, 32, 138), (73, 32, 52, 30, 33), (218, 199, 79, 5, 199)]


#### JO changed (2026-12-24): one function draws both time lines: per run (fig 9) and with the runs of a stage added up into
#### one piece (fig 10, grouped: easier to read); three ratios against the compute time in a second row of boxes
def _rn50_tl(grouped=False):
    s = Svg(1200, 884, "ResNet50 한 장의 시간 선" + (" (묶음별 합)" if grouped else "")
            + ": compute 위에 load와 store가 겹친다 (SAVTA 기본판)")
    X0, W, LH = 96, 1076.0, 34
    #### JO changed (2026-12-24): the whole line is the real time per image (9.98 ms, run_prof.sh, 25 runs). The runs' own time
    #### (their sum less 7.5 us each) is 9.47 ms. Of the 0.51 ms left, 0.19 ms is measured: the SAVTA has no instruction and waits
    #### for the CPU (EVTA_TRACE, vtabundles_xcmpl/trace_gaps.py: the time from a done to the next start, 0.08 ms between two
    #### images and about 20 pieces of 3 - 16 us); the other 0.32 ms is what remains (handing a run over, the FINISH and its
    #### poll, conv0's runs waiting for the CPU's row packing). Both are scattered over the image and drawn as one piece each.
    #### JO changed (2026-12-24): TAILW = the store of a run overlapping the next run's weight LOADs (EVTA_RUN_TAIL; one image
    #### 10.20 ms with EVTA_RUN_TAIL=0 against 9.98). The per-run values were logged with it off (EVTA_REPLAY_LOG=2 turns the
    #### run chain off), so every run but the last is drawn TAIL us shorter with its store reaching TAIL us into the next run,
    #### and the run gap is what remains: 9.98 - (9.47 - 0.22) - 0.19 = 0.54 ms
    #### JO changed (2026-12-26, the conv schedules of 2026-12-26): 9.69 ms per image, the runs' own time 9.30 ms, CPU wait 0.16 ms,
    #### 9.87 ms with EVTA_RUN_TAIL=0 (0.18 ms), run gap 9.69 - (9.30 - 0.18) - 0.16 = 0.41 ms; was 7.5, 9980.0, 190.0, 220.0
    FIX, WALL, CPUW, TAILW = 7.5, 9690.0, 160.0, 180.0
    #### JO changed (2026-12-26): the runs' own time from the unrounded run sum of overlap_summary.py (9.708 ms - 55 x 7.5 us =
    #### 9.2955; the rounded list gives 9.2935 and the gap printed 0.42 against the 0.41 of the text)
    # GAP = WALL - sum(r[0] - FIX for r in RN50_RUNS) + TAILW
    GAP = WALL - (9708.0 - FIX * len(RN50_RUNS)) + TAILW
    px = W / WALL
    COL = {"load": "#0072B2", "store": "#E69F00", "compute": "#009E73"}
    groups = [("conv0", 1), ("layer1", 10), ("layer2", 13), ("layer3", 19), ("layer4", 10), ("fc", 2)]
    YG, YT, YW, YR, YL, YC, YS = 86, 112, 162, 212, 276, 326, 376
    CW, CR = "#8e6bb0", "#c0504d"
    for y, lab, sub in ((YT, "전체", "9.69 ms"), (YW, "CPU", "기다림"), (YR, "run 사이", "틈"), (YL, "load", ""), (YC, "compute", ""), (YS, "store", "")):
        s.text(X0 - 12, y + 16 + (0 if sub else 5), lab, 15, anchor="end", weight="bold")
        if sub:
            s.text(X0 - 12, y + 31, sub, 12.5 if y == YT else 11.5, anchor="end", color="#111111" if y == YT else "#666666",
                   weight="bold" if y == YT else "normal")
        if y != YT:
            s.rect(X0, y, W, LH, "#f4f5f7", "none", 0, 3)
    # runs
    #### JO changed (2026-12-24): the two are drawn where they are, before each run: the CPU wait 78 us before the image's first
    #### run and the rest of it spread evenly over the other runs (about 20 pieces of 3 - 16 us, which runs was not looked at),
    #### the run gap as the same piece before every run (0.32 ms / 55 = 5.8 us; its real split over the runs is not known)
    NR = len(RN50_RUNS)
    CPU0, CPUE, RGAP, TAIL = 90.0, (CPUW - 90.0) / (NR - 1), (GAP - CPUW) / NR, TAILW / (NR - 1)
    if not grouped:
        s.text(X0 + W, YW + 22, f"합 {CPUW / 1000:.2f} ms (잰 값): 두 장 사이 0.09 ms, 그 밖에는 run을 넘길 때 3 – 4 µs씩 약 20번",
               12.5, anchor="end", color="#444444")
        s.text(X0 + W, YR + 22, f"합 {(GAP - CPUW) / 1000:.2f} ms (뺀 값): run마다 평균 {RGAP:.1f} µs",
               12.5, anchor="end", color="#444444")
    else:
        # grouped: the sums beside the lane names (the pieces of a stage are one piece here)
        s.text(X0 + 82, YW + 22, f"합 {CPUW / 1000:.2f} ms (잰 값)", 12.5, color="#444444")
        s.text(X0 + 82, YR + 22, f"합 {(GAP - CPUW) / 1000:.2f} ms (뺀 값)", 12.5, color="#444444")
    t0, i = 0.0, 0
    for g, (gname, n) in enumerate(groups):
        gx = X0 + t0 * px
        items = []
        for k in range(n):
            T, L, Cc, St, LSt = RN50_RUNS[i]
            tl = TAIL if i < NR - 1 else 0.0
            items.append([CPU0 if i == 0 else CPUE, RGAP, T - FIX - tl, L, Cc, St, tl, LSt])
            i += 1
        if grouped:
            items = [[sum(it[j] for it in items) for j in range(8)]]
        for k, (dc, dg, T, L, Cc, St, tl, LSt) in enumerate(items):
            for yy, col, d in ((YW, CW, dc), (YR, CR, dg)):
                x = X0 + t0 * px
                s.rect(x, YT, d * px, LH, col, "none", 0, 0, opacity=0.6)
                s.rect(x, yy, d * px, LH, col, "none", 0, 0)
                t0 += d
            x = X0 + t0 * px
            alt = (g if grouped else i - n + k) % 2 == 0
            s.rect(x + 0.6, YT, T * px - 1.2, LH, "#c9ced6" if alt else "#dfe2e7", "none", 0, 2)
            #### JO changed (2026-12-24): where the three are inside a run was not measured (they alternate tile by tile): load
            #### drawn at the start, compute in the middle, store at the end, so the picture shows less load / store overlap
            #### than there is (LSt, load and store together, is not used for the placement). The store's last tl us are
            #### drawn past the run's end (the run-to-run overlap)
            lw = min(L, T) * px
            s.rect(x + 0.6, YL, max(lw - 1.2, 1), LH, COL["load"], "none", 0, 2)
            cw = min(Cc, T) * px
            cx = x + (T * px - cw) / 2
            s.rect(cx + 0.6, YC, max(cw - 1.2, 1), LH, COL["compute"], "none", 0, 2)
            sw_ = min(St - tl, T) * px
            sx = x + T * px - sw_
            s.rect(sx + 0.6, YS, max(sw_ - 1.2, 1), LH, COL["store"], "none", 0, 2)
            if tl:
                s.rect(x + T * px - 0.6, YS, max(tl * px, 1), LH, "#9a5b00", "none", 0, 0)
            if grouped:
                # the sums in ms on the pieces that are wide enough
                # (the whole lane's number is the runs' measured sum, as the tables: the piece is drawn less the run-to-run overlap)
                for yy, xc, wd, v, col in ((YT, x + T * px / 2, T * px, T + tl, "#222222"), (YL, x + lw / 2, lw, L, "#ffffff"),
                                           (YC, cx + cw / 2, cw, Cc, "#ffffff"), (YS, sx + sw_ / 2, sw_ + tl * px, St, "#222222")):
                    if wd >= 36:
                        s.text(xc, yy + 22, f"{v / 1000:.2f}", 13.5, anchor="middle", weight="bold", color=col)
            t0 += T
        gx2 = X0 + t0 * px
        s.line(gx + 2, YG + 14, gx2 - 2, YG + 14, "#555555", 1.4)
        s.line(gx + 2, YG + 10, gx + 2, YG + 18, "#555555", 1.4)
        s.line(gx2 - 2, YG + 10, gx2 - 2, YG + 18, "#555555", 1.4)
        s.text((gx + gx2) / 2, YG + 6, gname, 13.5, anchor="middle", weight="bold", color="#333333")
        if g:
            s.line(gx, YT - 4, gx, YS + LH + 4, "#8a929c", 1, dash="3,3")
    # axis
    ya = YS + LH + 10
    s.line(X0, ya, X0 + W, ya, "#8a929c", 1)
    for m in range(0, 10):
        x = X0 + m * 1000 * px
        s.line(x, ya, x, ya + 5, "#8a929c", 1)
        s.text(x, ya + 20, f"{m}", 12.5, anchor="middle", color="#666666")
    s.text(X0 + W, ya + 20, "ms", 12.5, anchor="end", color="#666666")
    s.text(X0, ya + 44, ("묶음 안 run들의 시간을 더해 한 막대로 그렸다 (숫자는 ms). 위치는 재지 못해 load는 처음, compute는 가운데, store는 끝에 그렸다: 실제로는 tile마다 번갈아 돌아 더 많이 겹친다."
                         if grouped else
                         "위치는 재지 못해 run 안에서 load는 처음, compute는 가운데, store는 끝에 그렸다 (실제로는 tile마다 번갈아 돌아 더 많이 겹친다). run 사이 틈은 모든 run 앞에 같은 길이로 나눠 그렸다."),
           12.5, color="#666666")
    s.rect(X0, ya + 56, 14, 12, "#9a5b00", "none", 0, 0)
    s.text(X0 + 20, ya + 67, f"store의 진한 끝: 다음 run의 load와 겹친 몫 (run 사이 겹침, 합 {TAILW / 1000:.2f} ms). "
           + ("묶음 안의 것을 더해 묶음 끝에 그렸다." if grouped else f"run마다 평균 {TAIL:.1f} µs로 나눠 그렸다."), 12.5, color="#666666")
    # the three numbers
    bx, by, bw, bh = 96, 534, 344, 144
    #### JO changed (2026-12-24): the first box is the real time per image (was the runs' own 9.47 ms), the sequential time
    #### with the same CPU wait and run gap, and the hidden share with the run-to-run overlap: (5.23 + 0.22) / 7.31
    boxes = [("지금 한 장 (겹쳐서)", "9.69 ms", ("SAVTA가 일한 9.12 (run 안 9.30 − run 사이 겹침 0.18)",
                                          "+ CPU 기다림 0.16 + run 사이 틈 0.41")),
             ("겹치지 않고 차례로 했다면", "15.69 ms", ("load 5.54 + store 2.21 + compute 7.37 = 15.12",
                                              "+ CPU 0.16 + 틈 0.41. 지금이 38 % 짧다")),
             ("load, store가 가려진 정도", "78 %", ("load + store 7.75 ms 가운데 6.01 ms가 겹침",
                                             "(run 안 5.83 + run 사이 0.18)"))]
    for k, (a, b, c) in enumerate(boxes):
        x = bx + k * (bw + 22)
        s.rect(x, by, bw, bh, "#ffffff", "#b9c0c9", 1.2, 8)
        s.text(x + 20, by + 32, a, 14.5, color="#444444")
        s.text(x + 20, by + 78, b, 34, weight="bold")
        for m, line in enumerate(c):
            s.text(x + 20, by + 106 + 19 * m, line, 13, color="#555555")
    # the ratios against the compute time: how well the three overlap and what is left to shorten
    by2, bh2, bw2 = by + bh + 16, 122, (3 * bw + 44 - 3 * 18) / 4.0
    ratios = [("compute / 한 장 시간", "76 %", ("7.37 / 9.69 ms", "100 %면 compute가 쉬지 않는다")),
              ("load / compute", "75 %", ("5.54 / 7.37 ms", "100 % 아래면 다 가려질 수 있다")),
              ("store / compute", "30 %", ("2.21 / 7.37 ms", "100 % 아래면 다 가려질 수 있다")),
              ("store와 load의 겹침 / store", "58 %", ("1.29 / 2.21 ms", "run 안 1.11 + run 사이 0.18"))]
    for k, (a, b, c) in enumerate(ratios):
        x = bx + k * (bw2 + 18)
        s.rect(x, by2, bw2, bh2, "#ffffff", "#b9c0c9", 1.2, 8)
        s.text(x + 16, by2 + 28, a, 14, color="#444444")
        s.text(x + 16, by2 + 66, b, 29, weight="bold")
        for m, line in enumerate(c):
            s.text(x + 16, by2 + 90 + 18 * m, line, 12.5, color="#555555")
    s.text(bx, by2 + bh2 + 30, "compute 7.37 = GEMM 7.20 (98 %) + ALU 0.02 + 기타 0.15", 15, weight="bold", color="#333333")
    return s


@fig(9, "resnet50_timeline")
def f9():
    return _rn50_tl(False)


@fig(10, "resnet50_timeline_groups")
def f10():
    return _rn50_tl(True)


#### JO added (2026-12-24): the systolic GEMM in one picture: left the principle on a 4 x 4 array (weights stay in the cells,
#### the pixels flow), right today's size (two 16 x 16 arrays, two products per DSP = 32 x 32, on its own clock)
@fig(11, "systolic_gemm")
def f11():
    s = Svg(1200, 1040, "Systolic array GEMM: weight는 칸에 두고 입력을 흘린다 (SAVTA 기본판)")
    BL, BD = C["evta"]
    GR = "#3c8a35"
    OR = "#c06a10"
    # ---------------- left: the principle
    s.rect(24, 62, 566, 768, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 92, "원리 (4 × 4로 줄여 그림. 실제는 16 × 16)", 16.5, weight="bold")
    GX, GY, CW, CH, GP = 186, 150, 74, 58, 22
    for j in range(4):
        s.text(GX + j * (CW + GP) + CW / 2, GY - 14, f"출력 채널 {j}", 12.5, anchor="middle", color="#444444")
    for i in range(4):
        y = GY + i * (CH + GP)
        #### JO changed (2026-12-24): the input skew: x[i] enters i clocks late (the sum reaches row i one clock per row)
        s.text(GX - 104, y + CH / 2 - 3, f"x[{i}]", 14.5, anchor="end", weight="bold", color=GR)
        s.text(GX - 104, y + CH / 2 + 14, f"입력 채널 {i}", 11.5, anchor="end", color="#666666")
        if i:
            s.arrow(GX - 100, y + CH / 2, GX - 83, y + CH / 2, "g", 2)
            s.rect(GX - 80, y + CH / 2 - 14, 56, 28, "#e4f1df", GR, 1.4, 4)
            s.text(GX - 52, y + CH / 2 + 5, f"지연 {i}", 12.5, anchor="middle", weight="bold", color="#2c6a26")
            s.arrow(GX - 24, y + CH / 2, GX - 3, y + CH / 2, "g", 2)
        else:
            s.arrow(GX - 100, y + CH / 2, GX - 3, y + CH / 2, "g", 2)
        for j in range(4):
            x = GX + j * (CW + GP)
            s.rect(x, y, CW, CH, BL, BD, 1.4, 6)
            s.text(x + CW / 2, y + 24, f"w[{i}][{j}]", 13, anchor="middle", weight="bold", color="#1d3f6b")
            s.text(x + CW / 2, y + 44, "× 그리고 +", 11.5, anchor="middle", color="#444444")
            if j < 3:
                s.arrow(x + CW + 2, y + CH / 2, x + CW + GP - 3, y + CH / 2, "g", 2)
            if i < 3:
                s.arrow(x + CW / 2, y + CH + 2, x + CW / 2, y + CH + GP - 3, "o", 2)
    yb = GY + 4 * (CH + GP) - GP
    #### JO changed (2026-12-24): the output deskew: column j's sum comes out j clocks late, so it is delayed 3 - j more and
    #### the four reach the acc buffer in the same clock
    for j in range(4):
        x = GX + j * (CW + GP) + CW / 2
        if j < 3:
            s.arrow(x, yb + 2, x, yb + 15, "o", 2)
            s.rect(x - 28, yb + 17, 56, 26, "#fde5cc", OR, 1.4, 4)
            s.text(x, yb + 35, f"지연 {3 - j}", 12.5, anchor="middle", weight="bold", color="#8a4a08")
            s.arrow(x, yb + 43, x, yb + 59, "o", 2)
        else:
            s.arrow(x, yb + 2, x, yb + 59, "o", 2)
        s.text(x + 10, yb + 56, f"y[{j}]", 12.5, weight="bold", color=OR)
    gw = 4 * CW + 3 * GP
    s.rect(GX, yb + 61, gw, 30, "#eeeeee", "#777777", 1.4, 5)
    s.text(GX + gw / 2, yb + 81, "acc buffer: y[0] – y[3]이 같은 clock에 들어간다", 12.5, anchor="middle", weight="bold")
    s.text(44, yb + 114, "y[j] = x[0]·w[0][j] + x[1]·w[1][j] + x[2]·w[2][j] + x[3]·w[3][j]   (지연의 단위는 clock)", 12.5, color="#444444")
    yb += 44
    s.line(60, yb + 92, 70, yb + 92, GR, 2.4)
    s.text(76, yb + 96, "입력: 옆 칸으로 한 clock에 한 칸", 12.5, color="#444444")
    s.line(300, yb + 92, 310, yb + 92, OR, 2.4)
    s.text(316, yb + 96, "합: 아래 칸으로 내려가며 더해진다", 12.5, color="#444444")
    # one cell
    py = yb + 116
    s.text(44, py, "계산 칸 하나 = DSP 하나", 14.5, weight="bold")
    s.rect(210, py + 34, 150, 74, BL, BD, 1.6, 8)
    s.text(285, py + 62, "w (넣어 둔 weight)", 12.5, anchor="middle", weight="bold", color="#1d3f6b")
    s.text(285, py + 84, "합 + x · w", 14, anchor="middle", weight="bold")
    s.arrow(110, py + 71, 207, py + 71, "g", 2)
    s.text(106, py + 76, "x", 14, anchor="end", weight="bold", color=GR)
    s.arrow(362, py + 71, 440, py + 71, "g", 2)
    s.text(446, py + 76, "x (한 clock 뒤, 옆 칸으로)", 12.5, color=GR)
    s.arrow(285, py + 10, 285, py + 31, "o", 2)
    s.text(295, py + 20, "위 칸의 합", 12.5, color=OR)
    s.arrow(285, py + 110, 285, py + 132, "o", 2)
    s.text(295, py + 130, "아래 칸으로", 12.5, color=OR)
    s.lines(44, py + 158, ["· 합이 한 clock에 한 줄씩 내려가므로 x[i]는 i clock 늦게 넣는다. 열 j의 합은 j clock 늦게 나온다",
                           "· weight는 칸마다 미리 넣어 두고(약 21 clock), 그 뒤에는 픽셀만 흘린다",
                           "· clock마다 새 픽셀이 들어간다: 모든 칸이 동시에 일한다",
                           "· 곱, 더하기, register가 DSP 안에 있고 이웃 칸과만 이어진다: 배선이 짧아 clock이 빠르다"],
            12.5, color="#333333", lh=19)
    # ---------------- right: today's size
    RX = 610
    s.rect(RX, 62, 566, 768, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(RX + 20, 92, "지금 크기: 16 × 16 array 넷 = 32 × 32", 16.5, weight="bold")
    AX, AW, AH = RX + 190, 150, 118
    for k, (yy, blk) in enumerate(((128, "c"), (310, "c + 1"))):
        s.rect(AX + 16, yy + 14, AW, AH, "#eef3fa", BD, 1.3, 6, dash="5,4")
        s.rect(AX, yy, AW, AH, BL, BD, 1.6, 6)
        s.text(AX + AW / 2, yy + 46, "16 × 16 array", 14.5, anchor="middle", weight="bold", color="#1d3f6b")
        s.text(AX + AW / 2, yy + 68, "DSP 256개", 12.5, anchor="middle", color="#333333")
        s.text(AX + AW / 2, yy + 88, f"출력 블록 k", 12, anchor="middle", color="#333333")
        s.text(AX + 16, yy + AH + 32, "점선: 출력 블록 k + 1 (같은 DSP의 둘째 곱)", 12, color="#2f5f98")
        s.arrow(RX + 138, yy + AH / 2, AX - 4, yy + AH / 2, "g", 2.2)
        s.text(RX + 20, yy + AH / 2 - 8, f"입력 블록 {blk}", 13.5, weight="bold", color=GR)
        s.text(RX + 20, yy + AH / 2 + 10, "16 채널", 12, color="#666666")
    s.text(RX + 20, 282, "픽셀 하나의", 12, color="#666666")
    s.text(RX + 20, 299, "입력 32 채널", 12, color="#666666")
    # sums joined
    jx = AX + AW + 150
    s.path(f"M{AX + AW + 18},{128 + AH / 2} L{jx},{128 + AH / 2} L{jx},{263}", OR, 2, arrow="o")
    s.path(f"M{AX + AW + 18},{310 + AH / 2} L{jx},{310 + AH / 2} L{jx},{297}", OR, 2, arrow="o")
    s.add(f'<circle cx="{jx}" cy="279" r="15" fill="#fde5cc" stroke="{OR}" stroke-width="1.6"/>')
    s.text(jx, 285, "+", 19, anchor="middle", weight="bold", color=OR)
    s.arrow(jx + 16, 279, jx + 50, 279, "o", 2)
    s.text(jx + 20, 256, "acc", 13.5, weight="bold", color=OR)
    s.text(jx - 8, 318, "출력 32 채널", 12, anchor="end", color="#666666")
    # DSP packing
    dy = 492
    s.text(RX + 20, dy, "DSP 하나로 곱 둘 (packing)", 14.5, weight="bold")
    s.rect(RX + 190, dy + 22, 220, 64, BL, BD, 1.6, 8)
    s.text(RX + 300, dy + 48, "(w[k + 1] · 2¹⁹ + w[k]) × x", 13.5, anchor="middle", weight="bold")
    s.text(RX + 300, dy + 70, "곱셈 한 번", 12, anchor="middle", color="#444444")
    s.arrow(RX + 120, dy + 54, RX + 187, dy + 54, "g", 2)
    s.text(RX + 20, dy + 50, "x (같이 씀)", 12.5, color=GR)
    s.text(RX + 20, dy + 68, "w[k], w[k + 1]", 12.5, color="#1d3f6b")
    s.arrow(RX + 412, dy + 54, RX + 446, dy + 54, "o", 2)
    s.lines(RX + 452, dy + 44, ["아래 19 bit: x · w[k]", "그 위: x · w[k + 1]"], 12.5, color="#333333", lh=19)
    # numbers
    ny = 604
    for k, (a, b, c) in enumerate((("한 clock의 곱", "1,024", "DSP 512개 × 곱 2"),
                                   ("GEMM clock", "579.41 MHz", "나머지 블록은 403.07 MHz"),
                                   ("한 clock에", "1 픽셀", "입력 32 → 출력 32 채널"))):
        x = RX + 20 + k * 180
        s.rect(x, ny, 166, 92, "#ffffff", "#b9c0c9", 1.2, 8)
        s.text(x + 14, ny + 24, a, 12.5, color="#444444")
        s.text(x + 14, ny + 56, b, 22, weight="bold")
        s.text(x + 14, ny + 78, c, 12, color="#555555")
    s.lines(RX + 20, ny + 118, ["· 위아래 array는 실제로 둘이고, 좌우(k, k + 1)는 같은 DSP가 한다",
                                "· GEMM만 빠른 clock으로 돌고, 나머지와는 FIFO로 잇는다 (서로 다른 clock)",
                                "· 채널이 32의 배수가 아니면 다 쓰지 못한다 (conv0, depthwise)"],
            12.5, color="#333333", lh=19)
    #### JO added (2026-12-24): the main point, set apart: a cell connects to its neighbours only, so the longest wire does
    #### not grow with the array (16 x 16 on the GEMM clock and 32 x 32 both run at 579.41 MHz)
    KY = 846
    s.rect(24, KY, 1152, 174, "#fff6d6", "#c9a400", 2, 10)
    s.text(44, KY + 32, "핵심: 칸은 이웃 칸과만 이어진다 → array를 키워도 가장 긴 배선이 늘지 않는다 → clock이 그대로다", 18, weight="bold")
    # broadcast: one input to every multiplier
    bx0, by0 = 44, KY + 58
    s.text(bx0, by0 + 6, "뿌리는 방식 (HLS GEMM)", 14, weight="bold", color="#9a2a1f")
    s.add(f'<circle cx="{bx0 + 12}" cy="{by0 + 58}" r="6" fill="{GR}"/>')
    for k in range(8):
        cx = bx0 + 60 + k * 38
        s.path(f"M{bx0 + 18},{by0 + 58} Q{(bx0 + 18 + cx + 13) / 2},{by0 + 16 - k * 1.5} {cx + 13},{by0 + 44}", "#c0392b", 1.3)
        s.rect(cx, by0 + 46, 26, 24, BL, BD, 1.2, 3)
        s.text(cx + 13, by0 + 63, "×", 13, anchor="middle")
    s.text(bx0, by0 + 96, "입력 하나가 모든 곱셈기로 간다:", 12.5, color="#333333")
    s.text(bx0, by0 + 113, "크기를 키우면 배선이 길어지고 clock이 느려진다", 12.5, color="#333333")
    # systolic: neighbours only
    sx0 = 420
    s.text(sx0, by0 + 6, "systolic array", 14, weight="bold", color="#2c6a26")
    s.add(f'<circle cx="{sx0 + 12}" cy="{by0 + 58}" r="6" fill="{GR}"/>')
    for k in range(8):
        cx = sx0 + 44 + k * 40
        s.arrow(cx - 20 if k else sx0 + 19, by0 + 58, cx - 2, by0 + 58, "g", 1.8)
        s.rect(cx, by0 + 46, 20, 24, BL, BD, 1.2, 3)
        s.text(cx + 10, by0 + 63, "×", 13, anchor="middle")
    s.text(sx0, by0 + 96, "옆 칸으로만 간다:", 12.5, color="#333333")
    s.text(sx0, by0 + 113, "가장 긴 배선은 칸 하나 거리, 크기와 상관없다", 12.5, color="#333333")
    # what it gave
    ex = 800
    s.text(ex, by0 + 6, "키워도 같은 clock", 14, weight="bold")
    for k, (a_, b_) in enumerate((("16 × 16  (곱 256, DSP 256)", "579.41 MHz"), ("32 × 32  (곱 1,024, DSP 512)", "579.41 MHz"))):
        yy = by0 + 22 + k * 44
        s.rect(ex, yy, 356, 38, "#ffffff", "#b9c0c9", 1.2, 6)
        s.text(ex + 14, yy + 25, a_, 14, color="#333333")
        s.text(ex + 342, yy + 26, b_, 18, anchor="end", weight="bold")
    return s


#### JO added (2026-12-25): important method 3, the RTL load / store DMA: requests sent ahead (the rows' DRAM round trips overlap)
#### and two HP ports (two lanes at once). Values: docs/evta_dma.md §1, §4, §5, docs/evta_gemm_2clk.md §9.4
@fig(12, "rtl_dma")
def f12():
    #### JO changed (2026-12-25): one picture: requests sent ahead + ping-pong halves = the next block is fetched while the
    #### compute works. The two HP ports are one line of text
    s = Svg(1200, 866, "load / store를 RTL로: compute가 일하는 동안 다음 데이터를 미리 가져온다 (SAVTA 기본판)")
    RQ, WT = "#2f5f98", "#d9dde3"
    DA, DB = "#4f9a46", "#a5d39e"        # data into half A / B
    CA, CB = "#3f73b5", "#a9c3e6"        # compute on half A / B
    s.rect(24, 62, 1152, 540, "#fafbfc", "#c9ced6", 1.2, 10)
    X0, CWd, RW, WW, DW = 330, 220, 10, 56, 44

    def piece(x, y, w, h, fill, label=None, col="#ffffff", size=12):
        s.rect(x, y, w, h, fill, "#ffffff", 1, 2)
        if label:
            s.text(x + w / 2, y + h / 2 + 4.5, label, size, anchor="middle", weight="bold", color=col)

    # ---------------- before: HLS load, one buffer
    y = 122
    s.text(X0, y - 12, "앞서: HLS load, buffer 하나", 14.5, weight="bold", color="#9a2a1f")
    s.text(X0 + 214, y - 12, "compute가 다 쓴 뒤에 읽기 시작하고, 요청 하나마다 기다린다", 12.5, color="#555555")
    s.text(X0 - 8, y + 19, "compute", 12, anchor="end", color="#444444")
    s.text(X0 - 8, y + 55, "load", 12, anchor="end", color="#444444")
    piece(X0, y, CWd, 30, CA, "묶음 0 계산")
    x = X0 + CWd
    for k in range(3):
        piece(x, y + 38, RW, 26, RQ)
        piece(x + RW, y + 38, WW, 26, WT, "기다림", "#555555", 11)
        piece(x + RW + WW, y + 38, DW, 26, DA, f"{k}", size=11)
        x += RW + WW + DW
    s.text((X0 + CWd + x) / 2, y + 82, "입력 채널 묶음 1을 읽는 동안 compute는 쉰다", 12, anchor="middle", color="#9a2a1f")
    piece(x, y, CWd, 30, CA, "묶음 1 계산")
    hls_end = x + CWd
    # ---------------- now: RTL load, ping-pong halves
    y = 268
    s.text(X0, y - 12, "지금: RTL load, ping-pong buffer", 14.5, weight="bold", color="#2c6a26")
    s.text(X0 - 8, y + 19, "compute", 12, anchor="end", color="#444444")
    s.text(X0 - 8, y + 58, "요청", 12, anchor="end", color="#444444")
    s.text(X0 - 8, y + 96, "기다림", 12, anchor="end", color="#444444")
    s.text(X0 - 8, y + 149, "데이터", 12, anchor="end", color="#444444")
    for b in range(3):
        cx = X0 + b * CWd
        half = "AB"[b % 2]
        piece(cx, y, CWd, 30, CA if b % 2 == 0 else CB, f"묶음 {b} 계산 · 반쪽 {half}", "#ffffff" if b % 2 == 0 else "#1d3f6b")
        nh = "AB"[(b + 1) % 2]
        dcol = DA if (b + 1) % 2 == 0 else DB
        tcol = "#ffffff" if (b + 1) % 2 == 0 else "#1f4f1a"
        d0 = cx + 82
        for k in range(3):
            rx = cx + 16 + k * (RW + 2)
            piece(rx, y + 44, RW, 20, RQ)
            ds = d0 + k * DW
            piece(rx + RW, y + 72 + k * 16, ds - rx - RW, 13, WT)
            piece(ds, y + 130, DW, 28, dcol, f"{k}", tcol, 11)
            s.line(ds, y + 72 + k * 16 + 13, ds, y + 130, "#8a9099", 1, dash="3,3")
        s.text(d0 + 1.5 * DW, y + 176, f"묶음 {b + 1} → 반쪽 {nh}", 12, anchor="middle", weight="bold", color="#2c6a26")
        if b < 2:
            # the fetched block is used right away by the next compute
            xe = d0 + 3 * DW
            s.path(f"M{xe + 2},{y + 144} L{cx + CWd + 26},{y + 144} L{cx + CWd + 26},{y + 34}", "#3c8a35", 1.6, arrow="g")
    rtl_end = X0 + 2 * CWd
    # the same point (end of compute 1) in both
    s.line(hls_end, 122 - 4, hls_end, 268 - 34, "#888888", 1.2, dash="5,4")
    s.line(rtl_end, 268 - 26, rtl_end, 268 - 2, "#2c6a26", 1.6)
    s.line(rtl_end, 268 - 34, hls_end, 268 - 34, "#888888", 1.2, dash="5,4")
    s.line(rtl_end, 268 - 40, rtl_end, 268 - 28, "#888888", 1.2)
    s.text((rtl_end + hls_end) / 2, 268 - 40, "묶음 1의 계산이 끝나는 때가 이만큼 당겨진다", 12.5, anchor="middle", weight="bold")
    # ---------------- left column: the two halves
    hx, hy = 44, 262
    s.text(hx, hy + 6, "입력 buffer", 13, weight="bold", color="#444444")
    s.rect(hx, hy + 16, 130, 40, CA, "#2f5f98", 1.4, 5)
    s.text(hx + 65, hy + 41, "반쪽 A", 13, anchor="middle", weight="bold", color="#ffffff")
    s.rect(hx, hy + 60, 130, 40, DB, "#3c8a35", 1.4, 5)
    s.text(hx + 65, hy + 85, "반쪽 B", 13, anchor="middle", weight="bold", color="#1f4f1a")
    s.arrow(hx + 132, hy + 36, hx + 160, hy + 36, "a", 2)
    s.text(hx + 164, hy + 40, "compute가 읽음", 11.5, color="#2f5f98")
    s.arrow(hx + 160, hy + 80, hx + 132, hy + 80, "g", 2)
    s.text(hx + 164, hy + 84, "load가 채움", 11.5, color="#2c6a26")
    s.text(hx, hy + 122, "다음 묶음에서는 서로 바뀐다", 12, color="#555555")
    # ---------------- two reasons
    ny = 492
    s.text(44, ny - 24, "입력 채널 묶음 = tile 하나의 입력 가운데 한 번에 읽어 GEMM에 넣는 32 채널.  run(conv 하나) > tile > 입력 채널 묶음 > 요청(4 KB까지)", 12.3, color="#444444")
    s.text(44, ny, "미리 가져올 수 있는 까닭 둘", 14, weight="bold")
    s.text(44, ny + 24, "· ping-pong buffer: compute가 쓰지 않는 반쪽이 있어서, compute가 끝나기 전에 다음 입력 채널 묶음을 써 넣어도 된다", 12.8, color="#333333")
    s.text(44, ny + 45, "· RTL load: 데이터를 기다리지 않고 다음 요청을 보낸다(16개까지). 요청마다 들던 DRAM 왕복 기다림(약 250 ns)이 서로 겹친다", 12.8, color="#333333")
    s.text(44, ny + 66, "· store도 같다: compute가 out buffer의 한 page에 쓰는 동안 다른 page를 내보내고, 쓰기 응답을 기다리지 않고 다음 것을 쓴다", 12.8, color="#333333")
    for lx, col, t in ((44, RQ, "요청 (주소를 보냄)"), (212, WT, "기다림 (DRAM 왕복)"), (384, DA, "데이터 (요청 하나의 몫, 4 KB까지)")):
        s.rect(lx, 582 - 7, 16, 13, col, "#999999", 0.8, 2)
        s.text(lx + 23, 582 + 4, t, 12, color="#444444")
    s.text(1156, 586, "막대 길이는 뜻을 보이려고 그린 것이다 (잰 값은 아래)", 12, anchor="end", color="#777777")
    # ---------------- what it gave
    rows = (("256 B 요청 하나 쓰기 (store)", "116 → 17.4 clock", "시뮬레이션. HLS 쪽은 추정"),
            ("Resnet50Tv 한 장 (RTL load / store)", "58.71 → 54.22 ms", "−7.6 %, 그때의 판"),
            ("VGG16 한 장 (RTL load / store)", "6.66 → 4.98 ms", "−25 %, 그때의 판"),
            ("지금 Resnet50Tv: load, store가", "78 % 가려짐", "차례로 15.69 ms → 겹쳐서 9.69 ms"))
    for k, (a_, b_, c_) in enumerate(rows):
        xx = 24 + k * 291
        s.rect(xx, 616, 279, 82, "#ffffff", "#b9c0c9", 1.2, 8)
        s.text(xx + 14, 638, a_, 12.3, color="#444444")
        s.text(xx + 14, 666, b_, 18, weight="bold")
        s.text(xx + 14, 687, c_, 11.5, color="#777777")
    # ---------------- key strip
    KY = 714
    s.rect(24, KY, 1152, 130, "#fff6d6", "#c9a400", 1.6, 10)
    s.text(44, KY + 32, "핵심: buffer가 둘이고 요청을 미리 보내므로, compute가 일하는 동안 다음 데이터가 와 있다 → compute가 쉬지 않는다", 17, weight="bold")
    s.text(44, KY + 62, "· 언제 보낼지는 token이 정한다: load는 두 묶음 앞의 compute만 기다린다 (token을 앞당겨 겹치기, 10번 방법)", 13, color="#333333")
    s.text(44, KY + 83, "· 같은 방법을 쓰는 곳: 입력 buffer 반쪽 둘, out buffer page 둘, acc buffer 반쪽 둘, weight buffer 고리 셋", 13, color="#333333")
    s.text(44, KY + 104, "· 그리고 HP 포트 둘(HP0, HP3)로 나눠 읽고 써서 대역이 2배다 (weight 읽기 15.95 → 31.78 byte / clock, 시뮬레이션)", 13, color="#333333")
    return s


#### JO added (2026-12-25): important method 8: activations stay in the SAVTA layout between layers, conv + residual + relu + pool
#### in one call. Resnet18 values: docs/evta_runtime_compare.md §1.2 (OMP 1, before any of this); ResNet50 now: f9
@fig(13, "keep_layout")
def f13():
    s = Svg(1200, 800, "layer 사이를 SAVTA 배치 그대로: CPU가 layer 사이에 끼어들지 않는다")
    BL, BD = C["evta"]
    CF, CS = "#fbe3df", "#c0392b"
    # ---------------- top: the flow between two convs
    s.rect(24, 62, 1152, 300, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 92, "앞서: conv마다 CPU가 배치를 바꾸고, 더하기와 relu도 CPU가 한다", 15, weight="bold", color="#9a2a1f")
    bw, bh, gap, x0, y = 156, 56, 22, 60, 108
    old = (("SAVTA", "conv", 0), ("CPU", "transpose", 1), ("CPU", "residual 더하기", 1), ("CPU", "relu", 1), ("CPU", "transpose", 1), ("SAVTA", "다음 conv", 0))
    sub = ("", "SAVTA 배치 → NHWC", "", "", "NHWC → SAVTA 배치", "")
    for k, (who, what, cpu) in enumerate(old):
        x = x0 + k * (bw + gap)
        s.rect(x, y, bw, bh, CF if cpu else BL, CS if cpu else BD, 1.5, 7)
        s.text(x + bw / 2, y + 23, who, 11.5, anchor="middle", color="#9a2a1f" if cpu else "#2f5f98")
        s.text(x + bw / 2, y + 43, what, 14, anchor="middle", weight="bold", color="#7a1f15" if cpu else "#1d3f6b")
        if sub[k]:
            s.text(x + bw / 2, y + bh + 16, sub[k], 11.5, anchor="middle", color="#9a2a1f")
        if k < 5:
            s.arrow(x + bw + 2, y + bh / 2, x + bw + gap - 3, y + bh / 2, "k", 1.8)
    xa, xb = x0 + bw + gap, x0 + 5 * (bw + gap) - gap
    s.line(xa, y + bh + 26, xb, y + bh + 26, CS, 1.4)
    s.line(xa, y + bh + 21, xa, y + bh + 31, CS, 1.4)
    s.line(xb, y + bh + 21, xb, y + bh + 31, CS, 1.4)
    s.text((xa + xb) / 2, y + bh + 44, "이 동안 SAVTA는 쉰다. activation 전체를 CPU가 두 번 옮겨 적는다", 12.5, anchor="middle", color="#9a2a1f")
    y = 262
    s.text(44, y - 18, "지금: 한 호출로 끝내고, 결과를 SAVTA 배치 그대로 DRAM에 둔다", 15, weight="bold", color="#2c6a26")
    w1 = 3 * bw + 2 * gap - 60
    s.rect(x0, y, w1, bh, BL, BD, 1.5, 7)
    s.text(x0 + w1 / 2, y + 23, "SAVTA (한 호출)", 11.5, anchor="middle", color="#2f5f98")
    s.text(x0 + w1 / 2, y + 43, "conv + residual 더하기 + relu (+ max pool)", 14, anchor="middle", weight="bold", color="#1d3f6b")
    x2 = x0 + 5 * (bw + gap)
    s.arrow(x0 + w1 + 3, y + bh / 2, x2 - 3, y + bh / 2, "g", 2.2)
    s.text((x0 + w1 + x2) / 2, y + bh / 2 - 9, "DRAM에 SAVTA 배치 그대로", 12.5, anchor="middle", weight="bold", color="#2c6a26")
    s.text((x0 + w1 + x2) / 2, y + bh / 2 + 19, "transpose 없음, CPU 일 없음", 12, anchor="middle", color="#2c6a26")
    s.rect(x2, y, bw, bh, BL, BD, 1.5, 7)
    s.text(x2 + bw / 2, y + 23, "SAVTA", 11.5, anchor="middle", color="#2f5f98")
    s.text(x2 + bw / 2, y + 43, "다음 conv", 14, anchor="middle", weight="bold", color="#1d3f6b")
    s.text(x0, y + bh + 20, "relu는 결과를 int8로 줄일 때 같이 하고(2번), residual 더하기와 max pool은 store가 DRAM에 쓰면서 한다(6번)", 12.3, color="#444444")
    # ---------------- bottom left: the two layouts
    s.rect(24, 376, 560, 262, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 406, "배치 둘: 같은 데이터, 줄 세우는 순서가 다르다", 15.5, weight="bold")
    cols = ("#4a7fc0", "#5aa651", "#d98a2b", "#8a63b5")
    cw = 30
    for row, (nm, desc) in enumerate((("NHWC", "픽셀마다 모든 채널을 이어 둔다 (CPU 쪽 순서)"), ("SAVTA 배치", "채널 16개 묶음마다 그림 한 장을 이어 둔다 (GEMM이 받는 순서)"))):
        yy = 430 + row * 86
        s.text(44, yy + 8, nm, 13.5, weight="bold")
        s.text(44 + (56 if row == 0 else 88), yy + 8, desc, 12, color="#555555")
        for k in range(16):
            pix, blk = (k // 4, k % 4) if row == 0 else (k % 4, k // 4)
            s.rect(48 + k * cw + (k // 4) * 8, yy + 18, cw - 2, 26, cols[blk], "#ffffff", 1, 3)
            s.text(48 + k * cw + (k // 4) * 8 + cw / 2 - 1, yy + 36, f"p{pix}", 11.5, anchor="middle", weight="bold", color="#ffffff")
        for g in range(4):
            gx = 48 + g * 4 * cw + g * 8
            s.text(gx + 2 * cw - 1, yy + 60, f"픽셀 {g}" if row == 0 else f"채널 묶음 {g}", 11, anchor="middle", color="#666666")
    s.text(44, 612, "색 = 채널 16개 묶음,  p = 픽셀.  배치를 바꾸는 일(transpose)은 activation 전체를 다시 줄 세우는 복사다", 12, color="#444444")
    # ---------------- bottom right: what this method alone gave, on one model and one bitstream
    #### JO changed (2026-12-26): the steps of this method on Resnet18 (systolic 400 MHz, one core, docs/resnet18_optimization.md
    #### 0 / 2.3 / 3.1 - 3.3): 148.7 -> 91.1 -> 67.1 -> 52.5 ms. Only the first bar has a per-call breakdown (2.3), so only it is
    #### coloured; the later bars are the measured totals with the measured difference beside them. Was: Resnet18 148.9 ms
    #### against today's ResNet50 9.69 ms (another model and bitstream: only the shares could be compared)
    s.rect(596, 376, 580, 262, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(616, 406, "이 방법만 넣었을 때: Resnet18 한 장", 15.5, weight="bold")
    s.text(1156, 406, "148.7 → 52.5 ms (−65 %)", 15.5, anchor="end", weight="bold", color="#2c6a26")
    s.text(616, 425, "같은 판(systolic 400 MHz), CPU 1 core, 하드웨어는 그대로. 첫 막대의 색은 호출별로 잰 시간이다", 11.8, color="#555555")
    BX, PXM, BH = 742, 230 / 148.7, 22
    segs = (("SAVTA conv", 32.2, "#4a7fc0"), ("transpose", 66.1, "#c0392b"), ("더하기, relu", 24.7, "#d9695c"), ("max pool", 12.8, "#e8a39a"), ("그 밖", 12.9, "#b9bec6"))
    rows = (("넣기 전", 148.7, None, None), ("배치 그대로", 91.1, "−57.6 ms", "layer 사이 transpose가 없어짐"),
            ("+ 더하기, relu를 한 호출로", 67.1, "−24.0 ms", "CPU의 더하기와 relu가 없어짐"),
            ("+ max pool도 SAVTA로", 52.5, "−14.6 ms", "CPU의 max pool이 없어짐"))
    for r, (nm, v, d, why) in enumerate(rows):
        yy = 440 + r * 41
        s.text(BX - 8, yy + 16, nm, 12, anchor="end", weight="bold" if r else "normal", color="#333333")
        if r == 0:
            x = BX
            for _, sv, col in segs:
                s.rect(x, yy, sv * PXM, BH, col, "#ffffff", 1, 2)
                x += sv * PXM
        else:
            s.rect(BX, yy, v * PXM, BH, "#9aa3ae", "#ffffff", 1, 2)
            s.rect(BX, yy, 32.2 * PXM, BH, "#4a7fc0", "#ffffff", 1, 2)
        s.text(BX + v * PXM + 6, yy + 16, f"{v:.1f}", 12.5, weight="bold", color="#222222")
        if d:
            s.text(940, yy + 10, d, 13, weight="bold", color="#2c6a26")
            s.text(940, yy + 25, why, 11.3, color="#444444")
    lx = 616
    for nm, sv, col in segs:
        s.rect(lx, 603, 11, 11, col, "none", 0, 2)
        lab = f"{nm} {sv:.1f}"
        s.text(lx + 15, 613, lab, 11.3, color="#444444")
        lx += 15 + tw(lab, 11.3) + 14
    s.text(616, 630, "파란 부분(SAVTA가 conv를 계산, 약 32 ms)은 그대로다. 줄어든 것은 모두 CPU가 layer 사이에서 하던 일이다", 11.8, color="#333333")
    # ---------------- key strip
    KY = 654
    s.rect(24, KY, 1152, 124, "#fff6d6", "#c9a400", 1.6, 10)
    s.text(44, KY + 32, "핵심: 데이터가 SAVTA 배치로 DRAM에 머문다 → layer 사이에 CPU 일이 없다 → SAVTA가 쉬지 않고 다음 layer로 간다", 17, weight="bold")
    s.text(44, KY + 62, "· 컴파일러가 한다: SAVTA conv끼리 이어진 곳을 찾아 transpose를 내지 않고, 뒤따르는 더하기 / relu / pool을 conv 호출 하나에 묶는다", 13, color="#333333")
    s.text(44, KY + 83, "· 지금은 SAVTA가 일하는 몫이 94 %다 (ResNet50 한 장 9.69 ms 가운데 9.12 ms). 넣기 전의 Resnet18에서는 22 %였다", 13, color="#333333")
    s.text(44, KY + 104, "· 이것이 되어야 run을 이어 보내고 겹칠 수 있다(10번): layer 사이에 CPU 일이 있으면 SAVTA가 거기서 멈춘다", 13, color="#333333")
    return s


#### JO added (2026-12-25): method 12, the conv schedule search (tile and virtual thread per conv shape, measured on the board)
@fig(14, "sched_search")
def f14():
    s = Svg(1200, 850, "conv schedule 탐색: 모양마다 tile과 thread를 보드에서 재서 고른다")
    BL, BD = C["evta"]
    PY, PH = 62, 400
    # ---------------- 1: what a tile and a thread are
    s.rect(24, PY, 380, PH, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(40, PY + 30, "① tile과 thread가 정하는 것", 15.5, weight="bold")
    s.text(40, PY + 52, "같은 56 × 56 출력을 자르는 두 가지", 12.5, color="#555555")
    G = 132
    for k, (nm, n_r, n_c, l1, l2) in enumerate((("8 × 56 tile 7개", 7, 1, "load 한 번이 길다", "load와 계산이 자주 번갈아 겹친다"),
                                                 ("28 × 28 tile 4개", 2, 2, "tile 수가 적다", "경계를 다시 읽는 양이 적다"))):
        gx, gy = 52 + k * 188, PY + 66
        s.rect(gx, gy, G, G, "#ffffff", BD, 1.6)
        for r in range(n_r):
            for c in range(n_c):
                s.rect(gx + c * G / n_c + 2, gy + r * G / n_r + 2, G / n_c - 4, G / n_r - 4, BL, BD, 1, 2)
        s.text(gx + G / 2, gy + G + 18, nm, 12.5, anchor="middle", weight="bold", color="#1d3f6b")
        s.text(gx + G / 2, gy + G + 36, l1, 11.5, anchor="middle", color="#444444")
        s.text(gx + G / 2, gy + G + 52, l2, 11.5, anchor="middle", color="#444444")
    ty = PY + 278
    s.text(40, ty, "thread = SAVTA 안의 buffer를 나누는 구획 (CPU 것이 아니다)", 12, weight="bold")
    for k, (nm, parts) in enumerate((("thread 1", ("buffer 전체: 큰 tile이 들어간다",)), ("thread 2", ("thread 0: 계산 중", "thread 1: 다음 것 load")))):
        yy = ty + 14 + k * 38
        s.text(40, yy + 19, nm, 12, weight="bold")
        w = 276 / len(parts)
        for j, lab in enumerate(parts):
            s.rect(108 + j * w, yy, w - 3, 28, BL if j == 0 else "#e2f1dc", BD if j == 0 else "#4c8f43", 1.3, 4)
            s.text(108 + j * w + w / 2 - 1, yy + 19, lab, 11.3, anchor="middle", color="#1d3f6b" if j == 0 else "#2c6a26")
    s.text(40, ty + 106, "thread 2는 buffer가 반이라 tile도 반까지만 들어간다", 11.8, color="#444444")
    # ---------------- 2: why each layer can be searched alone
    X2 = 416
    s.rect(X2, PY, 368, PH, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(X2 + 16, PY + 30, "② layer마다 따로 찾아도 되는 까닭", 15.5, weight="bold")
    s.text(X2 + 16, PY + 52, "tile은 SAVTA 안에 올릴 때만 있는 단위다", 12.5, color="#555555")
    cx = X2 + 184

    def layer(yy, nm, n_r, n_c):
        s.rect(X2 + 34, yy, 300, 78, "#eef4fb", BD, 1.4, 8)
        s.text(X2 + 48, yy + 24, nm, 13, weight="bold", color="#1d3f6b")
        s.text(X2 + 48, yy + 44, "SAVTA: 자기 tile대로", 11.5, color="#2f5f98")
        s.text(X2 + 48, yy + 60, "읽고 계산하고 쓴다", 11.5, color="#2f5f98")
        g, gx, gy = 58, X2 + 256, yy + 10
        for r in range(n_r):
            for c in range(n_c):
                s.rect(gx + c * g / n_c + 1, gy + r * g / n_r + 1, g / n_c - 2, g / n_r - 2, BL, BD, 1, 1)

    layer(PY + 68, "layer A  (tile 2 × 2)", 2, 2)
    s.arrow(cx, PY + 148, cx, PY + 176, "g", 2)
    s.rect(X2 + 34, PY + 178, 300, 64, "#e2f1dc", "#4c8f43", 1.5, 8)
    s.text(X2 + 48, PY + 202, "DRAM: 출력 전체가 한 덩어리", 13, weight="bold", color="#2c6a26")
    s.text(X2 + 48, PY + 222, "tile 경계는 남지 않는다", 11.8, color="#2c6a26")
    s.rect(X2 + 257, PY + 181, 58, 58, "#ffffff", "#4c8f43", 1.3, 1)
    s.arrow(cx, PY + 244, cx, PY + 272, "g", 2)
    layer(PY + 274, "layer B  (tile 7줄)", 7, 1)
    s.text(X2 + 16, PY + 370, "→ A를 어떻게 잘랐든 B가 읽는 것은 같다.", 12, weight="bold", color="#333333")
    s.text(X2 + 16, PY + 388, "    그래서 모양마다 따로 재서 고른다", 12, weight="bold", color="#333333")
    # ---------------- 3: the search
    X3 = 796
    s.rect(X3, PY, 380, PH, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(X3 + 16, PY + 30, "③ 찾는 법: 실행 한 번에 모양마다 후보 하나씩", 15.5, weight="bold")
    s.text(X3 + 16, PY + 52, "칸 = 후보 (thread, tile 높이, tile 너비) 하나", 12.5, color="#555555")
    NR, NC, cw, ch, gx, gy = 7, 14, 17, 20, X3 + 122, PY + 84
    best = (9, 3, 11, 6, 3, 12, 5)
    hi = 6
    names = ("56, 56, 64 → 64, 3 × 3", "56, 56, 64 → 256, 1 × 1", "28, 28, 128 → 512, 1 × 1", "28, 28, 512 → 128, 1 × 1", "14, 14, 256 → 1024, 1 × 1", "14, 14, 256 → 256, 3 × 3", "…")
    s.text(gx + NC * cw / 2, gy - 10, "보드 실행 1, 2, 3, … (가장 긴 후보 목록만큼)", 11.3, anchor="middle", color="#555555")
    s.rect(gx + hi * cw - 2, gy - 4, cw + 2, NR * ch + 8, "#fff6d6", "#c9a400", 1.6, 3)
    for r in range(NR):
        s.text(gx - 8, gy + r * ch + 14, names[r], 10.3, anchor="end", color="#333333")
        if r == NR - 1:
            continue
        for c in range(NC):
            b = c == best[r]
            s.rect(gx + c * cw + 2, gy + r * ch + 3, cw - 4, ch - 6, "#4c8f43" if b else ("#9db9dc" if c == hi else "#dfe6ee"), "#2c6a26" if b else "#9aa6b4", 1, 2)
    s.text(gx + hi * cw + cw / 2, gy + NR * ch + 22, "실행 하나", 11.5, anchor="middle", weight="bold", color="#8a6d00")
    s.text(X3 + 16, PY + 262, "모양 (입력 H, W, 채널 → 출력 채널, kernel)마다 값이 하나", 11.5, color="#555555")
    yy = PY + 290
    for k, ln in enumerate(("· ResNet50: conv 53개, 모양 23개, 후보는 모양마다 4–44개",
                            "· 실행 44번이면 모든 후보를 잰다 (묶어 찾으면 44의 23제곱)",
                            "· 모양마다 가장 빠른 후보(초록)를 고른다",
                            "· 고른 값을 실제 실행에 넣어 다시 잰다 (아래 오른쪽).",
                            "  모든 conv 출력이 byte까지 같은지도 본다")):
        s.text(X3 + 16, yy + k * 19, ln, 12, color="#333333")
    # ---------------- bottom left: thread 1 against thread 2 (board, ResNet50, the default bitstream _tcf_cr_fr, 2026-12-25)
    QY, QH = 476, 222
    s.rect(24, QY, 566, QH, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(40, QY + 30, "잰 결과 1: thread 2는 3 × 3 conv에서 여전히 필요하다", 15.5, weight="bold")
    s.text(40, QY + 51, "ResNet50 한 장에서 그 종류 conv의 시간 합 (ms). 모양마다 가장 빠른 tile을 골랐을 때", 12, color="#555555")
    rows = (("3 × 3 conv (모양 7개)", 4.979, 3.613, "thread 1이 38 % 느리다"), ("1 × 1 conv (모양 15개)", 5.695, 5.575, "thread 1이 2 % 느리다"))
    bx, bw_ = 112, 250 / 5.695
    for k, (nm, v1, v2, note) in enumerate(rows):
        yy = QY + 66 + k * 68
        s.text(40, yy + 12, nm, 12.5, weight="bold")
        for j, (lab, v, col) in enumerate((("thread 1", v1, "#c9ced6"), ("thread 2", v2, "#4a7fc0"))):
            s.rect(bx, yy + 18 + j * 22, v * bw_, 18, col, "#ffffff", 1, 2)
            s.text(bx - 6, yy + 32 + j * 22, lab, 11, anchor="end", color="#555555")
            s.text(bx + v * bw_ + 6, yy + 32 + j * 22, f"{v:.2f}", 11.5, weight="bold" if j else "normal", color="#1d3f6b" if j else "#555555")
        s.text(bx + 300, yy + 43, note, 12.3, weight="bold", color="#9a2a1f" if k == 0 else "#555555")
    s.text(40, QY + 208, "1 × 1은 입력 반쪽과 weight ring이 thread 1 안에서도 겹친다. 3 × 3은 weight ring이 없다", 11.8, color="#444444")
    # ---------------- bottom right: the picked values in the real run
    RX = 602
    s.rect(RX, QY, 574, QH, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(RX + 16, QY + 30, "잰 결과 2: conv 하나만 재서 고르면 run 사이 겹침을 놓친다", 15.5, weight="bold")
    s.text(RX + 16, QY + 51, "56 × 56, 64 → 256, 1 × 1 conv의 tile만 바꿔 실제 한 장을 잰 값 (thread 2)", 12, color="#555555")
    cx1, cx2, cx3 = RX + 16, RX + 300, RX + 440
    hy = QY + 76
    s.rect(RX + 10, hy - 16, 554, 24, "#e9edf2", "#c9ced6", 1, 3)
    s.text(cx1, hy, "tile", 12, weight="bold")
    s.text(cx2, hy, "run의 명령 수", 12, weight="bold")
    s.text(cx3, hy, "실제 한 장 (ms)", 12, weight="bold")
    tab = (("7 × 28 (새 값)", "540", "9.84", "#2c6a26"),
           ("4 × 28 (예전 값)", "936", "9.98", "#333333"),
           ("1 × 56 (conv 하나만 재면 가장 빠름)", "1,188", "10.37", "#9a2a1f"))
    for k, (a, b, c_, col) in enumerate(tab):
        yy = hy + 26 + k * 24
        s.text(cx1, yy, a, 12.3)
        s.text(cx2, yy, b, 12.3)
        s.text(cx3, yy, c_, 12.8, weight="bold", color=col)
    s.line(RX + 10, hy + 86, RX + 564, hy + 86, "#c9ced6", 1)
    s.text(cx1, QY + 184, "· 명령 queue는 512칸이다. run의 명령이 넘치면 fetch가 막혀 다음 run이 늦게 시작한다", 12, color="#333333")
    s.text(cx1, QY + 205, "· 그래서 실제 한 장 시간으로 다시 골랐다. conv 출력 5,300개는 byte까지 같다", 12, color="#333333")
    # ---------------- key strip
    KY = 712
    s.rect(24, KY, 1152, 116, "#fff6d6", "#c9a400", 1.6, 10)
    s.text(44, KY + 32, "핵심: tile과 thread는 식으로 정하지 못한다 → 모양마다 보드에서 재서 고르고, 실제 한 장 시간으로 다시 확인한다", 17, weight="bold")
    s.text(44, KY + 60, "· tile은 load 한 번의 길이, load와 계산이 겹치는 정도, 경계를 다시 읽는 양을 함께 바꾼다. 셋이 서로 반대로 움직인다", 13, color="#333333")
    s.text(44, KY + 81, "· 판이 바뀌면 다시 찾는다. 지금 판에서 모양 8개를 바꿔 ResNet50 9.98 → 9.69 ms (−2.9 %), Resnet18 / ResNet101 / 152도 0.9 – 2.6 % 빨라졌다", 13, color="#333333")
    s.text(44, KY + 102, "· 하드웨어를 바꾸지 않고 얻는다. 컴파일러가 모양별 표(VTASchedules.h)에서 값을 꺼내 bundle에 적는다", 13, color="#333333")
    return s

#### JO added (2026-12-26): every HLS block rewritten in RTL, one card per block: what the HLS did, what the RTL does and the
#### measured gain. The gains are of different kinds (clock, transfer time, area) and were measured on different bitstreams, so
#### they are not added up. Values: docs/evta_systolic.md 8 (GEMM), docs/evta_dma.md / fig 12 (load / store),
#### docs/evta_resource_shrink.md 10 - 11 (compute, fetch)
@fig(15, "hls_to_rtl")
def f15():
    s = Svg(1200, 842, "C++ 코드를 HLS로 변환한 블록을 모두 직접 쓴 RTL (Verilog)로: 블록마다 얻은 것이 다르다")
    HF, HS = C["hls"]
    RF, RS = C["rtl"]
    KIND = {"clk": ("클럭", "#2f5f98", "#dce8f5"), "time": ("전송 시간", "#3c8a35", "#dcefd6"), "area": ("자원", "#c06a10", "#fde5cc")}
    # ---------------- top: the blocks, before and now
    s.rect(24, 62, 1152, 226, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 92, "SAVTA의 블록: 처음에는 모두 C++ 코드를 HLS를 이용해 RTL로 변환한 것, 지금은 모두 직접 쓴 RTL (Verilog)", 15.5, weight="bold")
    blocks = (("fetch", "명령을 읽어 나눠 줌", "fetch_rtl.v", "④"), ("load", "DRAM → buffer", "load_dma.v", "②"),
              ("GEMM", "곱하고 더함", "gemm_sa (systolic)", "①"), ("compute", "명령 해석, ALU", "compute_rtl.v", "③"),
              ("store", "buffer → DRAM", "store_dma.v", "②"))
    bw, gap, x0 = 186, 38, 60
    for row, (lab, yy, fill, stroke, tcol) in enumerate((("처음", 112, HF, HS, "#4a2d6e"), ("지금", 196, RF, RS, "#6b5500"))):
        s.text(x0 - 14, yy + 34, lab, 14, anchor="end", weight="bold", color=tcol)
        for k, (nm, what, fn, num) in enumerate(blocks):
            x = x0 + k * (bw + gap)
            s.rect(x, yy, bw, 56, fill, stroke, 1.5, 7)
            s.text(x + bw / 2, yy + 24, nm, 15, anchor="middle", weight="bold", color=tcol)
            s.text(x + bw / 2, yy + 44, "C++ → HLS  ·  " + what if row == 0 else "Verilog  ·  " + fn, 11.8, anchor="middle", color=tcol)
            if row == 0:
                s.arrow(x + bw / 2, yy + 59, x + bw / 2, 193, "k", 1.6)
                s.text(x + bw / 2 + 10, 187, "카드 " + num, 11.5, color="#555555")
            if k < 4:
                s.arrow(x + bw + 3, yy + 28, x + bw + gap - 4, yy + 28, "k", 1.4)
    s.text(44, 276, "화살표는 일의 차례다. GEMM과 compute는 같은 단계(compute가 GEMM에 일을 시킨다). 바꾼 차례는 ① → ④", 12, color="#555555")
    # ---------------- middle: one card per block
    cards = (
        ("① GEMM", "clk",
         ("입력 하나가 곱셈기 256개로 퍼지고", "16개를 더하는 트리가 한 clock 안에 있다"),
         ("weight는 칸에 두고 입력을 옆 칸으로", "흘린다. 배선이 이웃 칸까지만 간다"),
         "380 → 400 MHz", ("400 MHz에서 못 맞추던 경로 200개 중", "169개가 GEMM 안이었다.", "뒤에 GEMM만 따로 580 MHz까지 올렸다")),
        ("② load / store", "time",
         ("요청 하나를 내고 그것이 끝난 뒤에야", "다음 요청을 낸다. 사이에 빈 clock이 많다"),
         ("요청을 미리 내 두고, HP 포트 둘로", "나눠 읽고 쓴다"),
         "116 → 17.4 clock", ("256 B 쓰기 하나 (시뮬레이션, HLS 쪽은 추정)", "Resnet50Tv 58.71 → 54.22 ms,", "VGG16 6.66 → 4.98 ms (그때의 판)")),
        ("③ compute", "area",
         ("loop마다 16 lane ALU 경로를", "한 벌씩, 두 벌 만든다"),
         ("한 벌을 두 종류의 명령이 같이 쓴다.", "명령 사이에 쓰는 clock도 줄였다"),
         "LUT 59,354 → 48,473", ("같은 프로그램의 clock 수가", "2.5 – 3.5 % 적다 (시뮬레이션)", "BRAM36 243 → 229.5, DSP 605 → 593")),
        ("④ fetch", "area",
         ("명령을 읽어 세 queue로 나누는", "작은 일에 LUT 1,782개를 쓴다"),
         ("buffer에 자리가 있을 때만 읽는", "작은 상태 기계로 다시 썼다"),
         "LUT 1,782 → 375", ("HLS 블록이 없는 판이 됐다:", "전체 LUT 47,731", "(DPU B4096 53,540의 89 %)")),
    )
    cw, cg, cy, chh = 276, 16, 304, 366
    for k, (title, kind, hls, rtl, big, notes) in enumerate(cards):
        x = 24 + k * (cw + cg)
        kn, kc, kf = KIND[kind]
        s.rect(x, cy, cw, chh, "#ffffff", "#b9c0c9", 1.3, 10)
        s.text(x + 16, cy + 30, title, 16.5, weight="bold")
        bwid = tw(kn, 12) + 22
        s.rect(x + cw - 14 - bwid, cy + 13, bwid, 24, kf, kc, 1.2, 12)
        s.text(x + cw - 14 - bwid / 2, cy + 30, kn, 12, anchor="middle", weight="bold", color=kc)
        s.rect(x + 12, cy + 48, cw - 24, 74, HF, "none", 0, 6)
        s.text(x + 22, cy + 68, "HLS에서 (C++ 코드를 RTL로 변환)", 11.5, weight="bold", color="#4a2d6e")
        for m, ln in enumerate(hls):
            s.text(x + 22, cy + 88 + 18 * m, ln, 12, color="#333333")
        s.rect(x + 12, cy + 130, cw - 24, 74, RF, "none", 0, 6)
        s.text(x + 22, cy + 150, "직접 쓴 RTL (Verilog)에서", 11.5, weight="bold", color="#6b5500")
        for m, ln in enumerate(rtl):
            s.text(x + 22, cy + 170 + 18 * m, ln, 12, color="#333333")
        s.text(x + 16, cy + 232, "얻은 것", 11.5, weight="bold", color=kc)
        s.text(x + 16, cy + 268, big, 23 if len(big) < 17 else 20.5, weight="bold", color=kc)
        for m, ln in enumerate(notes):
            s.text(x + 16, cy + 296 + 19 * m, ln, 12, color="#555555")
    # ---------------- key strip
    KY = 686
    s.rect(24, KY, 1152, 132, "#fff6d6", "#c9a400", 1.6, 10)
    s.text(44, KY + 32, "핵심: C++ 코드를 HLS로 변환해 빨리 돌려 보고, 막히는 블록부터 RTL (Verilog)로 바꿨다 → clock 하나, LUT 하나까지 우리가 정한다", 17, weight="bold")
    s.text(44, KY + 60, "· 블록마다 얻은 것이 다르다: GEMM은 클럭, load / store는 전송 시간, compute와 fetch는 자원. 서로 다른 판에서 잰 값이라 더하지 않는다", 13, color="#333333")
    s.text(44, KY + 81, "· compute와 fetch를 바꾼 판은 같은 클럭에서 15개 모델이 0.2 – 2.1 % 짧다 (Resnet50Tv 10.05 → 9.97 ms). 얻은 것은 대부분 자원이다", 13, color="#333333")
    s.text(44, KY + 102, "· 지금 SAVTA에는 HLS로 변환해 만드는 블록이 없다 (모두 Verilog). bitstream을 만들 때 HLS 단계를 건너뛴다", 13, color="#333333")
    return s


#### JO added (2026-12-26): method 2, requantize on the write to out and the bias in the GEMM (docs/resnet18_optimization.md
#### 4.3 - 4.5, docs/resnet50_optimization.md 5.18): how many times a tile's acc buffer is swept, before and now
@fig(16, "requant_bias_in_gemm")
def f16():
    s = Svg(1200, 872, "int8로 줄이는 일과 bias를 GEMM 안에서: 뒤처리로 buffer를 따로 훑지 않는다")
    GF, GS, GT = "#dce8f5", "#2f5f98", "#1f3f66"
    AF, AS, AT = "#fbe3df", "#c0392b", "#8a241a"
    NF, NS = "#eef0f3", "#8b93a0"
    # ---------------- top: the passes over one tile, before and now
    s.rect(24, 62, 1152, 244, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 92, "tile 하나를 계산할 때 compute가 하는 일 (상자 하나 = acc buffer의 그 tile을 한 번 훑는 일)", 15.5, weight="bold")
    bw, gap, x0, y1, y2, bh = 136, 14, 104, 112, 216, 58
    before = (("reset", "acc를 0으로", "n"), ("GEMM", "곱하고 더한다", "g"), ("ALU", "bias를 더한다", "a"), ("ALU", "나눈다 (shift)", "a"),
              ("ALU", "아래를 자른다 (MAX)", "a"), ("ALU", "위를 자른다 (MIN)", "a"), ("store", "DRAM에 쓴다", "n"))
    s.text(x0 - 14, y1 + 35, "앞서", 14, anchor="end", weight="bold", color=AT)
    for k, (a, b, kind) in enumerate(before):
        x = x0 + k * (bw + gap)
        f, st, tc = {"n": (NF, NS, "#333333"), "g": (GF, GS, GT), "a": (AF, AS, AT)}[kind]
        s.rect(x, y1, bw, bh, f, st, 1.5, 7)
        s.text(x + bw / 2, y1 + 24, a, 14.5, anchor="middle", weight="bold", color=tc)
        s.text(x + bw / 2, y1 + 44, b, 11.8, anchor="middle", color=tc)
        if k < 6:
            s.arrow(x + bw + 1, y1 + bh / 2, x + bw + gap - 2, y1 + bh / 2, "k", 1.3)
    ax0, ax1 = x0 + 2 * (bw + gap), x0 + 5 * (bw + gap) + bw
    s.line(ax0, y1 + bh + 10, ax1, y1 + bh + 10, AS, 1.4)
    s.line(ax0, y1 + bh + 5, ax0, y1 + bh + 15, AS, 1.4)
    s.line(ax1, y1 + bh + 5, ax1, y1 + bh + 15, AS, 1.4)
    s.text((ax0 + ax1) / 2, y1 + bh + 28, "결과를 int8로 만들려고 acc의 tile을 네 번 더 훑는다 (ALU 명령 4개). 그동안 GEMM은 쉰다", 12.3, anchor="middle", color=AT)
    s.text(x0 - 14, y2 + 35, "지금", 14, anchor="end", weight="bold", color="#2c6a26")
    gw = 6 * bw + 5 * gap
    s.rect(x0, y2, gw, bh, GF, GS, 1.8, 7)
    s.text(x0 + 150, y2 + 24, "GEMM", 14.5, anchor="middle", weight="bold", color=GT)
    s.text(x0 + 150, y2 + 44, "곱하고 더한다 (한 번 훑음)", 11.8, anchor="middle", color=GT)
    for k, (t1, t2) in enumerate((("첫 step에 bias를 같이 더한다", "acc 대신 bias 줄에서 시작"), ("out에 쓸 때 int8로 줄인다", "반올림 → 나누기 → 자르기"))):
        tx = x0 + 300 + k * 290
        s.rect(tx, y2 + 9, 270, 40, "#ffffff", GS, 1.2, 6)
        s.text(tx + 135, y2 + 25, t1, 12.3, anchor="middle", weight="bold", color=GT)
        s.text(tx + 135, y2 + 42, t2, 11.3, anchor="middle", color="#444444")
    s.arrow(x0 + gw + 1, y2 + bh / 2, x0 + gw + gap - 2, y2 + bh / 2, "k", 1.3)
    sx = x0 + 6 * (bw + gap)
    s.rect(sx, y2, bw, bh, NF, NS, 1.5, 7)
    s.text(sx + bw / 2, y2 + 24, "store", 14.5, anchor="middle", weight="bold", color="#333333")
    s.text(sx + bw / 2, y2 + 44, "DRAM에 쓴다", 11.8, anchor="middle", color="#333333")
    s.text(x0, y2 + bh + 20, "1 × 1 conv의 차례다. 3 × 3 conv는 같은 자리를 9번 더하므로 reset 한 번이 남고, 그 reset이 0 대신 bias를 쓴다 (ALU 명령은 역시 0개)", 12, color="#555555")
    # ---------------- middle left: one number on its way to int8
    s.rect(24, 322, 560, 262, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 352, "int8로 줄인다는 것: 숫자 하나가 지나가는 길", 15.5, weight="bold")
    s.text(44, 372, "acc의 칸은 32 bit, 다음 layer가 받는 값은 8 bit다. 예: ResNet50의 한 1 × 1 conv (shift 6, relu)", 11.8, color="#555555")
    cx = (44, 150, 256, 372, 478)
    heads = (("곱의 합", ""), ("+ bias", "예: + 300"), ("+ 반올림", "+ 32"), ("나누기", ">> 6 (÷ 64)"), ("자르기", "0 – 127"))
    for k, (h1, h2) in enumerate(heads):
        s.text(cx[k] + 43, 398, h1, 12.3, anchor="middle", weight="bold", color="#333333")
        s.text(cx[k] + 43, 414, h2, 11, anchor="middle", color="#666666")
    exs = (("5,000", "5,300", "5,332", "83", "83"), ("−1,200", "−900", "−868", "−14", "0"), ("11,700", "12,000", "12,032", "188", "127"))
    for r, row in enumerate(exs):
        yy = 424 + r * 40
        for k, v in enumerate(row):
            last = k == 4
            s.rect(cx[k], yy, 86, 28, "#fff3c4" if last else "#ffffff", "#c9a400" if last else "#aab2bd", 1.2, 5)
            s.text(cx[k] + 43, yy + 19, v, 13, anchor="middle", weight="bold" if last else "normal", color="#222222")
            if k < 4:
                s.arrow(cx[k] + 87, yy + 14, cx[k + 1] - 2, yy + 14, "k", 1.2)
    s.text(44, 552, "앞서: 걸음마다 ALU 명령 하나가 acc의 모든 칸을 바꿨다 (값은 설명용 예)", 12, color=AT)
    s.text(44, 572, "지금: GEMM이 out에 쓰는 값만 이 길을 지난다. acc의 32 bit 값은 그대로 남는다", 12, color="#2c6a26")
    # ---------------- middle right: where the circuit sits
    s.rect(596, 322, 580, 262, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(616, 352, "회로가 붙은 자리: GEMM이 결과를 쓰는 줄의 끝", 15.5, weight="bold")
    def cbox(x, y, w, t1, t2, f="#ffffff", st="#8b93a0", tc="#222222"):
        s.rect(x, y, w, 44, f, st, 1.3, 6)
        s.text(x + w / 2, y + 19, t1, 12.3, anchor="middle", weight="bold", color=tc)
        s.text(x + w / 2, y + 35, t2, 10.8, anchor="middle", color="#555555")
    ry = 384
    cbox(616, ry, 112, "acc 읽기", "32 bit")
    cbox(752, ry, 112, "+ 곱의 합", "16 lane")
    cbox(1040, ry, 120, "acc에 쓰기", "32 bit 그대로")
    s.arrow(729, ry + 22, 750, ry + 22, "k", 1.3)
    s.arrow(865, ry + 22, 1038, ry + 22, "k", 1.3)
    oy = ry + 68
    s.arrow(960, ry + 22, 960, oy - 2, "k", 1.3)
    s.rect(866, oy, 188, 100, GF, GS, 1.4, 8)
    s.text(960, oy + 17, "새로 넣은 것 (3 clock)", 11.5, anchor="middle", weight="bold", color=GT)
    for k, t in enumerate(("+ 반올림", ">> shift", "lo, hi로 자르기")):
        s.rect(878, oy + 25 + k * 24, 164, 20, "#ffffff", GS, 1, 4)
        s.text(960, oy + 39 + k * 24, t, 11.5, anchor="middle", color=GT)
    s.arrow(1055, oy + 50, 1072, oy + 50, "k", 1.3)
    cbox(1074, oy + 28, 88, "out에 쓰기", "int8 → store", "#fff3c4", "#c9a400")
    s.rect(616, ry + 62, 190, 62, "#ffffff", GS, 1.2, 6)
    s.text(626, ry + 81, "bias를 GEMM에", 12, weight="bold", color=GT)
    s.text(626, ry + 98, "첫 step은 acc 대신 bias 줄을", 11, color="#444444")
    s.text(626, ry + 114, "읽는다 (읽기 주소만 바꿈)", 11, color="#444444")
    s.arrow(675, ry + 61, 675, ry + 46, "k", 1.3)
    s.text(616, 572, "자원: requantize를 넣은 판에서 LUT 34.3k → 42.1k (+7.8k). 명령은 남는 bit를 써서 ISA 크기는 그대로", 11.8, color="#444444")
    # ---------------- gains
    s.rect(24, 600, 1152, 122, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 630, "얻은 것 (같은 실행 파일, 같은 클럭에서 이 기능만 넣고 뺌. 결과 byte는 같다)", 15.5, weight="bold")
    tiles = (("reset이 bias를 쓴다", "24.89 → 24.15 ms", "Resnet18, SAVTA가 일한 시간 (−3.0 %)"),
             ("out에 쓸 때 int8로", "24.15 → 23.05 ms", "Resnet18, SAVTA가 일한 시간 (−4.6 %)"),
             ("첫 GEMM step에 bias (1 × 1 conv)", "11.38 → 11.10 ms", "ResNet50 한 장 (−2.4 %). Resnet18은 그대로"))
    for k, (t, big, note) in enumerate(tiles):
        x = 44 + k * 380
        s.rect(x, 642, 364, 68, "#ffffff", "#b9c0c9", 1.2, 8)
        s.text(x + 14, 662, t, 12, weight="bold", color="#555555")
        s.text(x + 14, 688, big, 19, weight="bold", color="#2c6a26")
        s.text(x + 14, 704, note, 11.3, color="#555555")
    # ---------------- key strip
    KY = 738
    s.rect(24, KY, 1152, 112, "#fff6d6", "#c9a400", 1.6, 10)
    s.text(44, KY + 32, "핵심: 뒤처리를 따로 훑지 않고, 값이 어차피 지나가는 길에서 한다 → tile마다 ALU 명령 4개가 0개가 된다", 17, weight="bold")
    s.text(44, KY + 60, "· 세 값은 서로 다른 때의 판에서 잰 것이라 더하지 않는다. 앞의 둘은 systolic 400 MHz 판, 셋째는 392 / 564 MHz 판이다", 13, color="#333333")
    s.text(44, KY + 81, "· 같은 생각을 store에도 썼다 (6번): residual 더하기와 max pool을 store가 DRAM에 쓰면서 한다", 13, color="#333333")
    return s

#### JO added (2026-12-26): method 6, the residual add and the max pool in the store (docs/resnet50_optimization.md 5.13, 5.22);
#### the same frame as figure 16 (what compute does per tile, before and now), the details stay in evta_store_residual_guide.md
@fig(17, "store_residual_pool")
def f17():
    s = Svg(1200, 906, "residual 더하기와 max pool을 store가 DRAM에 쓰면서: GEMM과 ALU가 그 일을 하지 않는다")
    GF, GS, GT = "#dce8f5", "#2f5f98", "#1f3f66"
    AF, AS, AT = "#fbe3df", "#c0392b", "#8a241a"
    SF, SS, ST = "#dcefd6", "#3c8a35", "#225a1d"
    NF, NS = "#eef0f3", "#8b93a0"
    # ---------------- top: per tile, before and now, for the two jobs
    s.rect(24, 62, 1152, 290, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 92, "tile 하나의 차례 (빨강 = 결과를 만든 뒤에 compute 줄에서 더 하던 일, 그동안 다음 conv의 GEMM이 기다린다)", 15.5, weight="bold")
    bw, gap, x0, bh = 176, 14, 226, 46
    def bx(k, y, span, f, st, tc, t1, t2):
        x, w = x0 + k * (bw + gap), span * bw + (span - 1) * gap
        s.rect(x, y, w, bh, f, st, 1.5, 7)
        s.text(x + w / 2, y + 19, t1, 13.5, anchor="middle", weight="bold", color=tc)
        s.text(x + w / 2, y + 37, t2, 11.5, anchor="middle", color=tc)
        if k + span < 5:
            s.arrow(x + w + 1, y + bh / 2, x + w + gap - 2, y + bh / 2, "k", 1.3)
    def rowlab(y, grp, lab, col):
        if grp:
            s.text(44, y + 21, grp[0], 13.5, weight="bold", color="#222222")
            s.text(44, y + 39, grp[1], 11.3, color="#666666")
        s.text(x0 - 12, y + 29, lab, 13.5, anchor="end", weight="bold", color=col)
    y = 108
    rowlab(y, ("residual 더하기", "bottleneck의 끝 conv"), "앞서", AT)
    bx(0, y, 1, GF, GS, GT, "conv GEMM", "곱하고 더한다")
    bx(1, y, 1, AF, AS, AT, "load", "residual을 DRAM에서 읽는다")
    bx(2, y, 1, AF, AS, AT, "GEMM 한 번 더", "residual을 acc로 옮긴다")
    bx(3, y, 1, AF, AS, AT, "ALU", "더한 값을 줄이고 자른다")
    bx(4, y, 1, NF, NS, "#333333", "store", "DRAM에 쓴다")
    y = 164
    rowlab(y, None, "지금", ST)
    bx(0, y, 1, GF, GS, GT, "conv GEMM", "int8로 줄여 out에 쓴다")
    bx(1, y, 4, SF, SS, ST, "store", "DRAM에 쓰면서 residual을 읽어 더하고, 줄이고, 자른다 (byte마다)")
    y = 236
    rowlab(y, ("max pool", "conv0 뒤, 3 × 3 / 2"), "앞서", AT)
    bx(0, y, 1, GF, GS, GT, "conv GEMM", "곱하고 더한다")
    px, pw = x0 + bw + gap, 3 * bw + 2 * gap
    s.rect(px, y, pw, bh, AF, AS, 1.5, 7)
    for k, t in enumerate(("ALU MAX 가로", "ALU MAX 가로", "ALU MAX 세로", "ALU MAX 세로", "ALU MAX 세로")):
        sw_ = (pw - 12 - 4 * 6) / 5
        s.rect(px + 6 + k * (sw_ + 6), y + 7, sw_, bh - 14, "#ffffff", AS, 1, 4)
        s.text(px + 6 + k * (sw_ + 6) + sw_ / 2, y + 28, t, 11, anchor="middle", weight="bold", color=AT)
    s.arrow(px + pw + 1, y + bh / 2, px + pw + gap - 2, y + bh / 2, "k", 1.3)
    bx(4, y, 1, NF, NS, "#333333", "store", "DRAM에 쓴다")
    y = 292
    rowlab(y, None, "지금", ST)
    bx(0, y, 1, GF, GS, GT, "conv GEMM", "int8로 줄여 out에 쓴다")
    bx(1, y, 4, SF, SS, ST, "store", "DRAM에 쓰면서 3 × 3 창마다 가장 큰 값을 고른다 (쓰는 양은 1/4)")
    # ---------------- middle left: the path inside the store
    s.rect(24, 368, 560, 258, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 398, "store 안의 길: 결과 byte가 DRAM으로 가는 줄에 끼웠다", 15.5, weight="bold")
    def cb(x, y, w, t1, t2, f="#ffffff", st="#8b93a0", tc="#222222"):
        s.rect(x, y, w, 42, f, st, 1.3, 6)
        s.text(x + w / 2, y + 18, t1, 12, anchor="middle", weight="bold", color=tc)
        s.text(x + w / 2, y + 34, t2, 10.8, anchor="middle", color="#555555")
    ly = 432
    s.text(44, ly - 8, "residual 더하기", 12.3, weight="bold", color=ST)
    cb(44, ly, 96, "out buffer", "conv의 int8")
    cb(170, ly, 112, "+ residual", "byte마다", SF, SS, ST)
    cb(312, ly, 122, "줄이고 자르기", "반올림, shift, clip", SF, SS, ST)
    cb(464, ly, 100, "DRAM에 쓰기", "쓰기 채널")
    for a, b in ((141, 168), (283, 310), (435, 462)):
        s.arrow(a, ly + 21, b, ly + 21, "k", 1.3)
    cb(170, ly + 62, 112, "DRAM의 residual", "읽기 채널")
    s.arrow(226, ly + 61, 226, ly + 44, "k", 1.3)
    s.text(296, ly + 80, "읽기와 쓰기는 다른 채널이라 같이 흐른다.", 11.3, color="#444444")
    s.text(296, ly + 96, "앞서 store의 읽기 채널은 놀고 있었다", 11.3, color="#444444")
    py = 558
    s.text(44, py - 8, "max pool", 12.3, weight="bold", color=ST)
    cb(44, py, 96, "out buffer", "conv tile의 줄")
    cb(170, py, 112, "가로로 max", "옆 3칸", SF, SS, ST)
    cb(312, py, 122, "세로로 max", "줄 버퍼 하나", SF, SS, ST)
    cb(464, py, 100, "DRAM에 쓰기", "1/4 크기")
    for a, b in ((141, 168), (283, 310), (435, 462)):
        s.arrow(a, py + 21, b, py + 21, "k", 1.3)
    s.text(44, 617, "tile을 한 번 읽으며 끝낸다. ALU는 tile을 5번 읽고 썼다", 11.5, color="#444444")
    # ---------------- middle right: small examples with numbers
    s.rect(596, 368, 580, 258, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(616, 398, "숫자로 보면 (설명용 예)", 15.5, weight="bold")
    s.text(616, 424, "residual 더하기: byte 하나", 12.3, weight="bold", color=ST)
    hx = (616, 706, 796, 886)
    for k, h in enumerate(("conv 결과", "residual", "더한 값", "0 – 127로 자름")):
        s.text(hx[k] + 36, 444, h, 11.3, anchor="middle", color="#555555")
    for r, row in enumerate((("60", "50", "110", "110"), ("100", "90", "190", "127"), ("−70", "30", "−40", "0"))):
        yy = 452 + r * 34
        for k, v in enumerate(row):
            last = k == 3
            s.rect(hx[k], yy, 72, 25, "#fff3c4" if last else "#ffffff", "#c9a400" if last else "#aab2bd", 1.2, 5)
            s.text(hx[k] + 36, yy + 17, v, 12.5, anchor="middle", weight="bold" if last else "normal")
            if k < 3:
                s.text(hx[k] + 81, yy + 17, "+" if k == 0 else "→", 12.5, anchor="middle", color="#555555")
    s.text(616, 572, "scale을 맞추는 shift는 뺀 예다. 둘의 scale은 2의", 11.3, color="#555555")
    s.text(616, 588, "거듭제곱 배라 store는 shift와 더하기만 한다", 11.3, color="#555555")
    gx, gy, cs = 972, 446, 27
    s.text(gx, 424, "max pool: 창마다 가장 큰 값", 12.3, weight="bold", color=ST)
    grid = ((3, 7, 2, 1), (5, 4, 8, 0), (1, 0, 6, 9), (2, 6, 3, 5))
    wc = (("#e7f0fb", "#fdebd3"), ("#e6f4e1", "#efe4f7"))
    for r in range(4):
        for c in range(4):
            v = grid[r][c]
            mx = v == max(grid[r // 2 * 2 + i][c // 2 * 2 + j] for i in range(2) for j in range(2))
            s.rect(gx + c * cs, gy + r * cs, cs - 2, cs - 2, wc[r // 2][c // 2], "#8b93a0", 1, 3)
            s.text(gx + c * cs + cs / 2 - 1, gy + r * cs + 18, str(v), 12.5, anchor="middle", weight="bold" if mx else "normal", color="#111111" if mx else "#777777")
    s.arrow(gx + 4 * cs + 4, gy + 2 * cs - 1, gx + 4 * cs + 22, gy + 2 * cs - 1, "k", 1.3)
    ox = gx + 4 * cs + 28
    for r in range(2):
        for c in range(2):
            v = max(grid[r * 2 + i][c * 2 + j] for i in range(2) for j in range(2))
            s.rect(ox + c * cs, gy + cs + r * cs - cs / 2 + 13, cs - 2, cs - 2, "#fff3c4", "#c9a400", 1.2, 3)
            s.text(ox + c * cs + cs / 2 - 1, gy + cs + r * cs - cs / 2 + 31, str(v), 12.5, anchor="middle", weight="bold")
    s.text(gx, 572, "2 × 2 창의 예. ResNet은 3 × 3", 11.3, color="#555555")
    s.text(gx, 588, "창이 한 칸씩 겹친다", 11.3, color="#555555")
    s.text(616, 614, "결과 byte는 앞서와 같다 (자르기와 max는 차례를 바꿔도 값이 같다)", 11.8, color="#333333")
    # ---------------- gains
    s.rect(24, 642, 1152, 122, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 672, "얻은 것 (한 장의 시간. 같은 판에서 이 기능만 끄고 켬, 결과 byte는 같다)", 15.5, weight="bold")
    tiles = (("residual을 store에서", (("ResNet50", "15.16 → 14.24 ms", "−6.1 %"), ("Resnet18", "6.46 → 5.25 ms", "−18.7 %"))),
             ("max pool을 store에서", (("ResNet50", "10.93 → 10.45 ms", "−4.4 %"), ("Resnet18", "4.90 → 4.42 ms", "−9.9 %"))))
    for k, (t, rows) in enumerate(tiles):
        x = 44 + k * 400
        s.rect(x, 684, 384, 68, "#ffffff", "#b9c0c9", 1.2, 8)
        s.text(x + 14, 703, t, 12, weight="bold", color="#555555")
        for m, (nm, v, d) in enumerate(rows):
            s.text(x + 14, 724 + m * 20, nm, 12.3, color="#444444")
            s.text(x + 96, 724 + m * 20, v, 14.5, weight="bold", color="#2c6a26")
            s.text(x + 280, 724 + m * 20, d, 13, weight="bold", color="#2c6a26")
    x = 844
    s.rect(x, 684, 312, 68, "#ffffff", "#b9c0c9", 1.2, 8)
    s.text(x + 14, 703, "자원", 12, weight="bold", color="#555555")
    s.text(x + 14, 724, "residual: LUT 64.9k → 68.8k (+3.9k)", 12.5, color="#333333")
    s.text(x + 14, 744, "BRAM, DSP는 그대로", 12.5, color="#333333")
    # ---------------- key strip
    KY = 780
    s.rect(24, KY, 1152, 104, "#fff6d6", "#c9a400", 1.6, 10)
    s.text(44, KY + 32, "핵심: store는 어차피 모든 결과 byte를 한 번 지나간다. 그 길에서 더하고 고른다 → compute 줄은 conv만 한다", 17, weight="bold")
    s.text(44, KY + 60, "· 두 값은 서로 다른 때의 판에서 잰 것이라 더하지 않는다 (residual은 390 / 560 MHz 판, max pool은 403 / 580 MHz 판)", 13, color="#333333")
    s.text(44, KY + 81, "· 2번(int8로 줄이는 일을 GEMM이 쓰면서)과 같은 생각이다. 이것이 되어야 store와 다음 GEMM이 겹친다(10번)", 13, color="#333333")
    return s

#### JO added (2026-12-26): method 9, record / replay of the SAVTA calls (vtalib cmd_queue.h ReplayBegin). Measured on the default
#### _cr_fr bitstream, Resnet50Tv, 25 images, twice: default 9.694 / 9.694, EVTA_REPLAY=0 38.96 / 39.29,
#### EVTA_CHAIN=0 EVTA_ASYNC=0 10.650 / 10.656 ms; EVTA_REPLAY_DUMP: 47 recorded runs, 19,634 instructions, 21,538 uops
@fig(18, "record_replay")
def f18():
    s = Svg(1200, 890, "명령을 한 번만 만든다: 첫 호출에서 기록하고, 다음부터는 복사본의 주소만 고쳐 돌린다")
    CF, CS, CT = "#fbe3df", "#c0392b", "#8a241a"
    VF, VS = "#4a7fc0", "#2f5f98"
    RF, RS, RT = "#dcefd6", "#3c8a35", "#225a1d"
    # ---------------- top: time lines to scale, three images each
    s.rect(24, 62, 1152, 276, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 92, "ResNet50 이미지를 이어서 처리할 때 (가로 = 시간, 실제 비율)", 15.5, weight="bold")
    X0, PX = 150, 8.6
    def lanes(y, name, col):
        s.text(44, y + 14, name, 13.5, weight="bold", color=col)
        s.text(X0 - 10, y + 40, "CPU", 11.5, anchor="end", color="#555555")
        s.text(X0 - 10, y + 66, "SAVTA", 11.5, anchor="end", color="#555555")
        s.line(X0, y + 24, X0, y + 76, "#9aa3ae", 1)
    def jit(x, y, w, n=6):
        pw = w / n
        for k in range(n):
            s.rect(x + k * pw, y + 26, pw * 0.76, 20, CF, CS, 1, 3)
            s.rect(x + k * pw + pw * 0.76, y + 52, pw * 0.24, 20, VF, "#ffffff", 0.8, 2)
    y = 108
    lanes(y, "앞서: conv를 부를 때마다 CPU가 명령을 다시 만들고(빨강), 그 뒤에야 SAVTA가 돈다(파랑). 이미지마다 똑같이 되풀이한다", CT)
    w1 = 39.1 * PX
    for k in range(3):
        x = X0 + k * w1
        jit(x, y, w1 - 4)
        s.line(x + w1 - 2, y + 22, x + w1 - 2, y + 80, "#9aa3ae", 1, dash="3,3")
        s.text(x + w1 / 2, y + 96, f"이미지 {k + 1}:  39.1 ms", 12, anchor="middle", color="#333333")
    y = 222
    lanes(y, "지금: 첫 이미지에서만 만들고 기록한다", RT)
    jit(X0, y, w1 - 4)
    s.line(X0 + w1 - 2, y + 22, X0 + w1 - 2, y + 80, "#9aa3ae", 1, dash="3,3")
    s.text(X0 + w1 / 2, y + 96, "이미지 1:  만들면서 기록한다", 12, anchor="middle", color="#333333")
    w2 = 9.69 * PX
    for k in range(8):
        x = X0 + w1 + k * w2
        for m in range(6):
            s.rect(x + 3 + m * (w2 - 6) / 6, y + 26, 3, 20, RS, "none", 0, 1)
        s.rect(x + 2, y + 52, (w2 - 4) * 0.94, 20, VF, "#ffffff", 0.8, 2)
        s.line(x + w2, y + 22, x + w2, y + 80, "#9aa3ae", 1, dash="3,3")
        s.text(x + w2 / 2, y + 96, str(k + 2), 12, anchor="middle", color="#333333")
    s.text(X0 + w1 + 4 * w2, y + 20, "이미지 2부터: 한 장 9.69 ms. CPU는 복사하고 주소만 고친다 (초록)", 11.5, anchor="middle", color=RT)
    # ---------------- middle left: what one record holds
    s.rect(24, 354, 640, 252, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 384, "기록 하나에 든 것 (conv 호출 하나)", 15.5, weight="bold")
    s.rect(44, 398, 300, 194, "#ffffff", "#8b93a0", 1.3, 6)
    s.text(56, 418, "열쇠: 호출의 인자", 12, weight="bold", color="#333333")
    s.text(56, 434, "크기, 채널, kernel, tile, thread …", 11, color="#666666")
    s.line(56, 442, 332, 442, "#c9ced6", 1)
    s.text(56, 459, "명령 목록 (그대로 복사)", 12, weight="bold", color="#333333")
    rows = (("LOAD", "입력 → buffer", True), ("LOAD", "weight → buffer", True), ("GEMM", "uop 0 – 28, 8 × 2번, shift 6", False),
            ("GEMM", "uop 28 – 56, 8 × 2번, shift 6", False), ("STORE", "buffer → 출력", True))
    for k, (op, txt, addr) in enumerate(rows):
        yy = 466 + k * 19
        s.rect(56, yy, 44, 16, "#eef0f3", "none", 0, 3)
        s.text(78, yy + 12, op, 10.5, anchor="middle", weight="bold", color="#444444")
        s.text(106, yy + 12, txt, 10.8, color="#555555")
        if addr:
            s.rect(262, yy, 70, 16, "#fff3c4", "#c9a400", 1, 3)
            s.text(297, yy + 12, "DRAM 주소", 10.3, anchor="middle", color="#6b5500")
    s.text(56, 578, "uop 목록 (그대로 복사):  dst, src, wgt …", 11, color="#555555")
    s.arrow(346, 478, 372, 478, "k", 1.3)
    s.rect(374, 398, 272, 108, "#fff9e0", "#c9a400", 1.3, 6)
    s.text(386, 418, "주소 표 (재생할 때 고치는 칸)", 12, weight="bold", color="#6b5500")
    for k, t in enumerate(("입력 buffer", "weight buffer", "bias buffer", "출력 buffer")):
        s.text(386, 438 + k * 17, "· " + t + "에서 몇 byte 떨어진 자리인가", 11, color="#444444")
    s.text(374, 528, "ResNet50 한 장의 기록 (보드에서 뽑음)", 12, weight="bold", color="#333333")
    s.text(374, 547, "run 47개, 명령 19,634개, uop 21,538개", 12.5, weight="bold", color="#2f5f98")
    s.text(374, 565, "LOAD 13,276  ·  GEMM 4,404  ·  STORE 1,939", 11, color="#555555")
    s.text(374, 582, "앞서는 이것을 이미지마다 다시 만들었다", 11.3, color=CT)
    # ---------------- middle right: what stands on it
    s.rect(676, 354, 500, 252, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(696, 384, "명령이 미리 있으니 할 수 있게 된 것", 15.5, weight="bold")
    items = (("run을 이어 보낸다 (10번)", "앞 run이 끝나기 전에 다음 run의 명령을 넣어 둔다.", "SAVTA가 run 사이에서 쉬지 않는다"),
             ("CPU가 다른 일을 한다", "명령을 만들지 않는 시간에 다음 이미지의 입력을", "미리 줄 세워 둔다"),
             ("시간을 재는 도구가 된다", "기록을 고쳐 load만, store만, compute만 돌려 본다.", "겹침 분석(10번 그림)이 이것으로 잰 것이다"))
    for k, (t, l1, l2) in enumerate(items):
        yy = 398 + k * 68
        s.rect(696, yy, 460, 60, "#ffffff", "#b9c0c9", 1.2, 7)
        s.text(710, yy + 20, t, 12.5, weight="bold", color="#1f3f66")
        s.text(710, yy + 38, l1, 11.3, color="#444444")
        s.text(710, yy + 53, l2, 11.3, color="#444444")
    # ---------------- gains: measured, to scale
    s.rect(24, 622, 1152, 132, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 652, "얻은 것: ResNet50 한 장 (지금의 기본 판에서 끄고 켬, 결과는 같다)", 15.5, weight="bold")
    BX, BPX = 312, 15.5
    bars = (("매번 만든다 (기록 끔)", 39.1, CS, "39.1 ms", ""), ("기록해 두고 복사본을 돌린다", 10.65, "#7fa6d6", "10.65 ms", "−73 %  (3.7배)"),
            ("+ run을 이어 보낸다 (지금의 기본)", 9.69, VF, "9.69 ms", "−9 % 더  (모두 4.0배)"))
    for k, (nm, v, col, lab, d) in enumerate(bars):
        yy = 666 + k * 27
        s.text(BX - 10, yy + 15, nm, 12.3, anchor="end", color="#333333")
        s.rect(BX, yy, v * BPX, 20, col, "#ffffff", 1, 3)
        s.text(BX + v * BPX + 8, yy + 15, lab, 13, weight="bold", color="#222222")
        if d:
            s.text(BX + v * BPX + 84, yy + 15, d, 12.5, weight="bold", color="#2c6a26")
    # ---------------- key strip
    KY = 770
    s.rect(24, KY, 1152, 100, "#fff6d6", "#c9a400", 1.6, 10)
    s.text(44, KY + 32, "핵심: 같은 모델은 이미지마다 같은 명령을 낸다 → 한 번만 만들고, 다음부터는 buffer 주소만 고쳐 다시 쓴다", 17, weight="bold")
    s.text(44, KY + 60, "· 하드웨어는 그대로다. CPU의 runtime(vtalib)만 바꿨다. 인자가 같은 호출은 같은 기록을 쓴다", 13, color="#333333")
    s.text(44, KY + 81, "· 명령을 컴파일할 때 만들어 파일로 싣는 것(AOT)이 다음 단계다. 그러면 첫 이미지도 빠르다", 13, color="#333333")
    return s

#### JO added (2026-12-26): method 11, the first conv folded into channels (model-compiler -vta-conv0-pack, vtalib
#### preprocess_conv0pack; docs/resnet18_optimization.md 3.12): packed pixel (q, x), channel (dh * 7 + j) * 3 + c =
#### padded input (2 q + dh, 2 x + j, c); 7 x 7 / 2 over 3 channels = 4 x 1 / 1 over 48 channels
@fig(19, "conv0_pack")
def f19():
    s = Svg(1200, 884, "첫 conv를 채널로 접는다: 7 × 7 / stride 2를 4 × 1로 바꿔 곱셈기가 0을 곱하지 않게 한다")
    RGB = ("#d9695c", "#5aa651", "#4a7fc0")
    PAIR = (("#cfe0f5", "#a9c6ea", "#2f5f98"), ("#d6efcf", "#b2dca7", "#3c8a35"), ("#fde5cc", "#f6c998", "#c06a10"), ("#e8dcf5", "#cfb9ea", "#6c4a9a"))
    # ---------------- top: the problem, how full one GEMM step is
    s.rect(24, 62, 1152, 152, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 92, "문제: GEMM은 한 step에 입력 채널 16개 묶음을 곱한다. 첫 conv의 입력은 색 3개(R, G, B)뿐이다", 15.5, weight="bold")
    SX = 250
    s.text(44, 126, "앞서: 0으로 채운다", 13, weight="bold", color="#8a241a")
    for k in range(16):
        s.rect(SX + k * 22, 110, 20, 24, RGB[k] if k < 3 else "#e3e6ea", "#ffffff", 1, 3)
        if k >= 3:
            s.text(SX + k * 22 + 10, 127, "0", 11, anchor="middle", color="#8b93a0")
    s.text(SX + 368, 121, "16칸 가운데 3칸만 일한다 (19 %)", 12.5, weight="bold", color="#8a241a")
    s.text(SX + 368, 138, "그 step을 창의 칸마다, 7 × 7 = 49번 한다", 11.8, color="#444444")
    s.text(44, 176, "지금: 접어서 채운다", 13, weight="bold", color="#225a1d")
    for k in range(48):
        s.rect(SX + k * 7.33, 160, 6.3, 24, RGB[k % 3] if k < 42 else "#e3e6ea", "none", 0, 1.5)
    for b in (1, 2):
        s.line(SX + b * 16 * 7.33 - 0.5, 156, SX + b * 16 * 7.33 - 0.5, 188, "#333333", 1.2)
    s.text(SX + 368, 171, "48칸(묶음 3개) 가운데 42칸에 값이 있다 (88 %)", 12.5, weight="bold", color="#225a1d")
    s.text(SX + 368, 188, "창은 4 × 1 = 4칸. step은 4 × 묶음 3 = 12번", 11.8, color="#444444")
    s.text(44, 204, "곱셈기와 배선은 그대로다. 입력을 줄 세우는 순서와 weight의 자리만 바꾼다", 11.5, color="#555555")
    # ---------------- middle: how the window is folded
    s.rect(24, 230, 1152, 344, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 260, "접는 방법: 같은 값을 다른 자리에 놓는다 (색 = 원래의 줄 두 개씩)", 15.5, weight="bold")
    gx, gy, cs = 70, 296, 26
    s.text(gx, gy - 12, "원래: 7 × 7 창, 칸마다 값 3개 (R, G, B)", 12.3, weight="bold", color="#333333")
    for r in range(8):
        f, f2, st = PAIR[r // 2]
        for c in range(7):
            out = r == 7
            s.rect(gx + c * cs, gy + r * cs, cs - 2, cs - 2, "#eef0f3" if out else (f if r % 2 == 0 else f2), "#b9c0c9" if out else st, 1, 3, dash="3,2" if out else None)
        s.text(gx + 7 * cs + 6, gy + r * cs + 17, f"줄 {r}" + (" = 0" if r == 7 else ""), 11, color="#666666")
    s.rect(gx - 3, gy - 3, 7 * cs + 4, 7 * cs + 4, "none", "#222222", 1.8, 4)
    s.text(gx, gy + 8 * cs + 18, "창은 2칸씩 건너뛴다 (stride 2). 줄 7은 창 밖", 11.5, color="#444444")
    bx0 = 318
    for k, (t, l1, l2) in enumerate((("① 가로 한 줄을 채널로", "창의 가로 7칸 × 색 3개 = 값 21개를", "한 픽셀의 채널 21개로 줄 세운다"),
                                     ("② 두 줄을 한 픽셀에", "창이 2줄씩 건너뛰므로 이웃한 두 줄을", "같이 넣는다. 21 × 2 = 42 → 48채널"))):
        yy = 296 + k * 96
        s.rect(bx0, yy, 280, 82, "#ffffff", "#8b93a0", 1.3, 7)
        s.text(bx0 + 14, yy + 24, t, 13, weight="bold", color="#222222")
        s.text(bx0 + 14, yy + 45, l1, 11.5, color="#444444")
        s.text(bx0 + 14, yy + 63, l2, 11.5, color="#444444")
    s.arrow(bx0 + 282, 378, 634, 378, "k", 1.6)
    s.text(bx0 + 4, 510, "가로: 접힌 픽셀 하나가 창의 폭을 다 담는다 → 폭 1", 11.5, color="#333333")
    s.text(bx0 + 4, 528, "세로: 두 줄씩 4묶음 (8줄, 남는 한 줄은 0) → 높이 4", 11.5, color="#333333")
    px0, cw_ = 640, 10.6
    s.text(px0 - 6, 284, "접은 뒤: 4 × 1 창, 픽셀마다 48채널 (16채널 묶음 3개)", 12.3, weight="bold", color="#333333")
    for k in range(4):
        f, f2, st = PAIR[k]
        yy = 320 + k * 52
        s.text(px0, yy - 5, f"접힌 픽셀 {k}  =  원래 줄 {2 * k}, {2 * k + 1}", 11, color="#555555")
        zero = k == 3
        s.rect(px0, yy, 21 * cw_, 26, f, st, 1.1, 3)
        s.text(px0 + 21 * cw_ / 2, yy + 17, f"줄 {2 * k}의 값 21개", 11, anchor="middle", color="#222222")
        s.rect(px0 + 21 * cw_, yy, 21 * cw_, 26, "#eef0f3" if zero else f2, "#b9c0c9" if zero else st, 1.1, 3, dash="3,2" if zero else None)
        s.text(px0 + 31.5 * cw_, yy + 17, "줄 7 (weight 0)" if zero else f"줄 {2 * k + 1}의 값 21개", 11, anchor="middle", color="#666666" if zero else "#222222")
        s.rect(px0 + 42 * cw_, yy, 6 * cw_, 26, "#e3e6ea", "#b9c0c9", 1.1, 3)
        s.text(px0 + 45 * cw_, yy + 17, "0", 11, anchor="middle", color="#8b93a0")
        for b in (1, 2):
            s.line(px0 + b * 16 * cw_, yy - 3, px0 + b * 16 * cw_, yy + 29, "#222222", 1.3, dash="2,2")
    s.rect(px0 - 6, 298, 48 * cw_ + 12, 4 * 52 + 6, "none", "#222222", 1.8, 4)
    s.text(px0, 538, "점선 = 16채널 묶음의 경계. GEMM step 하나가 묶음 하나를 곱한다", 11.5, color="#444444")
    s.text(px0, 556, "접는 일은 CPU가 입력을 복사할 때 같이 한다. 더하는 값들이 같아 출력 byte가 같다", 11.5, color="#444444")
    # ---------------- bottom left: counting
    s.rect(24, 590, 640, 152, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 620, "세어 보기: 출력 한 칸을 만드는 GEMM step", 15.5, weight="bold")
    cx = (44, 196, 300, 404, 520)
    for k, h in enumerate(("", "창의 칸", "채널 묶음", "step", "일하는 곱셈기")):
        s.text(cx[k], 646, h, 11.8, weight="bold", color="#555555")
    for r, (row, col) in enumerate(((("앞서 (0으로 채움)", "7 × 7 = 49", "1", "49", "3 / 16 = 19 %"), "#8a241a"), (("지금 (접음)", "4 × 1 = 4", "3", "12", "147 / 192 = 77 %"), "#225a1d"))):
        yy = 670 + r * 26
        s.line(44, yy - 17, 644, yy - 17, "#d5d9df", 1)
        for k, v in enumerate(row):
            s.text(cx[k], yy, v, 13 if k else 12.3, weight="bold" if k in (0, 3) else "normal", color=col if k in (0, 3) else "#222222")
    s.text(44, 730, "77 %: 4칸 × 48 = 192 가운데 원래 값 7 × 7 × 3 = 147. 지금의 32 × 32 GEMM은 묶음 둘을 한 step에 곱해 8번", 11.5, color="#555555")
    # ---------------- bottom right: gains
    s.rect(676, 590, 500, 152, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(696, 620, "얻은 것 (넣을 때 잰 값, Resnet18)", 15.5, weight="bold")
    for k, (t, big, note) in enumerate((("첫 conv가 SAVTA에서 도는 시간", "9.13 → 3.64 ms", "−60 %"), ("한 장 (CPU 1 core)", "34.48 → 29.19 ms", "−15 %"))):
        x = 696 + k * 236
        s.rect(x, 634, 224, 70, "#ffffff", "#b9c0c9", 1.2, 8)
        s.text(x + 12, 654, t, 11.5, weight="bold", color="#555555")
        s.text(x + 12, 680, big, 17.5, weight="bold", color="#2c6a26")
        s.text(x + 12, 697, note, 12, weight="bold", color="#2c6a26")
    s.text(696, 724, "systolic 400 MHz 판. conv 출력 40개가 0으로 채운 길과 byte 단위로 같다", 11.3, color="#555555")
    # ---------------- key strip
    KY = 758
    s.rect(24, KY, 1152, 104, "#fff6d6", "#c9a400", 1.6, 10)
    s.text(44, KY + 32, "핵심: 첫 conv의 입력을 GEMM에 맞는 모양으로 미리 줄 세운다 → 0을 곱하던 곱셈기가 일을 한다 (step 49 → 12)", 17, weight="bold")
    s.text(44, KY + 60, "· 컴파일러가 한다: 채널이 적은 첫 conv를 찾아 weight를 접힌 자리에 써 두고, 입력 복사가 접도록 호출을 낸다. 하드웨어는 그대로다", 13, color="#333333")
    s.text(44, KY + 81, "· 일반형: K × K / stride s, 채널 C → ceil(K / s) × 1 / stride 1, 채널 s · K · C. ResNet50의 첫 conv도 같고, DeiT의 patch 나누기는 1 × 1이 된다", 13, color="#333333")
    return s

#### JO added (2026-12-26): the SAVTA structure as it runs (the default single bitstream _cr_fr: all RTL, SAVTA clock 403 MHz,
#### GEMM clock 580 MHz, two HP ports), with the numbers of the twelve methods where they live. The October EVTA block
#### diagram (evta_fig11_evta_block.svg, make_evta_struct_figs.py) stays as it is.
@fig(20, "structure")
def f20():
    s = Svg(1200, 930, "SAVTA의 구조: 이미지 한 장이 지나가는 길 (데이터, 명령, token)")
    BL, PU, GR = "#2f5f98", "#6d4596", "#3c8a35"
    NUMC = "#b3541e"
    def box(x, y, w, h, f, st, title, lines, tc="#222222", nums=None, sw=1.5):
        s.rect(x, y, w, h, f, st, sw, 8)
        s.text(x + w / 2, y + 21, title, 14.5, anchor="middle", weight="bold", color=tc)
        for k, ln in enumerate(lines):
            s.text(x + w / 2, y + 40 + k * 16, ln, 11.3, anchor="middle", color="#333333")
        if nums:
            bw_ = tw(nums, 12.5) + 10
            s.rect(x + w - bw_ - 4, y - 10, bw_, 20, "#fff1e6", NUMC, 1.1, 10)
            s.text(x + w - bw_ / 2 - 4, y + 5, nums, 12.5, anchor="middle", weight="bold", color=NUMC)
    # ---------------- the diagram
    s.rect(24, 62, 1152, 462, "#fafbfc", "#c9ced6", 1.2, 10)
    # clock zone of the GEMM (behind everything)
    s.rect(462, 296, 566, 162, "#fff8e6", "#d9a441", 1.2, 10, dash="6,4")
    s.text(472, 451, "GEMM 클럭 580 MHz 구역. buffer가 두 클럭을 잇는다 (그 밖은 SAVTA 클럭 403 MHz)", 11.3, color="#8a5a00")
    # CPU, DRAM, HP ports
    box(40, 84, 150, 104, "#fde5cc", "#c06a10", "CPU", ("runtime (vtalib)", "명령의 복사본을 넣고", "입력을 줄 세워 둔다"), nums="⑨ ⑪ ⑫")
    box(40, 246, 150, 232, "#efe6d6", "#8a6d3b", "DRAM", ("명령, uop", "", "입력, activation", "(SAVTA 배치 그대로)", "", "weight, bias", "", "결과"), nums="⑧")
    s.arrow(115, 190, 115, 244, "a", 1.5)
    box(212, 246, 62, 232, "#eeeeee", "#777777", "HP", ("포트", "둘", "", "얇은", "연결,", "읽기", "FIFO"))
    s.arrow(192, 362, 210, 362, "a", 1.8, both=True)
    # fetch and the instruction queues (purple)
    box(306, 96, 150, 66, "#ece2f4", PU, "fetch", ("명령을 읽어 queue 셋으로", "나눠 준다"), "#3f2466")
    s.path("M243,244 L243,129 L303,129", PU, 1.6, arrow="p")
    s.text(250, 122, "명령", 11, color=PU)
    s.path("M381,164 L381,326", PU, 1.6, arrow="p")
    s.text(375, 292, "load queue", 11, anchor="end", color=PU)
    s.path("M458,129 L690,129 L690,180", PU, 1.6, arrow="p")
    s.text(520, 122, "compute queue", 11, color=PU)
    s.path("M381,94 L381,78 L1124,78 L1124,326", PU, 1.6, arrow="p")
    s.text(900, 72, "store queue", 11, color=PU)
    # compute
    box(626, 182, 250, 74, "#dce8f5", BL, "compute", ("명령을 풀어 GEMM에 step을 보낸다", "ALU 16 lane (acc를 고치는 명령)"), "#1f3f66")
    s.arrow(751, 258, 751, 304, "b", 1.6)
    s.text(757, 284, "step (uop)", 11, color=BL)
    s.path("M878,205 L958,205 L958,314", BL, 1.3, arrow="b", dash="4,3")
    s.text(884, 199, "ALU", 11, color=BL)
    # data path (blue, thick)
    box(306, 328, 140, 96, "#dce8f5", BL, "load", ("DRAM → buffer", "요청을 미리 낸다", "포트 둘로 나눠 읽는다"), "#1f3f66", nums="③")
    s.arrow(276, 376, 304, 376, "b", 3)
    box(474, 316, 122, 54, "#eeeeee", "#777777", "inp buffer", ("두 쪽을 번갈아",))
    box(474, 376, 122, 54, "#eeeeee", "#777777", "wgt buffer", ("512 entry × 2",))
    s.arrow(448, 346, 472, 346, "b", 3)
    s.arrow(448, 402, 472, 402, "b", 3)
    box(626, 306, 250, 124, "#fff3c4", "#9a7b00", "GEMM (systolic)", ("16 × 16 배열 둘 = 32 × 32", "곱셈 2,048개를 한 clock에", "", "bias를 넣고, out에 쓸 때 int8로  ②", "depthwise 창 회로"), "#5a4600", nums="① ④ ⑤")
    s.arrow(598, 372, 624, 372, "b", 3)
    box(902, 316, 114, 54, "#eeeeee", "#777777", "acc buffer", ("32 bit 합",))
    box(902, 376, 114, 54, "#eeeeee", "#777777", "out buffer", ("int8, 두 page",))
    s.arrow(878, 346, 900, 346, "b", 3)
    s.arrow(878, 402, 900, 402, "b", 3)
    box(1040, 328, 126, 96, "#dce8f5", BL, "store", ("buffer → DRAM", "쓰면서 residual을", "더하고 max pool"), "#1f3f66", nums="③ ⑥")
    s.arrow(1018, 402, 1038, 402, "b", 3)
    s.path("M1124,426 L1124,500 L276,500 L276,470", BL, 3, arrow="b")
    s.text(700, 516, "결과를 DRAM에 쓴다 (포트 둘을 번갈아)", 11.3, anchor="middle", color=BL)
    s.path("M276,466 L290,466 L290,484 L1082,484 L1082,426", BL, 1.5, arrow="b", dash="5,3")
    s.text(700, 478, "residual 읽기", 11.3, anchor="middle", color=BL)
    # tokens (green)
    s.path("M420,326 L420,219 L624,219", GR, 1.6, arrow="g")
    s.path("M624,232 L432,232 L432,326", GR, 1.6, arrow="g")
    s.text(440, 212, "token: 다 받았다 / 다 썼다", 11, color=GR)
    s.path("M878,222 L1060,222 L1060,326", GR, 1.6, arrow="g")
    s.path("M1072,326 L1072,234 L878,234", GR, 1.6, arrow="g")
    s.text(968, 250, "token", 11, color=GR)
    s.rect(1040, 190, 60, 20, "#fff1e6", NUMC, 1.1, 10)
    s.text(1070, 205, "⑩", 12.5, anchor="middle", weight="bold", color=NUMC)
    s.rect(444, 176, 28, 20, "#fff1e6", NUMC, 1.1, 10)
    s.text(458, 191, "⑩", 12.5, anchor="middle", weight="bold", color=NUMC)
    s.text(866, 104, "⑦ 블록은 모두 직접 쓴 RTL (Verilog)", 11.3, weight="bold", color=NUMC)
    # line legend
    lx = 540
    for col, w_, lab in ((BL, 3, "데이터"), (PU, 1.6, "명령"), (GR, 1.6, "token (기다림 신호)")):
        s.line(lx, 100, lx + 26, 100, col, w_)
        s.text(lx + 32, 104, lab, 11.3, color="#333333")
        lx += 32 + tw(lab, 11.3) + 22
    # ---------------- one tile, step by step
    s.rect(24, 540, 1152, 96, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 568, "tile 하나의 차례", 15.5, weight="bold")
    steps = (("1  fetch", "명령을 load, compute,", "store의 queue에 넣는다"), ("2  load", "입력과 weight를", "buffer로 읽는다"), ("3  GEMM", "곱하고 더한다.", "int8로 줄여 out에 쓴다"),
             ("4  store", "out을 DRAM에 쓴다.", "쓰면서 더하고 고른다"), ("겹침", "3과 4가 도는 동안 다음", "tile의 2가 이미 돈다"))
    for k, (t, l1, l2) in enumerate(steps):
        x = 190 + k * 196
        last = k == 4
        s.rect(x, 552, 180, 72, "#dcefd6" if last else "#ffffff", GR if last else "#b9c0c9", 1.2, 7)
        s.text(x + 12, 572, t, 12.5, weight="bold", color="#225a1d" if last else "#1f3f66")
        s.text(x + 12, 591, l1, 11.3, color="#444444")
        s.text(x + 12, 607, l2, 11.3, color="#444444")
        if k < 3:
            s.arrow(x + 181, 588, x + 195, 588, "k", 1.3)
    # ---------------- the twelve methods, where they live
    s.rect(24, 652, 1152, 150, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 680, "번호 = 중요한 방법 12개가 사는 자리", 15.5, weight="bold")
    meth = (("①", "systolic GEMM (weight는 칸에, 입력을 흘림)"), ("②", "int8로 줄이는 일과 bias를 GEMM 안에서"), ("③", "load / store를 RTL DMA로 (요청을 미리)"),
            ("④", "GEMM만 따로 빠른 클럭 (580 MHz)"), ("⑤", "32 × 32 GEMM (배열 둘, DSP 하나에 곱 둘)"), ("⑥", "residual 더하기, max pool을 store에서"),
            ("⑦", "모든 블록을 RTL로, 자원 줄이기"), ("⑧", "layer 사이를 SAVTA 배치 그대로"), ("⑨", "명령을 기록해 두고 복사본만 돌림"),
            ("⑩", "token을 앞당겨 load, store, GEMM을 겹침"), ("⑪", "첫 conv를 채널로 접음"), ("⑫", "conv마다 tile과 thread를 재서 고름"))
    for k, (n, t) in enumerate(meth):
        x, y = 44 + (k // 4) * 380, 702 + (k % 4) * 23
        s.text(x, y, n, 13, weight="bold", color=NUMC)
        s.text(x + 22, y, t, 12.3, color="#333333")
    # ---------------- numbers
    KY = 818
    s.rect(24, KY, 1152, 92, "#fff6d6", "#c9a400", 1.6, 10)
    s.text(44, KY + 32, "지금의 SAVTA 하나: 곱셈 2,048개 (32 × 32 × 2), SAVTA 403 MHz / GEMM 580 MHz, ResNet50 한 장 9.67 ms (103.4 fps)", 16.5, weight="bold")
    s.text(44, KY + 58, "· 자원: LUT 47,731 · BRAM36 225.5 · DSP 593  (AMD DPU B4096은 53,540 · 257 · 562).  HP 포트 2개, HLS 블록 없음", 13, color="#333333")
    s.text(44, KY + 78, "· buffer(BRAM): wgt 64 · acc 64 · out 32 · inp 29.  GEMM과 buffer만 빠른 클럭에 있고, 그 밖의 블록은 buffer를 사이에 두고 만난다", 13, color="#333333")
    return s


#### JO added (2026-12-26, docs/vertune_m1_test_report.md 2.1): the whole flow, model file -> compiler (PC, once) -> executable ->
#### runtime on the board's CPU -> SAVTA, for readers who have not seen the stack
@fig(21, "flow")
def f21():
    s = Svg(1200, 634, "Vertune M1의 흐름: 모델 파일에서 분류 결과까지")
    # ---------------- left: on the PC, once
    s.rect(24, 62, 540, 548, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(44, 92, "PC에서 한 번: 모델을 실행 파일로 바꾼다", 15.5, weight="bold")
    s.box(44, 108, 240, 62, "mem", ["float로 학습된 모델"], 12.5, title="모델 파일 (ONNX)", tsize=14)
    s.box(304, 108, 240, 62, "mem", ["값의 범위를 재는 데 쓴다"], 12.5, title="보정 이미지 약 200장", tsize=14)
    s.arrow(164, 172, 164, 204, "a")
    s.arrow(424, 172, 424, 204, "a")
    CF, CS = C["cpu"]
    s.rect(44, 206, 500, 250, CF, CS, 1.5, 8)
    s.text(60, 232, "컴파일러", 15.5, weight="bold", color="#7a4208")
    s.text(132, 232, "공개 소스 Glow + TVM (ETRI NEST-C)에서 발전", 12.5, color="#7a4208")
    steps = (("①", "모델을 읽고 그래프를 정리한다", "쓰지 않는 계산을 없애고 상수를 미리 셈한다"),
             ("②", "float를 int8로 바꾼다 (양자화)", "반올림 방향을 골라 정확도를 지킨다"),
             ("③", "layer를 묶는다", "conv + residual 더하기 + relu + pool을 SAVTA 호출 하나로"),
             ("④", "conv마다 tile 크기를 고른다", "SAVTA의 buffer에 맞게 나누는 크기. 보드에서 재서 찾은 표를 쓴다"),
             ("⑤", "코드를 만든다", "SAVTA를 부르는 C++ 코드와 SAVTA 배치로 쓴 weight"))
    for i, (n, a, b) in enumerate(steps):
        y = 262 + i * 39
        s.text(62, y, n, 14, weight="bold", color="#7a4208")
        s.text(86, y, a, 13.5, weight="bold")
        s.text(86, y + 17, b, 11.8, color="#555555")
    s.arrow(294, 458, 294, 488, "a")
    s.box(44, 490, 500, 96, "new", ["SAVTA를 부르는 코드 + runtime  /  int8 weight 파일", "모델마다 하나. 하드웨어 (bitstream)는 모든 모델이 같은 것을 쓴다"], 12.5,
          title="실행 파일 (보드용)", tsize=14.5)
    # ---------------- the copy to the board
    s.text(580, 558, "보드로", 11.5, anchor="middle", color="#2c6a26")
    s.text(580, 573, "복사", 11.5, anchor="middle", color="#2c6a26")
    # ---------------- right: on the board, every image
    s.rect(596, 62, 580, 548, "#fafbfc", "#c9ced6", 1.2, 10)
    s.text(616, 92, "ZCU102 보드에서 이미지마다: 추론", 15.5, weight="bold")
    s.path("M 546 538 L 580 538 L 580 265 L 612 265", "g", 2.2, arrow="g")
    s.box(616, 108, 250, 62, "mem", ["224 × 224 × 3, 화소당 8 bit"], 12.5, title="입력 이미지", tsize=14)
    s.box(906, 108, 250, 62, "new", ["1,000 종류 가운데 하나"], 12.5, title="결과: 분류 번호", tsize=14)
    s.arrow(741, 172, 741, 198, "a")
    s.arrow(1031, 198, 1031, 172, "a")
    s.rect(616, 200, 540, 130, CF, CS, 1.5, 8)
    s.text(632, 224, "CPU (ARM Cortex-A53, 1 core)", 14.5, weight="bold", color="#7a4208")
    for k, (t, l1, l2) in enumerate((("실행 파일", "layer의 차례대로", "SAVTA를 부른다"),
                                     ("runtime", "명령을 만들고 기록해 다시 쓴다.", "읽기·계산·쓰기를 겹친다"),
                                     ("driver", "SAVTA를 시작시키고", "끝나기를 기다린다"))):
        x = 628 + k * 176
        s.rect(x, 236, 164, 82, "#ffffff", CS, 1.1, 6)
        s.text(x + 82, 257, t, 13.5, anchor="middle", weight="bold")
        s.text(x + 82, 278, l1, 11.2, anchor="middle", color="#444444")
        s.text(x + 82, 295, l2, 11.2, anchor="middle", color="#444444")
        if k < 2:
            s.arrow(x + 165, 277, x + 175, 277, "o", 1.4)
    s.arrow(790, 332, 790, 364, "o", 1.8, both=True)
    s.text(800, 353, "입력, 명령을 쓰고 결과를 읽는다", 11.5, color="#555555")
    s.box(616, 366, 540, 60, "dram", ["입력  ·  weight  ·  명령  ·  layer마다의 결과"], 12.5, title="DRAM (CPU와 SAVTA가 함께 쓴다)", tsize=14)
    s.arrow(790, 428, 790, 460, "b", 1.8, both=True)
    s.text(800, 449, "SAVTA가 직접 읽고 쓴다", 11.5, color="#555555")
    EF, ES = C["evta"]
    s.rect(616, 462, 540, 124, EF, ES, 1.5, 8)
    s.text(632, 486, "SAVTA (FPGA 안의 NPU IP)", 14.5, weight="bold", color="#1d4273")
    s.text(1144, 486, "공개 소스 VTA (ETRI EVTA)에서 발전", 12, anchor="end", color="#1d4273")
    for k, (t, l1) in enumerate((("fetch", "명령을 나눠 줌"), ("load", "DRAM → buffer"), ("GEMM", "곱하고 더함"), ("store", "buffer → DRAM"))):
        x = 628 + k * 132
        s.rect(x, 498, 120, 76, "#ffffff", ES, 1.1, 6)
        s.text(x + 60, 530, t, 14, anchor="middle", weight="bold", color="#1d4273")
        s.text(x + 60, 552, l1, 11.5, anchor="middle", color="#444444")
        if k < 3:
            s.arrow(x + 121, 536, x + 131, 536, "b", 1.4)
    return s


def main():
    nums = [int(a) for a in sys.argv[1:]] or sorted(FIGS)
    for n in nums:
        name, f = FIGS[n]
        #### JO changed (2026-12-24): new figures are named savta_ (figures 0 - 7 keep their committed evta_rt_ names)
        path = os.path.join(OUT, f"{'savta' if n >= 8 else 'evta_rt'}_{n:02d}_{name}.svg")
        f().save(path)
        print(path)


if __name__ == "__main__":
    main()
