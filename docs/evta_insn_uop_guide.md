# EVTA의 call, run, instruction, uop: 코드와 실제 dump로 따라가기

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

bundle의 연산 호출 하나가 어떻게 하드웨어 명령과 uop으로 펼쳐지는지, 코드와 보드에서 받은 실제 명령 열(`EVTA_REPLAY_DUMP`)로 따라간다. "command buffer"가 무엇이고 지금 코드의 무엇과 대응하는지도 적는다.
- runtime 전체 구조: [evta_runtime_arch.md](evta_runtime_arch.md)
- tile마다 LOAD가 받는 token: [evta_load_ahead_guide.md](evta_load_ahead_guide.md)
- 이 명령 열을 시간으로 바꾸는 모델: [evta_runsim.md](evta_runsim.md)

## 1. 네 단계

![그림 I1](figs/evta_insn_01_levels.svg)

| 단위 | 누가 만드나 | 크기 (Resnet18 1×1 / 2 conv 하나) |
|---|---|---|
| **call** | 컴파일러가 만든 bundle(C++)의 연산 호출 | `convolution_wo_tr(...)` 하나 = conv 층 하나 |
| **run** | vtalib이 call 하나를 명령 열로 펼친 것. EVTA를 한 번 시작해 `FINISH`까지 | instruction 130개 |
| **instruction** | run 안의 256-bit 하드웨어 명령 | `LOAD`, `GEMM`, `ALU`, `STORE`, `FINISH`. tile 하나에 6–7개 |
| **uop** | GEMM / ALU instruction이 루프로 도는 가장 안쪽 한 step의 주소 세 개 | GEMM 하나가 uop 28개를 4 × 7번 = 784 step |

- **tile 하나는 instruction 하나가 아니다.** 입력 LOAD, weight LOAD(virtual thread마다), uop LOAD, GEMM(thread마다), 결과 STORE가 모여 tile 하나를 처리한다.
- **uop 하나 = acc[dst] += inp[src] · wgt[wgt].** 입력 픽셀 하나의 16채널(int8 × 16)에 16 × 16 weight 블록 하나를 곱해, 출력 픽셀 하나의 16채널(int32 × 16)에 더한다. systolic GEMM은 cycle마다 한 step을 한다.
- 같은 모델의 다른 run: 3 × 3 conv(rec 3)는 instruction 210개, uop 5,378개다.

## 2. 명령이 만들어져 하드웨어에 가는 길

![그림 I2](figs/evta_insn_02_path.svg)

| 층 | 코드 | 하는 일 |
|---|---|---|
| bundle | 생성된 `<model>.cpp` | `convolution_wo_tr(vtaCmdH, ...)` 같은 call을 순서대로 부른다 |
| Bundle 계층 | `vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp` `conv_kernel` | tile 루프를 돌며 명령 API를 부른다 |
| CommandQueue | `include/zcu102/cmd_queue.h` `class CommandQueue` | instruction과 uop를 CMA 버퍼에 쌓고, `VTASynchronize`에서 run 하나로 실행한다 |
| driver | `lib/zcu102/pynq_driver.cc` | fetch 모듈에 명령 주소와 개수를 쓰고 START, done을 polling |
| 하드웨어 | fetch, load, compute, store | fetch가 명령을 종류별 queue로 나누고, 세 모듈이 token으로 맞물려 따로 돈다 |

명령 API와 그것이 만드는 instruction:

| API | instruction |
|---|---|
| `VTALoadBuffer2D(cmd, buf, off, x, y, stride, pads, sram, type)` | `LOAD` 하나 (DRAM → inp / wgt / acc / uop SRAM, 2D) |
| `VTAPushGEMMOp(cmd, &handle, gemmop_1x1, &ctx, 0)` | uop 목록(처음이면 만들고, uop SRAM에 없으면 uop `LOAD`) + `GEMM` 하나 |
| `VTAPushALUOp(...)` | 같은 방식으로 `ALU` 하나 |
| `VTAStoreBuffer2D(...)` | `STORE` 하나 (out SRAM → DRAM) |
| `VTADepPush(from, to)` / `VTADepPop(from, to)` | 앞뒤 명령의 token 비트 |
| `VTASynchronize(cmd, ...)` | `FINISH`를 붙이고 run 실행 |

