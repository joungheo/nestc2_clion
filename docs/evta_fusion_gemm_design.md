# GEMM 확장과 층 묶기 설계 (A 단계)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

GEMM을 4배로 키우는 것과 여러 층을 on-chip에서 이어 돌리는 것(층 묶기)을 한 설계로 정한다. §1–§9는 무엇을 고르고 어떤 순서로 만들지 정한 설계안이다.
§10은 B(GEMM 4배를 single EVTA에)를 실제로 만든 기록이다. 2026-12-02에 333 MHz bitstream이 보드에서 통과했다(Resnet18 1장 22.92 → 12.24 ms, §10.5). §11은 DWU와 `_amul`을 함께 넣은 391.7 MHz 판이다(Resnet18 11.05, MobileNetV2Tf 11.08 ms). 코드 설명은 [evta_p2c2_code_review.md](evta_p2c2_code_review.md)에 있다.

## 0. 목표와의 관계

| 목표 | 지금 | 이 설계가 하는 일 |
|---|---|---|
| ① 모델 1개 개발 | MobileNetV2, Resnet18 최적화, 다른 모델 일부 | 같은 모델들을 더 빠르게 |
| ② 600 GOPS | Resnet18 multi4 642 GOPS | single 하나로 그 근처까지(GEMM 4배) |
| ③ DPU + 5 % | MobileNetV2Tf multi4 303.9 fps(DPU S 270, 113 %) | single에서 DPU S(B4096 1개)와 맞서기 |

## 1. 왜 함께 하나

비용 모델([evta_runsim.md](evta_runsim.md), `_dma2` + uop 합치기 뒤, 1장 EVTA run 합)로 본 값이다. 칸은 "지금 / activation LOAD · STORE 시간 0(층 묶기 상한)"이다.

| 모델 | 1×1(지금)<br>ms | 2×1<br>ms | 1×2<br>ms | 2×2<br>ms | 2×4<br>ms |
|---|---|---|---|---|---|
| Resnet18 | 21.18 / 20.93 | 13.92 / 13.65 | 12.93 / 12.66 | 9.67 / 9.39 | 8.94 / 8.63 |
| Resnet50 | 53.19 / 51.75 | 36.49 / 34.71 | 34.41 / 32.49 | 26.79 / 24.29 | 24.21 / 21.31 |
| VGG16 CIFAR-10 | 4.85 / 4.82 | 3.91 / 3.89 | 3.91 / 3.88 | 3.51 / 3.48 | 3.45 / 3.42 |
| MobileNetV2Tf | 10.94 / 9.86 | 8.48 / 7.37 | 10.00 / 8.90 | 8.07 / 6.91 | 7.86 / 6.67 |
| DeiT-tiny | 24.25 / 22.93 | 17.75 / 16.37 | 18.74 / 17.37 | 15.06 / 13.60 | 14.25 / 12.54 |

- P×C = GEMM 한 step의 픽셀 수 × 출력 채널 묶음 수(`gemm_scale_est.py`와 같은 모델). 400 MHz, SRAM 크기와 weight 전송은 그대로.
- 층 묶기의 몫은 GEMM이 커질수록 커진다: Resnet50 1×1 −2.7 % → 2×2 −9.3 % → 2×4 −12 %, MobileNetV2Tf −10 % → −14 %.
- 2×2 → 2×4는 Resnet50 −10 %뿐이다. 남는 것이 전송과 ALU라, 층 묶기 없이는 GEMM을 키워도 막힌다([evta_gemm_scaling.md](evta_gemm_scaling.md) §5.1과 같은 결론).

## 2. GEMM: 픽셀 2 × 채널 2 (4배, DSP 512)

[evta_gemm_scaling.md](evta_gemm_scaling.md) §1에서 "다음에 만들 것"으로 정한 구성을 그대로 쓴다.

| 항목 | 내용 |
|---|---|
| 구조 | `rtl/gemm_sa_mx.v` PX 1 CA 2: 배열 2벌이 inp(x)를 같이 받고, 배열마다 DSP 하나에 픽셀 2개(packing) |
| 자원 (OOC) | Y219 아래에서 WNS +0.054 ns, LUT 25.1k, BRAM 209, DSP 512. single 전체로는 LUT 약 90k(Y219 아래의 약 76 %) 예상 |
| 검증 상태 | xsim CA 2 seed 7개 PASS, OOC만. single 설계에 넣은 적은 없다 |
| 하드웨어에 더 할 것 | KS(채널 묶음 간격)와 WKO(weight offset)를 명령마다 uop / tag로 보내기. 지금 OOC 모듈은 상수 입력 |
| vtalib | KS 배치는 이미 있다(`EVTA_ACC_KMOD`). 픽셀 packing은 x를 −127..127로 제한 |
| 정확도 | x = −128이 −127이 된다. 부호 있는 activation(MobileNetV2의 relu 없는 add 뒤, DeiT)에서 byte가 바뀐다. 데이터셋 정확도를 다시 잰다 |
| multi4 | EVTA마다 배열 2벌은 LUT가 모자란다(§5.1: 약 245k / 274k). multi4는 픽셀 packing만(EVTA당 LUT 약 +6k) |

**정할 것:** 400 MHz 그대로 갈지, 기본 320 MHz + GEMM 640 MHz로 갈지(§5.1 표: Resnet 9–13 % 더 좋음, 대신 클럭 두 개). 이 문서는 400 MHz로 먼저 만들고, 320 / 640은 뒤에 보는 것을 권한다. 하나씩 바꿔야 원인을 가를 수 있다.

## 3. 참고한 구조

### 3.1 mlir-aie ObjectFifo

- 생산자 하나, 소비자 하나 이상 사이의 순서 있는 buffer 묶음이다. `depth`개 object가 있고(기본 2 = ping-pong), 모든 object는 같은 형(tensor 모양)이다.
- `acquire(Produce | Consume, n)`로 다음 object를 얻고 `release(n)`로 오래된 것부터 놓는다. 놓지 않은 object는 다음 acquire에 다시 나온다(sliding window).
- 컴파일러가 이것을 tile 메모리의 buffer + 하드웨어 lock + DMA BD로 내린다. 두 끝이 같은 메모리에 닿으면 DMA 없이 공유 메모리로 한다.
- 출처: mlir-aie programming guide section-2a.

### 3.2 IREE dispatch / HAL

