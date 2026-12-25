# SAVTA 성능 분석

<style>table { border-collapse: collapse; } table, th, td { border: 1.5px solid #000 !important; } th, td { padding: 3px 6px; }</style>

SAVTA(Vertune의 하드웨어 NPU IP)가 한 장을 처리하는 시간이 어디에 쓰이는지 재고 그림으로 보인다.
분석을 하나씩 절로 더해 간다. 지금은 ResNet50에서 load, store, compute가 겹치는 정도(§2), systolic array GEMM의 구조(§3), RTL load / store(§4), layer 사이를 SAVTA 배치 그대로 두기(§5)가 있다.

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
| 1장 시간 / fps / GOPS | 9.98 ms / 100.2 / 819.5 (8.178 GOP) |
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

## 2. ResNet50: load, store, compute가 겹치는 정도 (2026-12-24)

### 2.1 결과

묶음(conv0, layer1 – 4, fc)별로 run 시간을 더해 그린 것(간략판)과 run 하나하나를 그린 것:

![ResNet50 한 장의 시간 선, 묶음별 합](figs/savta_10_resnet50_timeline_groups.svg)

![ResNet50 한 장의 시간 선](figs/savta_09_resnet50_timeline.svg)

![ResNet50 한 장: 구간별 load, store, compute](figs/savta_08_resnet50_overlap.svg)

| 항목 | 값 |
|---|---|
| compute | 7.39 ms |
| load + store | 7.31 ms (5.04 + 2.27) |
| 겹치지 않고 차례로 했다면 | 14.70 ms |
| 지금 (run 55개가 일한 시간) | 9.47 ms (차례로 할 때보다 36 % 짧다) |
| compute 밖으로 드러난 시간 | 2.08 ms (9.47 − 7.39) |
| 겹쳐서 가려진 시간 | 5.23 ms (7.31 − 2.08) |
| 가려진 비율 | 72 % (5.23 / 7.31) |
| run 사이 겹침까지 넣으면 (§2.3) | 5.45 ms (5.23 + 0.22), 75 % |
| 한 장 | 9.98 ms = 9.47 − run 사이 겹침 0.22 + CPU 기다림 0.19 + run 사이 틈 0.54 |
| 겹치지 않고 차례로 했다면 한 장 | 15.43 ms = 14.70 + 0.19 + 0.54 (지금이 35 % 짧다) |

9.47 ms는 run 55개를 하나씩 쟀을 때 SAVTA가 일한 시간의 합이다(run 안에서 load, store, compute가 겹친 채로). run별 기록으로 나오는 값이라
겹침을 셈하는 바탕이지만, 한 장 시간은 아니다. 그림의 첫 상자는 한 장 9.98 ms를 쓴다.

시간 선 그림에서 run(간략판은 묶음) 안의 위치는 재지 못해 load는 처음, compute는 가운데, store는 끝에 그렸다. 실제로는 tile마다 셋이
번갈아 돌아서, load와 store는 그림에 보이는 것보다 많이 겹친다(잰 값 1.17 ms, §2.3).

- **load, store 시간의 72 %가 compute와 겹쳐 전체 시간에 드러나지 않는다.**
- **남은 2.08 ms가 겹침을 더 늘려 줄일 수 있는 최대다.** 대부분 layer4와 fc에 있다. 거기는 load가 compute보다 길다.
- 72 %에는 load와 store가 서로 겹친 몫도 들어 있다. 둘을 한 덩어리로 보면(같이 돌 때 6.14 ms) 그중 66 %가 compute에 가려진다.
- **compute 7.39 = GEMM 7.20 (97 %) + ALU 0.02 + 기타 0.17 ms.**

compute 시간에 대한 비율 (그림 아래 둘째 줄 상자):

| 비율 | 값 | 뜻 |
|---|---|---|
| compute / 한 장 시간 | 74 % (7.39 / 9.98) | 한 장 가운데 compute가 일하는 몫.<br>100 %면 compute가 쉬지 않는다: 한 장 = compute 시간 |
| load / compute | 68 % (5.04 / 7.39) | 100 % 아래면 load를 모두 compute 뒤에 가릴 수 있다 |
| store / compute | 31 % (2.27 / 7.39) | 위와 같다 |
| store와 load의 겹침 / store | 61 % (1.39 / 2.27) | store 가운데 load와 같이 돈 몫: run 안 1.17 + run 사이 0.22 ms (§2.3) |

- **MAC 수(DSP 수)와 clock이 같으면 compute 시간은 같다. 한 장 시간의 차이는 첫째 비율에서 난다.** load, store를 compute와 잘 겹칠수록,
  그리고 CPU 기다림과 run 사이 틈이 작을수록 100 %에 가까워진다. DPU S는 이 값을 내놓지 않아 직접 견줄 수는 없다.
- **남은 26 % (2.59 ms)가 줄일 수 있는 최대다**: 드러난 load / store 2.08 − run 사이 겹침 0.22 + CPU 기다림 0.19 + run 사이 틈 0.54 ms.
- load와 store는 합쳐도 compute의 99 % (7.31 / 7.39)이고 서로 다른 블록이라, 전체로 보면 다 가릴 수 있는 크기다.
  묶음별로는 다르다: layer4는 load / compute가 141 % (1.96 / 1.39), fc는 177 % (0.23 / 0.13)라서 다 가릴 수 없다.
  layer1 – 3은 45 – 53 %로 여유가 있다. 그래서 줄일 곳은 layer4의 load(weight)다.

### 2.2 구간별 값

| 구간 | run 수 | 지금<br>ms | load<br>ms | store<br>ms | compute<br>ms | 셋의 합<br>ms | 겹친 시간<br>ms | 가려진 비율<br>% |
|---|---|---|---|---|---|---|---|---|
| conv0 + max pool | 1 | 0.52 | ≤ 0.17 | 0.17 | 0.43 | 0.76 | ≤ 0.24 | – |
| layer1 | 10 | 1.63 | 0.55 | 0.77 | 1.17 | 2.49 | 0.86 | 65 |
| layer2 | 13 | 1.96 | 0.80 | 0.51 | 1.76 | 3.07 | 1.11 | 85 |
| layer3 | 19 | 2.92 | 1.34 | 0.43 | 2.52 | 4.28 | 1.37 | 77 |
| layer4 | 10 | 2.17 | 1.96 | 0.35 | 1.39 | 3.70 | 1.53 | 66 |
| avg pool + fc | 2 | 0.28 | 0.23 | 0.04 | 0.13 | 0.40 | 0.12 | 45 |
| 합 | 55 | 9.47 | 5.04 | 2.27 | 7.39 | 14.70 | 5.23 | 72 |

- 겹친 시간 = 셋의 합 − 지금. 가려진 비율 = 겹친 시간 / (load + store).
- **layer3까지는 compute가, layer4와 fc는 load가 시간을 정한다.** layer4는 weight가 커서 load 1.96 ms가 compute 1.39 ms보다 길다.
- layer1에는 store가 긴 run이 넷 있다(1 × 1 conv의 출력 784 KB).
- **conv0의 load는 위쪽 한계다.** conv0의 store는 max pool을 같이 하는데, 이 store는 줄이면 보드가 멈춰서 측정 스위치가 건드리지 않는다. 그래서 "load만" run에 store가 남는다.

compute의 내역과 load의 내역이다.

| 구간 | compute<br>ms | GEMM<br>ms | ALU<br>ms | 기타<br>ms | 입력 LOAD만<br>ms | weight LOAD만<br>ms |
|---|---|---|---|---|---|---|
| conv0 + max pool | 0.43 | 0.41 | 0 | 0.02 | – | – |
| layer1 | 1.17 | 1.16 | 0 | 0.01 | 0.51 | 0.10 |
| layer2 | 1.76 | 1.75 | 0 | 0.01 | 0.65 | 0.21 |
| layer3 | 2.52 | 2.48 | 0 | 0.04 | 0.64 | 0.81 |
| layer4 | 1.39 | 1.37 | 0 | 0.02 | 0.73 | 1.57 |
| avg pool + fc | 0.13 | 0.03 | 0.02 | 0.08 | 0.04 | 0.23 |
| 합 | 7.39 | 7.20 | 0.02 | 0.17 | – | – |

- GEMM = 하드웨어가 한 GEMM step 수 / 579.41 MHz. 한 장에 4,145,536 step(기본 동작), conv0를 run 하나로 하면 조금 다르다.
- ALU는 avg pool의 6,400 step뿐이다. 0.02 ms는 403 MHz로 나눈 계산값이고 따로 재지 않았다.
- 기타는 compute만 남긴 run에서 GEMM을 뺀 나머지다(uop과 bias LOAD, 명령 사이의 틈). fc 쪽 0.08 ms는 나눠 보지 않았다.
- **ResNet50에 ALU가 거의 없는 것은 그 일을 다른 블록이 하기 때문이다.** requantize와 bias는 GEMM이, 잔차 add와 max pool은 store(`store_dma.v`)가 한다.
- 입력과 weight LOAD는 load 블록 하나가 차례로 하므로 서로 겹치지 않는다. 두 열의 합이 load 열보다 조금 큰 것은 run의 뼈대(1 element로 줄인 명령)가 양쪽에 다 들어 있어서다.

### 2.3 한 장 9.98 ms와 9.47 ms

| 항목 | 시간<br>ms | 어떻게 얻었나 |
|---|---|---|
| run 55개가 일한 시간 | 9.47 | run 시간의 합 9.88 − run마다 7.5 µs |
| run 사이 겹침 | −0.22 | 잰 값: 앞 run의 마지막 store가 다음 run의 load와 겹침 (아래 표) |
| CPU 기다림 | 0.19 | 잰 값(`EVTA_TRACE`): SAVTA가 명령을 다 끝내고 다음 명령을 기다림 |
| run 사이 틈 | 0.54 | 뺀 값: 9.98 − (9.47 − 0.22) − 0.19 |
| 한 장 | 9.98 | `run_prof.sh`, 25장 |

- **CPU 기다림 0.19 ms**: 두 장 사이에 0.08 ms, 그 밖에는 run을 넘길 때 3 – 16 µs씩 약 20번이다.
- **run 사이 틈 0.54 ms는 직접 잰 값이 아니다.** run을 넘기는 틈, 끝 확인, conv0가 CPU의 입력 묶기를 기다리는 시간이 섞여 있다. run마다 평균 9.8 µs다.
- CPU가 실제로 일하는 시간은 더 길다. 나머지는 SAVTA가 도는 동안 함께 한다. 기록에서 CPU는 한 장에 5.8 ms를 끝 확인으로 기다리고, 2.0 ms를 fetch가 앞 run을 읽기를 기다리고, 1.9 ms를 SAVTA와 함께 일한다(6장 묶음의 평균).
- 기본 동작에서 conv0는 run 4개이고, CPU가 다음 줄의 입력을 묶는 동안 기다린다. 그 run들을 따로 재면 합이 1.04 ms다(입력을 미리 묶으면 0.52 ms).
- 입력을 미리 묶는 방식(`EVTA_INPUT_STREAM=0`)은 한 장 10.72 ms로 기본 동작보다 느리다. CPU의 묶기가 run과 겹치지 않기 때문이다.

#### load와 store 사이의 겹침

| 겹침 | 시간<br>ms | store 2.27 ms에 대한 비율<br>% | 어떻게 얻었나 |
|---|---|---|---|
| run 안: 한 run의 load와 store | 1.17 | 52 | load 5.04 + store 2.27 − 둘을 같이 돌린 6.14 (§2.4의 LS) |
| run 사이: 앞 run의 마지막 store와 다음 run의 weight load | 0.22 | 10 | 한 장 시간, `EVTA_RUN_TAIL=0` 10.20 − 기본 9.98 |
| 두 장 사이: 마지막 store와 다음 장의 load | 약 0 | 0 | 마지막 run(fc)의 store는 1,000 byte다 |

- **run 사이 겹침 0.22 ms는 §2.1의 9.47 ms와 72 %에 들어 있지 않다.** run별 기록(`EVTA_REPLAY_LOG=2`)을 켜면 run을 이어 붙이는 동작(`EVTA_CHAIN`)과
  run 사이 겹침(`EVTA_RUN_TAIL`)이 꺼지기 때문이다. 9.47 ms는 run마다 store가 끝나기를 기다린 값이다.
- 그래서 9.98 − 9.47 − 0.19 = 0.32 ms는 순수한 틈이 아니라 **틈 0.54 ms에서 run 사이 겹침으로 번 0.22 ms를 뺀 값**이다. 위 표와 그림은 둘을 나눠 적었다.
- 그림에서는 store 막대의 진한 끝이 run 사이 겹침이다. run마다 얼마인지는 재지 않아 고르게(평균 4.1 µs) 나눠 그렸고, 그만큼 run을 짧게 그렸다.
- 한 장 시간(25장, 두 번씩): 기본 9.98 / 10.07, `EVTA_RUN_TAIL=0` 10.20 / 10.20, `EVTA_CHAIN=0` 10.62 / 10.62 ms.
  run을 이어 붙이는 동작 전체(끝 확인과 다음 run의 fetch를 앞 run의 끝과 겹침 + run 사이 겹침)가 0.64 ms를 줄인다.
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
| `vtalib-zcu102-systolic/lib/zcu102/pynq_driver.cc` `EvtaTrace` | `EVTA_TRACE=<파일>`: run을 시작한 시각과 끝을 확인한 시각을 메모리에 적었다가 끝날 때 쓴다.<br>변수가 없으면 동작이 같다(한 장 9.98 ms 그대로). 켜면 한 장 +0.055 ms |
| `vtabundles_xcmpl/trace_gaps.py` | 그 기록에서 SAVTA가 CPU를 기다린 시간(끝 확인 → 다음 시작)을 더한다 |
| `docs/figs/src/make_evta_runtime_figs.py` 8, 9, 10 | 세 그림(10은 9를 묶음별로 더한 것). run별 값은 스크립트 안의 `RN50_RUNS`(`overlap_summary.py -l`의 출력) |

### 2.7 그림을 읽을 때 주의할 점

- **막대 길이는 잰 값이고 위치는 재지 못했다.** 시간 선에서 run 안의 load는 처음, store는 끝, compute는 가운데에 그렸다.
- **run 사이 틈은 모든 run 앞에 같은 길이(9.8 µs)로 나눠 그렸다.** 합 0.54 ms만 안다. conv0가 CPU의 입력 묶기를 기다리는 몫이 들어 있어 실제로는 conv0 쪽에 더 몰려 있을 수 있다.
- CPU 기다림의 작은 조각(약 20번)도 어느 run 앞인지 가려 보지 않고 고르게 나눠 그렸다.
- 막대 그림의 세 막대는 모두 왼쪽 끝에서 시작한다. 길이만 뜻이 있다.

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
| 지금 Resnet50Tv 한 장: 차례로 → 겹쳐서 (ms) | 15.43 | 9.98 | −35 % | 보드, 지금 기본판 (§2) |

- 위 세 줄은 RTL로 바꿀 때의 값이고, ping-pong buffer와 token은 그 뒤에 들어갔다. 마지막 줄이 그 모두를 합친 지금의 값이다(load, store의 75 %가 가려진다).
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

### 5.3 시간이 어디에 쓰였나 (그림 아래 오른쪽)

| | 한 장<br>ms | SAVTA가 일한 몫<br>% | 나머지 |
|---|---|---|---|
| 앞서: Resnet18, 이 방법을 넣기 전 (CPU 1 core) | 148.9 | 22 | transpose 44 %, CPU의 더하기 / pool / relu 25 %, 그 밖 9 % |
| 지금: ResNet50 (CPU 1 core) | 9.98 | 93 | SAVTA가 CPU를 기다림 0.19 ms, run 사이 틈 0.54 ms |

- 앞의 값은 [evta_runtime_compare.md](evta_runtime_compare.md) §1.2의 호출별 시간이다(SAVTA conv 32.2, transpose 66.1, 더하기 16.1, pool 12.8, relu 8.6 ms). 뒤의 값은 §2.3이다.
- **두 줄은 모델과 판이 다르다.** 견주는 것은 몫(%)이다. ResNet50에서 이 방법만 끄고 잰 값은 없다.
- 넣을 때 얻은 것(Resnet18, [resnet18_optimization.md](resnet18_optimization.md)): 배치 그대로 73.6 → 56.4 ms, residual 합치기 90.9 → 67.1 ms.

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