### 2.1 command와 command buffer

- **코드의 "command"는 하드웨어 명령의 종류가 아니다.** instruction을 쌓는 소프트웨어 큐의 이름이다. `CommandQueue`가 EVTA마다 하나 있고, 핸들이 `VTACommandHandle`(bundle의 `vtaCmdH`)이다.
  - 그 안에 InsnQueue(256-bit instruction 열)와 UopQueue(uop 목록)가 CMA 버퍼로 있다.
- **"command buffer"는 IREE HAL의 용어다**([unified_runtime_plan.md](unified_runtime_plan.md) §5). 여러 dispatch(우리로 치면 여러 call)를 기록해 두었다가 한 번에 제출하는 묶음이다.
- **지금 코드에는 command buffer가 없다.** call 하나마다 run 하나를 만들고, 끝날 때까지 CPU가 기다린다(동기).
- 가장 가까운 것은 둘이다.
  - InsnQueue 버퍼: run 하나의 명령
  - record / replay 기록: call 하나의 명령, uop, 그리고 buffer 주소를 고칠 표. 같은 call의 두 번째부터는 주소만 고쳐 다시 실행한다.
- 여러 call을 run 하나로 이으면 HAL의 command buffer가 된다. 층 묶기(층 사이 결과를 DDR에 쓰지 않기)도 이 위에서 한다.

## 3. instruction

`vta-hw-zcu102-systolic/include/vta/hw_spec.h`(vtalib의 같은 파일과 짝; `memory_type`은 이 bitstream에서 2 bit).

**LOAD / STORE:** 2D 복사 하나다.

```c
typedef struct {
  uint64_t opcode : 3;                        // 0 LOAD, 1 STORE, 2 GEMM, 3 FINISH, 4 ALU
  uint64_t pop_prev_dep : 1, pop_next_dep : 1, push_prev_dep : 1, push_next_dep : 1;
  uint64_t memory_type : 2;                   // 0 uop, 1 wgt, 2 inp, 3 acc (bias)
  uint64_t sram_base : 16;                    // SRAM entry
  uint64_t dram_base : 32;                    // DRAM 원소 주소 (물리 주소 / 원소 byte)
  uint64_t y_size : 16, x_size : 16, x_stride : 16;   // 행 y개, 행마다 원소 x개, 행 간격
  uint64_t y_pad_0 : 4, y_pad_1 : 4, x_pad_0 : 4, x_pad_1 : 4;   // 0으로 채울 가장자리
} VTAMemInsn;
```

**GEMM:** "uop 범위를 2중 루프로 돌라"는 명령이다. 필드는 `uop_bgn`, `uop_end`, `iter_out`, `iter_in`이고, dst / src / wgt마다 바깥과 안쪽 루프의 증가량(`*_factor_out`, `*_factor_in`)이 있다. 거기에 다음 비트가 붙는다.
- `reset`: acc를 0으로. `bias_reset`이면 미리 LOAD한 bias로
- `rq_*`: out에 쓸 때 반올림 shift와 clip(requantize)
- `dw_win`: depthwise 창 장치

**ALU:** acc에 MIN / MAX / ADD / SHR(ALU 확장 bitstream은 MUL, LUT 등도). 상수 또는 다른 acc entry와 계산한다. GEMM과 같은 2중 루프 × uop 범위 모양이다.

## 4. uop와 GEMM 루프

```c
typedef struct {
  uint64_t dst_idx : ...;   // acc entry: 출력 픽셀 하나의 16채널 int32
  uint64_t src_idx : ...;   // inp entry: 입력 픽셀 하나의 16채널 int8
  uint64_t wgt_idx : ...;   // wgt entry: 16×16 int8 블록
} VTAUop;
```