- **dispatch region:** 함께 돌 연산 묶음(생산자-소비자 fusion)이다. 묶음 사이의 데이터는 메모리(HAL buffer)를 거친다. 묶음 안의 tile 반복과 on-chip buffer는 backend 코드 생성이 정한다.
- **HAL:** executable(장치별 코드 + 진입점), command buffer(dispatch 여러 개를 기록해 한꺼번에 제출), binding(dispatch가 쓰는 buffer), fence.
- [unified_runtime_plan.md](unified_runtime_plan.md) §5의 HAL 초안이 이 모양이다.

### 3.3 EVTA에 대응시키기

| 개념 | mlir-aie / IREE | EVTA 지금 | 이 설계 |
|---|---|---|---|
| 묶음 | dispatch region | vtalib 호출 하나(conv + epilogue, conv + pool 등 고정 패턴) | 층 사슬 하나 = dispatch 하나 |
| 묶음 사이 데이터 | HAL buffer | DRAM buffer | 그대로 |
| 묶음 안 데이터 | ObjectFifo(tile 메모리) | inp / wgt / acc / out SRAM, 호출마다 손으로 배치 | SRAM 위의 fifo(크기, depth, 생산 / 소비 엔진) |
| 동기화 | lock(acquire / release) | token 큐 4개(l2g, g2l, g2s, s2g) | fifo의 acquire / release를 token push / pop으로 |
| 묶음 안 DMA | DMA BD | LOAD / STORE 명령 | + out → inp 이동(MOV) |
| 실행 단위 | executable + command buffer | replay 기록(명령 + uop + relocation), `gConvBatch` | dispatch마다 replay 하나, 여러 개를 한 run으로 |

- EVTA의 token은 엔진 쌍마다 고정된 큐 하나라, 임의의 fifo마다 lock을 두는 AIE보다 제약이 크다. fifo가 많아도 같은 엔진 쌍이면 같은 큐를 순서대로 쓴다. 그래서 fifo의 acquire / release 순서는 엔진마다 명령 순서와 같아야 한다(컴파일러가 보장).

## 4. 제안 IR (세 층)

### 4.1 L1 그래프: 묶음(dispatch)

```
FusionGroup {
  ops:      [conv1x1 expand, dwconv3x3, conv1x1 project, add]    # 사슬, 하나의 출력
  inputs:   DRAM binding (+ residual)
  outputs:  DRAM binding
  tile:     출력 tile 모양(행 수 × 폭 × 채널), 층마다 필요한 입력 tile(halo 포함)
}
```

- VTASave가 그래프에서 묶을 수 있는 사슬을 찾는다. 기준은 §5의 SRAM 예산에 들어가는지다.
- 첫 대상 후보: MobileNetV2 inverted residual(1×1 → dw 3×3 → 1×1 + add), Resnet basic block(3×3 → 3×3 + add), DeiT MLP(fc1 → GELU → fc2, 행 단위라 halo 없음).

### 4.2 L2 tile 프로그램 (EVTA backend 안)

```
fifo  x0  : dram  -> inp   (LOAD,  depth 2)      # 묶음 입력 tile
fifo  y1  : acc   -> inp   (MOV,   depth 2)      # 1층 출력 = 2층 입력, DRAM을 거치지 않음
fifo  y2  : acc   -> dram  (STORE, depth 2)      # 묶음 출력
weights w1, w2 : wgt (묶음 동안 상주)
for tile t:
  acquire x0.cons ; gemm w1 x0 -> acc ; alu epilogue ; release x0
  acquire y1.prod ; mov acc/out -> y1 ; release y1.prod
  acquire y1.cons ; gemm w2 y1 -> acc ; ... ; acquire y2.prod ; store
```

- vtalib `conv_kernel`이 지금 손으로 하는 일(SRAM 주소, virtual thread 2개 = depth 2, token 순서)을 fifo 선언에서 만든다.
- 내리는 곳은 지금처럼 vtalib(실행 중, replay로 한 번만)이다. 나중에 AOT(컴파일 때 명령 생성)로 옮기기 쉽게 L2를 데이터로 둔다.

### 4.3 L3 runtime / HAL

- 묶음 하나 = executable 하나(replay 기록). 묶음 여러 개를 command buffer 하나로 제출한다(지금 `gConvBatch`, replay 잇기의 일반화).
- HAL API는 [unified_runtime_plan.md](unified_runtime_plan.md) §5 초안을 그대로 쓴다.

## 5. SRAM 예산 (single)

| buffer | 크기 | entry | 묶기에서의 쓰임 |
|---|---|---|---|
| inp | 64 KB | 4,096 × 16 B | 묶음 입력 tile + 중간 tile(MOV로 들어옴) |
| wgt | 512 KB | 2,048 × 256 B | 묶음의 모든 층 weight 상주 |
| acc | 256 KB | 4,096 × 64 B | 층마다 int32 결과 |
| out | 64 KB | 4,096 × 16 B | int8 결과(MOV / STORE의 출발점) |
| uop | 64 KB | 16,384 × 4 B | 묶음의 uop |

- **inp가 가장 빠듯하다.** 예: Resnet18 56×56×64 층 두 개를 8행씩 묶으면 1층 입력(halo 포함 12행 × 58 × 4 entry = 2,784)과 중간(10행 × 58 × 4 = 2,320)으로 5,104 entry라 4,096을 넘는다. 폭을 나누거나 행을 줄여야 하고, 그만큼 halo 재계산이 는다.
- **BRAM은 여유가 있다.** 지금 single은 RAMB36 254개이고, Y219 아래 영역은 약 559개다. inp 64 KB는 RAMB36 약 15개라 256 KB로 늘려도 약 +45개다. 명령의 sram 필드(16 bit = 65,536 entry)도 충분하다.
- **정할 것:** inp를 128 KB 또는 256 KB로 늘릴지. A2의 계획 도구로 모델별 이득을 보고 정한다.

## 6. 하드웨어: out → inp 이동(MOV)

- **어디에:** RTL store 모듈(`store_dma.v`)에 둔다. store는 이미 out SRAM을 읽는다. 목적지를 DRAM 대신 inp SRAM으로 하는 명령 비트 하나를 더한다.
- **token은 새로 필요 없다.** 데이터가 out에 준비됐다는 것은 compute → store(g2s)로, inp에 다 썼다는 것은 store → compute(s2g)로 알린다. inp 자리를 다시 써도 되는지(compute가 다 읽었는지)도 g2s다. 지금 있는 두 큐로 된다.
- **inp SRAM 쓰기 포트:** port A를 load 모듈이 쓰고 있다. load와 store(MOV)의 쓰기를 고르는 중재기를 둔다. 둘 다 RTL이라 넣을 수 있다.
- **확인:** testbench(무작위 LOAD / MOV 섞기), 그다음 bitstream.

