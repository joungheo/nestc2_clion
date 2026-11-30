# EVTA run 비용 모델 (runsim)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

EVTA run 하나의 명령을 그대로 넣어 시간을 계산하는 모델이다. 하드웨어를 바꾸기 전에 "이렇게 바꾸면 몇 ms인가"를 재는 데 쓴다(DMA 엔진, 층 묶기, GEMM 크기, depthwise 장치).
코드: `vtalib-zcu102-systolic/tests/runsim.py`, 파라미터 `runsim_params.json`, 보드 수집 `runsim_capture.sh`.

## 1. 모델

- **입력:** 보드에서 받은 run마다의 명령과 uop(`EVTA_REPLAY_DUMP`), run마다 잰 시간(`EVTA_REPLAY_LOG=2`의 `EVTA_RUN` 줄).
- **세 모듈:** load, compute, store 모듈이 각자 자기 명령을 순서대로 돌리고, 명령의 token(l2g, g2l, g2s, s2g)을 기다린다. 실제 EVTA의 명령 queue와 같다.
- **메모리 채널:** load 모듈의 LOAD는 AXI 읽기 채널 하나를, STORE는 쓰기 채널 하나를 차례로 쓴다. compute 모듈의 작은 LOAD(uop, bias)는 줄을 서지 않는다.
- **명령 하나의 시간:**

| 명령 | 시간 (400 MHz cycle) |
|---|---|
| GEMM | weight run마다 max(step 수, 17) + `gemm_ov`<br>(`gemm_scale_est.py`, systolic 배열의 weight 채우기) |
| ALU | step마다 1(상수 연산) 또는 `alu_ii`(벡터 연산) + `alu_ov` |
| LOAD / STORE | `lat` + 행마다 max(행 byte / `bw` + `rlat`, `rmin`) + `row`.<br>SRAM 쓰기는 entry마다 1 cycle 아래로 내려가지 않는다 |

- **나오는 것:** run마다의 시간과, compute 모듈의 시간을 GEMM, ALU, uop / bias LOAD, LOAD 대기, STORE 대기로 나눈 값

## 2. 파라미터 (7개 모델로 맞춤)

| 이름 | 값 | 뜻 |
|---|---|---|
| `bw` | 5100 | DMA 대역, MB/s |
| `rlat` | 80 | DMA 행마다 더해지는 지연, cycle(200 ns) |
| `rmin` | 100 | DMA 행 하나의 최소 시간, cycle(250 ns) |
| `row` | 20 | DMA 행마다의 고정 시간, cycle(50 ns) |
| `lat_rd` / `lat_wr` | 60 / 30 | LOAD / STORE 명령의 시작 지연, cycle |
| `gemm_ov` / `alu_ov` | 20 / 10 | 명령마다의 고정 시간, cycle |
| `alu_ii` | 1.5 | 벡터 ALU의 step당 cycle(II 1과 2가 섞인 평균) |

- **DMA 행은 짧을수록 손해다.** 행 하나에 지연 약 250 ns가 붙는다. 256 B 행은 약 300 ns(0.85 GB/s), 2.3 KB 행은 약 700 ns(3.3 GB/s), 수십 KB 행이어야 5.1 GB/s에 가깝다. HLS `load_2d` / store가 행마다 memcpy를 끝내고 다음 행을 시작하기 때문이다.
- 맞추는 법: 파라미터 하나씩 후보 값 중 오차가 가장 작은 것으로 바꾸기를 반복한다(`runsim.py fit`). 오차 = run마다 |모델 − 측정|의 합 / 측정 합, 모델마다 같은 무게.

## 3. 맞춘 결과 (bitstream `_alux3` 400 MHz, 실행 파일은 commit 36d9174)

| 모델 | run<br>수 | 측정<br>ms | 모델<br>ms | run별 오차<br>% | GEMM<br>ms | ALU<br>ms | uop / bias<br>LOAD ms | LOAD 대기<br>ms | STORE 대기<br>ms |
|---|---|---|---|---|---|---|---|---|---|
| Resnet18 | 28 | 22.01 | 21.94 | 0.4 | 18.96 | 0.93 | 0.65 | 0.54 | 0.62 |
| Resnet50 | 61 | 62.02 | 61.53 | 1.1 | 44.20 | 3.88 | 2.08 | 8.85 | 2.27 |
| Resnet50Tv | 61 | 61.34 | 60.85 | 1.1 | 44.20 | 3.26 | 2.08 | 8.79 | 2.27 |
| VGG16 CIFAR-10 | 16 | 6.58 | 6.55 | 0.7 | 4.15 | 0.03 | 0.10 | 2.10 | 0.14 |
| MobileNetV2 | 60 | 12.62 | 12.78 | 2.3 | 7.70 | 0.68 | 1.17 | 1.44 | 1.72 |
| MobileNetV2Tf | 60 | 12.64 | 12.79 | 2.3 | 7.70 | 0.68 | 1.17 | 1.44 | 1.72 |
| DeiT-tiny | 156 | 27.14 | 27.09 | 1.7 | 14.35 | 6.03 | 2.84 | 1.07 | 2.58 |

- 측정은 EVTA run 시간의 합이다(1장 시간에서 CPU 일을 뺀 것). 첫 conv의 run(record 0)은 입력 묶기를 CPU와 겹쳐 하므로 오차에서 뺐고, 합에서는 max(모델, 측정)을 쓴다.
- **LOAD 대기가 큰 모델:** Resnet50(8.9 ms, 대부분 conv5의 add가 붙은 1 × 1 conv: weight를 256 B 행 수천 개로 읽음), VGG16(2.1 ms, 깊은 층의 weight를 2.3 KB 행으로 읽음).

## 4. 쓰는 법

```bash
# 보드: dump와 run 시간 (약 20 MB, 받은 뒤 지운다)
cd vtabundles_xcmpl && sudo ../vtalib-zcu102-systolic/tests/runsim_capture.sh /home/xilinx/JO/runsim_dump
# PC: 비교와 나누기, run별, 다시 맞추기
python3 vtalib-zcu102-systolic/tests/runsim.py report <dump>/Resnet18Test <dump>/Resnet50Test ...
python3 vtalib-zcu102-systolic/tests/runsim.py runs <dump>/Resnet50Test
python3 vtalib-zcu102-systolic/tests/runsim.py fit <dump>/* --params /tmp/p.json     # 7개 모델 약 10분
python3 vtalib-zcu102-systolic/tests/runsim.py report --pc 4x2 <dump>/...             # GEMM 8배(픽셀 4 × 채널 2)
```

라이브러리로: `load_model(dir)`, `run_model(model, P, pc, mod)`. `mod(key, 명령)`이 명령을 바꿔 돌려주면 그 가정의 시간이 나온다(예: 어떤 LOAD를 없애기, DMA 행 합치기).

## 5. 한계

- 한 run 안만 본다. run 사이의 CPU 시간(호출, flush, CPU 연산)은 없다.
- AXI 채널은 읽기 하나, 쓰기 하나로 본다. DDR의 bank 충돌, EVTA 4개의 경쟁은 없다.
- GEMM은 weight run 모델(`gemm_scale_est.py`)이다. ALU 확장 명령의 slot 모양은 `alu_ii` 평균 하나로 본다.