![그림 I3](figs/evta_insn_03_gemm.svg)

하드웨어가 GEMM 명령 하나를 도는 방식(`vta-hw-zcu102-systolic/hardware/xilinx/src/vta.cc` `gemm()`. systolic 판은 같은 순서를 RTL `gemm_sa`가 한다):

```c
EXE_OUT_LOOP: for (int it_out = 0; it_out < insn.iter_out; it_out++) {
  EXE_IN_LOOP: for (int it_in = 0; it_in < insn.iter_in; it_in++) {
    READ_GEMM_UOP: for (int upc = insn.uop_bgn; upc < insn.uop_end; upc++) {
      uop_T uop = uop_mem[upc];
      // dst = uop.dst + it_out * dst_factor_out + it_in * dst_factor_in   (src, wgt도 같은 식)
      // acc[dst] += inp[src] * wgt[wgt]
```

vtalib이 1 × 1 conv의 uop 목록을 만드는 코드(`VTABundle.cpp` `gemmop_1x1_xinner`):

```c
VTAUopLoopBegin(cmdh, ctx->n_kernel_, ctx->outKF(), 0, ctx->wgt_kernel_factor_);       // it_out: kernel
VTAUopLoopBegin(cmdh, ctx->tile_size_h_, ctx->tile_size_w_, ctx->stride_h_ * ctx->in_tile_size_w_, 0); // it_in: 행
for (int dx = 0; dx < ctx->kernel_h_; dx++)
  for (int x = 0; x < ctx->tile_size_w_; x++)                                           // uop: 열
    VTAUopPush(cmdh, 0, 0, ctx->output_base_addr_ + x,
               ctx->input_base_addr_ + dx * ctx->in_tile_size_w_ + x * ctx->stride_w_,
               ctx->weight_base_addr_ + dx * ctx->kernel_w_, 0, 0, 0);
VTAUopLoopEnd(cmdh);
VTAUopLoopEnd(cmdh);
```

- `VTAUopLoopBegin(n, dst_factor, src_factor, wgt_factor)` 두 번이 GEMM 명령의 `iter_out` / `iter_in`과 증가량이 된다.
- `VTAUopPush(dst, src, wgt)`가 uop 하나다.
- **같은 tile 모양이면 uop 목록을 다시 만들지 않는다.** `VTAPushGEMMOp`가 context 구조체(tile 크기, kernel 수, 주소 등)로 이미 만든 uop kernel을 찾는다. UopQueue는 그 kernel이 uop SRAM에 남아 있으면 uop LOAD도 넣지 않는다.

## 5. 실제 run 하나 (Resnet18 1 × 1 / stride 2 downsample conv)

보드에서 `EVTA_REPLAY_DUMP`로 받은 run(rec 5)의 앞부분이다(`runsim_capture.sh`, [evta_runsim.md](evta_runsim.md)). 둘째 칸의 4자리는 `pop_prev pop_next push_prev push_next`다.

```
 0 LOAD 0000 mem 3 sram 784  dram 31399808  y 1 x 4 ...            bias (thread 0) → acc
 1 LOAD 0000 mem 0 sram 0    dram 251245056 y 1 x 1 ...            uop 1개
 2 GEMM 0010 reset 2 uop 0 1 iter 4 196 dst 196 1 src 1 0 wgt 0 0 rq 0 5 -128 127   bias reset
 3 LOAD 0000 mem 3 sram 1808 ...                                    bias (thread 1)
 4 LOAD 0000 mem 0 sram 1 ...
 5 GEMM 0010 reset 2 uop 1 2 iter 4 196 ...
 6 LOAD 0100 mem 2 sram 1024 dram 130236416 y 13 x 55 stride 56 ...   tile 입력 13행 × 55열
 7 LOAD 0001 mem 1 sram 0    dram 7849920   y 1 x 16 stride 4 ...    weight thread 0 (16 entry)
 8 LOAD 0101 mem 1 sram 512  dram 7849936   y 1 x 16 stride 4 ...    weight thread 1
 9 LOAD 1000 mem 0 sram 2    dram 251245058 y 1 x 28 ...             uop 28개
10 GEMM 0010 reset 0 uop 2 30 iter 4 7 dst 196 28 src 0 110 wgt 4 0 rq 0 5 -128 127   thread 0: 784 step
11 LOAD 1000 mem 0 sram 30 ...                                       uop 28개 (thread 1)
12 GEMM 0010 reset 0 uop 30 58 iter 4 7 ...                          thread 1
13 LOAD 0101 mem 2 sram 0 dram 130239552 y 13 x 55 ...               다음 tile 입력
...
```