## 7. 순서

| 단계 | 내용 | 산출물 | 규모 |
|---|---|---|---|
| A1 | 이 문서 | 설계안, 정할 것 목록 | 끝 |
| A2 | 계획 도구 (**결과 §9**): 모델 그래프에서 묶을 사슬과 tile을 SRAM 예산 안에서 고르고, 그 사슬의 activation 전송만 runsim에서 0으로 두어 모델별 이득을 낸다(inp 64 / 128 / 256 KB, GEMM 1×1 / 2×2) | `tests/fusion_plan.py`, 표 | 며칠 |
| B | GEMM P2C2를 single에 넣기: KS / WKO를 uop / tag로, vtalib x 제한, testbench, bitstream, 7개 모델 dump(x 제한 끔과 비교) + 정확도 | bitstream `_p2c2`, 보고 | 1–2주 |
| C | 층 묶기: store MOV + inp 중재기(RTL, tb), vtalib 묶음 커널(첫 패턴 하나), VTASave 사슬 찾기, dump 비교 | bitstream `_mov`, `-vta-fuse-chain` | 2–3주 |
| D | multi4: 픽셀 packing + MOV + RTL DMA | bitstream | 1주 + 빌드 |

- B와 C는 A2에서 SRAM 배분이 정해지면 나란히 갈 수 있다. C의 첫 패턴은 A2 표에서 이득이 가장 큰 것으로 한다.

## 8. 정할 것

1. GEMM 클럭: 400 MHz(먼저) 또는 320 / 640 MHz.
2. inp SRAM 크기: 64 / 128 / 256 KB (A2 결과로).
3. 층 묶기 첫 패턴: MobileNetV2 inverted residual, Resnet basic block, DeiT MLP 중 하나 (A2 결과로).
4. 픽셀 packing의 x 제한(−127..127)으로 바뀌는 byte: 정확도를 다시 재고 받아들일지.

## 9. A2 결과: 층 묶기로 실제로 줄일 수 있는 것 (`tests/fusion_plan.py`)

**방법.** 묶음 그래프는 bundle이 아니라 DRAM 주소에서 만든다: 호출 P의 STORE가 쓴 byte를 호출 C의 inp LOAD가 읽으면 P → C. 같은 입력(`runsim_capture.sh`, `_dma2`), uop 합치기 반영.

- 규칙 `whole`: 바로 이어지는 P → P+1 중 중간 tensor 전체가 inp 절반에 들어가는 것.
- 규칙 `group`: 이어지는 호출을 묶어 가며, 묶음 안에서 만들어져 묶음 안에서 아직 읽힐 tensor(residual 포함)의 합이 inp 절반에 들어가는 동안 키운다.
- 묶은 tensor는 C의 LOAD가 DRAM 시간 0, P의 STORE는 out → inp 이동(16 B / cycle) 또는 0("free": GEMM이 제자리에서 읽는 경우의 상한). 묶음 밖에서도 읽히면 STORE는 남긴다.

**결과 (2×2 GEMM, 1장 EVTA run 합, `group`, 이동 16 B / cycle → free):**

| 모델 | 지금<br>ms | inp 64 KB<br>ms | inp 256 KB<br>ms | 제한 없음<br>ms | activation 전송 0<br>ms |
|---|---|---|---|---|---|
| Resnet18 | 9.67 | 9.67 → 9.66 | 9.64 → 9.60 | 9.62 → 9.52 | 9.39 |
| Resnet50 | 26.79 | 26.78 → 26.77 | 26.60 → 26.58 | 25.77 → 25.41 | 24.29 |
| VGG16 CIFAR-10 | 3.51 | 3.50 → 3.49 | 3.49 → 3.48 | 3.49 → 3.48 | 3.48 |
| MobileNetV2Tf | 8.07 | 8.04 → 8.03 | 8.00 → 7.96 | 7.84 → 7.44 | 6.91 |
| DeiT-tiny | 15.06 | 15.06 → 15.06 | 15.03 → 15.02 | 15.00 → 14.99 | 13.60 |

- "제한 없음"은 tensor 전체가 SRAM에 들어간다고 본 값이다. 실제로는 행 단위 tile + halo 재계산(복잡)이 있어야 그 근처까지 간다.
- **inp를 256 KB로 늘려도 tensor 전체를 담는 묶기는 0.01–0.2 ms다.** 묶을 수 있는 tensor는 뒤쪽 작은 층들뿐이고, 거기는 전송이 이미 계산 뒤에 숨어 있다.
- **out → inp 이동 비용이 크다.** 16 B / cycle 이동은 DRAM 쓰기(12.75 B / cycle)와 거의 같아서, STORE를 이동으로 바꿔도 시간이 거의 줄지 않는다. 이득은 C의 LOAD 쪽에서만 나온다. GEMM이 out / acc를 제자리에서 입력으로 읽는 구조("free")여야 제한 없음 쪽 이득이 나온다.
- **activation 전송 0과의 차이는 묶기로 못 없앤다.** 그 몫은 모델 첫 입력과 마지막 출력, 호출 사이 CPU 연산이 읽고 쓰는 tensor(DeiT가 대부분), 한 호출 안에서 inp를 다시 읽는 것(Resnet50: inp LOAD 29.8 MB 중 고유 16.5 MB)이다.

**같은 입력으로 본 다른 후보 (2×2):**

| 후보 | Resnet18 | Resnet50 | VGG16 | MobileNetV2Tf | DeiT |
|---|---|---|---|---|---|
| 지금 | 9.67 | 26.79 | 3.51 | 8.07 | 15.06 |
| 호출 안 inp 다시 읽기 0 (큰 inp buffer) | 9.67 | 26.03 | 3.51 | 8.04 | 15.06 |
| 호출 안 wgt 다시 읽기 0 | 9.67 | 26.74 | 3.51 | 8.07 | 15.02 |

- 단위 ms. Resnet50의 inp 다시 읽기(64 KB inp라 filter 묶음마다 입력을 다시 읽음)가 층 묶기보다 크다. 이것은 inp를 키우고 vtalib의 반복 순서만 바꾸면 되는 일이다.

