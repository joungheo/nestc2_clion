# SAVTA 성능 분석

<style>table { border-collapse: collapse; } table, th, td { border: 1.5px solid #000 !important; } th, td { padding: 3px 6px; }</style>

SAVTA(Vertune의 하드웨어 NPU IP)가 한 장을 처리하는 시간이 어디에 쓰이는지 재고 그림으로 보인다.
분석을 하나씩 절로 더해 간다. 지금은 ResNet50에서 load, store, compute가 겹치는 정도(§2), systolic array GEMM의 구조(§3), RTL load / store(§4), layer 사이를 SAVTA 배치 그대로 두기(§5), conv schedule 탐색(§6), HLS 블록을 모두 RTL로 바꾼 것(§7), int8로 줄이는 일과 bias를 GEMM 안에서 하는 것(§8), residual 더하기와 max pool을 store에서 하는 것(§9), 명령을 기록해 두고 다시 쓰는 것(§10), 첫 conv를 채널로 접는 것(§11)이 있다. 전체 구조 그림은 §12에 있다.

용어는 다음과 같다.

- **run**: CPU가 SAVTA에 한 번에 넘기는 명령 묶음이다. conv 하나가 대개 run 하나다.
- **load / store / compute**: SAVTA의 세 블록이다. load는 DRAM에서 입력과 weight를 읽고, compute는 GEMM(행렬 곱)과 ALU 명령을 처리하고, store는 결과를 DRAM에 쓴다.
- **겹친다**: 두 블록이 같은 시각에 함께 일한다는 뜻이다. 겹친 만큼 전체 시간이 줄어든다.

## 1. 구성

| 항목 | 값 |
|---|---|
| 보드 | ZCU102, CPU 1 core (`OMP_NUM_THREADS=1`) |
| bitstream (single 기본판) | `..._st03j_sr_sp_wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`<br>SAVTA 클럭 403.1 MHz, GEMM 클럭 579.4 MHz, 32 × 32 GEMM |
| 모델 | torchvision ResNet-50 (`Resnet50TvTest`), 입력 uint8 |
| 실행 파일 | `hw/Resnet50TvTest/vtaTvResnet50Bundle_pcsys` (PC cross build, vtalib-zcu102-systolic) |
| 1장 시간 / fps / GOPS | 9.69 ms / 103.2 / 844.0 (8.178 GOP), 25장. 30장으로는 9.67 ms |
| conv schedule | 2026-12-26에 다시 찾은 값(§6). 그 전에는 9.98 ms였다 |
| top-1 float → int8 | 76.15 → 75.93 % (−0.22 %p), ImageNet val 50,000 |

ResNet50의 50은 weight가 있는 layer의 수(conv 49 + fc 1)다. 묶음(stage)마다 지름길 쪽 1 × 1 conv가 하나씩 더 있어 실제 conv는 53개다.

| 묶음 | 블록 수 | conv 수 | run 수 |
|---|---|---|---|
| conv0 + max pool | – | 1 | 1 (입력을 미리 묶을 때), 4 (기본 동작) |
| layer1 | 3 | 10 | 10 |
| layer2 | 4 | 13 | 13 |
| layer3 | 6 | 19 | 19 |
| layer4 | 3 | 10 | 10 |
| avg pool + fc | – | fc 1 | 2 |
| 합 | 16 | 53 + fc | 55 (기본 동작 58) |

## 2. ResNet50: load, store, compute가 겹치는 정도 (2026-12-24, 값은 2026-12-26)

값은 conv schedule을 다시 찾은 뒤(§6) 2026-12-26에 다시 잰 것이다. 그 전의 값(2026-12-24)은 §2.8에 적었다.

### 2.1 결과

묶음(conv0, layer1 – 4, fc)별로 run 시간을 더해 그린 것(간략판)과 run 하나하나를 그린 것:

![ResNet50 한 장의 시간 선, 묶음별 합](figs/savta_10_resnet50_timeline_groups.svg)

![ResNet50 한 장의 시간 선](figs/savta_09_resnet50_timeline.svg)

![ResNet50 한 장: 구간별 load, store, compute](figs/savta_08_resnet50_overlap.svg)

| 항목 | 값 |
|---|---|
| compute | 7.37 ms |
| load + store | 7.75 ms (5.54 + 2.21) |
| 겹치지 않고 차례로 했다면 | 15.12 ms |
| 지금 (run 55개가 일한 시간) | 9.30 ms (차례로 할 때보다 39 % 짧다) |
| compute 밖으로 드러난 시간 | 1.93 ms (9.30 − 7.37) |
| 겹쳐서 가려진 시간 | 5.83 ms (7.75 − 1.93, 반올림 전 값으로) |
| 가려진 비율 | 75 % (5.83 / 7.75) |
| run 사이 겹침까지 넣으면 (§2.3) | 6.01 ms (5.83 + 0.18), 78 % |
| 한 장 | 9.69 ms = 9.30 − run 사이 겹침 0.18 + CPU 기다림 0.16 + run 사이 틈 0.41 |
| 겹치지 않고 차례로 했다면 한 장 | 15.69 ms = 15.12 + 0.16 + 0.41 (지금이 38 % 짧다) |

9.30 ms는 run 55개를 하나씩 쟀을 때 SAVTA가 일한 시간의 합이다(run 안에서 load, store, compute가 겹친 채로). run별 기록으로 나오는 값이라
겹침을 셈하는 바탕이지만, 한 장 시간은 아니다. 그림의 첫 상자는 한 장 9.69 ms를 쓴다.

시간 선 그림에서 run(간략판은 묶음) 안의 위치는 재지 못해 load는 처음, compute는 가운데, store는 끝에 그렸다. 실제로는 tile마다 셋이
번갈아 돌아서, load와 store는 그림에 보이는 것보다 많이 겹친다(잰 값 1.11 ms, §2.3).

- **load, store 시간의 75 %가 compute와 겹쳐 전체 시간에 드러나지 않는다.**
- **남은 1.93 ms가 겹침을 더 늘려 줄일 수 있는 최대다.** 대부분 layer4와 fc에 있다. 거기는 load가 compute보다 길다.
- 75 %에는 load와 store가 서로 겹친 몫도 들어 있다. 둘을 한 덩어리로 보면(같이 돌 때 6.64 ms) 그중 71 %가 compute에 가려진다.
- **compute 7.37 = GEMM 7.20 (98 %) + ALU 0.02 + 기타 0.15 ms.**
- **새 schedule은 load를 늘리고도 한 장을 줄였다.** load가 5.04 → 5.54 ms로 늘었다(layer2, layer3의 weight LOAD: tile이 작아져 weight를 더 자주 읽는다). 그래도 그 load가 compute 뒤에 가려져 run 시간의 합은 9.47 → 9.30 ms로 줄었다.

compute 시간에 대한 비율 (그림 아래 둘째 줄 상자):

| 비율 | 값 | 뜻 |
|---|---|---|
| compute / 한 장 시간 | 76 % (7.37 / 9.69) | 한 장 가운데 compute가 일하는 몫.<br>100 %면 compute가 쉬지 않는다: 한 장 = compute 시간 |
| load / compute | 75 % (5.54 / 7.37) | 100 % 아래면 load를 모두 compute 뒤에 가릴 수 있다 |
| store / compute | 30 % (2.21 / 7.37) | 위와 같다 |
| store와 load의 겹침 / store | 58 % (1.29 / 2.21) | store 가운데 load와 같이 돈 몫: run 안 1.11 + run 사이 0.18 ms (§2.3) |

- **MAC 수(DSP 수)와 clock이 같으면 compute 시간은 같다. 한 장 시간의 차이는 첫째 비율에서 난다.** load, store를 compute와 잘 겹칠수록,
  그리고 CPU 기다림과 run 사이 틈이 작을수록 100 %에 가까워진다. DPU S는 이 값을 내놓지 않아 직접 견줄 수는 없다.
- **남은 24 % (2.32 ms)가 줄일 수 있는 최대다**: 드러난 load / store 1.93 − run 사이 겹침 0.18 + CPU 기다림 0.16 + run 사이 틈 0.41 ms.
- load와 store는 따로 보면 각각 compute보다 짧고(75 %, 30 %) 서로 다른 블록이라, 전체로 보면 다 가릴 수 있는 크기다.
  묶음별로는 다르다: layer4는 load / compute가 141 % (1.95 / 1.38), fc는 177 % (0.23 / 0.13)라서 다 가릴 수 없다.
  layer1 – 3은 47 – 64 %로 여유가 있다. 그래서 줄일 곳은 layer4의 load(weight)다.

### 2.2 구간별 값

| 구간 | run 수 | 지금<br>ms | load<br>ms | store<br>ms | compute<br>ms | 셋의 합<br>ms | 겹친 시간<br>ms | 가려진 비율<br>% |
|---|---|---|---|---|---|---|---|---|
| conv0 + max pool | 1 | 0.44 | ≤ 0.17 | 0.17 | 0.43 | 0.78 | ≤ 0.34 | – |
| layer1 | 10 | 1.62 | 0.54 | 0.75 | 1.16 | 2.44 | 0.82 | 64 |
| layer2 | 13 | 1.92 | 1.04 | 0.52 | 1.77 | 3.33 | 1.41 | 90 |
| layer3 | 19 | 2.89 | 1.61 | 0.41 | 2.50 | 4.53 | 1.64 | 81 |
| layer4 | 10 | 2.16 | 1.95 | 0.32 | 1.38 | 3.65 | 1.50 | 66 |
| avg pool + fc | 2 | 0.28 | 0.23 | 0.04 | 0.13 | 0.40 | 0.12 | 46 |
| 합 | 55 | 9.30 | 5.54 | 2.21 | 7.37 | 15.12 | 5.83 | 75 |

- 겹친 시간 = 셋의 합 − 지금. 가려진 비율 = 겹친 시간 / (load + store).
- **layer3까지는 compute가, layer4와 fc는 load가 시간을 정한다.** layer4는 weight가 커서 load 1.95 ms가 compute 1.38 ms보다 길다.
- layer1에는 store가 긴 run이 넷 있다(1 × 1 conv의 출력 784 KB).
- **conv0의 load는 위쪽 한계다.** conv0의 store는 max pool을 같이 하는데, 이 store는 줄이면 보드가 멈춰서 측정 스위치가 건드리지 않는다. 그래서 "load만" run에 store가 남는다.

compute의 내역과 load의 내역이다.

| 구간 | compute<br>ms | GEMM<br>ms | ALU<br>ms | 기타<br>ms | 입력 LOAD만<br>ms | weight LOAD만<br>ms |
|---|---|---|---|---|---|---|
| conv0 + max pool | 0.43 | 0.41 | 0 | 0.02 | – | – |
| layer1 | 1.16 | 1.16 | 0 | 0.00 | 0.50 | 0.07 |
| layer2 | 1.77 | 1.75 | 0 | 0.02 | 0.62 | 0.50 |
| layer3 | 2.50 | 2.48 | 0 | 0.02 | 0.65 | 1.09 |
| layer4 | 1.38 | 1.37 | 0 | 0.01 | 0.70 | 1.57 |
| avg pool + fc | 0.13 | 0.03 | 0.02 | 0.08 | 0.04 | 0.23 |
| 합 | 7.37 | 7.20 | 0.02 | 0.15 | – | – |

- GEMM = 하드웨어가 한 GEMM step 수 / 579.41 MHz. 한 장에 4,145,536 step(기본 동작), conv0를 run 하나로 하면 조금 다르다.
- ALU는 avg pool의 6,400 step뿐이다. 0.02 ms는 403 MHz로 나눈 계산값이고 따로 재지 않았다.
- 기타는 compute만 남긴 run에서 GEMM을 뺀 나머지다(uop과 bias LOAD, 명령 사이의 틈). fc 쪽 0.08 ms는 나눠 보지 않았다.
- **ResNet50에 ALU가 거의 없는 것은 그 일을 다른 블록이 하기 때문이다.** requantize와 bias는 GEMM이, 잔차 add와 max pool은 store(`store_dma.v`)가 한다.
- 입력과 weight LOAD는 load 블록 하나가 차례로 하므로 서로 겹치지 않는다. 두 열의 합이 load 열보다 조금 큰 것은 run의 뼈대(1 element로 줄인 명령)가 양쪽에 다 들어 있어서다.

### 2.3 한 장 9.69 ms와 9.30 ms

| 항목 | 시간<br>ms | 어떻게 얻었나 |
|---|---|---|
| run 55개가 일한 시간 | 9.30 | run 시간의 합 9.71 − run마다 7.5 µs |
| run 사이 겹침 | −0.18 | 잰 값: 앞 run의 마지막 store가 다음 run의 load와 겹침 (아래 표) |
| CPU 기다림 | 0.16 | 잰 값(`EVTA_TRACE`): SAVTA가 명령을 다 끝내고 다음 명령을 기다림 |
| run 사이 틈 | 0.41 | 뺀 값: 9.69 − (9.30 − 0.18) − 0.16 |
| 한 장 | 9.69 | `run_prof.sh`, 25장 |

- **CPU 기다림 0.16 ms**: 두 장 사이에 0.09 ms, 그 밖에는 run을 넘길 때 3 – 4 µs씩 약 20번이다.
- **run 사이 틈 0.41 ms는 직접 잰 값이 아니다.** run을 넘기는 틈, 끝 확인, conv0가 CPU의 입력 묶기를 기다리는 시간이 섞여 있다. run마다 평균 7.5 µs다.
- CPU가 실제로 일하는 시간은 더 길다. 나머지는 SAVTA가 도는 동안 함께 한다. 기록에서 CPU는 한 장에 6.1 ms를 끝 확인으로 기다리고, 1.2 ms를 fetch가 앞 run을 읽기를 기다리고, 2.1 ms를 SAVTA와 함께 일한다(98장의 평균).
- 기본 동작에서 conv0는 run 4개이고, CPU가 다음 줄의 입력을 묶는 동안 기다린다. 그 run들을 따로 재면 합이 1.02 ms다(입력을 미리 묶으면 0.44 ms).
- 입력을 미리 묶는 방식(`EVTA_INPUT_STREAM=0`)은 한 장 10.55 ms로 기본 동작보다 느리다. CPU의 묶기가 run과 겹치지 않기 때문이다.

#### load와 store 사이의 겹침

| 겹침 | 시간<br>ms | store 2.21 ms에 대한 비율<br>% | 어떻게 얻었나 |
|---|---|---|---|
| run 안: 한 run의 load와 store | 1.11 | 50 | load 5.54 + store 2.21 − 둘을 같이 돌린 6.64 (§2.4의 LS) |
| run 사이: 앞 run의 마지막 store와 다음 run의 weight load | 0.18 | 8 | 한 장 시간, `EVTA_RUN_TAIL=0` 9.87 − 기본 9.69 |
| 두 장 사이: 마지막 store와 다음 장의 load | 약 0 | 0 | 마지막 run(fc)의 store는 1,000 byte다 |

- **run 사이 겹침 0.18 ms는 §2.1의 9.30 ms와 75 %에 들어 있지 않다.** run별 기록(`EVTA_REPLAY_LOG=2`)을 켜면 run을 이어 붙이는 동작(`EVTA_CHAIN`)과
  run 사이 겹침(`EVTA_RUN_TAIL`)이 꺼지기 때문이다. 9.30 ms는 run마다 store가 끝나기를 기다린 값이다.
- 그래서 9.69 − 9.30 − 0.16 = 0.23 ms는 순수한 틈이 아니라 **틈 0.41 ms에서 run 사이 겹침으로 번 0.18 ms를 뺀 값**이다. 위 표와 그림은 둘을 나눠 적었다.
- 그림에서는 store 막대의 진한 끝이 run 사이 겹침이다. run마다 얼마인지는 재지 않아 고르게(평균 3.4 µs) 나눠 그렸고, 그만큼 run을 짧게 그렸다.
- 한 장 시간(25장, 두 번씩): 기본 9.69 / 9.69, `EVTA_RUN_TAIL=0` 9.87 / 9.87, `EVTA_CHAIN=0` 10.50 / 10.50 ms.
  run을 이어 붙이는 동작 전체(끝 확인과 다음 run의 fetch를 앞 run의 끝과 겹침 + run 사이 겹침)가 0.81 ms를 줄인다.
- 두 장 사이에서 겹치는 것은 store와 load가 아니라 CPU의 일이다: 다음 장의 conv0 입력을 지금 장의 마지막 run들이 도는 동안 묶는다(`EVTA_INPUT_PRE`).

```bash
# 보드, vtabundles_xcmpl 안. 변수를 바꿔 가며 한 장 시간을 본다
for v in "" EVTA_RUN_TAIL=0 EVTA_CHAIN=0; do
  sudo sh -c "env $v hw/script/run_prof.sh -s _pcsys -n 25 Resnet50TvTest" | grep "per image" | head -1
done
```

### 2.4 재는 방법

하드웨어에는 블록별로 바쁜 시각을 적는 장치가 없다. 그래서 **한 블록의 일만 남기고 나머지를 없앤 run**의 시간을 쟀다.
결과 값은 틀리고 시간만 본다. vtalib-systolic이 기록해 둔 명령(replay)을 고쳐서 만든다.

| 남긴 것 | 환경 변수 | 하는 일 |
|---|---|---|
| 모두 (지금) | – | |
| load + store | `EVTA_TIME_NO_LG=3` | GEMM을 모두 한 step으로, load ↔ compute token을 뺌 |
| compute | `EVTA_TIME_NO_LG=1 EVTA_MEMEXP=15` | LOAD, STORE를 모두 1 element로 |
| store | `EVTA_TIME_NO_LG=3 EVTA_MEMEXP=7` | LOAD를 1 element로, GEMM을 한 step으로 |
| load | `EVTA_TIME_NO_LG=3 EVTA_MEMEXP=8` | STORE를 1 element로, GEMM을 한 step으로 |
| 입력 LOAD | `EVTA_TIME_NO_LG=3 EVTA_MEMEXP=14` | |
| weight LOAD | `EVTA_TIME_NO_LG=3 EVTA_MEMEXP=13` | |

- 모든 경우에 `EVTA_ASYNC=0 EVTA_REPLAY_LOG=2`를 준다. run이 서로 겹치지 않게 하고, run마다 `EVTA_RUN` 줄(걸린 µs, GEMM / ALU step 수, DRAM byte)을 찍는다.
- `EVTA_INPUT_STREAM=0`으로 conv0의 입력을 run 전에 다 묶는다. 기본 동작에서는 conv0의 run들이 CPU 묶기에 묶여 무엇을 없애도 시간이 같다.
- **run마다 7.5 µs를 뺐다.** 시작과 끝 확인에 드는 시간이고, 거의 빈 run(weight LOAD만 남긴 run의 최솟값)에서 잡은 추정이다.
- 값은 `run_prof.sh -n 5`가 돌리는 20장 가운데 뒤 18장의 run별 중앙값이다.
- 측정 뒤 보통 run이 top-1 281로 맞는 것을 확인한다(스크립트의 `norm2`).

### 2.5 명령

```bash
# --- 보드, vtabundles_xcmpl 안. root가 아닌 계정으로(스크립트가 sudo를 부른다). 변형 하나에 약 35초, 모두 5분 ---
./overlap_measure.sh Resnet50TvTest                  # 기록: /tmp/overlap_Resnet50TvTest/{norm,LS,C,S,L,Li,Lw,norm2}.log
./overlap_summary.py /tmp/overlap_Resnet50TvTest \
    -g conv0:1,layer1:10,layer2:13,layer3:19,layer4:10,fc:2      # §2.2의 표. -v: run마다 한 줄, -l: 그림 스크립트용 run 목록
STREAM=1 ./overlap_measure.sh Resnet50TvTest _pcsys /tmp/ov_stream   # 기본 동작(conv0 run 4개, 한 장 58 run)
rm -r /tmp/overlap_Resnet50TvTest                    # 다 쓴 기록은 지운다

# --- 한 장의 시간 (§1, §2.3) ---
sudo hw/script/run_prof.sh -s _pcsys Resnet50TvTest
sudo sh -c "env EVTA_INPUT_STREAM=0 hw/script/run_prof.sh -s _pcsys Resnet50TvTest"

# --- CPU 기다림 (§2.3). EVTA_TRACE는 2026-12-24 이후의 vtalib-systolic으로 빌드한 실행 파일에만 있다 ---
sudo sh -c "env EVTA_TRACE=/tmp/evta_trace.txt hw/script/run_prof.sh -s _pcsystr Resnet50TvTest"
./trace_gaps.py /tmp/evta_trace.txt -v               # 장 묶음(여기서는 6장)의 idle / wait / fetch / other ms
sudo rm /tmp/evta_trace.txt
```

```bash
# --- PC: EVTA_TRACE가 든 실행 파일 빌드(nestc-build 컨테이너), 보드로 복사 ---
docker exec -u ubuntu nestc-build bash -c 'cd /home/jerry/npuprg/nestc2_clion/nest-compiler/vtabundles_xcmpl && mkdir -p build_pcsystr && cd build_pcsystr && \
  cmake -DCMAKE_TOOLCHAIN_FILE=/home/jerry/npuprg/nestc2_clion/nest-compiler/utils/docker_nestc/zcu102_toolchain.cmake \
        -DBUNDLE_SET=single -DBUNDLE_EXE_SUFFIX=_pcsystr -DVTALIB=/home/jerry/npuprg/nestc2_clion/nest-compiler/vtalib-zcu102-systolic .. && \
  make -j16 vtaTvResnet50Bundle'
scp vtabundles_xcmpl/hw/Resnet50TvTest/vtaTvResnet50Bundle_pcsystr \
    xilinx@192.168.20.2:JO/npuprg/nestc2_clion/nest-compiler/vtabundles_xcmpl/hw/Resnet50TvTest/

# --- PC: 그림 (SVG, 그리고 PNG 사본) ---
python3 docs/figs/src/make_evta_runtime_figs.py 8 9 10
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,675 \
  --screenshot=docs/figs/savta_08_resnet50_overlap.png docs/figs/savta_08_resnet50_overlap.svg
for n in 09_resnet50_timeline 10_resnet50_timeline_groups; do
  google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,884 \
    --screenshot=docs/figs/savta_$n.png docs/figs/savta_$n.svg
done
```

### 2.6 만든 것

| 파일 | 하는 일 |
|---|---|
| `vtabundles_xcmpl/overlap_measure.sh` | 보드에서 §2.4의 변형을 차례로 돌려 run별 기록을 모은다 |
| `vtabundles_xcmpl/overlap_summary.py` | 기록에서 구간별 지금 / load / store / compute / 겹친 시간 표를 낸다 |
| `vtalib-zcu102-systolic/lib/zcu102/pynq_driver.cc` `EvtaTrace` | `EVTA_TRACE=<파일>`: run을 시작한 시각과 끝을 확인한 시각을 메모리에 적었다가 끝날 때 쓴다.<br>변수가 없으면 동작이 같다(한 장 9.69 ms 그대로). 켜면 한 장 +0.01 ms(12-24에는 +0.055 ms) |
| `vtabundles_xcmpl/trace_gaps.py` | 그 기록에서 SAVTA가 CPU를 기다린 시간(끝 확인 → 다음 시작)을 더한다 |
| `docs/figs/src/make_evta_runtime_figs.py` 8, 9, 10 | 세 그림(10은 9를 묶음별로 더한 것). run별 값은 스크립트 안의 `RN50_RUNS`(`overlap_summary.py -l`의 출력) |

### 2.7 그림을 읽을 때 주의할 점

- **막대 길이는 잰 값이고 위치는 재지 못했다.** 시간 선에서 run 안의 load는 처음, store는 끝, compute는 가운데에 그렸다.
- **run 사이 틈은 모든 run 앞에 같은 길이(7.5 µs)로 나눠 그렸다.** 합 0.41 ms만 안다. conv0가 CPU의 입력 묶기를 기다리는 몫이 들어 있어 실제로는 conv0 쪽에 더 몰려 있을 수 있다.
- CPU 기다림의 작은 조각(약 20번)도 어느 run 앞인지 가려 보지 않고 고르게 나눠 그렸다.
- 막대 그림의 세 막대는 모두 왼쪽 끝에서 시작한다. 길이만 뜻이 있다.

### 2.8 conv schedule을 다시 찾기 전의 값 (2026-12-24)

같은 방법으로 2026-12-24에 잰 값이다. conv schedule만 다르다(§6).

| 항목 | 2026-12-24<br>(예전 schedule) | 2026-12-26<br>(지금) |
|---|---|---|
| 한 장 (ms) | 9.98 | 9.69 |
| run 55개가 일한 시간 (ms) | 9.47 | 9.30 |
| compute (ms) | 7.39 | 7.37 |
| load (ms) | 5.04 | 5.54 |
| store (ms) | 2.27 | 2.21 |
| 겹치지 않고 차례로 했다면 한 장 (ms) | 15.43 | 15.69 |
| 가려진 비율, run 사이 겹침까지 (%) | 75 | 78 |
| compute / 한 장 시간 (%) | 74 | 76 |
| run 사이 겹침 (ms) | 0.22 | 0.18 |
| CPU 기다림 (ms) | 0.19 | 0.16 |
| run 사이 틈 (ms) | 0.54 | 0.41 |
| `EVTA_CHAIN=0`일 때 한 장 (ms) | 10.62 | 10.50 |
| conv0 run 하나, 입력을 미리 묶을 때 (ms) | 0.52 | 0.44 |

- **한 장이 0.29 ms 줄었다.** run 시간의 합에서 0.17 ms, run 사이 틈에서 0.13 ms, CPU 기다림에서 0.03 ms가 줄었고, run 사이 겹침이 0.04 ms 줄어 그만큼 되돌아갔다.
- **compute는 그대로다.** GEMM step 수가 같기 때문이다. schedule은 load, store를 compute 뒤에 얼마나 가리느냐만 바꾼다.

## 3. Systolic array GEMM: 키워도 clock이 그대로다

compute 시간의 97 %가 GEMM이다(§2.1). 그 GEMM이 systolic array다. 아래 그림의 왼쪽은 원리, 오른쪽은 지금 크기, 아래 노란 띠는 이 구조에서 가장 중요한 점이다.

![Systolic array GEMM: weight는 칸에 두고 입력을 흘린다](figs/savta_11_systolic_gemm.svg)

### 3.1 원리 (그림 왼쪽)

- **계산 칸 하나가 DSP 하나다.** 칸은 weight 하나를 갖고 있고, clock마다 `위 칸의 합 + x · w`를 아래 칸으로 넘긴다. 곱, 더하기, register가 모두 DSP 안에 있다.
- **weight는 칸에 두고 입력을 흘린다.** 입력 x[i]는 행 i를 따라 clock마다 한 칸씩 옆으로 간다. 합은 열 j를 따라 clock마다 한 칸씩 내려간다.
- **입력과 출력에 지연을 둔다.** 합이 clock마다 한 줄씩 내려가므로 x[i]는 i clock 늦게 넣는다. 열 j의 합은 j clock 늦게 나오므로 (15 − j) clock 더 늦춰, 16개가 같은 clock에 acc buffer(합을 쌓는 buffer)로 들어가게 한다.
- **clock마다 새 픽셀이 들어간다.** 모든 칸이 동시에 일한다.

### 3.2 지금 크기 (그림 오른쪽)

| 항목 | 값 |
|---|---|
| array | 16 × 16 둘 (입력 블록 c, c + 1) |
| DSP | 512 (256 × 2) |
| DSP 하나의 곱 | 2 (`(w[k+1] · 2^19 + w[k]) × x`: 출력 블록 k, k + 1) |
| 한 clock의 곱 (MAC) | 1,024 = 입력 32 채널 × 출력 32 채널 |
| GEMM clock | 579.41 MHz (나머지 블록은 403.07 MHz) |

bitstream 전체의 DSP는 593개다. GEMM array의 512개 밖의 81개는 다른 블록이 쓴다.

### 3.3 가장 중요한 점: 배선이 짧아 키워도 clock이 그대로다 (그림 아래 띠)

- **칸은 이웃 칸과만 이어진다.** 입력은 옆 칸으로, 합은 아래 칸으로만 간다. 가장 긴 배선이 칸 하나 거리이고, array 크기와 상관없다.
- **그래서 array를 키워도 배치 배선(place and route)이 어려워지지 않고 clock이 떨어지지 않는다.**
- **뿌리는 방식과 견주면:** 입력 하나를 모든 곱셈기에 한 번에 보내는 구조(앞서 쓴 HLS GEMM)는 곱셈기가 늘수록 배선이 길어지고 갈라지는 수(fan-out)가 커져 clock이 느려진다.

| GEMM | DSP | 한 clock의 곱 | GEMM clock (MHz) |
|---|---|---|---|
| 16 × 16 (2-clock 기준판 B) | 256 | 256 | 579.41 |
| 32 × 32 (지금 기본판) | 512 | 1,024 | 579.41 |

- 두 값은 GEMM을 따로 빠른 clock에 둔 판끼리 견준 것이다([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.1, [evta_gemm_32x32.md](evta_gemm_32x32.md)).
- 곱이 4배가 된 것은 array 2배(DSP 256 → 512)와 DSP 하나의 곱 2배(packing)를 합친 것이다. systolic 칸의 수는 2배다.
- HLS GEMM은 16 × 16에서 333 – 380 MHz였다. 더 키워 본 적은 없어서, "키우면 느려진다"는 구조에서 나오는 설명이고 잰 값이 아니다.

### 3.4 명령

```bash
# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 11
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,1040 \
  --screenshot=docs/figs/savta_11_systolic_gemm.png docs/figs/savta_11_systolic_gemm.svg
```

## 4. RTL load / store: compute가 일하는 동안 다음 데이터를 미리 가져온다

load와 store는 DRAM과 SAVTA 안의 buffer 사이를 옮기는 블록이다. 처음에는 HLS(C++에서 회로를 만드는 도구)로 만든 것이었고, 지금은 RTL(Verilog로 직접 쓴 회로)이다.

![load / store를 RTL로: compute가 일하는 동안 다음 데이터를 미리 가져온다](figs/savta_12_rtl_dma.svg)

### 4.1 그림이 보이는 것

그림의 단위는 큰 것부터 다음과 같다. 그림의 "묶음"은 입력 채널 묶음이다.

| 단위 | 뜻 |
|---|---|
| run | conv 하나의 명령 묶음 |
| tile | 출력 그림을 가로세로로 자른 한 칸 |
| 출력 채널 묶음 | tile 안에서 한 번에 계산해 store하는 출력 채널들 |
| 입력 채널 묶음 | 한 번에 load해 GEMM에 넣는 입력 32 채널(16 채널 블록 둘).<br>입력 buffer 반쪽에 들어가는 것은 tile의 넓이 × 이 묶음 하나다 |
| 요청 | load가 DRAM에 보내는 읽기 하나(AXI burst, 256 beat × 16 byte = 4 KB까지) |

- run 하나나 tile 하나를 통째로 읽은 뒤에 계산하는 것이 아니다. 입력 채널이 많으면 tile 하나를 묶음 여럿으로 나눠 읽고(1,024 채널이면 32번), 읽을 때마다 GEMM을 돌려 acc buffer에 더해 간다.
- ping-pong이 번갈아 쓰는 단위도 입력 채널 묶음이다(`VTABundle.cpp`의 conv kernel, `EVTA_INP2`).
- 입력이 32 채널 이하인 conv에서는 묶음이 tile과 같다.

- **앞서 (HLS load, buffer 하나):** compute가 buffer를 다 쓴 뒤에야 load가 다음 입력 채널 묶음을 읽기 시작한다. 읽을 때도 요청 하나를 보내고 데이터가 다 온 뒤에 다음 요청을 보내서, 요청마다 DRAM 왕복 기다림(약 250 ns)이 든다. 그동안 compute는 쉰다.
- **지금 (RTL load, ping-pong buffer):** compute가 반쪽 A를 쓰는 동안 load가 다음 입력 채널 묶음을 반쪽 B에 받아 둔다. compute는 끝나자마자 B로 넘어가고, 그동안 load는 그다음 입력 채널 묶음을 A에 받는다. compute가 쉬지 않는다.

미리 가져올 수 있는 까닭은 둘이다.

| 까닭 | 내용 |
|---|---|
| ping-pong buffer | buffer를 둘로 나눠 번갈아 쓴다. compute가 쓰지 않는 반쪽이 있어서,<br>compute가 끝나기 전에 다음 입력 채널 묶음을 써 넣어도 된다 |
| RTL load가 요청을 미리 보냄 | 데이터를 기다리지 않고 다음 요청, 다음 명령의 요청을 보낸다(날아가는 요청 16개까지).<br>요청마다 들던 기다림이 서로 겹쳐 한 번만 든다 |

- **store도 같다.** compute가 out buffer의 한 page에 쓰는 동안 store가 다른 page를 DRAM으로 내보내고, 쓰기 응답을 기다리지 않고 다음 것을 쓴다.
- **같은 방법을 쓰는 곳:** 입력 buffer 반쪽 둘, out buffer page 둘, acc buffer 반쪽 둘, weight buffer 고리 셋.
- **언제 보낼지는 token이 정한다.** token은 load, compute, store 사이에 "다 했다"를 알리는 신호다. load는 두 묶음 앞의 compute만 기다린다(그 반쪽은 이미 다 썼다). 이것이 중요한 방법 10번(token을 앞당겨 겹치기)이고, 얼마나 겹치는지는 §2에 있다.
- **HP 포트 둘:** HP 포트(FPGA 쪽 회로가 DRAM을 읽고 쓰는 통로) 둘(HP0, HP3)로 나눠 읽고 써서 대역이 2배다. weight 읽기가 15.95 → 31.78 byte / clock이다(시뮬레이션, [evta_gemm_2clk.md](evta_gemm_2clk.md) §9.4).
- 그림의 막대 길이는 뜻을 보이려고 그린 것이고 잰 값이 아니다.

### 4.2 얻은 것

| 항목 | 앞 | 뒤 | 변화 | 잰 곳 |
|---|---|---|---|---|
| 256 B 요청 하나 쓰기 (store, clock) | 116 | 17.4 | 6.7분의 1 | 시뮬레이션, HLS 쪽은 추정<br>[evta_dma.md](evta_dma.md) §5 |
| Resnet50Tv 한 장, RTL load / store (ms) | 58.71 | 54.22 | −7.6 % | 보드, 그때의 판<br>[evta_dma.md](evta_dma.md) §5 |
| VGG16 한 장, RTL load / store (ms) | 6.66 | 4.98 | −25 % | 보드, 그때의 판 |
| 지금 Resnet50Tv 한 장: 차례로 → 겹쳐서 (ms) | 15.69 | 9.69 | −38 % | 보드, 지금 기본판 (§2) |

- 위 세 줄은 RTL로 바꿀 때의 값이고, ping-pong buffer와 token은 그 뒤에 들어갔다. 마지막 줄이 그 모두를 합친 지금의 값이다(load, store의 78 %가 가려진다).
- VGG16이 가장 크다. 깊은 layer의 weight를 짧은 요청 여럿으로 읽기 때문이다.

### 4.3 명령

```bash
# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 12
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,866 \
  --screenshot=docs/figs/savta_12_rtl_dma.png docs/figs/savta_12_rtl_dma.svg
```

## 5. layer 사이를 SAVTA 배치 그대로: CPU가 layer 사이에 끼어들지 않는다

![layer 사이를 SAVTA 배치 그대로: CPU가 layer 사이에 끼어들지 않는다](figs/savta_13_keep_layout.svg)

### 5.1 앞서와 지금 (그림 위)

- **앞서:** conv만 SAVTA가 하고, 그 사이의 일은 CPU가 했다. SAVTA conv → transpose(SAVTA 배치 → NHWC) → residual 더하기 → relu → transpose(NHWC → SAVTA 배치) → 다음 conv 순서다. CPU가 일하는 동안 SAVTA는 쉬고, activation(layer의 출력) 전체를 CPU가 두 번 옮겨 적는다.
- **지금:** conv + residual 더하기 + relu (+ max pool)를 SAVTA 호출 하나로 끝내고, 결과를 SAVTA 배치 그대로 DRAM에 둔다. 다음 conv가 그것을 그대로 읽는다. transpose도 CPU 일도 없다.
- 한 호출 안에서 relu는 결과를 int8로 줄일 때 같이 하고(중요한 방법 2번), residual 더하기와 max pool은 store가 DRAM에 쓰면서 한다(6번).

### 5.2 배치 둘 (그림 아래 왼쪽)

| 배치 | 줄 세우는 순서 | 쓰는 곳 |
|---|---|---|
| NHWC | 픽셀마다 모든 채널을 이어 둔다 | CPU 쪽 연산 |
| SAVTA 배치 (N, C/16, H, W, 16) | 채널 16개 묶음마다 그림 한 장을 이어 둔다 | GEMM이 받는 순서 |

- 같은 데이터이고 순서만 다르다. 배치를 바꾸는 일(transpose)은 activation 전체를 다시 줄 세우는 복사다.

### 5.3 이 방법만 넣었을 때 줄어든 시간 (그림 아래 오른쪽)

Resnet18 한 장을 같은 판(systolic 400 MHz), CPU 1 core에서 이 방법의 세 단계를 하나씩 넣으며 잰 값이다. 하드웨어는 그대로다.

| 단계 | 한 장<br>ms | 줄어든 시간<br>ms | 없어진 것 |
|---|---|---|---|
| 넣기 전 | 148.7 | – | – |
| 배치 그대로 (`-vta-keep-layout`) | 91.1 | 57.6 | layer 사이의 transpose |
| + 더하기, relu를 conv와 한 호출로 (`-vta-fuse-residual`) | 67.1 | 24.0 | CPU의 residual 더하기와 relu |
| + max pool도 SAVTA로 (`-vta-evta-maxpool`) | 52.5 | 14.6 | CPU의 max pool |

- **148.7 → 52.5 ms로 65 % 줄었다.** SAVTA가 conv를 계산하는 시간(약 32 ms)은 그대로이고, 줄어든 것은 모두 CPU가 layer 사이에서 하던 일이다.
- **넣기 전의 내역(호출별로 잰 시간, 그림 첫 막대의 색):** SAVTA conv 32.2, transpose 66.1, 더하기와 relu 24.7(16.1 + 8.6), max pool 12.8, 그 밖 12.9 ms다. SAVTA가 계산하는 몫은 22 %뿐이었다.
- **뒤의 세 막대는 합만 잰 값이다.** 호출별 내역이 없어 색을 나누지 않았다. 파란 부분(약 32 ms)은 첫 막대의 값을 그대로 그린 것이고, 그 단계에서 따로 잰 SAVTA 하드웨어 시간은 29.7 → 30.8 ms였다.
- **줄어든 시간이 없어진 일의 시간과 꼭 같지는 않다.** max pool은 12.8 ms였는데 14.6 ms가 줄었다. 줄어든 시간은 두 단계 사이의 한 장 시간의 차이다.
- 값은 [resnet18_optimization.md](resnet18_optimization.md) §0, §2.3, §3.1 – 3.3에 있다. max pool은 이 단계에서 SAVTA의 별도 호출이었고, conv와 한 호출이 된 것은 그 뒤다.
- **지금은 SAVTA가 일하는 몫이 94 %다**(ResNet50 한 장 9.69 ms 가운데 9.12 ms, §2.3). ResNet50에서 이 방법만 끄고 잰 값은 없다.

### 5.4 누가 하나, 왜 중요한가

- **컴파일러가 한다.** SAVTA conv끼리 이어진 곳을 찾아 transpose를 내지 않고(model-compiler `-vta-keep-layout`), 뒤따르는 더하기 / relu / pool을 conv 호출 하나에 묶는다(`-vta-fuse-residual`, `-vta-fuse-pool`). 모두 기본으로 켜져 있다.
- **이것이 되어야 run을 이어 보내고 겹칠 수 있다(10번).** layer 사이에 CPU 일이 있으면 SAVTA가 거기서 멈춘다.

### 5.5 명령

```bash
# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 13
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,800 \
  --screenshot=docs/figs/savta_13_keep_layout.png docs/figs/savta_13_keep_layout.svg
```

## 6. conv schedule 탐색: 모양마다 tile과 thread를 보드에서 재서 고른다 (2026-12-26)

![conv schedule 탐색: 모양마다 tile과 thread를 보드에서 재서 고른다](figs/savta_14_sched_search.svg)

구성은 §1과 같다(기본 bitstream `_wc512_tcf_cr_fr`, 403 / 580 MHz, CPU 1 core, 한 장 시간은 25장의 평균). 모델은 `Resnet50TvTest`(torchvision ResNet50)다.

### 6.1 tile과 thread가 정하는 것 (그림 ①)

- **conv schedule**은 conv 하나에 붙는 값 셋이다: thread 수, tile 높이, tile 너비.
- **tile**: SAVTA 안의 buffer는 layer 전체를 담지 못한다. 그래서 출력을 몇 줄 × 몇 칸의 조각(tile)으로 잘라, 조각마다 load → 계산 → store를 한다.
  - tile이 크면 load 한 번이 길고 tile 수가 적다. 3 × 3 conv에서는 tile 경계의 입력을 다시 읽는 양도 준다.
  - tile이 작으면 load와 계산이 자주 번갈아 겹친다.
- **thread**(virtual thread): CPU의 thread가 아니다. SAVTA의 buffer(입력, weight, 누산기)를 나누는 구획이다. 2면 구획 하나가 계산하는 동안 다른 구획이 다음 것을 load한다. 대신 구획이 반이라 tile도 반까지만 들어간다.

### 6.2 모양마다 따로 찾는 까닭 (그림 ②)

- tile은 SAVTA 안에 올릴 때만 있는 단위다. layer의 출력은 DRAM에 한 덩어리로 쓰이고 tile 경계는 남지 않는다.
- 그래서 앞 layer를 어떻게 잘랐든 다음 layer가 읽는 것은 같다. 값은 layer마다 따로 정해도 된다.
- 같은 모양(입력 크기, 채널 수, 출력 채널 수, kernel, stride)의 conv는 같은 값을 쓴다. ResNet50은 conv 53개가 모양 23개다.
- **단, 시간은 이웃 run과 얽힌다(§6.5).** 결과는 서로 무관하지만, run을 이어 보내는 지금 판에서는 한 conv의 값이 다음 run이 시작하는 때를 바꾼다.

### 6.3 찾는 법 (그림 ③)

1. bundle의 conv 호출에서 모양과 후보를 뽑는다. 후보는 thread 1 / 2 × 출력을 나누어떨어지게 자르는 tile 중 buffer에 들어가는 것이다(모양마다 4 – 44개).
2. 보드에서 실행 한 번에 모든 모양에 후보를 하나씩 끼워 넣는다(환경 변수 `EVTA_SCHED`). 실행 44번이면 모든 후보를 잰다.
3. conv마다 잰 시간으로 모양마다 가장 빠른 후보를 고른다.
4. 고른 값을 실제 실행에 하나씩 넣어 한 장 시간을 다시 잰다(§6.5).
5. conv 출력 dump가 바꾸기 전과 byte까지 같은지 본다.

- 3번의 conv별 시간은 run을 잇지 않는 모드(`EVTA_ASYNC=0 EVTA_CHAIN=0`)에서 잰다. 기본 모드에서는 conv 호출이 run이 끝나기 전에 돌아와서 conv별 시간이 나오지 않는다(한 장 9.92 ms 중 conv 호출의 합이 3.35 ms).

### 6.4 잰 결과 1: thread 2는 3 × 3 conv에서 여전히 필요하다 (그림 아래 왼쪽)

모양마다 thread 1과 thread 2 각각의 가장 빠른 tile을 골라 더한 값이다(run을 잇지 않는 모드).

| conv | 모양 수 | thread 1<br>ms | thread 2<br>ms | thread 1이 느린 정도<br>% |
|---|---|---|---|---|
| 3 × 3 | 7 | 4.979 | 3.613 | 38 (모양별 17.5 – 76.7) |
| 1 × 1 | 15 | 5.695 | 5.575 | 2.2 (몇 모양은 thread 1이 0.5 – 2.3 빠름) |
| conv0 (4 × 1로 묶은 것) | 1 | 0.677 | 0.653 | 3.7 |
| 합 | 23 | 11.351 | 9.841 | 15 |

- 1 × 1 conv는 입력 buffer의 반쪽 번갈아 쓰기와 weight ring(큰 1 × 1 conv의 weight를 미리 읽어 두는 3칸 고리)이 thread 1 안에서도 load와 계산을 겹치게 한다. 3 × 3 conv에는 weight ring이 없다. 이 인과는 추론이고 따로 재지는 않았다.

### 6.5 잰 결과 2: conv 하나만 재서 고르면 run 사이 겹침을 놓친다 (그림 아래 오른쪽)

3번에서 고른 10개 모양을 모두 넣으면(예전 값에서) 한 장이 9.98 → 10.22 ms로 오히려 느려졌다. 하나씩 넣어 보니 거의 전부가 한 모양에서 나왔다.

| 넣은 값 | 한 장<br>ms | 기본 대비<br>ms |
|---|---|---|
| 56 × 56, 64 → 256, 1 × 1 conv를 thread 2, tile 1 × 56으로 | 10.37 | +0.39 |
| 56 × 56, 64 → 64, 1 × 1 conv를 thread 2, tile 14 × 28로 | 10.01 | +0.03 |
| 나머지 8개 중 도움이 된 7개 (conv0 포함, `EVTA_SCHED`로) | 9.86 | −0.12 |
| 10개 모두 | 10.22 | +0.24 |

**원인은 run의 명령 수다.** 같은 모양(56 × 56, 64 → 256, 1 × 1)의 값만 바꿔 잰 것이다.

| thread, tile | run의 명령 수 | fetch가 run을 다 읽는 시간<br>us | 한 장<br>ms |
|---|---|---|---|
| 2, 7 × 28 | 540 | 8 | 9.84 |
| 2, 2 × 56 | 600 | 9 | 9.85 |
| 1, 1 × 56 | 627 | 9 | 9.84 |
| 2, 14 × 28 | | | 9.92 |
| 2, 7 × 56 | | | 9.97 |
| 2, 4 × 28 (예전 값) | 936 | 304 | 9.98 |
| 2, 1 × 56 (conv 하나로는 가장 빠름) | 1,188 | 715 | 10.37 |
| 2, 2 × 28 | 1,860 | 814 | 10.47 |

- fetch(명령을 읽어 load / compute / store에 나눠 주는 블록)가 채우는 명령 queue는 각각 512칸이다(`vivado.tcl`). run의 명령이 적으면 run 전체가 곧바로 queue에 들어가고 CPU가 다음 run을 바로 넘긴다. 많으면 queue가 차서 fetch가 막히고, 그 단계가 명령을 실행해 자리를 비울 때까지 다음 run을 받지 못한다.
- **손해는 run 하나 뒤에서만 생긴다.** 이 모양의 conv 4개 중 layer1.0의 conv3 뒤다. 그 다음 run은 downsample conv이고, 입력이 max pool의 출력이라 conv3을 기다리지 않고 시작할 수 있는 자리다. 나머지 3개는 다음 run이 자기 출력을 읽어야 해서, 늦게 넘겨도 합이 같다.
- run을 잇지 않으면(`EVTA_CHAIN=0`) 차이가 없다: 예전 값 10.619, tile 1 × 56이 10.605 ms.
- tile이 클수록 좋은 것은 아니다. 14 × 28과 7 × 56은 7 × 28보다 느리다. tile이 크면 명령 수는 줄지만 run 안에서 tile끼리 겹치는 횟수도 준다.
- 늦게 받은 만큼 다음 run의 load가 지금 run의 계산과 겹치지 못한다는 부분은 추론이다. 잰 것은 명령 수와 시간의 대응까지이고, 세 queue 중 어느 것이 차는지는 재지 않았다.

### 6.6 넣은 값과 얻은 것

`include/Backends/VTA/VTASchedules.h`의 모양 8개를 바꾸고 bundle과 실행 파일을 다시 만들었다. 먼저 7개를 넣었고, conv0은 vtalib을 고친 뒤 넣었다(§6.7).

| 모양 (입력 H, W, 채널 → 출력 채널, kernel, stride) | 예전 값<br>thread, tile | 새 값<br>thread, tile | 고른 근거 |
|---|---|---|---|
| 115, 112, 48 → 64, 4 × 1, 1<br>(conv0, 입력을 묶은 모양) | 1, 28 × 28 | 2, 28 × 28 | conv별 시간, 한 장으로 확인 (§6.7) |
| 56, 56, 64 → 256, 1 × 1, 1 | 2, 4 × 28 | 2, 7 × 28 | 한 장 시간(§6.5) |
| 56, 56, 256 → 64, 1 × 1, 1 | 2, 8 × 56 | 2, 28 × 28 | conv별 시간, 한 장으로 확인 |
| 56, 56, 256 → 128, 1 × 1, 1 | 2, 14 × 14 | 2, 28 × 14 | 〃 |
| 28, 28, 512 → 128, 1 × 1, 1 | 2, 28 × 7 | 2, 28 × 14 | 〃 |
| 28, 28, 128 → 128, 3 × 3, 1 | 2, 28 × 28 | 2, 7 × 14 | 〃 |
| 14, 14, 256 → 256, 3 × 3, 1 | 2, 14 × 14 | 2, 7 × 14 | 〃 |
| 14, 14, 1024 → 2048, 1 × 1, 2 | 2, 7 × 7 | 1, 7 × 7 | 〃 |

같은 표를 여러 모델이 함께 쓰므로, 이 모양이 든 모델 일곱을 모두 다시 만들어 앞 단계의 실행 파일과 번갈아 두 번씩 쟀다(25장).

| 모델 (Dir) | 바뀐 conv 수 | 예전<br>ms | 모양 7개<br>ms | + conv0<br>ms | 변화<br>% |
|---|---|---|---|---|---|
| ResNet50 torchvision (`Resnet50TvTest`) | 20 | 9.98 | 9.75 | **9.69** | −2.9 |
| Resnet50 Caffe2 (`Resnet50Test`) | 20 | 9.935 | 9.715 | **9.651** | −2.9 |
| Resnet18 (`Resnet18Test`) | 7 | 4.094 | 4.060 | **3.989** | −2.6 |
| ResNet101 TF (`TfResnet101Test`) | 34 | 18.61 | 18.44 | **18.44** | −0.9 |
| ResNet152 TF (`TfResnet152Test`) | 55 | 26.28 | 26.04 | **26.02** | −1.0 |
| ResNet101 torchvision (`TvResnet101Test`) | 37 | 17.65 | 17.32 | **17.26** | −2.2 |
| ResNet152 torchvision (`TvResnet152Test`) | 58 | 25.46 | 24.99 | **24.95** | −2.0 |

- 하드웨어 자원은 그대로다(LUT 47,731, BRAM36 225.5, DSP 593). Resnet50Tv는 103.2 fps, 844 GOPS다.
- **30장으로 재면**(다른 문서의 표가 쓰는 횟수) Resnet50Tv 9.67 ms(103.4 fps, 846 GOPS, DPU S의 129 %), TF ResNet101 18.40 ms, TF ResNet152 25.99 ms, Resnet18 3.98 ms다.
- **TF ResNet101 / 152는 conv0에서 얻은 것이 없다.** 이 두 모델은 conv0 뒤의 max pool을 conv와 한 호출로 하지 않는다(bundle이 `convolution_wo_tr`을 부른다).
- **결과는 같다.** weight 파일은 모든 모델에서 예전과 md5가 같고, bundle `.cpp`에서 바뀐 것은 conv 호출의 thread / tile 인자뿐이다. top-1과 그 확률값도 같다. 그러니 정확도는 그대로다. conv 출력 dump의 byte 비교는 Resnet50Tv에서 했다(모양 7개: 5,300개 중 다른 것 0, conv0: 424개 중 다른 것 0).
- 보드에 앞 단계의 실행 파일을 남겼다. 이름 끝 `S0`이 예전 값, `S1`이 모양 7개까지다(예: `vtaTvResnet50Bundle_pcsysS0`).

### 6.7 conv0: 환경 변수로는 빠르고 bundle에 넣으면 느렸던 까닭

탐색이 conv0에 고른 thread 2, 28 × 28은 `EVTA_SCHED`로 주면 0.06 ms 빨랐는데(9.75 → 9.69 ms), 같은 값을 `VTASchedules.h`에 넣어 bundle을 만들면 11.12 ms로 느려졌다. vtalib의 `convolution_wo_tr_pool`(conv0과 뒤의 max pool을 한 호출로 하는 함수)에 원인이 둘 있었다.

- **들어가는지 따지는 식이 옛 식이었다.** 이 함수는 tile과 pool 결과가 thread 하나의 acc 구획에 들어가는지 보고, 안 들어가면 conv와 max pool을 따로 돌린다. 지금 판은 max pool을 STORE가 하므로(`_sp`) pool 결과가 acc에 들어가지 않는데, 식은 그것까지 셌다. thread 2, 28 × 28은 842칸이 필요한데 1,038칸으로 세어 thread당 1,024칸에 안 들어간다고 봤다.
- **환경 변수는 그 판단 뒤에 적용됐다.** 판단은 bundle에 적힌 값으로 하고, `EVTA_SCHED`는 그 뒤 안쪽 함수에서 값을 바꿨다.

| 경우 | 판단 | 실제로 돈 것 | 한 장<br>ms |
|---|---|---|---|
| bundle 1, 28 × 28 + `EVTA_SCHED` 2, 28 × 28 | 통과 (bundle 값으로 판단) | conv + pool 한 호출, thread 2 | 9.69 |
| bundle 2, 28 × 28 | 실패 | conv와 max pool을 따로 (명령 1,150개짜리 pool run이 더 생김) | 11.12 |
| bundle 2, 28 × 28 + `EVTA_SCHED` 1, 28 × 28 | 실패 (bundle 값으로 판단) | 위와 같음 | 11.11 |

고친 것은 둘이다(`vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp` `convolution_wo_tr_pool`).

- `EVTA_SCHED`를 판단 앞에서 적용한다.
- pool을 STORE가 하는 판이면 pool 결과 칸을 세지 않는다.

고친 뒤에는 어느 쪽으로 주어도 같다(25장, 번갈아 두 번).

| 실행 파일 | 환경 변수 | 한 장<br>ms |
|---|---|---|
| bundle 1, 28 × 28, 고치기 전 vtalib | 없음 | 9.753 / 9.752 |
| 〃 | conv0 2, 28 × 28 | 9.690 / 9.690 |
| bundle 2, 28 × 28, 고친 vtalib | 없음 | 9.696 / 9.692 |
| 〃 | conv0 1, 28 × 28 | 9.749 / 9.749 |

- **조건이 있다.** conv0 thread 2는 2026-12-26 이후의 vtalib-systolic과, pool을 STORE가 하는 bitstream(이름에 `_sp`)이 있어야 한 호출로 돈다. 그 전의 vtalib이나 `_sp`가 없는 bitstream에서는 conv와 pool이 따로 돌아 결과는 같고 느리다(Resnet50Tv 11.12 ms).

### 6.8 하지 않은 것

- **한 장 시간으로 하는 탐색.** 한 장 시간으로 고른 것은 모양 하나뿐이다. 나머지 모양에서 같은 종류의 이득이 더 있는지는 재지 않았다.
- **다른 모델에서의 탐색.** 다른 여섯 모델은 ResNet50에서 고른 값을 받았을 뿐이고, 자기 모양(예: ResNet101의 14 × 14 반복 블록)을 다시 찾지는 않았다.
- **가장 빠른 판 `_st03j`에서의 값.** 새 schedule로는 재지 않았다.
- ImageNet 평가용 실행 파일(`*Eval_pcsys*`), `_pcsysWC` 사본, SAVTA 4개용 bundle은 예전 값 그대로다.

### 6.9 명령

```bash
# PC, vtabundles_xcmpl/: 후보 목록
./sched_search.py cands hw/Resnet50TvTest/resnet50.cpp > TvR50_st.json       # 보드로 복사
# 보드, vtabundles_xcmpl/: 후보마다 한 번씩 실행 (conv별 시간은 _pcsystimed 실행 파일의 timing.csv)
sudo sh -c "env EVTA_ASYNC=0 EVTA_CHAIN=0 SCHED_SUFFIX=_pcsystimed \
  ./sched_search.py run TvR50_st.json <결과 dir> Resnet50TvTest"
./sched_search.py pick  TvR50_st.json <결과 dir>      # 모양마다 가장 빠른 후보
./sched_search.py final TvR50_st.json <결과 dir>      # 그것을 EVTA_SCHED 값으로
# 보드: 고른 값을 실제 실행(기본 모드)에 넣어 한 장 시간. 값 하나씩, 그리고 모두
sudo sh -c "hw/script/run_prof.sh -s _pcsys -n 25 Resnet50TvTest"
sudo sh -c 'env EVTA_SCHED="56,56,64,256,1,1:2,7,28" hw/script/run_prof.sh -s _pcsys -n 25 Resnet50TvTest'
#   EVTA_SCHED=<H>,<W>,<C>,<출력 채널>,<kernel>,<stride>:<thread>,<tile 높이>,<tile 너비>[;...]
# 보드: run마다 명령 수와 다음 run이 시작하기까지의 시간 (EVTA_TRACE가 든 실행 파일 _pcsystr)
sudo sh -c "env EVTA_TRACE=/tmp/tr hw/script/run_prof.sh -s _pcsystr -n 25 Resnet50TvTest"
./trace_runs.py /tmp/tr
# 보드: conv 출력 byte 비교 (dir를 먼저 만든다. 끝나면 지운다)
sudo mkdir -p /tmp/dA /tmp/dB
sudo sh -c "env EVTA_DUMP_CONV=/tmp/dA hw/script/run_prof.sh -s _pcsystimed -n 2 Resnet50TvTest"
sudo sh -c 'env EVTA_DUMP_CONV=/tmp/dB EVTA_SCHED="<값>" hw/script/run_prof.sh -s _pcsystimed -n 2 Resnet50TvTest'
for f in /tmp/dA/*; do cmp -s $f /tmp/dB/$(basename $f) || echo differ $f; done; sudo rm -rf /tmp/dA /tmp/dB

# PC, nestc-build 안: VTASchedules.h를 고친 뒤 compiler, bundle, 실행 파일
cd Debug2_remote && make -j16 model-compiler && cd ../vtabundles_xcmpl
B=$PWD/../Debug2_remote/vta/bundles
ONNX=$B/Resnet50TvTest/resnet50_ada.onnx ./gen_calib_bundle.sh Resnet50TvTest \
    ../vta/bundles/Resnet50TvTest/calib/resnet50_tv_calib_n200_b2048.yaml.gz
ONNX=$B/Resnet18Test/ada/mxnet_exported_resnet18.onnx ./gen_calib_bundle.sh Resnet18Test \
    $B/Resnet18Test/mxnet_exported_resnet18_calib_n200_b2048.yaml
./gen_calib_bundle.sh Resnet50Test $B/Resnet50Test/resnet50_calib_n200.yaml
for d in TfResnet101Test TfResnet152Test; do
  ONNX=$B/$d/resnet50_ada.onnx OUT=$B/$d ./gen_calib_bundle.sh Resnet50TvTest $B/$d/resnet50_tv_calib_n.yaml; done
for d in TvResnet101Test TvResnet152Test; do     # NORC=1: 이 둘은 -vta-res-round-comp 없이 만든 bundle이다
  NORC=1 OUT=$B/$d ./gen_calib_bundle.sh Resnet50TvTest $B/$d/resnet50_tv_calib_n.yaml; done
./collect_hw_bundles.py Resnet50TvTest Resnet18Test Resnet50Test TfResnet101Test TfResnet152Test TvResnet101Test TvResnet152Test
(cd build_pcsys && make -j16 vtaTvResnet50Bundle vtaMxnetResnet18Bundle vtaCaffe2Resnet50Bundle)
(cd build_pcsysQ8 && make -j16 vtaTfResnet101Bundle vtaTfResnet152Bundle vtaTvResnet101Bundle vtaTvResnet152Bundle)
# hw/<Dir>/의 실행 파일과 .cpp를 보드의 같은 자리로 scp

# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 14
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,850 \
  --screenshot=docs/figs/savta_14_sched_search.png docs/figs/savta_14_sched_search.svg
```

## 7. C++ 코드를 HLS로 변환한 블록을 모두 직접 쓴 RTL (Verilog)로: 블록마다 얻은 것이 다르다

SAVTA의 블록은 처음에 모두 C++ 코드를 HLS(고수준 합성 도구)를 이용해 RTL로 변환한 것이었다. 막히는 블록부터 하나씩 직접 쓴 RTL (Verilog)로 바꿨고, 지금은 HLS로 만드는 블록이 없다.

![C++ 코드를 HLS로 변환한 블록을 모두 직접 쓴 RTL (Verilog)로: 블록마다 얻은 것이 다르다](figs/savta_15_hls_to_rtl.svg)

### 7.1 블록과 바꾼 차례 (그림 위)

| 블록 | 하는 일 | 지금의 RTL | 카드 |
|---|---|---|---|
| fetch | 명령을 DRAM에서 읽어 load / compute / store의 queue로 나눠 준다 | `rtl/fetch_rtl.v` | ④ |
| load | DRAM의 입력과 weight를 SAVTA 안의 buffer로 읽는다 | `rtl/load_dma.v` | ② |
| GEMM | 입력과 weight를 곱하고 더한다 | `gemm_sa` (systolic 배열) | ① |
| compute | 명령을 해석해 GEMM에 일을 시키고, ALU 명령을 처리한다 | `rtl/compute_rtl.v`, `alu_lane.v` | ③ |
| store | buffer의 결과를 DRAM에 쓴다 | `rtl/store_dma.v` | ② |

- 바꾼 차례는 ① GEMM, ② load / store, ③ compute, ④ fetch다. 그때그때 가장 막히던 블록이다.
- GEMM과 compute는 같은 단계다. 그림에서는 일의 차례대로 나란히 그렸다.

### 7.2 블록마다 얻은 것 (그림의 카드)

| 블록 | HLS에서 걸린 것 | RTL에서 한 것 | 얻은 것 | 종류 |
|---|---|---|---|---|
| ① GEMM | 입력 하나가 곱셈기 256개로 퍼지고,<br>16개를 더하는 트리가 한 clock 안에 있다 | weight는 칸에 두고<br>입력을 옆 칸으로 흘린다 | 380 → 400 MHz.<br>뒤에 GEMM만 따로 580 MHz | 클럭 |
| ② load / store | 요청 하나가 끝난 뒤에야<br>다음 요청을 낸다 | 요청을 미리 내고,<br>HP 포트 둘로 나눈다 | 256 B 쓰기 하나<br>116 → 17.4 clock | 전송 시간 |
| ③ compute | loop마다 16 lane ALU 경로를<br>한 벌씩, 두 벌 만든다 | 한 벌을 두 종류의 명령이<br>같이 쓴다 | LUT 59,354 → 48,473 | 자원 |
| ④ fetch | 작은 일에 LUT 1,782개 | 작은 상태 기계 | LUT 1,782 → 375.<br>전체 47,731 | 자원 |

- **① GEMM.** 400 MHz에서 timing을 못 맞추던 경로 상위 200개 가운데 169개가 GEMM 배열 안이었다. systolic 배열은 배선이 이웃 칸까지만 가서 이 경로들이 없어진다(§3, [evta_systolic.md](evta_systolic.md) §8). 380 MHz는 HLS GEMM으로 보드에서 돌던 가장 높은 클럭이다.
- **② load / store.** 116 clock은 HLS 쪽의 추정이고 17.4 clock은 RTL의 시뮬레이션 값이다([evta_dma.md](evta_dma.md) §3, §5). 그때의 판에서 Resnet50Tv 58.71 → 54.22 ms, VGG16 6.66 → 4.98 ms였다(§4).
- **③ compute.** 같은 프로그램을 돌리는 clock 수도 2.5 – 3.5 % 적다(시뮬레이션). 명령 하나의 앞뒤 처리가 짧아서다. BRAM36은 243 → 229.5, DSP는 605 → 593이다([evta_resource_shrink.md](evta_resource_shrink.md) §10).
- **④ fetch.** 전체 LUT 47,731개는 DPU B4096(53,540)의 89 %다([evta_resource_shrink.md](evta_resource_shrink.md) §11).

### 7.3 읽을 때 주의할 점

- **값을 더하면 안 된다.** 네 카드의 값은 서로 다른 때, 서로 다른 판에서 잰 것이고 종류도 다르다(클럭, clock 수, LUT).
- **시간을 줄인 것은 주로 ①과 ②다.** ③과 ④를 바꾼 판은 같은 클럭에서 15개 모델이 0.2 – 2.1 % 짧을 뿐이고(Resnet50Tv 10.05 → 9.97 ms), 얻은 것은 대부분 자원이다.
- **HLS가 나빴다는 뜻이 아니다.** HLS로 빨리 만들어 돌려 본 덕에 어느 블록이 막히는지 알 수 있었다. RTL로 바꾼 뒤에는 clock 하나와 LUT 하나까지 우리가 정한다.
- bitstream을 만들 때 HLS 단계를 건너뛴다(`make bin`에 `CRTL=1 FRTL=1 DMA=2`).

### 7.4 명령

```bash
# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 15
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,842 \
  --screenshot=docs/figs/savta_15_hls_to_rtl.png docs/figs/savta_15_hls_to_rtl.svg
```

## 8. int8로 줄이는 일과 bias를 GEMM 안에서: 뒤처리로 buffer를 따로 훑지 않는다

conv의 결과는 acc buffer에 32 bit로 쌓이고, 다음 layer가 받는 값은 8 bit(int8)다. 32 bit를 8 bit로 줄이는 일(requantize)과 bias를 더하는 일을 앞서는 GEMM 뒤의 ALU 명령이 했고, 지금은 GEMM이 한다.

![int8로 줄이는 일과 bias를 GEMM 안에서: 뒤처리로 buffer를 따로 훑지 않는다](figs/savta_16_requant_bias_in_gemm.svg)

### 8.1 tile 하나에서 compute가 하는 일 (그림 위)

| | 차례 | acc의 tile을 훑는 횟수 |
|---|---|---|
| 앞서 | reset(0으로) → GEMM → ALU: bias 더하기 → ALU: 나누기(shift)<br>→ ALU: 아래 자르기(MAX) → ALU: 위 자르기(MIN) → store | reset 1 + GEMM 1 + ALU 4 |
| 지금, 1 × 1 conv | GEMM(첫 step에 bias, out에 쓸 때 int8로) → store | GEMM 1 |
| 지금, 3 × 3 conv | reset(0 대신 bias를 씀) → GEMM(out에 쓸 때 int8로) → store | reset 1 + GEMM 1 |

- ALU 명령이 도는 동안 GEMM은 쉰다. 그래서 ALU 명령을 없애면 그만큼 GEMM이 바로 다음 일을 한다.
- 3 × 3 conv는 같은 출력 자리를 9번 더한다. 첫 step만 bias 줄에서 시작하게 할 수 없어 reset이 남는다. reset의 몫은 1/18 이하로 작다.

### 8.2 int8로 줄인다는 것 (그림 가운데 왼쪽)

out에 쓰는 값 = clip((acc + 반올림) >> shift, lo, hi)다. 그림의 예는 shift 6, relu(lo 0, hi 127)다.

| 곱의 합 | + bias (300) | + 반올림 (32) | >> 6 | 0 – 127로 자름 |
|---|---|---|---|---|
| 5,000 | 5,300 | 5,332 | 83 | 83 |
| −1,200 | −900 | −868 | −14 | 0 |
| 11,700 | 12,000 | 12,032 | 188 | 127 |

- shift 6과 relu는 ResNet50의 layer1 첫 1 × 1 conv의 값이다. 곱의 합과 bias는 설명하려고 고른 값이다.
- 앞서는 걸음마다 ALU 명령 하나가 acc의 모든 칸을 바꿨다. 지금은 out에 쓰는 값만 이 길을 지나고, acc의 32 bit 값은 그대로 남는다.

### 8.3 회로가 붙은 자리 (그림 가운데 오른쪽)

- **int8로 줄이기.** GEMM의 "acc 읽기 → 곱의 합 더하기 → acc에 쓰기" 줄(`sa_rmw.v`) 끝에 반올림 더하기, shift, 자르기 세 단을 붙였다. out에 쓰는 값이 3 clock 늦게 나올 뿐이고 따로 훑는 일이 없다. 명령의 `rq_*` 필드(en, round, shift, lo, hi)가 값을 정한다.
- **bias.** 첫 단계는 reset이 0 대신 bias 줄의 값을 쓰는 것이다(`bias_reset`). 둘째 단계는 1 × 1 conv의 첫 GEMM step이 acc 대신 bias 줄을 읽는 것이다(`bias_add`, `bias_base`). 둘 다 읽기 주소만 바꾼다.
- **자원.** requantize를 넣은 판에서 LUT가 34.3k → 42.1k였다. 명령은 남는 bit를 써서 ISA의 크기는 그대로다.

### 8.4 얻은 것 (그림 아래)

| 기능 | 잰 것 | 앞<br>ms | 뒤<br>ms | 변화<br>% | 판 |
|---|---|---|---|---|---|
| reset이 bias를 쓴다 | Resnet18, SAVTA가 일한 시간 | 24.89 | 24.15 | −3.0 | systolic 400 MHz |
| out에 쓸 때 int8로 | Resnet18, SAVTA가 일한 시간 | 24.15 | 23.05 | −4.6 | systolic 400 MHz |
| 첫 GEMM step에 bias | ResNet50 한 장 | 11.38 | 11.10 | −2.4 | 392 / 564 MHz `_bf` |

- 앞의 둘은 같은 실행 파일에서 bitstream만 바꿔 잰 값이다([resnet18_optimization.md](resnet18_optimization.md) §4.3 – 4.5). 셋째는 같은 판에서 `EVTA_BIAS_FOLD=0`과 기본을 견준 값이다([resnet50_optimization.md](resnet50_optimization.md) §5.18).
- **세 값은 더하지 않는다.** 서로 다른 때의 판에서 잰 것이다.
- Resnet18은 1 × 1 conv가 거의 없어 셋째 기능으로 바뀌지 않는다(5.00 ms 그대로).
- 결과 byte는 모두 같다(conv dump 비교).
- **같은 생각을 store에도 썼다(6번).** residual 더하기와 max pool을 store가 DRAM에 쓰면서 한다.

### 8.5 명령

```bash
# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 16
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,872 \
  --screenshot=docs/figs/savta_16_requant_bias_in_gemm.png docs/figs/savta_16_requant_bias_in_gemm.svg

# 보드: 첫 GEMM step의 bias를 끄고 재기 (resnet50_optimization.md §5.18의 방법, `_bf`가 든 bitstream)
cd vtabundles_xcmpl
sudo /bin/sh -c "env EVTA_BIAS_FOLD=0 hw/script/run_prof.sh -s _pcsys -n 25 Resnet50TvTest"
```

- 앞의 두 기능(reset의 bias, out에 쓸 때 int8로)의 값은 그때의 bitstream 셋(`..._alu1_epr`, `..._sa_400mhz_bias`, `..._sa_400mhz_rq`)을 `BIN=`으로 바꿔 가며 잰 것이다. 명령은 [resnet18_optimization.md](resnet18_optimization.md) §4에 있다. 지금의 기본 bitstream에서 이 둘만 끄고 재지는 않았다.

## 9. residual 더하기와 max pool을 store가 DRAM에 쓰면서: GEMM과 ALU가 그 일을 하지 않는다

§8과 같은 생각을 store에 쓴 것이다. store는 결과 byte를 모두 한 번씩 DRAM에 쓴다. 그 길에서 residual을 더하고 max pool을 한다.

![residual 더하기와 max pool을 store가 DRAM에 쓰면서: GEMM과 ALU가 그 일을 하지 않는다](figs/savta_17_store_residual_pool.svg)

### 9.1 tile 하나의 차례 (그림 위)

| 일 | | 차례 |
|---|---|---|
| residual 더하기 | 앞서 | conv GEMM → load(residual을 DRAM에서 inp로) → GEMM 한 번 더(단위 행렬로 acc에 옮김)<br>→ ALU(더한 값을 줄이고 자름) → store |
| | 지금 | conv GEMM(int8로 줄여 out에) → store(쓰면서 residual을 읽어 더하고, 줄이고, 자름) |
| max pool<br>(conv0 뒤, 3 × 3 / 2) | 앞서 | conv GEMM → ALU MAX 명령 5개(가로 2, 세로 3) → store |
| | 지금 | conv GEMM(int8로 줄여 out에) → store(쓰면서 창마다 가장 큰 값을 고름, 쓰는 양 1/4) |

- 빨간 상자의 일은 compute 줄에서 돈다. 그동안 다음 conv의 GEMM이 기다린다.
- residual에서 시간이 든 곳은 GEMM 한 번 더(0.15 ms)가 아니라, tile 안에서 residual load를 기다리는 것과 residual 자리 때문에 달라진 schedule이었다([resnet50_optimization.md](resnet50_optimization.md) §5.13).
- max pool의 ALU 시간은 한 장에 0.42 ms였다(§5.22).

### 9.2 store 안의 길 (그림 가운데 왼쪽)

- **residual 더하기.** store는 쓰기 burst마다 같은 자리의 residual을 읽기 채널로 읽는다. byte마다 더하고, 반올림해 shift하고, 자른다. 읽기와 쓰기는 다른 채널이라 같이 흐른다. 앞서 store의 읽기 채널은 놀고 있었다.
- **max pool.** conv tile을 줄 순서로 읽으며 가로로 옆 3칸의 max를 내고, 줄 버퍼 하나로 세로 max를 낸다. tile을 한 번 읽으며 끝낸다.
- 회로는 `rtl/store_dma.v`의 `RES`, `POOL`이다(Makefile `STRES=1`, `SPOOL=1`, 판 이름 `_sr`, `_sp`). 자세한 그림 넷은 [evta_store_residual_guide.md](evta_store_residual_guide.md)에 있다.

### 9.3 숫자로 보면 (그림 가운데 오른쪽)

- residual: conv 결과 60 + residual 50 = 110, 100 + 90 = 190 → 127, −70 + 30 = −40 → 0이다. scale을 맞추는 shift를 뺀 설명용 예다. 둘의 scale이 2의 거듭제곱 배라 store는 shift와 더하기만 한다.
- max pool: 4 × 4 칸을 2 × 2 창으로 고르면 2 × 2가 된다. ResNet의 conv0 뒤는 3 × 3 창이 한 칸씩 겹친다.
- **결과 byte는 앞서와 같다.** 자르기와 max는 차례를 바꿔도 값이 같다.

### 9.4 얻은 것 (그림 아래)

같은 판에서 이 기능만 끄고 켠 한 장의 시간이다(번갈아 2번 평균).

| 기능 | 판<br>SAVTA / GEMM MHz | 모델 | 끔<br>ms | 켬<br>ms | 변화<br>% |
|---|---|---|---|---|---|
| residual을 store에서<br>(`EVTA_STORE_RES`) | `_sr`<br>390.0 / 560.5 | Resnet50Tv | 15.16 | 14.24 | −6.1 |
| | | Resnet18 | 6.46 | 5.25 | −18.7 |
| max pool을 store에서<br>(`EVTA_STORE_POOL`) | `_sp`<br>403.1 / 579.4 | Resnet50Tv | 10.93 | 10.45 | −4.4 |
| | | Resnet18 | 4.90 | 4.42 | −9.9 |

- 값은 [resnet50_optimization.md](resnet50_optimization.md) §5.13, §5.22의 표에 있다.
- **두 기능의 값은 더하지 않는다.** 서로 다른 때의 판에서 잰 것이다.
- **max pool에서 얻은 0.5 ms는 ALU 시간 0.42 ms보다 크다.** pool 영역이 acc에서 빠지고, 그 conv도 store와 다음 tile의 GEMM이 겹치게 됐기 때문이다.
- **자원.** residual 회로를 넣은 판에서 LUT 64.9k → 68.8k(+3.9k)이고 BRAM과 DSP는 같다. max pool 회로만의 LUT는 따로 적힌 값이 없다.
- 그 일이 없는 모델은 바뀌지 않는다. VGG16과 DeiT에는 residual conv가 없고, MobileNetV2Tf와 DeiT에는 conv + max pool이 없다.

### 9.5 명령

```bash
# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 17
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,906 \
  --screenshot=docs/figs/savta_17_store_residual_pool.png docs/figs/savta_17_store_residual_pool.svg

# 보드: 기능을 끄고 재기 (§5.13, §5.22의 방법. `_sr` / `_sp`가 든 bitstream, 결과 byte는 같다)
cd vtabundles_xcmpl
sudo /bin/sh -c "env EVTA_STORE_RES=0 hw/script/run_prof.sh -s _pcsys -n 25 Resnet50TvTest"
sudo /bin/sh -c "env EVTA_STORE_POOL=0 hw/script/run_prof.sh -s _pcsys -n 25 Resnet50TvTest"
```

- 위의 값은 그때의 판(`_sr` 390 / 560 MHz, `_sp` 403 / 580 MHz)에서 잰 것이다. 지금의 기본 bitstream에서 다시 재지는 않았다.

## 10. 명령을 한 번만 만든다: 첫 호출에서 기록하고, 다음부터는 복사본의 주소만 고쳐 돌린다

SAVTA는 CPU가 DRAM에 써 준 명령(LOAD, GEMM, ALU, STORE)과 uop(GEMM이 한 step에 쓸 buffer 자리)를 읽어 돈다. 이 명령을 만드는 것은 CPU의 runtime(vtalib)이다.

![명령을 한 번만 만든다: 첫 호출에서 기록하고, 다음부터는 복사본의 주소만 고쳐 돌린다](figs/savta_18_record_replay.svg)

### 10.1 이미지를 이어서 처리할 때 (그림 위)

- **앞서.** conv를 부를 때마다 CPU가 명령과 uop를 다시 만들고, 그 뒤에야 SAVTA가 돈다. 같은 모델은 이미지마다 같은 명령을 내므로 같은 일을 되풀이한 것이다.
- **지금.** 인자가 같은 호출의 첫 번째에서 명령을 만들면서 기록한다. 다음부터는 기록의 복사본에서 buffer 주소만 고쳐 바로 돌린다.
- 그림의 가로는 실제 비율이다(앞서 한 장 39.1 ms, 지금 9.69 ms). 한 장 안의 상자 수와 폭은 그림을 위한 것이고, 첫 이미지의 시간은 따로 재지 않았다.

### 10.2 기록 하나에 든 것 (그림 가운데 왼쪽)

| 부분 | 내용 | 재생할 때 |
|---|---|---|
| 열쇠 | 호출의 인자(크기, 채널, kernel, tile, thread 등)와<br>앞 run이 남긴 tail | 같으면 같은 기록을 쓴다 |
| 명령 목록 | run마다의 LOAD / GEMM / ALU / STORE | 그대로 복사 |
| uop 목록 | GEMM step마다의 dst, src, wgt 자리 | 그대로 복사 |
| 주소 표 | 명령의 DRAM 주소가 입력 / weight / bias / 출력 buffer에서<br>몇 byte 떨어진 자리인지 | buffer가 옮겨졌으면 이 칸만 고친다 |

- **ResNet50 한 장의 기록:** run 47개, 명령 19,634개(LOAD 13,276, GEMM 4,404, STORE 1,939, ALU 14, FINISH 1), uop 21,538개다(`EVTA_REPLAY_DUMP`로 뽑아 셈). 앞서는 이것을 이미지마다 다시 만들었다.
- 코드는 vtalib-systolic `include/zcu102/cmd_queue.h`의 `ReplayBegin` / `ReplayEnd`다. 기록의 크기는 `EVTA_REPLAY_MB`(기본 16)로 묶는다.

### 10.3 명령이 미리 있으니 할 수 있게 된 것 (그림 가운데 오른쪽)

- **run을 이어 보낸다(10번).** 앞 run이 끝나기 전에 다음 run의 명령을 넣어 둔다(`EVTA_CHAIN`). SAVTA가 run 사이에서 쉬지 않는다.
- **CPU가 다른 일을 한다.** 명령을 만들지 않는 시간에 다음 이미지의 입력을 미리 줄 세워 둔다(`EVTA_INPUT_PRE`).
- **시간을 재는 도구가 된다.** 기록을 고쳐 load만, store만, compute만 돌려 본다. §2의 겹침 분석이 이것으로 잰 것이다.

### 10.4 얻은 것 (그림 아래)

Resnet50Tv 한 장, 지금의 기본 판(`_cr_fr` 403 / 580 MHz), CPU 1 core, 25장씩 두 번이다.

| 경우 | 환경변수 | 한 장<br>ms | 앞 줄보다<br>% |
|---|---|---|---|
| 매번 만든다 | `EVTA_REPLAY=0` | 38.96, 39.29 | – |
| 기록해 두고 복사본을 돌린다<br>(run은 잇지 않음) | `EVTA_CHAIN=0 EVTA_ASYNC=0` | 10.650, 10.656 | −73 |
| + run을 이어 보낸다 (기본) | 없음 | 9.694, 9.694 | −9 |

- 세 경우 모두 top-1이 281(0.822690)로 같다.
- **기록을 끄면 그 위에 선 것(run 잇기 등)도 같이 꺼진다.** 그래서 첫 줄과 셋째 줄의 차이(4.0배)는 기록만의 몫이 아니다. 기록만의 몫은 첫 줄과 둘째 줄의 차이(3.7배)로 본다.
- **넣을 때의 값은 훨씬 작았다.** Resnet18 한 장 37.08 → 34.50 ms였다([resnet18_optimization.md](resnet18_optimization.md) §3.10). 그 뒤 SAVTA가 빨라지고 tile과 run이 잘게 나뉘어, 명령을 만드는 시간의 몫이 커졌다.
- 하드웨어는 그대로다. 자원의 변화가 없다.

### 10.5 명령

```bash
# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 18
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,890 \
  --screenshot=docs/figs/savta_18_record_replay.png docs/figs/savta_18_record_replay.svg

# 보드: 세 경우의 한 장 시간 (기본 bitstream)
cd vtabundles_xcmpl
sudo /bin/sh -c "hw/script/run_prof.sh -s _pcsys -n 25 Resnet50TvTest"
sudo /bin/sh -c "env EVTA_REPLAY=0 hw/script/run_prof.sh -s _pcsys -n 25 Resnet50TvTest"
sudo /bin/sh -c "env EVTA_CHAIN=0 EVTA_ASYNC=0 hw/script/run_prof.sh -s _pcsys -n 25 Resnet50TvTest"

# 보드: 기록을 글로 뽑아 세기 (다 쓴 뒤 지운다)
mkdir -p /home/xilinx/JO/rdump
sudo /bin/sh -c "env EVTA_REPLAY_DUMP=/home/xilinx/JO/rdump hw/script/run_prof.sh -s _pcsys -n 2 Resnet50TvTest"
ls /home/xilinx/JO/rdump | wc -l                                              # run 수
cat /home/xilinx/JO/rdump/* | grep -c -E "^[0-9]+ (LOAD|STORE|GEMM|ALU|FINISH)"   # 명령 수
cat /home/xilinx/JO/rdump/* | grep -c "^uop"                                  # uop 수
sudo rm -r /home/xilinx/JO/rdump
```

## 11. 첫 conv를 채널로 접는다: 7 × 7 / stride 2를 4 × 1로 바꿔 곱셈기가 0을 곱하지 않게 한다

첫 conv(conv0)는 다른 conv와 모양이 다르다. 입력 채널이 3개(R, G, B)뿐이고 창이 크며(7 × 7) 두 칸씩 건너뛴다(stride 2). SAVTA의 GEMM에 그대로 올리면 곱셈기의 대부분이 0을 곱한다.

![첫 conv를 채널로 접는다: 7 × 7 / stride 2를 4 × 1로 바꿔 곱셈기가 0을 곱하지 않게 한다](figs/savta_19_conv0_pack.svg)

### 11.1 문제 (그림 위)

- GEMM은 한 step에 입력 채널 16개 묶음 하나를 곱한다. 3채널 입력을 16칸에 맞추려고 13칸을 0으로 채우면, step마다 곱셈기의 13/16이 0을 곱한다.
- 그 step을 창의 칸마다, 7 × 7 = 49번 한다.

### 11.2 접는 방법 (그림 가운데)

| 걸음 | 하는 일 | 값의 수 |
|---|---|---|
| ① 가로 한 줄을 채널로 | 창의 가로 7칸 × 색 3개를 한 픽셀의 채널로 줄 세운다 | 7 × 3 = 21 |
| ② 두 줄을 한 픽셀에 | 창이 2줄씩 건너뛰므로 이웃한 두 줄을 같이 넣는다 | 21 × 2 = 42 → 48채널 |

- **접힌 입력.** 접힌 픽셀 (q, x)의 채널 (dh · 7 + j) · 3 + c는 pad를 넣은 입력의 (2q + dh, 2x + j, c)다(dh = 0, 1, j = 0 – 6, c = 0 – 2). 42개 값 뒤의 6칸은 0이다.
- **접힌 conv.** 가로로는 접힌 픽셀 하나가 창의 폭을 다 담아 폭이 1이 된다. 세로로는 두 줄씩 4묶음이라 높이가 4다(8줄, 남는 줄 7의 weight는 0). 그래서 4 × 1 / stride 1 / 48채널이다.
- **출력 byte가 같다.** 더하는 값들이 같고 자리만 다르다. conv 출력을 0으로 채운 길과 byte 단위로 견줘 확인했다.
- ResNet의 입력 224 × 224는 접으면 115 × 112 × 48이 된다.

### 11.3 세어 보기 (그림 아래 왼쪽)

출력 한 칸, 출력 채널 묶음 하나를 만드는 GEMM step이다.

| | 창의 칸 | 채널 묶음 | step | 일하는 곱셈기 |
|---|---|---|---|---|
| 앞서 (0으로 채움) | 7 × 7 = 49 | 1 | 49 | 3 / 16 = 19 % |
| 지금 (접음) | 4 × 1 = 4 | 3 | 12 | 147 / 192 = 77 % |

- 77 %는 4칸 × 48채널 = 192 가운데 원래 값이 7 × 7 × 3 = 147이라는 뜻이다. 0인 45칸은 채널을 16의 배수로 맞춘 6 × 4 = 24칸과 줄 7의 21칸이다.
- 지금의 32 × 32 GEMM은 입력 묶음 둘을 한 step에 곱해 8번이다.

### 11.4 얻은 것, 누가 하나

| 잰 것 (Resnet18, systolic 400 MHz 판) | 앞<br>ms | 뒤<br>ms | 변화<br>% |
|---|---|---|---|
| 첫 conv가 SAVTA에서 도는 시간 | 9.13 | 3.64 | −60 |
| 한 장 (CPU 1 core) | 34.48 | 29.19 | −15 |

- 값은 넣을 때 잰 것이다([resnet18_optimization.md](resnet18_optimization.md) §3.12). 지금의 기본 bitstream에서 접기를 끄고 재지는 않았다(bundle과 실행 파일을 따로 만들어야 한다).
- **컴파일러가 한다.** 채널이 적은 첫 conv를 찾아(`VTASave.cpp` `getConv0Pack`, model-compiler `-vta-conv0-pack`, 기본 켬) weight를 접힌 자리에 써 두고, 입력 복사가 접도록 호출을 낸다(vtalib `preprocess_conv0pack`). 접는 일은 CPU가 입력을 SAVTA 배치로 복사할 때 같이 한다.
- **하드웨어는 그대로다.** 자원의 변화가 없다.
- **일반형.** K × K / stride s, 채널 C인 첫 conv는 ceil(K / s) × 1 / stride 1, 채널 s · K · C(16의 배수로 올림)가 된다. ResNet50의 첫 conv도 같은 모양이고, DeiT의 patch 나누기(16 × 16 / 16)는 1 × 1 / 768채널이 된다.

### 11.5 명령

```bash
# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 19
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,884 \
  --screenshot=docs/figs/savta_19_conv0_pack.png docs/figs/savta_19_conv0_pack.svg

# PC: 접힌 첫 conv의 호출을 bundle에서 보기 (끝의 7, 7, 2, 3, 48 = KH, KW, stride, pad, 접힌 채널)
grep -n "preprocess_conv0pack" Debug2_remote/vta/bundles/Resnet50TvTest/resnet50.cpp
```

## 12. SAVTA의 구조: 이미지 한 장이 지나가는 길 (데이터, 명령, token)

지금의 SAVTA 하나(기본 bitstream `_cr_fr`)를 동작의 차례대로 그린 것이다. 블록을 놓인 자리가 아니라 데이터가 흐르는 차례로 폈다. ETRI의 EVTA에서 systolic GEMM으로 바꿀 때의 블록 그림은 [evta_overview.md](evta_overview.md)의 그림 11에 그대로 있다.

![SAVTA의 구조: 이미지 한 장이 지나가는 길 (데이터, 명령, token)](figs/savta_20_structure.svg)

### 12.1 세 가지 선

| 선 | 무엇 | 길 |
|---|---|---|
| 굵은 파랑 | 데이터 | DRAM → HP 포트 → load → inp / wgt buffer → GEMM → acc / out buffer → store → HP 포트 → DRAM |
| 보라 | 명령 | CPU가 DRAM에 둔 명령 → fetch → load / compute / store의 queue |
| 초록 | token | load ↔ compute, compute ↔ store. "다 받았다", "다 썼다"를 알리는 기다림 신호 |

- 파란 점선 둘은 곁길이다. ALU는 compute가 acc buffer를 고치는 명령이고, residual은 store가 DRAM에서 읽어 더한다.
- token이 미리 오게 명령을 짜면 load, GEMM, store가 같은 시각에 돈다(§2).

### 12.2 블록

| 블록 | 하는 일 | 방법 번호 |
|---|---|---|
| CPU (vtalib) | 기록해 둔 명령의 복사본을 DRAM에 넣고, 입력을 SAVTA 배치로 줄 세워 둔다 | 9, 11, 12 |
| DRAM | 명령과 uop, 입력과 activation(SAVTA 배치 그대로), weight와 bias, 결과 | 8 |
| HP 포트 둘 | SAVTA와 DRAM 사이의 길. 얇은 연결(`axi_thin.v`)과 읽기 FIFO로 묶는다 | 7 |
| fetch | 명령을 읽어 queue 셋으로 나눈다 | 7 |
| load | DRAM에서 입력과 weight를 buffer로 읽는다. 요청을 미리 내고 포트 둘로 나눈다 | 3 |
| compute | 명령을 풀어 GEMM에 step을 보낸다. ALU 16 lane | 7 |
| GEMM | 16 × 16 systolic 배열 둘(32 × 32, 곱셈 2,048개). bias를 넣고 out에 쓸 때 int8로 줄인다.<br>depthwise 창 회로 | 1, 2, 4, 5 |
| buffer | inp(두 쪽을 번갈아), wgt(512 entry × 2), acc(32 bit 합), out(int8, 두 page) | 10 |
| store | buffer의 결과를 DRAM에 쓴다. 쓰면서 residual을 더하고 max pool을 한다 | 3, 6 |

- **클럭 구역.** GEMM은 580 MHz, 그 밖은 403 MHz다. 두 클럭은 buffer(BRAM)를 사이에 두고 만난다. buffer의 한쪽 포트는 load / store가, 다른 쪽은 GEMM이 쓴다.
- **블록은 모두 직접 쓴 RTL (Verilog)이다(§7).**

### 12.3 숫자

| 항목 | 값 |
|---|---|
| 곱셈 (MAC) | 2,048개 (32 × 32 × 2) |
| 클럭 (MHz) | SAVTA 403.1 / GEMM 579.4 |
| LUT / BRAM36 / DSP | 47,731 / 225.5 / 593 (DPU B4096: 53,540 / 257 / 562) |
| buffer의 BRAM36 | wgt 64, acc 64, out 32, inp 29 |
| HP 포트 | 2개 |
| ResNet50 한 장 (ms) | 9.67 (103.4 fps) |

- 자원은 [evta_resource_shrink.md](evta_resource_shrink.md) §11, buffer의 BRAM은 같은 문서 §2.1과 §6의 값이다.

### 12.4 명령

```bash
# PC: 그림 (SVG, 그리고 PNG 사본)
python3 docs/figs/src/make_evta_runtime_figs.py 20
google-chrome --headless --disable-gpu --hide-scrollbars --window-size=1200,930 \
  --screenshot=docs/figs/savta_20_structure.png docs/figs/savta_20_structure.svg
```