uop(`uop 번호 dst src wgt`):

```
uop 2  0 1024 0
uop 3  1 1026 0      ← 열마다 dst +1, src +2 (stride 2)
uop 4  2 1028 0
```

GEMM 10번 읽기:
- `uop 2 30`: uop 28개(열 28개)
- `iter 4 7`: kernel(출력 채널 블록) 4개 × 출력 행 7개
- `dst 196 28`: kernel마다 acc +196(7 × 28), 행마다 +28
- `src 0 110`: 행마다 inp +110(입력 두 행 = 55 × 2, stride 2)
- `wgt 4 0`: kernel마다 weight +4(입력 채널 블록 4개)

이 run 전체: instruction 130개(LOAD 80, GEMM 40, STORE 9), uop 226개.

## 6. tile 하나가 세 모듈에서 도는 모습

![그림 I4](figs/evta_insn_04_tile.svg)

- **세 모듈이 따로 돈다.** load 모듈은 LOAD inp / wgt, compute 모듈은 GEMM / ALU와 작은 LOAD(uop, bias), store 모듈은 STORE를 처리한다.
- **token으로 순서를 맞춘다.** 예: "LOAD 0101" = 앞 GEMM이 SRAM 자리를 비웠다는 token을 받고(pop_next), 다 읽으면 GEMM에 알린다(push_next).
- **virtual thread 2개:** inp / acc / wgt SRAM을 반씩 써서, thread 0이 GEMM하는 동안 thread 1의 LOAD가 돈다. DMA를 계산 뒤로 숨기는 원래 VTA 방식이다.
- 지금까지의 최적화 다수가 이 명령 열을 바꾸는 일이다.

| 기능 | 명령 열에서 바뀌는 것 |
|---|---|
| record / replay | 같은 call의 명령을 새로 만들지 않고, 기록한 열의 주소만 고친다 |
| DMA 묶기 (`EVTA_CONV_BURST`) | 연속인 행의 LOAD / STORE를 행 하나로 |
| 1 × 1 weight 한 LOAD, 묶음 LOAD (`EVTA_WGT_FIT`, `EVTA_WGT_CHUNK`) | weight LOAD의 행 수와 길이 |
| LOAD 앞당기기 (`EVTA_LOAD_AHEAD`) | 다음 tile LOAD가 받는 token |
| bias reset, requantize (`_rq` bitstream) | ALU 명령 대신 GEMM 명령의 비트 |
| RTL DMA (`_dma` bitstream, [evta_dma.md](evta_dma.md)) | 명령은 그대로, load 모듈이 행을 기다리지 않고 미리 요청 |

## 7. 직접 보는 법

```bash
# 보드: run마다의 명령과 uop (text), run마다의 시간
cd vtabundles_xcmpl && sudo ../vtalib-zcu102-systolic/tests/runsim_capture.sh /home/xilinx/JO/runsim_dump Resnet18Test
# <dir>/Resnet18Test/rec_<r>_<s>.txt : 명령 줄과 "uop i dst src wgt" 줄,  <dir>/Resnet18Test.runs : EVTA_RUN 줄
grep -v '^uop' <dir>/Resnet18Test/rec_5_0.txt | head -30
python3 vtalib-zcu102-systolic/tests/runsim.py runs <dir>/Resnet18Test     # run마다 시간과 나누기
```

그림 다시 만들기: `python3 docs/figs/gen_evta_insn_figs.py docs/figs`