**판단 (A2):**
1. **B(GEMM 4배)를 먼저 한다.** 1×1 → 2×2가 모든 모델에서 가장 크다(Resnet50 53.2 → 26.8 ms).
2. **층 묶기(C)는 미룬다.** 지금 SRAM과 이동 방식으로는 2×2에서도 모델당 0.2 ms 안쪽이다. 하려면 "GEMM이 out / acc를 입력으로 읽기" + 행 tile 묶기가 함께 있어야 하고, 그때 상한이 Resnet50 −1.4 ms, MobileNetV2Tf −0.6 ms다.
3. **그 대신 B 다음 후보:** Resnet50 inp 다시 읽기(inp 크게 + 반복 순서, −0.8 ms), DeiT의 호출 사이 CPU 연산(1장 33.7 ms 중 EVTA 밖 약 7 ms), ALU 시간.
4. 이 판단은 A2 모델(비용 모델, 주소로 만든 그래프)의 상한이다. 큰 모델(ResNet50 등)의 앞쪽 층을 행 tile로 묶는 효과는 "제한 없음" 열이 상한이다.

```bash
# PC: 7개 모델의 입력은 보드에서 runsim_capture.sh (BIN=..._dma2...) 로 받는다
vtalib-zcu102-systolic/tests/fusion_plan.py --rule group --move free --pc 1x1,2x2 <out>/Resnet50Test ...   # -v: 호출 사이 tensor 목록
```

## 10. B 상세: GEMM 4배를 single에 넣기 (2026-12-01 정함)

결정: 픽셀 2개 = DSP packing, 채널 2개 = 배열 2벌, 400 MHz(클럭 2배는 DSP 최대 약 644 MHz라 불가). 층 묶기는 미룬다.

| 항목 | 정한 것 | 까닭 |
|---|---|---|
| 짝이 안 맞는 명령 | uop에 `c1` 비트(배열 0만 씀). HLS가 iter_out 두 번을 한 step으로 보낼 수 있을 때만(iter_out 짝수, KS % 4 == 2, bias 배치 조건) 짝을 짓고 아니면 `c1` | vtalib 배치가 틀려도 결과는 맞고 느려지기만 한다 |
| KS / WKO | 명령마다 상수지만 앞뒤 명령이 겹쳐 흐르므로 uop에 싣는다(KS 12 bit, WKO 11 bit). `sa_ctrl_px`의 tag에 옆 필드로 실어 crossbar(KS)와 weight 채우기(WKO)까지 간다 | `gemm_sa_mx`의 OOC 모듈은 상수 입력이라 명령이 바뀌면 진행 중인 step이 틀린다(§3.2) |
| x 제한 | inp를 읽는 곳에서 −128 → −127 (비교기). 정확도 측정의 에뮬레이션(`EVTA_XCLIP_EMU=1`)과 byte 단위로 같아야 한다 | packing은 x가 −127..127이어야 맞다 |
| SRAM bank | acc / out 4 bank(entry mod 4), inp 2 bank. 새 RTL wrapper(`gemm_sa_mx_bd`)가 bank BRAM을 갖고, HLS compute(acc A / B, out), load(inp 쓰기), store(out 읽기)에는 지금처럼 bank 하나로 보이게 주소를 풀고 읽기 데이터를 고른다(읽기 지연 그대로) | load / store가 RTL이라 bank 쪽 포트를 직접 맞출 수 있다 |
| DWU | 쓰지 않는다(`_alux3` 기본판과 같은 구성) | mx는 DWU 0 |
| 확인 | ① mx testbench에 `c1`, 명령마다 바뀌는 KS / WKO, x = −128을 넣어 `gemm_sa` 참조와 비교 ② wrapper testbench ③ HLS C simulation ④ 보드: 새 bitstream의 7개 모델 dump = 옛 bitstream + `EVTA_XCLIP_EMU=1`의 dump | ④가 최종 기준 |

### 10.1 픽셀 packing의 x 제한이 정확도에 주는 영향 (2026-12-01 ~ 02, 보드)

- 방법: vtalib `EVTA_XCLIP_EMU=1`(run마다 inp LOAD가 읽는 DRAM의 −128을 −127로; weight는 그대로)을 지금 bitstream(`_alux3_dma2`)에서 켜고 끈 같은 실행 파일로, 각 Dir의 테스트 셋 10,000장 top-1(`imagenet_eval/eval_board.sh`).

| 모델 | 데이터셋 | 끔<br>% | 켬(x −127..127)<br>% | 차이<br>%p |
|---|---|---|---|---|
| VGG16 | CIFAR-10 test | 86.41 | 86.41 | 0 |
| MobileNetV2 | ImageNetV2 | 56.27 | 56.28 | +0.01 |
| MobileNetV2Tf | ImageNet val 앞 10,000 | 68.87 | 68.98 | +0.11 |
| Resnet18 | ImageNetV2 | 55.67 | 55.67 | 0 |
| DeiT-tiny | ImageNetV2 | 60.50 | 60.59 | +0.09 |
| Resnet50 | ImageNetV2 | 52.92 | 52.92 | 0 |

- 떨어지는 모델이 없다(오른 것은 잡음 수준). Resnet50Tv의 eval 실행 파일은 켬 / 끔 모두 시작하자마자 segfault라 재지 못했다(이 변경과 무관, 따로 볼 것).
- 한 장에서 run마다 수십–수백 word(8 byte)에 −128이 있었다. 활성값 분포의 끝 한 칸을 1/128만큼 옮기는 정도라 결과가 거의 바뀌지 않는다.
- 결론: 픽셀 packing(x −127..127)을 쓴다. 하드웨어는 inp를 읽는 곳에서 −128 → −127로 바꾸고(`gemm_sa_mx` XCLIP), 그 결과는 `EVTA_XCLIP_EMU=1`과 byte 단위로 같아야 한다.

### 10.2 만든 것 (2026-12-01 ~ 02)

