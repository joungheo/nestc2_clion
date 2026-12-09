# 32 × 32 GEMM: 입력 블록 짝(K2), 출력 블록 짝(O2), DSP 패킹(2b)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

EVTA 1개의 16 × 16 GEMM(256 MAC / GEMM 클럭)을 32 × 16(K2), 32 × 32(2b)로 키운 기록이다. 두 클럭 GEMM(B 판, 밖 403 / GEMM 580 MHz)
위에 쌓았다. 두 클럭 구조와 B 판까지는 [evta_gemm_2clk.md](evta_gemm_2clk.md), 코드와 리뷰 메모는 [evta_gemm_2clk_code_review.md](evta_gemm_2clk_code_review.md) §12에 있다.
이 문서는 원래 [evta_gemm_2clk.md](evta_gemm_2clk.md) §10.5, §10.8–10.10이었다(2026-12-06 ~ 08). 시간 순 기록을 구조 / 시험 / 빌드 / 보드 순서로 다시 묶었다.

## 목표와 지금 결과

- **무엇:** 한 step이 입력 32채널 × 출력 32채널(1,024 MAC / GEMM 클럭)이다. K2의 16 × 16 배열 둘에서 DSP 하나에 weight 둘(커널 k, k + 1)을 넣어, DSP는 K2와 같은 512개다. acc / out은 두 반쪽(주소 bit 11)이고, weight −128은 load DMA가 −127로 바꾼다.
- **지금:** 2b 판(`..._403mhz_g580_bn_k2_o2pkh_rq.bin`, 밖 / GEMM 403.07 / 579.41 MHz)이 single 기본(`SYS_BIN`)이다. 7개 모델 모두 K2 판보다 빠르다(Resnet18 10.86 → 8.97 ms, −17 %; Resnet50Tv 27.87 → 21.82 ms, −22 %; MobileNetV2Tf 7.39 → 7.17 ms, −3 %; vtalib §5 포함).
- **정확도:** Resnet18 / Resnet50 / VGG16은 출력이 K2와 같다. −128 weight가 있는 넷(MobileNetV2 / Tf, DeiT, Resnet50Tv)은 10,000장 top-1이 ±0.2 %p 안에서 바뀐다.
- **multi4에는 넣지 않는다.** K2 / 2b EVTA 하나가 DSP 589개인데, 이 보드의 고장 난 row Y219 아래에 DSP 1,044개, 위에 1,440개뿐이다(2 + 2개도, 1 + 3개도 넘친다).

## 0. 한눈에: 판과 단계