| 층 | 파일 | 한 일 |
|---|---|---|
| ISA | `include/vta/hw_spec.h` (두 벌) | uop bit 62 = 픽셀 쌍(`VTA_UOP_PAIR`). 두 번째 픽셀은 dst + 1, src + 1, 같은 wgt |
| vtalib | `uop_kernel.h` `PairPixels`,<br>`VTABundle.cpp` | `_p2c2` bitstream에서 이어지는 픽셀 두 uop를 하나로 합쳐 bit 62를 켠다. 출력 tile 간격 KS를 KS % 4 == 2로(`EVTA_ACC_KMOD` 기본 4). bias를 block마다 4번 복사(`biasRep4`, §10.3) |
| HLS compute | `src/vta.cc` `gemm_sa_issue` (`VTA_SA_MX`) | iter_out 두 번을 한 step으로 묶을 수 있으면(짝수, KS % 4 == 2, src 같음 또는 bias src 간격 4) 배열 2개, 아니면 `c1`(배열 0만). KS / WKO / pair / c1을 uop에 실어 보낸다 |
| RTL 계산 | `rtl/gemm_sa_mx.v`, `sa_ctrl_px.v`, `sa_rmw.v` | 배열 2벌 × DSP packing. KS / c1은 tag로, WKO는 weight 채우기로 간다. inp −128 → −127(XCLIP) |
| RTL 메모리 | `rtl/sa_mem_mx.v`, `gemm_sa_mx_bd.v` | acc / out 4 bank(entry % 4), inp 2 bank, XPM BRAM. HLS compute, load, store에는 bank 하나처럼 보인다 |
| 빌드 | `Makefile` `GEMM=p2c2`, `vivado.tcl` | 이름 `_p2c2`, `DMA=2`와 `DWU=0`이 필요. BD에서 inp / acc / out BRAM을 빼고 wrapper 안에 둔다 |

- 짝을 짓지 못하는 명령도 결과는 맞다. 배열 하나, 픽셀 하나로 돌아 느려지기만 한다.
- 시험: mx testbench seed 1–8 PASS(`run_gemm_sa_mx.sh`), wrapper testbench seed 1–4 PASS(`run_gemm_sa_mx_bd.sh`), HLS C simulation mx 12가지(bias reset 4가지 포함) ok(`sim/run_csim.sh`, `sim/mx_test.cc`).
- PC simulator(vtalib)는 bias reset 명령을 지원하지 않는다. 그래서 vtalib의 bias 배치는 보드에서만 확인했다.

### 10.3 보드에서 찾은 bias 버그와 고친 방법

- **증상(c300, 300 MHz 첫 bitstream):** Resnet18이 고양이를 892로 분류했다. golden 시험에서 conv 9개는 모두 MISMATCH, MaxPool / Relu / ElemAdd / FC는 PASS였다. conv 출력은 40–65 %가 달랐고, 픽셀 번호가 4의 배수인 줄만 맞았다.
- **좁힌 과정:** requantize를 꺼도 틀렸다. bias reset까지 끄자(`EVTA_BIAS_RESET=0`) 0 byte 차이였다.
- **원인:** bias reset은 acc에 LOAD해 둔 bias를 reset GEMM이 출력 자리에 복사한다. acc는 entry % 4로 4 bank에 나뉜다. RTL은 bias를 **출력이 들어갈 bank**에서 읽었는데, vtalib는 block마다 bias를 entry 하나에 둔다. 그래서 출력 bank가 bias bank와 같은 1/4만 맞았다. testbench도 같은 가정으로 bias 자리를 만들어 잡지 못했다.
- **첫 고침(읽기 crossbar, 실패):** bias entry가 있는 bank에서 읽도록 bank 사이 읽기 crossbar를 넣었다. bank 4개가 각각 512 bit를 4곳 중에서 골라 받으므로 2,048 bit 폭의 4:1 mux가 생겼다. 배선 혼잡이 커져 300 MHz도 못 맞췄다(b300 −0.760, b333 −1.023 ns, §10.4).
- **둘째 고침(bias 4벌, 통과):** vtalib가 block마다 bias를 4번 이어서 LOAD한다(block k = 시작 + 4k .. + 3, 시작 % 4 == 0). 그러면 bank마다 자기 사본이 있다.
  - reset uop loop의 src 간격은 4다. 배열 j는 `src + 4j`를 읽는다. 쌍의 두 픽셀은 같은 bias를 쓴다.
  - bank b는 자기 bank의 row `(src + 4j) / 4`를 읽는다. crossbar가 없다(`gemm_sa_mx.v` `es`).
  - bias 값은 bank가 아니라 출력 block에 따라 정해진다. 그래서 4 bank가 같은 값을 하나씩 가지면 된다.
  - vtalib `biasRep4`가 DRAM 사본을 만들어 두고, 원본 내용이 바뀌면(pool에서 돌아온 buffer) 다시 쓴다. replay와 conv batch도 사본을 relocation한다.
  - acc 자리: block마다 bias entry가 4개라 thread마다 최대 3 entry를 더 쓴다(`pickNF`).

### 10.4 빌드 기록 (전부)

| 빌드 | 바꾼 것 | 클럭<br>MHz | 구현 전략 | 최종 WNS<br>ns | 결과 |
|---|---|---|---|---|---|
| 1 | 첫 판 | 400 | SpreadLogic_high | −2.498 | HLS compute에서 uop를 읽고 그것으로 다음 uop 주소를 같은 cycle에 정하는 고리(−2.46 ns) |
| 2 | 짝 여부를 uop bit 62로(고리 없앰) | 400 | SpreadLogic_high | −1.751 | 추론한 acc bank BRAM의 읽기 레지스터가 BRAM 밖 logic에 남음 |
| 3 | bank를 XPM 메모리로 | 400 | SpreadLogic_high | −3.189 | 배치 뒤 −0.350, 배선 혼잡. LUT 93.4k |
| cx | 3과 같음 | 400 | SpreadLogic_Explore | – | 2020.1에 없는 전략 이름(실수) |
| c350 | 3과 같음 | 350 | SpreadLogic_high | −0.329 | HLS compute의 loop counter, 지연의 79 %가 배선 |
| c300 | 3과 같음 | 300 | SpreadLogic_high | +0.007 | 통과. 보드에서 bias 버그(§10.3) |
| b300 | 읽기 crossbar | 300 | SpreadLogic_high | −0.760 | 혼잡 타일 NORTH 6.9 → 8.4 %, SOUTH 2.7 → 5.2 % |
| b333 | 읽기 crossbar | 333 | SpreadLogic_high | −1.023 | 같음 |
| d300 | bias 4벌 | 300 | SpreadLogic_high | +0.008 | 배선 통과 후 bitstream 전에 멈춤(333이 먼저 통과) |
| d333 | bias 4벌 | 333 | SpreadLogic_high | −0.170 | 배선 반복 끝까지 −0.17에서 더 줄지 않음 |
| e333 | bias 4벌 | 333 | ExplorePostRoutePhysOpt | −0.225 | 배선 뒤 phys_opt로도 −0.21 |
| f333 | bias 4벌 | 333 | SpreadLogic_medium | −0.103 | 배선 끝 −0.09 |
| **g333** | bias 4벌 | 333 | **Performance_NetDelay_high** | **+0.025** | **통과, 보드 검증**(WHS +0.010) |

- 전략 이름은 `Congestion_` / `Performance_` 앞머리를 줄였다. 모두 `DMA=2`, `VTA_FENCE_EDGE=1`, 결함 행 Y219 아래 fence 안이다.
- 1–3은 HLS IP까지 다시 만들었고, 그 뒤는 같은 HLS IP로 Vivado만 다시 돌렸다(`make bin`, 같은 IP dir은 HLS가 끝난 뒤에만 함께 쓸 수 있다).
- 333 MHz 다섯 판의 배치 뒤 WNS는 모두 0 이상(+0.014 ~ +0.238)이었다. 배선에서 갈렸다. 지연 대부분이 배선인 HLS compute 경로라, 전략(배치를 얼마나 펴는지, net 지연을 얼마나 보는지)에 따라 0.1–0.2 ns가 오간다.
- g333 자원: LUT 90.1k(33 %), FF 112.8k, BRAM 255, DSP 556. `_alux3_dma2`는 LUT 71.4k, BRAM 254, DSP 303이다.
- 400 MHz는 빌드 3 뒤로 다시 시도하지 않았다. 배치 단계부터 혼잡이라 전략만으로는 어렵다고 봤다.

### 10.5 보드 결과 (g333, 2026-12-02)

- **bitstream:** `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_alux3_p2c2_dma2_333mhz_rq.bin`(보드 `/lib/firmware`, 보관 `bit/evta_single_alux3_p2c2_dma2_333MHz_261202/`). 기준 A는 `..._sa_alux3_dma2_400mhz_rq.bin`.
- **byte:** golden 13개 A / B 모두 PASS. 7개 모델의 conv 출력 dump(80–295개)가 A + `EVTA_XCLIP_EMU=1`과 모두 같다. 그래서 정확도는 §10.1의 x 제한 값 그대로다.
- **구성:**

| 구성 | 클럭당 op<br>(MAC) | 클럭<br>MHz | peak<br>GOPS |
|---|---|---|---|
| A `_alux3_dma2` | 512 (256) | 400 | 204.8 |
| B `_p2c2_dma2` | 2,048 (1,024) | 333.3 | 682.7 |

- **모델별** (EVTA 1개, CPU thread 1개, PC cross build `_pcsysuop`, `run_prof.sh -n 25`, A / B 2번 번갈아 잰 평균; 두 번의 차이 0.1 % 안):

| 모델 | A 1장<br>ms | B 1장<br>ms | 변화<br>% | A<br>fps | B<br>fps | A<br>GOPS | B<br>GOPS | B 가동률<br>% | top-1 %<br>int8, x 제한 |
|---|---|---|---|---|---|---|---|---|---|
| Resnet18 | 22.92 | **12.24** | **−46.6** | 43.6 | 81.7 | 161.5 | 302.2 | 44 | 55.67 |
| Resnet50 | 58.19 | **42.37** | −27.2 | 17.2 | 23.6 | 140.5 | 193.0 | 28 | 52.92 |
| Resnet50Tv | 62.15 | 46.21 | −25.6 | 16.1 | 21.6 | 131.6 | 177.0 | 26 | – |
| VGG16 CIFAR-10 | 6.27 | 5.05 | −19.5 | 159.4 | 198.1 | 100.4 | 124.8 | 18 | 86.41 |
| MobileNetV2 | 13.28 | 13.47 | +1.4 | 75.3 | 74.2 | 49.5 | 48.8 | 7 | 56.28 |
| MobileNetV2Tf | 13.26 | 13.49 | +1.8 | 75.4 | 74.1 | 49.6 | 48.8 | 7 | 68.98 |
| DeiT-tiny | 34.42 | 39.00 | **+13.3** | 29.1 | 25.6 | 63.4 | 56.0 | 8 | 60.59 |

- GOPS = 1장 GOP(`run_prof.sh`: Resnet18 3.700, Resnet50 8.178, VGG16 0.630, MobileNetV2 0.658, DeiT 2.182) × fps. 가동률 = GOPS / peak.
- top-1은 §10.1의 x 제한 측정(A + `EVTA_XCLIP_EMU=1`)이다. B의 출력 byte가 그것과 같다. 데이터셋은 §10.1 표와 같다. Resnet50Tv는 eval 실행 파일이 segfault라 재지 못했다. single 실행 파일은 그 이미지를 0번으로 분류한다(A와 B 같음, multi4는 281).
- **3×3 conv가 많은 CNN은 클럭이 17 % 낮은데도 크게 준다.** Resnet18은 GEMM이 대부분이라 거의 2배다.
- **MobileNetV2는 GEMM 4배의 덕이 없다.** depthwise와 ALU가 대부분이고, 클럭이 낮아진 만큼 조금 느려졌다. B는 DWU(depthwise 창 장치)도 없다.
- **DeiT는 13 % 느려졌다.** 클럭 차이(17 %)만큼은 아니므로 GEMM 4배가 조금은 쓰이지만, 1×1 conv(행렬곱)의 많은 shape가 짝을 짓지 못하는 것으로 본다(예: 197행처럼 홀수, KS 조건). 아직 재지 않았다(`VTA_SA_STAT`의 step 종류를 보드에서 세는 방법이 필요).

### 10.6 남은 것

- DeiT, MobileNetV2가 짝을 못 짓는 명령을 세고 vtalib 배치를 고치기.
- 클럭: 400 MHz는 HLS compute 경로의 혼잡이 막는다. compute의 loop / tensor 경로에 레지스터를 넣거나, 결함 행 위쪽까지 쓰는 multi4식 Y219 흐름이 필요하다.
- multi4: EVTA마다 배열 2벌은 LUT가 모자라다(§2). 픽셀 packing만(EVTA당 LUT 약 +6k) 넣는 것을 본다.
- 층 묶기(§9)는 GEMM이 커진 지금 더 큰 몫이다.

### 10.7 depthwise uop를 픽셀 순서로 (vtalib, 2026-12-02)