| 판(기호) | 구조 | 클럭<br>밖 / GEMM<br>MHz | 클럭당 MAC<br>(밖 클럭, GEMM 2배로 셈) | Resnet18<br>1장 ms | 상태 |
|---|---|---|---|---|---|
| B | 16 × 16, 두 클럭 | 403.1 / 579.4 | 512 | 16.53 | 이전 기본([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.1) |
| K2 363 | 32 × 16(배열 둘) | 363.4 / 522.2 | 1,024 | 11.80 | 시험판(보관) |
| K2 bn | 32 × 16, ring 좁힘(`G2ABN`) | 403.1 / 579.4 | 1,024 | 10.86 | 이전 single 기본, 태그 `hw-single-k2bn-261207` |
| 2a | 32 × 32, 배열 넷 | – | – | – | 시뮬레이션만(DSP 1,024개, row Y219 아래에 들어가지 않음) |
| 2b 348 / 364 | 32 × 32, DSP 패킹, 소프트웨어 weight clip | 348.4 / 500.8,<br>363.9 / 523.2 | 2,048 | 12.14 / 9.88 | 시험판(364만 보관) |
| 2b 396 | + 하드웨어 clip, 580 MHz용 RTL(tready 버그) | 396.2 / 569.6 | 2,048 | 10.16 | 시험판(지움) |
| **2b** | + tready 고침 | **403.1 / 579.4** | **2,048** | **8.97** | **single 기본**, 태그 `hw-single-o2pkh-261208` |
| 2b + DW2 | + depthwise 블록 둘 / step(창 장치 둘) | 373.3 / 536.6 | 2,048 | 9.44 | 시험판(보관), §6 |

- 단계: §1 추정 → §2 K2 → §3 O2 설계와 2a → §4 2b → §5 vtalib → §6 DW2 → §7 reset 한 step. 기호 K2 / 2b는 이 문서와 모델 문서([resnet18_optimization.md](resnet18_optimization.md) §5.2, [mobilenetv2_optimization.md](mobilenetv2_optimization.md) §7, [deit_optimization.md](deit_optimization.md) §8)에서 같은 뜻이다.

## 1. 생각과 추정 (2026-12-06 / 07)

- **추정 도구:** `vtalib-zcu102-systolic/tests/gemm32_est.py`. 16 × 16 판의 `EVTA_REPLAY_DUMP`에서 conv마다 32 × 32 블록(입력 32채널 × 출력 32채널, 1,024 MAC/clk)의 GEMM cycle을 세고 run 시간에 바꿔 넣는다.
  - 어느 기록이 어느 conv 모양인지는 `EVTA_SCHED_LOG=2`(이번에 넣음: `schedOverride`가 호출마다 `EVTA_SCHED_CALL H,W,C,KN,KH,s:vt,th,tw`를 stderr에)로 맞춘다.
  - GEMM이 밖 시간과 다 겹친다고 보는 낙관적인 상한이다.
- **DSP 한 개에 두 곱(패킹):** 27-bit A 포트에 두 값을 2^19 간격으로 넣고 같은 B를 곱한다.
  - 입력 둘을 묶으려면 둘이 같은 weight를 곱해야 한다. 그러니 옆 픽셀이나 batch 2개만 된다(= p2c2의 p2, [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §10).
  - weight(출력 채널) 둘을 묶으면 같은 입력을 곱하므로 어느 두 채널이든 된다. `w[o]`와 `w[o+1]`도 되지만, `w[o]`와 `w[o+16]`이면 16채널 layout을 그대로 두고 한 step에 블록 둘을 낸다. p2c2의 c2, `EVTA_ACC_KMOD`를 다시 쓴다.
  - −128을 빼는 제한(−127까지)은 A 포트에 들어가는 쪽에만 필요하다. weight면 compile 때 하므로 공짜다. 입력이면 실행 때 비교기 하나(0 cycle)다. p2c2에서 잰 정확도 변화는 0 – +0.11 %p였다.
  - 32단 cascade는 DSP 열 길이 때문에 16 + 16으로 끊어야 한다. 16단 p2c2는 끊을 필요가 없다.
- **순서(2026-12-07):** 한 축씩 늘려 각각을 잰다.
  - 0단계: 추정(아래 표).
  - 1단계: 32 × 16(입력 블록 둘씩, DSP 패킹 없이, single B). 결과 byte가 지금과 같다. int32 덧셈은 넘침까지 결합법칙이 성립해 acc + (위 + 아래) = acc + 위 + 아래이기 때문이다.
  - 2단계: 그 위에 출력 쌍(o, o + 16)을 DSP 패킹으로 넣어 32 × 32. 그 뒤 multi4 / 2클럭과 합친다.
- **0단계 추정(2026-12-07):** `gemm32_est.py`에 `32x16`(입력 블록 쌍만, 512 MAC/clk)을 더했다.
  - 원자료: B 판(GEMM 579.41 MHz)의 `EVTA_REPLAY_DUMP`, PC `build/g32/cur`, vt 1 capture `build/g32/vt1`.
  - 값은 EVTA run 시간의 합(1장, CPU 시간 빼고)이다. GEMM 시간만 바꾸고 밖(LOAD / STORE / ALU)과 다 겹친다고 본 낙관적 상한이다.
  - `F32` 17은 weight를 한 cycle에 두 줄씩 채우는 경우, 33은 한 줄씩이다.

| 모델 | 16 × 16 지금<br>256 MAC/clk<br>ms | 32 × 16<br>512 MAC/clk<br>ms | 16 × 32<br>512 MAC/clk<br>ms | 32 × 32<br>1,024 MAC/clk<br>ms | B 1장 전체<br>ms | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| Resnet18 | 15.19 | 9.01 / 9.50<br>(−41 %) | 8.66 / 9.15<br>(−43 %) | 5.71 / 5.95<br>(−62 %) | 16.53 | 58.16 → 55.67<br>(−2.49) |
| Resnet50Tv | 37.85 | 23.72 / 24.14<br>(−37 %) | 22.91 / 23.32<br>(−39 %) | 16.07 / 16.28<br>(−58 %) | 41.34 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 3.12 | 2.27 / 2.43<br>(−27 %) | 2.24 / 2.40<br>(−28 %) | 1.92 / 1.92<br>(−38 %) | 4.54 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | 7.29 | 6.28 / 6.28<br>(−14 %) | 5.48 / 5.50<br>(−25 %) | 4.97 / 4.99<br>(−32 %) | 8.40 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 11.64 | 7.61 / 7.63<br>(−35 %) | 7.28 / 7.30<br>(−37 %) | 5.28 / 5.29<br>(−55 %) | 75.5 | 62.41 → 60.50<br>(−1.91) |

- 칸 = `F32` 17 / 33, 괄호는 17일 때 줄어든 비율이다. 32 × 32는 B(버퍼 2배, vt 2를 픽셀로 나눔)의 값이고, A(지금 버퍼)는 MobileNetV2Tf 5.25, DeiT 4.66 ms다.
- top-1: 32 × 16은 출력 byte가 같아 지금 값 그대로다. 출력 쌍(16 × 32, 32 × 32)은 weight −127 제한으로 조금 바뀔 수 있다(p2c2 x 제한 때 0 – +0.11 %p).
- **읽은 것:**
  - Resnet / DeiT / VGG16은 32 × 16과 16 × 32가 거의 같다(차이 1–2 %p). 둘 다 2배 중 1.5–1.7배 쪽만 얻고 나머지는 밖 시간이다.
  - MobileNetV2Tf는 32 × 16이 약하다(−14 %). depthwise는 K가 없고, 1 × 1 projection / expansion conv의 입력 채널이 작아(16–96, 블록 1–6개) 홀수 블록이 많다. 16 × 32(−25 %)가 낫다.
  - weight 채우기(17 / 33)는 VGG16 말고는 거의 상관없다. VGG16은 tile이 작아 run이 짧다.
  - 32 × 32에서도 밖 시간이 남는다. Resnet50Tv는 16.07 ms 중 GEMM이 약 8 ms뿐이다. [evta_gemm_2clk.md](evta_gemm_2clk.md) §10.3처럼 그 다음은 LOAD / STORE다.

## 2. 32 × 16 GEMM (K2)

### 2.1 구조

- **무엇:** 한 step에 입력 32채널 × 출력 16채널(512 MAC)을 계산한다. DSP 패킹은 쓰지 않는다. 16 × 16 배열 둘이 입력 블록 짝(c, c + 1)을 하나씩 맡고, 두 행을 더해 acc에 넣는다.
  - int32 덧셈은 넘침까지 결합법칙이 성립한다. 그래서 결과 byte가 16 × 16 두 step과 같다.
- **inp entry 32채널(256 bit):** inp를 128 bit 반쪽 둘로 만들고, 같은 주소의 두 반쪽을 한 번에 읽는다.
  - LOAD는 반쪽 하나씩 쓴다. inp sram index의 bit 15(`VTA_INP_HI_BIT`)가 1이면 위 반쪽이다.
  - DRAM layout(N{C/16}HW16)과 컴파일러는 그대로다. 나중에 layout을 32로 바꾸면 LOAD 한 번으로 entry를 채운다.
  - inp BRAM이 2배가 된다(64 → 128 KB, single 16 → 32 BRAM36).
- **uop:** bit 61 = `kp`(짝 step), bit 35–45 = `wgt2`(두 번째 블록의 weight). `src`는 하나라 두 반쪽이 같은 주소다.
  - `sa_uexp`가 명령의 wgt 오프셋을 `wgt2`에도 더한다. HLS compute는 바뀌지 않는다(uop를 그대로 전달한다).
- **RTL(`K2` 파라미터, 기본 0 = 지금 그대로):**
  - `sa_ctrl`: run은 (wgt, wgt2) 쌍이다. weight 채우기는 같은 주소 체인으로 bank j를 g + j(wgt), g + j + 1(wgt2)에 읽는다. wgt 메모리는 그대로다. 첫 latch는 1 cycle 늦다(17 → 18).
  - `gemm_sa`: 두 번째 `sa_array`(go 1 cycle 늦게), 짝이 아닌 step은 x = 0, 두 행을 레지스터 한 단에서 더한다(21 bit, tag + 1 cycle). DSP는 EVTA마다 256개 더 쓴다.
  - `gemm_2clka` / `gemm_2clk_bd`: `K2`를 넘긴다. inp 메모리를 wrapper 안에 두고, load가 `ld_inp`로 쓴다(clk_s 쓰기, clk_f 읽기, 지연 2).
  - single tree Makefile `K2=1`(이름 `_k2`, `GEMM=2clka DMA=2` 필요), `vivado.tcl` `CONFIG.K2`, inp_mem 대신 `ld_inp` 연결.
- **vtalib(`vtalib-zcu102-systolic`):**
  - `VTAUopPushK2`(보드 / 시뮬레이터), `evtaK2()`(`/tmp/evta_bitstream`에 `_k2`, `EVTA_K2=0|1`; 시뮬레이터는 `EVTA_K2=1`).
  - `conv_kernel`: 입력 블록을 둘씩 묶는다. c는 아래 반쪽, c + 1은 위 반쪽에 LOAD한다.
  - weight 배치:
    - `wgtAll`, 짝수 `wgtQ`(1 × 1)면 다음 entry를 쓴다(`wgt_pair_` 1).
    - 그 밖은 짝마다 [kernel][c, c + 1][KH × KW]로 LOAD한다(`wgt_pair_` KH × KW). 두 배가 된 weight가 thread 몫에 들어가고, residual add가 있으면 identity entry 아래에 있어야 짝을 짓는다.
  - 홀수 마지막 블록과 depthwise / pool conv는 짝을 짓지 않는다.
  - 시뮬레이터: inp 위 반쪽(`inp_hi_`), 짝 step의 덧셈. 시뮬레이터 `Push`가 uop의 남는 bit를 0으로 두지 않던 것도 고쳤다(보드판은 2026-12-02부터 0).

### 2.2 시험

- **시험:**
  - `rtl/tb/run_gemm_sa_k2.sh`: gemm_sa K2를 bench 안의 모델과 비교한다(짝 / 혼자 run, reset 명령, 짧은 run, 빈 cycle 0 / 20 / 50 %). 7 seed 모두 PASS(첫 판의 `src2` 설계로 10 seed, 256 bit entry로 다시 7 seed).
  - `rtl/tb/run_gemm_2clka.sh` `K2=1`: 두 클럭 다리와 한 클럭 참조를 비교한다(random uop의 bit 61 / 35–45가 `kp` / `wgt2`).
  - `vtalib-zcu102-systolic/tests/run_k2_test.sh`: 시뮬레이터 conv 11개(입력 블록 2–32, 1 × 1 / 3 × 3, stride 1 / 2, vt 1 / 2, 홀수 블록)를 `EVTA_K2=0`과 `1`로 돌려 출력 hash가 모두 같다(짝 step 95,600개).
  - `run_gemm_2clka.sh` `K2=1` seed 1–3 PASS, `K2=0` seed 1–2 PASS(회귀).

### 2.3 빌드

- **빌드(2026-12-07):** B의 옵션에 `K2=1`(`make bin SYSTOLIC=1 ALUMUL=1 DWU=1 DMA=2 LOAD2P=1 GEMM=2clka FREQ=403 GFREQ=580 ACCLAT=9 K2=1 IMPL_STRATEGY=Performance_ExplorePostRoutePhysOpt`).
  - 403 / 580 MHz는 못 맞췄다: GEMM 클럭 −0.168 ns(2,762 endpoint), EVTA 클럭 −0.028 ns.
  - 실패 endpoint를 묶으면 request ring 읽기(`qrb` → `x`) 390, 두 배열의 weight PISO load 258, uop FIFO 167, 새 inp 메모리의 BRAM cascade 181, sa_rmw 차선 경로들이다.
  - `g2a_retime.tcl`(single도 되게 고침, `bit`)로 두 클럭을 같은 비로 내렸다: **363.4 / 522.2 MHz**, WNS +0.222 / +0.001 ns, WHS +0.007 ns.
  - 자원: DSP 589(B +256), BRAM 287(+16), LUT 54.2k, FF 71.1k.
  - bitstream `..._sa_amul_dw_2clka9_dma2_w2_363mhz_g522_k2_rq.bin`, 보관 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_363MHz_g522_261207/`.
- **403 / 580으로 다시 빌드(2026-12-07 오후, ②):** 363 / 522 빌드의 실패 경로(GEMM 클럭 끝점 기준)를 고쳤다.

| 실패 경로 묶음 | 363 / 522 빌드를 403 / 580에서<br>끝점 수 | 고친 것 | 다시 빌드<br>끝점 수 |
|---|---|---|---|
| request ring 읽기 `qrb` → `x` | 390 | `G2ABN=1`([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.7, single tree Makefile / `vivado.tcl`에도 넣음, 이름 `_bn`) | 12 |
| PISO load `gcr` → `piso.sr`(배열 둘) | 258 | `sa_array.v` `gcr`에 `max_fanout 16`(합성이 복제) | 0 |
| inp BRAM cascade `im` → `im` | 181 | `gen_gemm_2clk_bd.py` `im0` / `im1`에 `cascade_height 1` | 0 |
| `sa_dw` 곱(LUT 8 × 8) | 50 | 곱을 2단으로, delay line 한 칸 짧게(지연 그대로) | 다음 빌드에서 0 |

  - 첫 빌드(위 세 가지): EVTA +0.015, GEMM −0.042 ns(104: `sa_dw` 46, uop 확장기 → `sa_ctrl` FIFO 16 …). 배선 뒤 `phys_opt_design -directive AggressiveExplore` 한 번으로 0.000이 됐다(`build/arch_k2bn_po/`, 보드 시험만 하고 보관하지 않음).
  - 둘째 빌드(+ `sa_dw`, `BUILD_TAG=dwp`): 빌드만으로 EVTA 403.07 +0.030, GEMM 579.41 0.000, HP +0.109 ns, WHS +0.010. LUT 53.5k, FF 71.5k, DSP 589, BRAM 287.
  - 시험: `run_gemm_2clka.sh` K2=1, `run_g2sys.sh` ASYNC=1 BN=1, `run_gemm_sa_k2.sh` PASS; `sa_dw`는 `gen_dw_vectors.py` + `run_xsim.sh` 3 seed PASS.
  - bitstream `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_rq.bin`(이름에서 `_dwp` 뺌), 보관 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_403MHz_g580_261207/`. **single 기본 `SYS_BIN`(12-07 오후부터).**
  - 보드: 7개 모델 conv dump 1,267개가 B와 같다. 1장 ms(B / k2 363 / 이 판, 번갈아 2번): Resnet18 16.54 / 11.81 / **10.86**, Resnet50 42.14 / 30.57 / **28.50**, Resnet50Tv 41.34 / 29.84 / **27.85**, VGG16 4.54 / 4.29 / **4.17**, MobileNetV2 8.36 / 7.78 / **7.39**, MobileNetV2Tf 8.38 / 7.80 / **7.37**, DeiT 75.47 / 72.02 / **71.51**([evta_perf_latest.md](evta_perf_latest.md) §0에 op/clk, fps, top-1 표).
  - 클럭 비(10 %)만큼 줄지 않는 것(Resnet18 −8 %)은 GEMM 밖(LOAD / STORE, CPU) 몫이다.
- 다음: 2단계 32 × 32(§3).

### 2.4 보드 결과

- **보드(2026-12-07):**
  - 실행 파일 `_pcsysk2`(PC `build_pcsysk2`, 이 vtalib)를 썼다.
  - 7개 모델 conv dump 1,267개가 B(`_pcsyssch`)와 byte까지 같다(`k2cmp.sh`). 그래서 top-1은 그대로다.
  - 1장 시간은 `perfk.sh`로 쟀다(2번 번갈아 평균, 25장). `짝 끔`은 같은 판에서 `EVTA_K2=0`이다. 같은 클럭에서 32 × 16만의 효과다.

| 모델 | op/clk<br>MAC | B 403 / 580<br>ms | k2 363 / 522<br>짝 끔 ms | k2 363 / 522<br>짝 켬 ms | 짝 효과 | B 대비 | fps | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|---|
| Resnet18 | 256 / 512 | 16.54 | 18.10 | **11.80** | −34.8 % | −28.7 % | 84.7 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 256 / 512 | 42.14 | 45.92 | **30.56** | −33.5 % | −27.5 % | 32.7 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 256 / 512 | 41.34 | 45.02 | **29.83** | −33.7 % | −27.8 % | 33.5 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 256 / 512 | 4.53 | 4.95 | **4.29** | −13.2 % | −5.3 % | 233.1 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 256 / 512 | 8.37 | 8.91 | **7.78** | −12.7 % | −7.0 % | 128.5 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 256 / 512 | 8.39 | 8.93 | **7.79** | −12.7 % | −7.1 % | 128.4 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 256 / 512 | 75.65 | 76.49 | **72.04** | −5.8 % | −4.8 % | 13.9 | 62.41 → 60.50<br>(−1.91) |

- op/clk 256 / 512: 짝이 아닌 step / 짝 step. DeiT는 B처럼 ALU 확장이 없어 CPU 몫이 크다.
- 0단계 추정(§1)과 맞다. Resnet18은 EVTA run 15.19 → 9.01 ms(−6.18) 추정이었고, 짝 끔 → 켬 실측이 18.10 → 11.80 ms(−6.30)다.
- **k2 판에서 schedule 다시 찾기(2026-12-07, ③):** `sched_search.py`로 5개 모델(Resnet18, Resnet50 / Tv, MobileNetV2Tf, VGG16)의 모든 conv 모양을 k2 판(363 / 522, 짝 켬, `_pcsysTK` = PC `build_pc_systimedK`)에서 찾았다. 22분 걸렸다.
  - 가장 빠른 후보와 지금 값(B에서 찾은 `VTASchedules.h`)의 차이가 모양마다 0.04 ms 이하, conv 문장 합으로 0.3 % 이하다(Resnet18 10.400 → 10.374, Resnet50Tv 26.878 → 26.804, MobileNetV2Tf 6.624 → 6.617, VGG16 2.851 → 2.847, Resnet50 27.500 → 27.415 ms).
  - 흔들림 안이라 바꾸지 않는다. 짝 짓기는 tile 모양이 아니라 입력 블록을 둘씩 묶을 뿐이라, 가장 좋은 tile이 B와 같다.
  - 기록: 보드 `/home/xilinx/JO/sched/gK/`(`run_ksched.sh`, `run.log`, 모델별 dir; 171 MB).

## 3. 32 × 32 GEMM 설계 (O2)와 2a

- **무엇:** 한 step에 입력 32채널 × 출력 32채널(1,024 MAC/clk)을 계산한다. 32 × 16(`K2`)에 출력 블록 쌍(커널 k, k + 1)을 더한 것이다.
- **두 단계로 나눈다:**
  - 2a: 16 × 16 배열 4개, DSP 패킹 없음. 이것이 32 × 32다. 결과가 지금과 byte까지 같아 dump 비교로 검증된다.
  - 2b: 배열 안만 DSP 패킹(DSP 하나에 weight 둘, §1)으로 바꾼다. weight −127 제한이 bundle에 들어가 출력이 조금 바뀐다. multi4에 넣으려면 이것이 필요하다.
- **2a의 DSP:** single은 지금 589 / 2,520이다. 배열 2개(+512)를 더하면 약 1,100(44 %)이라 들어간다.
- **원칙: K2의 inp처럼 entry를 32채널로 넓히고, 위 / 아래 반쪽을 위치로 고정한다.** 그러면 결과 행을 bank에 바꿔 넣는 mux가 없다.
  - inp: K2 그대로(256 bit entry, 반쪽 = 입력 블록 c / c + 1).
  - wgt: 커널 k의 16 × 16 entry(c, c + 1)는 아래 반쪽, 커널 k + 1의 것은 같은 offset의 위 반쪽(+ 1,024 = bit 10)이다. 채우기는 bank j를 g + j .. g + j + 3에 wgt, wgt2, wgt ^ H, wgt2 ^ H로 읽어 위 배열 둘(k), 아래 배열 둘(k + 1)에 넣는다.
  - acc / out: entry 32채널(1,024 bit) = 반쪽 둘(각 2,048 × 512 bit). 위 반쪽 = 커널 k, 아래 반쪽 = 커널 k + 1. 주소 bit 11(`VTA_ACC_HI_BIT`)이 반쪽을 고른다.
  - 행 합: 위 두 배열 → `sa_rmw` 0(acc 아래 반쪽), 아래 두 배열 → `sa_rmw` 1(위 반쪽). 배선이 고정이다.

| 부분 | 지금 (`K2`) | 2a (`K2` + `O2`) |
|---|---|---|
| 배열 | 2개: (c, k), (c + 1, k) | 4개: 위 둘 + (c, k + 1), (c + 1, k + 1) |
| wgt 메모리 | 그대로 | 그대로(커널 k + 1은 위 반쪽, bit 10) |
| weight 채우기 | bank j를 g + j, g + j + 1, 첫 latch 18 cycle | g + j .. g + j + 3(wgt, wgt2, ^ H), 첫 latch 20 cycle |
| 행 합 | 2행 → 1행 | 2행 → 1행이 둘, 각자 `sa_rmw`로 |
| acc / out | BD 메모리 하나(4,096 × 512 bit) | 반쪽 둘(bit 11), RTL 안(K2의 inp처럼) |
| `sa_rmw` | 하나 | 반쪽마다 하나, 같은 주소(bit 11 뺀 것) |
| uop | bit 61 `kp`, 35–45 `wgt2` | + bit 60 `op`(출력 짝) |
| HLS compute, load, store | acc / out을 한 메모리로 봄 | 그대로(평평한 주소, bit 11로 반쪽) |

- **짝 짓기(K2와 O2 모두):** 하드웨어로는 "entry가 32채널"이라는 뜻일 뿐이다. vtalib가 짝을 짓는 이유는 DRAM layout N{C/16}HW16에서 블록 c와 c + 1이 떨어져 있기 때문이다.
  - 입력: 한 entry의 두 반쪽을 LOAD 두 번(아래 / 위)으로 채운다. 출력: 커널 k + 1의 tile은 acc / out 위 반쪽의 같은 offset이고, STORE는 지금처럼 커널마다 따로 한다.
  - 블록 수가 홀수면 마지막 블록은 혼자다(MobileNetV2 144채널 = 9블록 등). uop의 `kp` / `op`가 0이면 그쪽 배열은 쉰다(x = 0, 행을 쓰지 않음).
  - layout을 N{C/32}HW32로 바꾸면 LOAD / STORE 한 번이 되지만 CPU 연산, transpose, depthwise가 모두 16 블록 layout이라 지금은 하지 않는다.
- **짝이 아닌 출력(`op` = 0: depthwise, 홀수 마지막 커널, fc, matmul, pool, identity GEMM):** 위 / 아래 배열 쌍에 같은 weight(wgt, wgt2)를 넣어 두 반쪽에 같은 행이 가고, dst bit 11의 반쪽만 쓴다. 고르는 것은 채우기 주소와 쓰기 enable뿐이고 결과 행에는 mux가 없다.
  - depthwise는 나중에 (c, k) = (k, k), (k + 1, k + 1)만 대각 weight로 두면 블록 둘을 한 step에 할 수 있다(교차 배열 weight 0).
- **bias reset:** 커널 k의 bias는 아래 반쪽, k + 1의 bias는 위 반쪽의 같은 offset에 LOAD한다. `sa_rmw`마다 자기 반쪽에서 읽으므로 복사(`biasRep`)가 필요 없다.
- **명령:** GEMM insn은 바꾸지 않는다. 짝 표시는 uop bit 60(빈 bit 46–60 중 하나)이라 HLS IP도 K2처럼 그대로다.
- **vtalib (`evtaO2`, 이름 `_o2`):**
  - `conv_kernel`: thread의 커널을 둘씩 묶어 k는 acc 아래 반쪽, k + 1은 위 반쪽의 같은 offset에 둔다. 한 반쪽에 커널 `nFilterinLoop` / 2개가 들어간다.
  - weight LOAD: 짝수 커널의 행은 아래 반쪽, 홀수 커널의 행은 같은 offset + 1,024에(LOAD 둘, DRAM stride 2배).
  - 시뮬레이터가 같은 규칙으로 계산해 PC에서 `run_k2_test.sh`처럼 비교한다.
- **처음 안(버림):** acc를 entry % 2로 나누고 `EVTA_ACC_KMOD=2`(커널 간격 KS 홀수)로 k / k + 1을 다른 bank에 두는 안이었다. 어느 행이 bank 0인지 dst에 따라 바뀌어 512 bit × 2의 2:1 mux와 insn 필드(`ks`, `wks`)가 필요했다. 반쪽을 위치로 고정하면 셋 다 없어진다.
- **구현(2026-12-07, RTL 파라미터 `O2`, 기본 0 = 지금 그대로; `K2`가 필요):**
  - weight는 처음 안의 "4 entry 연속" 대신 acc처럼 반쪽으로 둔다. vtalib의 conv는 wgt [0, 1024), acc [0, 2048)만 쓰므로 커널 k + 1은 같은 offset의 위 반쪽(wgt + 1024 = bit 10, acc + 2048 = bit 11)이다. 하드웨어는 `wgt ^ H`로 읽어 주소 필드가 필요 없다.
  - `sa_uexp`: uop bit 60(`op`)을 step 맨 위에 싣는다.
  - `sa_ctrl`: run = (wgt, wgt2, op). 채우기 4 cycle: wgt, wgt2, op면 wgt ^ H, wgt2 ^ H, 아니면 wgt, wgt2를 한 번 더(짝이 아닌 step은 두 배열 쌍이 같은 행을 내고 dst bit 11의 반쪽만 쓴다). 첫 latch 20 cycle. tag에 `op`.
  - `gemm_sa`: 배열 3 / 4(go 2 / 3 cycle 늦게), 아래 행 합(dw 행도 같은 mux로), 반쪽마다 `sa_rmw`(주소는 bit 11을 뺀 것; 유효 = op 또는 dst bit 11이 그 반쪽). bias row는 자기 반쪽에서 src를 읽는다. done / token은 두 `sa_rmw`의 OR.
  - `gemm_2clka`: 반쪽 1의 acc A / B, out port. HLS 접근은 주소 bit 11로 반쪽을 고르고, 읽기 응답만 2 cycle 늦은 bit 11로 512 bit 2:1(GEMM 클럭, BRAM 출력 register와 `r` 사이).
  - `gemm_2clk_bd`(`gen_gemm_2clk_bd.py`): acc 반쪽 2 × 2,048 × 512 bit, out 반쪽 2 × 2,048 × 128 bit를 안에 둔다. store는 `st_out`(clk, 지연 2, 2 cycle 늦은 bit 11로 128 bit 2:1)으로 읽는다.
  - Makefile `O2=1`(이름 `_o2`, `K2=1` 필요), `vivado.tcl`: acc_mem / out_mem을 만들지 않고 store를 `st_out`에 연결, store `RD_LAT 2`.
  - vtalib(`vtalib-zcu102-systolic`): `VTAUopPushO2`, `evtaO2()`(`_o2`, `EVTA_O2=0|1`; 시뮬레이터 `EVTA_O2=1`), `conv_kernel`의 `o2`: 커널 f를 반쪽 f % 2의 slot f / 2에 둔다(acc tile, bias, weight, residual은 짝수 커널 tile 다음 홀수 커널 tile). GEMM은 nF / 2 짝을 op step으로, 홀수 마지막 커널은 따로. reset / bias reset / ALU / epilogue는 반쪽마다, STORE는 커널마다(burst는 반쪽마다 하나). depthwise, 붙인 pool, 곱셈 더하기(`madd`)는 아직 O2를 쓰지 않는다. `nFilterinLoop`는 지금과 같다(반쪽마다 자리가 남으므로 2배로 늘리는 것은 다음).
  - 시뮬레이터: op step은 두 반쪽을 계산한다(`VTA_UOP_O2`, `VTA_ACC_HALF`, `VTA_WGT_HALF`). bias reset GEMM은 시뮬레이터에 없어 보드에서만 확인된다.
- **시험 순서:** `tb_gemm_sa_k2`를 O2로 넓힘 → `tb_gemm_2clka` / `tb_g2sys`(반쪽, bias) → vtalib 시뮬레이터 비교 → 빌드 → 보드 dump 비교.
- **얼마나:** 0단계 추정(§1, B 판 기준)으로 Resnet18 EVTA run 9.01 ms(32 × 16) → 5.71 ms(32 × 32)다. 32 × 16의 실측이 추정과 맞았으므로(−6.30 / −6.18 ms) 약 −3 ms를 상한으로 본다.
- **걱정:** 배열 4개가 580 MHz를 지킬지(weight PISO fan-out, 행 합). acc가 BD에서 RTL로 들어오며 HLS 쪽 읽기 port가 반쪽 둘을 고르는 mux(512 bit 2:1)가 하나 생긴다. 이것은 HLS 클럭(403 MHz) 쪽이다.

### 3.1 시험

- **시험(2026-12-07):**
  - `rtl/tb/run_gemm_sa_o2.sh`: gemm_sa K2 + O2를 bench 안의 모델과 비교(짝 / 혼자 출력, kp, reset, bias reset의 src 반쪽, 빈 cycle 0 / 20 / 50 %). seed 8개 PASS(op 0 %, 100 % 포함).
  - `vtalib-zcu102-systolic/tests/run_o2_test.sh`: conv 11개를 `EVTA_K2` 0 / 1 × `EVTA_O2` 0 / 1로 돌려 출력 hash가 넷 다 같다(op step 44,100개). `run_epi_test.sh`를 `EVTA_O2=1 EVTA_K2=1`로: epilogue 66가지 × 4 방식 모두 0 differ.
  - `run_gemm_2clka.sh K2=1 O2=1`, `run_g2sys.sh ASYNC=1 BN=1 K2=1 O2=1`(store port `st_out`으로 out 전체도 읽어 비교): 결과는 아래 빌드와 함께 적는다.

## 4. 2b: DSP 하나에 weight 둘 (`PK`)

### 4.1 구조와 weight −128

- **왜 2a를 보드에 못 올렸나:** 2a(16 × 16 배열 4개) 빌드는 배치에서 실패했다. 배열 DSP 1,024개(16개씩 세로 cascade)가 필요한데 Y219 아래 pblock에는 828개뿐이다. 2a는 시뮬레이션으로만 검증하고(§3) 2b로 간다.
- **무엇:** K2의 16 × 16 배열 두 개를 11-28 packing 실험 배열(`sa_array_pk`, `sa_pe_pk`)로 바꾼다. DSP 하나의 A port(27 bit)에 커널 k와 k + 1의 weight를 2^19 간격으로 넣고, 같은 x를 곱해 곱 둘을 얻는다.
  - 열 아래에서 두 lane을 나눈다: 아래 = P[18:0], 위 = P[38:19] + P[18]. 아래 lane은 acc 아래 반쪽, 위 lane은 위 반쪽으로 간다.
  - 배열 DSP는 512개로 K2 판과 같다. acc / out 반쪽, `op` bit, 두 클럭 다리, BD wrapper, vtalib 배치는 O2(2a) 그대로다.
- **weight 채우기(`sa_array_pk` `SPLIT`):** `sa_ctrl` O2는 bank j를 g + j에 wgt(커널 k), g + j + 2에 wgt ^ H(커널 k + 1)로 읽는다.
  - 배열은 아래 lane을 g + j에 잡아 두고(`stg`), 위 lane을 한 번 register에 받은 뒤(`hr`) g + j + 3에 둘을 합쳐 PISO에 넣는다. 채우기가 g + 3부터 sa_array와 같아 첫 latch는 21 cycle이다(`sa_ctrl` `PK` +1).
  - 짝이 아닌 step은 두 lane에 같은 weight가 들어가 2a와 같은 행이 나온다.
  - 열 아래 lane 분리로 행이 1 cycle 늦어(tag `TD` + `PK`), dw 행도 1 cycle 늦춰 같은 덧셈기에 넣는다.
- **weight −128 제한:** 위 lane의 −128 × 2^19와 음수 아래 lane이 27 bit A를 넘고, 아래 lane에 −128 × −128 16개가 들어오면 19 bit를 넘는다. 그래서 GEMM weight는 −127..127이어야 한다.
  - vtalib(`_o2pk` 판, 또는 `EVTA_WCLIP=1`): 런타임의 wgt LOAD(`cmd_queue.h` `ClipWgt`)가 LOAD 전에 DRAM의 그 영역에서 −128을 −127로 바꾸고 flush한다. 상수 weight는 처음 한 번만 바뀐다.
  - 실행 때 만드는 weight(attention matmul 셋)는 만드는 곳에서 바꾼다(`wclipBuf`). replay는 런타임 LOAD를 지나지 않기 때문이다.
  - 같은 실행 파일을 K2 판에서 `EVTA_WCLIP=1`로 돌리면 2b와 같은 byte가 나와야 한다. 이것이 보드 검증의 기준이다.
  - K2 판, `EVTA_WCLIP=1` 대 끔(7개 모델 conv dump): Resnet18 / Resnet50 / VGG16은 −128 weight가 없어 0 differ다. Resnet50Tv 160 / 212, MobileNetV2 168 / 208, MobileNetV2Tf 192 / 208, DeiT 257 / 295 file이 바뀐다. 정확도는 따로 잰다.
  - 새 vtalib(`_pcsysO`)는 O2 / clip이 꺼진 K2 판에서 기존 `_pcsys`와 7개 모델 dump가 같다.

### 4.2 하드웨어 weight clip과 580 MHz용 RTL

- **weight clip 비용 줄이기(vtalib, 2026-12-08):** `wclipBuf`를 8 byte 단위로(DeiT 장마다 3.4 → 약 0.9 ms). conv가 bundle 상수 weight buffer를 처음 쓸 때 buffer 전체를 한 번에 고치고 표시한다(`wclipConst`, `VTAMarkWgtClipped`). 첫 장 비용(약 29 ms)은 줄지 않았다. 훑기 자체가 아닌 다른 첫 장 처리로 보이며, 아래 하드웨어 clip으로 이 경로 자체를 쓰지 않게 됐다.
- **하드웨어 weight clip(`load_dma` `WCLIP`, 2026-12-08):** load DMA가 wgt SRAM에 쓰는 세 곳(1 포트, 2 포트의 두 lane)에서 beat의 16 byte마다 0x80을 0x81로 쓴다(같은 cycle 안의 비교와 선택). `PK=1`일 때 `vivado.tcl`이 켜고, 이름은 `_o2pkh`다(h: 하드웨어 clip). vtalib는 `_o2pkh` 판에서 소프트웨어 clip을 하지 않는다. 시험: `run_load_dma2p.sh WCLIP=1`(기대값도 clip, 시험 데이터에 0x80 2,814 byte) PASS.
- **580 MHz용 RTL(O2 판에서만 켜짐):**
  - `sa_rmw` `OREG`: out 쪽 shift를 두 단으로, clip은 비교와 선택을 나누고, round 상수를 한 단 일찍 만들어 차선마다 `keep` 사본을 둔다. out 쓰기 / done / token이 2 cycle 늦다(acc 쪽 그대로).
  - `sa_ctrl`: `s_uop_tready`를 레지스터에서(`wp` → tready → `sa_uexp` `od` 경로를 끊음).
  - BD: out 반쪽 BRAM 쓰기 앞에 레지스터 한 단(store는 g2s token 뒤에 읽는다).
  - **tready 버그:** 첫 판은 "한 cycle 전 개수 + 1 < depth"로 판단해 자리가 있어도 막는 cycle이 생겼다. 그래서 GEMM cycle이 24 % 늘었다(`tb_gemm_sa_o2` GAP 0, seed 1: 1,960 → 2,421). 보드에서도 그 판(396 / 570 MHz, 하드웨어 clip, dump는 같음)이 클럭이 9 % 높은데 364 / 523 판보다 빠르지 않았다(Resnet18 10.16 대 9.61 ms; GEMM이 많은 run이 17 % 느림). 이번 cycle의 넣기 / 꺼내기를 반영한 다음 cycle의 정확한 개수로 고쳤다(`f_next`, `q_next`). cycle은 이전 RTL + 2(`OREG` 지연)다.
  - 시험: `run_gemm_sa_o2.sh` PK=1 / 0, `run_gemm_sa_k2.sh`, `run_gemm_2clka.sh K2=1 O2=1 PK=1`, `run_g2sys.sh ... PK=1` 모두 PASS.

### 4.3 vtalib O2 배치

- **vtalib 고침(2026-12-08, `VTABundle.cpp` `conv_kernel`):**
  - ② 짝을 (2i, 2i + 1) 대신 (f, f + nP)로 한다(nP = 반쪽의 커널 수). 커널 f는 반쪽 f / nP, slot f % nP다. 반쪽마다 커널이 DRAM에서 연속이라 bias / weight / STORE가 원래 배치 그대로 연속 행 하나다(사본이 필요 없어 replay relocation과 실행 때 만드는 weight에 문제가 없다). residual은 inp에 f × KS로 O2 없을 때와 같다.
  - ① bias 재사용을 되살렸다. 반쪽 1은 `AccKeep` 종류 2로 따로 기억한다.
  - ③ O2면 thread의 커널 수를 짝수로 한다(nF + 1, 안 되면 nF − 1; `EVTA_O2_EVEN=0` 끔). 반쪽은 nP ≤ nF slot이라 acc / wgt는 늘 들어간다. weight가 들어가는지의 검사(`wgtAll`, `wgtQ`, `k2Fp`, `canUp`)는 반쪽의 행 수 nP로 센다.
  - **③의 버그(보드에서 찾음):** residual add가 있는 conv는 inp에도 thread마다 nF 개의 tile을 둔다. Resnet18 layer1(28 × 28 tile, thread 2)이 nF 1 → 2가 되자 thread 1의 residual이 3,072 + 2 × 784 = 4,640 > 4,096 entry로 넘쳤다(보드 dump 80개 중 72개 틀림). 같은 bundle을 PC 시뮬레이터 vtalib에 붙여 돌리니 재현됐다(배열 밖 쓰기로 `double free`). nF + 1은 (nF + 1) × padT가 inp의 thread 몫에 들어갈 때만 한다. 그 뒤 시뮬레이터 Resnet18 conv dump 40개가 O2 켬 / 끔으로 같다. `tests/k2_conv_test.cc`에 그 모양(56 × 56 × 64, tile 8 × 56, thread 2)을 넣었다.
  - weight clip: `LoadBuffer2D`는 같은 영역(주소, 행, 길이, stride)을 한 번만 훑고, 8 byte씩 −128을 찾는다. 첫 장 비용 약 130 → 30 ms(VGG16 30.2, Resnet18 26.5–27.3 ms, 20장 / 200장에서 같음).

### 4.4 시험

- **시험(2026-12-07):**
  - `rtl/tb/run_gemm_sa_o2.sh` `PK=1`(weight −127..127): seed 3개 + 조건 5가지(짝 0 / 100 %, 빈 cycle 0 / 50 %, bias reset 많이) PASS. `PK=0`(2a), `run_gemm_sa_k2.sh` 회귀 PASS.
  - `rtl/tb/run_gemm_2clka.sh K2=1 O2=1 PK=1`: DUT는 2b, 기준(`gemm_sa` 한 클럭)은 2a로 두고 byte 비교(dw / bias / rq / 짝 / 혼자 무작위): PASS.
  - `rtl/tb/run_g2sys.sh ASYNC=1 BN=1 K2=1 O2=1 PK=1`(생성기 `WCLIP`, `NOBIAS`): seed 3개 PASS.

### 4.5 빌드

- **첫 빌드(403 / 580, `..._403mhz_g580_bn_k2_o2pk`):** 배치는 됐지만 timing을 못 맞췄다: GEMM −0.233 ns(2,734 끝점), EVTA −0.124 ns(593, HLS compute 쪽). LUT 66.2k, FF 87.1k, BRAM 287.

| GEMM 클럭 실패 묶음 | 끝점 | 최악<br>ns | 고친 것(다시 빌드 `t2`) |
|---|---|---|---|
| request ring 읽기 `qrb` → `x` | 201 | −0.214 | (그대로) |
| uop 확장기 출력 `od` → `od` | 80 | −0.237 | (그대로) |
| `sa_dw` 곱 | 70 | −0.233 | 곱을 DSP로(`use_dsp`, 48개, 지연 같음) |
| dw 행 선택(tag → 2 × 320 mux) | 94 | −0.217 | 선택을 2 cycle 일찍 받아 register 둘로 복제, dw 행도 반쪽마다 복사 |
| `sa_rmw` 둘의 round 상수 → 덧셈 | 221 | −0.167 | 합성이 두 반쪽 것을 하나로 합쳐 fan-out 2배: `max_fanout 16` |
| wgt BRAM → pack 덧셈 → PISO | 97 | −0.200 | 위 lane을 register에 받고 한 cycle 뒤 pack(채우기 +1 cycle) |
| 아래 lane 저장 enable(`glr`, `g1`) | 190 | −0.107 | `max_fanout 16` |

- **첫 빌드를 클럭만 낮춰 보드에(`g2a_retime.tcl`):** 배치 / 배선은 그대로 두고 두 클럭을 같은 비로 내렸다.
  - **348.4 / 500.8 MHz**, WNS +0.234 / +0.002 ns, HP 333.0 MHz +0.014 ns, WHS +0.001 ns.
  - 자원: LUT 66.2k, FF 87.1k, DSP 589(K2 판과 같음), BRAM 287. 2a(DSP 약 1,100)보다 DSP가 511개 적다.
  - bitstream `..._sa_amul_dw_2clka9_dma2_w2_348mhz_g501_bn_k2_o2pk_rq.bin`(시험판, 보관하지 않음; `t2`를 기다림).
- **다시 빌드 `t2`(403 / 580, 위 표의 고친 것, `Performance_ExplorePostRoutePhysOpt`): 실패(2026-12-08 01:07).**
  - 배선 중간까지는 WNS −0.142 ns였다. 그러나 row Y219 바로 아래 한 노드(`INT_X53Y218`)에서 HLS compute net 둘이 겹친 채 끝났다(DRC RTSTAT-6, bitstream 없음).
  - 그 겹침을 풀려던 배선이 timing을 무너뜨렸다: EVTA −2.875 ns, GEMM −2.334 ns, HP −0.011 ns.
  - 첫 빌드(같은 RTL에서 위 고침만 없음)는 배선이 끝났으므로, 고침 자체보다 배치의 운으로 본다.
  - 다른 전략 둘로 동시에 다시 빌드했다(01:09 → 02:10).

| 빌드 | 전략 | GEMM 클럭 WNS<br>ns (끝점) | EVTA 클럭 WNS<br>ns (끝점) | HP<br>ns |
|---|---|---|---|---|
| `t2` | `Performance_ExplorePostRoutePhysOpt` | 배선 실패 | 배선 실패 | – |
| `t3` | `Performance_ExtraTimingOpt` | −0.252 (1,819) | −0.008 (13) | +0.409 |
| **`t4`** | `Congestion_SpreadLogic_high` | **−0.167** (1,361) | −0.023 (29) | +0.424 |

- **t4의 남은 GEMM 클럭 경로**(`pkpaths.tcl`): uop FIFO 포인터 → 펼치기 출력(`wp` → `od`) 80, `sa_rmw` requantize 단 `h6` → `o7` 두 반쪽 121, round 상수 → `t5` 약 150, `o7` → out 반쪽 BRAM 약 50, ring `qrb` → `x` 25. 한 곳이 아니라 RMW가 둘이 된 뒤 고르게 퍼져 있다.
  - 배선 뒤 `phys_opt_design`(AggressiveExplore, AlternateFlowWithRetiming, 다시 AggressiveExplore)은 EVTA를 0.000으로 만들었지만 GEMM은 −0.167 그대로였다.
- **t4를 클럭만 낮춰(`g2a_retime.tcl`, MMCM mult 73.25):** **363.9 / 523.2 MHz**, WNS EVTA +0.246 / GEMM 0.000 / HP +0.424 ns, WHS +0.010 ns. 자원 LUT 64.9k, FF 88.5k, BRAM 287, DSP 605(`sa_dw` 곱을 DSP로 옮겨 +16).
  - bitstream `..._sa_amul_dw_2clka9_dma2_w2_364mhz_g523_bn_k2_o2pk_rq.bin`, 보관 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pk_364MHz_g523_261208/`(README, `build_info.txt`에 위 단계).
  - 보드: 7개 모델 conv dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다(0 differ).

| 빌드(403 / 580) | 전략 | GEMM WNS<br>ns | 결과 |
|---|---|---|---|
| t5(tready 버그 판) | `Congestion_SpreadLogic_high` | −0.029 | phys_opt −0.025 → 396.2 / 569.6 MHz로 낮춤(시험판) |
| t6 | `Performance_ExtraTimingOpt` | – | row Y219 근처 배선 충돌로 실패 |
| t7 | `Congestion_SpreadLogic_high` | – | 배선 충돌로 실패 |
| **t8** | `Congestion_SpreadLogic_medium` | −0.002 | **phys_opt로 0.000: 403.07 / 579.41 MHz 그대로** |

- t8: WNS EVTA +0.031, GEMM 0.000, HP +0.180 ns, WHS 0.000 ns. bitstream `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_o2pkh_rq.bin`, 보관 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pkh_403MHz_g580_261208/`.
- timing 위주 전략은 이 보드에서 row Y219 바로 아래 HLS compute net이 겹쳐 세 번 실패했다(t2, t6, t7). 혼잡을 펴는 전략이 맞다.

### 4.6 보드: 시험판들에서 찾은 것

- **보드 검증(2026-12-07):** 실행 파일 `_pcsysO`(PC `build_pcsysO`, 이 vtalib). 기준은 같은 실행 파일을 K2 판(403 / 580)에서 `EVTA_WCLIP=1`로 돌린 dump다(`o2cmp.sh`).
  - **첫 비교는 틀렸다.** Resnet50Tv, MobileNetV2Tf, DeiT의 몇 file이 기준과 달랐고, 한 conv 안에서 한 출력 채널만 틀렸다(MobileNetV2Tf conv 29, 블록 3의 lane 2).
  - **원인: replay가 runtime clip을 지나지 않았다.** 모양이 같은 conv는 첫 conv의 기록(record)을 다른 buffer로 relocate해 다시 쓴다. 그 wgt LOAD는 `LoadBuffer2D`를 거치지 않으므로, 둘째 conv weight의 −128이 그대로 위 lane에 들어갔다. conv 29는 conv 23의 기록을 썼다.
  - **고침(`cmd_queue.h` `RunReplay`):** relocate한 wgt LOAD 영역을 replay 전에 clip한다. DRAM 주소(`phy / elem_bytes + elem_offset`)마다 한 번만 한다(`ClippedWgt`).
  - 고친 뒤 7개 모델 conv dump 1,267개가 기준과 **byte까지 같다.** 같은 2b 판에서 `EVTA_O2=0`(짝 출력 없이 packed 배열만)도 같다. 그래서 packed 배열의 짝이 아닌 step도 맞다.
- **1장 시간(2026-12-07 밤, `perfk.sh`, 25장, 두 판 번갈아 2번 평균):**

| 모델 | op/clk<br>MAC | K2 bn<br>403 / 580 ms | 2b, O2 끔<br>348 / 501 ms | 2b, O2 켬<br>348 / 501 ms | 같은 클럭<br>O2 효과 | fps<br>(2b, O2 켬) | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|
| Resnet18 | 512 / 1,024 | **10.87** | 13.63 | 12.14 | −10.9 % | 82.4 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 512 / 1,024 | **28.55** | 35.09 | 32.69 | −6.8 % | 30.6 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 512 / 1,024 | **27.89** | 34.16 | 31.75 | −7.1 % | 31.5 | 75.54 → 75.50<br>(val 10,000장) |
| VGG16 CIFAR-10 | 512 / 1,024 | **4.12** | 5.91 | 5.82 | −1.5 % | 171.8 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 512 / 1,024 | **7.37** | 8.62 | 9.12 | +5.8 % | 109.6 | 58.71 → 56.27 → 56.08<br>(10,000장) |
| MobileNetV2Tf | 512 / 1,024 | **7.39** | 8.63 | 9.13 | +5.8 % | 109.5 | 68.87 → 68.91<br>(val 10,000장) |
| DeiT-tiny | 512 / 1,024 | **71.49** | 76.07 | 75.76 | −0.4 % | 13.2 | 60.50 → 60.53<br>(10,000장) |

- op/clk: K2 판 / 2b 판의 짝 step. 2b의 짝이 아닌 출력(`op` = 0)은 512 MAC이다.
- top-1: Resnet18 / Resnet50 / VGG16은 −128 weight가 없어 출력이 K2와 같다(값 그대로). 나머지 넷은 2b 판에서 10,000장을 다시 쟀다. 화살표 왼쪽이 K2 판(clip 없음), 오른쪽이 2b 판이다(MobileNetV2 / DeiT ImageNetV2, MobileNetV2Tf / Resnet50Tv ImageNet val 앞 10,000장). 차이는 ±0.2 %p 안으로, 10,000장의 흔들림 수준이다.
- **같은 클럭의 O2 이득이 추정보다 작다.** Resnet18 −1.49 ms로, 0단계 추정(§1, 32 × 16 → 32 × 32에서 약 −3.3 ms)의 절반쯤이다.
- **MobileNetV2 둘은 O2로 오히려 6 % 느리다.** 아직 재지 않았다. 후보는 다음과 같다.
  - weight 채우기가 18 → 21 cycle이라 짧은 weight run이 많은 1 × 1 conv에서 손해다.
  - vtalib 첫 판이 reset, bias LOAD, ALU, 잔차 GEMM, STORE를 반쪽마다 따로 내어 명령 수가 늘었다.
  - `nFilterinLoop`를 그대로 둬서 GEMM만 반이 되고 입력 LOAD와 tile 수는 그대로다.
  - O2 호출은 bias 재사용(`EVTA_BIAS_KEEP`)을 끈다(`accKeepClear`).
- **2b 판은 아직 K2 판보다 느리다.** 클럭이 14 % 낮기 때문이다. O2를 꺼도 Resnet18 13.63 ms로, 클럭 비만이면 12.6 ms여야 한다. 짝이 아닌 step의 채우기(+3 cycle)와 반쪽마다 낸 명령이 그 차이로 보인다.
- **1장 시간(2026-12-08 새벽, `perfk.sh`, 25장, 세 줄 번갈아 2번 평균):**

| 모델 | K2 bn<br>403 / 580 ms | 2b, O2 끔<br>364 / 523 ms | 2b, O2 켬<br>364 / 523 ms | 같은 클럭<br>O2 효과 | fps<br>(2b, O2 켬) | 348 / 501 판<br>O2 켬 ms |
|---|---|---|---|---|---|---|
| Resnet18 | **10.87** | 13.20 | 11.79 | −10.7 % | 84.8 | 12.14 |
| Resnet50 | **28.55** | 34.12 | 31.95 | −6.4 % | 31.3 | 32.69 |
| Resnet50Tv | **27.88** | 33.27 | 31.00 | −6.8 % | 32.3 | 31.75 |
| VGG16 CIFAR-10 | **4.13** | 5.85 | 5.77 | −1.4 % | 173.3 | 5.82 |
| MobileNetV2 | **7.37** | 8.42 | 8.91 | +5.8 % | 112.2 | 9.12 |
| MobileNetV2Tf | **7.39** | 8.44 | 8.94 | +5.9 % | 111.9 | 9.13 |
| DeiT-tiny | **71.52** | 75.75 | 75.48 | −0.4 % | 13.2 | 75.76 |

- op/clk(GEMM 클럭): K2 512, 2b 짝 step 1,024 MAC. top-1은 위 348 / 501 표와 같다(출력 byte가 같은 판).
- 클럭이 4.5 % 올라 2b가 3 % 안팎 빨라졌지만 아직 K2 판보다 느리다.
- **O2를 꺼도 클럭 비보다 느리다.** Resnet18 K2 10.87 ms를 클럭 비(403.07 / 363.94)로 늘리면 12.04 ms인데 2b O2 끔은 13.20 ms(+9.6 %)다. 후보:
  - 짝이 아닌 step의 weight 채우기(K2 18 → 2b 21 cycle).
  - 이름의 `_o2pk`로 켜지는 weight clip: replay마다 relocate 목록을 돌며 hash를 찾는다([evta_gemm_2clk_code_review.md](evta_gemm_2clk_code_review.md) §12.6). K2 판에서 `EVTA_WCLIP=1`로 따로 재면 나뉜다.
- **두 후보를 나눠 잼(2026-12-08):** 같은 실행 파일로 `EVTA_WCLIP` 0 / 1, `EVTA_O2` 0 / 1을 번갈아 쟀다(25장 × 4, 2번 평균, ms).

| 모델 | K2 판<br>clip 끔 | K2 판<br>clip 켬 | 2b O2 끔<br>clip 끔 | 2b O2 켬<br>clip 끔 | 2b O2 켬<br>clip 켬 |
|---|---|---|---|---|---|
| Resnet18 | 10.89 | 12.26 | 11.80 | **10.36** | 11.79 |
| Resnet50Tv | 27.88 | 31.20 | 29.96 | **27.57** | 31.03 |
| VGG16 CIFAR-10 | 4.13 | 5.62 | 4.36 | 4.26 | 5.77 |
| MobileNetV2Tf | 7.40 | 7.99 | 7.85 | 8.31 | 8.94 |
| DeiT-tiny | 71.38 | 75.28 | 71.99 | 71.62 | 75.42 |

  - **"O2를 꺼도 느린" 것은 거의 다 weight clip이었다.** clip을 빼면 2b O2 끔 Resnet18 11.80 ms는 K2를 클럭 비로 늘린 12.04 ms보다 빠르다. 채우기 3 cycle은 보이지 않는다.
  - **clip은 첫 장에 한 번 드는 비용이다(약 130 ms).** K2 판에서 장 수를 20 / 200장으로 바꿔도 clip 켬 / 끔의 전체 시간 차가 VGG16 143.5 / 125.6, Resnet18 128.8 / 131.3 ms로 같다. 첫 장이 weight 전체(VGG16 15 MB)를 캐시를 쓰지 않는 buffer에서 byte씩 훑기 때문이다. `perfk.sh`는 전체 시간 / 장 수라 이것이 장마다 1.3–1.5 ms로 보였다.
  - replay마다 relocation 목록을 도는 부분은 사본마다 한 번으로 고쳤다(`cmd_queue.h` `wclip_done`). dump 1,267개는 그대로 같고 시간은 0.1 ms쯤 줄었다.
  - **그래서 장당 시간은 clip 끔 열이 맞다.** 2b(364 / 523)가 K2(403 / 580)보다 Resnet18(10.36 < 10.89), Resnet50Tv(27.57 < 27.88)에서 이미 빠르다. 첫 장 비용은 64 bit 단위로 훑거나 bundle을 만들 때 weight를 −127로 고치면 없어진다.
- **MobileNetV2의 O2 손해(`EVTA_REPLAY_LOG=2`, `EVTA_REPLAY_DUMP`):** EVTA run 합이 5.54 → 5.77 ms다. GEMM 반복은 12 %만 줄고(depthwise는 O2를 쓰지 않음) 명령이 7,824 → 9,316개다. 느려진 run 일곱 개(+0.27 ms)는 모두 ALU를 쓰지 않는 1 × 1 conv이고, 명령을 비교하면 원인이 셋이다.

| run | O2 | wgt LOAD | acc(bias) LOAD | GEMM | bias reset GEMM | STORE | 시간 차<br>µs |
|---|---|---|---|---|---|---|---|
| 3 | 끔 / 켬 | 112 / 224 | **2 / 224** | 112 / 224 | 112 / 224 | 113 / 225 | +101 |
| 27 | 끔 / 켬 | 2 / 4 | 2 / 16 | 24 / 24 | 8 / 16 | 145 / 145 | +28 |
| 6 | 끔 / 켬 | 1 / 2 | 1 / 28 | 14 / 28 | 14 / 28 | 15 / 29 | +24 |

  1. **bias 재사용이 꺼진다.** O2 호출은 `accKeepClear`로 `EVTA_BIAS_KEEP`을 끈다. 그래서 tile마다 bias를 반쪽 둘에 다시 LOAD한다(run 3: acc LOAD 2 → 224).
  2. **bias / weight LOAD가 작은 행으로 쪼개진다.** 짝수 / 홀수 커널을 DRAM stride 2로 골라 읽어, O2 끔의 한 행(bias `y 1 x 18`, weight `y 1 x 108`, DMA 묶기)이 반쪽마다 행 여럿(bias `y 9 x 1 stride 2`, weight `y 9 x 6 stride 12`)이 된다.
  3. **thread의 커널 수가 홀수면 GEMM이 둘이다.** 짝 GEMM 다음에 남은 커널 하나를 짝 아닌 GEMM으로 따로 낸다(run 3, 6: GEMM 2배). 그 GEMM마다 채우기와 명령 시작이 붙는다.
- **보드(2026-12-08, 고친 `_pcsysO`):** 7개 모델 conv dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다(0 differ). 1장 ms(25장 × 4, 번갈아 2번 평균, 첫 장 포함):

| 모델 | K2 bn<br>403 / 580 | 2b, O2 끔<br>364 / 523 | **2b, O2 켬**<br>364 / 523 | 2b O2 켬<br>clip 끔 | K2 대비 | O2 효과 |
|---|---|---|---|---|---|---|
| Resnet18 | 10.87 | 12.07 | **9.88** | 9.61 | −9.1 % | −18.1 % |
| Resnet50 | 28.54 | 31.24 | **25.58** | 25.04 | −10.4 % | −18.1 % |
| Resnet50Tv | 27.93 | 30.52 | **24.76** | 24.18 | −11.3 % | −18.9 % |
| VGG16 CIFAR-10 | 4.12 | 4.66 | **4.51** | 4.20 | +9.5 % | −3.2 % |
| MobileNetV2 | 7.37 | 7.91 | **7.72** | 7.64 | +4.7 % | −2.4 % |
| MobileNetV2Tf | 7.40 | 7.93 | **7.74** | 7.65 | +4.6 % | −2.4 % |
| DeiT-tiny | 71.38 | 75.17 | **73.99** | 70.55 | +3.7 % | −1.6 % |

  - 2b O2 켬(굵게)이 실제로 쓰는 설정이다(clip 켬). "clip 끔"은 첫 장 clip과 DeiT의 실행 때 weight clip(`wclipBuf`, 장마다 약 3.4 ms)을 뺀 시간이다(−128 weight가 있는 모델은 출력이 틀린 채 잰 시간).
  - **2b가 클럭이 10 % 낮은데도 Resnet 셋은 K2보다 9–11 % 빠르다.** O2가 같은 클럭에서 18 % 줄인다(전에는 7–11 %).
  - MobileNetV2 둘도 O2가 이득이 됐다(+5.8 % → −2.4 %). EVTA run 합 5.52 → 5.33 ms, 명령 9,316 → 8,998개. 다만 클럭이 낮아 K2보다 4.6 % 느리다.
  - VGG16의 차이 대부분은 첫 장 clip(30 ms / 100장)이다. DeiT는 `wclipBuf`(장마다 약 3.4 ms, byte 단위 loop)가 남았다.

### 4.7 보드: 2b 판(403 / 580)

- **보드(2026-12-08 밤):** 7개 모델 conv dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다(0 differ; 소프트웨어 clip 없이 하드웨어 clip). 1장 ms(25장 × 4, 번갈아 2번 평균):

| 모델 | K2 bn<br>403 / 580 | 2b O2 끔<br>403 / 580 | **2b O2 켬**<br>403 / 580 | K2 대비 | fps | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| Resnet18 | 10.86 | 10.88 | **8.98** | −17.3 % | 111.4 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 28.53 | 28.62 | **23.60** | −17.3 % | 42.4 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 27.87 | 27.96 | **22.86** | −18.0 % | 43.7 | 75.54 → 75.50<br>(val 10,000장) |
| VGG16 CIFAR-10 | 4.13 | 4.19 | **4.05** | −1.9 % | 246.9 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 7.39 | 7.41 | **7.25** | −1.9 % | 137.9 | 56.27 → 56.08<br>(10,000장) |
| MobileNetV2Tf | 7.39 | 7.43 | **7.27** | −1.6 % | 137.6 | 68.87 → 68.91<br>(val 10,000장) |
| DeiT-tiny | 71.45 | 71.41 | **70.41** | −1.5 % | 14.2 | 60.50 → 60.53<br>(10,000장) |

- 클럭당 MAC(밖 클럭, GEMM 2배로 셈): K2 1,024, 2b 2,048. peak(실제 GEMM 클럭): K2 593.3, 2b 1,186.6 GOPS.
- top-1: −128 weight가 있는 넷은 K2 판(clip 없음) → 2b 판(10,000장)이다. 나머지 셋은 출력이 K2와 같아 그 값이다.
- **2b가 7개 모델 모두 K2보다 빠르다.** O2를 끄면 K2와 같다(packing과 넓어진 채우기의 손해가 없다). Resnet 셋은 O2가 GEMM step을 거의 반으로 줄여 17–18 % 빠르다. MobileNetV2 / VGG16 / DeiT는 GEMM 밖(depthwise, LOAD / STORE, CPU)이 커서 2 % 안팎이다.

## 5. vtalib: 두 반쪽을 명령 하나로, O2에서 커널 수 2배 (2026-12-09)

- **두 반쪽을 명령 하나로(`EVTA_O2_MERGE`, 기본 켬):** reset, bias reset, 잔차 GEMM, ALU(clip, shift, bias add, relu, 표)의 uop kernel 안에 uop을 반쪽마다 하나씩 둘 넣는다(두 번째는 acc + 2,048, 잔차 GEMM의 inp는 + KS × nP). `VTABundle.cpp` `HalfSpec` / `gHalf`: context가 만들어질 때 반쪽 수와 간격을 가져가고, uop 사본 cache도 그것까지 비교한다. 두 반쪽의 커널 수가 같을 때만 한다.
- **O2에서 커널 수 2배(`EVTA_O2_NF2`, 기본 켬):** acc / wgt 반쪽마다 원래 nF만큼 들어가므로 반쪽 용량의 2배까지 늘린다(커널 블록 수를 나누고, 1 × 1 conv의 반쪽 weight와 잔차 tile이 들어갈 때만). 묶음 수가 줄어 입력 tile을 다시 LOAD하는 횟수가 준다.
- **시험:** 시뮬레이터 `run_o2_test.sh`(K2 / O2 넷 hash 같음), `run_epi_test.sh EVTA_O2=1`(66 × 4 0 differ), Resnet18 bundle 전체 O2 켬 / 끔 dump 40개 같음. 보드: 7개 모델 dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다.
- **1장 ms**(2b 판, 25장 × 4, 다섯 구성 번갈아 2번 평균):

| 모델 | K2 판 | 2b, 이전 vtalib<br>(둘 다 끔) | 반쪽 합치기만 | 커널 수 2배만 | **2b, 둘 다 켬** | 이전 vtalib 대비 | K2 대비 |
|---|---|---|---|---|---|---|---|
| Resnet18 | 10.86 | 8.98 | 8.97 | 8.99 | **8.97** | −0.1 % | −17.4 % |
| Resnet50 | 28.55 | 23.60 | 23.34 | 22.69 | **22.44** | −4.9 % | −21.4 % |
| Resnet50Tv | 27.87 | 22.84 | 22.65 | 22.03 | **21.82** | −4.5 % | −21.7 % |
| VGG16 CIFAR-10 | 4.13 | 4.06 | 4.05 | 4.05 | **4.05** | −0.2 % | −1.9 % |
| MobileNetV2 | 7.37 | 7.24 | 7.23 | 7.16 | **7.15** | −1.2 % | −3.0 % |
| MobileNetV2Tf | 7.48 | 7.26 | 7.26 | 7.19 | **7.17** | −1.2 % | −4.1 % |
| DeiT-tiny | 71.39 | 70.35 | 70.46 | 70.29 | **70.24** | −0.2 % | −1.6 % |

  - 몫은 대부분 커널 수 2배다(Resnet50 −1.16 ms 중 커널 수 2배만 −0.91, 반쪽 합치기만 −0.26). 묶음이 여럿인 conv(Resnet50 / Tv의 깊은 층, MobileNetV2의 1 × 1)에서 입력 재LOAD가 준다. 반쪽 합치기는 −0.01 ~ −0.26 ms로 작다(DeiT +0.11은 흔들림).
  - Resnet18 / VGG16은 묶음이 이미 하나라 그대로다.
- **EVTA run 시간 분해**(2b 판, 둘 다 켬; `EVTA_REPLAY_LOG=2`의 run 시간을 장마다 모두 더함, `EVTA_MEMEXP`로 전송 하나씩 / 전부 빼고, ms):

| 모델 | 1장 | EVTA run 합 | GEMM 하한<br>(step / 579.4 MHz) | ALU 하한<br>(step / 403.1 MHz) | 숨지 못한 전송<br>inp / wgt / STORE | 나머지<br>(명령, run 시작 / 끝, 채우기) | run 밖 |
|---|---|---|---|---|---|---|---|
| Resnet18 | 8.97 | 7.63 | 5.22 | 0.80 | 0.23 / 0.28 / 0.28 | 0.83 | 1.34 |
| Resnet50Tv | 21.82 | 19.20 | 9.88 | 3.10 | 1.89 / 1.11 / 1.52 | 1.82 | 2.62 |
| VGG16 CIFAR-10 | 4.05 | 2.65 | 1.33 | 0.02 | 0.01 / 0.73 / 0.03 | 0.54 | 1.40 |
| MobileNetV2Tf | 7.17 | 6.13 | 2.49 | 0.49 | 0.43 / 0.18 / 0.96 | 1.50 | 1.04 |
| DeiT-tiny | 70.24 | 6.72 | 2.78 | 0 | 0.88 / 0.59 / 1.21 | 1.36 | 63.5 |

  - 전송 몫 = 그 전송을 뺐을 때 줄어든 run 합. 전부 뺀 run 합에서 GEMM / ALU 하한을 뺀 것이 "나머지"다. GEMM과 ALU는 thread 사이에서 겹칠 수 있어 하한의 합은 근사다.
  - **"run 밖" = 1장 − EVTA run 합이다. 대부분 CPU 연산이 아니다.** 문장별 시간 실행 파일(`_pcsystimed`, 25장, 두 번째 장부터 중앙값)로 재면 Resnet50Tv 1장 19.39 ms 가운데 EVTA 호출 밖은 0.19 ms, MobileNetV2Tf 6.31 ms 가운데 0.18 ms다. 1장 칸(`perfk.sh`, 전체 시간 / 장 수)과의 차이(Resnet50Tv 2.4 ms)는 첫 장의 기록(record)과 main의 입력 처리다. `EVTA_CALL_TIME=1`로 보면 Resnet50Tv 호출 하나의 CPU 일(bundle, ReplayBegin, 시작, hook)은 장마다 1.1 ms이고 나머지는 EVTA를 기다리는 시간이다.
  - 처음 이 표를 만들 때 run 종류(replay id)마다 한 번만 더해, 같은 replay를 한 장에 여러 번 쓰는 모델(Resnet50Tv 69 run / 장, DeiT 102)에서 run 합을 작게 셌다(Resnet50Tv 14.83 → 19.20 ms). 그래서 "Resnet50Tv의 EVTA 밖 7 ms"는 계산 실수였다.
  - DeiT의 run 밖 63.5 ms는 실제로 CPU다(2b 판에 ALU 확장 3단계가 없어 layer norm / softmax / GELU가 CPU에서 돈다).
- **읽은 것:**
  - **32 lane ALU의 상한:** ALU를 반으로 줄이면 Resnet18 −0.40, Resnet50Tv −1.55, MobileNetV2Tf −0.25 ms다(1장의 3–7 %).
  - **layout 32(N{C/32}HW32)의 상한:** DMA 행 수가 반이 될 뿐 byte는 같다. 숨지 못한 전송은 대부분 run 끝 STORE와 입력을 기다리는 시간이라, 행 수를 줄여 얻는 몫은 그 일부다(위 전송 합 Resnet50Tv 4.5 ms, MobileNetV2Tf 1.6 ms보다 작음).
  - Resnet50Tv의 남은 시간은 GEMM 하한(9.88 ms)이 반, 나머지는 ALU 3.1, 전송 4.5, 명령 / run 1.8 ms다. MobileNetV2Tf는 GEMM 하한이 2.49 ms(41 %)이고 전송과 명령 / run이 3.0 ms다.
  - DeiT는 run 밖(CPU) 63.5 ms가 거의 전부다.
- **MobileNetV2Tf의 depthwise run**(DWU = depthwise 창 장치; `EVTA_DWU=0`으로 돌려 GEMM step이 바뀌는 run을 depthwise로 골랐다; 1장 ms):

| | run 수 | run 합 | GEMM 하한 | ALU 하한 | 숨지 못한 전송 | 나머지 |
|---|---|---|---|---|---|---|
| depthwise (DWU) | 17 | 2.60 | 1.23 | 0.36 | 0.36 | 0.65 |
| depthwise (DWU 끔, 대각 GEMM) | 17 | 3.96 | 2.51 | 0.36 | 0.40 | 0.69 |
| 그 밖의 conv, fc, pool | 43 | 3.53 | 1.26 | 0.13 | 1.29 | 0.85 |

  - DWU는 가로 3탭을 한 step에 하고 세로 3탭은 acc에 세 번 더한다. 그래서 GEMM step이 대각 GEMM의 반(1,456k → 714k)이다.
  - 3 × 3 9탭을 한 step에 하면 GEMM 하한이 약 1/3(1.23 → 약 0.41 ms)이 된다. 나머지가 그대로면 이득은 많아야 0.8 ms(1장의 11 %)다.
  - depthwise의 ALU(채널별 shift, 0.36 ms)는 GEMM보다 작다.
- 시험한 실행 파일: `_pcsysO`(PC `build_pcsysO`, 이 vtalib). 보드 기록: `/home/xilinx/JO/t17run.log`, `rlog5/`.

## 6. depthwise 채널 블록 둘을 한 step에 (DW2, 2026-12-09)

- **왜:** §5의 MobileNetV2Tf depthwise run(2.60 ms / 장)은 GEMM 하한이 1.23 ms로 가장 크다. 2b의 배열은 출력 32채널인데 창 장치(DWU)는 16채널 블록 하나만 계산했다. 9탭을 한 step에 하는 것(GEMM step 1/3)보다 먼저, 같은 창 장치를 하나 더 두어 블록 둘을 한 step에 하는 것을 해 보았다.
- **결과:** MobileNetV2Tf 7.459 → 7.157 ms(−4.0 %), 하지만 이 판은 373 / 537 MHz에서만 타이밍이 맞아 Resnet 계열이 2b 판(403 / 580)보다 4–5 % 느리다. **single 기본(`SYS_BIN`)은 2b 그대로다.**

### 6.1 구조

- `gemm_sa` 파라미터 `DW2`(Makefile `DW2=1`, `O2=1 DWU=1` 필요, 이름 조각 `_dw2`): 두 번째 `sa_dw`(창 장치)가 inp 위 반쪽(32채널 inp entry의 채널 16–31)과 wgt2를 받는다. go는 두 번째 배열처럼 한 cycle 늦다.
- uop에 O2 bit가 있는 dw step: acc 아래 반쪽(dst)에 inp 아래 × wgt의 창, 위 반쪽(dst + 2,048)에 inp 위 × wgt2의 창을 쓴다. O2 bit가 없는 dw step은 전과 같다(창 하나, dst bit 11의 반쪽).
- 2b(PK)에서는 위 반쪽 dw 행을 고르는 선택 신호를 tag_op 세 cycle 앞에서 레지스터로 만들었다(`sa_ctrl` `tag_op_e3`, 복제, max_fanout 24). PK가 없으면 한 cycle 앞(`tag_op_e`).
- vtalib-systolic(`VTABundle.cpp` `conv_kernel`, `evtaDw2()`: 이름에 `_dw2`, `EVTA_DW2=0|1`):
  - 블록 f와 f + nP를 짝짓는다(nP = 반쪽의 블록 수). f + nP의 inp는 inp 위 반쪽(`VTA_INP_HI_BIT`), weight는 wgt + nP × KH(`wgt_pair_`)에 LOAD한다. uop은 `VTAUopPushDwO2`(O2 bit + wgt2).
  - 블록 수 m은 홀수도 된다. 단계 수는 블록 / m × ceil(m / 2)이고, 홀수면 마지막 블록이 따로 GEMM 하나(짝 없이)로 돈다.
  - 스케줄의 virtual thread 수로 짝을 못 지을 때만 thread 1개로 내린다(`EVTA_DW2_VT1=0`이면 내리지 않음). 보드에서 112 × 112 × 32 층은 2 → 1 thread, m 2로 392 → 358 us였지만, thread 2 m 3으로 짝이 지어지는 96채널 층을 1 thread m 6으로 돌리면 378 → 468 us였다(LOAD가 GEMM과 겹치지 않는다).
  - `EVTA_DW2_LOG=1`은 depthwise conv마다 고른 thread 수, m, 짝 여부를 찍는다.
- bias reset step(약 160k / 장)은 짝짓지 않는다. 2b의 reset은 이미 반쪽 둘에 uop 둘(§5 `gHalf`)이라 step 수가 그대로다(§7).

### 6.2 시험

- RTL: `rtl/tb/run_gemm_sa_o2.sh`에 `DWP=<dw 명령 %>`(bench 모델이 두 창을 계산). `PK=0 / 1` × `GAP=0 / 20 / 50` × seed 5개 모두 PASS(dw step 469–936개, 짝 dw 90–205개).
- vtalib 시뮬레이터: `run_dw_test.sh`(창 모드, 대각, 2b DW2 켬, 2b `EVTA_DW2=0`) 모두 PASS. MobileNetV2Tf bundle 전체 conv dump 208개 DW2 켬 / 끔 0 differ(282, 0.322088).
- 보드(아래 d1 판): 7개 모델 dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다.

### 6.3 빌드

| 판 | 전략 | 배선 뒤 WNS<br>ns | 끝 | 비고 |
|---|---|---|---|---|
| 2b t8(DW2 없음, 비교) | `Congestion_SpreadLogic_medium` | −0.002 | 배선 뒤 phys_opt로 0.000 | 지금 single 기본(§4.5) |
| **d1** | `Congestion_SpreadLogic_medium` | −0.124 | phys_opt −0.123, `g2a_retime.tcl`로 MMCM 75.125: **373.29 / 536.6 MHz** | 보관 |
| d2 | `Congestion_SpreadLogic_high` | – | 배선 실패(`RTSTAT-13 Insufficient Routing`) | 버림 |

- d1 retime 뒤: EVTA +0.117 / GEMM +0.001 / HP +0.102 ns, WHS +0.005 ns 이상.
- 자원(t8 → d1): LUT 64.4k → 65.6k, FF 91.9k → 92.6k, DSP 605 → 653(창 장치 하나 48), BRAM 287 그대로.
- d1의 실패 경로는 클럭마다 300개가 넘고 GEMM(qrb → x, rmw, uexp → ctrl, am0 / am1)과 HLS compute / load에 퍼져 있다. 한 경로가 아니라 배치가 빡빡해진 것이다.
- bitstream `..._sa_amul_dw_2clka9_dma2_w2_373mhz_g537_bn_k2_o2pkh_dw2_rq.bin`, 보관 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pkh_dw2_373MHz_g537_261209/`(README 있음).

### 6.4 보드 결과

같은 d1 판에서 `EVTA_DW2=0 / 1`을 번갈아 3번(1장 ms; 마지막 열은 같은 실행 파일로 잰 2b 판 403 / 580):

| 모델 | DW2 끔<br>373 / 537 | **DW2 켬**<br>373 / 537 | 차이 | 2b 판<br>403 / 580 |
|---|---|---|---|---|
| MobileNetV2Tf | 7.459 | **7.157** | −0.302 (−4.0 %) | 7.197 |
| MobileNetV2 | 7.441 | **7.105** | −0.336 (−4.5 %) | 7.161 |
| Resnet18 | 9.438 | 9.444 | 0 | 8.971 |
| Resnet50 | 23.437 | 23.445 | 0 | 22.434 |
| Resnet50Tv | 22.745 | 22.749 | 0 | 21.791 |
| VGG16 CIFAR-10 | 4.155 | 4.156 | 0 | 4.048 |
| DeiT-tiny | 70.382 | 70.475 | 0 | 70.195 |

- top-1: 출력이 2b 판과 같다(dump 같음). 그래서 §4.7의 값 그대로다.
- MobileNetV2Tf depthwise run 17개(1장): run 합 2,764 → 2,423 us, 전송을 뺀 run 합(`EVTA_MEMEXP=15`) 2,410 → 1,998 us, GEMM step 714k → 476k, ALU step 146k 그대로.
- run별(us, 끔 → 켬): 첫 층(112 × 112 × 32) 392 → 358, 96채널 431 → 378, 144채널 484 → 416, 144채널 stride 2는 짝 없음(14 × 28 tile의 입력이 1,653 entry라 m이 2까지인데 블록 9개가 2로 나뉘지 않음) 207 → 207, 192채널 3개 각 156 → 129, 384채널 7개 각 86 → 73, 576채널 3개 각 128 → 105.
- **읽은 것:**
  - 같은 클럭에서 DW2는 MobileNetV2 두 모델을 4 % 줄이고 다른 모델은 그대로다.
  - 클럭이 7 % 낮아 2b 판(DW2 없음, 403 / 580)과 견주면 MobileNetV2Tf −0.04 ms뿐이고 Resnet 계열은 +4–5 %다. 403 / 580에서 맞추지 않으면 기본으로 쓸 이유가 없다.
  - 남은 dw GEMM step 476k 중 약 160k가 bias reset이다(§7).

## 7. vtalib: reset / bias reset의 두 반쪽을 한 step에 (2026-12-09)

- **왜:** §5의 반쪽 합치기는 reset과 bias reset을 명령 하나로 만들었지만, 명령 안에서 uop을 반쪽마다 하나씩(둘) 냈다. 그래서 GEMM step 수는 그대로였다. DW2 뒤 MobileNetV2Tf depthwise의 GEMM step 476k 중 약 160k가 이 reset이었다(§6.4).
- **하드웨어는 그대로다.** `gemm_sa`는 O2 bit가 있는 uop이면 reset / bias reset도 두 반쪽(acc[dst], acc[dst + 2,048])에 한 step에 쓴다. bias reset은 반쪽마다 자기 반쪽의 src(bias entry)를 읽는다(§3, `tb_gemm_sa_o2`가 이미 시험하던 경우). vtalib이 그 uop을 쓰지 않았을 뿐이다.
- **바꾼 것**(vtalib-systolic):
  - `VTAUopPushResetO2(reset_out, dst, src)`(UopKernel `PushResetO2`): reset(1) / bias reset(2) uop에 O2 bit를 세운다.
  - `HalfSpec.r`: `conv_kernel`이 두 반쪽의 커널 수가 같을 때(o2m) reset / bias reset 묶음(`reset_acc`, `bias_reset_acc`)을 O2 uop 하나로 낸다. `EVTA_O2_RESET=0`이면 전처럼 반쪽마다 uop 하나.
  - 시뮬레이터: bias reset(`VTAGemInsn.bias_reset`, acc[dst] = acc[src])과 O2 reset을 넣었다. 전에는 시뮬레이터에 bias reset이 없어 PC에서 시험할 수 없었다(`reset_reg`가 1 bit라 2가 0이 되었다).
- **시험:** 시뮬레이터 `run_dw_test.sh`(bias reset 끔 / 켬 × O2 reset 끔 / 켬, 15모양 모두 CPU와 같음), `run_o2_test.sh`(bias reset 끔 / 켬, 11 conv hash 같음), MobileNetV2Tf bundle 전체(bias reset + O2 reset 대 둘 다 끔: dump 208개 0 differ, 282). 보드: 2b 판과 DW2 d1 판 모두 7개 모델 dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다.
- **1장 ms**(`EVTA_O2_RESET` 끔 → 켬, 네 구성 번갈아 2번 평균):

| 모델 | 2b 판 403 / 580<br>끔 | **켬** | 차이 | DW2 d1 판 373 / 537<br>끔 | **켬** | 차이 |
|---|---|---|---|---|---|---|
| Resnet18 | 8.973 | **8.933** | −0.4 % | 9.440 | **9.392** | −0.5 % |
| Resnet50 | 22.432 | **21.905** | −2.3 % | 23.433 | **22.886** | −2.3 % |
| Resnet50Tv | 21.794 | **21.276** | −2.4 % | 22.745 | **22.191** | −2.4 % |
| VGG16 CIFAR-10 | 4.048 | **4.048** | 0 | 4.159 | **4.156** | 0 |
| MobileNetV2 | 7.162 | **7.097** | −0.9 % | 7.103 | **6.962** | −2.0 % |
| MobileNetV2Tf | 7.179 | **7.114** | −0.9 % | 7.145 | **6.986** | −2.2 % |
| DeiT-tiny | 70.186 | **70.048** | −0.2 % | 70.353 | **70.148** | −0.3 % |

  - VGG16 2b 끔은 두 번 중 한 번이 4.137로 튀어 1회차 값(4.048)을 적었다.
  - top-1: 출력이 같다(dump 같음).
- **GEMM step**(2b 판, `EVTA_REPLAY_LOG=2`의 run을 모두 더함; 같은 장 수): MobileNetV2Tf −3.0 %, Resnet50Tv −5.7 %, Resnet18 −1.1 %. Resnet50Tv는 장당 약 0.33M step(579.4 MHz에서 0.56 ms)이 줄었고, 잰 시간은 −0.52 ms다.
- **읽은 것:**
  - Resnet50 / Tv가 가장 많이 준다(−0.52 ms). 1 × 1 conv가 많아 tile마다 reset step이 GEMM step에 견주어 크다(입력 블록이 적은 conv에서 reset이 GEMM의 몇 분의 일).
  - MobileNetV2는 DW2 판에서 더 준다(−0.15 ms). DW2가 depthwise를 두 반쪽에 나누어 o2m이 되는 층이 많아진다.
  - 이제 DW2 d1 판의 MobileNetV2Tf(6.986 ms)가 2b 판(7.114 ms)보다 0.13 ms 빠르다. 그래도 Resnet 계열은 d1이 4 % 느리다(클럭).

## 8. 다음

- **DW2를 403 / 580에서:** 다른 빌드 전략이나 RTL 레지스터. 맞으면 2b 대신 기본으로.
- **9탭 한 step:** DW2와 reset 결과(§6, §7)를 보고 정한다(MobileNetV2Tf GEMM 하한 기준 약 −0.3 ms 추정).
- multi4에 K2는 넣지 않는다. K2 EVTA 하나가 DSP 589개인데, row Y219 아래 DSP는 1,044개, 위는 1,440개뿐이다. 2 + 2개(아래 1,178)도, 1 + 3개(위 1,767)도 넘친다(2026-12-07).