- **문제:** depthwise 3×3의 tile이 크면(KH · th · tw > `GEMM_UOP_BUFF_DEPTH` / 4 = 2,048) vtalib가 옛 순서 `gemmop_mxn_old`를 쓴다. 그 순서는 uop 안에서 한 픽셀의 tap(ky, kx)을 먼저 돈다. 그래서 이어지는 두 uop가 dst + 1 / src + 1이 아니고, `PairPixels`가 짝을 하나도 짓지 못했다. depthwise는 src 간격이 입력 tile이라 채널 쌍도 안 된다(§10.2). 결국 배열 0의 픽셀 하나로만 돌았다.
- **고침:** `VTABundle.cpp` `gemmMxnRow`. 바깥 loop = kernel(dst + outKF, src + in_kernel_factor, wgt + KH·KW), 안쪽 loop = tile 행(dst + tile_w, src + stride_h · in_tile_w), uop = ky × kx × x. 이어지는 uop가 x + 1이라 짝이 된다.
- **조건:** `_p2c2` bitstream, depthwise(`in_kernel_factor_ > 0`), stride 1, tile 폭 2 이상, KH · KW · tw ≤ 2,048. VGG16의 큰 tile 3×3 conv에도 켰더니 0.3–2 % 느려져서 depthwise만으로 좁혔다. `EVTA_MXN_ROW=0`이면 옛 순서다.
- **결과** (B = `_alux3_p2c2_dma2` 333 MHz, `run_prof.sh -n 25` 2번 평균): 7개 모델 conv dump가 옛 순서와 모두 같다. MobileNetV2Tf 13.51 → 12.37 ms, MobileNetV2 13.48 → 12.36 ms. 나머지 모델은 그대로다.

## 11. `_amul_dw_p2c2_dma2`: DWU + GEMM 4배, 391.7 MHz (2026-12-02)

multi4에서 쓰는 가벼운 ALU(`_amul`: ALU 확장 없이 MUL immediate만)와 depthwise 창 장치(DWU)에 GEMM 4배를 넣었다. `_alux3`의 ALU 확장은 HLS compute를 크게 만들어 §10.4에서 333 MHz에 머물렀다. `_amul`은 HLS compute가 절반쯤이라(MobileNetV2Tf HLS 추정 LUT 44.6k / FF 28.5k, `_alux3_p2c2`는 87.2k / 116.1k) 클럭을 더 올릴 수 있다고 봤다.

### 11.1 바꾼 것

| 파일 | 한 일 |
|---|---|
| `rtl/sa_dw.v` | 지연 D를 parameter로(기본 29, `gemm_sa`). `gemm_sa_mx`에서는 `sa_array_px`가 한 cycle 길어 30 |
| `rtl/gemm_sa_mx.v` | `parameter DWU`. DWU는 배열 0 옆에 둔다. dw 창 명령(`tdw`)이면 배열 0의 첫 줄 대신 DWU의 줄을 쓴다. DWU 명령은 c1(배열 하나), 짝 없음. x는 XCLIP을 거친 inp |
| `gen_gemm_sa_mx_bd.py`, `gemm_sa_mx_bd.v` | `DWU`를 wrapper까지 |
| `scripts/vivado.tcl`, `Makefile` | `VTA_DWU`를 `CONFIG.DWU`로. `GEMM=p2c2`에 `DWU=1`을 허용 |
| `src/vta.cc` | MX 경로: dw 창 명령은 채널 쌍을 짓지 않는다. uop에 `VTA_SA_DW`(창 명령), `+1`(emit)을 싣는다. C simulation의 dw 경로도 −128 → −127 |
| `rtl/tb/tb_gemm_sa_mx.sv`, `run_gemm_sa_mx.sh` | `DW1`(`DWU=1`): 명령 약 1/4을 dw 창 명령으로. 참조 `gemm_sa`와 비교 |

- 시험: mx testbench `DWU=0 / 1` seed 1–8 PASS. HLS C simulation은 시험마다 참조의 clip 규칙(dwu 참조는 clip 없음, mx 참조는 clip)에 따라 다르게 나오고, 그 차이는 예상과 같다.

### 11.2 빌드

- 미리 추정: `_amul_dw`(multi4) 396 MHz, `_alux3_dw` 387.5 MHz, `_alux3_p2c2` 333 MHz. 333을 막은 것은 ALU 확장이 큰 HLS compute의 배선이었다. `_amul`이면 380–400 MHz가 될 것으로 봤다.
- `make ip` 한 번, `make bin` 두 전략 동시(`FREQ=400`, `VTA_FENCE_EDGE=1`):

| 빌드 | 구현 전략 | 400 MHz WNS<br>ns | 그 다음 |
|---|---|---|---|
| n400 | Performance_NetDelay_high | −0.050 | 쓰지 않음 |
| s400 | Congestion_SpreadLogic_high | −0.042 | 가장 나쁜 경로: HLS compute → acc XPM WEBWE |
| **s392** | s400의 routed dcp에 PLL만 11.75 / 3 × 100 | **+0.011** (WHS +0.006) | **보드 검증** |

- 자원: LUT 65.5k(24 %), BRAM 255, DSP 606. `_alux3_p2c2`(LUT 90.1k, DSP 556)보다 LUT가 25k 적다. DSP +50은 DWU의 곱셈기다.

### 11.3 보드 결과

- **bitstream:** `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_p2c2_dma2_392mhz_rq.bin`(보드 `/lib/firmware`, 보관 `bit/evta_single_amul_dw_p2c2_dma2_392MHz_261202/`).
- **byte:** golden 13 PASS. 6개 CNN의 conv dump가 `_alux3_dma2` + `EVTA_XCLIP_EMU=1`과 모두 같다. DeiT는 295개 중 54개가 다르다. ALU 확장이 없어 layer norm / softmax / GELU 표가 CPU 경로로 가기 때문이다(`_alux3_dma2`에서 `EVTA_ALUX=0`으로 돌리면 295개 모두 같다).

| 구성 | 클럭당 op<br>(MAC) | 클럭<br>MHz | peak<br>GOPS |
|---|---|---|---|
| A `_alux3_dma2` | 512 (256) | 400 | 204.8 |
| B `_alux3_p2c2_dma2` | 2,048 (1,024) | 333.3 | 682.7 |
| **C `_amul_dw_p2c2_dma2`** | 2,048 (1,024) | 391.7 | 802.2 |
| D `_alux3_dw` (DMA 없음) | 512 (256) | 387.5 | 198.4 |

- **1장 시간** (EVTA 1개, CPU thread 1개, `_pcsysuop`, `run_prof.sh -n 25`, A–D를 2번 번갈아 잰 평균; vtalib는 §10.7 포함):

| 모델 | A<br>ms | B<br>ms | C<br>ms | D<br>ms | C − B<br>% | C<br>fps | C<br>GOPS | C 가동률<br>% | top-1 %<br>int8, x 제한 |
|---|---|---|---|---|---|---|---|---|---|
| Resnet18 | 22.93 | 12.24 | **11.05** | 24.37 | −9.7 | 90.5 | 334.8 | 41.7 | 55.67 |
| Resnet50 | 58.24 | 42.35 | **38.38** | 64.68 | −9.4 | 26.1 | 213.1 | 26.6 | 52.92 |
| Resnet50Tv | 62.14 | 46.37 | **42.39** | 68.57 | −8.6 | 23.6 | 192.9 | 24.0 | – |
| VGG16 CIFAR-10 | 6.27 | 5.05 | **4.96** | 8.11 | −1.8 | 201.6 | 127.0 | 15.8 | 86.41 |
| MobileNetV2 | 13.23 | 12.36 | **11.09** | 12.73 | −10.3 | 90.2 | 59.3 | 7.4 | 56.28 |
| MobileNetV2Tf | 13.23 | 12.37 | **11.08** | 12.74 | −10.4 | 90.3 | 59.4 | 7.4 | 68.98 |
| DeiT-tiny | 34.35 | 38.99 | 74.53 | 35.90 | +91.2 | 13.4 | 29.3 | 3.6 | – |

- GOPS = 1장 GOP(Resnet18 3.700, Resnet50 8.178, VGG16 0.630, MobileNetV2 0.658, DeiT 2.182) × fps. 가동률 = GOPS / 802.2.
- top-1: CNN은 출력 byte가 §10.1의 x 제한 측정과 같아 그 값이다. DeiT는 C의 출력이 다르고 재지 않았다.
- **CNN은 모두 지금까지 가장 빠르다.** 클럭이 333 → 391.7 MHz(+17.5 %)로 오른 만큼은 아니고 9–10 %다. DMA, ALU, CPU 시간이 클럭을 따라 줄지 않는 몫이 있다.
- **MobileNetV2는 DWU 덕을 함께 본다.** depthwise가 DWU로 가고 1×1 conv가 GEMM 4배로 간다.
- **DeiT는 ALU 확장이 없어 두 배 느리다.** DeiT를 돌릴 판이 아니다. DeiT는 A(`_alux3_dma2`)가 가장 빠르다.
- D가 느린 것은 DMA(RTL load / store)가 없어서다. 같은 DWU라도 A보다 Resnet / VGG가 느리다.

### 11.4 남은 것

- multi4에 p2c2: C의 설정(`_amul`, DWU, `DMA=2`)을 EVTA 4개에. EVTA마다 LUT가 `_amul_dw_dma2`보다 약 +20k 늘어나므로 들어가는지 먼저 본다.
- GEMM 클럭을 밖과 나누기(2-clock): [evta_gemm_2clk.md](evta_gemm_2clk.md). 픽셀 / 채널 쌍이 필요 없는 방법이다.

## 12. EVTA 여러 개에 p2c2: multi3 (2026-12-03)

- 목적: p2c2(GEMM 4배)를 EVTA 여러 개에 넣으면 크기가 얼마나 되는지 보기.
- **multi4는 들어가지 않는다.** p2c2 EVTA 하나가 DSP 558개(배열 512 + ALU 등)를 쓴다. 결함 행 Y219 아래 영역은 왼쪽 아래를 PS가 차지해 DSP가 약 1044개라 EVTA 2개(1116)가 들어가지 않는다(`place_d.tcl`: pblock DSP 사용률 초과로 배치 실패). EVTA 하나를 행 위아래로 나눌 수는 없다.
- **multi3:** 아래 1개, 위(DSP 1440) 2개.
  - multi4 `vivado.tcl`에 `VTA_EVTA_LO`(행 아래 EVTA 수, 기본 2)와 `VTA_HP_MAP`(EVTA별 HP 포트, 기본 i)를 더했다. HP1 / HP2는 DDR 포트 하나를 같이 쓰므로([evta_dma.md](evta_dma.md) §8) `0,1,3`으로 DDR 포트 3 / 4 / 5를 하나씩 쓴다.
  - vtalib-systolic `SetAfiQos`: QoS 0,7,7,0 기본값을 EVTA 4개일 때만(전에는 3개 이상) 쓴다.
  - multi4 tree에 p2c2: `src/vta.cc` / `vta.h`를 systolic 판으로, `include/vta/hw_spec.h`에 uop bit 62, Makefile `GEMM=p2c2`, `vivado.tcl` EVTA마다 `gemm_sa_mx_bd`.
- 빌드: `VTA_CONTAIN=1 VTA_PLACE_DIRECTIVE=ExtraNetDelay_high m4_build.sh m3p2 NUM_EVTA=3 VTA_EVTA_LO=1 VTA_HP_MAP=0,1,3 SYSTOLIC=1 ALUMUL=1 DMA=2 GEMM=p2c2 FREQ=400 IMPL_STRATEGY=Performance_ExtraTimingOpt`. Y219 흐름 뒤 400 MHz WNS −0.133 ns, PLL 11.375 / 3 × 100 = **379.2 MHz WNS +0.003 ns**(HP 333 MHz).

| 판 | EVTA | 클럭당 MAC | 클럭<br>MHz | peak<br>GOPS | LUT | BRAM | DSP |
|---|---|---|---|---|---|---|---|
| multi4 `_amul_dw_dma2` | 4 | 4 × 256 | 395.8 | 810.6 | 179.1k | 568 | 1412 |
| **multi3 `_amul_p2c2_dma2`** | 3 | 3 × 1,024 | 379.2 | 2,329.9 | 188.7k | 546 | 1674 |

- LUT는 EVTA 수가 하나 줄었는데도 약 +10k다(p2c2는 EVTA마다 약 +20k).
- bitstream: `vtahw_zcu102_1x16_i8w8a32_16_15_18_17_3evta_sa_amul_p2c2_dma2_379mhz_hp333_rq.bin`(보드 `/lib/firmware`, 보관 `bit/evta_multi3_amul_p2c2_dma2_379MHz_261203/`).
- 보드: multi4 실행 파일을 `MULTI_MASK`로 copy 하나씩(EVTA 0 / 1 / 2), `EVTA_AFI_QOS=7,7,7,7`. 7개 모델의 conv dump(Resnet18 20, Resnet50 / 50Tv 53, VGG16 13, MobileNetV2 / Tf 52, DeiT 76개; DeiT는 `EVTA_ALUX=0`과 비교)가 세 EVTA 모두 multi4 `_amul_dw_dma2` + `EVTA_XCLIP_EMU=1`과 같다. fps는 아직 재지 않았다.

