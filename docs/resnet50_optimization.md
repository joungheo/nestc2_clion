# Resnet50 최적화: DPU S와 같은 MAC 수로 DPU S보다 5 % 넘게

<style>table { border-collapse: collapse; } table, th, td { border: 1.5px solid #000 !important; } th, td { padding: 3px 6px; }</style>

ZCU102 위 SAVTA(VTA 계열 int8 NPU)와 NEST-C로 Resnet50 1장을 줄인 과정이다.

**이름.** 우리 NPU IP를 **SAVTA**(Systolic Array VTA)로 부른다(2026-12-20). ETRI가 만든 원본은 그대로 EVTA라고 적는다(처음 판, §2.0). 코드 안의 이름(`EVTA_*` 환경 변수, `-vta-evta-*` 옵션, 파일과 bitstream 이름)은 바꾸지 않았다. 이름을 달리한 이유와 VTA 계열 조사는 [evta_ip_naming.md](evta_ip_naming.md)에 있다.

**SAVTA의 중요한 방법.** 632 → 9.67 ms와 LUT 89 %를 만든 것들이다. 굵은 것이 다른 VTA 계열에서 찾지 못한 것이다(조사의 한계는 [evta_ip_naming.md](evta_ip_naming.md) §4).

하드웨어 (SAVTA)

| 번호 | 방법 | 내용 | 얻은 것 | 절 |
|---|---|---|---|---|
| 1 | systolic GEMM | HLS 곱셈 루프를 weight가 머무는<br>RTL 배열로 | 클럭 400 MHz | [evta_systolic.md](evta_systolic.md) |
| 2 | 쓰면서 requantize | int8로 줄이는 일을 GEMM이 out에 쓸 때 함.<br>bias도 첫 GEMM에 넣음 | ALU 패스 없앰 | [evta_isa_ext.md](evta_isa_ext.md), §5.18 |
| 3 | RTL DMA | load / store를 RTL로,<br>HP 포트 둘로 나눠 읽고 씀 | 전송 시간 | §5.1 |
| 4 | **GEMM만 빠른 클럭에** | 밖 403 MHz, GEMM 580 MHz(비동기).<br>버퍼 BRAM이 클럭 경계 | GEMM 클럭<br>400 → 580 MHz | [evta_gemm_2clk.md](evta_gemm_2clk.md) |
| 5 | **32 × 32 GEMM** | 입력 블록 짝 + DSP 하나에 곱 둘.<br>클럭당 2,048 MAC(DPU B4096과 같음) | 41.3 → 21.3 ms | [evta_gemm_32x32.md](evta_gemm_32x32.md) |
| 6 | **STORE에서 합치기** | residual 더하기와 max pool을<br>store DMA가 DRAM에 쓰면서 함 | 15.1 → 14.2 ms,<br>11.1 → 10.5 ms | §5.13, §5.22 |
| 7 | 자원 줄이기 | weight 버퍼 절반, 얇은 연결,<br>compute / fetch를 RTL로(HLS 블록 없음) | LUT 69.7k → 47.7k,<br>BRAM 303 → 225.5 | §5.37 – 5.39 |

runtime과 컴파일러

| 번호 | 방법 | 내용 | 얻은 것 | 절 |
|---|---|---|---|---|
| 8 | layer 사이를 SAVTA 배치 그대로 | transpose 없이 다음 layer로 넘김.<br>conv + residual + relu + pool을 한 호출로 | Resnet18 (1 core):<br>148.7 → 91.1 ms (배치),<br>→ 67.1 ms (residual),<br>→ 52.5 ms (max pool) | [resnet18_optimization.md](resnet18_optimization.md) |
| 9 | 기록 / 재생 | 첫 호출의 명령을 기록해 두고<br>다음부터는 복사본만 돌림 | Resnet18:<br>37.1 → 34.5 ms | [evta_runtime_aot.md](evta_runtime_aot.md) §5.4 |
| 10 | **token을 앞당겨 겹치기** | 입력 LOAD를 두 블록 앞서 보내기,<br>STORE ping-pong, out 두 page, weight 고리,<br>run 잇기, run 끝 STORE를 다음 run과 겹치기 | 14.2 → 9.8 ms의<br>대부분 | §5.12 – 5.31 |
| 11 | 첫 conv 묶기 | 7 × 7 stride 2를 채널로 접어<br>4 × 1로 돌림 | Resnet18:<br>34.5 → 29.2 ms | [resnet18_optimization.md](resnet18_optimization.md) |
| 12 | conv schedule 탐색 | 모양마다 tile과 thread를<br>보드에서 찾음 | 65.5 → 64.2 ms | [evta_sched_search.md](evta_sched_search.md) |

- 8, 9, 11, 12번과 1, 2번을 합쳐 632 → 62 ms다(§2 – 4). "Resnet18:"로 적은 값은 그 방법을 처음 넣을 때 Resnet18에서 잰 값이다.
- **한 문장으로:** systolic GEMM을 따로 빠른 클럭에 두고, 뒤처리를 STORE에 합치고, token으로 전송과 연산을 겹쳐, 같은 MAC 수의 DPU보다 빠르고(129 %) 작다(LUT 89 %, BRAM 88 %).
- **"얻은 것" 열의 ms**는 Resnet50Tv 1장이고, 단계마다 그때의 판으로 잰 값이다(아래 표와 각 절). 한 방법만의 몫으로 나눈 값이 아니다.

### 방법별 그림

그림이 있는 방법은 1, 4, 5번(systolic GEMM, 32 × 32), 2번(int8로 줄이는 일과 bias를 GEMM 안에서), 3번(RTL DMA), 6번(residual 더하기와 max pool을 store에서), 7번(HLS로 변환한 블록을 모두 RTL로), 8번(layer 사이를 SAVTA 배치 그대로), 9번(명령을 기록해 두고 다시 쓰기), 10번(겹치기), 11번(첫 conv를 채널로 접기), 12번(conv schedule 탐색)이다. 나머지는 그리는 대로 여기에 더한다.

**전체 구조.** 아래 그림은 지금의 SAVTA 하나를 이미지 한 장이 지나가는 차례로 그린 것이다. 굵은 파란 선이 데이터(DRAM → load → buffer → GEMM → buffer → store → DRAM), 보라 선이 명령(fetch가 queue 셋으로 나눔), 초록 선이 token(블록끼리의 기다림 신호)이다. 번호는 위 표의 방법이 사는 자리다. 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §12에 있다.

![SAVTA의 구조: 이미지 한 장이 지나가는 길 (데이터, 명령, token)](figs/savta_20_structure.svg)

**1, 4, 5번: systolic GEMM과 32 × 32.** 칸이 이웃 칸과만 이어져서 array를 키워도 가장 긴 배선이 늘지 않는다. 그래서 16 × 16(DSP 256)과 32 × 32(DSP 512)가 같은 579.41 MHz로 돈다. 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §3에 있다.

![Systolic array GEMM: weight는 칸에 두고 입력을 흘린다](figs/savta_11_systolic_gemm.svg)

**2번: int8로 줄이는 일과 bias를 GEMM 안에서.** 앞서는 GEMM 뒤에 ALU 명령 4개(bias 더하기, 나누기, 아래 자르기, 위 자르기)가 acc의 tile을 네 번 더 훑었다. 지금은 GEMM이 out에 쓰는 값을 그 자리에서 반올림하고 나누고 자르며, bias는 reset이나 첫 GEMM step이 넣는다. tile마다 ALU 명령이 4개에서 0개가 된다. 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §8에 있다.

![int8로 줄이는 일과 bias를 GEMM 안에서: 뒤처리로 buffer를 따로 훑지 않는다](figs/savta_16_requant_bias_in_gemm.svg)

**3번: RTL DMA.** buffer를 둘로 나눠 번갈아 쓰고(ping-pong) load가 데이터를 기다리지 않고 다음 요청을 미리 보내므로, compute가 일하는 동안 다음 데이터가 와 있다. compute가 쉬지 않는다. HP 포트 둘로 나눠 대역도 2배다. 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §4에 있다.

![load / store를 RTL로: compute가 일하는 동안 다음 데이터를 미리 가져온다](figs/savta_12_rtl_dma.svg)

**6번: residual 더하기와 max pool을 store가 DRAM에 쓰면서.** 앞서는 conv의 결과를 만든 뒤에 compute 줄이 일을 더 했다. residual은 load, GEMM 한 번 더, ALU를 거쳤고, max pool은 ALU MAX 명령 5개가 tile을 다섯 번 읽고 썼다. 지금은 store가 결과 byte를 DRAM에 쓰는 길에서 residual을 읽어 더하고, 창마다 가장 큰 값을 고른다. compute 줄은 conv만 한다. 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §9, 회로의 자세한 것은 [evta_store_residual_guide.md](evta_store_residual_guide.md)와 §5.13, §5.22에 있다.

![residual 더하기와 max pool을 store가 DRAM에 쓰면서: GEMM과 ALU가 그 일을 하지 않는다](figs/savta_17_store_residual_pool.svg)

**7번: C++ 코드를 HLS로 변환한 블록을 모두 직접 쓴 RTL (Verilog)로.** SAVTA의 다섯 블록(fetch, load, GEMM, compute, store)은 처음에 모두 C++ 코드를 HLS를 이용해 RTL로 변환한 것이었고 지금은 모두 직접 쓴 RTL (Verilog)이다. 블록마다 얻은 것의 종류가 다르다: GEMM은 클럭(380 → 400 MHz, 뒤에 따로 580 MHz), load / store는 전송 시간(256 B 쓰기 하나 116 → 17.4 clock), compute와 fetch는 자원(LUT 59,354 → 47,731)이다. 서로 다른 판에서 잰 값이라 더하지 않는다. GEMM은 1번, load / store는 3번에서 바꾼 것이고, 7번에서 남은 compute와 fetch를 바꿔 HLS로 변환한 블록이 없어졌다. 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §7이다.

![C++ 코드를 HLS로 변환한 블록을 모두 직접 쓴 RTL (Verilog)로: 블록마다 얻은 것이 다르다](figs/savta_15_hls_to_rtl.svg)

**8번: layer 사이를 SAVTA 배치 그대로.** conv의 결과를 SAVTA 배치 그대로 DRAM에 두고 다음 conv가 그대로 읽는다. residual 더하기, relu, max pool도 conv 호출 하나에 묶는다. layer 사이에 CPU 일이 없어 SAVTA가 쉬지 않는다. 이 방법만 넣었을 때 Resnet18 한 장이 148.7 → 52.5 ms로 줄었다(같은 판, CPU 1 core, 하드웨어 그대로). SAVTA가 계산하는 시간은 그대로이고 CPU가 layer 사이에서 하던 일만 없어졌다. 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §5에 있다.

![layer 사이를 SAVTA 배치 그대로: CPU가 layer 사이에 끼어들지 않는다](figs/savta_13_keep_layout.svg)

**9번: 명령을 기록해 두고 복사본만 돌린다.** 같은 모델은 이미지마다 같은 명령을 낸다. 그래서 conv 호출의 명령과 uop를 첫 호출에서 기록하고, 다음부터는 복사본의 buffer 주소만 고쳐 돌린다. 지금의 기본 판에서 이 기능을 끄면 ResNet50 한 장이 39.1 ms이고, 켜면 10.65 ms, 그 위에 run을 이어 보내면 9.69 ms다(결과는 같다). 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §10에 있다.

![명령을 한 번만 만든다: 첫 호출에서 기록하고, 다음부터는 복사본의 주소만 고쳐 돌린다](figs/savta_18_record_replay.svg)

**10번: token을 앞당겨 겹치기.** load, store, compute를 차례로 했다면 한 장이 15.69 ms인데, 겹쳐서 9.69 ms다(38 % 짧다). load와 store 시간의 78 %가 compute나 서로에게 가려진다. 아래는 conv0, layer1 – 4, fc로 묶은 시간 선이고, run 하나하나의 시간 선과 재는 방법은 [savta_performance_analysis.md](savta_performance_analysis.md) §2에 있다.

![ResNet50 한 장의 시간 선, 묶음별 합](figs/savta_10_resnet50_timeline_groups.svg)

![ResNet50 한 장의 시간 선](figs/savta_09_resnet50_timeline.svg)

**11번: 첫 conv를 채널로 접는다.** GEMM은 한 step에 입력 채널 16개 묶음을 곱하는데 첫 conv의 입력은 색 3개뿐이라, 0으로 채우면 곱셈기의 13/16이 0을 곱한다. 그래서 창의 가로 7칸과 stride 2의 두 줄을 채널로 접어(2 × 7 × 3 = 42 → 48채널) 7 × 7 / stride 2를 4 × 1 / stride 1로 돌린다. 출력 한 칸의 GEMM step이 49 → 12가 되고 출력 byte는 같다. 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §11에 있다.

![첫 conv를 채널로 접는다: 7 × 7 / stride 2를 4 × 1로 바꿔 곱셈기가 0을 곱하지 않게 한다](figs/savta_19_conv0_pack.svg)

**12번: conv schedule 탐색.** conv를 몇 줄 × 몇 칸의 tile로 잘라 SAVTA에 올릴지, buffer를 몇 구획(thread)으로 나눌지는 식으로 정하지 못한다. 그래서 conv 모양마다 후보를 보드에서 재서 고르고, 고른 값을 실제 한 장 시간으로 다시 확인한다. 지금 판에서 다시 찾아 모양 8개를 바꾸니 Resnet50Tv가 9.98 → 9.69 ms다(하드웨어는 그대로, 결과 bytes도 그대로). 설명은 [savta_performance_analysis.md](savta_performance_analysis.md) §6이다.

![conv schedule 탐색: 모양마다 tile과 thread를 보드에서 재서 고른다](figs/savta_14_sched_search.svg)

**지나온 값.** 날짜 순서다.
- **비교의 시작(맨 처음 판 + 첫 conv를 EVTA로):** Resnet50Tv 1장이 **632 ms**(1.58 fps)다. 이 작업 전의 컴파일러 · runtime · ETRI 원본 EVTA에, 첫 conv를 EVTA로 보내는 고침 하나(10-29, 8줄)만 얹은 것이다. 12-17에 처음 commit의 소스로 다시 만들어 쟀다(§2.0).
- **고침 없는 맨 처음 판:** 1,757 ms(0.57 fps)다. 그 3분의 2는 CPU에서 도는 첫 conv라(첫 conv를 EVTA로 보내는 옵션이 없다) EVTA의 성능을 보는 값으로는 맞지 않아 참고로만 적는다.
- **Resnet50을 처음 잰 값:** 160.3 ms(systolic 400 MHz, 1코어, Caffe2 Resnet50)였다. 같은 판으로 Resnet50Tv를 다시 재면 141.8 ms다(§0). Resnet18에서 만든 기능이 이미 들어간 뒤다.
- **소프트웨어(11-05 ~ 11-26):** 62.3 ms가 됐다.
- **하드웨어로 GEMM을 키운 뒤(12-01 ~ 12-10):** **20.4 ms**(Caffe2), DPU와 같은 float 모델인 torchvision Resnet50(`Resnet50TvTest`)은 **19.70 ms**(50.8 fps)다.
- **SAVTA 4개:** **89.2 fps(729 GOPS)**다. 같은 ZCU102의 AMD DPU S(B4096 1개, 79.92 fps, 653.6 GOPS)보다 연산 속도가 11.6 % 많다(같은 MAC 수).
- **SAVTA 1개(12-11 ~ 12, §5.10–5.19):** 겹치기와 하드웨어 몇 가지로 Resnet50Tv **11.10 ms(90.1 fps, 737 GOPS)**가 됐다. SAVTA 1개(2,048 MAC)로도 DPU S보다 fps가 12.7 % 많다. 장끼리 겹치지 않으므로 1장 지연도 DPU S(12.5 ms)보다 짧다.
- **max pool을 STORE에서(12-13, §5.22):** conv0 뒤 pool의 ALU 패스를 STORE DMA로 옮기고 incremental 배치로 클럭도 403 / 580 MHz로 올려 Resnet50Tv **10.45 ms(95.7 fps, 783 GOPS)**, DPU S의 120 %다.
- **STORE 포트의 쓰기 QoS 0(12-15, §5.25):** bitstream은 그대로 두고 HP1의 쓰기 QoS만 0으로 해서 Resnet50Tv **10.32 ms(96.9 fps, 793 GOPS)**, DPU S의 121 %다. STORE lane 둘(`_s2`, §5.26)은 같은 클럭에서 1.8 % 줄지만 클럭이 378 MHz까지만 맞아 아직 기본 판이 아니다.
- **run 끝의 STORE를 다음 run과 겹치기(12-15, §5.27):** vtalib만 고쳐(`EVTA_RUN_TAIL`, 기본 켬) 같은 `_sp` 판에서 Resnet50Tv **10.09 ms(99.1 fps, 811 GOPS)**, DPU S의 124 %다. 하드웨어 자원은 그대로다.
- **conv0 입력 미리 묶기, 0인 탭 건너뛰기, fc 짝 step(12-15, §5.28–5.30):** vtalib만 고쳐 같은 `_sp` 판에서 Resnet50Tv **9.84 ms(101.6 fps, 832 GOPS)**, DPU S의 127 %다. 하드웨어 자원은 그대로다.
- **STORE를 load의 두 HP 포트로(12-16, §5.34):** store가 load의 SmartConnect 입력을 같이 쓰게 해(`_st03j`) HP 포트 3 → 2개, LUT 70,290 → 69,694다. 클럭은 그대로 403 / 580 MHz, Resnet50Tv **9.73 ms(102.8 fps, 841 GOPS)**, DPU S의 129 %다. 클럭과 포트로 더 얻을 것은 거의 없다(§5.35–5.36).
- **DPU와 같은 범위로 재기(12-16, [evta_dpu_compare.md](evta_dpu_compare.md) §6.13):** 위 값들은 미리 만든 int8 입력으로 잰 것이다(지금은 `INPUT_UINT8=0`). DPU 벤치마크처럼 uint8 화소 → int8 변환을 시간에 넣으면(12-17부터 공통 main의 기본) Resnet50Tv **9.88 ms(101.2 fps, 828 GOPS)**, DPU S의 **127 %**다. 목표와의 비교는 이 값으로 한다.
- **weight 버퍼를 반으로(12-18, §5.37):** 자원을 DPU 수준으로 줄이는 첫 판이다(`WCUT=1`, `_wc512`). BRAM 303 → 239개로 DPU B4096(257개) 아래가 됐고, 클럭은 그대로다. Resnet50Tv는 9.88 → **10.08 ms(99.2 fps, 812 GOPS)**, DPU S의 124 %다. 가장 빠른 판은 `_st03j` 그대로다.
- **SmartConnect 대신 얇은 연결(12-18, §5.38):** LUT 69,535 → 59,354개(`_wc512_tcf`). 클럭과 속도는 그대로다.
- **compute와 fetch를 RTL로(12-19, §5.39):** HLS로 만들던 두 블록을 Verilog로 다시 썼다(`_wc512_tcf_cr_fr`). LUT 59,354 → **47,731개**, BRAM 243 → **225.5개**로 둘 다 DPU B4096(53,540 / 257) 아래다. 클럭은 그대로 403 / 580 MHz, Resnet50Tv **9.97 ms(100.3 fps, 820 GOPS)**, DPU S의 **125 %**다. **지금의 single 기본 판이다.** DSP만 593개로 DPU(562)보다 많다.
- **conv schedule을 지금 판에서 다시 찾기(12-26, [savta_performance_analysis.md](savta_performance_analysis.md) §6):** conv 모양마다 tile 크기와 virtual thread 수를 보드에서 재서 다시 골랐다(`VTASchedules.h`의 모양 8개). bitstream은 그대로이고 bundle의 conv 호출 인자가 바뀐다. 자원과 출력 바이트도 그대로다.
  - Resnet50Tv 9.97 → **9.67 ms(103.4 fps, 846 GOPS)**, DPU S의 **129 %**다. **지금의 값이다.**
  - 먼저 모양 7개로 9.75 ms가 됐다. conv 하나만 재서 가장 빠른 값을 모두 넣으면 오히려 10.22 ms로 느려져서(run 하나의 명령 수가 명령 queue 512칸을 넘으면 다음 run을 넘겨주는 것이 늦어진다), 고른 값마다 실제 한 장 시간으로 다시 확인했다.
  - 여덟째는 첫 conv(conv0)의 thread 2다(9.75 → 9.69 ms, 30회로는 9.67 ms). vtalib이 conv와 pool을 한 호출로 할 수 있는지를 pool을 STORE로 옮기기 전의 식으로 따져 thread 2를 받지 못하던 것을 고쳤다(§6.7).
  - 같은 표를 쓰는 다른 모델도 빨라졌다: Resnet18 4.08 → 3.98 ms, ResNet101(TF-slim) 18.58 → 18.40 ms, ResNet152(TF-slim) 26.31 → 25.99 ms.

단계마다 왜 바꿨는지, 어떻게 바꿨는지, 얼마나 줄었는지, 어떻게 검증했는지를 적었다.

## 목표와 지금 결과: 두 목표를 모두 이뤘다

**우리 목표는 두 가지다.** 호환 모델과 속도다. 속도는 DPU S가 600 GOPS를 넘는 모델을 골라, 같은 모델에서 DPU S보다 5 % 넘게 빠른 것이다.
1. **호환 모델 1개 이상.** AMD Model Zoo의 ZCU102 표에서 DPU S가 600 GOPS를 넘는 모델 가운데, 같은 float 모델을 우리 스택에서 돌리는 것이 1개 이상이어야 한다.
   - 표에는 ZCU102 값이 있는 모델이 122개 있고, 그중 52개가 600 GOPS를 넘는다([evta_dpu_compare.md](evta_dpu_compare.md) §2, `docs/ref/performance/DPU_AMD/dpu_3.0_performance_tops_0.6.xlsx`).
   - **호환 모델은 4개다: Resnet18, Resnet50Tv, ResNet101(TF-slim), ResNet152(TF-slim).** 모두 SAVTA 1개 `_st03j`에서 돈다.
   - 그 가운데 DPU S가 600 GOPS를 넘는 표의 모델과 같은 float 모델은 **3개**다: ResNet50(`pt_resnet50_imagenet_224_224_8.2G`), ResNet101(`tf_resnetv1_101`), ResNet152(`tf_resnetv1_152`). ResNet101 / 152는 12-17에 TF-slim checkpoint를 가져와 돌렸다([evta_model_zoo.md](evta_model_zoo.md)).
   - Resnet18(MXNet 모델)은 표에 같은 모델이 없어 DPU S와 견주지 않는다. 표의 MobileNetV2는 163 GOPS라 600 GOPS 아래이고, VGG16 CIFAR-10 / DeiT-tiny도 표에 없다.
2. **속도: 그 모델에서 같은 ZCU102의 DPU S보다 5 % 넘게.** 견주는 모델은 목표 1의 ResNet50 / 101 / 152 세 개다. 셋 모두 넘었다(지금의 기본 판에서 129 / 115 / 120 %, 아래 "모델별 속도" 표). 아래 설명과 첫 표는 ResNet50의 값이다. DPU S는 79.92 fps이고, 그 105 %는 **84.0 fps**(1장 11.90 ms)다. 연산 속도로는 양쪽 모두 1장 연산량을 우리 bundle 값 **8.178 GOP**로 세어 DPU S 653.6 GOPS, 목표 **687 GOPS**다(같은 모델이라 fps의 비와 GOPS의 비가 같다). 지금 SAVTA 1개 **103.4 fps(846 GOPS)**로 **이뤘다**(DPU S의 129 %). DPU의 벤치마크와 같은 범위(uint8 화소 입력 → int8 변환부터 softmax까지)로 잰 값이다.

**DPU S와의 비교는 SAVTA 1개로 한다.** DPU S가 B4096 core 1개이므로 우리도 SAVTA 1개를 놓는다. MAC 수도 2,048로 같다. 견주는 판은 **지금의 기본 판 `_cr_fr`**(compute와 fetch까지 RTL, §5.39)다. LUT와 BRAM이 DPU B4096보다 적고 속도는 129 %다(conv schedule을 다시 찾은 12-26의 값, 그 전 125 %). 가장 빠른 판 `_st03j`(§5.34, 그 전의 schedule로 127 %)는 자원을 줄이기 전의 판으로 옆에 적는다.

**구성.** ZCU102, SAVTA 1개, 32 × 32 GEMM, torchvision ResNet50(`Resnet50TvTest`), 1코어, uint8 화소 입력, 30회 처리량.

| 항목 | DPU S<br>(B4096 1개) | **SAVTA 1개**<br>**지금 기본 `_cr_fr`** | DPU S 대비<br>(%) | (참고) 가장 빠른 판<br>`_st03j`<br>(예전 schedule) |
|---|---|---|---|---|
| MAC 수 | 2,048 | 2,048 | 100 | 2,048 |
| 클럭 밖 / GEMM (MHz) | 281 / 562 | 403.1 / 579.4 | 143 / 103 | 403.1 / 579.4 |
| 처리량 (fps) | 79.92 | **103.4** | **129** | 101.2 |
| 연산 속도 (GOPS) | 653.6 | **846** | **129** | 828 |
| 1장 지연 (ms) | 12.51 | **9.67** | **77**<br>(23 % 짧음) | 9.88 |
| (참고) int8 입력을 미리 만들어 둘 때<br>1장 ms / fps | – | 9.65 / 103.6 | 130 | 9.74 / 102.7 |
| top-1 float → int8 (%) | 76.1 → 76.0 | 76.15 → 75.93 | – | 같음 |
| LUT | 53,540 | **47,731** | **89** | 69,694 |
| BRAM36 | 257 | **225.5** | **88** | 303 |
| DSP | 562 | 593 | 106 | 605 |

- **재는 명령** (보드, `vtabundles_xcmpl`에서; 기본 bitstream이 `_cr_fr`다. 줄 끝의 `... ms per image`가 1장 ms):

```bash
sudo sh -c "hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest"; grep THROUGHPUT hw/Resnet50TvTest/pcsys.log | tail -1                      # uint8 입력: 9.67 ms
sudo sh -c "env INPUT_UINT8=0 hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest"; grep THROUGHPUT hw/Resnet50TvTest/pcsys.log | tail -1   # int8 입력: 9.65 ms
# 가장 빠른 판 _st03j: 12-17에 저장한 실행 파일 set으로 (빌드 없이; evta_hw_versions.md §3.1). 9.88 ms는 12-16 ~ 17에 잰 값이다
sudo /bin/sh -c "BIN=vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin \
    ./run_exe_set.sh exe_261217_best_st03j -n 100 hw/Resnet50TvTest"
```

- **자원:** 배선이 끝난 checkpoint의 보고서다(`scripts/write_bit.tcl`이 쓰는 `<out>.utilization.rpt`, [evta_resource_shrink.md](evta_resource_shrink.md) §11). DPU 값은 PG338 3.4의 B4096 1개다.
- **`_cr_fr`의 값은 conv schedule을 다시 찾은 뒤 12-26에 쟀다**(같은 30회를 세 번: 9.674 / 9.675 / 9.674 ms). 그 전의 schedule로는 9.97 ms였다(12-19에 9.975 / 9.971 / 9.968 ms). `_st03j` 열은 그 전의 schedule로 12-16 ~ 17에 잰 값이고 새 schedule로는 재지 않았다. 출력 byte가 `_st03j`와 같아 정확도는 같은 값이다.
- **재는 범위를 DPU와 맞췄다(12-16, [evta_dpu_compare.md](evta_dpu_compare.md) §6.13, §7).** Vitis AI library의 벤치마크는 그림 읽기와 resize를 시간 밖에 두고, uint8 화소 → int8 입력 변환, DPU 실행, softmax와 top-K를 잰다(소스로 확인). 우리도 uint8 화소를 넣고(`INPUT_UINT8=1`) 실행마다 표로 int8로 바꾸며, 출력의 softmax와 argmax까지 잰다. 출력 byte는 int8 입력과 같다.
- **(참고) 줄:** 이 문서의 다른 표와 단계별 기록은 미리 만든 int8 입력(변환이 시간 밖)으로 잰 값이다. `_cr_fr`에서 9.65 ms이고, uint8 입력은 그보다 0.02 ms 길다(schedule을 다시 찾기 전에는 9.82 ms, 0.15 ms). 단계 사이의 차이를 보는 데는 그대로 쓸 수 있다.
- **연산량:** 같은 모델이므로 DPU S도 우리 bundle 값 8.178 GOP로 셌다(79.92 fps × 8.178 = 653.6 GOPS). 그래서 GOPS와 fps의 비가 같다(103.4 / 79.92 = 129.4 %). AMD 표는 8.2 GOP로 세어 655.3 GOPS로 적는다.
- **지연:** SAVTA 1개는 장끼리 겹치지 않아 1장 지연 = 1 / fps다. 12.51 → 9.67 ms로 23 % 짧다(DPU S의 77 %).
- **BRAM36:** 우리 값은 BRAM18 둘을 BRAM36 하나로 셌다(`_cr_fr`: BRAM36 222개 + BRAM18 7개 = 225.5, `_st03j`: 300 + 6 = 303).
- **SAVTA 4개 판(multi4 `_rqa`, 89.2 fps, 729 GOPS, DPU S의 111 %)도 두 목표를 이뤘다.** 다만 SAVTA 1개가 더 빠르고 자원이 적어 비교의 기준은 SAVTA 1개다. multi4에는 `_rqa` 뒤의 하드웨어(§5.10–5.34)가 없다.

**모델별 속도(SAVTA 1개, 지금 기본 `_cr_fr`, 그림 1장, uint8 입력, 30회).** DPU S와 견줄 수 있는 세 모델이 모두 목표(105 %)를 넘는다.

| 모델 | float 모델 | 연산량<br>(GOP) | DPU S<br>(fps) | DPU S<br>(GOPS) | 목표<br>(fps) | SAVTA 1개<br>(ms) | SAVTA 1개<br>(fps) | SAVTA 1개<br>(GOPS) | DPU S 대비<br>(%) |
|---|---|---|---|---|---|---|---|---|---|
| ResNet50 | torchvision<br>(DPU와 같음) | 8.178 | 79.92 | 653.6 | 84.0 | **9.67** | **103.4** | **846** | **129** |
| ResNet101 | TF-slim<br>(DPU와 같음) | 14.389 | 47.09 | 677.6 | 49.4 | **18.40** | **54.3** | **781** | **115** |
| ResNet152 | TF-slim<br>(DPU와 같음) | 21.813 | 32.01 | 698.2 | 33.6 | **25.99** | **38.5** | **840** | **120** |

- **연산량:** 세 모델 모두 우리 bundle `.cpp`의 conv / fc에서 센 값이고(`fps_gops.py`, MAC 하나를 2로) DPU S에도 같은 값을 썼다. ResNet101 / 152는 그 전에 14.461 / 21.83 GOP로 적었다: 14.461은 conv0를 묶은 커널(4 × 1 × 48)로 세어 0.072 GOP 많았고(`timed_bundle.py`를 고침), 21.83은 AMD 표의 값이었다. 양쪽을 같은 값으로 세므로 DPU S 대비 비율은 그대로다.
- **정확도:** ResNet50은 float 76.15 → int8 75.93 %(−0.22 %p, DPU 76.1 → 76.0 %)다(12-21: weight의 올림 / 내림을 층 출력 오차로 정하는 AdaRound를 더한 값, [evta_accuracy.md](evta_accuracy.md) §11; 그 전 75.56 %). ResNet101은 float 76.45 → int8 76.16 %(−0.29 %p), ResNet152는 76.78 → 76.46 %(−0.32 %p)다. 세 값은 residual 덧셈의 반올림 치우침을 고치고(75.56 / 75.02 / 75.01 %) AdaRound를 더한 bundle의 값이다(반올림 보정: model-compiler `-vta-res-round-comp`, bias 값만 바뀌고 속도는 같다. 고치기 전 75.29 / 74.19 / 74.35 %, [evta_accuracy.md](evta_accuracy.md) §9). 아래의 ResNet152 calibration 이야기는 그 앞 단계다(12-20, ImageNet val 50,000장, TF-slim 전처리의 테스트 셋). float 값은 AMD 표(76.4 / 76.81 %)와 맞는다. ResNet152는 처음 잰 값이 52.16 %였다. calibration 그림 200장 가운데 15장에서 block3의 값이 20 – 40배로 튀어 scale이 너무 크게 잡힌 것이 원인이었고, 그 그림들을 빼고 calibration한 bundle로 바꿨다([evta_model_zoo.md](evta_model_zoo.md) §6). 그 bundle은 1.3 % 느려(25.97 → 26.31 ms) ResNet152의 속도가 120 → 119 %가 됐다. DPU의 표 값은 ResNet101 76.4 → 75.6 %, ResNet152 76.81 → 74.63 %다.
- **ResNet101 / 152:** bitstream은 그대로이고 컴파일러와 vtalib만 넓혔다. conv schedule은 이 모델에서 따로 찾지 않았다(ResNet50에서 찾은 값을 같은 모양의 conv에 쓴다). ResNet152는 명령 큐를 8 MB로 줄인 실행 파일이다([evta_model_zoo.md](evta_model_zoo.md) §2 – 3).
- **가장 빠른 판 `_st03j`에서는** 그 전의 schedule로 9.88 / 18.63 / 26.17 / 4.11 ms(127 / 114 / 119 %)였다. ResNet101 / 152는 `_cr_fr`가 조금 더 빠르다(RTL compute가 명령 사이에 쓰는 clock이 적다, §5.39).
- **재는 명령:** `sudo sh -c "hw/script/run_prof.sh -s _pcsysQ8 -n 30 TfResnet101Test TfResnet152Test"`, `... -s _pcsys -n 30 Resnet50TvTest Resnet18Test`(보드, `vtabundles_xcmpl`). 요약 줄에 ms, fps, GOPS, GOP가 나온다(`hw/<Dir>/pcsys*.log`의 `THROUGHPUT` 줄 × bundle의 연산량).

**DPU 표에 없는 호환 모델: Resnet18(SAVTA 1개, 같은 bitstream `_cr_fr`, 그림 1장, uint8 입력, 30회).** AMD의 ZCU102 성능 표에 이 모델이 없어 DPU S와 견주지 못하므로 위 표와 따로 적는다. 호환 모델은 이것까지 네 개다.

| 모델 | float 모델 | 연산량<br>(GOP) | SAVTA 1개<br>(ms) | SAVTA 1개<br>(fps) | SAVTA 1개<br>(GOPS) | 정확도 top-1<br>float → int8 (%) |
|---|---|---|---|---|---|---|
| Resnet18 | MXNet<br>(`Resnet18Test`) | 3.628 | **3.98** | **251.3** | **912** | 70.68 → 70.43<br>(−0.25 %p) |

- **정확도**는 ImageNet val 50,000장이다(scale을 ResNet50과 같은 방식으로 정하고 AdaRound를 넣은 bundle, [evta_accuracy.md](evta_accuracy.md) §11.0).
- **DPU S 값이 없다:** 이 MXNet 모델은 우리가 가진 DPU 성능 표에 없고, DPU에서 돌려 본 적도 없다. 그래서 목표(DPU S의 105 %)를 따질 수 없고 속도와 정확도만 적는다.

**세 성능 항목으로 본 세 모델(SAVTA 1개, 지금 기본 `_cr_fr`, uint8 입력, 30회).** 연산 속도(GOPS), 처리량(fps), 1장 지연(ms)을 DPU S와 나란히 적었다. 1단계 목표는 연산 속도 하나(DPU S의 105 %)이고, 처리량과 지연은 계획서의 2단계 지표(AMD 대비 20 % 이상)에 있는 항목이다.

| 모델 | 항목 | DPU S<br>(B4096 1개) | **SAVTA 1개**<br>(`_cr_fr`) | DPU S 대비<br>(%) | 정확도<br>top-1 float → int8 (%) | 비고: 자원<br>SAVTA / DPU (%) |
|---|---|---|---|---|---|---|
| ResNet50 | 연산 속도<br>(GOPS) | 653.6 | **846** | **129.4** | DPU 76.1 → 76.0 (−0.1)<br>SAVTA 76.15 → 75.93 (−0.22) | LUT<br>47,731 / 53,540 (89 %) |
| | 처리량<br>(fps) | 79.92 | **103.4** | **129.4** | | BRAM36<br>225.5 / 257 (88 %) |
| | 1장 지연<br>(ms) | 12.51 | **9.67** | **77.3**<br>(22.7 % 짧음) | | DSP<br>593 / 562 (106 %) |
| ResNet101 | 연산 속도<br>(GOPS) | 677.6 | **781** | **115.3** | DPU 76.4 → 75.6 (−0.8)<br>SAVTA 76.45 → 76.16 (−0.29) | 자원은 위와 같다<br>(같은 bitstream) |
| | 처리량<br>(fps) | 47.09 | **54.3** | **115.3** | | |
| | 1장 지연<br>(ms) | 21.24 | **18.40** | **86.6**<br>(13.4 % 짧음) | | |
| ResNet152 | 연산 속도<br>(GOPS) | 698.2 | **840** | **120.3** | DPU 76.81 → 74.63 (−2.18)<br>SAVTA 76.78 → 76.46 (−0.32) | 자원은 위와 같다<br>(같은 bitstream) |
| | 처리량<br>(fps) | 32.01 | **38.5** | **120.3** | | |
| | 1장 지연<br>(ms) | 31.24 | **25.99** | **83.2**<br>(16.8 % 짧음) | | |

- **DPU S 대비 열:** 연산 속도와 처리량은 우리 값 / DPU S 값이라 100보다 크면 좋고, 지연은 우리 ms / DPU S ms라 100보다 작으면 좋다.
- **정확도:** ImageNet val 50,000장의 top-1이다. DPU 값은 AMD model zoo 표의 값이다. 괄호 안은 float에서 int8로 가며 떨어진 값(%p)이다. 손실은 ResNet50이 DPU보다 0.12 %p 크고, ResNet101은 0.51 %p, ResNet152는 1.86 %p 작다(12-21에 AdaRound를 넣은 bundle로 잼, [evta_accuracy.md](evta_accuracy.md) §11; 그 전 −0.59 / −1.43 / −1.77 %p. ResNet152의 calibration: [evta_model_zoo.md](evta_model_zoo.md) §6, residual 덧셈의 반올림 보정: [evta_accuracy.md](evta_accuracy.md) §9).
- **비고의 자원:** 배선이 끝난 판의 보고서 값 / DPU B4096 1개(PG338) 값이다. LUT와 BRAM은 DPU보다 적고 DSP만 6 % 많다. 세 모델을 같은 bitstream으로 돌리므로 모델마다 같다.
- **수준별로 보면:** 1단계 수준은 DPU S보다 5 % 넘게(105 % 이상, 지연은 95.2 % 이하), 2단계 수준은 20 % 넘게다.
- **1단계 수준(5 %)은 세 모델, 세 항목 아홉 칸이 모두 넘는다.** 1단계 목표에 없는 처리량과 지연도 같은 수준을 넘었다.
- **2단계 수준(20 %)은 ResNet50만 세 항목 모두 넘는다.** ResNet152는 연산 속도와 처리량이 120.3 %로 막 넘었고 지연은 16.8 % 짧아 못 미친다. ResNet101(115.3 %)은 못 미친다.
- **DPU S의 지연은 계산한 값이다:** 1,000 / fps. DPU S는 thread 1개로 core 하나만 쓰는 구성이라 장끼리 겹치지 않는다고 보았다. AMD 표에서 가져온 값이 아니다.
- **우리 지연은 잰 값이다:** 30장을 이어 돌린 시간 / 30. SAVTA 1개도 장끼리 겹치지 않으므로 1장 지연 = 1,000 / fps다.
- **세 항목은 서로 독립이 아니다.** SAVTA 1개와 DPU S는 둘 다 엔진 하나로 한 장씩 처리하므로 fps = 1,000 / 지연, GOPS = fps × 연산량이다. 그래서 연산 속도와 처리량의 비가 같고, 지연은 그 역수다. 한 번 잰 것을 세 가지로 적은 것이다. 엔진을 여러 개 놓으면(DPU 3 core, SAVTA 4개) 처리량과 지연이 갈라진다.
- **지연의 "20 %"를 읽는 법이 둘이다.** "지연이 20 % 넘게 짧다"로 읽으면 처리량 125 % 이상과 같고(ResNet50만 넘음), "DPU 지연 / 우리 지연이 1.2 이상"으로 읽으면 처리량 120 %와 같다(ResNet50과 ResNet152가 넘음. ResNet152는 120.3 %로 경계에 있다). 어느 쪽인지는 계획서의 정의를 따라 정해야 한다.
- **가장 빠른 판 `_st03j`로는**(그 전의 schedule) ResNet50 / 101 / 152가 127 / 114 / 119 %다(지연 21.0 / 12.3 / 16.2 % 짧음). 이 ResNet152 값은 calibration을 고치기 전의 bundle로 잰 것이다.
- **재는 명령**은 위 표와 같다(`run_prof.sh -s _pcsys -n 30 Resnet50TvTest`, `-s _pcsysQ8 -n 30 TfResnet101Test TfResnet152Test`). DPU S 값을 다시 내는 계산: `python3 -c "for f,g in ((79.92,8.178),(47.09,14.389),(32.01,21.813)): print(round(1000/f,2), round(f*g,1))"`

아래 표는 ResNet50이 그 값에 이르기까지의 단계다.

| 시점 | SAVTA ×1<br>1장 ms | SAVTA ×1<br>fps | SAVTA ×4<br>fps | **SAVTA ×4<br>GOPS** | DPU S 대비<br>fps % | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| DPU S<br>(B4096 1개, 1 thread) | 12.5 | 79.9 | – | **654** | 100 | 76.1 → 76.0<br>(−0.1) |
| (참고) 맨 처음 판<br>이 작업 전의 컴파일러 · vtalib,<br>ETRI 원본 EVTA, 첫 conv는 CPU<br>(12-17에 다시 잼, §2.0) | 1,757 | 0.57 | – | – | 0.7 | 안 잼<br>(그림 1장 281 맞음) |
| **비교의 시작**<br>맨 처음 판 + 첫 conv를 EVTA로<br>(10-29의 8줄 고침만 얹음, §2.0) | **632** | 1.58 | – | – | 2.0 | 안 잼<br>(281 맞음) |
| 시작<br>torchvision 모델을 처음 돌림<br>(`_alux3` / multi4 `_rq`) | 68.39 | 14.6 | 52.9 | **433** | 66 | 76.15 → 75.29<br>(−0.86) |
| 소프트웨어 정리<br>CPU 일을 SAVTA로, 호출마다 CPU 시간,<br>int8 입력, 1×1 weight 한 LOAD | 61.73 | 16.2 | 57.8 | 473 | 72 | 같음 |
| RTL load / store DMA<br>(multi4 + HP 포트 QoS) | 54.22 | 18.4 | 70.1 | 573 | 88 | 같음 |
| GEMM 두 클럭, 비동기 다리<br>(B, multi4 g2a) | 41.34 | 24.2 | 74.1 | 606 | 93 | 같음 |
| 32 × 32 GEMM<br>single 2b,<br>multi4 g2b(ring 좁힘) | 21.28 | 47.0 | 79.9 | 653 | 100 | ×4 같음<br>×1 val 10,000장<br>75.54 → 75.50 |
| multi4 copy들이 각자 돎<br>(지금 vtalib으로 다시 빌드) | 21.28 | 47.0 | 81.6 | 667 | 102 | 같음 |
| multi4 bundle을<br>g2b에서 찾은 schedule로 | 21.28 | 47.0 | 83.4 | 682 | 104 | 같음 |
| ALU rq 결과를 acc에도(`_rqa`):<br>conv requantize 3단계 → 1단계 | 19.70 | 50.8 | 86.4 | 706 | 108 | 같음 |
| multi4 클럭 350 / 525<br>(배치 그대로, GEMM +6 %) | 19.70 | 50.8 | **89.2** | **729** | 112 | 같음 |
| SAVTA 1개: GRQA · STHP1 · INP2P,<br>residual을 STORE에서(`_sr`)<br>(12-11, §5.10–5.13) | 14.24 | 70.2 | (89.2) | – | 88 | 같음 |
| SAVTA 1개: 입력 LOAD 앞당기기,<br>STORE ping-pong,<br>out 두 page(`_opg`)<br>(12-12, §5.14–5.17) | 11.76 | 85.0 | (89.2) | – | 106 | 같음 |
| SAVTA 1개: bias를 첫 GEMM에(`_bf`),<br>1×1 weight를 GEMM과 겹침<br>(12-12, §5.18–5.19) | 11.10 | 90.1 | (89.2) | 737(×1) | 113 | 같음 |
| SAVTA 1개: max pool을 STORE에서(`_sp`),<br>incremental 배치 403 / 580 MHz<br>(12-13, §5.22) | 10.45 | 95.7 | (89.2) | 783(×1) | 120 | 같음 |
| SAVTA 1개<br>STORE 포트의 쓰기 QoS 0<br>(같은 `_sp` 판, vtalib 기본)<br>(12-15, §5.25) | 10.32 | 96.9 | (89.2) | 793(×1) | 121 | 같음 |
| SAVTA 1개<br>run 끝 STORE를 다음 run과 겹침<br>(같은 `_sp` 판, vtalib 기본)<br>(12-15, §5.27) | 10.09 | 99.1 | (89.2) | 811(×1) | 124 | 같음 |
| SAVTA 1개<br>conv0 입력 미리 묶기, 0인 탭 건너뛰기,<br>fc 짝 step<br>(같은 `_sp` 판, vtalib 기본)<br>(12-15, §5.28–5.30) | 9.84 | 101.6 | (89.2) | 832(×1) | 127 | 같음 |
| SAVTA 1개(가장 빠른 판)<br>STORE를 load의 두 HP 포트로(`_st03j`):<br>HP 포트 3 → 2, LUT −596<br>(12-16, §5.34) | **9.73** | **102.8** | (89.2) | **841**(×1) | **129** | 같음 |
| SAVTA 1개 기본 판<br>자원을 DPU 아래로(`_cr_fr`):<br>weight 버퍼 절반, 얇은 연결,<br>compute와 fetch를 RTL로<br>LUT 69,694 → 47,731, BRAM 303 → 225.5<br>(12-18 ~ 19, §5.37–5.39) | 9.82 | 101.9 | (89.2) | 833(×1) | 127 | 같음 |
| **지금(SAVTA 1개 기본 판)**<br>conv schedule을 다시 찾기:<br>모양 8개의 tile과 thread 수<br>(같은 `_cr_fr` 판, 자원 그대로)<br>(12-26, [savta_performance_analysis.md](savta_performance_analysis.md) §6) | **9.65** | **103.6** | (89.2) | **847**(×1) | **130** | 같음 |

- **맨 위 두 줄(처음 판, §2.0):** 이 작업 전의 컴파일러 · vtalib과 ETRI 원본 EVTA로 12-17에 다시 만들어 쟀다(float 입력). 처음 판 그대로는 첫 conv가 CPU에서 돌아 1,757 ms이고(그 conv가 66 %), 첫 conv를 EVTA로 보내는 고침만 얹으면 632 ms다. 비교는 632 ms에서 시작한다. 그다음 줄(68.39 ms)과의 차이는 Resnet18에서 만든 기능(CPU 일을 SAVTA로, 명령 다시 쓰기, systolic GEMM 400 MHz)이다.
- **열:** SAVTA ×1 = SAVTA 1개, OMP 1, 1장씩. 맨 위 두 줄을 뺀 이 표의 값은 모두 미리 만든 int8 입력이다(마지막 줄을 uint8 입력으로 재면 9.67 ms, 103.4 fps, 129 %; 위 비교 표). 12-11부터는 `THROUGHPUT 1`(첫 장을 뺀 장당 시간)이다. 장끼리 겹치지 않으므로(`EVTA_ASYNC=0`도 11.10 ms) 1장 지연과 같다. 12-10까지의 1장 ms는 그 전 재는 법이라 1–2 ms 크다(같은 `_rqa` 판에서 19.70 대 17.21 ms, §5.11). SAVTA ×4 = SAVTA 4개에 bundle copy 4개를 동시에 돌린 처리량이다. 아래 네 줄의 ×4 열은 그대로다(multi4에는 12-11 이후 하드웨어가 아직 없다). (×1)을 붙인 GOPS는 SAVTA 1개의 값이다. GOPS = 8.178 GOP × fps. DPU S의 GOPS도 같은 8.178 GOP × 79.92 fps = 653.6이다(AMD 표는 8.2 GOP로 655.3). 모델은 `Resnet50TvTest`(torchvision `IMAGENET1K_V1`, DPU `pt_resnet50`의 float 모델)이다.
- **top-1:** ImageNet val 50,000장. 속도 단계는 모두 SAVTA conv 출력이 byte 단위로 같아 76.15 → 75.29 %가 그대로다. single 2b만 weight −128을 −127로 잘라 출력이 바뀐다. 그래서 val 앞 10,000장에서 K2 판(자르지 않음)과 견줬다(75.54 → 75.50 %, 50,000장은 안 잼).
- **같은 MAC 수다.** DPU S는 데이터 클럭(281 MHz)마다 2,048 MAC다. 우리 SAVTA ×4 g2b는 밖 클럭마다 4 × 512 = 2,048 MAC, SAVTA ×1 2b도 2,048 MAC다(GEMM 클럭을 밖의 2배로 셈, §5).

![Resnet50Tv 1장 시간](figs/r50_hw_03_progress.svg)

**강조할 점**
- **SAVTA 1개가 같은 MAC 수의 DPU S보다 연산 속도와 fps가 129 %이고, LUT와 BRAM은 더 적다.** DPU와 같은 범위(uint8 입력)로 846 대 654 GOPS, 103.4 대 79.9 fps다. 1장 지연도 12.5 → 9.67 ms로 23 % 짧다. LUT 47,731 대 53,540(89 %), BRAM 225.5 대 257(88 %)이다. 자원을 줄이기 전의 가장 빠른 판은 그 전의 schedule로 127 %(9.88 ms)였다.
- **처음과 견주면 632 → 9.67 ms(65배)다.** 비교의 시작은 이 작업 전의 판에 첫 conv를 EVTA로 보내는 고침만 얹은 것이다(1.58 fps, DPU S의 2.0 %, §2.0). 고침 없는 맨 처음 판은 1,757 ms(182배)인데 그 3분의 2가 CPU의 첫 conv라 참고로만 적는다. 둘 다 양자화하지 않은 입력에서 시작하는 시간이다(처음 판은 float, 지금은 uint8 화소).
- **torchvision 모델을 지금의 흐름으로 처음 돌린 값에서는 68.4 → 9.65 ms(7.1배, int8 입력)다.** 그때(14.6 fps, DPU S의 18 %)는 Resnet18에서 만든 기능이 이미 들어간 뒤다. Caffe2 Resnet50으로 센 처음 값은 160.3 ms다.
- **절반은 GEMM을 키워서, 나머지는 GEMM 밖 시간을 겹쳐 숨겨서 얻었다.** 32 × 32 GEMM까지 68.4 → 21.3 ms, 그 뒤 LOAD / STORE / requantize / pool을 GEMM과 겹치거나 STORE DMA로 옮겨 21.3 → 9.73 ms다(§5.9–5.34).
- **정확도는 속도 단계에서 바뀌지 않았다.** SAVTA conv 출력이 byte 단위로 같다(weight를 −127로 자른 2b 한 번만 val 앞 10,000장 75.54 → 75.50 %).
- **SAVTA 4개로도 DPU S의 111 %다(729 GOPS, 89.2 fps).** 다만 SAVTA 1개보다 느리고 자원이 많다.

**불리한 점(그대로 적음)**
- **DSP가 DPU S보다 많다.** 593 대 562개(106 %)다. LUT(89 %)와 BRAM(88 %)은 더 적다. 속도가 129 %이므로 LUT당 속도는 DPU의 145 %다. 남은 31개는 ALU의 곱셈기(32개)가 후보다([evta_resource_shrink.md](evta_resource_shrink.md) §11).
- **SAVTA 1개의 밖 클럭이 높다.** 밖 / GEMM 403.1 / 579.4 MHz 대 DPU 281 / 562 MHz다. GEMM 클럭은 3 % 차이지만 load / store / 명령은 우리가 1.43배 빠른 클럭에서 돈다.
- **HP 포트를 2개 쓴다**(HP0, HP3). `_sp`까지는 3개였다(§5.34).
- **양자화 손실이 크다**(−0.86 대 −0.1 %p; 12-20에 residual 덧셈의 반올림을 고쳐 −0.59 %p, 12-21에 AdaRound로 −0.22 %p, [evta_accuracy.md](evta_accuracy.md) §9, §11). DPU 양자화기의 반올림, per-channel이 아닌 거듭제곱 scale 등 차이는 [evta_dpu_compare.md](evta_dpu_compare.md) §5에 있다.
- **DPU T(B4096 3개, 189.7 fps)에는 SAVTA 1개 53 %, SAVTA 4개 47 %다.**

**관련 문서**
- **자세한 기록:** `docs/evta_runtime_compare.md` §7.19, §7.29(소프트웨어), [evta_dpu_compare.md](evta_dpu_compare.md)(DPU 비교, torchvision 모델), [evta_dma.md](evta_dma.md), [evta_gemm_2clk.md](evta_gemm_2clk.md), [evta_gemm_32x32.md](evta_gemm_32x32.md)(하드웨어)
- **자원 줄이기:** [evta_resource_shrink.md](evta_resource_shrink.md)(판마다의 자원, 타이밍, 만드는 명령), 코드 리뷰 [evta_resource_shrink_code_review.md](evta_resource_shrink_code_review.md)
- **Resnet18 과정:** [resnet18_optimization.md](resnet18_optimization.md). Resnet50은 Resnet18에서 만든 컴파일러 / runtime 기능을 그대로 물려받았다.
- **판별 최신 시간:** [evta_perf_latest.md](evta_perf_latest.md) §0

## 0. 한눈에

| 단계 | Resnet50Tv<br>1장 ms | fps | GOPS | top-1 %<br>Resnet50Tv<br>ImageNet val | 바꾼 곳 | 근거 |
|---|---|---|---|---|---|---|
| (참고) 맨 처음 판<br>이 작업 전의 컴파일러 · vtalib,<br>ETRI 원본 EVTA, 첫 conv는 CPU | 1,757 | 0.57 | 4.7 | 안 잼 | – | §2.0 |
| **비교의 시작**<br>맨 처음 판 + 첫 conv를 EVTA로<br>(0을 채워 16채널로, 8줄) | **632** | 1.58 | 12.9 | 안 잼 | 컴파일러 | §2.0 |
| 처음 잼<br>(Resnet18 기능 포함, `_sa_400mhz`) | 141.75 | 7.1 | 58 | 안 잼 | – | §2 |
| 하드웨어 세 단계<br>(ALU II 1, bias reset, requantize) | 141.75 →<br>128.85 | 7.8 | 63 | 안 잼 | **하드웨어** | §2 |
| ① res2_0 residual 합치기<br>(Resnet50Tv에는 걸리지 않음) | 128.85 →<br>129.20 | 7.7 | 63 | 안 잼 | 컴파일러<br>+ vtalib | §3.1 |
| ② Resnet50 모양의 schedule | 129.20 →<br>**92.80** | 10.8 | 88 | 안 잼 | schedule | §3.2 |
| ④ fc를 SAVTA로 | 92.80 →<br>90.51 | 11.0 | 90 | 안 잼 | 컴파일러<br>+ vtalib | §3.3 |
| ⑥ conv0 입력 복사를 conv와 겹침 | 90.51 →<br>88.90 | 11.2 | 92 | 안 잼 | vtalib runtime | §3.5 |
| conv DMA 묶기<br>(`EVTA_CONV_BURST`) | 85.39 →<br>**72.61** | 13.8 | 113 | 안 잼 | vtalib | §3.6 |
| avgpool을 SAVTA로<br>(`_alux` 380 MHz) | 75.04 →<br>74.20 | 13.5 | 110 | 안 잼 | 컴파일러<br>+ vtalib | §4 |
| conv epilogue<br>(Resnet50Tv의 남은 residual 하나가 합쳐짐,<br>`_alux` 380 MHz) | 74.20 →<br>71.00 | 14.1 | 115 | 안 잼 | 컴파일러<br>+ vtalib | §4 |
| ALU 확장 + 레지스터,<br>`_alux` 400 MHz | 71.00 →<br>68.59 | 14.6 | 119 | 안 잼 | **하드웨어** | §4 |
| 다음 tile LOAD 앞당기기<br>(`EVTA_LOAD_AHEAD=2`) | 68.58 →<br>**65.14** | 15.4 | 126 | 안 잼 | vtalib | §4 |
| schedule 다시 찾기<br>(`sched_search.py`, `_alux3` 400 MHz) | 65.15 →<br>63.87 | 15.7 | 128 | 안 잼 | schedule | §4 |
| calibration 200장(KL + pow2 MSE),<br>첫 conv 반올림 결함 고침<br>(Resnet50Tv는 CPU 일이 생김) | 63.87 →<br>68.37 | 14.6 | 120 | **75.29** | 컴파일러<br>(정확도) | §4 |
| 그 CPU 일(입력 전처리, relu)을 SAVTA로<br>(torchvision 모델을 정식으로 추가) | 68.41 →<br>63.68 | 15.7 | 128 | 75.29 | 컴파일러<br>+ vtalib | §4 |
| 호출마다 CPU 시간 | 63.75 →<br>62.86 | 15.9 | 130 | 75.29 | vtalib runtime | §4 |
| bundle 다시 만듦, int8 입력<br>(`_alux3` 400 MHz) | 63.75 →<br>**61.73** | 16.2 | 132 | 75.29 | 컴파일러<br>+ main | §4 |
| RTL load / store DMA<br>`_alux3_dma2` 400 MHz | 58.71 →<br>54.22 | 18.4 | 151 | 75.29 | **하드웨어** | §5.1 |
| uop LOAD 합치기<br>(`EVTA_UOP_MERGE`) | 63.17 →<br>62.18 | – | – | 75.29 | vtalib | §5.1 |
| GEMM 2배 클럭 G<br>278.1 / 556.25 MHz | 56.48 →<br>47.65 | 21.0 | 172 | 75.29 | **하드웨어** | §5.2 |
| U: wgt HP 2개, uop LOAD<br>290 / 580 MHz | 44.50 | 22.5 | 184 | 75.29 | **하드웨어** | §5.2 |
| B: 비동기 다리<br>403.07 / 579.41 MHz | 42.28 | 23.7 | 193 | 75.29 | **하드웨어** | §5.2 |
| bias 재사용<br>(`EVTA_BIAS_KEEP`) | 42.28 →<br>42.16 | 23.7 | 194 | 75.29 | vtalib | §5.2 |
| B에서 schedule 다시 찾기 | 42.19 →<br>41.34 | 24.2 | 198 | 75.29 | schedule | §5.2 |
| 32 × 16 GEMM K2<br>363.4 / 522.2 MHz | 41.34 →<br>29.84 | 33.5 | 274 | 75.29 | **하드웨어**<br>+ vtalib | §5.3 |
| K2 bn(ring 좁힘)<br>403.07 / 579.41 MHz | **27.85** | 35.9 | 294 | 75.29 | **하드웨어** | §5.3 |
| 32 × 32 GEMM 2b<br>O2 끔 → 켬 | 27.96 →<br>22.86 | 43.7 | 358 | 75.50<br>(앞 1만 장,<br>K2는 75.54) | **하드웨어**<br>+ vtalib | §5.4 |
| 두 반쪽을 명령 하나로,<br>O2 커널 수 2배 | 22.84 →<br>21.82 | 45.8 | 375 | 같음 | vtalib | §5.5 |
| reset / bias reset의<br>두 반쪽을 uop 하나로 | 21.79 →<br>**21.28** | **47.0** | **384** | 같음 | vtalib | §5.6 |
| ALU rq 결과를 acc에도<br>(`_rqa` 398.1 / 572.3 MHz) | 21.32 →<br>19.70 | 50.8 | 415 | 같음 | **하드웨어**<br>+ vtalib | §5.8 |
| *여기부터 1장 = 처리량*<br>*(`THROUGHPUT 1`, 같은 `_rqa` 판)* | 19.70 →<br>17.21 | 58.1 | 475 | 같음 | 재는 법 | §5.11 |
| conv0 + pool 짝, residual 짝,<br>run 시작만 하고 돌아옴,<br>conv0 tile 28 × 28 | 17.21 →<br>15.83 | 63.2 | 517 | 같음 | vtalib<br>+ schedule | §5.10 |
| GEMM rq를 acc에도, STORE를 HP1로,<br>inp LOAD 두 포트(gsi 395.6 / 568.8 MHz) | 15.83 →<br>15.15 | 66.0 | 540 | 같음 | **하드웨어**<br>+ vtalib | §5.10 |
| replay run 이어 넣기<br>(`EVTA_CHAIN`) | 15.15 →<br>15.04 | 66.5 | 544 | 같음 | vtalib | §5.12 |
| residual을 STORE에서<br>(`_sr` 390.0 / 560.5 MHz) | 15.06 →<br>14.24 | 70.2 | 574 | 같음 | **하드웨어**<br>+ vtalib | §5.13 |
| 입력 LOAD 한 블록 더 앞서<br>(`EVTA_INP2`) | 14.24 →<br>13.48 | 74.2 | 607 | 같음 | vtalib | §5.14 |
| STORE ping-pong<br>(`EVTA_ST_PP`) | 13.49 →<br>12.27 | 81.5 | 667 | 같음 | vtalib | §5.16 |
| out 두 page(`_opg`),<br>배치 AltSpreadLogic_high<br>396.2 / 569.5 MHz | 12.27 →<br>11.76 | 85.0 | 695 | 같음 | **하드웨어**<br>+ vtalib | §5.17 |
| 1×1 weight를 GEMM과 겹침<br>(`EVTA_WGT_PP`) | 11.76 →<br>11.31 | 88.4 | 723 | 같음 | vtalib | §5.19 |
| bias를 첫 GEMM에<br>(`_bf` 392.5 / 564.3 MHz) | 11.31 →<br>11.10 | 90.1 | 737 | 같음 | **하드웨어**<br>+ vtalib | §5.18 |
| max pool을 STORE에서<br>(`_sp` 403.1 / 579.4 MHz,<br>incremental 배치) | 11.11 →<br>**10.45** | 95.7 | 783 | 같음 | **하드웨어**<br>+ vtalib | §5.22 |
| STORE 포트의 쓰기 QoS 0<br>(같은 `_sp` 판, vtalib 기본) | 10.45 →<br>**10.32** | 96.9 | 792 | 같음 | vtalib | §5.25 |
| run 끝 STORE를 다음 run과 겹침<br>(`EVTA_RUN_TAIL`, vtalib 기본) | 10.32 →<br>**10.09** | 99.1 | 811 | 같음 | vtalib | §5.27 |
| 다음 장의 conv0 입력 미리 묶기(`EVTA_INPUT_PRE`),<br>conv0의 0인 탭 건너뛰기(`EVTA_TAP_SKIP`),<br>fc 짝 step(`EVTA_FC_PAIR`) | 10.09 →<br>**9.84** | 101.6 | 832 | 같음 | vtalib,<br>공통 main | §5.28–5.30 |
| STORE를 load의 두 HP 포트로<br>(`_st03j` 403.1 / 579.4 MHz,<br>HP 포트 3 → 2, LUT −596) | 9.78 →<br>**9.73** | 102.8 | 841 | 같음 | **하드웨어** | §5.34 |

- **열:** 1장 ms는 SAVTA 1개, OMP 1, Resnet50Tv(torchvision ResNet-50)다. fps = 1000 / ms("a → b"면 b), GOPS = 8.178 GOP × fps다. 12-17까지 이 표에는 Resnet50(Caffe2) 열이 있었고 앞 단계는 그 모델로만 쟀다. 그 값은 §2–§4의 본문과 표에 그대로 있다(두 모델은 연산량이 같다).
- **맨 위 두 줄(12-17에 다시 만들어 잼, §2.0):** 이 작업의 첫 commit(10-02)의 컴파일러 · vtalib과 ETRI 원본 EVTA(16 × 16 GEMM)로 Resnet50Tv를 잰 값이고, fps와 GOPS도 Resnet50Tv의 것이다.
  - **1,757 ms(참고):** 처음 판 그대로다. 3채널인 첫 conv를 SAVTA로 보내는 옵션이 없어 CPU에서 돌고, 그것이 1,159 ms(66 %)다. SAVTA의 성능을 보는 값이 아니라서 비교에는 쓰지 않는다.
  - **632 ms(비교의 시작):** 첫 conv의 입력을 0으로 채워 16채널로 만들어 EVTA로 보낸 것이다(이 작업의 첫 컴파일러 변경, 10-29). EVTA conv 53개가 157.5 ms이고 나머지 474 ms는 CPU 일(layout 변환 203.9, residual add 151.4, fc 37.4, relu 31.3, max pool 21.7)이다.
  - **그 아래 "처음 잼" 141.75 ms와의 차이**는 Resnet18에서 한 일이다: CPU 일을 SAVTA 호출로 옮기고(layout 유지, residual / max pool / fc / 전처리), 명령을 기록해 다시 쓰고, systolic GEMM 400 MHz로 바꿨다([resnet18_optimization.md](resnet18_optimization.md)).
- **"처음 잼"부터 "calibration 200장"까지 13줄(12-17에 다시 만들어 잼):** 그때는 Resnet50Tv가 없어서 Caffe2 Resnet50으로만 쟀다. 각 단계의 commit을 따로 꺼내(`../nestc_hwver/r50tv_steps`, git worktree) 그 컴파일러로 두 모델을 컴파일하고, 그 vtalib · main으로 빌드해 보드에 남아 있는 그때의 bitstream에서 쟀다(문장별 시간 빌드, 8번 중 뒤 3번, 목록 전체를 두 번 돌려 0.1 ms 안). 모델 파일은 지금의 것이고 calibration은 그때처럼 그림 1장이다(마지막 줄만 그 commit의 200장 profile).

  | 단계 | commit | 끄고 켠 것 | bitstream | Resnet50(Caffe2)<br>다시 잰 값 ms | 그때 적은 값<br>ms | **Resnet50Tv**<br>ms |
  |---|---|---|---|---|---|---|
  | 처음 잼 | `ca028f3` | – | `_sa_400mhz` | 160.2 | 160.27 | **141.75** |
  | 하드웨어 세 단계 | 같음 | bitstream | `_sa_400mhz_rq` | 147.9 | 147.92 | **128.85** |
  | ① residual | `e5bf5db` | commit | `_rq` | 122.45 | 122.46 | **129.20** |
  | ② schedule | `46afca1` | commit | `_rq` | 85.65 | 85.71 | **92.80** |
  | ④ fc | `f071fe0` | commit | `_rq` | 83.40 | 83.40 | **90.51** |
  | ⑥ 입력 겹침 | `93799e8` | `EVTA_INPUT_STREAM=0` → 기본 | `_rq` | 83.38 →<br>82.19 | 83.41 →<br>82.21 | **90.51 →<br>88.90** |
  | DMA 묶기 | `d8de578` | `EVTA_CONV_BURST=0` → 기본 | `_rq` | 82.20 →<br>69.60 | 82.20 →<br>69.56 | **85.39 →<br>72.61** |
  | avgpool | `bf20900` | `-vta-evta-avgpool=false` → 기본 | `_alux` 380 | 72.05 →<br>71.23 | 72.04 →<br>71.20 | **75.04 →<br>74.20** |
  | conv epilogue | `7a128c5` | commit(앞 줄의 b와) | `_alux` 380 | 71.23 →<br>71.27 | – | **74.20 →<br>71.00** |
  | ALU 확장 400 MHz | `7a128c5` | bitstream | `_alux` 380 → 400 | 71.27 →<br>68.95 | 71.28 →<br>68.82 | **71.00 →<br>68.59** |
  | LOAD 앞당기기 | `76fa924` | `EVTA_LOAD_AHEAD=0` → 기본 | `_alux` 400 | 68.86 →<br>65.44 | 68.85 →<br>65.41 | **68.58 →<br>65.14** |
  | schedule 다시 | `fd1a93b` → `860d8d3` | commit | `_alux3` 400 | 65.41 →<br>64.09 | 65.46 →<br>64.18 | **65.15 →<br>63.87** |
  | calibration 200장 | `a9b4ad1` | profile + `-vta-round-shift` | `_alux3` 400 | 64.09 →<br>64.48 | 64.18 →<br>64.59 | **63.87 →<br>68.37** |

  - **다시 잰 Caffe2 값이 모든 줄에서 그때 적은 값과 0.1 ms 안팎으로 같다.** 그래서 같은 실행 조건의 Resnet50Tv 값을 그 단계의 값으로 썼다.
  - **① res2_0 residual 합치기는 Resnet50Tv에 걸리지 않는다.** 그 commit의 Resnet50Tv bundle에는 CPU `elemadd` + `relu`가 하나씩 남는다(Caffe2는 0개). 그 하나는 conv epilogue(11-14)에서 합쳐져 74.20 → 71.00 ms가 된다. Caffe2에는 그 commit의 효과가 없어서(71.23 → 71.27) 원래 표에는 이 줄이 없었다.
  - **⑥과 DMA 묶기 사이(88.90 → 85.39), DMA 묶기와 avgpool 사이(72.61 → 75.04)는 줄이 이어지지 않는다.** 앞은 그 사이(11-06 ~ 10)의 다른 vtalib 변경이고, 뒤는 bitstream이 `_rq` 400 MHz에서 `_alux` 380 MHz로 바뀌어서다.
  - **calibration 200장 줄은 Resnet50Tv에서 4.5 ms 느려진다.** 반올림 항만 켜면(`-vta-round-shift`, 그림 1장) 63.84 ms로 그대로다. 200장 profile(KL + pow2 MSE)로 만든 bundle에는 입력 전처리(transpose, quantize, elemsub, elemdiv)가 conv0 묶음에 합쳐지지 않고 relu 하나가 CPU에 남는다(생성된 bundle의 호출 목록으로 확인, 까닭은 그때의 §4). 다음 줄이 그것을 SAVTA 쪽으로 옮긴 것이다. 68.37 ms는 그때 적은 값 68.41 ms와 같다.
  - Resnet50Tv가 처음 두 줄에서 Caffe2보다 18 ms 빠른 까닭은 보지 않았다.
- **"a → b":** 같은 때 이전 판(bitstream, vtalib, 환경변수)과 번갈아 잰 값이다. 줄마다 실행 파일과 재는 법이 달라 줄끼리는 1–5 % 어긋난다. 예를 들어 uop LOAD 합치기 줄은 첫 장(기록)까지 넣은 100장 평균이라 다른 줄보다 크다(fps를 적지 않았다). RTL DMA부터는 PC cross build 실행 파일(`_pcsys*`)로 쟀다.
- **top-1:** Resnet50Tv, ImageNet val 50,000장 76.15(float) → 75.29 %(−0.86 %p)다([evta_dpu_compare.md](evta_dpu_compare.md) §4). 11-22의 bundle부터 잰 값이고, 속도 단계는 모두 출력 byte가 같아 그대로다(conv dump, `EVTA_RES_CHECK=1`). 그 앞 줄은 그림 1장으로 calibration한 bundle이라 재지 않았다(그림 1장의 분류 281만 확인). Resnet50(Caffe2)의 ImageNetV2 값(44.66 → 52.92 %)은 [evta_accuracy.md](evta_accuracy.md) §6에 있다.
- **2b부터:** weight −128을 −127로 잘라 출력이 바뀌므로 val 앞 10,000장에서 K2 판과 견줬다(75.54 → 75.50 %, 위 "목표" 표).
- **줄어든 폭:** "처음 잼"에서 2b까지 141.75 → 21.28 ms(6.7배)다. 소프트웨어로 141.8 → 61.7 ms(2.3배), 하드웨어로 61.7 → 21.3 ms(2.9배)다(Resnet50(Caffe2)로는 160.27 → 21.91 ms, 7.3배). 그 뒤 12-10 ~ 12에 19.70(1장) / 17.21(처리량) → **11.10 ms**가 됐다(처리량 기준 −35 %). 그 가운데 하드웨어(`_rqa`, gsi, `_sr`, `_opg`, `_bf`)와 vtalib(겹치기)이 거의 반씩이다.
- **12-10 뒤 줄:** "a → b"의 a는 그 단계 바로 앞 판 / 설정으로 같은 날 번갈아 잰 값이다. 클럭이 바뀐 줄(`_sr`, `_opg`, `_bf`)은 클럭 손해가 들어 있다(§5.13, §5.17, §5.18).

## 1. 측정 조건

| 항목 | 내용 |
|---|---|
| 모델 1<br>`Resnet50Test` | Caffe2 Resnet50(`resnet50.onnx`), 224×224, int8 power-of-2, softmax는 float(`-keep-original-precision-for-nodes=SoftMax`). ImageNetV2로 정확도를 잰다 |
| 모델 2<br>`Resnet50TvTest` | torchvision ResNet-50 `IMAGENET1K_V1`(= DPU `pt_resnet50`의 float 모델, 2026-11-22부터). 입력과 출력은 Caffe2 판과 같다. ImageNet val 50,000장으로 정확도를 잰다([evta_dpu_compare.md](evta_dpu_compare.md) §4) |
| 번들 | `vta/bundles/<Dir>` → `vtabundles_xcmpl/hw/<Dir>`. SAVTA 4개는 `vta/multievta_bundles/MultiEVTA<…>`(`gen_multi4_bundles.sh`) |
| 하드웨어 | ZCU102. SAVTA 1개(single) 또는 4개(multi4). 판은 줄마다 적음 |
| 측정 | 11-26까지 `run_prof.sh -s _systimed -r` / `_sysprof -r`, 25장 중 runs 2–25 중앙값. 그 뒤 `run_prof.sh -n 25`(× 4) 판을 번갈아 2번 평균. SAVTA 4개는 `m4perf.sh`(`build/g2clk/`, copy마다 25장) |

## 2. 출발점: Resnet18에서 한 일은 들어갔는데 왜 느린가 (11-05)

### 2.0 맨 처음 판으로 잰 Resnet50Tv: 1,757 ms (12-17에 다시 만들어 잼)

**구성.** ZCU102, ETRI 원본 EVTA bitstream(`zcu102_1x16_i8w8a32_16_16_19_18.bin`, HLS GEMM 16 × 16 = 클럭당 256 MAC), 이 작업의 첫 commit `37a0d57`(10-02)의 컴파일러와 `vta/vtalib`(`9629ceb`), Resnet50Tv, 1코어, 1장씩.

이 문서의 다른 "처음" 값(Caffe2 160.3 ms, Resnet50Tv 68.4 ms)은 Resnet18에서 만든 기능이 들어간 뒤에 잰 것이다. 이 작업 전의 판에서는 Resnet50을 잰 적이 없어서, 그때의 소스로 다시 만들어 쟀다.

- **컴파일러:** `37a0d57`을 따로 꺼내(`../nestc_hwver/first_37a0d57`) `model-compiler` / `image-classifier`를 빌드했다. 그 commit은 ETRI의 NEST-C에 보드에서 돌리기 위한 고침(캐시 flush / invalidate, ISA 2 bit)만 더한 것이다.
- **bundle:** 그때의 `Resnet50Test` CMake 명령 그대로(그림 1장 `cat_285.png`로 profile, `symmetric_with_power2_scale`) 지금의 torchvision ONNX를 컴파일했다. conv 53개 중 52개가 EVTA 호출(`convolution_wo_tr`)이고 첫 conv는 CPU에서 int8로 돈다(`nonvtaconvolution`). residual add, relu, max pool, fc, 평균 pool은 모두 CPU다.
- **실행 파일:** 그때의 vtalib과 main(`caffe2_resnet50Main.cpp`)으로 cross build했다. main에는 추론을 여러 번 부르고 벽시계 시간을 찍는 줄만 더했다(원래는 `clock()`으로 한 번).
- **결과:** 5번 연속 1,756–1,760 ms로 고르다(두 번 반복, OMP 1과 4가 같음). top-1 281(confidence 0.724)로 맞다. 정확도는 재지 않았다.

| bitstream | 1장<br>ms | fps |
|---|---|---|
| **ETRI 원본** | **1,757** | **0.57** |
| 우리 HLS 판 333 MHz (`vtahw_single_y219`) | 1,748 | 0.57 |
| 우리 HLS 판 380 MHz (`..._380mhz`) | 1,743 | 0.57 |

클럭을 바꿔도 14 ms밖에 줄지 않는다. 시간의 92 %가 EVTA 밖에 있기 때문이다.

**어디서 드는가** (ETRI 원본 판, 문장별 시간 `timed_bundle.py`, 세 번째 추론, 합 1,755.9 ms)

| 일 | 호출<br>수 | 시간<br>ms | 몫<br>% | 지금은 |
|---|---|---|---|---|
| 첫 conv, CPU int8 (`nonvtaconvolution`) | 1 | 1,159.0 | 66.0 | EVTA (conv0 pack) |
| layout 변환 NHWC ↔ EVTA (`transpose_*`) | 104 | 188.5 | 10.7 | 없음 (EVTA layout 유지) |
| residual add, CPU (`elemadd`) | 16 | 151.4 | 8.6 | STORE DMA가 더함 (`_sr`) |
| **EVTA conv 52개 (`convolution_wo_tr`)** | 52 | **140.7** | **8.0** | 전체 9.88 ms |
| fc, CPU | 1 | 37.3 | 2.1 | EVTA |
| relu, CPU | 16 | 31.4 | 1.8 | conv의 requantize에 |
| max pool, CPU | 1 | 21.6 | 1.2 | STORE DMA (`_sp`) |
| VTA buffer 할당 / 해제 | 208 | 16.1 | 0.9 | 재사용 |
| 그 밖 (평균 pool, 양자화, flush 등) | | 9.9 | 0.6 | |

- **첫 conv 하나가 3분의 2다.** 7 × 7, 3 → 64 채널(118 Mops)을 CPU에서 한 번에 한 곱씩 계산한다.
- **EVTA conv 52개는 140.7 ms(7,938 Mops, 56 GOPS)다.** 이것만 보면 지금의 9.88 ms(전체)와 14배 차이다.
- **첫 conv를 빼도 597 ms다.** 나머지 CPU 일(변환, add, fc, relu, pool)이 456 ms로 EVTA 시간의 3배가 넘는다. Resnet18에서 먼저 한 일(§2 아래, [resnet18_optimization.md](resnet18_optimization.md))이 바로 이것을 EVTA로 옮긴 것이다.

**첫 conv를 다르게 돌리는 길 (처음 판에 있던 것과 없던 것)**

처음 판의 컴파일러는 입력 채널이 16의 배수인 conv만 EVTA로 보낸다(`VTASave.cpp` `saveConvolutionInst`의 `srcDims[3] % 16 == 0`). 그래서 3채널인 첫 conv를 EVTA로 보내는 옵션은 없다. 채널을 0으로 채워 16채널로 만드는 코드는 있었지만 BNN 빌드(`VTA_BNN`)에서만 쓰였다.

| 첫 conv | 처음 판에<br>있나 | 첫 conv<br>ms | 1장<br>ms | 380 MHz 판<br>ms | 결과 |
|---|---|---|---|---|---|
| CPU int8 (`nonvtaconvolution`), Resnet50의 기본 | 있음 | 1,159.0 | **1,757** | 1,743 | 281 맞음 |
| CPU float (`convolutionFloat`),<br>`VTASkipQuantizeNodes.txt`로 양자화에서 뺌<br>(ETRI가 Resnet18에 쓰던 옵션) | 있음 | 1,538.3 | 2,142 | 2,128 | 971 (틀림) |
| EVTA, 16채널로 0 채움<br>(10-29 commit `7d15263`의 8줄을 얹음) | **없음** | 약 16.9 + 6.8<br>(conv는 EVTA 53개와 52개의 차,<br>+ 입력 복사) | **632** | 614 | 281 맞음 |

- **float 옵션은 더 느리고 결과가 틀렸다.** 뺄 노드 이름(`_Sub`, `_Div`, `_net_conv1_Conv__2`)은 Resnet18의 목록을 본떠 정했다. 틀린 까닭은 찾지 않았다.
- **첫 conv를 EVTA로 보내면 632 ms다.** 이 고침은 이 작업의 첫 컴파일러 변경(10-29)이고, 있던 0 채움 코드를 BNN이 아닐 때도 쓰게 한 것이다. EVTA conv 53개 157.5 ms, 나머지 474 ms는 CPU다(add 151.4, layout 변환 203.9, fc 37.4, relu 31.3, max pool 21.7 등).
- **Resnet18에서는 float 첫 conv가 76.7 ms였다**(10-26, [evta_runtime_aot.md](evta_runtime_aot.md) §3). 그것은 CPU 연산을 고친 10-19의 vtalib(`cd5590c`)으로 잰 값이고, 처음 판의 vtalib에서는 같은 모양의 conv가 1.5 초다.

```bash
# PC (nestc-build 컨테이너): 옛 컴파일러 빌드, bundle 생성, 보드용 cross build
# (gen_sq.sh / xb_sq.sh: float 첫 conv, gen_c0.sh / xb_c0.sh: 첫 conv를 EVTA로. conv0_evta.patch를 얹은 상태로 남아 있다)
../nestc_hwver/first_37a0d57/cfg.sh     # model-compiler, image-classifier (하위 모듈은 지금 tree에서 복사)
../nestc_hwver/first_37a0d57/gen.sh     # Debug2_remote/r50tv/resnet50.cpp, .weights.bin
../nestc_hwver/first_37a0d57/xb.sh      # vtabundles_xcmpl/hw/Resnet50Test/vtaCaffe2Resnet50Bundle_first (xbt.sh: 문장별 시간)
# 보드 (/home/xilinx/JO/first_r50tv, root): ETRI 판을 올리고 5번
vtabundles_xcmpl/hw/script/load_bit.sh zcu102_1x16_i8w8a32_16_16_19_18.bin
OMP_NUM_THREADS=1 RUNS=5 ./vtaCaffe2Resnet50Bundle_first <tree>/glow/tests/images/imagenet/cat_285.png
```

옛 소스 dir(`../nestc_hwver/first_37a0d57`, 빌드 포함 git에 없음)과 보드의 `first_r50tv/`는 남겨 두었다. 실행 뒤에는 기본 bitstream을 다시 올렸다.

### 2.1 Resnet18의 기능이 들어간 뒤 (11-05)

같은 실행 파일을 systolic 비트스트림 네 개에서 차례로 돌렸다.

| SAVTA 시간 (`_sysprof`) | `sa_400mhz`<br>ms | `alu1_epr`<br>ms | `bias`<br>ms | `rq`<br>ms | 합<br>% |
|---|---|---|---|---|---|
| Resnet18 (3,628 Mops) | 26.43<br>(137 GOPS) | 24.89 | 24.15 | **23.05**<br>(157 GOPS) | −12.8 |
| **Resnet50 (8,174 Mops)** | 125.56<br>(65 GOPS) | 120.27 | 118.58 | **113.36**<br>(72 GOPS) | −9.7 |

| 추론 한 장 (`_systimed`) | `sa_400mhz`<br>ms | `rq`<br>ms | SAVTA 밖 (`rq`)<br>ms |
|---|---|---|---|
| Resnet18 | 28.84 | 25.53 | 2.3 |
| **Resnet50** | 160.27 | 147.92 | **33.4** |

- 하드웨어 세 단계는 Resnet50에서도 효과가 있었다(SAVTA −12.2 ms). 하지만 GOPS가 Resnet18의 절반 이하였다.
- 원인은 하드웨어가 아니라, Resnet18에 없던 모양이었다.
  1. **1×1 conv(bottleneck):** 3×3 conv 16개는 178–192 GOPS(이론의 90 % 이상)인데, 1×1 conv 36개는 27–69 GOPS다. SAVTA 113.4 ms 가운데 약 87 ms가 1×1이다. 1×1은 GEMM 대비 LOAD가 커서, 그때 schedule(기본 vt 1, 14×14)로는 LOAD가 숨지 않는다.
  2. **res2_0 residual이 합쳐지지 않음:** residual 16개 중 15개는 SAVTA 한 호출(`convolution_wo_tr_res`)이었다. res2_0(56×56×256, 두 입력이 모두 conv)만 CPU `elemadd` 17.9 ms + `relu` 9.3 ms = **27.2 ms**였다. SAVTA 밖 33.4 ms의 대부분이다.
  3. **나머지 CPU:** fc 2.7 ms(2048 → 1000, SAVTA fc 조건 밖), avgpool 0.92 ms(7×7 평균은 ALU에 나눗셈이 없어 CPU), conv0 입력 복사 1.39 ms

## 3. 소프트웨어: Resnet50 모양에 맞추기 (11-05 ~ 11-10)

### 3.1 ① res2_0 residual 합치기 (`VTASave.cpp` `findResidualFusions`, vtalib `convolution_wo_tr_res`)

- **왜 안 합쳐졌나:** relu의 출력 scale(1/16)이 elementadd 출력(1/8)과 달랐다. 합치는 조건이 "같은 scale"이었다.
- **함께 찾은 결함:** CPU `relu`는 이때 `int8_t v *= 2`로 scale을 맞췄다. 그래서 64 이상이 음수로 넘어갔다(wrap).
- **어떻게:**
  - 이제 sO / sO' = 2^q(q = 0–7)도 합친다. vtalib `sumRelu`를 bool에서 int로 바꿨다: 0 없음, 1 relu, 1 + q는 relu 뒤 << q(ALU SHR에 음수 imm) 뒤 MIN 127이다.
  - q > 0이면 requantize 대신 ALU 명령으로 한다. 반올림 shift와 왼쪽 shift를 한 번에 할 수 없기 때문이다.
  - 예전 번들은 0 / 1을 넘기므로 그대로 돈다.
  - CPU `relu`(generic, x86)는 127에서 자르게 고쳤다.
- **검증:** `EVTA_RES_CHECK=1`로 Resnet50의 합친 호출 16개와 conv0 + pool이 모두 0 differ였다. 분류도 그대로다. Resnet18 번들은 다시 생성해도 byte 단위로 같다.

| Resnet50 (`rq`) | 전<br>ms | 후<br>ms |
|---|---|---|
| 추론 한 장 | 147.92 | **122.46**<br>(−25.5, −17 %) |
| SAVTA 시간 | 113.36 | 115.27<br>(res2_0 elemadd + relu가 SAVTA로, +1.9) |

### 3.2 ② Resnet50 모양의 schedule (`include/Backends/VTA/VTASchedules.h`)

- **왜:** `VTASchedules.h`에는 Resnet18 모양만 있었다. 그래서 Resnet50의 1×1 conv 36개와 3×3 일부가 기본값(virtual thread 1, tile 14×14)으로 돌았다. virtual thread가 1이면 다음 입력 채널의 LOAD가 앞 GEMM을 기다린다.
- **참고한 것:** TVM VTA(`tvm/vta/python/vta/top/vta_conv2d.py`)는 층마다 AutoTVM으로 tile_h / w / ci / co와 virtual thread(`oc_nthread`, `h_nthread` 1–2)를 찾고, 미리 찾은 값(TopHub log)을 쓴다. 같은 방식으로 보드에서 찾았다.
- **어떻게:**
  - vtalib-systolic에 `EVTA_SCHED=<H>,<W>,<C>,<KN>,<K>,<stride>:<vt>,<tileH>,<tileW>[;...]`(실행할 때 schedule 바꾸기)와 `EVTA_SCHED_LOG=1`을 넣었다.
  - 모양마다 후보(virtual thread 1 / 2 × 출력을 나누는 tile, inp 반쪽 1024 · acc 2048 entry 안, 최대 16개)를 `_sysprof`로 재어 가장 빠른 것을 골랐다.
- **결과:** 거의 모든 모양에서 virtual thread 2와 큰 tile이 이겼다.

| 모양 | 새 schedule<br>(vt, tileH, tileW) | 호출 하나<br>% |
|---|---|---|
| 1×1, 56×56 | (2, 8, 56) | −48 ~ −61 |
| 28×28 | (2, 7, 28) | −45 |
| 14×14 | (2, 7, 14) | −30 |
| 7×7 | (2, 7, 7) | −23 |

- **검증:** 같은 실행 파일에서 기본 schedule과 새 schedule의 `EVTA_DUMP_CONV` 106개가 같다.
- **처음 확인의 실수:** 처음에는 `EVTA_SCHED`가 없는 실행 파일의 dump로 비교해서 무효였다. 다시 확인하니 출력이 7×7보다 작은 conv에서 vt 2가 틀렸다. 이 문제는 VGG16에서 드러났고 Resnet50에는 그런 conv가 없다. 고친 내용은 [vgg16_optimization.md](vgg16_optimization.md) §3.3에 있다.

| (`rq`, single) | 전 | 후 |
|---|---|---|
| Resnet50 SAVTA ms | 115.27<br>(71 GOPS) | **78.08**<br>(105 GOPS) |
| Resnet50 추론 ms | 122.46 | **85.71** |

11-05 하루, 두 단계(① + ②)로 147.9 → 85.7 ms(−42 %)가 됐다.

### 3.3 ④ fc를 SAVTA로 (vtalib `fc_evta_plan`, `fc_packed_cpu`)

- **왜:** Resnet50 fc(2048 → 1000, shift 7)는 chunk당 출력 블록이 4개다(wgt 반쪽 512 entry / 입력 블록 128). 그래서 SAVTA fc의 "chunk당 ≥ 8 블록" 조건에서 빠져 CPU 2.69 ms였다. 이 조건은 HLS GEMM의 acc hazard 때문이다(`gemm_fc`는 같은 acc가 g uop마다 다시 온다).
- **어떻게:**
  - VTASave는 크기와 상관없이 `fullyconnected_evta_packed`를 낸다.
  - systolic vtalib `fc_evta_plan`은 systolic 비트스트림에서는 1블록부터 받는다(systolic RMW에 forwarding이 있어 hazard가 없다).
  - plan이 맞지 않으면(HLS GEMM, 또는 다른 vtalib) packed weight로 CPU에서 같은 반올림과 clip으로 계산한다(`fc_packed_cpu`, 두 vtalib).
- **검증:** `EVTA_RES_CHECK` fc 3개(2048 → 1000, 512 → 512, 512 → 10)가 0 differ였다.

| | 전<br>ms | 후<br>ms |
|---|---|---|
| fc | 2.69 (CPU) | 0.44 (SAVTA) |
| 추론 | 85.69 | **83.40** |
| SAVTA | 78.04 | 78.48 |

### 3.4 검증 중 찾은 vtalib 결함: bias entry가 thread 1을 덮음 (§7.19 ⑤)

- **발견:** VGG16을 HLS 비트스트림으로 돌리다 찾았다([vgg16_optimization.md](vgg16_optimization.md) §3.5).
- **원인:** `conv_kernel`은 bias를 thread 0의 tile 바로 뒤에 LOAD한다. 그런데 `nFilterinLoop`를 정할 때 그 자리를 빼지 않아, tile이 acc 절반을 꽉 채우면 bias가 thread 1의 첫 행을 덮었다.
- **수정:** 두 vtalib에서 bias 자리를 빼고 `nFilterinLoop`를 정한다.
- **확인:** HLS와 systolic의 3회 dump가 Resnet50 159개 모두 같다. systolic(bias reset 있음)에서는 원래 계산이 같았다.

### 3.5 ⑥ conv0 입력 복사를 conv와 겹침 (vtalib `InputStream`, `preprocess_conv0pack_stream`)

- **왜:** conv0 입력 복사(float quantize + 7×7/2 packing, 224×224×3 → 115×112×48)가 OMP 1에서 1.42 ms였다.
  - 보드에서 따로 재 보니 quantize만 0.47 ms, packing만 0.44 ms, 같은 크기 memset 0.06 ms였다.
  - DRAM이 아니라 NEON 명령 수가 한계였다(A53은 128-bit 연산이 2 cycle).
  - 명령을 다듬어도 1.25 → 1.14 ms 정도였다.
- **어떻게:** 줄이지 않고 숨겼다.
  - pynq driver `Run`을 `RunStart` + `RunWait`로 나눴다.
  - replay가 run마다 hook을 부른다.
  - conv0을 tile 행마다 run으로 나눠, run i가 도는 동안 CPU가 행 i+1의 입력을 채운다(double buffering).
- **검증:** systolic(stream 켬 / 끔)과 HLS의 3회 dump가 전날 기준과 같다(159개).

| | 입력 복사 + conv0<br>ms | 추론<br>ms |
|---|---|---|
| stream 끔 | 1.42 + 3.31 | 83.41 |
| stream 켬 | 3.56 | **82.21** |

conv0이 0.25 ms 늘어난 것은 대부분 첫 run 전에 채우는 첫 행 묶음(115행 중 19행)이다.

### 3.6 conv DMA 묶기 (§7.29, vtalib-systolic `EVTA_CONV_BURST`)

- **왜:** Resnet50 1×1 conv의 LOAD / STORE가 짧은 전송으로 쪼개져 있었다.
  - weight는 K 블록마다, 스레드마다 256 byte짜리 행으로 나뉘었다. DRAM 배치가 [출력 블록][K 블록]이라, K 블록 하나의 출력 블록들이 떨어져 있기 때문이다.
  - 입력 / 출력 tile은 메모리에서 연속인데도 행 단위로 전송됐다.
  - load / store 모듈은 행마다 따로 전송해서, 짧은 행이 많으면 DRAM 지연이 그대로 드러난다.
- **어떻게:**
  - 1×1 conv(residual / pool / depthwise 제외)는 첫 입력 채널 블록에서 스레드의 weight 전체를 한 번에 LOAD한다(행 하나가 cBlocks × 256 byte). GEMM은 channel + kernel × cBlocks에서 weight를 읽는다(`gemmop_mxn` `wgt_kernel_factor_`).
  - LOAD / STORE의 행들이 DRAM과 SRAM 모두에서 연속이면 한 행으로 합친다.
  - 폭이 이미지 폭과 같은 tile은 출력 블록 전부를 STORE 하나로 보낸다.
- **검증:** `EVTA_DUMP_CONV` 106개가 burst 0 / 1에서 byte 단위로 같다. 분류는 281이다.

| | burst 0 | burst 1 |
|---|---|---|
| SAVTA 호출 합 ms<br>(conv median) | 79.79<br>(103 GOPS) | **67.17**<br>(123 GOPS) |
| 추론 ms | 82.20 | **69.56** |

Resnet18(3×3이 대부분, −0.8 ms)보다 효과가 훨씬 컸다. Resnet50은 1×1 conv가 SAVTA 시간의 대부분이기 때문이다.

**이때의 시간 분해(11-10, single, OMP 1, 69.56 ms):**

| 항목 | 시간<br>ms | 어디서 |
|---|---|---|
| `convolution_wo_tr` (residual 없는 conv) | 36.30 | SAVTA |
| `convolution_wo_tr_res` (conv + elemadd + relu, 16개) | 27.28 | SAVTA |
| `convolution_wo_tr_pool` (conv0 + maxpool) | 3.56 | SAVTA |
| avgpool | 0.95 | CPU (ALU에 나눗셈 없음) |
| VTABufferInvalidate | 0.79 | CPU |
| fc (SAVTA) | 0.44 | SAVTA |
| softmax (float) | 0.06 | CPU |

SAVTA가 97 %다. CPU에 남은 것은 avgpool과 invalidate 정도였다.

## 4. 다른 모델 일에서 온 것, torchvision 모델 (11-14 ~ 11-26)

이 기간에는 DeiT, MobileNetV2, DPU 비교를 위한 일에서 넣은 기능이 Resnet50에도 들어갔다.

| 바꾼 것 | 왜 / 어떻게 | Resnet50<br>1장 ms | Resnet50Tv<br>1장 ms |
|---|---|---|---|
| avgpool을 SAVTA로<br>(`-vta-evta-avgpool`,<br>[evta_isa_ext.md](evta_isa_ext.md) §8.12) | 7×7 평균을 identity GEMM 합 + ALU ADD 한 번 + MUL 한 번(rq)으로 한다. ALU 확장(MUL)이 있는 판에서만 돈다. bit-exact | 72.04 →<br>71.20<br>(380 MHz 판) | – |
| ALU 확장 판 `_alux` 400 MHz<br>([evta_isa_ext.md](evta_isa_ext.md) §8.13) | vector loop / requantize에 register를 더해 400 MHz를 맞췄다. 380 MHz 판과 비교 | 71.28 →<br>68.82 | – |
| `EVTA_LOAD_AHEAD=2`<br>([evta_load_ahead_guide.md](evta_load_ahead_guide.md)) | 한 SAVTA run 안에서 다음 filter 묶음 / tile의 첫 LOAD가 앞 GEMM의 token을 받아 먼저 간다. 1×1 conv의 weight는 그대로 둔다. 1×1이 많은 Resnet50에서 효과가 크다 | 68.85 →<br>**65.41** | – |
| schedule 다시 찾기<br>([evta_sched_search.md](evta_sched_search.md)) | DMA 묶기와 LOAD 앞당기기 뒤의 모양별 schedule을 다시 찾았다(모양 23개, 바뀐 것 5개). 예: 1×1 stride 2 downsample (2, 7, 28) → (2, 2, 28) 2.51 → 1.58 ms | 65.46 →<br>64.18 | – |
| calibration 200장,<br>첫 conv 반올림 결함<br>([evta_calib_images.md](evta_calib_images.md)) | 첫 conv의 bias에 `-vta-round-shift` 항(2^(shift−1))이 빠져 있었다. 시간이 아니라 정확도를 고친 것이다. ImageNetV2 top-1 44.66 → **52.92 %** | 64.18 →<br>64.59 | – |
| torchvision 모델<br>([evta_dpu_compare.md](evta_dpu_compare.md) §4) | DPU와 같은 float 모델로 견주려고 `Resnet50TvTest`를 더했다. 처음 68.39 ms(`_alux3`), Caffe2보다 3.9 ms 느렸다 | – | 68.39 |
| torchvision 모델의 CPU 일을 SAVTA로<br>([evta_dpu_compare.md](evta_dpu_compare.md) §6.5) | 입력 전처리(mean / std, 제자리 elemsub / elemdiv) 2.87 ms를 conv0 입력 복사의 채널별 표로, layer4.0의 relu(출력 scale이 입력의 2배) 1.80 ms를 conv epilogue(CLIP + 반올림 shift)로 | – | 68.41 →<br>**63.68** |
| 호출마다 CPU 시간<br>([mobilenetv2_optimize_sw_hw_allmodels.md](mobilenetv2_optimize_sw_hw_allmodels.md) §6, §8.1) | buffer 주소 조합마다 replay 명령 사본, thread별 buffer pool, 다음 replay 짐작 | 64.48 →<br>63.33 | 63.75 →<br>62.86 |
| bundle 다시 만듦, int8 입력<br>(같은 문서 §8.3) | SAVTA만 읽는 출력의 invalidate 빼기(`-vta-skip-evta-invalidate`), main이 `.i8` 입력을 넘김 | 64.48 →<br>**62.27** | 63.75 →<br>**61.73** |
| 1×1 weight 한 LOAD<br>(`EVTA_WGT_FIT`, 같은 문서 §7) | 1×1 conv의 thread weight가 wgt 몫을 넘으면 thread 수를 줄여 한 번에 LOAD한다. multi4(몫 512 entry)에서만 효과가 있다(혼자 −3.5 %). single(1024 entry)은 잡음 안 | 그대로 | 그대로 |

- 같은 Resnet50(Caffe2)이라도 줄마다 실행 파일과 측정 날이 달라 "전" 값이 이전 줄의 "후"와 1–3 % 다르다.
- 정확도를 바꾼 것은 calibration 한 줄뿐이다. torchvision 모델의 CPU 일을 SAVTA로 옮길 때 layer4.0 downsample conv의 dump 2개만 바뀌었다. 새 dump는 옛 dump에 `(max(x, 0) + 1) >> 1`을 한 것과 같고, 결과(281, 0.832588)와 정확도(75.29 %)는 그대로다.

## 5. 하드웨어로 GEMM 키우기 (12-01 ~ 12-09)

11-26에 Resnet50의 시간은 SAVTA가 정했다(CPU 일 1 ms 안팎). 그래서 그 뒤에는 하드웨어를 키웠다. bundle과 컴파일러는 그대로이고, 하드웨어와 vtalib만 바뀌었다.

| 판 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | Resnet50Tv<br>1장 ms | fps | GOPS | 가동률<br>% |
|---|---|---|---|---|---|---|---|
| A `_alux3_dma2`<br>(RTL load / store) | 256 | 400 / 400 | 204.8 | 56.48 | 17.7 | 145 | 71 |
| C `p2c2`<br>(두 픽셀 × 배열 둘) | 1,024 | 391.7 / 391.7 | 802.2 | 36.64 | 27.3 | 223 | 28 |
| G `2clk`<br>(GEMM 2배 클럭) | 512 | 278.1 / 556.25 | 284.8 | 47.65 | 21.0 | 172 | 60 |
| U `2clk _w2u`<br>(wgt HP 2개, uop LOAD) | 512 | 290 / 580 | 297.0 | 44.50 | 22.5 | 184 | 62 |
| B `2clka`<br>(비동기 다리) | 512 | 403.1 / 579.4 | 296.7 | 42.28 | 23.7 | 193 | 65 |
| B + bias 재사용<br>+ schedule | 512 | 403.1 / 579.4 | 296.7 | 41.34 | 24.2 | 198 | 67 |
| K2 363<br>(32 × 16) | 1,024 | 363.4 / 522.2 | 534.8 | 29.84 | 33.5 | 274 | 51 |
| K2 bn<br>(이전 single 기본) | 1,024 | 403.1 / 579.4 | 593.3 | 27.85 | 35.9 | 294 | 50 |
| 2b(32 × 32)<br>O2 첫 vtalib | 2,048 | 403.1 / 579.4 | 1,186.6 | 22.86 | 43.7 | 358 | 30 |
| 2b + 두 반쪽 명령 하나,<br>커널 수 2배 | 2,048 | 403.1 / 579.4 | 1,186.6 | 21.82 | 45.8 | 375 | 32 |
| **2b + reset uop 하나**<br>**(single 기본)** | 2,048 | 403.1 / 579.4 | 1,186.6 | **21.28** | **47.0** | **384** | 32 |

- **클럭당 MAC:** 밖(SAVTA) 클럭 한 번의 MAC으로, DPU(데이터 클럭 281 MHz당 2,048 MAC)와 같은 기준이다. GEMM이 자기 클럭에서 도는 판(2clk, 2clka 이후)은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열의 MAC × 2로 적었다(실제 비: 2clk 2.0, 2clka 1.44). **peak는 실제 GEMM 클럭으로 계산했다**(2 × GEMM 배열의 MAC × GEMM 클럭). GOPS = 8.178 GOP × fps, 가동률 = GOPS / peak.
- **top-1(ImageNet val):** A부터 K2 bn까지는 conv dump가 같아 76.15 → 75.29 %(−0.86 %p)다. 2b 세 줄은 weight −128을 −127로 잘라 출력이 바뀐다. val 앞 10,000장에서 K2 75.54 → 2b 75.50 %다. C(p2c2)는 입력 x를 −127로 잘라 출력이 조금 달라 재지 않았다.
- **측정:** OMP 1, `run_prof.sh -n 25`(× 4), 판을 번갈아 2번 평균. 줄마다 같은 날 쟀지만 줄끼리는 날이 다를 수 있다(1 % 안팎). 원자료: [evta_perf_latest.md](evta_perf_latest.md) §0, [evta_gemm_2clk.md](evta_gemm_2clk.md) §9–10, [evta_gemm_32x32.md](evta_gemm_32x32.md) §4–5, §7.

- **A → 2b: 56.48 → 21.28 ms(2.65배).** 가장 큰 몫은 32 × 16(K2, −28 %)과 32 × 32(O2, −18 %)이다. Resnet50은 GEMM이 많은 모델이라 GEMM을 키운 만큼 잘 줄었다.
- **가동률은 71 → 32 %로 떨어졌다.** GEMM이 빨라질수록 GEMM 밖(ALU, LOAD / STORE, 명령, run 시작 / 끝)의 몫이 커진다(§5.7).
- **p2c2(C)는 기본으로 하지 않았다.** x를 −127로 잘라 출력이 조금 다르고, DeiT가 느리고, multi4에 들어가지 않는다. 같은 MAC(1,024)의 K2 bn이 27.85 ms로 더 빠르다.

![GEMM 키우기](figs/r50_hw_04_gemm.svg)

- **그림:** A에서 2b까지 GEMM 배열의 변화다(§5.2–5.4). ms는 위 표의 Resnet50Tv 1장, %는 바로 앞 판 대비다. B의 값은 bias 재사용과 schedule을 넣은 41.34 ms다.

**이렇게 키운 GEMM(2b)을 DPU B4096의 계산부와 견주면** 뼈대(곱셈 DSP 512개, DSP 하나에 곱 둘, 약 570 MHz의 빠른 클럭)와 최대 연산 속도는 거의 같고, 곱셈기를 늘린 방향이 다르다. 그림은 packing으로 생기는 둘째 곱을 점선의 16 × 16 GEMM으로 옆에 그렸다. DPU는 픽셀 하나씩을 따로 맡는 16 × 16 넷(세로로 나란히, 서로 더하지 않음)이 GEMM 클럭 두 번에 픽셀 8개를 하고, 우리는 16 × 16 넷이 32 × 32 GEMM 하나처럼 돈다(위아래는 실제 배열 둘, 좌우는 packing). 둘 다 GEMM 클럭(곱셈 DSP가 도는 클럭. DPU에서는 AMD 문서의 "DSP 2배 클럭") 한 번에 1,024 MAC이고, 그림 가운데의 띠는 같은 시간(DPU의 데이터 클럭 한 주기 3.56 ns)에 두 클럭을 놓아 클럭의 차이만 보인다. 표와 설명은 [evta_dpu_compare.md](evta_dpu_compare.md) §2.2에 있다.

![DPU B4096의 conv 계산부](figs/dpu_cmp_01_dpu_gemm.svg)

![SAVTA 1개의 GEMM](figs/dpu_cmp_02_evta_gemm.svg)

- **DPU B4096:** 픽셀 4 × 입력 16채널 × 출력 16채널 = 1,024 MAC을 GEMM 클럭 562 MHz마다 한다(데이터 클럭 281 MHz로 세면 픽셀 8, 2,048 MAC). weight 하나를 한 행의 이웃 픽셀 8개가 같이 쓴다. 1,024 = DSP 512개 × packing 2이다. 우리 이름으로는 p2c2(DSP 하나에 픽셀 둘 × 배열 둘)에 2clk(2배 클럭)를 더한 모양이다. 내부 회로는 공개되지 않아 PG338의 병렬도와 2배 클럭, WP486의 packing에서 셈한 그림이다(배열을 나눈 법과 픽셀 순서는 추정).
- **SAVTA 1개(2b부터 `_st03j`까지 같은 배열):** 픽셀 1 × 입력 32채널 × 출력 32채널 = 1,024 MAC(DSP 512개 × packing 2)을 GEMM 클럭 579.4 MHz마다 한다. 입력값 하나를 출력 32채널이 같이 쓴다. 위 그림의 B(GEMM만 빠른 클럭), K2(배열 둘), 2b(DSP 하나에 weight 둘)가 모인 모양이다.
- **DSP 하나에 곱 둘을 넣는 방향이 반대다.** DPU는 같은 weight에 픽셀 둘(추정), 우리는 같은 입력에 weight 둘이다. 그래서 weight −128을 −127로 자르는 제한이 우리 쪽에만 있다(§5.4).
- **다 못 쓰는 경우도 다르다.** DPU는 폭이 8보다 좁은 층(7 × 7은 7 / 8), 우리는 채널이 32의 배수가 아닌 곳(conv0, depthwise)이다.

### 5.1 RTL load / store DMA와 uop LOAD 합치기 (12-01 / 02, [evta_dma.md](evta_dma.md))

- **왜:** HLS load / store 모듈은 DMA 행마다 쓰기 응답과 다음 주소를 기다렸다. 비용 모델로 보면 Resnet50 1장 SAVTA 시간 가운데 load / store 기다림이 8.32 ms(14 %)였다.
- **어떻게:** load / store를 RTL DMA(`rtl/load_dma.v`, `store_dma.v`, Makefile `DMA=2`)로 바꿨다. 행을 이어서 내보내고, 여러 요청을 한꺼번에 띄운다(outstanding 16).
- **uop LOAD 합치기(`EVTA_UOP_MERGE`):** compute 모듈은 uop LOAD(HLS `memcpy`)를 끝낸 뒤 다음 명령으로 간다. GEMM / ALU 명령마다 하나씩 나가서 Resnet50은 1장에 2,832번 DDR 지연을 기다렸다. 같은 run의 앞 uop LOAD와 SRAM · DRAM이 이어지면 새 명령을 만들지 않고 앞 LOAD를 늘린다. 2,832 → 71번이 됐다.
- **검증:** conv dump가 7개 모델 모두 `_alux3`와 같다.

| Resnet50 1장 | HLS load / store<br>ms | RTL load<br>ms | RTL load + store<br>ms | 합계 변화<br>% |
|---|---|---|---|---|
| Resnet50 | 59.29 | 55.23 | **54.75** | −7.7 |
| Resnet50Tv | 58.71 | 54.70 | **54.22** | −7.6 |

- uop LOAD 합치기는 `_dma2`에서 Resnet50 59.20 → 58.17, Resnet50Tv 63.17 → 62.18 ms다(100번 실행 평균이라 첫 실행이 들어가 위 표보다 크다).

### 5.2 GEMM을 2배 클럭에, 비동기 다리 B (12-03 ~ 06, [evta_gemm_2clk.md](evta_gemm_2clk.md))

- **왜:** 16 × 16 GEMM 하나를 400 MHz보다 빠르게 돌리려면 GEMM만 따로 빠른 클럭에 두는 것이 가장 싸다(DSP를 늘리지 않는다).
- **어떻게, 순서대로:**
  1. **G(278.1 / 556.25 MHz):** GEMM을 SAVTA 클럭의 정확히 2배에 두고, BRAM을 클럭 사이 다리로 썼다. RTL uop loop 확장기(`sa_uexp`)가 GEMM 클럭에서 uop을 낸다. 600 MHz는 못 맞추고 278 / 556에서 맞췄다. Resnet50Tv 56.48 → 47.65 ms(−15.6 %).
  2. **U(290 / 580):** wgt LOAD를 HP 포트 2개로 나누고, compute의 uop LOAD가 GEMM을 기다리지 않게 했다. 44.50 ms.
  3. **B(403.07 / 579.41):** GEMM 클럭을 SAVTA 클럭과 비동기로 하고(`gemm_2clka`, LUT RAM 요청 / 응답 ring), 밖 클럭을 400 MHz대로 되돌렸다. ALU와 load / store가 빨라져 42.28 ms. 2-clock 기준판이 됐다.
  4. **bias 재사용(`EVTA_BIAS_KEEP`):** conv bias와 depthwise shift를 tile 사이에 acc에 남겨 다시 LOAD하지 않는다. 42.28 → 42.16 ms.
  5. **B에서 schedule 다시 찾기:** `sched_search.py`로 Resnet50 / Tv의 모양 8개가 바뀌었다(conv0은 1, 8, 28). `VTASchedules.h`에 넣고 bundle을 다시 만들었다. 42.19 → 41.34 ms(−2.0 %).
- **검증:** 7개 모델 conv dump 1,267개가 판마다 같다. 새 schedule은 `EVTA_SCHED`로 dump 212개가 bundle의 schedule과 같다.
- **보드에서 찾은 결함 셋:** insn bit-field packing, BRAM `Assume_Synchronous_Clk`, 빠진 multicycle([evta_gemm_2clk.md](evta_gemm_2clk.md) §4).

### 5.3 32 × 16 GEMM(K2) (12-07, [evta_gemm_32x32.md](evta_gemm_32x32.md) §2)

- **왜:** 0단계 추정(`gemm32_est.py`)으로 Resnet50Tv의 SAVTA run 합이 32 × 16에서 37.85 → 23.72 ms(−37 %)였다. Resnet50은 입력 채널이 많은 1×1 / 3×3 conv가 대부분이라 입력 블록 짝의 몫이 크다.
- **어떻게:**
  - inp entry를 256 bit(입력 32채널)로 넓히고, 16 × 16 배열 둘이 입력 블록 짝을 한 step에 계산한다.
  - uop bit 61(kp / wgt2)이 짝 step을 표시한다. vtalib `evtaK2`가 입력 블록을 짝짓는다.
  - int32 덧셈은 넘침까지 결합법칙이 성립해 acc + (위 + 아래) = acc + 위 + 아래이므로 출력 byte가 같다.
- **K2 bn:** 먼저 363 / 522 MHz로 보드에 올리고(29.84 ms), 비동기 다리의 요청 ring을 좁혀(`G2ABN=1`) B와 같은 403 / 580에서 맞췄다(27.85 ms, B 대비 −32.6 %).
- **schedule:** K2 판에서 다시 찾아도 conv 합의 차이가 0.3 % 이하라(Resnet50Tv 26.878 → 26.804 ms) 그대로 두었다.

### 5.4 32 × 32 GEMM 2b(K2 + O2, DSP 패킹) (12-07 / 08, [evta_gemm_32x32.md](evta_gemm_32x32.md) §3–4)

- **무엇:** K2의 16 × 16 배열 둘에서 DSP 하나에 weight 둘(커널 k와 k + 1)을 19 bit 간격으로 넣는다. 한 step이 입력 32 × 출력 32채널이다. DSP는 K2와 같은 512개다.
- **acc / out 반쪽:** 커널 k는 아래 반쪽, k + 1은 위 반쪽(주소 bit 11)에 쓴다.
- **weight −128:** DSP 패킹 때문에 쓸 수 없다. load DMA가 weight를 SRAM에 쓸 때 −127로 바꾼다(`_o2pkh`). Resnet50Tv는 −128 weight가 있어 conv dump 212개 중 160개가 바뀐다. top-1은 val 앞 10,000장에서 75.54 → 75.50 %다. Resnet50(Caffe2)에는 −128이 없어 출력이 같다.
- **보드:** 7개 모델 conv dump 1,267개가 K2 판에서 weight만 −127로 자른 것(`EVTA_WCLIP=1`)과 같다.

| 1장 ms | K2 bn<br>403 / 580 | 2b O2 끔<br>403 / 580 | **2b O2 켬**<br>403 / 580 | K2 대비<br>% |
|---|---|---|---|---|
| Resnet50 | 28.53 | 28.62 | **23.60** | −17.3 |
| Resnet50Tv | 27.87 | 27.96 | **22.86** | −18.0 |

- O2를 끄면 K2와 같다. DSP 패킹과 더 긴 weight 채우기(18 → 21 cycle)의 손해가 보이지 않는다. 이득은 모두 O2가 출력 채널 방향 GEMM step을 반으로 줄인 몫이다.

### 5.5 vtalib: 두 반쪽을 명령 하나로, O2에서 커널 수 2배 (12-09, [evta_gemm_32x32.md](evta_gemm_32x32.md) §5)

- **두 반쪽을 명령 하나로(`EVTA_O2_MERGE`):** reset, bias reset, 잔차 GEMM, ALU의 uop kernel 안에 uop을 반쪽마다 하나씩 둘 넣는다. 명령 수와 명령 시작이 준다.
- **커널 수 2배(`EVTA_O2_NF2`):** acc / wgt 반쪽마다 원래 nF만큼 들어가므로 thread의 커널 수를 반쪽 용량의 2배까지 늘린다. 묶음 수가 줄어 입력 tile을 다시 LOAD하는 횟수가 준다.
- **Resnet50에서 효과가 컸다.** 다른 모델은 0–1 %인데 Resnet50은 −4.9 %다. 묶음이 여럿인 깊은 층(1×1, 512 → 2048 등)에서 입력 재LOAD가 줄었기 때문이다. Resnet50 −1.16 ms 가운데 커널 수 2배만으로 −0.91, 반쪽 합치기만으로 −0.26 ms다.

| 1장 ms | 이전 vtalib | 반쪽 합치기만 | 커널 수 2배만 | **둘 다** | % |
|---|---|---|---|---|---|
| Resnet50 | 23.60 | 23.34 | 22.69 | **22.44** | −4.9 |
| Resnet50Tv | 22.84 | 22.65 | 22.03 | **21.82** | −4.5 |

### 5.6 vtalib: reset / bias reset의 두 반쪽을 uop 하나로 (12-09, [evta_gemm_32x32.md](evta_gemm_32x32.md) §7)

- **왜:** §5.5 뒤에도 tile을 여는 reset / bias reset은 반쪽마다 uop 하나, 즉 GEMM step 둘이었다. 1×1 conv는 입력 블록이 적어 tile마다 reset step이 GEMM step에 견주어 크다.
- **하드웨어는 바꾸지 않았다.** `gemm_sa`는 O2 bit가 붙은 uop이면 reset / bias reset이라도 두 반쪽을 모두 쓰고, 반쪽마다 자기 반쪽의 bias를 읽는다. 이미 그렇게 되어 있었다.
- **어떻게:** vtalib `VTAUopPushResetO2`. 2b 판에서 `reset_acc` / `bias_reset_acc`가 O2 bit를 단 uop 하나를 낸다(`EVTA_O2_RESET=0`이면 전처럼). 시뮬레이터에 bias reset과 O2 reset을 넣어 PC에서 시험했다.
- **검증:** 2b 판과 DW2 판에서 7개 모델 dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다.
- **GEMM step:** Resnet50Tv는 1장에 −5.7 %(약 0.33M step, 579.4 MHz에서 0.56 ms)가 줄었다. 잰 시간은 −0.52 ms다. 7개 모델 가운데 Resnet50 / Tv가 가장 많이 줄었다.

| 1장 ms | 끔 | 켬 | % |
|---|---|---|---|
| Resnet50 | 22.432 | **21.905** | −2.3 |
| Resnet50Tv | 21.794 | **21.276** | −2.4 |

### 5.7 지금 SAVTA 1개의 시간은 어디에 쓰이나

§5.5 판(21.82 ms)에서 잰 분해다([evta_gemm_32x32.md](evta_gemm_32x32.md) §5). `EVTA_REPLAY_LOG=2`의 run 시간을 장마다 더하고, `EVTA_MEMEXP`로 전송을 하나씩 / 모두 뺐다.

| 항목 | Resnet50Tv<br>ms | 비고 |
|---|---|---|
| 1장 | 21.82 | |
| SAVTA run 합 | 19.20 | |
| GEMM 하한 | 9.88 | GEMM step / 579.4 MHz |
| ALU 하한 | 3.10 | ALU step / 403.1 MHz |
| 숨지 못한 전송 | 1.89 / 1.11 / 1.52 | inp / wgt / STORE |
| 나머지 | 1.82 | 명령, run 시작 / 끝, 채우기 |
| run 밖 | 2.62 | 첫 장 기록, 입력 처리. 둘째 장부터 SAVTA 호출 밖 CPU는 0.19 ms |

- GEMM 하한이 반이다. 나머지 반은 ALU 3.1, 전송 4.5, 명령 / run 1.8 ms다.
- §5.6에서 reset step이 줄어 GEMM 하한이 약 0.56 ms 줄었다.
- **상한 몇 가지:** ALU를 32 lane으로 하면 −1.55 ms, inp + wgt + STORE를 모두 숨기면 약 −4.5 ms다.

### 5.8 ALU rq 결과를 acc에도: conv requantize 3단계 → 1단계 (12-10, [evta_alu_rqacc.md](evta_alu_rqacc.md))

**왜:** residual add가 붙은 1×1 conv는 add 전에 conv 합(int32)을 acc 안에서 int8로 바꾼다. ALU SHR, MAX −128, MIN 127 세 단계이고, 각 단계가 tile 전체를 한 번씩 읽고 쓴다. ALU의 rq(반올림, shift, clip)는 결과를 out에만 써서 이 자리에 쓸 수 없었다. Resnet50Tv 2b에서 ALU 3.1 ms의 대부분이 이것이다(§5.7).

**어떻게:** ALU 명령의 빈 bit 하나를 `rq_acc`로 했다. 켜면 rq한 int8을 sign-extend해 acc에도 쓴다. vtalib-systolic은 판 이름에 `_rqa`가 있으면 SHR 한 단계 + rq clip [lo0, hi0] + `rq_acc`로 낸다. 값이 같으므로 출력 byte가 같다. HLS C 시뮬레이션(무작위 프로그램 60개)과 vtalib 시뮬레이터(396개 경우)로 확인했다.

**하드웨어 쪽 대안과 견준 것:** 자르기(MAX / MIN)를 소프트웨어에서 그냥 빼면(`EVTA_TIME_NO_CONV_CLIP=1`) 같은 속도에 ImageNet val 50,000장 75.29 → 75.30 %로 정확도도 같았다. 하지만 Glow의 int8 모델과 byte가 달라져 하드웨어 쪽을 택했다.

**single(2b + `_rqa`, 398.1 / 572.3 MHz):** 2b와 같은 옵션에 `RQACC=1`. 배선이 두 번 끝나지 않아(혼잡) 세 번째 전략(`Performance_ExtraTimingOpt`)으로 맞췄고, MMCM을 1.2 % 낮췄다.

| 모델 | 2b<br>ms | `_rqa`<br>ms | 차이<br>% |
|---|---|---|---|
| Resnet50Tv | 21.32 | **19.70** | −7.6 |
| Resnet50(Caffe2) | 21.93 | 20.36 | −7.2 |

- 1장 ms = `run_prof.sh -n 25`의 전체 시간 / 횟수(표 §0과 같은 방식), 번갈아 2번. 7개 모델 SAVTA conv dump 1,267개가 2b와 같다.

### 5.9 SAVTA 1개 1장을 DPU S와 견주기: 어디서 시간이 드나 (12-11)

**기준을 맞춘다.** DPU S의 12.51 ms(79.92 fps)는 1 thread로 계속 돌 때의 1장 시간이다. 우리 쪽의 같은 값은 `run_prof.sh`의 `THROUGHPUT 1`(2번째 장부터)이다. 표 §0의 "전체 시간 / 횟수"(19.70 ms)에는 한 번만 하는 시작 비용(아래)이 100장에 나뉘어 들어 있어 약 2.5 ms가 더 크다. 그래서 이 절은 계속 돌 때의 1장으로 견준다.

- **시작 비용(gsi, 12-11, gdb로 함수 들어가는 때를 잼):** 100장 한 번에 약 280 ms다.
  - weight 올리기 `resnet50_load_module` 약 211 ms: 상수 buffer 167개(25.6 MB)를 CMA에 잡아 복사한다.
  - 첫 장 약 74 ms(계속 돌 때보다 약 58 ms 더): SAVTA 명령 / uop 기록(replay record), activation buffer 처음 잡기.
  - 끝내기 `resnet50_destroy_module` 약 16 ms.
  - 2·3번째 장도 계속 돌 때보다 10 / 5 ms쯤 더 걸려 `THROUGHPUT`에 들어 있다(장당 약 0.15 ms).
- **입력:** 11-25부터 기본은 미리 quantize해 둔 int8 입력(`<이름>.i8`, [evta_dpu_compare.md](evta_dpu_compare.md) §6.10)이라 float → int8 quantize가 시간에 없다. float 입력(`INPUT_INT8=0`)이면 `_rqa`에서 `THROUGHPUT`이 15.83 → 16.42 ms(+0.59)다. 1·3·5 줄 앞의 2b + `_rqa`는 17.21 ms, DPU S의 1.38배다.

| 구성 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | 이론 최대일 때<br>1장 ms | 1장<br>ms | 가동률<br>% | 계산 밖 시간<br>ms |
|---|---|---|---|---|---|---|---|
| DPU S<br>(B4096 1개) | 2,048 | 281 / 562 | 1,151 | 7.12 | 12.51 | 57 | 5.39 |
| SAVTA 1개<br>2b + `_rqa` | 2,048 | 398.1 / 572.3 | 1,172 | 7.04 | 17.21 | 41 | 10.17 |

- 이론 최대일 때 1장 = 1장 연산량 ÷ peak(DPU 8.2 GOP, 우리 timed 실행 파일이 센 8.25 GOP). 가동률 = 이론 최대일 때 1장 ÷ 1장. 계산 밖 시간 = 1장 − 이론 최대일 때 1장.
- 이론 최대는 거의 같다. 차이 4.70 ms는 계산 밖 시간의 차이(10.17 대 5.39 ms)다. DPU의 층별 시간은 공개되지 않아 DPU 쪽은 합만 견준다.

**우리 1장 17.21 ms의 분해.** 문장별 시간 실행 파일(`_pcsystimed`, 25장 중 6–25번째의 중앙값)로 층별 시간을 쟀다. `EVTA_REPLAY_LOG=2`로 run마다 GEMM / ALU step 수와 DMA byte를 셌고, `EVTA_MEMEXP`로 전송을 종류별로 하나씩, 또 모두 빼고 다시 쟀다. 줄어든 시간이 "숨지 못한 전송"이다.

| 항목 | ms | 뜻 |
|---|---|---|
| GEMM 하한 | 9.30 | GEMM step ÷ 572.3 MHz. 이론 최대보다 2.26 ms 많다(아래) |
| ALU | 1.38 | GEMM과 같은 compute 단계에서 차례로 돌아 숨지 않는다 |
| 숨지 못한 전송 | 4.47 | inp 1.89, wgt 1.21, STORE 1.48(하나씩 뺀 합 4.58) |
| run 고정 비용 | 1.73 | 명령, run 시작 / 끝, tile 사이 동기. conv0 0.50, fc 0.29 포함 |
| 호출 사이 SAVTA 쉼 | 0.32 | 호출마다 CPU가 준비하는 동안 |

| 층 종류 | 수 | 이론 최대<br>ms | 실제<br>ms | GEMM<br>ms | ALU<br>ms | 숨지 못한 전송<br>inp / wgt / STORE<br>ms | 고정<br>ms |
|---|---|---|---|---|---|---|---|
| conv0 + maxpool | 1 | 0.26 | **2.27** | 1.33 | 0.23 | 0.12 / 0.04 / 0.03 | 0.50 |
| 1×1 축소(conv1) | 16 | 1.60 | 3.45 | 1.70 | 0 | **0.74** / 0.38 / 0.35 | 0.22 |
| 3×3(conv2) | 16 | 3.16 | 3.94 | 3.23 | 0 | 0.09 / 0.20 / 0.26 | 0.19 |
| 1×1 확장(conv3, 합치지 않은 것) | 4 | 0.35 | 0.92 | 0.43 | 0 | 0.02 / 0.12 / 0.28 | 0.06 |
| **residual을 합친 1×1** | 16 | 1.67 | **6.09** | 2.57 | **1.13** | **0.90** / 0.47 / 0.56 | 0.45 |
| avgpool + fc | 2 | 0 | 0.40 | 0.04 | 0.02 | 0.01 / 0.01 / 0 | 0.31 |

- 1장 DRAM 전송은 60 MB(wgt 28.1, inp 21.2, out 10.5)이다. 1장 시간으로 나누면 3.5 GB/s, HP 포트 하나(약 5.1 GB/s)보다 낮다. 평균 대역이 아니라 층마다 몰리는 때가 문제다.
- 3×3 conv는 이론 최대의 80 %로 돌고 전송도 거의 숨는다. 시간은 residual conv(35 %), conv0(13 %), 1×1 축소에서 샌다.

**숨는 것과 숨지 못하는 것.**
- **숨는 것:** weight LOAD(1장 28 MB 중 보이는 것 1.2 ms, 대부분 layer4와 fc), 3×3 conv의 입력 LOAD, 다음 tile의 첫 LOAD(`EVTA_LOAD_AHEAD`), conv0 입력 packing(CPU 0.59 ms, 앞 tile 행이 도는 동안).
- **숨지 못하는 것:**
  - ALU 1.38 ms: residual add 앞의 requantize, pool. compute 단계가 GEMM과 ALU 명령을 차례로 낸다. DPU는 PG338 구조도에서 pool / elementwise를 conv 엔진과 따로 두어 겹치는 것으로 보인다.
  - 입력이 크고 출력 채널이 적은 1×1 conv의 입력 LOAD 1.64 ms: layer1 conv1은 0.8 MB를 GEMM 0.099 ms 안에 읽어야 해서 8 GB/s가 필요하다. single은 inp / acc / uop LOAD와 STORE가 HP0 하나를 쓴다.
  - STORE 1.48 ms: run의 마지막 tile STORE는 뒤에 숨을 GEMM이 없다. 출력이 큰 층(layer1 / 2 conv3, 0.8 MB)은 대역에 막힌다.
  - GEMM step의 낭비 2.26 ms: conv0은 pool이 붙은 conv라 vtalib이 K2 / O2 짝을 쓰지 않아(32 × 32 배열의 1/4) 1.33 ms, residual add는 단위 행렬 GEMM을 반쪽마다 한 step씩 해 약 0.6 ms.
  - run 고정 비용 1.73 ms, 호출 사이 0.32 ms.

### 5.10 DPU S와의 차이 줄이기: 다섯 가지 (12-11)

§5.9의 분해에서 고른 다섯 가지다. 번호는 고른 순서이고, 한 순서는 1 → 3 → 5 → 2 / 4(하드웨어)다.

| 번호 | 무엇 | 어디 | 끄는 법 |
|---|---|---|---|
| 1 | conv0 + maxpool에도 K2 / O2 짝 | vtalib | `EVTA_POOL_PAIR=0` |
| 3 | residual 덧셈을 짝 step 하나로(두 acc 반쪽을 함께) | vtalib | `EVTA_RES_PAIR=0` |
| 5 | 호출이 run을 시작만 하고 돌아옴(다음 호출의 CPU 준비와 겹침) | vtalib | `EVTA_ASYNC=0` |
| 2 | 1×1 conv의 마지막 GEMM이 requantize한 int8을 acc에도 씀(ALU 패스 없앰) | 하드웨어(`sa_rmw.v`)<br>+ vtalib | `EVTA_GEMM_RQA=0`,<br>판 `_grqa` |
| 4 | STORE를 HP1(DDR 포트 4)로 따로 | 하드웨어(BD) | 판 `_st1` |
| 4+ | inp LOAD burst를 HP0 / HP3에 번갈아 | 하드웨어(`load_dma.v`) | 판 `_w2i` |

**1. conv0 + maxpool에도 K2 / O2 짝.** pool이 합쳐진 conv는 O2 / K2 조건(`!pool`)에서 빠져 있었다. pool 패스(`PoolMax2Context`)가 두 반쪽을 한 명령으로 하게(`gHalf`) 하고, 반쪽마다 pooled 자리(bias 다음)를 두고, STORE 주소를 반쪽 배치에 맞췄다. 입력 블록은 conv0 pack 48채널 = 3블록이라 (0, 1) 짝 + 2 혼자, 출력 64채널 = 4블록이라 짝 둘이다. conv0 GEMM step이 760k → 271k, conv0이 2.27 → 1.34 ms다. VGG16의 2 × 2 pool conv도 짝을 쓴다.

**3. residual 덧셈을 짝 step 하나로.** residual은 inp에 LOAD한 뒤 단위 행렬 GEMM으로 acc에 더한다. O2에서는 이 GEMM이 반쪽마다 한 step(짝이 아닌 step)이었다. 커널 k의 residual을 K2 inp entry의 아래 반쪽에, k + nP의 것을 위 반쪽에 두고, weight 네 entry(1023 = I, 1022 = 0, 2047 = 0, 2046 = I)로 짝 step(O2 + kp) 하나에 두 반쪽을 더한다. 1장 GEMM step이 4.84M → 4.66M이다.

**1+. conv0 tile을 짝에 맞게.** 8 × 28은 짝이 없을 때 찾은 것이다. `EVTA_SCHED`로 짝 모드에서 다시 재 보니 28 × 28이 가장 빨랐다(16 × 28 15.87, 14 × 28 15.89, 8 × 56 16.18, 스레드 2는 16.3–16.5 ms). 컴파일러의 conv0 pack 조건이 세 입력 블록의 tile을 합쳐 1,024 entry로 세어 28 × 28을 받지 않았다. vtalib은 블록을 하나씩(짝이면 한 entry의 두 반쪽에) LOAD하므로 블록 하나 + pool halo(32 × 29 = 928)로 세게 했다(`getConv0Pack`, 이전 조건도 그대로 받음). vtalib `convolution_wo_tr_pool`의 용량 검사도 bias / pooled 자리까지 넣어 들어가는 가장 큰 커널 수를 찾게 했다. `VTASchedules.h`의 conv0을 1, 28, 28로 바꾸고 Resnet18 / 50 / 50Tv bundle을 다시 만들었다. bundle에서 바뀐 것은 conv0 호출의 tile 두 숫자뿐이다(MobileNetV2 둘, VGG16 bundle은 byte까지 같음). multi4 bundle은 multi 목록의 8 × 28을 그대로 쓴다. `EVTA_RES_CHECK=1`로 conv0 + pool 출력이 conv + CPU maxpool과 0 / 200,704 differ다.

**5. 호출이 run을 시작만 하고 돌아옴.** replay된 호출의 마지막 run을 시작만 하고 돌아온다. 다음 run 시작, `Synchronize`, 명령 / weight 고쳐 쓰기 전에 기다린다. `VTABufferInvalidate`(CPU가 SAVTA 출력을 읽기 전, 이 보드는 cache coherent가 아니라 bundle이 늘 부른다), SAVTA→CPU `VTABufferCopy`, pool을 끈 `VTABufferFree` 앞에서도 기다린다. pool에서 꺼낸 buffer가 아직 도는 run의 것이면 `VTABufferAlloc`도 기다린다. SAVTA 1개 판에서만 기본으로 켠다. multi4는 copy 넷이 CPU와 DDR를 같이 써서 오히려 느렸다(a525 Resnet50Tv 89.3 → 87.8 fps).

| 단계 | 1장<br>ms | GEMM step<br>1장 | 차이<br>% |
|---|---|---|---|
| 2b + `_rqa`(앞 절) | 17.21 | 5.32M | |
| 1. conv0 + pool 짝 | 16.29 | 4.84M | −5.4 |
| 3. residual 짝 step | 16.06 | 4.66M | −1.4 |
| 5. run 시작만 하고 돌아옴 | 15.95 | 4.66M | −0.7 |
| 1+. conv0 tile 8 × 28 → 28 × 28<br>(bundle 다시 만듦) | 15.83 | – | −0.8 |
| 2 + 4. GEMM requantize를 acc에도<br>+ STORE를 HP1로(판 gs1 387 / 556) | 15.59 | – | −1.5 |
| 2 + 4 + 4+. inp LOAD 두 포트<br>(판 gsi 396 / 569, 새 기본) | **15.15** | – | −2.8 |

- 1장 ms = `THROUGHPUT 1`(계속 돌 때, 4 × 25장 중 2번째부터), 앞 단계와 번갈아 2번 평균. bitstream `..._sa_amul_dw_rqa_2clka9_dma2_w2_398mhz_g572_bn_k2_o2pkh_rq.bin`.
- 세 단계 모두 7개 모델의 SAVTA conv dump 1,267개가 앞 단계와 byte까지 같다. 그래서 top-1이 그대로다(val 10,000장 75.50 %).
- 시뮬레이터 시험: `k2_conv_test`에 conv + pool 다섯 경우(conv0 pack, 홀수 출력 블록, 2 × 2 pool)를 더했다. `run_o2_test.sh`의 K2 / O2 네 조합이 같은 hash다. `run_epi_test.sh`(residual 포함 396개)는 짝 residual을 켜도 꺼도 0 differ다.
- 다른 모델(1장 ms, 같은 방법): Resnet18 7.54 → 6.61 → 6.61 → 6.57 → 6.45, VGG16 2.72 → 2.04 → 2.04 → 2.03, MobileNetV2Tf 6.18 → 6.18 → 6.18 → 6.06(1·3·5·1+ 순).
- 2 / 4 / 4+는 새 bitstream이라 클럭이 다르다. 판마다 배치가 달라 맞춘 클럭이 다르다(배선 뒤 MMCM을 setup이 맞는 데까지 낮춤).
  - gs1 = `..._w2_st1_387mhz_g556_bn_k2_o2pkh_grqa_rq.bin`(386.8 / 556.2 MHz)
  - gsi = `..._w2i_st1_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin`(395.6 / 568.8 MHz), 보드 archive `bit/evta_single_amul_dw_rqa_2clka9_dma2_w2i_st1_k2_bn_o2pkh_grqa_396MHz_g569_261211`
- 2만의 효과는 같은 판(gs1)에서 `EVTA_GEMM_RQA=0` / 1로 쟀다: 16.05 → 15.59 ms(−2.9 %). 4 / 4+만 따로 잰 판은 없다.
- gsi에서도 7개 모델 dump 1,267개가 `_rqa`와 같다. 세 판을 2번 번갈아 잰 1장 ms(`_rqa` → gs1 → gsi):

| 모델 | `_rqa`<br>398 / 572 | gs1<br>387 / 556 | gsi<br>396 / 569 |
|---|---|---|---|
| Resnet50Tv | 15.83 | 15.59 | 15.15 |
| Resnet50 | 16.41 | 16.15 | 15.69 |
| Resnet18 | 6.45 | 6.58 | 6.45 |
| VGG16 | 2.02 | 2.04 | 2.02 |
| MobileNetV2Tf | 6.05 | 6.11 | 5.95 |
| DeiT | 68.8 | 68.9 | 68.8 |

- gs1은 클럭이 3 % 낮아 Resnet18 / MobileNetV2Tf가 느렸다. gsi는 거의 `_rqa`의 클럭이고 모든 모델에서 같거나 빠르다. 그래서 single `SYS_BIN`을 gsi로 바꿨다.
- 2b + `_rqa` 17.21 → gsi 15.15 ms(−12.0 %). DPU S 12.51 ms보다 아직 21 % 길다.
- 코드와 리뷰: [evta_2b_rqa_code_review.md](evta_2b_rqa_code_review.md) §8 ~ §12.

### 5.11 gsi 15.15 ms를 DPU S와 다시 견주기 (12-11)

§5.9와 같은 방법으로 gsi(395.6 / 568.8 MHz)에서 다시 쟀다. 실행 파일은 `893d86b`로 다시 빌드한 `_pcsystimed` / `_pcsysO`이다. 측정 스크립트는 보드 `/home/xilinx/JO/r50an3.sh`이다. 문장별 시간 실행 파일은 `EVTA_ASYNC=0`으로 돈다(1장 15.27 ms, 켜면 15.18 ms).

| 구성 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | 이론 최대일 때<br>1장 ms | 1장<br>ms | 가동률<br>% | 계산 밖 시간<br>ms |
|---|---|---|---|---|---|---|---|
| DPU S<br>(B4096 1개) | 2,048 | 281 / 562 | 1,151 | 7.12 | 12.51 | 57 | 5.39 |
| SAVTA 1개<br>2b + `_rqa`(§5.9) | 2,048 | 398.1 / 572.3 | 1,172 | 7.04 | 17.21 | 41 | 10.17 |
| SAVTA 1개<br>gsi | 2,048 | 395.6 / 568.8 | 1,165 | 7.08 | 15.15 | 47 | 8.07 |

- 우리 입력은 미리 만든 int8이다(§5.9). DPU의 E2E에 입력 quantize가 들어 있다면 우리 쪽에 약 0.6 ms를 더해 견줘야 한다.

| 항목 | §5.9<br>ms | gsi<br>ms | 바뀐 까닭 |
|---|---|---|---|
| GEMM 하한 | 9.30 | 8.16 | conv0 짝(1, 1+), residual 짝 step(3) |
| ALU | 1.38 | 0.51 | residual conv3의 requantize를 GEMM이(2) |
| 숨지 못한 전송<br>inp / wgt / STORE | 4.47<br>1.89 / 1.21 / 1.48 | 4.65<br>1.76 / 1.24 / 1.81 | inp 두 포트(4+)로 inp가 줄었다.<br>ALU 패스가 빠진 conv3의 STORE가 더 드러났다 |
| run 고정 비용 | 1.73 | 1.62 | conv0 run 14 → 4개 |
| 호출 사이 + CPU 문장 | 0.32 | 0.34 | |
| 합 | 17.21 | 15.28 | 문장별 시간 실행 파일 기준 |

| 층 | 수 | 이론 최대<br>ms | 실제<br>ms | GEMM<br>ms | ALU<br>ms | 숨지 못한 전송<br>inp / wgt / STORE<br>ms | 고정<br>ms |
|---|---|---|---|---|---|---|---|
| conv0 + maxpool | 1 | 0.26 | 1.22 | 0.44 | 0.22 | 0.08 / 0.01 / 0.03 | 0.44 |
| conv1(1×1 축소) | 16 | 1.61 | 3.33 | 1.71 | 0 | **0.62** / 0.38 / 0.34 | 0.22 |
| conv2(3×3) | 16 | 3.18 | 3.93 | 3.25 | 0 | 0.06 / 0.17 / 0.26 | 0.19 |
| conv3(1×1 확장) | 16 | 1.41 | **4.21** | 1.94 | 0 | **0.59** / 0.38 / **0.99** | 0.34 |
| downsample | 4 | 0.62 | 2.03 | 0.78 | 0.27 | 0.40 / 0.29 / 0.18 | 0.13 |
| avgpool + fc | 2 | 0 | 0.40 | 0.04 | 0.02 | 0.01 / 0.01 / 0 | 0.30 |

- conv3 16개 가운데 12개와 downsample 4개가 residual add를 합친 conv다. 각 layer의 첫 block conv3 4개는 합치지 않았다(그 add는 downsample이 한다). §5.9 표는 합친 것끼리 묶었고, 이 표는 층 이름으로 묶었다.
- 고정 = 전송을 모두 뺀 run 시간 − GEMM − ALU. 전송 = 그 종류를 뺐을 때 줄어든 run 시간(`EVTA_MEMEXP`).
- **conv3의 GEMM 1.94 ms가 이론 1.41 ms보다 0.53 ms 많다.** residual을 단위 행렬 GEMM으로 acc에 더하는 몫이다. 짝 step(3)으로 반이 되었지만 남아 있다.
- **conv3의 STORE가 0.71 → 0.99 ms로 늘었다.** 전에는 ALU 패스가 다음 tile의 STORE와 겹쳤다. 이제는 run 끝 STORE가 숨을 곳이 없다(layer1 conv3 하나 0.15 ms).
- **downsample에 ALU 0.27 ms가 남아 있다.** 같은 GRQA 조건인데 conv3처럼 0이 되지 않았다. 아직 원인을 보지 않았다.
- 1장 DRAM 전송은 59.9 MB(wgt 27.6, inp 21.4, out 10.5)로 그대로다.

**§5.9 후보 1–6을 한 것과 하지 않은 것.**

| 번호 | §5.9의 후보 | 한 것 | 남은 것 |
|---|---|---|---|
| 1 | conv0 + pool도 K2 / O2 짝 | 그대로 함(+ tile 28 × 28). conv0 2.27 → 1.22 ms | GEMM 0.44 대 이론 0.26, 고정 0.44 |
| 2 | ALU 두 반쪽(32 lane)을 한 step에 | 대신 GEMM이 requantize를 acc에도(GRQA): ALU 1.38 → 0.51 ms | 32 lane은 안 함. 남은 0.51의 반쯤 |
| 3 | residual을 DMA에서 int32로 acc에 바로 LOAD | 대신 단위 행렬 GEMM을 짝 step 하나로(vtalib) | 하드웨어 방식은 안 함. conv3 GEMM 0.53 + residual LOAD 일부 |
| 4 | inp / STORE를 놀던 HP 포트로 | STORE HP1, inp HP0 / HP3 번갈아 | STORE 1.81이 오히려 크다(포트가 아니라 run 끝이라서) |
| 5 | 다음 호출을 앞 run이 끝나기 전에 넣기 | CPU 쪽만: 호출이 run을 시작만 하고 돌아옴(−0.1 ms) | **run 끝 STORE와 다음 run의 LOAD를 겹치는 것은 안 함** |
| 6 | ALU를 GEMM과 동시에 도는 단계로 | 안 함 | ALU가 0.51 ms로 줄어 효과가 작다 |

**다음 후보(gsi의 분해에서, 상한 추정).** DPU S와의 차이는 2.64 ms다.

| 후보 | 어디 | 예상 |
|---|---|---|
| A. run 사이를 겹친다: 다음 conv의 weight / uop LOAD와 첫 tile을 앞 run의 끝 STORE와 겹친다(5번의 하드웨어 쪽 반) | vtalib(명령 이어 붙이기, token) | STORE 1.81 + 고정 1.62 가운데 −0.8 ~ 1.2 ms |
| B. residual을 acc에 바로 LOAD(3번의 하드웨어 방식) | load DMA + vtalib | conv3 GEMM 0.53 + inp 0.59 가운데 −0.6 ~ 0.8 ms |
| C. 1×1 축소 conv의 입력 LOAD(0.62 ms) | schedule(tile을 키워 weight를 오래 둠) | −0.2 ~ 0.3 ms |
| D. downsample의 ALU가 왜 남는지 보고 GRQA를 적용 | vtalib | −0.2 ms |
| E. ALU 32 lane(2번 원안) | HLS + vtalib | −0.2 ~ 0.25 ms |

- A + B만으로 약 13.4 ~ 13.8 ms, C ~ E까지 하면 약 13 ms다. DPU S 12.51 ms에 닿으려면 고정 비용(run마다 약 18 µs)도 줄여야 한다.

### 5.12 run을 이어 넣기 1단계: run 사이의 빈틈 없애기 (`EVTA_CHAIN`, 12-11)

§5.11 후보 A의 첫 단계다.

![GEMM 밖의 일을 GEMM과 겹치기](figs/r50_hw_05_overlap.svg)

- **그림:** 여기부터 §5.19까지, 그리고 §5.27에서 한 겹치기를 한 장에 모았다. 1 × 1 conv의 group(출력 채널 묶음) 둘을 load / compute / store 모듈의 시간선으로 그린 개념도이고, 시간 축은 비례가 아니다. 번호마다의 설명은 ①은 §5.14, ②는 §5.19, ③은 §5.18, ④는 §5.8과 §5.10, ⑤는 §5.16–5.17, ⑥은 §5.27에 있다.

**왜:** 지금은 run A가 FINISH까지 끝나야 CPU가 run B를 시작한다.
- CPU가 run마다 하는 일은 약 5 µs(호출 찾기 2–5 µs, 레지스터 쓰기 1 µs)이고, async(5번)로 앞 run과 이미 겹친다.
- 남은 것은 SAVTA 쪽의 빈틈이다. A의 done을 확인하고, B의 레지스터를 쓰고, fetch가 B의 명령을 읽기 시작할 때까지 SAVTA가 논다. 1장 58개 run에서 합 약 0.19 ms다(§5.11의 "호출 사이").

**어떻게:** fetch가 A의 명령을 다 읽어 큐에 넣으면(fetch 제어 레지스터 start 0, idle 1) 곧바로 B를 넣는다. B의 명령은 load / compute / store 큐에서 A 뒤에 줄을 선다.
- **A가 끝나기 전에 B가 시작해도 맞는 이유:**
  - compute는 명령을 차례로 실행한다. 기록된 run은 마지막 STORE와 LOAD의 token을 받는 compute NOP으로 끝난다(`Synchronize`).
  - RTL store는 write 응답을 다 받은 뒤 token을 낸다. 그래서 B의 compute 명령은 A의 STORE가 DRAM에 다 쓴 뒤, A의 GEMM이 끝난 뒤에 돈다.
  - LOAD 모듈은 앞서 달릴 수 있다. 그래서 B의 첫 LOAD가 B 자신의 compute token을 기다려야 한다.
  - 기록된 run 대부분은 이미 그렇다. bias reset GEMM이 첫 입력 LOAD의 token을 낸다.
  - 아닌 run은 첫 compute 명령이 token을 내고 첫 LOAD가 그것을 받게 고친다. run 안에서 주고받으므로 token 수는 그대로 맞는다.
- **기록 형식(`cmd_queue.h` `ChainFormat`):** run을 기록할 때 FINISH를 뺀다. 조건에 맞지 않는 run은 FINISH를 둔 채 전처럼 돈다. 조건은 끝 NOP이 STORE token을 받을 것, 첫 compute 명령이 token을 기다리거나 이미 내지 않을 것이다.
- **driver(`pynq_driver.cc`):**
  - `VTADeviceChainStart`: fetch가 쉬면 count / 주소 / start만 쓴다.
  - `VTADeviceChainFence`: CPU가 결과를 봐야 할 때(`Synchronize`, invalidate, buffer 재사용 등 async가 기다리던 곳)에만 FINISH 하나짜리 run을 넣고 그 done을 기다린다. 체인 안에는 다른 FINISH가 없으므로 done 1은 이 FINISH의 것이다.
- **token 확인:** 7개 모델이 기록한 run 235개(`EVTA_REPLAY_DUMP`)의 token이 모두 run 안에서 맞았다. 첫 LOAD가 이미 token을 기다리는 run이 180개다.
- **켜고 끄기:** 기본은 SAVTA 1개 판에서 켬. `EVTA_CHAIN=0`이면 전처럼 돈다.

**결과(gsi, 1장 ms = `THROUGHPUT 1`, 번갈아 2번 평균):**

| 모델 | `EVTA_CHAIN=0` | `EVTA_CHAIN=1` | 차이<br>% |
|---|---|---|---|
| Resnet50Tv | 15.15 | **15.04** | −0.8 |
| Resnet50 | 15.68 | 15.56 | −0.8 |
| Resnet18 | 6.43 | 6.38 | −0.7 |
| VGG16 | 2.02 | 2.00 | −1.0 |
| MobileNetV2Tf | 5.96 | 5.84 | −1.9 |
| DeiT | 68.78 | 68.79 | 0 |

- 7개 모델의 SAVTA conv dump 1,267개가 꺼진 때와 같다.
- dump를 켜면 호출 사이에 기다림이 들어간다. 그래서 진짜 겹침에서도 확인했다. Resnet50Tv / Resnet18 / MobileNetV2Tf 각 300장(`EVAL_LIST`, `EVAL_HASH=1`)의 출력 hash가 모두 같다.
- 줄어든 것은 run 경계당 약 2 µs이고, 예상(§5.11 1단계 −0.2 ~ 0.3 ms)의 아래쪽이다. B의 LOAD가 여전히 A의 마지막 STORE 뒤에 시작하기 때문이다.
- DeiT는 차이가 없다. 원인은 아직 보지 않았다. SAVTA 호출 사이에 CPU 일이 많아 fence가 잦은 것으로 짐작한다.

**2단계(해 보고 되돌림):** B의 weight LOAD가 A의 마지막 GEMM 뒤에 바로 시작하게 했다.
- A의 마지막 GEMM 뒤 compute 명령이 run 사이 token을 내고, B의 첫 LOAD 묶음에서 weight LOAD를 앞에 두어 그 token을 받게 했다. 입력 LOAD는 전처럼 A의 STORE 뒤에 돈다. 체인 시작 때 token 하나를 넣고 fence에서 거둔다.
- Resnet50Tv run 41개가 모두 바뀌었고 token이 맞았다. 100번 실행의 결과도 맞았다.
- 결과(gsi, 1장 ms, 번갈아 2번 평균):

| 모델 | 1단계 | 2단계 |
|---|---|---|
| Resnet50Tv | 15.034 | 15.008 |
| Resnet50 | 15.56 | 15.56 |
| Resnet18 | 6.383 | 6.383 |
| VGG16 | 2.004 | 1.994 |
| MobileNetV2Tf | 5.838 | 5.825 |
| DeiT | 68.84 | 68.86 |

- 거의 줄지 않는다. 경계에서 앞당길 수 있는 것은 B의 첫 weight 묶음 LOAD(수 ~ 수십 µs)뿐이다. B의 입력은 A의 마지막 STORE가 쓴 것이라 그 뒤에만 시작할 수 있고, B의 첫 GEMM은 그 입력을 기다린다.
- 대부분의 run은 STORE를 GEMM과 이미 겹친다. 마지막 GEMM 뒤에 남는 STORE는 4–25 %다. 끝에 모두 STORE하는 것은 출력이 작은 layer3 / 4와 fc의 run이고, 그 출력이 바로 다음 층의 입력이다.
- 그래서 §5.11의 숨지 못한 STORE 1.81 ms와 입력 1.76 ms는 run 경계가 아니라 run 안(conv3 / conv1 / downsample)에서 드러난다. 후보 A의 예상(−0.8 ~ 1.2 ms)은 틀렸고, 1단계의 −0.11 ms가 A의 몫이다.
- 코드는 약 150줄의 token 처리라 넣지 않았다.

**§5.11 후보 A 4단계 계획의 상태:**

| 단계 | 내용 | 예상<br>ms | 상태 |
|---|---|---|---|
| 1 | run을 이어 넣기(FINISH 뺌), CPU가 결과를 볼 때만 FINISH 하나짜리 run | −0.2 ~ 0.3 | 했다(`EVTA_CHAIN`, 기본 켬).<br>Resnet50Tv −0.11 |
| 2 | B의 weight LOAD가 A의 마지막 GEMM 뒤에 바로 시작 | −0.4 ~ 0.7 | 해 보고 되돌림.<br>Resnet50Tv −0.03 |
| 3 | B의 첫 tile 입력이 A의 앞쪽 행에만 기대면 A의 마지막 STORE를 기다리지 않음 | 2 뒤에 판단 | 안 함. 2에서 run 경계에 남은 시간이 작다고 나왔다. 3도 같은 경계 시간을 줄이는 것이라 상한이 작다(재지는 않음) |
| 4 | 장 사이: 다음 장 입력을 conv0 입력 buffer에 미리 묶기, conv0을 run 하나로, softmax와 다음 장 시작 겹치기 | −0.2 ~ 0.4 | 안 함. run 경계가 아니라 장 사이 CPU 일이라 1–3과 따로 할 수 있다 |

- 1–3은 run 경계의 빈틈을 줄이는 것이다. 1에서 경계당 약 2 µs를 줄였고, 2로 남은 것이 거의 없음을 확인했다. 그래서 다음은 후보 B(§5.13)로 갔다.

### 5.13 residual을 STORE에서 더하기 (`STRES`, `_sr`, 12-11)

§5.11 후보 B다. 처음 안(residual을 DMA로 acc에 바로 LOAD)은 재 보고 바꿨다.

![ALU가 하던 일을 STORE DMA로](figs/r50_hw_06_store_ops.svg)

- **그림:** residual 더하기(이 절)와 max pool(§5.22)을 compute 줄에서 STORE DMA로 옮긴 앞뒤다.

- 동작 설명과 그림(데이터 경로, store DMA 안, tile 시간, 두 path의 순서): [evta_store_residual_guide.md](evta_store_residual_guide.md)

**먼저 잰 것(gsi, 1장 ms = `THROUGHPUT 1`, 시간만 재는 스위치, 결과는 틀림):**

| 바꾼 것 | Resnet50Tv | Resnet18 |
|---|---|---|
| 지금(gsi) | 15.06 | 6.38 |
| residual의 단위 행렬 GEMM만 뺌<br>(`EVTA_TIME_NO_RES_GEMM=1`) | 14.91 | 6.38 |
| residual을 모두 뺌<br>(`EVTA_RES_SKIP=1`: 그냥 conv) | 13.90 | 5.19 |

- residual GEMM은 0.15 ms뿐이다. residual에 드는 1.2 ms의 대부분은 tile 안에서 residual inp LOAD를 기다리는 것과, residual 자리(inp 위쪽 entry, 단위 행렬 weight entry) 때문에 달라진 schedule(weight를 한 번에 올리는 조건 등)이다.
- acc LOAD는 HLS compute 모듈이 직접 한다. 그동안 compute가 멈춘다. 1장 residual 5.5 MB를 그렇게 읽으면 약 1.1–1.4 ms로, 지금의 단위 행렬 GEMM(32채널 × 픽셀을 569 MHz step 하나에)보다 느리다. 그래서 acc LOAD 안은 버렸다.
- 그래서 residual을 compute에서 아예 뺐다. conv는 그냥 conv(rq로 out)로 돌고, STORE가 DRAM에 쓰기 직전에 residual을 더한다.

**하드웨어(`store_dma.v` `RES`, Makefile `STRES=1`, 이름 `_sr`):**
- write burst마다 같은 offset의 residual burst를 AXI read 채널로 읽는다(HP1, STORE와 같은 포트. HP1의 read 쪽은 놀고 있었다). burst는 out과 residual 두 주소 모두 4 KB를 넘지 않게 자른다.
- byte마다(v = out_mem int8, r = residual int8) 6단 pipeline으로 계산한다.
  - s = (v << shlV) + (r << shlT)
  - y = clip((s + round) >> shift, lo, hi). round 1은 2^(shift−1), round 2는 음수에서 1을 더 뺀다(`sa_rmw`의 rq와 같다).
  - z = clip(m2 ? (y + 2^(q2−1)) >> q2 : y << q2, a2, b2)
- 명령은 VTAMemInsn의 빈 비트를 쓴다. residual 주소는 [159:128](dram_base처럼 16 byte 단위), 인자는 [240:192]다.
- read data는 그 W beat보다 먼저 와야 하므로 같은 주소를 쓰기 전에 읽는다. 그래서 residual이 출력 자신(in place)이어도 맞다.
- 첫 배치에서 store가 timing에 걸렸다. burst 길이(두 4 KB 한계의 min → rem과 비교 → rem 갱신)를 한 클럭에 하던 것을 한 클럭 앞에서 register에 두고, residual FIFO의 개수를 포인터 차가 아니라 register로 셌다.
- 자원(gsi → `_sr`): LUT 64.9k → 68.8k, FF 91.4k → 93.2k, BRAM 287, DSP 605는 같다.

**vtalib(`VTASetStoreResidual`, `EVTA_STORE_RES`):**
- `convEpilogue`는 add가 하나이고 MUL이 없으며, add 앞이 그냥 conv의 clip이고 뒤가 requantize + clip, shift + clip, 반올림 shift + clip 가운데 하나이면 `storeRes`로 둔다.
- `storeRes`이면 conv를 residual 없이(그냥 conv의 schedule로) 돌린다. 그동안 out buffer로 가는 STORE에 residual 주소와 인자를 넣는다.
- replay relocation에 필드 하나를 더했다(dram_base / residual 주소). 시뮬레이터 vtalib도 같은 덧셈을 한다.
- 판 이름에 `_sr_`가 있으면 켠다. 시뮬레이터에서는 늘 켠다. `EVTA_STORE_RES=0`이면 전처럼 inp LOAD + 단위 행렬 GEMM으로 한다.
- 7개 모델에서 쓰는 꼴은 모두 이 안에 든다: shlV ≤ 3, shlT ≤ 2, round 0 / 1 / 2, shift ≤ 3, 뒤 단계 clip / shift 1 + clip(Resnet50 res2_0) / 반올림 shift 1 + clip(Resnet50Tv). DeiT의 곱한 add(MUL)만 빠진다(SAVTA에서도 지금은 CPU 쪽이다).

**검증:**
- RTL 시험(`rtl/tb/run_store_dma.sh`, `RES=1`): 명령의 반에 무작위 인자를 주고, read slave는 지연과 멈춤을 무작위로 둔다. out_mem 지연 1 / 2, 6 seed가 PASS다. residual이 없는 store(`RES=0`)도 전처럼 PASS다.
- 시뮬레이터(`run_epi_test.sh`): 66개 경우(in place, Resnet50 / 50Tv의 꼴 포함) × 7 방식이 모두 0 differ다. store에서 더한 STORE는 12,044개다.
- 보드: 7개 모델의 SAVTA conv dump 1,267개가 gsi와 같다. Resnet50Tv / Resnet18 / Resnet50 / MobileNetV2Tf 각 300장 출력 hash(`EVAL_HASH`, 진짜 겹침)가 gsi와 같다.

**빌드:**
- gsi와 같은 옵션 + `STRES=1`로 한 첫 배치는 GEMM 클럭 WNS −0.178 ns였다.
- MMCM을 낮춘 판(361 / 519 MHz, 또 338 / 486 MHz)도 출력이 틀렸다. 틀린 것은 store 경로를 끄고 돌려도 같았다. 틀린 byte는 모두 블록의 채널 15(lane 15)이고 ±1–5다. 같은 판에서도 돌 때마다 달랐다. timing 보고서로는 설명되지 않아 원인을 찾지 못했다.
- 그래서 gsi의 배선된 설계에서 incremental로 배치했다(`scripts/incr_impl.tcl`). 이번에는 HLS IP가 같아 cell 92.6 %를 다시 썼다. GEMM WNS는 −0.052 ns였다.
- `g2a_retime.tcl`로 MMCM 81.125 → 78.5(SAVTA 390.0 / GEMM 560.5 MHz)로 낮췄다. gsi(395.6 / 568.8)보다 1.5 % 낮다.
- hold −0.006 ns가 store의 `w_rpar`(descriptor LUTRAM → register)에 남았다. 읽는 entry는 그 클럭에 쓰이지 않으므로 실제로는 해가 없다.
- 판: `..._dma2_w2i_st1_sr_390mhz_g560_bn_k2_o2pkh_grqa_rq.bin`. 보드 archive는 `bit/evta_single_amul_dw_rqa_2clka9_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_390MHz_g560_261211/`다.

**결과(1장 ms = `THROUGHPUT 1`, gsi / `_sr` store 끔 / `_sr` store 켬을 번갈아 2번 평균):**

| 모델 | gsi<br>395.6 / 568.8 MHz | `_sr`, `EVTA_STORE_RES=0`<br>390.0 / 560.5 MHz | `_sr`<br>390.0 / 560.5 MHz | gsi 대비<br>% |
|---|---|---|---|---|
| Resnet50Tv | 15.06 | 15.16 | **14.24** | −5.4 |
| Resnet50 | 15.56 | 15.70 | **14.20** | −8.7 |
| Resnet18 | 6.39 | 6.46 | **5.25** | −17.8 |
| MobileNetV2Tf | 5.84 | 5.90 | 5.86 | +0.3 |
| VGG16 | 2.00 | 2.01 | 2.01 | +0.4 |
| DeiT | 68.93 | 68.90 | 68.91 | 0 |

- 출력이 같아 top-1은 그대로다(Resnet50Tv val 10,000장 75.50 %).
- Resnet50Tv는 residual을 모두 뺀 상한(13.90)의 약 70 %를 얻었다. 남은 0.34 ms는 STORE가 residual을 함께 읽는 몫과 클럭 1.5 %다.
- MobileNetV2Tf는 residual add가 10개이고 그 conv가 작아, 클럭 손해와 얻은 것이 비슷하다. VGG16과 DeiT는 residual conv가 없다.
- DPU S(12.51 ms)와의 차이는 Resnet50Tv에서 2.55 → 1.73 ms다.

### 5.14 입력 LOAD를 한 블록 더 앞서 보내기 (`EVTA_INP2`, 12-12)

§5.11 후보 C(1×1 축소 conv의 입력 LOAD)다. "입력을 다 LOAD하기 전에 compute를 시작하고, 그동안 LOAD를 계속하면 되지 않나"라는 물음에서 시작했다.

**찾은 것:**
- `conv_kernel`은 이미 입력 채널 블록(K2면 블록 짝)마다 LOAD → GEMM을 번갈아 낸다. 입력은 inp의 두 반쪽(`inputSramPtr`)을 번갈아 쓴다. 그러니 블록 c + 1의 LOAD가 덮는 반쪽은 블록 c − 1의 GEMM이 읽던 곳이다.
- 그런데 token은 하나 모자랐다. 블록 c + 1의 입력 LOAD(thread 0 몫, 그 블록의 첫 pop)는 블록 c의 첫 GEMM이 끝나야 시작했다. GEMM token이 thread step마다 하나라, pop 수 nV(c + 1) + 1 ≤ nV + (끝난 GEMM step)이었기 때문이다. 그래서 LOAD와 GEMM이 거의 번갈아 돌았다.
- `_sr` 판의 층별 분해(§5.11과 같은 방법)에서 숨지 못한 입력 LOAD는 1.06 ms였다. conv1 0.62, downsample 0.21 ms다.

**바꾼 것(vtalib `VTABundle.cpp` `conv_kernel`, `inp2`):**
- group의 reset 뒤에 compute가 token 하나를 더 낸다. 그 뒤 블록 c + 1의 입력 LOAD는 끝난 step ≥ nV c, 곧 블록 c − 1의 GEMM(모든 thread)이 끝나면 시작한다. 블록 c의 GEMM과 겹친다.
- 마지막 블록 뒤에 LOAD 쪽이 그 token을 거둔다. 그래서 다음 group / 다음 run의 첫 LOAD는 전처럼 기다린다. run 안 token 수도 그대로 맞는다(`EVTA_CHAIN` 조건 그대로).
- thread 수(nV)만큼 더 주면 안 된다. nV = 2이면 블록 c − 1의 thread 1 GEMM이 아직 읽는 반쪽을 덮는다. 하나만 더 준다.
- group 안에서 GEMM 사이에 다른 LOAD가 없을 때만 한다.
  - weight를 블록 0에서 모두 올리는 conv(`wgtAll`)여야 한다. weight를 블록마다 같은 자리에 올리는 conv는 앞 GEMM이 읽는 weight를 덮는다.
  - residual LOAD, pool, depthwise가 없어야 한다.
  - 입력 블록 단계가 둘 이상이어야 한다.
- `_sr`에서는 residual conv도 그냥 conv라(§5.13) conv3과 downsample에도 들어간다.
- `EVTA_INP2=0`이면 전처럼 돈다.

**검증:**
- 시뮬레이터:
  - `run_o2_test.sh`의 K2 / O2 네 조합이 같은 hash다. 이 경로를 탄 경우는 nV 1 / 2, 입력 블록 2–16, K2 켬 / 끔이다.
  - `run_epi_test.sh`가 모두 같다.
  - `EVTA_SIM_TOKENS=1`에서 남는 token이 없다.
- 보드(`_sr` 판, `EVTA_INP2=0` 대 1, 같은 실행 파일):
  - 7개 모델의 SAVTA conv dump 1,267개가 같다. 이 바꿈은 run 안의 순서라 dump(호출 사이에 기다림이 들어감)로도 드러난다.
  - Resnet50Tv / Resnet18 / Resnet50 / MobileNetV2Tf 각 300장의 출력 hash가 같다(진짜 겹침).

**결과(`_sr` 판 390.0 / 560.5 MHz, 1장 ms = `THROUGHPUT 1`, 번갈아 2번 평균):**

| 모델 | `EVTA_INP2=0` | `EVTA_INP2=1` | 차이<br>% |
|---|---|---|---|
| Resnet50Tv | 14.24 | **13.48** | −5.3 |
| Resnet50 | 14.20 | **13.44** | −5.4 |
| Resnet18 | 5.24 | 5.23 | −0.3 |
| MobileNetV2Tf | 5.86 | **5.71** | −2.7 |
| VGG16 | 2.01 | 2.01 | 0 |
| DeiT | 68.87 | **68.20** | −1.0 |

- 출력이 같아 top-1은 그대로다(Resnet50Tv val 10,000장 75.50 %).
- Resnet18은 1×1 conv가 downsample 셋뿐이고, VGG16은 3×3 conv뿐이라 거의 바뀌지 않는다.
- DeiT는 linear(1×1 conv)들이 탄다.
- DPU S(12.51 ms)와의 차이는 Resnet50Tv에서 1.73 → 0.97 ms다.

**Resnet50Tv 층별(run 합 ms, `EVTA_INP2` 끔 → 켬):**

| 층 | 수 | run | GEMM | 숨지 못한 입력 LOAD |
|---|---|---|---|---|
| conv1(1×1 축소) | 16 | 3.31 → **2.82** | 1.74 | 0.62 → 0.15 |
| downsample | 4 | 1.63 → **1.43** | 0.71 | 0.21 → 0.02 |
| conv3(1×1 확장) | 16 | 3.65 → 3.59 | 1.74 | 0.08 → 0.02 |
| 전체 | 55 | 14.16 → **13.41** | 7.97 | 1.06 → **0.34** |

- run 합은 timed 실행 파일(`EVTA_ASYNC=0`, `EVTA_REPLAY_LOG=2`)의 SAVTA run 시간이다. 숨지 못한 LOAD는 그 종류의 LOAD를 줄였을 때(`EVTA_MEMEXP`) 줄어든 run 시간이다.
- 이제 남은 큰 몫은 다음과 같다.
  - STORE 2.21 ms(conv3 1.21, residual 읽기 포함)
  - weight LOAD 1.28 ms(layer4와 downsample)
  - GEMM 7.97 ms(이론 7.19)
  - conv0의 고정 0.44 ms
- **장 사이:** 1장 시간(13.48)과 run 합(13.41)의 차이가 0.07 ms다. 이것이 run 밖 시간 전부다(run 경계 58개, 장 경계, CPU 문장).
  - 장 끝 STORE와 다음 장 시작을 겹쳐 얻을 수 있는 것은 이 안이다.
  - 장의 마지막 STORE는 fc 출력 1,000 byte다. layer4 conv3의 STORE는 avgpool이 읽어야 해서 겹칠 수 없다.

### 5.15 STORE와 weight LOAD의 상한, GEMM에 남은 것 (12-12)

§5.14 뒤 Resnet50Tv의 남은 몫(STORE 2.21, weight 1.28, GEMM 7.97 대 이론 7.19 ms)을 시간만 재는 스위치로 다시 쟀다. 두 스위치 모두 결과는 틀린다.
- `EVTA_TIME_STORE_NOWAIT=1`: group의 STORE 뒤 compute가 그 STORE를 기다리지 않는다. run의 마지막 STORE만 기다린다.
  - 지금은 STORE 바로 뒤에 compute가 그 token을 받는다(`conv_kernel` 끝 `VTADepPush(3, 2)` / `VTADepPop(3, 2)`). 다음 group의 GEMM이 STORE가 읽는 acc / out 자리에 쓰기 때문이다.
  - 그래서 STORE가 다음 group의 GEMM과 겹치지 않는다. 이 스위치는 acc / out을 두 벌로 번갈아 쓸 때의 상한이다.
- `EVTA_TIME_INP2_ANY=1`: weight를 블록마다 같은 자리에 올리는 conv에도 §5.14의 token을 준다. weight를 두 벌로 번갈아 쓸 때의 상한이다.

**1장 ms(`_sr` 판, `EVTA_INP2=1`, `THROUGHPUT 1`, 번갈아 2번 평균):**

| 모델 | 지금 | STORE 안 기다림 | weight 두 벌 | 둘 다 |
|---|---|---|---|---|
| Resnet50Tv | 13.48 | **11.89** | 13.48 | 11.84 |
| Resnet50 | 13.44 | **11.80** | 13.44 | 11.81 |
| MobileNetV2Tf | 5.72 | **4.87** | 5.71 | 4.88 |
| Resnet18 | 5.23 | **4.99** | 5.24 | 4.99 |

**Resnet50Tv 층별 run 합(ms):**

| 층 | 지금 | STORE 안 기다림 | weight 두 벌 |
|---|---|---|---|
| conv0 + maxpool | 1.24 | 1.20 | 1.24 |
| conv1(1×1 축소) | 2.81 | 2.56 | 2.81 |
| conv2(3×3) | 3.94 | 3.80 | 3.94 |
| conv3(1×1 확장) | 3.59 | **2.61** | 3.59 |
| downsample | 1.43 | 1.20 | 1.43 |
| avgpool + fc | 0.40 | 0.40 | 0.40 |
| 합 | 13.40 | **11.76** | 13.40 |

- **STORE의 상한은 −1.6 ms다.** 가장 큰 것은 layer1 conv3 / downsample(출력 0.8 MB, `_sr`이면 residual 0.8 MB도 읽음)로, 하나에 0.31–0.34 → 0.17–0.22 ms다. 다 얻으면 DPU S(12.51 ms)보다 빠르다.
- **weight는 두 벌로 해도 그대로다.** weight가 드러나는 것은 기다림이 아니라 대역 때문이다. layer4의 1×1 / 3×3 conv는 run마다 1–2.4 MB를 읽고, GEMM은 0.09–0.2 ms다.
- **fc는 run 0.32 ms 가운데 GEMM이 0.014 ms다.** 나머지는 weight 2 MB LOAD다. `EVTA_MEMEXP`가 fc의 LOAD는 줄이지 않아 §5.14 표의 weight 몫에는 들지 않았다.

**GEMM 7.97 ms(이론 7.19)와 GEMM 밖 고정 시간:**

| 층 | 이론 | GEMM step | 차이 | 고정<br>(전송을 뺀 run − GEMM − ALU) |
|---|---|---|---|---|
| conv0 + maxpool | 0.27 | 0.45 | 0.18 | 0.44 |
| conv1 | 1.63 | 1.74 | 0.11 | 0.20 |
| conv2 | 3.22 | 3.30 | 0.08 | 0.19 |
| conv3 | 1.43 | 1.74 | **0.31** | 0.28 |
| downsample | 0.63 | 0.71 | 0.08 | 0.09 |
| avgpool + fc | 0 | 0.04 | 0.03 | 0.32(fc weight) |

- 이론 = MAC / (1,024 MAC × GEMM 560.5 MHz). GEMM step은 하드웨어가 센 GEMM 반복(reset 포함)이다.
- **차이의 대부분은 bias reset step이다.** 출력 픽셀 × 출력 블록 짝마다 한 step이다. 입력 블록 짝 수가 적은 conv일수록 비율이 크다.
  - conv3의 입력이 64 / 128 / 256 / 512채널이면 GEMM의 1/2, 1/4, 1/8, 1/16이다.
  - 모델 전체로 약 0.5 ms다.
- conv0은 48채널(블록 3개)이라 K2 짝이 하나 남는다. 짝 하나 + 홑 하나가 되어 step이 1.5배 든다.

### 5.16 STORE와 다음 group의 GEMM 겹치기: acc ping-pong (`EVTA_ST_PP`, 12-12)

§5.15의 STORE 상한(−1.6 ms)을 vtalib만으로 얻는다. 하드웨어와 bitstream(`_sr` 판)은 그대로다.

**무엇을 바꿨나(`conv_kernel`)**
- **전:** group(출력 채널 묶음)의 STORE가 끝나야 다음 group의 첫 compute 명령이 시작한다.
  - 다음 group의 reset / GEMM은 STORE가 읽는 acc / out 자리에 쓴다.
  - 그래서 STORE 바로 뒤에서 store → compute token을 받았다.
- **후:** 각 thread의 acc 몫을 반으로 나누고, 이어지는 group이 두 반쪽을 번갈아 쓴다(`accBase`).
  - group 하나는 자기 반쪽만 쓴다. 따라서 바로 앞 group의 STORE와 겹쳐 돌 수 있다.
  - token은 같은 반쪽을 다시 쓰는 group, 곧 두 group 뒤의 시작에서 받는다(`gAhead.st`: 아직 받지 않은 token의 수와 반쪽).
  - run 끝에서는 남은 token을 모두 받는다. 그래서 run 경계(`EVTA_CHAIN`)는 전과 같다.
  - bias를 tile 사이에 남겨 두는 기록(`EVTA_BIAS_KEEP`)은 반쪽마다 따로 둔다.
- **대가:** 반쪽에 들어가는 kernel 수(nF)가 줄 수 있다. 그러면 group이 늘어 입력 tile을 더 자주 LOAD한다.

**어느 conv에 켜나(`EVTA_ST_PP`, 기본 1)**

| 값 | 켜는 conv |
|---|---|
| 0 | 없음(전과 같음) |
| 1 | 1×1 conv 가운데<br>반쪽에서도 nF가 그대로인 것(공짜)<br>또는 KN ≥ 4 C(nF가 줄어도) |
| 2 | 1과 같은 규칙, 3×3 conv도 |
| 3 | 모든 일반 conv, 늘 |

- 모든 값에서 depthwise, conv + pool, residual을 inp에 둔 epilogue, 출력 표(LUT)는 빼고, `EVTA_LOAD_AHEAD`가 꺼져도 끈다.
- 처음에는 "1×1, KN ≥ 2 C"로 시작했다. 층별로 재 보니 규칙을 바꿔야 했다.
  - layer3 downsample(512 → 1024)은 nF가 반이 되어 0.35 → 0.39 ms로 느려졌다.
  - layer1·2 conv1(KN < C)은 nF가 그대로여서 0.20 → 0.17 ms로 빨라졌다.
- 그래서 지금 규칙("공짜 또는 KN ≥ 4 C")이 되었다.

**1장 ms(`_sr` 판, `THROUGHPUT 1`, 번갈아 2번 평균):**

| 모델 | 끔(0) | **1(기본)** | 2 | 3 | §5.15 상한 |
|---|---|---|---|---|---|
| Resnet50Tv | 13.49 | **12.27** | 12.27 | 12.42 | 11.89 |
| Resnet50 | 13.46 | **12.21** | 12.21 | 12.34 | 11.80 |
| MobileNetV2Tf | 5.71 | **5.35** | 5.34 | 5.34 | 4.87 |
| Resnet18 | 5.23 | 5.22 | 5.22 | 5.25 | 4.99 |
| VGG16 CIFAR-10 | 2.01 | 2.01 | 2.01 | 2.00 | – |
| DeiT-tiny | 68.25 | 67.83 | 67.52 | 67.58 | – |

- Resnet50Tv 12.27 ms는 DPU S(12.51 ms, 같은 2,048 MAC)보다 빠르다. 상한 −1.6 ms 가운데 −1.22 ms를 얻었다.
- 출력은 그대로다. 7개 모델의 conv dump가 1과 2 모두 0과 같았고, Resnet50Tv / Resnet18 / Resnet50 / MobileNetV2Tf 300장 출력 hash도 같았다.
  - 그래서 정확도 표는 §5.14와 같다.
  - PC 시뮬레이터 `k2_conv_test`(O2 끔 / 켬)도 결과가 같고, 남은 token은 0이다.

**Resnet50Tv 층별 run 합(ms, `EVTA_REPLAY_LOG=2`):**

| 층 | 끔 | 1(기본) | 3 | STORE 안 기다림<br>(§5.15 상한) |
|---|---|---|---|---|
| conv0 + maxpool | 1.24 | 1.24 | 1.24 | 1.20 |
| conv1(1×1 축소) | 2.81 | **2.62** | 2.68 | 2.56 |
| conv2(3×3) | 3.94 | 3.94 | 3.99 | 3.80 |
| conv3(1×1 확장) | 3.59 | **2.76** | 2.76 | 2.61 |
| downsample | 1.43 | **1.24** | 1.28 | 1.20 |
| avgpool + fc | 0.40 | 0.40 | 0.40 | 0.40 |
| 합 | 13.41 | **12.19** | 12.34 | 11.76 |

- **가장 큰 몫은 layer1·2 conv3 / downsample이다.** 하나에 0.31–0.34 → 0.17–0.22, 0.21 → 0.14 ms다.
- **3으로 3×3 conv까지 켜면 느려진다.** layer3 conv2가 0.234 → 0.243 ms가 된다. nF가 반이 되어 입력을 두 번 LOAD하는데, 이 conv는 GEMM에 묶여 있어 STORE를 겹쳐도 얻는 것이 적다.
- **상한까지 남은 것은 0.43 ms다.** conv2가 0.14, conv3가 0.15, conv1이 0.06이다.
  - conv2와 layer3·4는 nF를 줄이지 않고 겹쳐야 한다.
  - 그러려면 하드웨어 쪽이 필요하다. 하나는 out 버퍼를 두 벌로 하거나 STORE가 읽을 out 주소에 offset을 주는 것이다.
  - 다른 하나는 §5.15의 bias reset을 첫 GEMM에 합쳐 acc를 덜 쓰는 것이다.

### 5.17 out 버퍼를 두 page로: 3×3 conv도 STORE와 겹치기 (`OPG=1`, `_opg`, `EVTA_OUT_PAGE`, 12-12)

§5.16의 acc ping-pong은 nF(group 하나의 kernel 수)를 반으로 줄여야 해서 3×3 conv와 layer3·4에서는 쓰지 못했다. out 버퍼를 두 배로 키워, acc는 그대로 두고 out만 두 page로 번갈아 쓴다.

![out 두 page](figs/r50_hw_07_pages.svg)

- **그림:** out이 한 벌일 때와 두 page일 때다. 아래 두 칸은 §5.16(acc ping-pong)과 이 절의 이득이다.

**왜 나누기가 아니라 두 배인가**
- 지금 하드웨어는 out 주소가 acc 주소와 같다(`out_mem[VTA_ACC_BUFF_DEPTH]`, GEMM이 acc[dst]에 쓸 때 int8을 out[dst]에도 씀).
- 지금 out을 둘로 나누면 group 하나가 쓰는 acc도 반이 된다. §5.16과 같아 얻는 것이 없다.
- STORE는 out만 읽고 acc는 읽지 않는다. 그래서 out만 두 벌이면, 다음 group이 acc 전체를 써도 앞 group의 STORE와 부딪치지 않는다.
- 판 이름의 버퍼 크기(`16_16_19_18` = uop / inp / wgt / acc)에는 out이 없다. out 깊이는 acc 깊이를 따른다. 그래서 두 배는 `_opg`로 표시한다.

**바꾼 것**

| 자리 | 내용 |
|---|---|
| ISA | `VTAGemInsn.out_page`(pad 비트 하나): 이 명령의 int8을 out entry dst + page × 4096에 씀 |
| HLS compute(`vta.cc`, `VTA_OPG`) | GEMM 명령 word에 out_page를 실어 `gemm_2clka`로 보냄. ALU는 그대로 page 0에 씀 |
| RTL | `sa_uexp`(명령 → step 맨 위 비트) → `sa_ctrl`(FIFO, tag) → `gemm_sa`: O2에서 늘 0이던 반쪽 주소 비트 DW-1에 page. `sa_rmw`의 forwarding 비교는 그 비트를 뺌 |
| out 메모리(`gemm_2clk_bd`) | 반쪽마다 2048 → 4096 entry, 쓰기는 {page, row}, STORE 읽기는 entry 주소 비트 12(byte 주소 비트 16)로 page. BRAM 287 → 303 |
| 빌드 | Makefile `OPG=1`(O2 필요), HLS IP 이름 `_2clka9_opg` |
| vtalib(`conv_kernel`) | `evtaOutPage()`(판 이름 `_opg`, 시뮬레이터는 늘, `EVTA_OUT_PAGE=0\|1`). group마다 `VTASetOutPage(par)`, STORE는 `+ par × 4096`. acc와 `EVTA_BIAS_KEEP` 기록은 나누지 않음 |

- **어느 conv에:** `EVTA_ST_PP`가 켜는 조건(depthwise, conv + pool, residual을 inp에 둔 epilogue, 출력 표가 아님)에 더해, group 안에서 ALU가 out을 쓰지 않는 conv다.
  - requantize를 GEMM이 하고(rq), bias를 bias reset으로 넣고, epilogue(`res`)가 없어야 한다.
  - 그러면 1×1과 3×3을 가리지 않고 모든 plain conv에 쓴다. `_sr` 판의 residual conv(STORE가 더함)도 들어간다.
  - 다른 conv는 §5.16의 acc ping-pong 규칙을 그대로 쓴다.
- **token:** §5.16과 같다. group 시작에서 같은 page를 쓰는 STORE까지의 token을 받는다. 남은 STORE가 다른 방식(acc 반쪽)이면 부딪친다고 보고 받는다(`StPend.opg`).
- **막는 장치:** page 1이 켜진 채 ALU 명령을 넣으면 vtalib이 멈춘다(abort). ALU는 page 0에만 쓰기 때문이다.

**검증**
- **RTL 시험(`rtl/tb/run_g2sys.sh`, `OPG=1`):** HLS compute RTL + `gemm_2clk_bd`를 C 모델과 견준다.
  - GEMM마다 page를 무작위로 주고, STORE 포트로 두 page 8192 entry를 모두 읽는다.
  - 4 seed가 PASS다. page 1에도 entry 1,900–2,150개가 0이 아니다.
  - `OPG=0`(기존 IP) 2 seed도 PASS다.
- **PC 시뮬레이터(`k2_conv_test`, `EVTA_REQUANT=1 EVTA_BIAS_RESET=1`):** page 방식 run 45개. `EVTA_ST_PP=0`, page 끔 / 켬, O2 / K2 끔, `EVTA_BIAS_KEEP=0`이 모두 같은 hash이고 남은 token은 0이다.
- **보드:**
  - 7개 모델 conv dump 1,267개가 `_sr` 판과 같다. 같은 판에서 page 끔 / 켬도 같다.
  - Resnet50Tv / Resnet18 / Resnet50 / MobileNetV2Tf 300장 출력 hash가 `_sr` 판과 같다.
  - 출력이 같아 top-1은 그대로다(Resnet50Tv val 10,000장 75.50 %).

**빌드:**
- `_sr` 판과 같은 옵션 + `OPG=1`로 전체 배치했다. SAVTA 클럭은 맞았고, GEMM 클럭은 WNS −0.101 ns였다.
- `g2a_retime.tcl`로 MMCM 81.125 → 76.125(SAVTA 378.2 / GEMM 543.8 MHz)로 낮췄다. `_sr` 판(390.0 / 560.5)보다 3.0 % 낮다.
- gsr 배선에서 incremental로도 배치했다(cell 83 % 재사용). 배선 중 WNS가 −0.397 ns에서 멈춰 버렸다.
- 판: `..._2clka9_opg_dma2_w2i_st1_sr_378mhz_g544_bn_k2_o2pkh_grqa_rq.bin`. 보드 archive는 `bit/evta_single_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_378MHz_g544_261212/`다.

**배치 다시(클럭 되찾기):** 같은 opt dcp를 배치 지시어만 바꿔 넷을 동시에 돌렸다(`scripts/impl_var.tcl`, 배치 → phys_opt → 배선 → phys_opt 세 번).

| 배치 지시어 | 배선 뒤<br>SAVTA / GEMM WNS<br>ns | MMCM을 낮춘 뒤<br>SAVTA / GEMM<br>MHz |
|---|---|---|
| 기본(`Performance_ExtraTimingOpt`) | +0.037 / −0.101 | 378.2 / 543.8 |
| ExtraPostPlacementOpt | +0.012 / −0.085 | – |
| **AltSpreadLogic_high** | +0.028 / **−0.026** | **396.2 / 569.5** |
| Explore | 배선 중 −0.075 | – |
| ExtraNetDelay_high | 배선 중 −0.056 | – |

- **AltSpreadLogic_high가 가장 좋았다.** multi4 `_rqa`(§6.4)에서도 이 지시어만 맞았다. 이 판에서도 GEMM이 빽빽한 자리의 논리를 넓게 펴는 것이 통했다.
- MMCM 79.75로 396.2 / 569.5 MHz다. `_sr` 판(390.0 / 560.5)보다 1.6 % 높다.
- 판 `..._opg_dma2_w2i_st1_sr_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin`이 12-12부터 single `SYS_BIN`이다. 보드 archive는 `bit/evta_single_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_396MHz_g569_261212/`다.
- 7개 모델 dump 1,267개와 4개 모델 300장 hash가 `_sr` 판과 같다.

**1장 ms(`THROUGHPUT 1`, 번갈아 2번 평균):**

| 모델 | `_sr` 판<br>390.0 / 560.5 MHz<br>acc ping-pong | `_opg` 판<br>378.2 / 543.8 MHz<br>page 끔 | `_opg` 판<br>378.2 / 543.8 MHz<br>page 켬 | **`_opg` 판**<br>**396.2 / 569.5 MHz**<br>**page 켬** | `_sr` 판 대비<br>% |
|---|---|---|---|---|---|
| Resnet50Tv | 12.27 | 12.52 | 12.13 | **11.76** | −4.2 |
| Resnet50 | 12.21 | 12.46 | 12.09 | **11.72** | −4.0 |
| Resnet18 | 5.22 | 5.33 | 5.14 | **4.97** | −4.8 |
| MobileNetV2Tf | 5.35 | 5.46 | 5.24 | **5.09** | −4.9 |
| VGG16 CIFAR-10 | 2.01 | 2.02 | 2.01 | **1.99** | −1.0 |
| DeiT-tiny | 67.66 | 67.77 | 67.46 | **67.36** | −0.4 |

- 넷째 열은 따로 2번 번갈아 잰 평균이다(`_sr` 12.27, 378 MHz 12.13로 앞 열과 같았다).
- 같은 판에서 page를 켜면 Resnet50Tv가 3.1 %, MobileNetV2Tf가 3.9 % 빨라진다.
- **Resnet50Tv 11.76 ms는 DPU S(12.51 ms, 같은 2,048 MAC)보다 6.0 % 빠르다.**

**Resnet50Tv 층별 run 합(ms, `_opg` 판, `EVTA_REPLAY_LOG=2`):**

| 층 | page 끔 | page 켬 | STORE 안 기다림<br>(상한) |
|---|---|---|---|
| conv0 + maxpool | 1.27 | 1.27 | 1.23 |
| conv1(1×1 축소) | 2.68 | 2.62 | 2.62 |
| conv2(3×3) | 4.03 | **3.89** | 3.89 |
| conv3(1×1 확장) | 2.80 | 2.65 | 2.65 |
| downsample | 1.26 | 1.22 | 1.22 |
| avgpool + fc | 0.41 | 0.41 | 0.41 |
| 합 | 12.44 | **12.05** | 12.01 |

- **STORE 상한을 거의 다 얻었다.** 상한과의 차이는 0.04 ms(conv0 + maxpool, pool이 있어 빠짐)다.
- §5.16에서 얻지 못한 conv2(3×3)도 상한에 닿았다. layer1의 conv2가 하나에 0.269 → 0.240 ms다.
- 처음 배치에서는 클럭이 3 % 낮았다. 배치 지시어를 바꿔 되찾았다(위 표, 11.76 ms).

### 5.18 bias를 첫 GEMM에 넣기: 1×1 conv의 bias reset 없애기 (`BFOLD=1`, `_bf`, `EVTA_BIAS_FOLD`, 12-12)

§5.15에서 GEMM step의 이론과 실제 차이는 대부분 bias reset step이었다. bias reset은 tile의 출력 자리마다 acc = bias를 쓰는 GEMM 한 바퀴다. 1×1 conv는 첫 입력 블록의 GEMM이 출력 자리를 한 번씩만 쓴다. 그래서 그 GEMM이 acc[dst] 대신 bias 줄에서 시작하면 reset 바퀴를 뺄 수 있다.

**상한(시간만 재는 `EVTA_TIME_NO_BRESET=1`, 1×1 conv의 bias reset GEMM만 뺌, 결과는 틀림, 378 MHz `_opg` 판, 2번 평균, 1장 ms):**

| 모델 | 지금 | reset 뺌 | 차이 |
|---|---|---|---|
| Resnet50Tv | 12.13 | 11.90 | −0.23 |
| Resnet50 | 12.09 | 11.87 | −0.22 |
| MobileNetV2Tf | 5.25 | 5.15 | −0.09 |
| Resnet18 | 5.14 | 5.14 | 0 |

- §5.15에서 센 0.5 ms보다 작다. reset step의 일부는 다른 일과 겹쳐 있었다.
- 3×3 conv는 한 명령 안에서 같은 출력 자리를 9번 쓴다. 그래서 이 방법을 쓸 수 없다. 다만 reset의 비중이 1/18 이하로 작다.

**바꾼 것**

| 자리 | 내용 |
|---|---|
| ISA | `VTAGemInsn.bias_add`(1 bit), `bias_base`(12 bit, pad_1): reset이 아닌 step이 acc[bias_base + it_out](dst의 acc 반쪽) + row를 acc[dst]에 씀 |
| HLS compute(`VTA_BFOLD`) | 명령 word 위에 {bias_base, bias_add}(word 155 → 168 bit) |
| `sa_uexp` | bias_add 명령을 받을 때 bias_base를 옆 FIFO(`m_bb`)로 보냄. step에는 {bf, of}(바깥 loop 첫 step) 2 bit만 |
| `sa_ctrl` | bias_base queue(4개), step을 내보낼 때 주소를 셈(명령 첫 step = bias_base, 바깥 loop가 넘어가면 + 1). acc 읽기 주소(bias ? src : bf ? baddr : dst)를 tag pipeline 첫 단에서 골라 따로 실어 보냄(`tag_ra`) |
| `sa_rmw` | `RAI`: 읽기 주소를 `tag_ra` 그대로(앞의 고르기 없음), bias 줄 + row를 씀 |
| newrun(`NR`) | weight run이 바뀌는지의 비교를 `sa_ctrl` 입력에서 `sa_uexp` 출력 레지스터에 넣을 때로 옮김(step 맨 위 1 bit) |
| vtalib(`conv_kernel`) | `evtaBiasFold()`(판 이름 `_bf_`, 시뮬레이터 늘, `EVTA_BIAS_FOLD`): bias reset을 쓰는 1×1 conv(x가 안쪽인 `gemmop_1x1`)에서 reset GEMM을 빼고, 첫 입력 블록 GEMM 앞에 `VTASetBiasAdd(1, 그 thread의 bias 줄)`. O2의 홀수 마지막 kernel은 + slot |

**timing을 맞추기까지(GEMM 580 MHz 목표, 기본 배치)**

| 판 | 바꾼 것 | GEMM WNS<br>ns | 가장 나쁜 경로 |
|---|---|---|---|
| 첫 판 | step마다 bias 주소 12 bit + bf | −0.208 | `sa_uexp` `od` → `sa_ctrl` newrun → tready → `od` CE |
| b2 | 주소를 옆 FIFO로, step엔 2 bit | −0.215 | `od` → newrun → tready → `sa_ctrl` FIFO WE |
| b3 | newrun을 `sa_uexp`로(`NR`) | −0.147 | tag → `sa_rmw` 읽기 주소 3:1 → acc BRAM 주소 |
| b4 | 읽기 주소를 tag 첫 단에서(`tag_ra`) | 배선 실패 | 기본 배치: HLS compute 쪽 혼잡으로 7 net 미배선 |
| b4 | 같은 opt dcp, AltSpreadLogic_medium | **−0.041** | |

- 첫 판과 b2는 AltSpreadLogic_high로 배치해도 −0.175 ns 아래였다. 그만큼 클럭을 낮추면 얻는 2 %보다 잃는 것이 커서 RTL을 고쳤다.
- b4는 AltSpreadLogic_high가 배선을 끝내지 못했고(겹친 node 8만 개), ExtraPostPlacementOpt는 늦어 멈췄다.
- AltSpreadLogic_medium 판을 `g2a_retime.tcl` MMCM 79.0으로 맞췄다: **SAVTA 392.5 / GEMM 564.3 MHz**(`_opg` 396.2 / 569.5보다 0.9 % 낮음).
- 판 `..._opg_bf_dma2_w2i_st1_sr_392mhz_g564_bn_k2_o2pkh_grqa_rq.bin`이 12-12 밤부터 single `SYS_BIN`이다. 보드 archive는 `bit/evta_single_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_392MHz_g564_261212/`다(기본 배치가 실패해 export가 없어, hwh는 BD의 hw_handoff에서, build_info는 `build_info.sh write`로 따로 만듦).

**1장 ms(`THROUGHPUT 1`, 번갈아 2번 평균, 실행 파일은 §5.19의 `EVTA_WGT_PP` 포함):**

| 모델 | `_opg` 판<br>396.2 / 569.5 MHz | **`_bf` 판**<br>**392.5 / 564.3 MHz** | `_bf` 판,<br>`EVTA_BIAS_FOLD=0` |
|---|---|---|---|
| Resnet50Tv | 11.31 | **11.10** | 11.38 |
| Resnet50 | 11.26 | **11.06** | 11.32 |
| MobileNetV2Tf | 5.09 | **5.03** | 5.12 |
| Resnet18 | 4.97 | 5.00 | 5.00 |
| VGG16 CIFAR-10 | 2.01 | 1.99 | 1.99 |
| DeiT-tiny | 67.23 | **66.79** | 67.26 |

- 같은 판에서 bias 합치기가 Resnet50Tv 2.4 %, MobileNetV2Tf 1.8 %를 줄인다. 클럭이 0.9 % 낮아도 `_opg` 판보다 1.8 % 빠르다.
- Resnet18은 1×1 conv가 거의 없어 클럭만큼 느리다(+0.6 %).
- 7개 모델 dump 1,267개와 4개 모델 300장 hash가 `_opg` 판과 같다.

**검증**
- **PC 시뮬레이터(`k2_conv_test`, `EVTA_REQUANT=1 EVTA_BIAS_RESET=1`):** bias 더하기 step 6,860개. 끔 / 켬, O2 / K2 끔, `EVTA_BIAS_KEEP=0`, `EVTA_ST_PP=0`이 모두 같은 hash, 남은 token 0.
- **RTL 시험(`run_g2sys.sh OPG=1 BF=1`):** reset이 아닌 GEMM의 1/3에 무작위 bias_base. 바꿀 때마다 seed 1–6 PASS(newrun 이동 뒤 cycle 수도 같음). `BF=0`(page만) 회귀 seed도 PASS.
- **보드(첫 판, MMCM을 354.6 / 509.7 MHz로 낮춘 시험판):** 7개 모델 dump 1,267개가 기본 판과 같다. 같은 판에서 끔 → 켬이 Resnet50Tv 12.70 → 12.42 ms(−2.2 %), MobileNetV2Tf 5.48 → 5.37 ms(−2.1 %)다.

### 5.19 1×1 conv의 weight를 GEMM과 겹쳐 받기 (`EVTA_WGT_PP`, 12-12)

396 MHz 판에서 GEMM 밖 시간을 다시 쟀다. weight LOAD를 1 element로 줄이면(`EVTA_MEMEXP=2`, 결과는 틀림) Resnet50Tv run 합이 11.69 → 10.44 ms다. 대역이 아니라 겹치지 않는 것이 문제였다.

**원인:** 큰 1×1 conv는 group마다 thread의 weight 전부를 입력 블록 0과 함께 LOAD 하나로 받는다(`wgtAll`; layer4는 thread 칸 256 KB를 꽉 채움). 다음 group의 weight는 이번 group의 마지막 GEMM 뒤에야 그 칸에 들어간다. 그래서 LOAD와 GEMM이 줄을 선다.
- layer4_1 conv1: run 210 µs = weight 1.05 MB(약 9 GB/s로 115 µs) + GEMM 94 µs. weight를 줄이면 110 µs.

**바꾼 것(vtalib `conv_kernel`, `wgtAlt`):** group이 둘 이상인 `wgtAll` 1×1 conv(K2 짝, 입력 블록 수가 짝수)
- weight를 입력 블록 짝마다(kernel 줄마다 2 entry) thread 칸의 ring 3칸에 받는다(`[slot][kernel][c, c + 1]`, `wgtQ` 배치).
- 짝 j + 1의 LOAD는 짝 j의 step에 넣는다. 그 칸에 있던 짝 j − 2의 GEMM은 두 step 앞이라, `EVTA_INP2` token으로 이미 끝나 있다.
- group 경계도 잇는다(`wChain`): 여분 inp2 token을 거두지 않고 다음 group에 넘기며, 마지막 짝 step에서 다음 group의 첫 짝을 받는다. `ahead`일 때만.
- group이 하나인 conv는 그대로다(`wgtKeep`이 다음 tile 호출에서 weight를 다시 쓴다).

**거친 길(Resnet50Tv run 합, ms):**

| 방식 | run 합 | 왜 |
|---|---|---|
| 전(`wgtAll`) | 11.69 | LOAD와 GEMM이 줄을 섬 |
| thread 칸 두 반쪽에 큰 묶음(32–64 블록) | 11.63 | 긴 LOAD 하나가 load queue의 입력 LOAD들을 막음 |
| 위 + 다음 묶음을 한 step 일찍 | 11.53 | 같음 |
| 짝 하나씩, L step 앞서(L = 1 / 2 / 4 / 8) | 11.22 / 11.24 / 11.32 / 11.45 | L이 크면 group 시작에 몰아 받는 몫이 큼 |
| 짝 하나씩 + group 경계 잇기 | 11.22 | |
| 묶음 4 / 8 / 16 블록(ring 3칸) | 11.35 / 11.52 / 11.63 | 묶음이 크면 입력 LOAD를 막음 |
| weight LOAD 없음(상한, 결과 틀림) | 10.44 | |

- 기본은 짝 하나(`EVTA_WGT_PP_Q=2`), 곧 한 짝 앞서 받고 ring 3칸이다.
- 남은 0.8 ms는 대역이다. ~~짝마다 512 B 줄의 작은 LOAD라 weight를 약 6 GB/s로 읽는다~~(layer4_1 conv1 179 µs). 12-16에 재 보니 512 B 줄로도 10.2 GB/s였다. run이 LOAD에 묶여 있고 LOAD는 포트 한계로 돈다(§5.32).

**검증:** PC 시뮬레이터 `k2_conv_test`에 Resnet50 layer3·4 1×1 꼴 넷을 더했다. 끔 / 켬, K2 / O2 조합, 묶음 크기 4가지가 모두 같은 hash, 남은 token 0. 보드 7개 모델 dump 1,267개가 끔과 같다.

**1장 ms(`_bf` 판 392.5 / 564.3 MHz, 번갈아 2번 평균):**

| 모델 | `EVTA_WGT_PP=0` | **1(기본)** |
|---|---|---|
| Resnet50Tv | 11.62 | **11.10** |
| Resnet50 | 11.58 | **11.06** |
| MobileNetV2Tf | 5.03 | 5.03 |
| DeiT-tiny | 66.95 | 66.86 |
| Resnet18 / VGG16 | 5.00 / 1.99 | 그대로 |

- Resnet50Tv 11.10 ms는 DPU S(12.51 ms, 같은 2,048 MAC)보다 11.3 % 빠르다.

### 5.20 두 장을 묶어 weight를 한 번만 읽으면: 상한 (`EVTA_TIME_BATCH2`, 12-12)

batch 1에서는 이미지마다 weight 25 MB를 다시 읽는다. 두 장을 conv마다 같이 돌리면 group마다 weight를 한 번 받아 두 장의 tile에 쓸 수 있다. 처리량은 좋아지고, 한 장의 지연은 두 장을 기다리는 만큼 늘어난다.

**잰 방법(시간만, 결과는 틀림):** `EVTA_TIME_BATCH2=1`이면 일반 conv마다 입력 높이를 두 배(두 장을 위아래로 붙인 꼴)로 하여 임시 버퍼에서 돈다. conv0(줄 단위 입력), pool, depthwise, inp residual은 뺀다.
- tile 하나인 conv는 tile도 두 배로 해서 weight를 한 번만 받는다. 단 두 배 tile의 출력이 512 entry를 넘으면(layer2 conv2, 2 × 28 × 28) 원래 tile 둘로 나눈다. 처음에는 그냥 두 배로 했더니 kernel이 하나도 들어가지 않아 GEMM이 0이었다.
- tile이 여럿인 conv(layer1·2)는 tile 크기를 그대로 둔다.
- 그 run 시간의 반을 "두 장 묶음의 장당 시간"으로 본다. GEMM step이 모든 conv에서 정확히 2배인 것을 확인했다.

**Resnet50Tv run 합(ms, `_bf` 판 392.5 / 564.3 MHz, `EVTA_ASYNC=0`):**

| 층 | 지금 | 두 장 묶음, 장당 | 차이 |
|---|---|---|---|
| conv1(1×1 축소) | 2.36 | 2.03 | −0.34 |
| conv2(3×3) | 3.78 | 3.54 | −0.25 |
| conv3(1×1 확장) | 2.21 | 2.04 | −0.17 |
| downsample | 1.04 | 0.90 | −0.14 |
| conv 합 | | | **−0.89** |

- 층별로 layer1 −0.07, layer2 −0.11, layer3 −0.21, layer4 −0.49 ms다. weight가 큰 뒤쪽 층일수록 크다.
- conv0 + maxpool(1.23 ms)과 avgpool + fc(0.40 ms)는 넣지 않았다. fc도 묶으면 weight 2 MB 읽기가 반이 되어 약 0.15 ms를 더 얻는다.
- 다 하면 처리량이 장당 약 1 ms(9 %) 준다: Resnet50Tv 11.10 → 약 10.1 ms.

**하려면 바꿀 곳:** 컴파일러(VTASave)가 두 장의 활성값 버퍼를 따로 두고, SAVTA conv 호출 하나에 두 장의 입력 / 출력을 넘긴다. vtalib `conv_kernel`은 group 안에서 weight를 받은 뒤 두 장의 tile을 차례로 돈다(acc / inp에 두 장 몫). CPU 연산은 두 번 부른다. 실행 / 평가 main은 두 장씩 넣는다.

### 5.21 지금 남은 시간과 conv0 분해 (12-12 ~ 13)

**지금 판(`_bf` 392.5 / 564.3 MHz, `EVTA_WGT_PP` 켬)의 Resnet50Tv run 합(ms, `EVTA_ASYNC=0`, `EVTA_REPLAY_LOG=2`):**

| 층 | run 합 | GEMM step | ALU | GEMM · ALU 밖 | weight<br>MB | 입력<br>MB |
|---|---|---|---|---|---|---|
| conv0 + maxpool | 1.23 | 0.44 | 0.45 | 0.34 | 0.20 | 1.10 |
| conv1(1×1 축소) | 2.36 | 1.62 | 0 | 0.74 | 4.33 | 6.02 |
| conv2(3×3) | 3.78 | 3.28 | 0 | 0.50 | 12.68 | 2.28 |
| conv3(1×1 확장) | 2.21 | 1.42 | 0 | 0.79 | 5.03 | 2.36 |
| downsample | 1.04 | 0.62 | 0 | 0.42 | 3.29 | 2.20 |
| avgpool + fc | 0.40 | 0.04 | 0.03 | 0.33 | 2.06 | 0.10 |
| 합 | 11.02 | 7.43 | 0.48 | 3.11 | 27.6 | 14.1 |

- GEMM step = 하드웨어가 센 GEMM 반복 / 564.3 MHz, ALU = ALU 반복 × 2 cycle / 392.5 MHz(아래 conv0에서 확인).
- GEMM 이론(MAC / 1,024 / 564.3 MHz)은 7.13 ms다. GEMM step과의 차이 0.30 ms는 conv0의 짝 낭비(0.17)와 3×3 conv의 bias reset이다.
- STORE 기다림은 거의 0이다(§5.17). GEMM · ALU 밖 3.1 ms는 대부분 weight / 입력 LOAD가 GEMM과 다 겹치지 못한 몫, run 시작 / 끝, fc의 weight 2 MB다.

**conv0 분해(장당 µs, 시간만 재는 스위치):**

| 경우 | conv0 run 합 | run별 |
|---|---|---|
| 그대로(tile 줄마다 run, 4개) | 1,229 | 396 / 280 / 277 / 277 |
| pool 없음(`EVTA_TIME_NO_POOL=1`, 결과 틀림) | 811 | 287 / 177 / 174 / 173 |
| 입력 LOAD 줄임(`EVTA_MEMEXP=1`) | 1,154 | |
| STORE 줄임(`EVTA_MEMEXP=8`) | 1,192 | |
| 입력을 한 번에(`EVTA_INPUT_STREAM=0`, run 1개) | 1,068 | (CPU 묶기가 run 밖으로 빠짐) |

- **pool이 0.42 ms다.** ALU 반복 8.8만 번(run마다 2.2만)이 반복당 약 2 cycle이다. ALU MAX는 acc를 두 번 읽고 한 번 쓰는데, HLS compute의 acc 포트로는 반복마다 2 cycle이 든다.
- **GEMM은 0.44 ms, 이론은 0.27 ms다.** 입력을 48채널(블록 3개)로 묶어 탭마다 짝 + 홑 2 step이라 출력 하나에 8 step이 든다(입력 32칸 × 8 = 256칸에 진짜 곱셈 147개, 57 %). 마지막 탭(원래 filter의 7번째 줄)은 블록 2가 전부 0이다.
- **첫 run이 다른 run보다 약 115 µs 길다.** pool을 빼도 같아 pool과는 상관없다. 원인은 아직 재지 않았다.
- **run 경계 3번이 약 0.05 ms다.** run 4개 합과 run 1개의 차이에서 첫 run 몫을 뺀 값이다.
- **입력 기다림은 없다.** CPU 입력 묶기(장당 0.44 ms + flush 0.05 ms)는 첫 조각만 드러나고 나머지는 앞 run과 겹친다. 문장별 시간 실행 파일로 1장 처리량이 흘려 넣기 켬 14.35, 끔 14.65 ms라 지금 방식이 0.30 ms 빠르다. pool을 빼면 13.93 ms(−0.42)다.

**pool 패스를 vtalib만으로는 줄일 수 없다.**
- ALU MAX는 `dst = max(dst, src)`라 연산 하나가 값 둘을 비교한다. 3 × 3 / 2 window는 가로 3개, 세로 3개를 비교해야 한다.
- 가로는 짝수 열에 왼쪽 / 오른쪽 열을 제자리에서 넣는 2패스(tile 줄 × 14열, 약 812번)다.
- 세로는 pool 결과를 STORE가 연속으로 읽을 수 있게 따로 모아야 한다(STORE는 SRAM을 건너뛰며 읽지 못한다). 0으로 비운 자리에 세 줄을 MAX로 넣는 3패스(14 × 14 × 3 = 588번)다.
- 세로를 먼저 해도 812 + 588 = 1,400번으로 같다. 5 → 4패스로 줄일 수 있다고 처음에 셈한 것은 모으기 패스를 빠뜨린 잘못이었다.

**conv0에 남은 후보(장당):**

| 후보 | 얻을 몫 | 바꿀 곳 |
|---|---|---|
| pool을 STORE에서(conv 출력 int8을 store DMA가 3줄씩 읽어 3 × 3 / 2 max, `_sr`의 residual 더하기와 같은 자리) | 약 0.4 ms(compute에서 ALU 패스가 빠지고, STORE는 다음 tile의 GEMM과 겹침) | **하드웨어**(`store_dma.v` 줄 버퍼) + vtalib |
| STORE가 SRAM을 건너 읽기(세로 2패스를 제자리에서, 모으기 없음) | 약 0.08 ms | **하드웨어**(store) + vtalib |
| 탭에 입력 4줄(묶은 입력 한 줄 = 원래 4줄 × 7 × 3 = 84 → 96채널, 탭 둘: 6 step, 둘째 탭을 64채널로 하면 5 step) | 0.11–0.17 ms(CPU 묶기가 약 2배) | 컴파일러(`getConv0Pack`) + vtalib(묶기, 탭 간격 2) |
| 첫 run의 115 µs, run 경계 | 약 0.16 ms | 재 봐야 함 |

- **두 장 묶음(§5.20)은 하지 않는다.** 처리량은 약 9 % 줄지만 1장 지연이 두 장 몫으로 는다(12-13 결정).

### 5.22 max pool을 STORE에서 (`SPOOL=1`, `_sp`, 12-13)

**왜.** conv0 + maxpool(3 × 3 / 2 / pad 1)의 pool은 ALU MAX 패스 5개(가로 2, pool 영역 reset 뒤 세로 3)였다. 앞뒤 그림은 §5.13의 그림 아래쪽에 있다. 장당 0.42 ms가 compute 줄에서 GEMM과 차례로 돌았다(§5.21). ALU의 MAX는 값 둘씩만 비교하고 STORE는 SRAM을 건너 읽지 못해, vtalib만으로는 1,400번 아래로 줄일 수 없었다.

**무엇을.** conv의 GEMM이 requantize한 int8을 out에 쓰고, STORE가 conv tile(halo 포함)을 줄 순서로 읽으면서 pool한다. max와 requantize는 둘 다 단조라 순서를 바꿔도 byte가 같다.

```
out SRAM ─(16 B/cycle)─> 가로 max 3 ─(emit 열만)─> 세로 max(줄 버퍼 64 entry) ─> pq(16) ─> W(1/4 크기)
```

- **명령:** STORE의 빈 비트 [191:160](`VTAMemInsn.spool`)에 tile 폭 / 높이, 3 × 3 여부, 왼쪽 / 위 halo, 켬 비트를 넣는다. issuer는 pool된 줄만큼 AW를 낸다(전과 같음).
- **pool reader(`store_dma.v` `POOL`):** 명령의 첫 burst를 W engine이 꺼낼 때 tile 읽기를 시작한다. 고정 지연 파이프라인이다.
  - A: entry를 레지스터에 받는다.
  - B1, B2: 앞 두 entry와 가로 max를 내고, emit할 열만 남긴다.
  - C: 그 열의 줄 버퍼 값을 읽는다.
  - D: 세로 max를 내고, emit할 줄이면 pq에 넣는다. 줄 버퍼에는 emit 줄이면 가로 max(다음 창과 겹침), 아니면 max를 쓴다.
  - 없는 칸은 −128이라 relu가 없어도 맞다. W engine은 pool burst의 beat를 out_mem 대신 pq에서 가져온다.
- **vtalib(`evtaStorePool`, `EVTA_STORE_POOL`):** `sPool`이면 다음과 같이 돈다.
  - `rqConv`: GEMM이 out에 int8을 쓴다.
  - pool reset과 ALU 패스, acc의 pool 영역(`poolP`)이 없어진다.
  - pool conv도 out 두 page(§5.17)를 쓴다.
  - STORE는 kernel마다 `VTASetStorePool`을 붙인 conv tile 하나다.
  - 조건: `_rq`, tile ≤ 255 × 255, pool된 폭 ≤ 64.

**확인.**
- RTL `POOL=1 [RES=1] rtl/tb/run_store_dma.sh`: 명령의 약 절반이 무작위 pool(3 × 3 halo 4가지, 2 × 2, 폭 1–64)이다. residual + pool seed 9개(out_mem 지연 1 / 2), pool만 3개, 기존 판 3개 모두 오류 0이다.
- 시뮬레이터 `run_spool_test.sh`: K2 / O2 4조합 × conv + pool 6경우가 ALU 방식과 hash가 같고, CPU maxpool과 0 differ다.
- 보드: 7개 모델 conv dump 1,267개(maxpool 출력 포함)가 지금 판(ALU pool)과 같다. 4개 모델 300장 출력 hash가 같다.

**결과(기본 배치, timing을 맞추려 MMCM을 낮춘 373.8 / 537.3 MHz 판, 처리량 ms, 2번 번갈아 잰 평균):**

| 모델 | 지금 판 `_bf`<br>392.5 / 564.3<br>ALU pool | `_sp` 373.8 / 537.3<br>ALU pool<br>(`EVTA_STORE_POOL=0`) | `_sp` 373.8 / 537.3<br>STORE pool | STORE pool<br>(같은 판) |
|---|---|---|---|---|
| Resnet50Tv | 11.10 | 11.44 | **10.93** | −0.51 (−4.5 %) |
| Resnet18 | 5.00 | 5.18 | **4.66** | −0.52 (−10.0 %) |
| VGG16 CIFAR-10 | 1.995 | 2.017 | **1.974** | −0.04 (−2.1 %) |

- 얻은 몫 0.51 ms는 pool ALU 시간(0.42 ms)보다 크다. pool 영역이 acc에서 빠지고, pool conv가 out 두 page로 다음 tile의 GEMM과 STORE를 겹친 몫이다.
- 기본 배치는 GEMM −0.121 / SAVTA −0.081 ns였다. 실패 경로는 `gemm_sa` 안이 대부분이고, store 쪽은 원래 있던 residual add(`fq_rp → s1`, `cq_n → wvalid`) 경로다. pool reader 경로는 없다.

**클럭 되찾기.** 같은 opt checkpoint를 placer 방식 8가지(`impl_var.tcl`)와 incremental 4가지(`incr_impl.tcl`)로 돌렸다(동시에, 약 1–4시간).

| 배치 | SAVTA WNS<br>ns | GEMM WNS<br>ns | 클럭<br>SAVTA / GEMM MHz |
|---|---|---|---|
| 기본(Performance_ExtraTimingOpt) | −0.081 | −0.121 | 373.8 / 537.3 |
| AltSpreadLogic_medium | +0.002 | −0.098 | 378.8 / 544.7 |
| ExtraTimingOpt | −0.042 | −0.077 | 383.9 / 552.0 |
| ExtraNetDelay_high | 0.000 | −0.075 | (retime 실패) |
| Explore | −0.020 | −0.084 | |
| AltSpreadLogic_low / _high | −0.039 / −0.082 | −0.134 / −0.148 | |
| ExtraPostPlacementOpt | −1.219 | −0.971 | |
| WLDrivenBlockPlacement | – | – | hold fix에서 4시간 넘게 멈춰 끔 |
| **incremental, `_bf` 392 판(`rt_med.dcp`) 기준,<br>TimingClosure** | **+0.022** | **0.000** | **403.1 / 579.4** |
| incremental, `_bf` 392 판 기준, RuntimeOptimized | +0.005 | 0.000 | 403.1 / 579.4 |
| incremental, `_bf` 392 판 기준, Quick | −4.092 | −2.654 | (새 회로를 최적화하지 않음) |
| incremental, `_bf` b4 AltSpreadLogic_high 배선 기준 | +0.001 | −0.021 | 397.5 / 571.4 |
| incremental, `_opg` 396 판 기준 | – | – | 셀 일치 80 % 미만, Vivado가 멈춤 |

- incremental은 셀 98.4 %, net 99.3 %가 기준 판과 같은 이름이라 배치 / 배선을 그대로 다시 썼다. HLS IP는 `_bf`와 같고, 새로 놓인 것은 store pool 회로 정도다. 목표 클럭에서 timing을 맞춰 `_bf`(392.5 / 564.3)보다 2.7 % 높다.
- 클럭 차이가 GEMM 경로 몇 ps에 달린 판에서는 배치 방식을 바꿔 다시 놓는 것보다 앞 판에서 incremental로 잇는 쪽이 낫다.

**결과(`..._sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`, 403.1 / 579.4 MHz, 처리량 ms, 2번 번갈아 잰 평균, 12-13 밤부터 single `SYS_BIN`):**

| 모델 | `_bf` 392.5 / 564.3<br>(이전 기본) | `_sp` 403<br>STORE pool 끔 | `_sp` 403<br>STORE pool 켬 | `_bf` 대비 |
|---|---|---|---|---|
| Resnet50Tv | 11.107 | 10.931 | **10.447** | −5.9 % |
| Resnet50(Caffe2) | 11.059 | 10.886 | **10.404** | −5.9 % |
| Resnet18 | 4.995 | 4.902 | **4.418** | −11.5 % |
| MobileNetV2Tf | 5.036 | 4.953 | 4.953 | −1.6 % |
| VGG16 CIFAR-10 | 1.994 | 1.983 | 1.943 | −2.6 % |
| DeiT-tiny | 66.93 | 66.75 | 66.76 | −0.3 % |

- 7개 모델 conv dump 1,267개, 4개 모델 300장 출력 hash가 `_bf` 판과 같다(top-1 300장 Resnet50Tv 76.33 %, Resnet18 60.33 %, Resnet50 54.67 %, MobileNetV2Tf 68.33 %).
- Resnet50Tv 10.45 ms = 95.7 fps = 783 GOPS. DPU S(12.51 ms, 654 GOPS)의 120 %, 가동률 783 / 1,186.6 = 66 %(peak 1,024 MAC × 2 × 579.4 MHz).
- MobileNetV2Tf와 DeiT에는 conv + max pool이 없어 클럭 몫만 줄었다.

### 5.23 `_sp` 판의 남은 시간: STORE 기다림의 상한, DRAM 전송량 (12-14)

**`_sp` 403.1 / 579.4 MHz 판의 Resnet50Tv run 합(ms, `EVTA_ASYNC=0`, `EVTA_REPLAY_LOG=2`, 20장 평균, 보드 재부팅 뒤):**

| 층 | run 합 | GEMM step | GEMM · ALU 밖 | 입력 LOAD 줄임<br>(`EVTA_MEMEXP=1`) | STORE 줄임<br>(`EVTA_MEMEXP=8`) |
|---|---|---|---|---|---|
| conv0 + maxpool | 0.72 | 0.41 | 0.31 | −0.07 | −0.08 |
| conv1(1×1 축소) | 2.33 | 1.58 | 0.75 | −0.21 | −0.01 |
| conv2(3×3) | 3.71 | 3.19 | 0.52 | −0.06 | −0.40 |
| conv3(1×1 확장) | 2.19 | 1.39 | 0.81 | −0.10 | −0.08 |
| downsample | 1.03 | 0.61 | 0.42 | −0.15 | −0.25 |
| avgpool + fc | 0.38 | 0.04 | 0.32 | −0.01 | −0.04 |
| 합 | 10.36 | 7.21 | 3.12 | −0.59 | −0.85 |

- GEMM step = 하드웨어가 센 GEMM 반복 / 579.4 MHz. ALU는 avgpool의 0.03 ms뿐이다(conv0의 pool이 STORE로 갔다, §5.22).
- 뒤 두 열은 그 전송을 1 entry로 줄였을 때 run 합이 바뀐 양이다(결과는 틀린다).
- `EVTA_MEMEXP=8`은 pool하는 STORE에서 보드를 멈추게 했었다(STORE 길이만 줄이고 `spool`의 tile 크기는 그대로라 store가 끝나지 않음). `cmd_queue.h` `MemExperiment`가 `spool`도 줄이게 고쳤다. 멈춘 뒤에는 판을 다시 올려도 모든 run이 틀리거나 멈췄고 재부팅해야 풀렸다.

**conv0의 run별 시간(장당 µs):**

| 경우 | run별 | 합 |
|---|---|---|
| 그대로(tile 줄마다 run, 4개) | 280 / 149 / 145 / 144 | 718 |
| STORE pool 끔(`EVTA_STORE_POOL=0`) | 391 / 273 / 270 / 270 | 1,204 |
| 입력을 한 번에(`EVTA_INPUT_STREAM=0`, run 1개) | 534 | 534 |

- **첫 run이 135 µs 긴 까닭:** `cmd_queue.h`의 run 시간은 `seg_hook_`(tile 줄의 입력을 CPU가 묶는 함수)을 부르기 전에 잰다. 첫 줄의 입력은 run을 시작하기 전에 묶어야 하므로 그 시간이 첫 run에 들어간다. 둘째 줄부터는 앞 run이 도는 동안 묶는다(§3.5). SAVTA가 느린 것이 아니다.
- 문장별 시간 실행 파일의 1장: 그대로 11.71, 입력을 한 번에 11.93, STORE pool 끔 12.20 ms.

**run 끝의 STORE를 기다리지 않으면: 상한 −0.74 ms.**
- 생각: out page(§5.17)를 run 사이에서도 번갈아 쓰면 run 끝의 STORE를 기다리지 않고 다음 run을 시작할 수 있다.
- 걸리는 점: 다음 run의 입력 LOAD는 그 STORE가 DRAM에 쓴 것을 읽는다. 입력과 상관없는 weight / bias LOAD와 reset만 먼저 갈 수 있다.
- 그래서 상한부터 쟀다. `EVTA_TIME_STORE_NOWAIT`(시간만 잼, 결과 틀림)의 단계:
  - 1: conv 안에서 group의 STORE 뒤 compute가 기다리지 않는다(run 마지막 STORE만 기다림, §5.15).
  - 2: conv의 마지막 STORE token도 없다. 그러나 vtalib `Synchronize`가 run 끝에 넣는 장벽(마지막 STORE와 LOAD의 token을 받고서야 FINISH)은 남는다.
  - 3: 그 장벽의 STORE 쪽도 뺀다(`cmd_queue.h` `StoreTailNoWait`). 남은 STORE는 다음 run과 같이 돈다.

| `EVTA_TIME_STORE_NOWAIT` | Resnet50Tv 처리량<br>ms | Resnet18 처리량<br>ms | Resnet50Tv run 합<br>ms |
|---|---|---|---|
| 0(그대로) | 10.447 | 4.419 | 10.36 |
| 1 | 10.454 | 4.417 | 10.36 |
| 2 | 10.449 | 4.417 | 10.36 |
| 3 | **9.705** | **4.231** | 9.54 |

- 처음에는 2까지만 재고 "얻을 것이 없다"고 적었다. 틀렸다. 2에서는 `Synchronize`의 장벽이 run 끝 STORE를 그대로 기다린다. 3으로 재니 Resnet50Tv −0.74 ms(−7.1 %), Resnet18 −0.19 ms(−4.3 %)다.
- 상한이다. 3에서는 다음 run의 입력 LOAD도 STORE를 기다리지 않는다. 실제로는 그 LOAD가 STORE 뒤여야 한다.

**어느 run에서 주나(Resnet50Tv, run 합 −0.81 ms):**

| run | 출력<br>KB | run<br>µs | 장벽 없음<br>µs | 차이<br>µs |
|---|---|---|---|---|
| layer1_0 downsample | 803 | 224 | 111 | −113 |
| layer1_1 conv3 | 803 | 223 | 111 | −111 |
| layer1_2 conv3 | 803 | 224 | 112 | −113 |
| layer1_0 conv3 | 803 | 165 | 108 | −57 |
| conv0 + maxpool(run 4개) | 201 | 719 | 679 | −40 |
| 나머지 50개 | | | | 합 −380(run마다 평균 −8) |

- **layer1의 네 run이 −0.39 ms다.** 출력 803 KB의 STORE(residual을 같이 읽는 conv3은 3.93 GB/s, §5.24)가 204 µs인데 GEMM은 87 µs다. run 시간이 STORE 속도에 묶여 있다.
- 나머지는 run마다 마지막 group의 STORE 약 8–13 µs다.
- 줄일 길은 둘이다.
  - STORE를 빠르게: layer1의 네 run은 STORE가 2배 빠르면 run마다 약 100 µs가 준다. run 사이를 건드리지 않아도 된다.
  - run 사이 겹치기: 다음 run의 weight / bias LOAD와 reset을 앞 run의 마지막 STORE와 겹친다(run마다 약 8–13 µs). 입력 LOAD는 STORE의 token을 기다려야 한다.

**1장의 DRAM 전송량(MB):**

| 층 | run 합<br>ms | weight | 입력 | 출력 | 합 / run 합<br>GB/s |
|---|---|---|---|---|---|
| conv0 + maxpool | 0.72 | 0.20 | 0.70 | 0.20 | 1.5 |
| conv1 | 2.33 | 4.33 | 6.02 | 1.91 | 5.3 |
| conv2 | 3.71 | 12.68 | 2.28 | 1.38 | 4.5 |
| conv3 | 2.19 | 5.03 | 2.36 | 5.52 | 5.9 |
| downsample | 1.03 | 3.29 | 2.20 | 1.51 | 6.8 |
| avgpool + fc | 0.38 | 2.06 | 0.10 | 0 | 5.7 |
| 합 | 10.36 | 27.6 | 13.7 | 10.5 | 5.0 |

- STORE가 읽는 residual(약 5 MB)은 세지 않았다.
- weight는 모델(25.6 MB)의 1.08배만 읽는다. 줄일 것이 거의 없다.

### 5.24 DRAM의 실제 처리량: LOAD만, STORE만, 같이 (`hwtest/drambench`, 12-14)

**왜.** §5.23에서 STORE의 byte를 없애면 0.85 ms가 준다. 포트를 늘리면 되는지, DDR 쪽이 한계인지를 알려면 LOAD와 STORE가 실제로 몇 GB/s를 옮기는지 알아야 한다.

**어떻게.** `vtabundles_xcmpl/hwtest/drambench.cpp`(vtalib 없이 명령을 직접 넣음)가 LOAD / STORE만 있는 run을 돌린다. 명령 수 n과 2n의 시간 차로 byte / 시간을 구해 run 시작 / 끝 몫을 뺀다. 보드에서 `sudo hwtest/run_drambench.sh [case ...]`.

**판과 포트.** `_sp` 403.1 MHz 판. HP 포트는 PS 한계 때문에 따로 333 MHz 클럭이다. 포트 하나는 16 B × 333 MHz = 5.33 GB/s까지다.

| 전송 | 포트(DDR controller 포트) | 회로의 한계 |
|---|---|---|
| weight LOAD | HP0(3) + HP3(5), entry마다 번갈아,<br>SRAM 쓰기 줄 둘 | 포트 둘: 10.7 GB/s |
| 입력 LOAD | HP0 + HP3, burst마다 번갈아,<br>SRAM 쓰기 줄 하나 | 쓰기 줄: 16 B × 403 MHz = 6.45 GB/s |
| STORE | HP1(4) 쓰기 | 포트 하나: 5.33 GB/s |
| STORE의 residual 읽기 | HP1(4) 읽기 | 포트 하나: 5.33 GB/s |

**혼자 돌 때(GB/s):**

| 전송 | 명령 하나 | 처리량 | 한계 대비<br>% |
|---|---|---|---|
| weight LOAD | 512 KB(2,048 entry) | 10.22 | 96 |
| weight LOAD | 4.6 KB(18 entry) | 10.06 | 94 |
| 입력 LOAD | 32 KB(4 KB burst 8개) | 6.35 | 98 |
| 입력 LOAD | 4 KB(burst 하나라 HP0만) | 5.09 | 95 |
| 입력 LOAD | tile 14 × 14, 줄이 떨어져 있음 | 6.26 | 97 |
| STORE | 32 KB | 5.33 | 100 |
| STORE | tile 14 × 14, 줄이 떨어져 있음 | 5.28 | 99 |
| STORE + residual | 32 KB | 3.93(+ 읽기 3.93) | 74 |

- 혼자 돌 때는 셋 다 회로의 한계까지 나온다. DDR이 아니라 포트 / 쓰기 줄이 한계다. 줄 모양(짧은 줄, 떨어진 줄)에는 거의 상관없다.
- residual을 더하는 STORE만 포트 한계의 74 %다. 읽기와 쓰기 합은 7.86 GB/s다.

**같이 돌 때(GB/s).** 한 종류를 배경으로 계속 돌리고(token 없이) 다른 종류만 쟀다.

| 재는 전송 | 혼자 | STORE가<br>같이 돌 때 | STORE + residual이<br>같이 돌 때 |
|---|---|---|---|
| weight LOAD | 10.21 | 9.74 | 9.23 |
| 입력 LOAD | 6.35 | 6.34 | 6.34 |

| 재는 전송 | 혼자 | weight LOAD가<br>같이 돌 때 | 입력 LOAD가<br>같이 돌 때 |
|---|---|---|---|
| STORE | 5.33 | 0.86 | 2.83 |
| STORE + residual | 3.93 | 0.67 | 1.72 |

- **읽기가 먼저다.** LOAD는 STORE가 같이 돌아도 0–5 %(residual 읽기까지 있으면 10 %)만 느려진다. STORE는 weight LOAD가 도는 동안 16 %, 입력 LOAD가 도는 동안 53 %로 떨어진다. PS의 DDR controller가 읽기를 먼저 내보내는 것으로 보인다(설정은 §5.25에서 봤다: STORE의 쓰기 QoS를 0으로 하면 STORE가 훨씬 덜 밀린다).
- **DDR 전체는 약 9–10.6 GB/s다.** weight LOAD 9.74 + STORE 0.86 = 10.6, 입력 LOAD 6.34 + STORE 2.83 = 9.2.
- LOAD L byte와 STORE S byte를 같이 넣은 run의 시간은 S / 5.33 + L / 11.6(GB/s)에 0.4 % 안으로 맞는다(L 3–25 MB, S 1.6–6.6 MB). 따로 차례로 돌리는 것보다 LOAD 시간의 12 %만 짧다.

**뜻.**
- LOAD가 도는 동안에는 STORE가 거의 나가지 못한다. STORE는 LOAD가 쉬는 동안(GEMM만 도는 동안) 나간다. 그때의 속도는 포트 하나의 5.33 GB/s(residual이 있으면 3.93)다.
- 그래서 STORE에 포트를 더 주면 LOAD가 쉬는 동안의 STORE가 빨라진다. layer1의 conv3 / downsample처럼 run이 STORE 속도에 묶인 곳(§5.23, −0.39 ms)이 그 자리다. LOAD와 겹치는 동안은 DDR이 한계라 달라지지 않는다.
- 입력 LOAD는 포트가 아니라 SRAM 쓰기 줄 하나(6.45 GB/s)에 묶여 있다. weight처럼 줄을 둘로 하면 포트 둘의 10 GB/s까지 갈 수 있다. 입력 LOAD를 없앴을 때 주는 몫은 0.59 ms다(§5.23).
- 1장의 전송 57 MB(residual 포함)를 DDR 전체 속도 10 GB/s로 나누면 5.7 ms다. run 합 10.36 ms의 55 %다. 평균으로는 DDR이 남지만 LOAD가 몰리는 구간에서는 DDR이 한계다.

### 5.25 DDR controller가 STORE의 쓰기를 다루는 방식: 쓰기 QoS 0 (vtalib 기본, 12-15)

**왜.** §5.24에서 두 가지가 설명되지 않았다. residual을 더하는 STORE가 포트 한계의 74 %(3.93 GB/s)에 머물고, 입력 LOAD가 6.3 GB/s만 쓰는 동안에도 STORE는 2.83 GB/s밖에 못 나간다. STORE를 lane 둘로 늘리기(§5.26) 전에, 이 한계가 DDR 자체인지 설정인지 알아야 했다.

**DDR controller의 설정**(보드에서 읽음, `0xFD070000`; 쓰지는 않았다).

| 레지스터 | 값 | 뜻 |
|---|---|---|
| `SCHED` | 0x01002001 | 읽기를 먼저 한다(`prefer_write` 0). 읽기 줄이 비면 쓰기로 넘어간다 |
| `PERFWR1` | 0x08000040 | 쓰기가 0x40 동안 굶으면 8개를 내보낸다 |
| `PCFGQOS0` / `PCFGWQOS0`<br>(포트 3, 4, 5) | 0x00100003 | QoS 0–3은 낮은 우선순위(읽기 LPR, 쓰기 NPW),<br>4 이상은 기다린 시간이 넘으면 급해지는 줄(VPR, VPW) |
| `PCFGQOS1` / `PCFGWQOS1` | 0x4f | 그 기다리는 시간 |

- QoS는 HP 포트마다 PS 레지스터(AFI `RDQoS` / `WRQoS`)로 준다. 부팅 때 값은 읽기, 쓰기 모두 7이다.
- 7이면 STORE의 쓰기가 VPW가 된다. 0x4f만큼 기다리면 급해져서 읽기 사이로 끼어든다. DRAM은 읽기에서 쓰기로, 다시 읽기로 넘어갈 때마다 쉬는 시간이 든다.

**STORE 포트(HP1)의 QoS를 바꿔 잰 처리량**(`drambench`, GB/s; LOAD 포트 HP0 / HP3은 7 그대로).

| HP1 QoS<br>읽기 / 쓰기 | STORE | STORE +<br>residual | STORE<br>(weight LOAD와 같이) | STORE<br>(입력 LOAD와 같이) | STORE + residual<br>(입력 LOAD와 같이) |
|---|---|---|---|---|---|
| 7 / 7 (전) | 5.32 | 3.94 | 0.87 | 2.81 | 1.76 |
| **7 / 0** | 5.33 | **4.92** | **1.29** | **4.85** | **2.29** |
| 0 / 0 | 5.33 | 3.79 | 1.25 | 4.82 | 2.02 |
| 0 / 7 | 5.32 | 3.34 | 0.88 | 2.87 | 1.66 |

- 쓰기 QoS를 0으로 하면(읽기는 7 그대로) residual STORE가 3.94 → 4.92 GB/s(포트 한계의 92 %), 입력 LOAD와 겹칠 때의 STORE가 2.81 → 4.85 GB/s가 된다.
- 쓰기가 급해지지 않으니 controller가 읽기를 몰아서 하고 쓰기를 몰아서 한다. 방향을 바꾸는 횟수가 줄어 DRAM 전체가 더 많이 옮긴다. §5.24의 "DDR 전체 9–10.6 GB/s"는 DRAM의 한계가 아니라 이 설정의 결과였다.
- residual 읽기까지 0으로 낮추면 다시 느려진다(읽기가 늦어 쓰기가 기다린다).

**Resnet50Tv 처리량**(ms, HP0 / HP1 / HP3의 읽기:쓰기 QoS).

| QoS | 처리량 |
|---|---|
| 7:7 / 7:7 / 7:7 (전) | 10.447 |
| 7:7 / **7:0** / 7:7 | **10.323** |
| 7:7 / 0:0 / 7:7 | 10.347 |
| 7:7 / 0:7 / 7:7 | 10.416 |
| 0:0 / 0:0 / 0:0 | 10.359 |
| 0:0 / 7:7 / 0:0 (LOAD를 낮춤) | 10.604 |

**고친 것.** vtalib-zcu102-systolic `pynq_driver.cc` `SetAfiQos`: SAVTA 1개인 판에서 STORE 포트 HP1(그리고 `_s2` 판의 lane 1이 쓰는 HP3)의 쓰기 QoS를 0으로 쓴다. `EVTA_AFI_WQOS=<hp0>,<hp1>,<hp2>,<hp3>`로 쓰기 값만 따로 줄 수 있다(`EVTA_AFI_QOS`는 전처럼 읽기와 쓰기를 같은 값으로).

**결과**(`_sp` 판, 처리량 ms, 2번 번갈아 잰 평균, 결과 class 같음).

| 모델 | 쓰기 QoS 7<br>(`EVTA_AFI_WQOS=7,7,7,7`) | 쓰기 QoS 0<br>(기본) | 차이<br>% |
|---|---|---|---|
| Resnet50Tv | 10.448 | **10.320** | −1.2 |
| Resnet18 | 4.418 | 4.408 | −0.2 |
| MobileNetV2Tf | 4.953 | 4.936 | −0.4 |

- bitstream과 bundle은 그대로다. 실행 파일만 다시 빌드한다.
- DDR controller 쪽 값(`PERFWR1`, 기다리는 시간, `rdwr_idle_gap`)도 바꿀 수 있어 보이지만 손대지 않았다. 잘못 쓰면 보드가 멈출 수 있다.

### 5.26 STORE를 lane 둘로: out의 두 half를 한꺼번에 읽기 (`ST2=1`, `_s2`, 12-15)

**왜.** §5.23–5.24: layer1의 conv3 / downsample run은 STORE 속도(5.33 GB/s)에 묶여 있다. STORE는 out entry를 사이클마다 하나(16 byte) 읽어 HP 포트 하나로 쓴다.

**어떻게.** out 버퍼는 32 × 32 GEMM(O2) 때부터 half 둘이다. half는 출력 채널 블록 짝의 한쪽씩을 담는 따로 떨어진 BRAM이다. 두 half를 같은 사이클에 하나씩 읽어 포트 둘로 쓴다. 이 읽는 줄 하나를 lane이라 부른다.

- out 두 page(`OPG`, §5.17)와는 다른 것이다. page는 half 안의 주소 한 비트라 동시에 읽는 수를 늘리지 않는다. lane 둘은 `OPG` 없이도 된다(그 조합은 빌드하지 않았다).
- BRAM은 서로 달라 같이 읽어도 되지만 DRAM은 하나다. 두 lane의 쓰기는 DDR controller에서 만난다. 그래서 얻는 양은 DRAM이 받아 주는 만큼이다.

| lane | 읽는 out | 쓰기 포트 | residual 읽기 포트 |
|---|---|---|---|
| 0 | half 0(par가 없으면 두 half 모두) | HP1 | HP1 |
| 1 | half 1 | HP3(weight LOAD의 읽기와 같은 포트) | HP2 |

- **하드웨어:** `rtl/store_dma2.v`가 `store_dma` 둘과 나눔 회로를 묶는다. STORE 명령의 비트 241(`par`)이 있으면 그 STORE의 half에 맞는 lane으로 보낸다. 없거나 pool STORE면 lane 0에 혼자 넣는다(전과 같음). s2g token은 두 lane이 그 명령까지 모두 끝냈을 때 낸다.
- **vtalib:** STORE의 out entry가 모두 half 하나에 들면 `par`를 붙인다(`cmd_queue.h` `Store2()`: bitstream 이름의 `_s2_`, `EVTA_STORE2=0|1`). bundle과 컴파일러는 그대로다.
- **포트:** HP0 – HP3 넷을 모두 쓴다(`_sp`는 HP0, HP1, HP3 셋).
- 코드와 리뷰는 [evta_overlap_code_review.md](evta_overlap_code_review.md) §14–15에 있다.

**자원**(배선이 끝난 checkpoint, `report_utilization`).

| 판 | LUT | FF | BRAM36 | DSP | 울타리 안 CLB<br>% |
|---|---|---|---|---|---|
| `_sp` | 70,290 | 95,084 | 300 | 605 | 89.2 |
| `_s2` | 79,090 | 103,583 | 300 | 605 | 94.5 |
| 차이 | +8,800 | +8,499 | 0 | 0 | +5.3 |

- 늘어난 LUT 8.8k 가운데 store가 4.7k(5,499 → 10,191), SmartConnect가 4.0k(`axi_smc1`에 입구 하나 더, 새 `axi_smc3`)다.
- 울타리는 불량 행(Y219) 아래로 설계를 가두는 pblock이다. CLB 14,763개 가운데 13,949개를 쓴다.

**시뮬레이션**(`rtl/tb/run_store_dma2.sh`, xsim).
- 무작위 명령 300개씩: 기본 판 seed 4개, `RES=1 POOL=1` seed 6개 모두 PASS. token마다 그 앞 STORE의 쓰기가 DRAM 모델에 있는지 본다.
- 두 half에 256 byte 8줄씩: `par` 있음 15.88, 없음 10.45 byte / cycle.

**배치: 클럭이 맞지 않는다.** 목표는 `_sp`와 같은 403.1 / 579.4 MHz다. `opt_design`까지 한 번 하고(`VTA_IMPL_TO_STEP=opt_design`), 배치 / 배선을 옵션을 달리해 여러 갈래로 돌렸다.

| 갈래 | 방식 | SAVTA<br>WNS ns | GEMM<br>WNS ns | Y219<br>셀 / net | 맞는 클럭<br>SAVTA / GEMM MHz |
|---|---|---|---|---|---|
| `v_Explore` | 처음부터, Explore | −0.237 | −0.178 | 0 / 0 | bitstream 못 만듦 |
| `v_ExtraTimingOpt` | 처음부터 | −1.661 | −1.244 | – | – |
| `v_ExtraNetDelay_high` | 처음부터 | −2.414 | −1.517 | – | – |
| `v_AltSpreadLogic_medium` | 처음부터 | −5.98에서 중단 | | – | – |
| `v_incr_bf` | incremental, 기준 `_bf` | −0.098 | −0.107 | 218 / 245 | 377.0 / 542.0<br>(보드에서 lane 1이 멈춤) |
| `w_bf` | 같음 + SLICE 금지 | −0.035 | −0.086 | 0 / 9 | 못 씀 |
| `w_rt` | incremental, 기준 `_sp`<br>+ SLICE 금지 | −0.279 | −0.137 | 0 / 0 | 359.0 / 516.1 |
| `w_sp` | 같음, 다른 기준 | −0.286 | −0.108 | 0 / 0 | 358.4 / 515.2 |
| `w_bf_ro` | 기준 `_bf`, RuntimeOptimized | −2.789 | −3.511 | 0 / 0 | – |
| **`x_bf`** | 기준 `_bf`<br>+ SLICE, BRAM, DSP 금지 | −0.002 | −0.102 | 0 / 0 | **378.3 / 543.8** |

- WNS는 403.1 / 579.4 MHz에서의 여유다. "맞는 클럭"은 그 배치를 둔 채 MMCM 배수만 내려 setup이 맞는 클럭이다(`y219route/flow/g2a_retime.tcl`; 두 클럭의 비는 그대로라 나쁜 쪽이 정한다).
- `v_Explore`는 hold를 고치는 단계에서 net 2개의 배선이 충돌해 bitstream을 쓰지 못했다. 다시 배선하면 WNS가 −3.2 ns가 됐다.
- **불량 행:** incremental 배치는 pblock을 넘겨 셀을 놓는다. `v_incr_bf`는 Y219 행에 셀 218개가 놓여 보드에서 lane 1이 한 byte도 쓰지 못했다(`drambench`의 `DRAMBENCH_CHK=1`로 가려냄). `scripts/incr_impl.tcl`, `impl_var.tcl`이 그 행부터 위의 SLICE / BRAM / DSP site를 금지하고, 끝에 `CHK Y219 cells <n> nets <n>`을 낸다. `_sp` 기본 판은 다시 확인해 0 / 0이었다.

**왜 안 맞나.** 더한 회로는 작아 보이지만 세 가지가 겹친다.
- **울타리가 이미 차 있었다.** `_sp`가 CLB의 89.2 %를 쓰고 있었고 `_s2`는 94.5 %다. LUT 수로는 67 %지만 CLB(LUT 8개 묶음) 단위로는 빈 칸이 거의 없다. 새 셀이 들어가려면 있던 셀이 밀려난다.
- **`_sp`의 403 / 580은 여유 없이 맞춘 것이었다.** 처음부터 배치한 여덟 갈래는 384 / 552가 최고였고, `_bf` 판의 배치를 이어받아서야 맞았다(§5.22). 그 위에 8.8k LUT를 더하니 이어받은 배치가 흐트러진다. `w_rt`에서 실패한 끝점은 GEMM 배열 안 910개, compute 700개, store lane 1이 410개, lane 0이 380개다. 새 회로만이 아니라 원래 있던 GEMM과 compute가 같이 늦어졌다.
- **lane 1의 포트가 멀다.** lane 1은 HP3(쓰기)과 HP2(읽기)에 닿아야 하고 out half 1의 BRAM에도 닿아야 한다. `w_rt`의 가장 늦은 경로는 `axi_smc1`의 HP3 쪽 ready에서 lane 1의 주소 레지스터까지로, 지연 2.335 ns 가운데 배선이 86 %다(LUT 3단).
- 가장 좋은 `x_bf`는 SAVTA 클럭은 맞고(−0.002 ns) GEMM 클럭이 0.102 ns 모자란다. `w_rt`에서 본 GEMM 클럭의 가장 늦은 경로는 GEMM 안에서 acc 메모리의 쓰기 enable로 가는 것이었다(LUT 1단, 배선 84 %). 새 회로가 아니라 밀려난 원래 회로다.

**보드**(`x_bf` 378.3 / 543.8 MHz 판 `..._sr_sp_s2_378mhz_g544_bn_k2_o2pkh_grqa_rq.bin`; 359 MHz 판도 GB/s가 0.03 안에서 같고 checksum이 같다).

| 시험 | 1 lane | 2 lane |
|---|---|---|
| `drambench` STORE, GB/s | 5.33 | 10.64 |
| `drambench` residual을 더하는 STORE, GB/s | 4.91 | 5.34 |
| conv dump 500개의 checksum(`_sp` 판과 다른 수) | 0 | 0 |
| 멈춘 run | 0 | 0 |

- STORE만이면 두 배다. residual을 더하는 STORE는 9 %만 는다. lane마다 residual을 읽어야 하는데, 읽기 포트 HP1과 HP2가 DDR controller의 같은 포트(4번)를 나눠 쓴다([evta_dma.md](evta_dma.md) §8). 이것이 원인인지는 따로 재지 않았다.
- checksum은 Resnet50Tv 212개, Resnet18 80개, MobileNetV2Tf 208개 파일이다. 1 lane은 같은 bitstream에서 `EVTA_STORE2=0`이다.

**처리량**(ms, 2번 번갈아 잰 평균, 쓰기 QoS 0).

| 모델 | `_sp`<br>403 / 580 MHz | `_s2` 378 / 544<br>1 lane | `_s2` 378 / 544<br>2 lane | 2 lane 효과<br>% | `_sp` 대비<br>% |
|---|---|---|---|---|---|
| Resnet50Tv | **10.325** | 10.747 | 10.549 | −1.8 | +2.2 |
| Resnet18 | **4.408** | 4.606 | 4.559 | −1.0 | +3.4 |
| MobileNetV2Tf | 4.937 | 5.129 | **4.902** | −4.4 | −0.7 |

- 2 lane 효과는 같은 bitstream에서 `EVTA_STORE2`만 바꾼 차이다. 359 MHz 판에서도 −1.8 / −1.0 / −4.3 %로 같았다.
- Resnet50Tv의 −0.20 ms는 §5.23–5.24에서 본 값(−0.3–0.4 ms)의 절반쯤이다. residual을 더하는 STORE가 거의 빨라지지 않기 때문이다.
- 클럭이 6 % 낮아 Resnet50Tv와 Resnet18은 `_sp`보다 느리다. MobileNetV2Tf만 0.7 % 빠르다.

**결론.** 기본 판은 `_sp`로 둔다.
- 403 / 580 MHz에서 맞으면 Resnet50Tv 약 10.14 ms(10.325 × 0.982)가 되지만, 그 배치를 얻지 못했다.
- LUT 8.8k(+12.5 %)로 1.0–4.4 %를 얻는다. 자원당 성능은 나빠진다([paper_related_work.md](paper_related_work.md) §3.1–3.2의 DPU 대비 LUT 차이가 +32 %에서 +48 %로 벌어진다).
- 남는 것: 불량 행을 피하는 스크립트 수정, `store_dma.v`의 token 비교 수정(burst 카운터가 돌 때), `drambench`의 `p` / `q`. 이들은 `ST2=0`인 판에도 쓰인다.

### 5.27 run 끝의 STORE를 다음 run과 겹치기 (`EVTA_RUN_TAIL`, vtalib, 12-15)

**무엇을 바꿨나.** run(SAVTA를 한 번 시작해서 끝낼 때까지의 명령 묶음)은 마지막 STORE가 DRAM에 다 쓴 뒤에야 끝났다. 이제 그 STORE가 도는 동안 다음 run의 weight / bias LOAD와 reset이 먼저 간다. 하드웨어는 그대로고 vtalib만 고쳤다.

| 항목 | 앞 | 지금 |
|---|---|---|
| run의 끝 | compute가 마지막 STORE의 token을 받고 끝남 | token을 받지 않고 끝남(다음 run에 넘김) |
| 다음 run의 thread 0<br>bias LOAD, reset, weight LOAD | 앞 run의 STORE 뒤 | 앞 run의 STORE와 같이 |
| 다음 run의 첫 입력 LOAD | reset 뒤 | 넘겨받은 token을 받은 뒤<br>(thread 0의 weight LOAD 뒤로 옮김) |
| CPU가 결과를 읽을 때 | run이 끝났으면 읽음 | 남은 token을 받는 짧은 run을 먼저 돌림 |

- token: load / compute / store 모듈이 서로 "끝났다"를 알리는 신호다. 받는 쪽은 token이 올 때까지 기다린다.
- 입력 LOAD는 기다려야 한다. 앞 run의 STORE가 쓴 DRAM을 읽기 때문이다.
- reset과 GEMM까지 겹치려면 out page(§5.17)가 있어야 한다. 앞 run의 STORE가 읽는 out page와 다른 page에 다음 run이 쓴다. page는 run을 넘어서도 번갈아 쓴다.
- weight / bias LOAD는 out을 건드리지 않으므로 out page와 상관없이 겹칠 수 있다. 12-15의 코드는 이 경우를 만들지 않았고(out page를 쓰지 않는 run은
  첫 명령 앞에서 token을 받았다), 12-16에 규칙을 일반으로 바꿨다(§5.31).

**코드.**
- `cmd_queue.h`: `TailSet` / `TailTake` / `DrainTail`. 넘긴 token 수는 replay key에 들어간다(같은 conv라도 넘겨받은 token이 다르면 다른 기록). `WaitPendingFor`는 STORE가 쓰는 버퍼를 CPU가 건드릴 때만 기다린다.
- `VTABundle.cpp` `conv_kernel`: group 시작에서 `VTATailTake`, thread 0의 reset 뒤에 token을 받는 명령(`tailPop`), run의 마지막 group에서 `VTATailSet`.
- `EVTA_RUN_TAIL=0`: 끔. `=2`: 모든 thread의 weight LOAD를 입력 LOAD 앞에(아래 표, 더 느림). `EVTA_TAIL_LOG=1`: 기록할 때 넘긴 / 받은 token을 찍는다.
- chain(§5.12, run을 FINISH 없이 잇기)이 켜진 SAVTA 1개 판에서만 동작한다.

**보드(`_sp` 403.1 / 579.4 MHz, 처리량 ms, 번갈아 2번 × 100장):**

| 모델 | 앞 | `EVTA_RUN_TAIL=1`<br>(기본) | `=2` | 차이<br>% |
|---|---|---|---|---|
| Resnet50Tv | 10.322 | **10.089** | 10.193 | −2.3 |
| Resnet18 | 4.408 | **4.323** | 4.367 | −1.9 |
| MobileNetV2Tf | 4.937 | **4.925** | 4.939 | −0.2 |

- 차이 열은 앞과 기본의 차이다.
- `=2`가 느린 까닭: 입력 LOAD가 모든 thread의 weight LOAD 뒤로 밀려 thread 0의 GEMM이 늦게 시작한다.
- 상한(§5.23, 입력 LOAD도 기다리지 않을 때)은 −0.74 ms였다. 얻은 것은 −0.23 ms다. 나머지는 입력 LOAD가 STORE를 기다리는 몫이다.
- 1,000장 연속: Resnet50Tv 10.04, Resnet18 4.31, MobileNetV2Tf 4.87 ms. 멈춤 없음.
- 그 밖의 모델(같은 판, 앞 → 지금): MobileNetV2 4.951 → 4.923, VGG16 1.943 → 1.924, DeiT 66.64 → 66.64 ms. 결과 같음.

**결과 검사.**
- 300장의 출력 hash(`EVAL_HASH=1`), 앞 실행 파일과 비교: Resnet50Tv, Resnet18, Resnet50, MobileNetV2Tf 모두 차이 0.
- conv 출력 dump 500개(세 모델)의 md5가 `_sp` 기준과 같다. dump는 층마다 CPU가 읽으므로 `DrainTail` 경로를 지난다.
- PC 시뮬레이터 시험(`run_epi_test.sh`, `run_spool_test.sh`) 통과. 시뮬레이터에서는 이 기능이 꺼져 있다.

**자원.** 하드웨어 변경 없음(LUT / FF / BRAM / DSP 0).


### 5.28 다음 장의 conv0 입력을 미리 묶기 (`EVTA_INPUT_PRE`, vtalib, 12-15)

**왜.** conv0은 tile 줄마다 run 하나로 돈다(§3, 입력 stream). 둘째 run부터는 앞 run이 도는 동안 CPU가 다음 줄의 입력을 묶는다. 첫 run의 줄은 겹칠 run이 없어 SAVTA가 쉬는 동안 묶었다. Resnet50Tv에서 장마다 0.135 ms였다(§5.23).

**무엇을 바꿨나.** 이번 장의 마지막 run들이 도는 동안 CPU가 다음 장의 conv0 입력을 미리 묶는다.

| 항목 | 앞 | 지금 |
|---|---|---|
| 첫 run의 입력 줄을 묶는 때 | 그 장의 conv0 호출 안(SAVTA는 쉼) | 앞 장의 run들을 기다리기 직전(SAVTA는 돎) |
| 묶은 입력을 두는 곳 | bundle의 버퍼 하나 | bundle의 버퍼와 vtalib의 버퍼를 장마다 번갈아 |
| 다음 장을 아는 방법 | – | main이 `VTAInputNextReady(1)`을 부름 |

- 묶기: 입력 그림(NHWC int8)을 packed conv0의 입력 배치로 옮기는 CPU 복사다(§3의 conv0 pack).
- 버퍼가 둘인 까닭: 앞 장의 conv0 run이 아직 이어져 있을 수 있어 같은 버퍼에 덮어쓸 수 없다. 쓰지 않는 쪽에 묶는다.
- `EVTA_INPUT_PRE=1`은 첫 run의 줄만, `=2`(기본)는 모든 줄을 미리 묶는다. `=0`은 끈다.
- main은 다음 입력이 정해져 있을 때만 알린다. 공통 main은 같은 그림을 되풀이할 때 부른다. 그림이 매번 바뀌는 eval main은 부르지 않는다(앞과 같이 돈다).
- chain(§5.12)이 켜진 SAVTA 1개 판에서만 동작한다.

**코드.**
- `cmd_queue.h`: `SetPreWaitHook`. `WaitPending`이 이어진 run들을 기다리기 전에 hook을 한 번 부른다.
- `VTABundle.cpp`: `InputPre`, `inputPreHook`, `VTAInputNextReady`. `preprocess_conv0pack_stream`이 미리 묶은 줄을 넘겨받는다(버퍼, 입력 주소, 인수가 모두 같을 때만).
- `multi_threads_main.cpp`(공통 main 15개): `m.run()` 앞에서 `VTAInputNextReady(1)`.

**보드(`_sp` 403.1 / 579.4 MHz, 처리량 ms, 번갈아 2번 × 100장).** 이 절과 §5.29, §5.30을 모두 넣은 실행 파일에서 하나씩 끄고 쟀다.

| 모델 | `EVTA_INPUT_PRE=0` | `=1` | `=2`<br>(기본) | 차이<br>ms |
|---|---|---|---|---|
| Resnet50Tv | 9.954 | 9.837 | **9.840** | −0.114 |
| Resnet18 | 4.252 | 4.137 | **4.141** | −0.111 |
| MobileNetV2Tf | 4.868 | 4.82–4.89 | **4.650** | −0.218 |

- 차이 열은 0과 2의 차이다.
- MobileNetV2Tf는 conv0 run이 짧아(61 µs) run과 겹쳐 묶는 것만으로는 CPU가 따라가지 못했다. 모든 줄을 미리 묶으면 conv0 전체가 준다.
- 한 번씩 0.1 ms 느린 값이 나왔다(`=1` Resnet50Tv 9.943, `=2` Resnet18 4.230). 로그를 켜고 Resnet18을 40번 더 돌렸을 때는 모두 98번 미리 묶었고 4.140–4.144 ms였다. 다시 나오지 않았다.

**결과 검사.** §5.30 끝에 세 절을 함께 적었다.

**자원.** 하드웨어 변경 없음(LUT / FF / BRAM / DSP 0). CMA 버퍼가 packed 입력 크기만큼 하나 더 든다(Resnet 0.7 MB).

### 5.29 conv0: 0인 탭 건너뛰기, packed 줄에 입력 4줄 (`EVTA_TAP_SKIP`, `-vta-conv0-rows`, 12-15)

**conv0 run의 구성(Resnet50Tv, schedule 1 / 28 / 28).** 한 run은 133 µs다. 입력 LOAD 27 µs + GEMM 92 µs + 나머지 약 15 µs다. LOAD와 GEMM이 겹치지 않는다. pool을 STORE에서 하는 conv는 입력을 한 블록 앞서 받지(§5.14) 않고, weight도 입력 블록 짝마다 같은 자리에 다시 받기 때문이다.

**1) 0인 탭 건너뛰기 (`EVTA_TAP_SKIP`, 기본 켬).**
- packed conv0은 7 × 7 / 2 conv를 4 × 1 conv로 돌린다. packed 줄 하나에 입력 2줄이 들어 있어 4줄 = 입력 8줄인데 kernel은 7줄이다. 남는 한 줄의 weight는 모두 0이다.
- vtalib이 filter를 읽어 weight가 모두 0인 (입력 블록, kernel 줄)의 GEMM step을 만들지 않는다. 0을 더하는 step이라 빼도 결과가 같다.
- Resnet conv0: 출력 하나에 8 → 7 step. MobileNetV2Tf conv0(3 × 3 / 2 → 2 × 1)에는 0인 줄이 없다.

| 모델 | `EVTA_TAP_SKIP=0` | 기본 | 차이<br>ms |
|---|---|---|---|
| Resnet50Tv | 9.888 | **9.840** | −0.048 |
| Resnet18 | 4.186 | **4.141** | −0.045 |
| MobileNetV2Tf | 4.649 | **4.650** | 0 |

**2) packed 줄에 입력 4줄 (`-vta-conv0-rows=4`, 기본 0 = 쓰지 않음).**
- 생각: packed 줄 하나에 입력 R줄을 넣으면 kernel 줄 수가 준다. Resnet conv0은 R = 4에서 4 × 1 / 1 over 48채널이 3 × 1 / 1 over 96채널이 된다. 입력 블록 짝(K2) 단위로 세면 GEMM step이 8 → 6이다.
- 컴파일러 옵션과 vtalib의 묶기(`rowsPer`)를 만들어 보드에서 쟀다. 결과는 같고(분류와 confidence) **더 느리다.**

| 모델 | R | conv0 run<br>µs | GEMM step<br>/ run | 입력 LOAD<br>/ run | CPU 묶기<br>ms | 처리량<br>ms |
|---|---|---|---|---|---|---|
| Resnet50Tv | 2(기본) | 133 | 53,360 | 1 | 0.44 | **9.93** |
| Resnet50Tv | 4 | 140 | 40,020 | 1.5 | 1.38 | 10.64 |
| Resnet18 | 2(기본) | – | – | 1 | – | **4.16** |
| Resnet18 | 4 | – | – | 1.5 | – | 4.42 |
| MobileNetV2Tf | 2(기본) | 61 | 10,752 | 1 | 0.37 | **4.71** |
| MobileNetV2Tf | 3 | 90 | 3,584 | – | 0.57 | 5.65 |

- 입력 LOAD 열은 기본을 1로 한 DRAM 전송량이다. 처리량은 §5.30을 넣기 전 실행 파일의 값이다.
- GEMM step은 25 % 줄지만 채널이 2배라 입력 LOAD가 1.5배다. LOAD와 GEMM이 겹치지 않으므로 서로 지운다.
- CPU 묶기가 3배 느리다. packed 줄 하나에 입력 4줄을 모아야 해서 16 byte 복사 경로를 쓰지 못한다. run과 겹치지 못한 몫이 그대로 시간에 든다.
- **상한(시간만 잼, `EVTA_TIME_INP2_ANY=2`: conv0의 입력 LOAD를 GEMM과 겹침, 결과 틀림):** 마지막 conv0 run이 기본 133 → 121 µs, R = 4는 140 → 97 µs다. conv0에 LOAD / GEMM 겹침을 넣으면 R = 4가 장마다 약 0.15 ms 이득이다. KH > 1 conv에서 weight 자리를 번갈아 쓰는 일이 필요하고 CPU 묶기도 다시 짜야 한다. 하지 않았다.
- 옵션은 남겨 둔다. 기본 0이면 bundle이 앞과 byte까지 같다.

**자원.** 하드웨어 변경 없음.

### 5.30 fc를 짝 step으로 (`EVTA_FC_PAIR`, vtalib, 12-15)

**왜.** fc(2048 → 1000) run은 0.31 ms인데 곱셈 시간은 14 µs다(§5.15). 나머지를 weight 2.06 MB의 LOAD로 보았으나 재 보니 GEMM step 수가 문제였다.
- fc의 GEMM step은 16 × 16 weight 블록 하나를 쓰고, step마다 블록이 바뀐다.
- step마다 weight를 배열에 새로 실어야 한다(weight-stationary: weight를 배열에 실어 두고 입력을 흘리는 구조. conv는 한 번 실은 weight로 픽셀 수백 개를 돌지만 fc는 픽셀이 하나다).
- 그래서 step 하나가 곱셈 한 번보다 훨씬 길다. 아래 측정으로 step 하나에 15 ns(GEMM 클럭 약 9개)다: step 6,016개를 줄이니 run이 90 µs 줄었다.

**무엇을 바꿨나.** 32 × 32 GEMM의 짝 step(입력 블록 둘 × 출력 블록 둘, §5의 K2 / O2)을 fc에도 쓴다. 한 번 싣는 데 weight 블록 넷이 들어가 step 수가 1 / 4이다.

| 항목 | 앞 | 지금 |
|---|---|---|
| step 하나 | 입력 블록 1 × 출력 블록 1 | 입력 블록 2 × 출력 블록 2 |
| 입력 | inp entry에 블록 하나 | 짝수 블록은 entry의 아래 half, 홀수 블록은 위 half |
| weight 묶음 | wgt 버퍼의 반(512 entry) | 앞 반 블록은 wgt 아래 half, 뒤 반은 위 half |
| 출력 | acc 아래 half | 묶음의 앞 반은 acc 아래 half, 뒤 반은 위 half.<br>CPU가 읽을 때 제자리로 옮김(63 블록) |

- DRAM의 weight 배치와 bundle은 그대로다. vtalib만 고쳤다.
- 묶음의 출력 블록 수가 홀수면 남은 하나는 입력 짝만 쓰는 step(K2)으로 돈다.
- `_k2` + `_o2` 판에서 켜진다. 입력 블록 수가 홀수이거나 512를 넘으면 앞의 step으로 돈다.

**보드(같은 판, fc run µs는 `EVTA_ASYNC=0 EVTA_REPLAY_LOG=2`, 처리량은 번갈아 2번 × 100장):**

| 모델 | fc | GEMM step<br>앞 → 지금 | fc run<br>앞 → 지금<br>µs | 처리량<br>`EVTA_FC_PAIR=0`<br>ms | 처리량<br>기본<br>ms | 차이<br>ms |
|---|---|---|---|---|---|---|
| Resnet50Tv | 2048 → 1000 | 8,064 → 2,048 | 311 → 221 | 9.930 | **9.840** | −0.090 |
| Resnet18 | 512 → 1000 | 2,016 → 512 | 92 → 66 | 4.165 | **4.141** | −0.024 |
| MobileNetV2Tf | 1280 → 1001 | 5,040 → 1,280 | 200 → 141 | 4.707 | **4.650** | −0.057 |

- 남은 221 µs는 대부분 weight 2.06 MB의 LOAD로 본다(모두 LOAD라면 9.3 GB/s, 포트 둘의 처리량 §5.24와 맞는다). weight를 다시 읽지 않으려면 wgt 버퍼가 2 MB여야 한다(지금 0.5 MB). 하지 않는다.

**§5.28–5.30을 합친 결과(`_sp`, 처리량 ms, 번갈아 2번 × 100장):**

| 모델 | §5.27 | 지금 | 차이<br>% | 1,000장 연속 |
|---|---|---|---|---|
| Resnet50Tv | 10.087 | **9.840** | −2.4 | 9.78 |
| Resnet18 | 4.323 | **4.141** | −4.2 | 4.12 |
| MobileNetV2Tf | 4.925 | **4.650** | −5.6 | 4.58 |

- Resnet50Tv 9.84 ms = 101.6 fps, 832 GOPS, DPU S(79.92 fps)의 127 %다.
- 그 밖의 모델(같은 판, 앞 → 지금, 번갈아 2번): MobileNetV2 4.951 → 4.647, VGG16 1.943 → 1.884, DeiT 66.65 → 66.63 ms. 결과 같음. DeiT는 conv0(패치 임베딩)과 fc의 몫이 작아 그대로다.
- Resnet18의 지금 값은 2번 가운데 하나(4.140)와 뒤에 40번 더 돌린 값(4.140–4.144)이다. 다른 한 번은 4.230이었다(§5.28).

**결과 검사(세 절을 모두 넣은 실행 파일).**
- conv 출력 dump 500개(세 모델, 4장씩)의 md5가 `_sp` 기준과 같다. 둘째 장부터는 미리 묶은 입력으로 돈다.
- 300장의 출력 hash(`EVAL_HASH=1`), §5.27 실행 파일과 비교: Resnet50Tv, Resnet18, Resnet50, MobileNetV2Tf 모두 차이 0. eval main은 미리 묶기를 쓰지 않는다.
- fc: `EVTA_RES_CHECK=1`(CPU 계산과 비교) 세 모델 차이 0.
- 1,000장 연속 세 모델 멈춤 없음, 틀린 결과 0.
- PC 시뮬레이터 시험(`run_epi_test.sh`, `run_spool_test.sh`, `run_lut_conv_test.sh`) 통과. 시뮬레이터에서는 미리 묶기와 fc 짝 step이 꺼져 있다.
- 미리 묶은 입력을 버리는 경로(다음 호출의 인수가 다를 때)는 시험하지 않았다.

**작업 중 고친 결함.** 미리 묶기의 hook이 `VTABufferAlloc` 안의 기다림에서 불렸고, hook이 다시 버퍼를 할당해 같은 mutex에서 멈췄다(MobileNetV2Tf 한 번). vtalib의 버퍼를 conv0 호출이 미리 만들게 고쳤다.

**자원.** 하드웨어 변경 없음(LUT / FF / BRAM / DSP 0).

### 5.31 run 끝 STORE 겹치기를 out page와 상관없는 규칙으로 (`EVTA_RUN_TAIL_ANY`, `EVTA_RUN_TAIL_PRE`, vtalib, 12-16)

**규칙.** §5.27은 out page를 쓰는 conv에서만 겹쳤다. 그것은 원리가 아니라 구현의 제한이었다. 앞 run의 STORE와 부딪히는 것은 다음뿐이다.

| 다음 run의 일 | 쓰는 곳 | 앞 run의 STORE(out을 읽고 DRAM에 씀)와 |
|---|---|---|
| weight LOAD | wgt | 부딪히지 않음 |
| bias LOAD | acc | 부딪히지 않음 |
| reset, GEMM | acc, out | 같은 out page면 부딪힘 |
| 입력 LOAD | inp (DRAM에서 읽음) | 부딪힘 (STORE가 쓰는 DRAM을 읽음) |

그래서 규칙을 이렇게 정했다.
- 어느 conv run이든 끝의 STORE를 기다리지 않고 token을 다음 run에 넘긴다.
- 다음 conv run은 thread 0의 weight / bias LOAD를 STORE와 같이 한다. reset, GEMM, 입력 LOAD는 STORE가 끝난 뒤에 한다.
- 다른 out page에 쓸 수 있을 때만 reset과 첫 GEMM까지 겹친다(§5.27의 동작, 그대로).

**지금 판(`_sp`)에서 out page를 쓰지 않는 group**(보드 로그 `EVTA_AHEAD_LOG=1`):

| 모델 | conv group 수 | out page를 쓰는 group | 쓰지 않는 group |
|---|---|---|---|
| Resnet50Tv | 268 | 268 | 0 |
| Resnet18 | 55 | 55 | 0 |
| MobileNetV2Tf | 421 | 153 | 268 (depthwise) |

- group: conv 한 번을 출력 채널 묶음으로 나눈 한 토막이다. run 하나에 group이 여럿 들어간다.
- depthwise는 채널별 shift를 ALU로 하고 ALU는 out의 page 0에만 쓴다. 그래서 out page를 번갈아 쓰지 못한다.

**코드(`conv_kernel`).**
- 주는 쪽(`tailKeep`, `EVTA_RUN_TAIL_ANY=0`이면 앞과 같음): out page를 쓰지 않는 group도 token을 넘긴다. 그 STORE는 page 0만 읽으므로
  "page 0의 STORE, 다음 page는 1"이라고 적는다. 다음 run이 out page를 쓰면 page 1에 쓰면서 §5.27대로 겹친다.
- 받는 쪽(`tailPre`, `EVTA_RUN_TAIL_PRE=0`이면 앞과 같음): 다른 page에 쓸 수 없는 group(out page 없음, depthwise)은
  - thread 0의 bias LOAD 뒤, 첫 reset 앞에서 token을 받는다(`tailPreAt`). reset이 없는 conv(§5.18)는 token만 받는 NOP을 둔다.
  - 그 앞에 compute → load token을 하나 주어 thread 0의 weight LOAD가 먼저 가게 한다.
  - 첫 입력 LOAD는 그 weight LOAD 뒤로 옮기고 reset의 token을 받는다(`inpLate`, depthwise는 `dwIn`).
- ALU epilogue의 residual LOAD가 있는 group은 예전대로 첫 명령 앞에서 받는다(자기 token 순서가 따로 있다).

**보드(`_sp` 403.1 / 579.4 MHz, 처리량 ms, 번갈아 2번 × 100장; MobileNetV2Tf와 DeiT는 5번 더):**

| 모델 | §5.30까지 | 주는 쪽 | 주는 쪽 + 받는 쪽 |
|---|---|---|---|
| Resnet50Tv | 9.840 | 9.842 | 9.842 |
| Resnet18 | 4.140 | 4.139 | 4.139 |
| MobileNetV2Tf | 4.650 | 4.627 | **4.614** |
| MobileNetV2 | 4.647 | 4.625 | 4.611 |
| VGG16 | 1.884 | 1.885 | 1.885 |
| DeiT | 66.65 | 66.58 | 66.65 |

- Resnet50Tv는 모든 conv가 out page로 reset까지 겹치고 있어 그대로다. 바뀌는 것은 depthwise가 있는 MobileNetV2다(−0.8 %).
- DeiT의 차이는 측정 흩어짐(5번에 0.16 ms) 안이다.

**out page를 끈 설정(`EVTA_OUT_PAGE=0`)**. out page를 없앤 판의 모습이다.

| 모델 | run 끝 겹치기 끔<br>(`EVTA_RUN_TAIL=0`) | 12-15 코드 | 일반 규칙 |
|---|---|---|---|
| Resnet50Tv | 10.564 | 10.563 | **10.414** |
| Resnet18 | 4.493 | 4.493 | **4.457** |
| MobileNetV2Tf | 4.758 | 4.760 | **4.716** |

- 12-15 코드는 out page가 없으면 run 끝 겹치기가 동작하지 않았다. 일반 규칙은 Resnet50Tv에서 −0.15 ms다.
- out page가 있을 때의 이득은 −0.23 ms(§5.27)였다. 그 가운데 약 2/3가 weight / bias LOAD의 몫이고 나머지가 reset과 첫 GEMM의 몫이다.
- out page의 값은 일반 규칙 기준 Resnet50Tv 10.414 → 9.842 ms(−0.57 ms)다. 대부분 run 안에서 group 사이의 STORE를 겹치는 몫이다(§5.17).

**검사.**
- conv dump md5: 기본 설정 6개 모델 차이 0(Resnet50Tv 212, Resnet18 80, MobileNetV2Tf 208, DeiT 295, MobileNetV2 208, VGG16 52개), `EVTA_OUT_PAGE=0` 3개 모델 차이 0.
- 1,000장 연속: 기본 설정과 `EVTA_OUT_PAGE=0` 각각 3개 모델, 멈춤과 틀린 결과 없음.
- 300장 출력 hash: Resnet50Tv, Resnet18, Resnet50, MobileNetV2Tf 차이 0.
- 자원: 소프트웨어만 바뀌었다. LUT / FF / BRAM / DSP 0.

**남은 것.** depthwise의 큰 몫은 run 안에 있다. depthwise group은 앞 group의 STORE가 끝나야 계산을 시작한다. 그 대기를 없앤 상한(`EVTA_TIME_STORE_NOWAIT=2`,
결과는 틀림)은 MobileNetV2Tf 4.628 → 4.405 ms(−0.22 ms)다. ALU가 out page를 고를 수 있어야 얻는다(RTL: ALU 명령에 `out_page` 비트). conv가 아닌 호출
(avg pool, fc, layer norm)은 여전히 첫 명령 앞에서 token을 받는다.

### 5.32 layer4의 1 × 1 conv는 무엇에 묶여 있나 (`drambench`, token을 뺀 run, 12-16)

**물음.** §5.19는 큰 1 × 1 conv의 weight가 "512 B 줄의 작은 LOAD라 약 6 GB/s"라고 적었다. 재지 않은 추정이었다.
layer4_1 conv1(2048 → 512, 7 × 7, run 177 µs)을 예로, 그 시간이 어디서 나오는지 쟀다(`_sp` 판, `EVTA_ASYNC=0`으로 run마다 시간).

**이 run의 명령.** 128단계이고, 한 단계가 입력 LOAD 2개(784 B씩) → weight LOAD 4개(2 KB씩: 512 B 줄 4개) → GEMM 2개다.
weight는 1.05 MB, 입력은 200 KB다. LOAD 6개는 load 모듈 하나가 차례로 한다.

**1) token 대기가 아니다.** load 모듈과 compute 모듈이 서로 기다리는 token만 뺀 run을 쟀다(`EVTA_TIME_NO_LG`, 결과는 틀림).

| run에서 뺀 것 | layer4_1 conv1<br>µs |
|---|---|
| 없음(보통 run) | 177.2 |
| load ↔ compute token | 177.2 |
| token + GEMM(한 step으로) | 178.9 |
| token + GEMM + 입력 LOAD(1 entry로) | 177.9 |
| token + GEMM + weight LOAD(1 entry로) | 71.8 |
| token + GEMM + 모든 LOAD / STORE | 42.3 |
| token + 모든 LOAD / STORE를 1 entry로(GEMM만 남김) | 99.7 |

- token을 빼도, GEMM을 빼도 177 µs다. **이 run의 시간은 load 모듈 혼자서 정한다.** GEMM(100 µs)은 그 안에 다 들어간다.
- 앞서 "옮기는 데 143 µs, 남는 36 µs는 LOAD와 GEMM이 token을 주고받는 틈"이라고 본 것은 틀렸다. 틈은 0이다.

**2) 그러면 LOAD만으로 왜 177 µs인가.** 같은 LOAD를 `drambench`로 따로 쟀다(64단계 값을 2배).

| LOAD만 있는 run(128단계) | 시간<br>µs |
|---|---|
| weight만, 주소를 차례로(이전 측정 방식) | 108 |
| weight만, 실제 주소 순서 | 109–133 |
| 입력만(784 B × 256) | 41 |
| 실제 순서: 입력 2 + weight 4, 실제 주소 | 158 |
| 같은 순서, weight를 단계 순서대로 이어 놓음 | 147 |

- 한 단계는 입력(HP0 하나로 4.9 GB/s) 0.32 µs + weight(포트 둘) 0.85–1.04 µs다. load 모듈이 하나라 둘은 겹치지 않고 더해진다.
- weight가 9.7이 아니라 7.8–9.6 GB/s로 들어온다. weight 버퍼는 출력 블록마다 한 줄(입력 블록 128개 = 32 KB)이라,
  한 단계가 16개 줄에서 512 B씩 읽는다. 주소가 32 KB씩 건너뛴다. 값이 실행마다 다르다(버퍼의 물리 주소에 따라 54–67 µs / 64단계).
  DDR이 줄마다 다른 행을 여는 시간으로 본다(직접 보지는 못했다. SRAM 주소와 입력 주소는 바꿔도 같았고, DRAM 주소 순서만 바꾸면 달라졌다).
- 158 µs에 run의 처음과 끝(bias LOAD, 마지막 GEMM 2개와 STORE, 시작 / 끝 확인)을 더하면 177 µs에 가깝다. 남는 설명 안 된 시간은 10 µs 안쪽이다.

**3) weight LOAD 자체는 512 B 줄로 잘라도 빠르다.** 주소를 차례로 준 LOAD만의 run이다.

| weight LOAD 명령 하나 | 처리량<br>GB/s |
|---|---|
| 2,048 entry 한 줄(512 KB) | 10.21 |
| 2 entry × 64줄, 줄 사이 32 entry | 10.23 |
| 2 entry × 16줄, 줄 사이 32 entry | 10.18 |
| 2 entry × 4줄, 줄 사이 128 entry(conv1의 꼴) | 9.71 |
| 2 entry 한 줄(512 B)짜리 명령 | 8.08 |
| 1 entry 한 줄(256 B, HP0만) | 4.24 |

- entry는 weight 256 B다. §5.19의 "512 B 줄이라 6 GB/s"는 틀렸다. 6 GB/s는 weight와 입력을 차례로 읽은 시간으로 weight만 나눈 값이었다.

**4) 작은 입력 LOAD는 포트 하나만 쓴다.**

| 입력 LOAD 명령 하나 | 처리량<br>GB/s |
|---|---|
| 49 entry(7 × 7 tile, 784 B) | 4.91 |
| 196 entry(14 × 14 tile, 3.1 KB) | 5.05 |
| 392 entry(6.3 KB) | 6.36 |

- 입력 LOAD는 burst(4 KB까지)마다 HP0 / HP3을 번갈아 쓰는데, 명령마다 HP0에서 다시 시작한다(`load_dma.v` `pt <= 0`). 4 KB 이하의 명령은 HP0만 쓴다.
- layer3(14 × 14), layer4(7 × 7)의 입력 LOAD가 모두 여기에 든다.

**5) LOAD가 token을 기다릴 때 드는 시간.** `DRAMBENCH_PING=<k>`: k번째 LOAD마다 compute의 빈 명령이 준 token을 기다린다.

| 기다리는 LOAD | weight 2 KB LOAD 256개<br>µs |
|---|---|
| 없음 | 54.0 |
| 4개마다 | 54.4 |
| 3개마다 | 58.1 |
| 2개마다 | 82.5 |
| 모두 | 144.3 |

- 모두 기다리면 LOAD마다 0.35 µs가 더 든다. 읽기 요청을 미리 내지 못해 DRAM의 응답 지연이 그대로 드러나는 값이다.
- 사이에 기다리지 않는 LOAD가 3개 넘게 있으면 0이다. conv의 단계는 6개 가운데 2개만 기다리고, 그 token은 두 단계 앞의 GEMM이 준 것이라 이미 와 있다.

**Resnet50Tv 전체: run을 LOAD만 / GEMM만으로.** run마다 LOAD + STORE만 남긴 시간 L(`EVTA_TIME_NO_LG=3`)과 GEMM만 남긴 시간 C(`=1`, `EVTA_MEMEXP=15`)를 쟀다.

| run의 종류 | run 수<br>장당 | 지금<br>ms | L만<br>ms | C만<br>ms | max(L, C)<br>ms |
|---|---|---|---|---|---|
| LOAD / STORE에 묶임(L ≥ 0.93 T) | 14 | 2.92 | 2.84 | 1.94 | 2.84 |
| GEMM에 묶임(C ≥ 0.93 T) | 14 | 3.19 | 1.16 | 3.02 | 3.02 |
| 둘 다 아님 | 30 | 4.12 | 2.97 | 3.34 | 3.54 |
| 합 | 58 | 10.23 | 6.97 | 8.30 | 9.40 |

- 지금은 run 시간의 합이다(`EVTA_ASYNC=0`: run이 서로 겹치지 않아 처리량 9.84 ms보다 크다).
- **둘이 완전히 겹치면 9.40 ms다. 지금과의 차이 0.83 ms(8 %)가 LOAD와 GEMM이 서로 기다리는 시간의 전부다.** 그 가운데 0.58 ms가 "둘 다 아님" 30개에 있다.
- LOAD / STORE에 묶인 14개: conv0의 run 2개, layer1의 첫 1 × 1 conv, layer1의 1 × 1 conv 4개(STORE 784 KB, STORE 속도에 묶임), layer4의 3 × 3 conv 3개
  (weight 2.3 MB를 10.2 GB/s로 225 µs, GEMM 205 µs), layer4 conv1 3개, fc(weight 2 MB)다.

**할 수 있는 것.**

| 후보 | 근거 | 예상 | 바뀌는 곳 | 자원 |
|---|---|---|---|---|
| 큰 1 × 1 conv의 weight를 단계 순서대로 한 벌 더 | 위 2): 158 → 147 µs | run마다 −10 µs,<br>layer4 conv1 3개 | vtalib(처음 한 번 복사) | 0<br>(DRAM +4 MB) |
| 작은 입력 LOAD도 포트 둘로 | 위 4): 4.9 → 6.36 GB/s | run마다 −8 µs까지 | `load_dma.v`(작음) | 재지 않음 |
| 입력 LOAD와 weight LOAD를 동시에 | 위 2): 둘이 더해짐. HP0으로 입력, HP3으로 weight | layer4 conv1에서 −30 µs까지 | `load_dma.v`(쓰기 줄 따로) | LUT 증가, 재지 않음 |

- 세 후보를 다 해도 layer4 conv1 세 run에서 0.1 ms 안팎이다. layer4의 3 × 3 conv와 fc는 weight를 포트 둘의 한계로 읽고 있어 줄일 것이 없다.

**명령.** `sudo hwtest/run_drambench.sh w:2x4/128:256`, 실제 순서와 주소:
`sudo sh -c "DRAMBENCH_MIX=1 DRAMBENCH_PAT=0:0,512:1024,1024:512,1536:1536 DRAMBENCH_STEP=2 hwtest/run_drambench.sh i:49:64+i:49:64+w:2x4/128:64+w:2x4/128:64+w:2x4/128:64+w:2x4/128:64"`,
run 시간: `sudo sh -c "env EVTA_TIME_NO_LG=3 EVTA_ASYNC=0 EVTA_REPLAY_LOG=2 hw/script/run_prof.sh -s <suffix> -n 5 Resnet50TvTest"`(사용 설명서).

### 5.33 STORE를 LOAD의 두 포트로 번갈아: HP 포트 3개 → 2개 (`STALT=1`, `_st03`, 12-16)

**왜.** `_sp` 판은 SAVTA 하나가 HP 포트 셋을 쓴다(LOAD는 HP0 / HP3, STORE와 residual 읽기는 HP1). 포트 수를 줄이고 싶다. STORE를 HP0 / HP3에 얹으면 HP1이 빈다.

**어떻게.** `rtl/store_dma_alt.v`의 `store_dma_altx`가 `store_dma`의 AXI 한 벌을 두 포트로 나눈다.
- 쓰기 burst k는 포트 k % 2로 간다(HP0, HP3, HP0, ...). burst는 32 beat(512 B)까지로 잘라(`store_dma`의 `MAXB`) 두 포트가 고르게 쓰인다.
- 쓰기 응답(B)은 burst 순서대로 돌려준다. residual 읽기도 burst마다 번갈아 보내고 보낸 순서대로 합친다.
- BD에서는 `store_dma`(이름 `core`)와 `store_dma_altx`(이름 `alt`)를 나란히 둔다. `store_dma`를 안에 넣으면 셀 이름이 `_sp` 판과 달라져 incremental 배치가 store를 새 셀로 본다.
- vtalib: single SAVTA에서 HP0의 쓰기 QoS도 0으로 둔다(`pynq_driver.cc` `SetAfiQos`). 그 밖의 소프트웨어는 그대로다.

**빌드.** `_sp`의 `v_incr2.dcp`에서 incremental 배치(`scripts/incr_impl.tcl`). 목표 403.1 / 579.4 MHz.

| netlist | 배치 | SAVTA WNS<br>(ns) | GEMM WNS<br>(ns) | Y219<br>cells / nets |
|---|---|---|---|---|
| store 안에 `core` | incremental, TimingClosure | −0.181 | −0.066 | 0 / 0 |
| store 안에 `core` | incremental, RuntimeOptimized | −0.135 | −0.105 | 0 / 0 |
| store 안에 `core` | 처음부터, 네 가지 directive | −0.52 ~ −4.4 | −0.56 ~ | 0 / 0 |
| `core`와 `alt` 나란히 | incremental, TimingClosure | −0.003 | −0.028 | 0 / 0 |
| `core`와 `alt` 나란히 | incremental, RuntimeOptimized | −0.026 | 0.000 | 0 / 0 |

- 이름을 맞추자 옛 자리를 다시 쓰는 셀이 83.0 % → 88.1 %가 됐고 WNS가 0.1 ns 넘게 좋아졌다.
- 배선 뒤 `place_design -post_place_opt`로 다시 맞추는 것은 실패했다(−0.039, 다른 하나는 배선이 발산).
- 마지막 줄의 배치에서 `g2a_retime.tcl`로 MMCM 81.125 → 80.125: **SAVTA 398.1 / GEMM 572.3 MHz**(`_sp`보다 1.2 % 낮음), HP 333 MHz.
- 판: `..._opg_bf_dma2_w2i_st03_sr_sp_398mhz_g572_bn_k2_o2pkh_grqa_rq.bin`.

**자원.**

| 항목 | `_sp` | `_st03` | 차이 |
|---|---|---|---|
| LUT | 70,290 | 76,776 | +6,486 |
| FF | 95,084 | 103,712 | +8,628 |
| BRAM 36 Kb / 18 Kb | 300 / 6 | 300 / 6 | 0 |
| DSP | 605 | 605 | 0 |
| HP 포트 | 3 | 2 | −1 |

| 블록 | `_sp` LUT | `_st03` LUT | 차이 |
|---|---|---|---|
| SmartConnect 합 | 13,475 | 18,811 | +5,336 |
| store | 5,499 | 6,613 | +1,114 |
| 나머지 | 51,316 | 51,352 | +36 |

- 는 것의 82 %가 SmartConnect다. master 입력 하나에 입구 회로(`s0x_entry_pipeline`) LUT 약 2,000 / FF 약 2,300과 FIFO(LUT RAM 약 1,000)가 든다.
  `_st03`은 HP0 쪽에 입력 하나(`s04`)가 늘고, HP3 쪽은 입력 하나짜리(입구가 작음) 둘이 입력 둘짜리 하나로 바뀐다.

**보드: DRAM 처리량**(`drambench`, GB/s, 같은 날).

| 경우 | `_sp` | `_st03` |
|---|---|---|
| STORE만 | 5.33 | 6.18 |
| residual을 더하는 STORE | 4.92 | 5.57 |
| weight LOAD 중의 STORE | 2.96 | 3.15 |
| 입력 LOAD 중의 STORE | 4.78 | 5.27 |
| 입력 LOAD 중의 residual STORE | 3.27 | 2.82 |
| weight LOAD만 | 10.22 | 10.22 |
| 입력 LOAD만 | 6.35 | 6.35 |

- STORE만이면 포트 하나의 한계(5.33)를 넘어 out을 읽는 속도(16 B × 398 MHz = 6.37)까지 나온다.
- 입력 LOAD와 residual STORE가 겹치면 느려진다. 두 포트에 읽기가 셋(입력, residual 둘)이다.

**보드: 모델**(실행 파일 같음, 3번 번갈아 잰 처리량, 1,000장).

| 모델 | `_sp`<br>(ms) | `_st03`<br>(ms) | 차이<br>(%) |
|---|---|---|---|
| Resnet50Tv | 9.78 | 9.81 | +0.3 |
| Resnet18 | 4.114 | 4.138 | +0.6 |
| MobileNetV2Tf | 4.548 | 4.482 | −1.5 |
| VGG16 CIFAR-10 | 1.879 | 1.883 | +0.2 |

- conv dump 500개(Resnet50Tv 212, Resnet18 80, MobileNetV2Tf 208)의 checksum이 `_sp`와 모두 같다.
- 300장 출력 hash(Resnet50Tv, Resnet18, Resnet50, MobileNetV2Tf)가 `_sp`와 모두 같다. 멈춘 run 0.
- HP0의 쓰기 QoS를 7로 두면 Resnet50Tv 9.88 ms다(0: 9.81).

**판단.** 포트는 3 → 2로 줄고 시간은 같다(클럭이 1.2 % 낮은데도). 그러나 LUT가 9.2 % 늘어 single `SYS_BIN`은 `_sp`로 둔다.
SmartConnect의 입구 회로를 줄이면 늘어난 것의 대부분이 없어진다. 그렇게 한 것이 §5.34의 mux판이고, 그 판이 기본이 됐다.

**명령.** `make bin ... STALT=1 STRES=1 SPOOL=1 ...`(이름에 `_st03`; `STHP1`과 같이 쓰지 않는다), 시뮬레이션 `rtl/tb/run_store_dma_alt.sh`.

### 5.34 STORE가 LOAD의 SmartConnect 입력을 같이 씀: 포트 2개, LUT도 줄어듦 (`STALT=2`, `_st03j`, mux판, 12-16)

**왜.** §5.33의 `_st03`은 HP 포트를 3 → 2개로 줄였지만 LUT가 6.5k 늘었다. 는 것은 SmartConnect(AXI 여러 master를 한 포트로 모으고 클럭을 건너는 Xilinx IP)의 입력 둘이다. 입력을 늘리지 않으면 그 LUT가 없다.

**어떻게.** load는 읽기만 하고 store는 주로 쓴다. 그래서 load가 쓰던 SmartConnect 입력의 쓰기 채널은 비어 있다.

![포트 구조 셋](figs/r50_hw_01_ports.svg)

- **쓰기:** store의 쓰기 채널(AW / W / B)을 load가 쓰던 SmartConnect 입력의 쓰기 채널에 그대로 잇는다. mux가 없다.
  burst를 두 포트에 번갈아 보내는 것은 §5.33의 `store_dma_altx` 그대로다.
- **읽기:** store도 residual과 pool 입력을 읽는다. 포트마다 `sda_rjoin`(`rtl/store_dma_alt.v`) 하나가 load의 읽기와 store의 읽기를 AXI 읽기 채널 하나로 합친다.
  - 요청(AR)은 둘이 같이 오면 지난번과 다른 쪽을 고른다.
  - 고른 순서를 ring(64칸)에 적는다. AXI는 같은 ID의 읽기 data(R)를 요청 순서대로 돌려주므로 ring의 맨 앞이 지금 R의 주인이다. `rlast`에서 다음 주인으로 넘어간다.
- **SmartConnect는 남는다.** SAVTA 클럭(403 MHz)에서 HP 클럭(333 MHz)으로 건너는 일을 하기 때문이다. `axi_smc2`(store 전용)만 없어지고 `axi_smc0`(입력 4), `axi_smc1`(입력 1)은 `_sp`와 같다.
- **BD:** `store_dma_altj_bd`(`rtl/gen_store_dma_bd.py`가 씀)가 `store_dma`(`core`), `store_dma_altx`(`alt`), `sda_rjoin` 둘(`j0`, `j1`)을 묶는다. load의 AR / R 핀은 이 블록을 거쳐 SmartConnect로 간다(`scripts/vivado.tcl` `st_join`).
- **소프트웨어:** 바뀐 것이 없다. vtalib은 이 판을 `_sp` 판과 같이 본다.

![sda_rjoin](figs/r50_hw_02_rjoin.svg)

**timing 때문에 넣은 레지스터.** 처음 netlist는 SAVTA 클럭이 0.47 ns 모자랐다. SmartConnect 입구의 레지스터가 없어지면서 블록 사이를 조합 회로로만 건너는 경로가 생겼기 때문이다(store → load, load → SmartConnect 입구, SmartConnect → store).
- `sda_rjoin`: master마다 AR을 받아 두는 레지스터를 둔다(`arready` = 비어 있음).
- `store_dma_altx`: 포트마다 AW를 받아 두는 레지스터를 둔다. W가 AW보다 한 클럭 먼저 포트에 닿을 수 있다(AXI가 허락함).

**빌드.** `_sp`의 `v_incr2.dcp`에서 incremental 배치(`scripts/incr_impl.tcl`). 목표 403.1 / 579.4 MHz.

| netlist | 배치 | SAVTA WNS<br>(ns) | GEMM WNS<br>(ns) | HP WNS<br>(ns) | Y219<br>cells / nets |
|---|---|---|---|---|---|
| 받아 두는 레지스터 없음 | incremental, TimingClosure | −0.474 | 0.000 | +0.191 | 0 / 0 |
| 받아 두는 레지스터 없음 | incremental, RuntimeOptimized | −0.451 | 0.000 | +0.191 | 0 / 0 |
| 레지스터 넣음 | incremental, RuntimeOptimized | +0.005 | −0.014 | +0.191 | 0 / 0 |
| **레지스터 넣음** | **incremental, TimingClosure** | **+0.004** | **0.000** | **+0.186** | **0 / 0** |

- `_sp`의 자리를 다시 쓰는 셀이 94.3 %다(`_st03`은 88.1 %).
- MMCM은 `_sp`와 같다(81.125 / 7, SAVTA ÷ 2.875, GEMM ÷ 2): **SAVTA 403.07 / GEMM 579.46 MHz**, HP 333 MHz.
- 판: `..._opg_bf_dma2_w2i_st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`(md5 5a008569).

**자원**(배선이 끝난 checkpoint, `report_utilization`).

| 항목 | `_sp` | `_st03` | `_st03j`<br>(mux판) | mux판 − `_sp` |
|---|---|---|---|---|
| LUT | 70,290 | 76,776 | **69,694** | −596 |
| FF | 95,084 | 103,712 | **94,348** | −736 |
| BRAM 36 Kb / 18 Kb | 300 / 6 | 300 / 6 | 300 / 6 | 0 |
| DSP | 605 | 605 | 605 | 0 |
| HP 포트 | 3 | 2 | **2** | −1 |
| 클럭 SAVTA / GEMM (MHz) | 403.1 / 579.4 | 398.1 / 572.3 | 403.1 / 579.4 | 같음 |

- mux판의 블록별 LUT: `axi_smc0` 9,446, `axi_smc1` 2,029, load 2,521, store 6,899(FF 5,077).
- store는 `_sp`보다 1.4k 크다(나눔 회로, `sda_rjoin`, 순서 ring). `axi_smc2`가 없어져 합이 준다.

**시뮬레이션**(xsim).
- `rtl/tb/run_sda_rjoin.sh`: 무작위 burst 2,000개씩, seed 4개, 받는 쪽 막힘(back-pressure) 0 / 30 / 70 % 모두 PASS(R이 주인에게만, 순서대로 가는지).
- `rtl/tb/run_store_dma_alt.sh`: 기본, `RES=1`, `RES=1 POOL=1` 합쳐 seed 7개 모두 `errors 0`.
- load와 store를 같이 넣은 시뮬레이션은 하지 않았다. 그 조합은 보드에서 봤다.

**보드: DRAM 처리량**(`drambench`, GB/s).

| 경우 | `_sp` | `_st03` | `_st03j` |
|---|---|---|---|
| STORE만 | 5.33 | 6.18 | **6.24** |
| residual을 더하는 STORE | 4.92 | 5.57 | 5.43 |
| weight LOAD 중의 STORE | 2.96 | 3.15 | 3.11 |
| 입력 LOAD 중의 STORE | 4.78 | 5.27 | 4.21 |
| 입력 LOAD 중의 residual STORE | 3.27 | 2.82 | 2.83 |
| weight LOAD만 | 10.22 | 10.22 | 10.22 |
| 입력 LOAD만 | 6.35 | 6.35 | 6.35 |

- STORE만이면 out을 읽는 속도(16 B × 403 MHz = 6.45)에 가깝다.
- 입력 LOAD와 겹치는 STORE는 `_sp`보다 느리다(4.78 → 4.21). 같은 두 포트를 나눠 쓰기 때문이다. 모델에서는 이 손해보다 STORE만일 때의 이득이 크다(아래 표).

**보드: 모델**(실행 파일 같음, 3번 번갈아 잰 처리량, 1,000장, 1코어).

| 모델 | `_sp`<br>(ms) | `_st03j`<br>(ms) | 차이<br>(%) | `_st03j`<br>fps |
|---|---|---|---|---|
| Resnet50Tv | 9.779 | **9.727** | −0.5 | 102.8 |
| Resnet18 | 4.114 | 4.106 | −0.2 | 243.5 |
| MobileNetV2Tf | 4.548 | 4.438 | −2.4 | 225.3 |
| MobileNetV2 | 4.546 | 4.442 | −2.3 | 225.1 |
| VGG16 CIFAR-10 | 1.880 | 1.880 | 0.0 | 531.9 |
| DeiT-tiny | 66.615 | 66.633 | 0.0 | 15.0 |

- conv dump 500개(Resnet50Tv 212, Resnet18 80, MobileNetV2Tf 208)의 checksum이 `_sp`와 모두 같다.
- 300장 출력 hash(Resnet50Tv, Resnet18, Resnet50, MobileNetV2Tf)가 `_sp`와 모두 같다. 그래서 정확도는 `_sp`의 값 그대로다. 멈춘 run 0.
- HP0의 쓰기 QoS(HP 포트가 DDR controller에 내는 우선순위)를 7로 두면 Resnet50Tv 9.789 ms다. 12-16 이후의 vtalib은 0으로 둔다.
- DeiT는 이 판에 ALU 확장이 없어 느리다(`_alux3` 판에서 잰 값은 [deit_optimization.md](deit_optimization.md)).

**판단.** 포트 3 → 2개, LUT −596, FF −736, 클럭 같음, 시간은 같거나 조금 짧다. **single `SYS_BIN`을 이 판으로 바꿨다**(`run_all.sh`, `collect_hw_bundles.py`).

**명령.** `make bin ... STALT=2 STRES=1 SPOOL=1 ...`(이름에 `_st03j`; `STHP1`, `ST2`와 같이 쓰지 않는다), 시뮬레이션 `rtl/tb/run_sda_rjoin.sh`, `rtl/tb/run_store_dma_alt.sh`.

### 5.35 클럭을 더 올릴 수 있나: SAVTA 클럭만 낮추기, GEMM 클럭 올리기 (12-16)

**왜.** mux판으로 LUT가 줄었다. 그 여유로 GEMM 클럭을 올릴 수 있는지, SAVTA 클럭을 낮추면 얼마나 손해인지 봤다.
MMCM은 VCO 하나를 SAVTA는 ÷ O0, GEMM은 ÷ 2로 나눈다. O0은 0.125씩 바뀐다. 비동기 다리(`gemm_2clka`) 때문에 GEMM ≥ 9 / 7 × SAVTA여야 한다.

**① SAVTA 클럭만 낮춤**(`_sp`의 배치 그대로, O0 2.875 → 3.0).

| 모델 | 403.1 / 579.4 MHz<br>(ms) | 386.3 / 579.4 MHz<br>(ms) | 차이<br>(%) |
|---|---|---|---|
| Resnet50Tv | 9.778 | 9.821 | +0.4 |
| Resnet18 | 4.114 | 4.131 | +0.4 |
| MobileNetV2Tf | 4.547 | 4.602 | +1.2 |
| VGG16 CIFAR-10 | 1.879 | 1.882 | +0.2 |

- SAVTA 클럭이 4.2 % 낮아도 시간은 0.2 – 1.2 %만 는다. WNS는 SAVTA +0.129 ns가 된다. conv dump 212개가 같다.
- load / store / 명령이 도는 SAVTA 클럭은 이제 시간을 거의 정하지 않는다.

**② GEMM 클럭 올림**(mux판).

| 방법 | SAVTA / GEMM<br>(MHz) | SAVTA WNS<br>(ns) | GEMM WNS<br>(ns) | 결과 |
|---|---|---|---|---|
| 배치 그대로, 배선만 다시 | 389.9 / 584.8 | +0.089 | 0.000 | **맞음** |
| 배치 그대로, 배선만 다시 | 393.4 / 590.0 | +0.067 | −0.010 | 안 맞음 |
| 배치 그대로, 배선만 다시 | 396.4 / 594.5 | +0.050 | −0.022 | 안 맞음 |
| 배치 그대로, 배선만 다시 | 384.0 / 600.0 | +0.132 | −0.035 | 안 맞음 |
| 새 클럭으로 다시 배치(`incr_clk.tcl`) | 393.4 / 590.0 | +0.013 | −0.011 | 안 맞음 |
| 새 클럭으로 다시 배치 | 396.4 / 594.5 | +0.032 | −0.022 | 안 맞음 |
| 새 클럭으로 다시 배치 | 384.0 / 600.0 | +0.135 | −0.039 | 안 맞음 |
| 새 클럭으로 다시 배치 | 375.2 / 609.8 | +0.195 | −0.053 | 안 맞음 |

- 맞지 않는 경로는 모두 GEMM 안이다(acc 메모리에 쓰는 경로). SAVTA 클럭을 낮춰 자리를 내줘도 GEMM 쪽이 좋아지지 않는다. **GEMM 클럭의 한계는 약 585 MHz다.**
- 389.9 / 584.8 MHz 판을 보드에서 쟀다(403.1 / 579.4 대 이 판): Resnet50Tv 9.731 / 9.724, Resnet18 4.106 / 4.098, MobileNetV2Tf 4.438 / 4.490, VGG16 1.880 / 1.879 ms. 잡음 안이다. 기본 판은 403.1 / 579.4로 둔다.
- 울타리(불량 행 Y219 아래) 안 LUT 사용은 65 %, 가장 붐비는 곳의 배선 사용은 87 – 90 %다.

**명령.** `vivado -mode batch -source scripts/incr_clk.tcl -tclargs <opt.dcp> <기준 routed.dcp> <out> <directive> <mult> <o0>`(= `incr_impl.tcl` + 배치 앞에서 MMCM을 바꿈; timing이 맞고 Y219가 0 / 0일 때만 `.bit`을 씀).

### 5.36 하드웨어로 한 일의 끝: SAVTA 1개 판의 변화와 남은 것 (12-16)

**구성.** ZCU102, SAVTA 1개, 32 × 32 GEMM(클럭당 2,048 MAC, DPU S와 같음), Resnet50Tv(torchvision ResNet-50), 1코어, 1장씩.

**이 판은 가장 빠른 single 판으로 기록해 두었다(12-17).** 앞으로 자원을 줄이면 조금씩 느려질 수 있어서, 소스(git tag `hw-single-best-st03j-261217`), bitstream과 checkpoint, 실행 파일 세트를 묶어 두었다([evta_hw_versions.md](evta_hw_versions.md) §3.1).

![Resnet50Tv 1장 시간](figs/r50_hw_03_progress.svg)

| 판 | 더한 하드웨어 | 클럭<br>밖 / GEMM<br>MHz | LUT | BRAM36 | DSP | HP<br>포트 | 1장<br>ms | fps | GOPS | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|---|---|---|
| DPU S | B4096 1개 | 281 / 562 | 53,540 | 257 | 562 | – | 12.5 | 79.9 | 654 | 76.1 → 76.0<br>(−0.1) |
| 2b | 32 × 32 GEMM,<br>DSP 패킹 | 403.1 / 579.4 | – | – | – | 2 | 21.28 | 47.0 | 384 | 75.54 → 75.50<br>(val 10,000장) |
| `_rqa` | ALU rq를 acc에도 | 398.1 / 572.3 | – | – | – | 2 | 19.70 | 50.8 | 415 | 같음 |
| `_sr` | GEMM rq를 acc에도,<br>STORE 전용 포트,<br>residual을 STORE에서 | 390.0 / 560.5 | – | – | – | 3 | 14.24 | 70.2 | 574 | 같음 |
| `_opg` | out 두 page | 396.2 / 569.5 | – | 303 | – | 3 | 11.76 | 85.0 | 695 | 같음 |
| `_bf` | bias를 첫 GEMM에 | 392.5 / 564.3 | – | 303 | – | 3 | 11.10 | 90.1 | 737 | 같음 |
| `_sp` | max pool을 STORE에서 | 403.1 / 579.4 | 70,290 | 303 | 605 | 3 | 10.45 | 95.7 | 783 | 같음 |
| `_sp`<br>(vtalib만) | – | 403.1 / 579.4 | 70,290 | 303 | 605 | 3 | 9.78 | 102.3 | 836 | 같음 |
| **`_st03j`**<br>**(가장 빠른 판)** | STORE를 load의<br>두 포트로 | 403.1 / 579.4 | **69,694** | 303 | 605 | **2** | **9.73** | **102.8** | **841** | 같음 |
| `_wc512`<br>(§5.37) | weight 버퍼 반으로<br>(자원 줄이기) | 403.1 / 579.4 | 69,535 | **239** | 605 | 2 | uint8 입력<br>10.08<br>(`_st03j` 9.88) | 99.2 | 812 | 같음 |
| `_wc512_tcf`<br>(§5.38) | SmartConnect 대신<br>얇은 연결 + 읽기 FIFO<br>(자원 줄이기) | 403.1 / 579.4 | 59,354 | 243 | 605 | 2 | uint8 입력<br>10.05 | 99.5 | 813 | 같음 |
| **`_wc512_tcf_cr_fr`**<br>**(지금 기본, §5.39)** | compute와 fetch를<br>RTL로<br>(자원 줄이기) | 403.1 / 579.4 | **47,731** | **225.5** | 593 | 2 | uint8 입력<br>**9.97**<br>(int8 입력 9.82;<br>schedule을 다시<br>찾은 뒤 9.67) | 100.3 | 820 | 같음 |

- **열:** 1장 ms는 `_sr`부터 처리량(`THROUGHPUT 1`: 첫 장을 뺀 장당 시간, 장끼리 겹치지 않아 1장 지연과 같음)이다. 그 앞 두 줄은 그 전 재는 법이라 1 – 2 ms 크다(§5.11). 줄마다 그 판을 만든 때의 vtalib으로 잰 값이다(그 뒤 vtalib으로 다시 재지 않음). GOPS = 8.178 GOP × fps. BRAM36은 18 Kb 둘을 하나로 셈했다. "–"는 그 판의 보고서를 이 표에 옮기지 않은 칸이다.
- **top-1:** ImageNet val 앞 10,000장에서 K2 판(weight를 자르지 않음)과 2b를 견준 값이다. 그 뒤 판은 모두 출력 byte가 2b와 같다. 50,000장의 float → int8은 76.15 → 75.29 %(−0.86 %p)다.
- **DPU S 대비:** 같은 MAC 수로 fps 129 %(102.8 대 79.9), 1장 지연 9.73 대 12.5 ms다. 이 표는 미리 만든 int8 입력의 값이다. DPU와 같은 범위(uint8 입력, 맨 앞 목표 절)로는 9.88 ms, 101.2 fps, 127 %다.
- **자원(`_st03j`까지)은 DPU보다 많았다:** LUT +30 %(mux판 앞 +31 %), BRAM +18 %, DSP +8 %. 마지막 줄 `_cr_fr`에서 LUT −11 %, BRAM −12 %, DSP +6 %가 됐다(§5.37–5.39). DPU 값은 PG338의 ZCU102 B4096 1개다([paper_related_work.md](paper_related_work.md) §3.1). fps / kLUT는 1.47 대 1.49로 거의 같아졌다.

**읽을 것**
- 2b 뒤로 하드웨어가 한 일은 MAC을 늘린 것이 아니라 **GEMM 밖의 단계를 없앤 것**이다(requantize, residual add, pool, bias reset을 GEMM / STORE 안으로). 21.28 → 9.73 ms의 절반쯤이 이것이고 나머지가 vtalib의 겹치기다.
- **클럭은 끝에 왔다.** GEMM 585 MHz가 한계이고(§5.35 ②), SAVTA 클럭은 4 % 낮춰도 시간이 1 %도 안 바뀐다(§5.35 ①).
- **포트도 끝에 왔다.** STORE lane 둘(`_s2`, 포트 4개)은 LUT 8.8k에 1 – 4 %였고(§5.26), 지금은 포트 2개로 `_sp`보다 빠르다.
- **지금 시간을 정하는 것**은 DRAM을 오가는 양과 LOAD – GEMM의 순서다(§5.23, §5.32). 가동률은 841 / 1,186.6 GOPS = 71 %다.

**하드웨어로 남은 것**(모두 작다, §8).

| 후보 | 예상<br>(ms) | 자원 |
|---|---|---|
| 입력 LOAD를 쓰기 줄 둘로(`load_dma.v`) | −0.2 | LUT 조금 |
| layer4 conv1: 작은 입력 LOAD를 포트 둘로, 입력과 weight를 동시에 | −0.1 | LUT 조금 |
| ALU에 `out_page` 비트(depthwise 그룹의 STORE 겹치기, §5.31) | −0.22(상한) | 거의 0 |
| 자원 줄이기: SmartConnect 대신 클럭 건너기만 하는 RTL, HLS compute, store의 residual 파이프라인 | 0 | **LUT −** |
| 3 × 3에 Winograd | −1.5까지 | 큼, 정확도 검토 |

- 속도보다 **자원을 DPU 수준으로 줄이는 것**이 남은 하드웨어 일의 중심이다. `axi_smc0`만 LUT 9.4k다. 블록별 자원과 줄일 후보, 줄인 판의 기록은 [evta_resource_shrink.md](evta_resource_shrink.md)에 있다.

### 5.37 weight 버퍼를 반으로: BRAM을 DPU 이하로 (`WCUT=1`, `_wc512`, 12-18)

**구성.** ZCU102, SAVTA 1개, 32 × 32 GEMM(클럭당 2,048 MAC, DPU S와 같음), 클럭 SAVTA 403.07 / GEMM 579.4 MHz, 1코어, uint8 입력.

**왜.** 속도는 DPU S의 127 %인데 자원이 DPU B4096 1개보다 많다(LUT 130 %, BRAM 118 %, DSP 108 %, §5.36). 여유(1장 2.0 ms)를 자원과 바꾸는 일의 첫 판이다.
- BRAM 303개 가운데 weight 버퍼가 128개로 가장 크다([evta_resource_shrink.md](evta_resource_shrink.md) §2.1). 반으로 줄이면 이것만으로 239개가 되어 DPU(257개) 아래다.
- 만들기 전에 값을 쟀다. vtalib이 weight 버퍼를 절반만 쓰게 하면(`EVTA_WGT_CAP=512`) Resnet50Tv가 1.9 % 느려지고 Resnet18 / MobileNetV2Tf는 그대로였다(같은 문서 §5). out page를 끄는 쪽(BRAM −16에 5.8 %)보다 훨씬 싸다.

**어떻게.**
- **하드웨어(`make ... WCUT=1`):** weight 버퍼는 bank 16개 × 깊이 2,048(반쪽 둘 × 1,024 entry)이다. 깊이를 1,024로 하고, 쓰는 쪽(`load_dma2p_bd.v`)과 읽는 쪽(`gemm_2clk_bd.v`)의 wrapper가 entry 주소의 bit 9를 뺀다. 반쪽 안의 entry e는 word e % 512에 놓인다.
  - 명령어 형식, uop, `hw_spec.h`, HLS IP는 그대로다. Vivado 단계만 다시 돈다.
  - 배치와 배선은 `_st03j`의 결과를 기준으로 한 incremental 방식이다(§5.22의 방법). 셀의 98.99 %를 그대로 써서 클럭이 유지됐다.
- **vtalib:** `evtaWgtCap()`이 bitstream 이름의 `_wc512`를 읽어 반쪽마다 512 entry만 쓴다. conv는 weight를 더 잘게 나눠 올린다. SAVTA fc의 묶음 크기와 예전 conv 함수 셋도 이 값을 따르게 고쳤다.
- **검증 수단:** PC 시뮬레이터의 weight 메모리에 절반 깊이 모델과 충돌 검사를 넣었다(`EVTA_SIM_WGT_CUT=1`, `vtalib-zcu102-systolic/tests/run_wcut_sim.sh`). 다른 entry가 덮어쓴 word를 GEMM이 읽으면 알린다.

**자원과 클럭.**

| 자원 | DPU B4096<br>1개 | `_st03j` | `_wc512` | `_wc512` / DPU<br>(%) |
|---|---|---|---|---|
| LUT | 53,540 | 69,694 | 69,535 | 130 |
| BRAM36 | 257 | 303 | **239** | **93** |
| DSP | 562 | 605 | 605 | 108 |
| 클럭 밖 / GEMM (MHz) | 281 / 562 | 403.07 / 579.4 | 403.07 / 579.4 | – |

- 타이밍 여유(WNS) +0.012 / +0.000 / +0.186 ns(SAVTA / GEMM / HP 클럭), 결함 줄 검사 `CHK Y219 cells 0 nets 0`.

**성능.** `run_prof.sh -n 100`, 두 판을 번갈아 3번 평균(ResNet101 / 152는 2번). 실행 파일은 둘 다 새 vtalib의 것이다.

| 모델 | `_st03j`<br>1장 (ms) | `_wc512`<br>1장 (ms) | 차이<br>(%) | `_wc512`<br>fps | GOPS | DPU S 대비<br>(%) | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|
| Resnet50Tv | 9.883 | 10.076 | +2.0 | 99.2 | 812 | 124 | 76.15 → 75.29<br>(−0.86) |
| ResNet101 (TF-slim) | 18.628 | 18.775 | +0.8 | 53.3 | 770 | 113 | 안 잼 |
| ResNet152 (TF-slim) | 26.174 | 26.322 | +0.6 | 38.0 | 829 | 119 | 안 잼 |
| Resnet18 | 4.113 | 4.110 | −0.1 | 243.3 | – | – | – |
| MobileNetV2Tf | 4.462 | 4.435 | −0.6 | 225.5 | – | – | – |
| VGG16 CIFAR-10 | 1.881 | 1.876 | −0.3 | 533.0 | – | – | – |
| DeiT-tiny | 67.03 | 67.00 | 0.0 | 14.9 | – | – | – |

- **느려지는 것은 ResNet50 / 101 / 152뿐이다.** 채널이 많은 뒤쪽 conv가 weight를 한 번에 다 못 올려 나눠 올린다. 만들기 전에 소프트웨어만으로 잰 예측(10.078 ms)과 같다.
- **세 모델 모두 목표(DPU S의 105 %) 위다:** 124 / 113 / 119 %.
- **top-1:** 출력 byte가 `_st03j`와 같으므로 값도 같다(Resnet50Tv는 ImageNet val 50,000장).
- GOPS는 §11과 같은 GOP로 셌다(8.178 / 14.389 / 21.813).

**검증.**
- PC 시뮬레이터: 10개 모델(Resnet18 / 50 / 50Tv, ResNet101, MobileNetV2 / V2Tf, GoogLeNet, SqueezeNet, VGG16, DeiT)의 conv 출력이 전체 메모리와 같고 충돌 0건이다.
- 보드: 7개 모델의 conv 출력 dump md5가 `_st03j`와 같다(Resnet50Tv 424개 파일 등). 모든 실행 rc 0, 분류 결과와 confidence도 같다.
- 고치기 전의 vtalib을 절반 메모리에 돌리면 충돌이 잡히고 분류가 틀린다(Resnet18이 281 대신 11). 검사가 동작한다.

**판단.** BRAM 64개를 Resnet50Tv 2.0 %와 바꿨다. **single `SYS_BIN`을 이 판으로 바꿨다**(`run_all.sh`, `collect_hw_bundles.py`). 가장 빠른 판 `_st03j`는 그대로 보관하고 `BIN=`으로 쓴다.
- **실행 파일은 12-18 이후의 vtalib-systolic으로 다시 만든 것만 쓴다.** 그 전 것은 이 판에서 weight가 겹쳐 결과가 틀리는데 오류는 나지 않는다. 그래서 `run_prof.sh`가 `_wc` 판에서는 실행 파일에 표식(`EVTA_WGT_CUT_LOG` 문자열)이 있는지 보고, 없으면 돌리지 않는다.
- 남은 차이는 LUT 16.0k와 DSP 43개다. 만드는 법, wrapper의 주소, 고친 파일은 [evta_resource_shrink.md](evta_resource_shrink.md) §6에 있다.

### 5.38 SmartConnect 대신 얇은 연결: LUT 10.2k 줄임 (`THINC=2`, `_tcf`, 12-18)

**무엇.** `_wc512`의 데이터 경로에서 Xilinx SmartConnect 둘을 작은 RTL(`rtl/axi_thin.v`), 클럭 변환기 둘, 읽기 FIFO 둘로 바꿨다. LUT 69,535 → 59,354개, 클럭과 속도와 출력은 그대로다. 12-18 ~ 19의 single 기본 판이었다(지금은 §5.39).

**구성.** ZCU102, SAVTA 1개, 32 × 32 GEMM, 클럭 SAVTA 403.07 / GEMM 579.4 MHz, 1코어, uint8 입력. bitstream `..._st03j_sr_sp_wc512_tcf_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`. 자세한 기록은 [evta_resource_shrink.md](evta_resource_shrink.md) §7이다.

- **왜:** SmartConnect 둘이 11,476 LUT였다. 입력 넷 가운데 쓰는 것은 store 하나인데 입력마다 주소 변환과 쓰기 경로가 있었다.
- **어떻게:** 읽기 master 넷(명령 256 bit, uop 64 bit, compute와 store / load 128 bit)을 읽기 채널 하나로 합치고 폭을 맞춘다(271 LUT). 클럭은 `axi_clock_converter` 둘이 건넌다.
- **FIFO가 왜 필요한가:** FIFO 없는 판(`THINC=1`, `_tc`)은 Resnet50Tv가 1.7 % 느렸다. 입력 LOAD가 두 HP 포트를 번갈아 쓸 때 쉬는 포트의 데이터가 SAVTA 클럭 쪽에 미리 쌓여 있어야 겹치는데 그 버퍼가 없었다(`drambench` 입력 LOAD 322.8 → 387.8 us). 포트마다 512 beat FIFO를 변환기의 SAVTA 클럭 쪽에 두어 되찾았다(320.8 us). HP 클럭 쪽에 두면 효과가 없다.
- **타이밍:** FIFO를 넣은 첫 배치는 SAVTA 클럭이 −0.009 ns였다. `load_dma.v`의 줄 끝 비교에서 덧셈을 빼서(`w_x1`, `w_row1`) 닫았다: +0.006 / +0.010 / +0.473 ns.

| 자원 | DPU B4096<br>1개 | `_wc512` | `_wc512_tcf` | `_tcf` / DPU<br>(%) |
|---|---|---|---|---|
| LUT | 53,540 | 69,535 | **59,354** | 111 |
| BRAM36 | 257 | 239 | 243 | 95 |
| DSP | 562 | 605 | 605 | 108 |

| 모델 | `_wc512`<br>1장 (ms) | `_wc512_tcf`<br>1장 (ms) | fps | GOPS | DPU S 대비<br>(%) | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| Resnet50Tv | 10.074 | 10.054 | 99.5 | 813 | 124 | 76.15 → 75.29 (−0.86) |
| ResNet101 (TF-slim) | 18.779 | 18.780 | 53.2 | 770 | 113 | 재지 않음 |
| ResNet152 (TF-slim) | 26.315 | 26.336 | 38.0 | 829 | 119 | 재지 않음 |

- 두 판을 번갈아 3번 잰 평균이다. 일곱 모델의 conv 출력 dump가 `_wc512`와 같아 정확도는 그대로다.
- **실행 파일은 `_wc512`의 것 그대로다.** 하드웨어만 바뀌었다.
- 남은 차이는 LUT 5.8k와 DSP 43개다. 다음 후보는 compute(20.1k, ALU의 16 lane 경로가 두 벌: [evta_resource_shrink.md](evta_resource_shrink.md) §8)였고 §5.39에서 했다.
- **다시 재는 명령**(보드, `vtabundles_xcmpl`): `sudo hwtest/bit_compare.sh vtahw_zcu102_..._wc512_tcf_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin vtahw_zcu102_..._wc512_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin 30`(두 판을 번갈아, 모델마다 ms와 dump md5). 만드는 명령은 [evta_resource_shrink.md](evta_resource_shrink.md) §7.8에 있다.

### 5.39 compute와 fetch를 RTL로: HLS 블록 없이, LUT와 BRAM이 DPU 아래 (`CRTL=1 FRTL=1`, `_cr_fr`, 12-19)

**무엇.** HLS(C에서 회로를 만드는 도구)로 만들던 마지막 두 블록 compute(명령 해석과 ALU)와 fetch(명령 읽기)를 Verilog로 다시 썼다. LUT 59,354 → 47,731개, BRAM 243 → 225.5개로 둘 다 DPU B4096 아래다. 클럭과 출력은 그대로이고 시간은 조금 짧다. single 기본 판이다.

**구성.** ZCU102, SAVTA 1개, 32 × 32 GEMM, 클럭 SAVTA 403.07 / GEMM 579.4 MHz, 1코어, uint8 입력, 30회 처리량. bitstream `..._st03j_sr_sp_wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`(md5 `41d7fc3a`). 자세한 기록은 [evta_resource_shrink.md](evta_resource_shrink.md) §8 – 11, 코드는 [evta_resource_shrink_code_review.md](evta_resource_shrink_code_review.md)다.

- **왜:** `_tcf`에서 compute가 20,142 LUT(전체의 34 %)였다. 그 88 %가 ALU의 16 lane(한 entry의 32 bit 칸 16개) 자료 경로 두 벌이었다. HLS는 loop마다 회로를 한 벌씩 만든다.
- **어떻게(compute):** `rtl/compute_rtl.v` + `rtl/alu_lane.v`. 자료 경로를 한 벌로 하고 즉시값 명령과 두 entry 명령이 같이 쓴다. 쓰기가 아직 가는 중인 entry를 읽으려는 step은 하드웨어가 세운다. 20,142 → 9,280 LUT.
- **어떻게(fetch):** `rtl/fetch_rtl.v`. 32개짜리 버퍼에 자리가 있을 때만 명령을 청해 읽기 채널을 막지 않는다. 1,782 → 375 LUT, BRAM 4 → 0.
- **빌드:** fetch, load, compute, store, GEMM이 모두 Verilog라 `make bin`에 HLS 단계가 없다.
- **타이밍:** LUT가 줄었는데도 기준 판의 배치를 이어받는 증분 배치는 403 MHz에서 0.026 ns 모자랐다. 가장 긴 경로가 LUT 수가 아니라 BRAM까지의 배선 길이로 정해져 있어서다. 처음부터 배치를 placer 옵션 8가지로 돌려 둘이 닫혔고, 여유가 큰 `EarlyBlockPlacement` 배치를 쓴다(SAVTA 클럭 +0.049 ns, GEMM 클럭 0.000 ns). HLS compute가 있던 `_sp`에서는 같은 방법의 최고가 384 / 552 MHz였다(§5.22).

| 자원 | DPU B4096<br>1개 | `_st03j`<br>(가장 빠른 판) | `_wc512_tcf` | `_wc512_tcf_cr_fr`<br>(지금 기본) | `_cr_fr` / DPU<br>(%) |
|---|---|---|---|---|---|
| LUT | 53,540 | 69,694 | 59,354 | **47,731** | 89 |
| BRAM36 | 257 | 303 | 243 | **225.5** | 88 |
| DSP | 562 | 605 | 605 | 593 | 106 |
| 클럭 SAVTA / GEMM (MHz) | 281 / 562 | 403.1 / 579.4 | 403.1 / 579.4 | 403.1 / 579.4 | – |

| 모델 | `_wc512_tcf`<br>1장 (ms) | `_wc512_tcf_cr_fr`<br>1장 (ms) | fps | GOPS | DPU S 대비<br>(%) | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| Resnet50Tv | 10.104 | **9.971** | 100.3 | 820 | 125 | 76.15 → 75.29 (−0.86) |
| ResNet101 (TF-slim) | 18.856 | **18.573** | 53.8 | 779 | 114 | 재지 않음 |
| ResNet152 (TF-slim) | 26.401 | **25.957** | 38.5 | 841 | 120 | 재지 않음 |
| Resnet18 | 4.122 | 4.074 | 245.5 | – | – | – |

- 같은 실행 파일을 두 bitstream에서 번갈아 쟀다(`hwtest/bit_compare.sh`, 15개 모델). 15개 모두 conv 출력 dump 전체의 md5가 같아 정확도는 그대로다. 나머지 모델은 [evta_resource_shrink.md](evta_resource_shrink.md) §11의 표에 있다.
- Resnet50Tv는 비교 실행에서 10.041 ms였고, 끝난 뒤 세 번 더 재니 9.975 / 9.971 / 9.968 ms였다. 가운데 값을 적었다.
- **1.3 – 1.7 % 짧아진 까닭:** 클럭은 같다. RTL compute가 명령 하나의 앞뒤 처리에 쓰는 clock이 HLS보다 적다(RTL 시뮬레이션에서 같은 프로그램이 2.5 – 3.5 % 적은 clock).
- **미리 만든 int8 입력으로는** Resnet50Tv 9.82 ms(101.9 fps, 833 GOPS, DPU S의 127 %)다.
- **실행 파일은 `_wc512`의 것 그대로다.** vtalib과 컴파일러는 바꾸지 않았다.
- **남은 차이는 DSP 31개다.** ALU의 즉시값 곱셈기(lane마다 DSP 2개, 32개)가 후보다. 클럭은 GEMM 580 MHz가 이 구조의 끝이다(닫힌 배치 모두 GEMM 클럭 여유 0.000 ns).

**다시 만드는 명령과 다시 재는 명령.**

```bash
X=<tree>/vta-hw-zcu102-systolic/hardware/xilinx
# 1) 합성 + opt_design (docker exec -it -u ubuntu vivado2020-build bash 안, $X에서, 약 20분; exit 2로 끝나는 것이 정상)
source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh
export VTA_IMPL_TO_STEP=opt_design
make bin SYSTOLIC=1 ALUMUL=1 DWU=1 RQACC=1 GEMM=2clka FREQ=403 GFREQ=580 ACCLAT=9 G2ABN=1 DMA=2 LOAD2P=1 INP2P=1 STALT=2 \
    STRES=1 SPOOL=1 K2=1 O2=1 PK=1 GRQA=1 OPG=1 BFOLD=1 WCUT=1 THINC=2 CRTL=1 FRTL=1 IMPL_STRATEGY=Performance_ExtraTimingOpt
D=<tree>/vta-hw-zcu102-systolic/build/hardware/xilinx/vivado/zcu102_..._wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa
# 2) 처음부터 배치 배선 (host에서, 약 1시간), 여유 확인
$X/scripts/place_variants.sh $D EarlyBlockPlacement ExtraTimingOpt
grep '^CHK' $D/s_EarlyBlockPlacement.log      # clk_out1(EVTA) WNS 0.049, clk_out2(GEMM) WNS 0.000, Y219 cells 0 nets 0
# 3) bitstream과 자원 보고서 (container 안, $D에서), .bin으로
vivado -mode batch -nojournal -log wb.log -source $X/scripts/write_bit.tcl -tclargs s_EarlyBlockPlacement.dcp ebp_403
grep -E 'CLB LUTs|Block RAM Tile|DSPs' ebp_403.utilization.rpt      # 47731, 225.5, 593
python3 <tree>/vtabundles_xcmpl/hwtest/bit2bin.py ebp_403.bit vtahw_zcu102_..._wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin
# 4) 보드 (vtabundles_xcmpl에서): 앞 판과 번갈아 15개 모델, 그 뒤 Resnet50Tv만
sudo hwtest/bit_compare.sh vtahw_zcu102_..._wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin vtahw_zcu102_..._wc512_tcf_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin 30
sudo sh -c "hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest"; grep THROUGHPUT hw/Resnet50TvTest/pcsys.log | tail -1
```

- 보드에는 이미 이 `.bin`이 `/lib/firmware`에 있고 `run_prof.sh` / `run_all.sh`의 기본이다. 4)의 둘째 줄만 돌리면 다시 볼 수 있다(그때의 실행 파일로 9.97 ms, conv schedule을 다시 찾은 12-26의 실행 파일로는 9.67 ms).
- RTL만의 시험(host): `$X/rtl/tb/run_fetch.sh 1 2 3 4 5`, `RTLC=1 SHARE=0 ASYNC=1 K2=1 O2=1 PK=1 OPG=1 BF=1 ALU=1 PADS=1 POP=1 HZ=0 PAR=1 $X/rtl/tb/run_g2sys.sh 1 2 3 4 5 6`(줄마다 `RESULT ... PASS`).

## 6. SAVTA 4개 처리량의 변화

SAVTA 4개에 bundle copy 4개를 동시에 돌린다(OMP 1, copy마다 CPU 1코어). multi4에는 32 × 16 / 32 × 32 GEMM을 넣지 못했다. K2 / 2b SAVTA 하나가 DSP 589개인데, 이 보드는 고장 난 row Y219 아래에 DSP 1,044개, 위에 1,440개뿐이다.

| 단계 | 판 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | Resnet50Tv<br>fps | GOPS | DPU S 대비<br>% |
|---|---|---|---|---|---|---|
| 처음<br>(Caffe2 모델, 11-06) | `_4evta_sa_400mhz_rq` | 4 × 256 | 400 / 400 | (46.4) | (379) | (58) |
| torchvision 모델<br>(11-22) | `_4evta_sa_400mhz_rq` | 4 × 256 | 400 / 400 | 52.9 | 433 | 66 |
| CPU 일을 SAVTA로<br>(11-24) | `_amul` hp322 | 4 × 256 | 400 / 400 | 56.6 | 463 | 71 |
| 호출마다 CPU 시간,<br>int8 입력, 1×1 weight 한 LOAD<br>(11-25 / 26) | `_amul_dw` hp304 | 4 × 256 | 400 / 400 | 57.8 | 473 | 72 |
| RTL DMA,<br>HP 포트 AFI QoS<br>(12-02) | `_amul_dw_dma2`<br>hp333 | 4 × 256 | 395.8 / 395.8 | 64.0 →<br>70.1 | 573 | 88 |
| GEMM 2배 클럭<br>(12-03 / 04) | `_2clk_dma2` | 4 × 512 | 262.5 / 525 | 77.7 | 635 | 97 |
| GEMM 비동기 다리 g2a<br>(12-07) | `_2clka9_dma2`<br>hp333 | 4 × 512 | 309.8 / 445.2 | 70.0 →<br>74.1 | 606 | 93 |
| ring 좁혀 다시 빌드 g2b<br>(12-07, multi4 기본) | `_2clka9_dma2`<br>`_bn_hp313` | 4 × 512 | 360.0 / 495.0 | 79.9 | 653 | 100 |
| 지금 vtalib으로 다시 빌드,<br>copy들이 각자 돎 (12-09, §6.2) | g2b | 4 × 512 | 360.0 / 495.0 | 80.6 →<br>81.6 | 667 | 102 |
| g2b에서 찾은 schedule<br>(12-09, §6.3) | g2b | 4 × 512 | 360.0 / 495.0 | 83.4 | 682 | 104 |
| ALU rq 결과를 acc에도<br>(12-10, §6.4), HP 282 | `..._rqa_..._hp282` | 4 × 512 | 360.0 / 495.0 | 84.8 | 693 | 106 |
| 같은 회로, HP 333<br>(배치 다시, §6.4) | `..._rqa_..._hp333` | 4 × 512 | 360.0 / 495.0 | 86.4 | 706 | 108 |
| **같은 배치, 클럭 350 / 525**<br>**(§6.4)** | `..._rqa_..._350mhz_g525_..._hp333` | **4 × 512** | **350.0 / 525.0** | **89.2** | **729** | **112** |
| (참고) SAVTA 3개 p2c2<br>(12-04) | `_3evta_amul_p2c2_dma2` | 3 × 1,024 | 379.2 / 379.2 | 80.7 | 660 | 101 |

- **열:** fps = copy 수 × 1000 / copy 하나의 1장 ms, GOPS = 8.178 GOP × fps, DPU S 대비 = fps / 79.92. 클럭당 MAC은 밖 클럭 기준(GEMM 클럭을 밖의 2배로 셈).
- **처음 줄:** Caffe2 Resnet50의 4 copy 85.68–86.26 ms(stream 켬, 느린 쪽)다. 그때 multi4 copy의 모델이 뒤섞여 있어 괄호로 적었다(아래).
- **top-1:** SAVTA 4개 모두 conv dump가 single과 같아 ImageNet val 76.15 → 75.29 %(−0.86 %p)다. p2c2는 x를 −127로 잘라 출력이 조금 달라 재지 않았다.
- **측정:** 12-02부터 `m4perf.sh`(PC cross build `_pcsysuop`, int8 입력), 판을 번갈아 2번 평균, 보드에 다른 사용자가 없을 때. 12-07까지는 추론마다 4개가 함께 출발했다(barrier). 12-09 줄은 §6.2, §6.3. 그 앞은 [evta_dpu_compare.md](evta_dpu_compare.md) §6.4–6.5, [mobilenetv2_optimize_sw_hw_allmodels.md](mobilenetv2_optimize_sw_hw_allmodels.md) §8.
- **p2c2 SAVTA 3개는 MAC이 1.5배(3,072)라 같은 MAC 비교가 아니다.** multi4에는 p2c2가 DSP 때문에 들어가지 않는다.

### 6.1 SAVTA 4개를 같이 돌리면 copy마다 느려진다 (11-06, §7.19 ⑧)

- **CMA:** copy마다 weight를 VTA buffer에 올리면 4 × 25.6 MB = 102 MB가 되어 128 MB CMA에 들어가지 않았다. 그래서 load_module의 상수 buffer를 내용이 같으면 process 안에서 하나로 공유한다(`VTAConstBufferAlloc`, `EVTA_CONST_SHARE=0`이면 copy마다).
- **함께 찾은 결함 둘:** 새 main의 PNG 읽기가 단일 main과 달랐다(RGB 순서, `MODEL_PNG_REVERSE`로 맞춤). systolic vtalib `conv_kernel`에서 마지막 thread의 bias가 물리 acc(2048) 밖에 LOAD됐다(multi buffer에서만 드러남).
- **경쟁(`MULTI_MASK`로 SAVTA 조합별로 잼, Caffe2 rq multi4):**

| 돌린 SAVTA | copy별<br>ms | 혼자 대비<br>ms |
|---|---|---|
| 하나씩 (0, 1, 2, 3) | 83.12 / 83.28 / 83.31 / 83.27 | |
| 0+1, 0+2, 0+3, 1+3, 2+3 | 83.95–84.22 | +0.85–0.95 |
| 1+2 | 84.56 / 84.53 | +1.25 |
| 0+1+2+3 | 85.65 / 86.25 / 86.24 / 85.79 | +2.5 / +2.95 |

- 어느 쌍이든 약 +0.9 ms다. DDR controller를 같이 쓰기 때문이다. 1+2만 0.35 ms가 더 붙는다. HP1과 HP2가 DDR port 4를 같이 쓰는 구조와 맞다. 그래서 12-02부터 3개 이상 SAVTA 판에서는 HP AFI QoS를 0,7,7,0으로 둔다(`EVTA_AFI_QOS`, [evta_dma.md](evta_dma.md) §8).
- 한 추론의 SAVTA DRAM 전송은 86.6 MB(weight 42.5, inp 30.5, out 12.1)다. SAVTA 하나 평균 약 1 GB/s라 DDR 대역에는 한참 못 미친다. 대역이 아니라 load 구간의 latency가 경합으로 늘어나는 것이다.
- **multi4 copy 모델이 섞여 있었다(11-22에 찾음):** `MultiEVTAResnet50Test`의 copy가 torchvision 모델로 만들어져 있었다(분류 281 (0.832588) = `Resnet50TvTest`). 11-26에 지금 컴파일러로 모두 다시 만들었다.

### 6.2 copy들이 서로 기다리지 않게 (12-09)

**왜:** multi main은 추론마다 copy 넷을 barrier에서 함께 출발시켰다. 그러면 매 장 가장 느린 copy가 속도를 정한다. DPU의 multi thread 측정은 thread들이 각자 돈다. 그래서 각자 돌기(`MULTI_FREE=1`, 11-24에 넣은 변수)를 기본으로 바꿨다. `MULTI_FREE=0`이면 전처럼 barrier다. 계산은 그대로라 출력 byte가 같다(분류 281 (0.832588), 틀린 장 0).

**g2b에서 copy 하나의 시간(Resnet50Tv, 12-09 저녁, `MULTI_MASK`로 SAVTA 조합별):**

| 같이 돈 SAVTA | copy 하나<br>ms |
|---|---|
| 하나씩 (0, 1, 2, 3) | 46.63–46.89 |
| 둘 | 46.94–47.03<br>(1+2만 47.41–47.52) |
| 셋 | 0+1+3 47.7, 0+2+3 47.75,<br>0+1+2 48.38, 1+2+3 48.5 |
| 넷, barrier | 50.0 |
| 넷, 각자 | 49.03–49.17 |

- 혼자 46.6 ms의 99 %가 SAVTA run이다(GEMM 하한 34.9, ALU 3.4, 전송 / 명령 7.8 ms). 넷일 때 run마다 SAVTA 시간은 2–5 % 늘고(754 → 771–791 µs, SAVTA 0과 3이 가장 느림), barrier일 때는 그 위에 서로 기다리는 시간이 붙는다.
- HP1과 HP2(SAVTA 1과 2)는 DDR 포트 4를 같이 쓴다. 1과 2가 함께 있는 조합이 늘 더 느린 것과 맞다(§6.1과 같은 모양).

**처리량(지금 vtalib으로 다시 빌드한 실행 파일 `_pcsysO`, copy당 100장, 둘을 번갈아 3번):**

| 모델 | barrier<br>fps | 각자<br>fps | 차이<br>% | 각자<br>GOPS | 각자 copy 하나<br>ms |
|---|---|---|---|---|---|
| Resnet50Tv | 80.6 / 80.5 / 80.6 | **81.2 / 81.6 / 81.9** | **+1.2** | **667** | 49.04 |
| Resnet50(Caffe2) | 79.9 / 79.9 / 79.7 | 81.0 / 81.2 / 81.0 | +1.6 | 663 | 49.34 |

- 12-07의 79.9 fps(12-02 실행 파일 `_pcsysuop`, barrier)에서 지금 vtalib으로 다시 빌드해 80.6 fps(+0.8 %), 각자 돌아 81.6 fps(+1.2 %)가 됐다.
- copy당 25장으로 재면 각자 80.0–81.6 fps(평균 80.7)로 더 흔들린다. 끝에 copy들이 다른 시각에 끝나는 몫이 커서다. 그래서 100장 값을 쓴다.
- **남은 것:** 혼자 46.6 ms와 각자 49.0 ms의 차이 2.4 ms가 4개 경쟁분이다. 속도 목표(copy 47.6 ms)까지는 1.4 ms다.

### 6.3 multi4 bundle을 g2b에서 찾은 schedule로 (12-09)

**왜:** multi4 bundle은 11-26에 만든 것이라 그 뒤 `VTASchedules.h`에 넣은 schedule(B와 2b에서 찾음)이 빠져 있었다. 23개 conv 모양 가운데 8개가 달랐다. 하지만 single 목록은 32 × 32 GEMM과 큰 buffer에서 찾은 값이라, 16 × 16 GEMM에 buffer가 작은 g2b에서 가장 빠르다는 보장이 없다.

**어떻게:**
1. 실행할 때 schedule을 바꾸는 `EVTA_SCHED`로 먼저 견줬다(copy당 100장, 번갈아 3번).
2. g2b에서 4개를 같이 돌리며 23개 모양을 다시 찾았다(`sched_search.py`, [evta_sched_search.md](evta_sched_search.md) §6).
3. 찾은 값을 `VTASchedules.h` 끝의 multi 목록에 넣었다. model-compiler `-vta-sched-multi`일 때만 single 목록보다 먼저 쓴다. `gen_multi4_bundles.sh`가 이 옵션을 넘긴다.

| schedule (`EVTA_SCHED`) | Resnet50Tv<br>fps |
|---|---|
| 11-26 bundle | 82.1 / 82.2 / 82.2 |
| single 목록 | 82.9 / 82.9 / 83.1 |
| g2b에서 찾음 | 83.8 / 83.6 / 83.4 |

**바뀐 모양(multi 목록):**

| 모양<br>H, W, C → KN, K, s | 11-26 bundle | multi 목록 | 탐색<br>ms |
|---|---|---|---|
| 56, 56, 64 → 256, 1, 1 | 2, 8, 56 | 2, 4, 28 | 4.92 → 4.56 |
| 56, 56, 256 → 512, 1, 2 | 2, 2, 28 | 2, 4, 28 | 1.68 → 1.52 |
| 56, 56, 256 → 128, 1, 1 | 2, 8, 56 | 2, 8, 28 | 1.10 → 0.99 |
| 28, 28, 512 → 256, 1, 1 | 2, 14, 28 | 2, 14, 7 | 1.06 → 0.95 |
| 28, 28, 128 → 128, 3, 1 | 2, 14, 28 | 2, 28, 28 | 2.97 → 2.89 |
| 28, 28, 128 → 512, 1, 1 | 2, 7, 28 | 2, 28, 7 | 3.26 → 3.21 |
| 56, 56, 64 → 64, 3, 1 | 2, 8, 56 | 2, 7, 28 | 3.10 → 3.05 |
| conv0 pack 115, 112, 48 → 64, 4, 1 | 2, 16, 16 | 1, 8, 28 | 2.78 → 2.70 |

- 열의 schedule은 (가상 thread 수, tile 높이, tile 폭)이다. 탐색 ms는 copy 넷의 conv 문장 시간 중앙값이다.
- conv0는 1,16,28이 조금 더 빨랐다(2.69 ms). 하지만 입력 tile이 multi inp SRAM의 반(1024 entry)을 넘어 컴파일러가 conv0 pack을 쓰지 않고 느린 zero-fill conv로 간다(`getConv0Pack`). 그래서 같은 빠르기의 1,8,28을 넣었다.

**결과(다시 만든 bundle `_pcsysS` 대 11-26 bundle `_pcsysO`, copy당 100장, copy들이 각자 돎, 번갈아 3번):**

| 모델 | 11-26 bundle<br>fps | 새 bundle<br>fps | 차이<br>% | GOPS |
|---|---|---|---|---|
| **Resnet50Tv** | 81.8 / 82.3 / 81.6 | **83.6 / 83.3 / 83.3** | **+1.8** | **682** |
| Resnet50(Caffe2) | 80.9 / 80.9 / 81.0 | 82.5 / 82.6 / 82.6 | +2.0 | 675 |

- **검증:** 세 모델 모두 bundle에서 바뀐 것은 conv 호출의 schedule 숫자뿐이고 weights는 byte 단위로 같다. copy 0의 SAVTA conv dump(`EVTA_DUMP_CONV`)가 11-26 bundle과 같다(Resnet50Tv 106개, Resnet50 106개, differ 0). 분류 결과와 틀린 장 0도 같다.
- Resnet18도 3×3 56×56×64 모양이 같아 함께 바뀌었다(dump 40개 같음, 218.0 → 220.3 fps, +1.1 %).
- **찾은 결함:** `gen_multi4_bundles.sh`의 Caffe2 Resnet50 줄이 한 장 profile에 `-vta-round-shift` 없이 남아 있었다. 11-26 bundle은 손으로 single과 같게 만든 것이었다. single과 같게(200장 profile, `-vta-round-shift`) 고쳤다.
- **남은 것:** 속도 목표(84.0 fps)까지 copy당 약 0.3 ms(0.6 %)다.

### 6.4 multi4에 ALU rq 결과를 acc에도 (12-10, [evta_alu_rqacc.md](evta_alu_rqacc.md))

§5.8과 같은 하드웨어 변경을 multi4 g2b에 넣었다(`RQACC=1`, 나머지 옵션은 g2b와 같음).

**빌드:**
- 처음 빌드(g2bq)는 Y219 행을 지나는 net이 51개(g2b 30개)였다. RapidWright 우회 뒤 41 sink가 남아 판을 쓸 수 없었다.
- 같은 합성 결과에서 배치 지시어만 바꿔 여러 갈래를 돌렸다. `ExtraTimingOpt`(g2bqt)가 배선 뒤 SAVTA −0.152 ns(`store_3` 제어 레지스터 응답이 행을 넘는 경로 2곳)였다.
- 배선 뒤 phys_opt로 세 클럭을 맞췄다. 그때 행으로 들어간 HP net 5개는 RapidWright로 다시 옮겼다.
- 그 우회 때문에 HP 클럭만 333 → 281.7 MHz로 낮췄다(g2b는 313 MHz). 이 판(hp282)으로 먼저 목표를 넘었다.
- 같은 합성 결과로 배치 지시어를 바꾼 다른 갈래를 끝까지 돌렸다. `AltSpreadLogic_high`(g2bqh)가 RapidWright 뒤 남은 sink 0, 클럭을 하나도 낮추지 않고 맞았다. SAVTA +0.004, GEMM +0.030, HP(333 MHz) +0.012 ns였다. 이 판(hp333)이 multi4 기본이다.
- 두 판 모두 Y219 검사와 `stuckchk.py`가 0이다.

**결과**(copy들이 각자 돎, Resnet 계열 copy당 100장, 나머지 25장, 세 판을 번갈아 3번):

| 모델 | g2b<br>HP 313<br>fps | `_rqa`<br>HP 282<br>fps | **`_rqa`**<br>**HP 333**<br>**fps** | g2b 대비<br>% |
|---|---|---|---|---|
| **Resnet50Tv** | 83.4 | 84.8 | **86.4** | **+3.5** |
| Resnet50(Caffe2) | 82.6 | 84.0 | 85.7 | +3.7 |
| Resnet18 | 220.3 | 222.3 | 224.0 | +1.7 |
| VGG16 CIFAR-10 | 652.5 | 637.4 | 665.4 | +2.0 |

- copy 0의 SAVTA conv dump(7개 모델 635개)가 g2b와 같고, 4개 copy 모두 틀린 장이 0이다.
- HP 282 판은 자르기를 뺀 상한(+3.2 %)보다 작았다. HP 클럭을 10 % 낮춘 몫이었다(전송이 많은 VGG16은 느려졌다). HP 333 판은 상한에 닿는다.

**클럭 올리기(350 / 525):** multi4 GEMM 클럭은 g2a / g2b부터 495 MHz에 머물렀다(g2a의 550 목표는 −0.277 ns). HP 333 판의 배치 / 배선을 그대로 두고 MMCM만 바꿔 다시 쟀다(`retarget.tcl`: DIV 1, MULT 10.5, SAVTA 분주 3.0, GEMM 분주 2; 2clka max delay도 새 GEMM 주기로). GEMM −0.033 ns가 배선 뒤 phys_opt 한 번으로 0.000이 됐다. Y219 검사와 `stuckchk.py` 0. 같은 방법으로 344 / 537.5(−0.027)와 338.5 / 550(−0.070)은 못 맞췄다.

| 모델 | 360 / 495<br>fps | **350 / 525**<br>**fps** | 차이<br>% |
|---|---|---|---|
| **Resnet50Tv** | 86.2 | **89.2** | **+3.5** |
| Resnet50(Caffe2) | 85.4 | 88.3 | +3.4 |
| Resnet18 | 223.9 | 234.7 | +4.8 |
| VGG16 CIFAR-10 | 663.0 | 668.8 | +0.9 |

- 번갈아 3번. conv dump(635개)가 g2b와 같다. SAVTA 클럭이 3 % 낮아도 GEMM이 copy 시간의 3 / 4이라 그대로 빨라진다. 이 판이 multi4 기본이다.
- **550 MHz 시도(모두 실패):** `FREQ=340 GFREQ=550`으로 다시 빌드(`m4_build.sh g5`; HLS 목표 클럭은 `FREQ`와 상관없어 HLS IP는 그대로)하고, 같은 opt dcp로 여섯 갈래를 동시에 돌렸다(SAVTA 340.0 / GEMM 552.4 MHz).

| 갈래 | 방식 | GEMM WNS | Y219 |
|---|---|---|---|
| g5i | incremental, 참조 `routed_mg2bqh.dcp`(일치 기준 통과, 실제로 incremental) | −0.119 ns | 통과 |
| g5r | incremental, 참조 `rs_mg2bqh.dcp` | – | 참조 dcp의 WNS가 −9999(RapidWright가 쓴 dcp)라 일반 흐름 → g5n과 같아 멈춤 |
| g5e | Explore | −0.070 ns | 실패(고장 셀 8) |
| g5t | ExtraTimingOpt | −0.190 ns | 실패(고장 셀 16) |
| g5 | AltSpreadLogic_high | 최종 −2.289 ns | – |
| g5n | ExtraNetDelay_high | 배선 직후 −0.045, RapidWright 뒤 −1.857 ns | 실패(고장 셀 37, 행 PIP 61) |

- g5i를 맞추려면 GEMM을 약 518 MHz로 낮춰야 해 350 / 525보다 못하다. multi4 GEMM 클럭은 525 MHz에서 멈춘다.


## 7. DPU S와 견주기 (목표 2: 속도)

| 구성 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | 1장<br>ms | fps | GOPS | 가동률<br>% | top-1 float → int8<br>% (%p) | DPU S 대비<br>fps % |
|---|---|---|---|---|---|---|---|---|---|
| DPU S<br>(B4096 1개, 1 thread) | 2,048 | 281 / 562 | 1,151 | 12.5 | 79.9 | 654 | 57 | 76.1 → 76.0<br>(−0.1) | 100 |
| SAVTA 1개<br>2b `_rqa`(12-10) | 2,048 | 398.1 / 572.3 | 1,172.0 | 19.70 | 50.8 | 415 | 35 | 75.54 → 75.50<br>(K2 → 2b, val 10,000장) | 64 |
| SAVTA 1개<br>`_bf` + 겹치기(12-12) | 2,048 | 392.5 / 564.3 | 1,155.7 | 11.10 | 90.1 | 737 | 64 | 75.54 → 75.50<br>(같음) | 113 |
| SAVTA 1개<br>`_sp` STORE pool(12-13) | 2,048 | 403.1 / 579.4 | 1,186.6 | 10.45 | 95.7 | 783 | 66 | 75.54 → 75.50<br>(같음) | 120 |
| SAVTA 1개<br>`_sp` + 쓰기 QoS 0(12-15) | 2,048 | 403.1 / 579.4 | 1,186.6 | 10.32 | 96.9 | 793 | 67 | 75.54 → 75.50<br>(같음) | 121 |
| SAVTA 1개<br>`_sp` + run 끝 STORE 겹침(12-15) | 2,048 | 403.1 / 579.4 | 1,186.6 | 10.09 | 99.1 | 811 | 68 | 75.54 → 75.50<br>(같음) | 124 |
| SAVTA 1개<br>`_sp` + conv0 입력 미리 묶기,<br>fc 짝 step(12-15) | 2,048 | 403.1 / 579.4 | 1,186.6 | 9.84 | 101.6 | 832 | 70 | 75.54 → 75.50<br>(같음) | 127 |
| **SAVTA 1개**<br>**`_st03j` STORE를 load의 두 포트로**<br>**(12-16, HP 포트 2개)** | 2,048 | 403.1 / 579.4 | 1,186.6 | **9.73** | **102.8** | **841** | **71** | 75.54 → 75.50<br>(같음) | **129** |
| SAVTA 1개<br>`_cr_fr` 자원을 DPU 아래로<br>(12-19, LUT 47,731, BRAM 225.5) | 2,048 | 403.1 / 579.4 | 1,186.6 | 9.82 | 101.9 | 833 | 70 | 75.54 → 75.50<br>(같음) | 127 |
| **SAVTA 1개(지금 기본)**<br>**`_cr_fr` + conv schedule 다시 찾기**<br>**(12-26, 자원 그대로)** | 2,048 | 403.1 / 579.4 | 1,186.6 | **9.65** | **103.6** | **847** | **71** | 75.54 → 75.50<br>(같음) | **130** |
| **SAVTA 4개**<br>**g2b `_rqa` 350 / 525** | 4 × 512 | 350.0 / 525.0 | 1,075.1 | 44.84 | **89.2** | **729** | **68** | 76.15 → 75.29<br>(−0.86) | **112** |
| **목표** | | | | 47.62 | **84.0** | **687** | | | **105** |

- **열:** DPU 수치는 AMD Model Zoo 3.0 표(`pt_resnet50_imagenet_224_224_8.2G`, ZCU102 `3* DPUCZDX8G B4096 @ 281MHz`의 Single Thread)다. DPU의 1장 ms는 1000 / 79.92다. GOPS는 DPU와 우리 모두 bundle의 8.178 GOP로 셈했다(AMD 표는 8.2 GOP로 655.3 GOPS). SAVTA 4개의 1장 ms는 copy 하나의 시간(4 × 1000 / fps)이다. SAVTA 4개 peak = 4 × 256 MAC × 2 × GEMM 클럭(525.0 MHz).
- **top-1:** ImageNet val. SAVTA 1개 2b 줄은 weight −128을 자른 판이라 val 앞 10,000장에서 자르지 않은 K2 판과 견준 값이다. 그 10,000장의 float는 재지 않았다.
- **입력:** SAVTA 줄은 미리 만든 int8 입력의 값이다(지금은 `INPUT_UINT8=0`으로 잰다). 지금 기본 줄을 DPU와 같은 범위(uint8 입력, 12-17부터 기본)로 재면 9.67 ms, 103.4 fps, 846 GOPS, 가동률 71 %, DPU S의 129 %(그 윗줄 `_cr_fr`은 9.97 ms, 100.3 fps, 820 GOPS, 125 %, `_st03j` 줄은 9.88 ms, 101.2 fps, 828 GOPS, 127 %)다([evta_dpu_compare.md](evta_dpu_compare.md) §6.13).
- **목표 줄:** DPU S 653.6 GOPS × 1.05 = 686.3 → 687 GOPS. 8.178 GOP로 84.0 fps, copy 하나 4,000 / 84.0 = 47.62 ms다. SAVTA 4개는 44.84 ms로 2.78 ms 앞서고, SAVTA 1개는 1장 11.90 ms 대 9.67 ms(`_cr_fr`, uint8 입력)로 2.23 ms 앞선다.
- **SAVTA 1개 12-12 줄:** 1장 ms는 `THROUGHPUT 1`이다(장끼리 겹치지 않아 1장 지연과 같음, 목표 표의 열 설명). peak = 1,024 MAC × 2 × 564.3 MHz. SAVTA 1개만으로 목표 2(84.0 fps, 687 GOPS)도 넘는다. multi4에는 12-11 이후의 하드웨어(`_sr`, `_opg`, `_bf`)가 아직 없다.

**읽을 것**
- **같은 MAC 수의 처리량은 우리가 11.6 % 많다(GOPS, fps 모두 111.6 %).** 가동률도 우리가 높다(68 대 57 %). 밖 클럭은 우리가 높고(350 대 281 MHz), GEMM 클럭은 DPU가 높다(525 대 562 MHz).
- **같은 MAC 수의 1장 지연은 DPU S가 1.6배 빠르다.** SAVTA 1개 2b는 GEMM 밖의 시간(전송, 명령)이 커서 가동률이 35 %다(§5.7).
- **목표 2를 이뤘다.** 더 줄일 후보는 §8에 있다.

## 8. 남은 것: 더 줄일 후보

| 후보 | 내용 | 예상 | 비고 |
|---|---|---|---|
| ~~multi4 실행 파일을 지금 vtalib으로, copy들이 각자 돌기~~ | 12-09에 했다(§6.2): 79.9 → 81.6 fps | +2.1 % | 끝남 |
| ~~multi4 bundle을 g2b에서 찾은 schedule로~~ | 12-09에 했다(§6.3): 81.9 → 83.4 fps | +1.8 % | 끝남 |
| ~~schedule 두 번째 탐색~~ | 12-10: 새 bundle에서 다시 찾았다. conv 문장 합 46.61 → 46.49 ms(0.26 %)로 잡음 안이라 넣지 않았다 | 수렴 | 끝남 |
| ~~residual conv의 ALU 단계~~ | 12-10: ALU `rq_acc`로 conv requantize 3단계 → 1단계(§5.8, §6.4): 83.4 → 86.4 fps | +3.5 % | 끝남 |
| ~~multi4 `_rqa`의 HP 클럭~~ | 12-10: 배치를 여러 갈래로 돌려 HP 333 MHz 판(§6.4): 84.8 → 86.4 fps | +1.9 % | 끝남 |
| 4개 동시 경쟁 줄이기 | g2b에서 혼자 46.6, 4개 각자 49.0 ms(§6.2). HP1 + HP2 쌍이 가장 느리다. HP 포트 / QoS / outstanding, DRAM byte(1장 74 MB) 줄이기 | 경쟁분 2.4 ms 가운데 일부 | 재 봤음 |
| 다음 그림의 CPU 일을 이번 그림의 SAVTA와 겹치기 | copy마다 1장에 CPU 일(호출마다 bundle, ReplayBegin, 시작)이 약 1.1 ms 있다 | 최대 약 −2 % | runtime |
| **multi4에 O2만(16 × 32, DSP 패킹)** | 16 × 16 배열의 DSP 하나에 weight 둘을 넣어 출력 블록 짝을 한 step에. DSP는 지금과 같은 수라 multi4에 들어갈 수 있다. 0단계 추정으로 Resnet50Tv SAVTA run 합 −39 %(16 × 32) | 처리량 +10–20 %<br>(추정, 밖 시간 때문에 GEMM 몫보다 작음) | 하드웨어 빌드.<br>MAC이 DPU S의 2배가 된다.<br>weight −127 |
| ~~SAVTA 1개 2b의 GEMM 밖 줄이기~~ | 12-11 ~ 12: 19.70(1장) / 17.21(처리량) → 11.10 ms(§5.10–5.19) | DPU S를 넘음 | 끝남 |
| ~~conv0 pool을 STORE에서~~ | 12-13 §5.22: 같은 판에서 Resnet50Tv −0.51 ms, incremental 배치로 403 / 580 MHz: 11.11 → 10.45 ms | −5.9 % | 끝남 |
| ~~conv0 탭에 입력 4줄~~ | 12-15 §5.29: 0인 탭 건너뛰기(8 → 7 step) −0.05 ms는 넣음. 입력 4줄(`-vta-conv0-rows=4`)은 만들어 쟀으나 입력 LOAD 1.5배, CPU 묶기 3배라 더 느림(9.93 → 10.64 ms) | −0.05 ms | 끝남(옵션은 기본 끔) |
| conv0의 입력 LOAD를 GEMM과 겹치기 | §5.29: 지금은 겹치지 않음(run 133 µs = LOAD 27 + GEMM 92). 겹치면 run 121 µs, 입력 4줄과 같이 쓰면 97 µs | −0.05 ms,<br>입력 4줄과 −0.15 ms | vtalib `conv_kernel`(KH > 1 weight 자리 번갈아), CPU 묶기 |
| ~~conv0 첫 run / run 경계~~ | 12-15 §5.28: 다음 장의 conv0 입력을 앞 장의 끝과 겹쳐 미리 묶음. Resnet50Tv −0.11 ms, MobileNetV2Tf −0.22 ms | −1.1 % | 끝남(vtalib, 자원 0) |
| ~~STORE를 포트 둘로~~ | 12-15 §5.26: lane 둘(`_s2`). 같은 클럭에서 Resnet50Tv −1.8 %, MobileNetV2Tf −4.4 %. 클럭이 378 / 544 MHz까지만 맞아 `_sp`(403 / 580)보다 Resnet50Tv가 2.2 % 느리다. LUT +8.8k | 클럭이 맞으면 −0.19 ms | 기본 판으로 쓰지 않음(자원 대비 이득이 작음) |
| ~~run 끝 STORE와 다음 run 겹치기~~ | 12-15 §5.27: 다음 run의 thread 0 weight / bias LOAD와 reset을 앞 run의 마지막 STORE와 겹침. Resnet50Tv 10.32 → 10.09 ms | −2.2 % | 끝남(vtalib, 자원 0) |
| ~~STORE를 load의 포트로, 클럭 올리기~~ | 12-16 §5.33–5.35: store가 load의 SmartConnect 입력을 같이 씀(`_st03j`). HP 포트 3 → 2, LUT −596, Resnet50Tv 9.78 → 9.73 ms. GEMM 클럭은 585 MHz가 한계, SAVTA 클럭은 4 % 낮춰도 +0.4 % | −0.5 % | 끝남(기본 판) |
| ~~자원을 DPU B4096 아래로~~ | 12-18 ~ 19 §5.37–5.39: weight 버퍼 절반, 얇은 연결, compute와 fetch를 RTL로. LUT 69,694 → 47,731, BRAM 303 → 225.5, 클럭 그대로 | Resnet50Tv +0.9 %<br>(9.88 → 9.97 ms) | 끝남(LUT, BRAM).<br>DSP 593개는 DPU보다 31개 많음 |
| ALU의 곱셈기 줄이기 | DSP 31개 차이의 후보(lane마다 DSP 2개, 32개). 즉시값의 폭을 vtalib이 내는 범위로 줄이거나 lane들이 나눠 쓰기 | DSP −16 ~ −32 | **하드웨어**(`alu_lane.v`), avgpool의 시간 확인 |
| 입력 LOAD를 쓰기 줄 둘로 | §5.24: 입력 LOAD가 쓰기 줄 하나(6.45 GB/s)에 묶임. 입력 LOAD를 없애면 −0.59 ms | −0.2 ms쯤(추정) | **하드웨어**(`load_dma.v`) |
| ~~1×1 weight를 더 빨리~~ | 12-16 §5.32: weight LOAD는 512 B 줄로도 9.7–10.2 GB/s(포트 둘의 한계). layer4 conv1은 load 모듈 혼자서 177 µs(token 대기 0) | – | 후보에서 뺌 |
| layer4 conv1의 LOAD | §5.32: weight를 단계 순서대로 한 벌 더(vtalib), 작은 입력 LOAD를 포트 둘로, 입력과 weight를 동시에(`load_dma.v`) | 합쳐 −0.1 ms 안팎 | vtalib / **하드웨어** |
| ~~fc weight 2 MB~~ | 12-15 §5.30: 느린 몫의 일부는 weight LOAD가 아니라 step마다 weight를 새로 싣는 시간이었다. 짝 step으로 step 수 1 / 4, run 311 → 221 µs | −0.09 ms | 끝남(vtalib, 자원 0).<br>남은 221 µs는 weight LOAD |
| 3×3에 Winograd | conv2 GEMM 3.28 ms, 곱셈 2.25배 줄일 수 있으나 변환한 weight / 입력이 int8을 넘음(약 10 bit) | 최대 −1.5 ms | 큰 하드웨어 일, 정확도 검토 |
| ~~두 장 묶음~~ | §5.20: 처리량 약 −9 % | 1장 지연이 늘어 안 함 | 결정(12-13) |
| multi4에 12-11 이후 하드웨어 | `_sr`, `_opg`, `_bf`와 vtalib 겹치기를 SAVTA 4개 판에 | multi4 처리량 | BRAM: single 크기 3개는 안 들어감(§5.17 out 2배 = 303 / 899), multi 크기면 됨 |
| 한 장을 SAVTA 4개로 | 층마다 출력 채널을 나눔 | 1장 지연 | runtime |

- 예상 열은 후보마다 단위가 달라 칸에 단위를 적었다.
- **MAC을 늘리는 길:** multi4 O2(16 × 32)는 DSP를 늘리지 않고 MAC을 2배로 한다. 같은 MAC 비교는 아니게 된다.

## 9. 작업 중 발견하고 고친 결함

| 결함 | 증상 | 고친 곳 |
|---|---|---|
| CPU `relu`가 `v *= 2`로 scale을 맞춤 | 64 이상이 음수로 넘어감 | generic `relu`, 127에서 자름 (§3.1) |
| bias entry가 thread 1의 acc를 덮음 | VGG16 conv0 오답(HLS, 시뮬레이터) | 두 vtalib `conv_kernel` (§3.4) |
| multi buffer에서 마지막 thread의 bias가 acc 밖 | systolic multi4 오답 | systolic `conv_kernel` (§6.1) |
| multi main의 PNG 읽기 RGB 순서 | multi4 copy 분류가 다름 | `MODEL_PNG_REVERSE` (§6.1) |
| multi4 copy가 다른 모델로 만들어짐 | `MultiEVTAResnet50Test` = torchvision 모델 | bundle 다시 만듦 (§6.1) |
| 첫 conv bias에 반올림 항이 빠짐 | ImageNetV2 44.66 % | `VTASave.cpp`, [evta_calib_images.md](evta_calib_images.md) |
| replay가 다른 conv의 기록을 쓸 때 weight clip을 건너뜀 | 2b(소프트웨어 clip) 한 채널 오답 | 하드웨어 clip(`_o2pkh`), [evta_gemm_32x32.md](evta_gemm_32x32.md) §4 |
| O2 첫 vtalib: bias 재사용 꺼짐, stride 2 LOAD, 홀수 커널 GEMM 둘 | O2가 오히려 느림 | vtalib (f, f + nP) 짝, [evta_gemm_32x32.md](evta_gemm_32x32.md) §4 |

## 10. 재현과 단계별로 끄는 방법

```bash
cd vtabundles_xcmpl
# 처리량(이 문서의 1장 ms): 기본 bitstream = _cr_fr, PC에서 cross build한 실행 파일(build_pcsys), uint8 입력, 30회
sudo sh -c "hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest"; grep THROUGHPUT hw/Resnet50TvTest/pcsys.log | tail -1                     # 9.67 ms
sudo sh -c "env INPUT_UINT8=0 hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest"; grep THROUGHPUT hw/Resnet50TvTest/pcsys.log | tail -1   # int8 입력 9.65 ms
# 다른 판에서: BIN=<bitstream> (판 이름은 evta_hw_versions.md)
sudo sh -c "env BIN=vtahw_zcu102_..._wc512_tcf_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest"
# 두 판을 번갈아, 15개 모델의 시간과 conv dump md5
sudo hwtest/bit_compare.sh <새 .bin> <기준 .bin> 30
# 문장별 시간 / EVTA 호출별 시간 (보드에서 빌드한 build_systimed / build_sysprof)
sudo /bin/sh -c "hw/script/run_prof.sh -s _systimed -r Resnet50TvTest Resnet50Test"   # 1장, 1코어, single SYS_BIN
sudo /bin/sh -c "hw/script/run_prof.sh -s _sysprof -r Resnet50TvTest"                 # EVTA 호출별
sudo /bin/sh -c "hw_multievtax4/script/run_prof.sh -s _sysprof -n 25 -l -r MultiEVTAResnet50TvTest"
```

- 끄는 방법은 세 종류다. `-vta-*`는 번들 생성(`model-compiler`) 옵션이라 번들을 다시 만들어야 한다. `EVTA_*`는 실행할 때 주는 환경변수다(`sudo /bin/sh -c "EVTA_X=0 hw/script/run_prof.sh ..."`). 하드웨어 단계는 `BIN=<비트스트림>`이다. 자세한 절차는 [resnet18_optimization.md](resnet18_optimization.md) §9.2–§9.5에 있다.

| 단계 | 끄는 방법 | 종류 |
|---|---|---|
| res2_0 residual (§3.1) | `-vta-fuse-residual=false` | 번들 |
| schedule (§3.2, §4, §5.2) | `EVTA_SCHED='<모양>:<vt>,<tileH>,<tileW>'` | 실행 |
| fc SAVTA (§3.3) | `-vta-evta-fc=false` | 번들 |
| conv0 입력 겹침 (§3.5) | `EVTA_INPUT_STREAM=0` | 실행 |
| DMA 묶기 (§3.6) | `EVTA_CONV_BURST=0` | 실행 |
| avgpool SAVTA (§4) | `-vta-evta-avgpool=false` | 번들 |
| LOAD 앞당기기 (§4) | `EVTA_LOAD_AHEAD=0` | 실행 |
| 1×1 weight 한 LOAD (§4) | `EVTA_WGT_FIT=0` | 실행 |
| uop LOAD 합치기 (§5.1) | `EVTA_UOP_MERGE=0` | 실행 |
| bias 재사용 (§5.2) | `EVTA_BIAS_KEEP=0` | 실행 |
| K2 짝 (§5.3) | `EVTA_K2=0` | 실행 |
| O2 짝 (§5.4) | `EVTA_O2=0` | 실행 |
| 두 반쪽 명령 하나, 커널 수 2배 (§5.5) | `EVTA_O2_MERGE=0`, `EVTA_O2_NF2=0` | 실행 |
| reset uop 하나 (§5.6) | `EVTA_O2_RESET=0` | 실행 |
| HP 포트 QoS (§6.1) | `EVTA_AFI_QOS=7,7,7,7`(모두 같게) | 실행 |
| copy들이 각자 돎 (§6.2) | `MULTI_FREE=0`(추론마다 barrier) | 실행 |
| multi schedule (§6.3) | `SCHED_MULTI=0 gen_multi4_bundles.sh`(model-compiler `-vta-sched-multi` 없이) | 번들 |
| ALU rq 결과를 acc에도 (§5.8, §6.4) | `EVTA_RQ_ACC=0`(`_rqa` 판에서 SHR / MAX / MIN으로), 또는 `_rqa`가 아닌 판 | 실행 / 비트스트림 |
| 하드웨어 판 (§5, §6) | `BIN=<비트스트림>` | 비트스트림 |

- 판 이름과 보드 경로: [evta_hw_versions.md](evta_hw_versions.md). SAVTA 4개 측정 스크립트 `m4perf.sh`는 PC의 `build/g2clk/`에 있다(git에 없음).

## 11. 결과

**Resnet50의 두 결과.** DPU S(B4096 1개)와 같은 MAC 수인 SAVTA 1개, 지금의 기본 판 `_cr_fr`(§5.39)로 적는다. LUT와 BRAM이 DPU B4096보다 적고, SAVTA 4개보다 빠르다.
- **자원: LUT 47,731개(DPU의 89 %), BRAM 225.5개(88 %), DSP 593개(106 %).** 가장 빠른 판 `_st03j`(69,694 / 303 / 605)에서 weight 버퍼 절반(§5.37), 얇은 연결(§5.38), RTL compute와 fetch(§5.39)로 줄였다. 그 값으로 Resnet50Tv 1장이 9.88 → 9.97 ms(+0.9 %)였고, 그 뒤 conv schedule을 다시 찾아 9.67 ms가 됐다(12-26, [savta_performance_analysis.md](savta_performance_analysis.md) §6).
- **가장 빠른 판 `_st03j`(§5.34):** 그 전의 schedule로 ResNet50 / 101 / 152가 9.88 / 18.63 / 26.17 ms(DPU S의 127 / 114 / 119 %)였다. 새 schedule로는 재지 않았다. 파일과 tag(`hw-single-best-st03j-261217`)를 그대로 둔다.
- **호환 모델: 4개.** Resnet18, Resnet50Tv, ResNet101(TF-slim), ResNet152(TF-slim)다. DPU S가 600 GOPS를 넘는 Model Zoo 모델 52개 가운데 ResNet50(torchvision `IMAGENET1K_V1`), ResNet101, ResNet152(TF-slim) 세 개를 같은 float 모델로 SAVTA에서 돌린다. Resnet18은 표에 같은 모델이 없다.
- **속도: 세 모델 모두 DPU S의 105 %를 넘는다.** ResNet50 **129 %**(103.4 fps), ResNet101 **115 %**(54.3 fps), ResNet152 **120 %**(38.5 fps)다. 아래는 ResNet50의 값이다.
- **세 성능 항목(연산 속도, 처리량, 1장 지연) × 세 모델:** 아홉 칸 모두 DPU S보다 5 % 넘게 좋다. 20 % 수준은 ResNet50이 세 항목 모두 넘고(129.4 %, 지연 22.7 % 짧음), ResNet152는 연산 속도와 처리량만 막 넘으며(120.3 %, 지연 16.8 % 짧음), ResNet101(115.3 %)은 못 미친다. 지연은 DPU S 12.51 / 21.24 / 31.24 ms 대 우리 9.67 / 18.40 / 25.99 ms다. 표와 읽는 법은 맨 위 "세 성능 항목으로 본 세 모델"에 있다.
- **ResNet50:** SAVTA 1개가 **103.4 fps(846 GOPS)**다. 목표는 DPU S(79.92 fps, 653.6 GOPS)의 105 %인 84.0 fps(687 GOPS)이고, 지금은 DPU S의 **129 %**다. MAC 수는 2,048로 같다. 1장 지연도 9.67 대 12.51 ms로 23 % 짧다. 비교의 시작(632 ms, 12.9 GOPS)의 65배다.

**세 성능 항목 × 세 모델, 호환 모델(SAVTA 1개 `_cr_fr` 대 DPU S).** 둘 다 클럭당 MAC 2,048이고, 클럭(밖 / GEMM)은 DPU S 281 / 562, SAVTA 403.1 / 579.4 MHz다. uint8 입력, 30회 처리량이다.

<table>
<tr><th>항목</th><th>모델</th><th>DPU S<br>(B4096 1개)</th><th>SAVTA 1개<br>(<code>_cr_fr</code>)</th><th>DPU S 대비<br>(%)</th><th>정확도<br>top-1 float → int8 (%)</th><th>자원<br>SAVTA / DPU (%)</th></tr>
<tr><td rowspan="3" align="center">연산 속도<br>(GOPS)</td><td>ResNet50</td><td>653.6</td><td><b>846</b></td><td><b>129.4<br>(목표 5 % 이상 향상: 달성)</b></td><td>DPU 76.1 → 76.0 (−0.1 %p)<br>SAVTA 76.15 → 75.93 (−0.22 %p)</td><td rowspan="9" align="center">LUT<br>47,731 / 53,540 (89 %)<br><br>BRAM36<br>225.5 / 257 (88 %)<br><br>DSP<br>593 / 562 (106 %)<br><br>(세 모델이 같은 bitstream)</td></tr>
<tr><td>ResNet101</td><td>677.6</td><td><b>781</b></td><td><b>115.3<br>(목표 5 % 이상 향상: 달성)</b></td><td>DPU 76.4 → 75.6 (−0.8 %p)<br>SAVTA 76.45 → 76.16 (−0.29 %p)</td></tr>
<tr><td>ResNet152</td><td>698.2</td><td><b>840</b></td><td><b>120.3<br>(목표 5 % 이상 향상: 달성)</b></td><td>DPU 76.81 → 74.63 (−2.18 %p)<br>SAVTA 76.78 → 76.46 (−0.32 %p)</td></tr>
<tr><td rowspan="3" align="center">처리량<br>(fps)</td><td>ResNet50</td><td>79.92</td><td><b>103.4</b></td><td><b>129.4</b></td><td rowspan="3" align="center">위와 같음</td></tr>
<tr><td>ResNet101</td><td>47.09</td><td><b>54.3</b></td><td><b>115.3</b></td></tr>
<tr><td>ResNet152</td><td>32.01</td><td><b>38.5</b></td><td><b>120.3</b></td></tr>
<tr><td rowspan="3" align="center">1장 지연<br>(ms)</td><td>ResNet50</td><td>12.51</td><td><b>9.67</b></td><td><b>77.3<br>(22.7 % 단축)</b></td><td rowspan="3" align="center">위와 같음</td></tr>
<tr><td>ResNet101</td><td>21.24</td><td><b>18.40</b></td><td><b>86.6<br>(13.4 % 단축)</b></td></tr>
<tr><td>ResNet152</td><td>31.24</td><td><b>25.99</b></td><td><b>83.2<br>(16.8 % 단축)</b></td></tr>
<tr><td align="center">호환 모델<br>(개)</td><td>Resnet18,<br>ResNet50 / 101 / 152</td><td>–<br>(목표 1)</td><td><b>4</b></td><td><b>400</b><br>(목표 대비 달성도)</td><td>–</td><td>–</td></tr>
</table>

- **DPU S 대비 열:** 연산 속도와 처리량은 우리 값 / DPU S 값(100보다 크면 좋음), 지연은 우리 ms / DPU S ms(100보다 작으면 좋음)다. 속도 목표는 연산 속도 하나(DPU S의 105 %)다.
- **DPU S의 지연**은 1,000 / fps로 계산한 값이다. 항목별 해석과 2단계 수준(20 %)은 문서 앞의 "세 성능 항목으로 본 세 모델"에 있다.
- **호환 모델 줄(목표 ①, 1개 이상):** DPU S와의 비가 아니라 목표에 대한 달성도다(4개 / 목표 1개 = 400 %). Resnet18은 AMD 표에 같은 모델이 없어 호환 수에만 든다.
- **자원 열:** 세 모델이 같은 bitstream으로 돌므로 한 칸에 적었다. 배선이 끝난 판의 보고서 값 / DPU B4096 1개(PG338) 값이다.
- **표의 형식:** 칸을 세로로 합치려고 이 표만 HTML로 적었다(markdown 표는 칸을 합치지 못한다). Word 파일은 `utils/md2docx/md2docx.py`가 같은 모양으로 만든다. md 미리보기는 보는 프로그램에 따라 다르게 보일 수 있다.

**그 밖의 줄(ResNet50, 견줄 값들).**

| 줄 | 구성 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>(MHz) | 1장<br>(ms) | fps | GOPS | top-1 float → int8<br>(%) | DPU S 대비<br>(%) |
|---|---|---|---|---|---|---|---|---|
| 비교의 시작 | EVTA 1개, 맨 처음 판<br>+ 첫 conv를 EVTA로,<br>ETRI 원본 EVTA(§2.0) | 256 | – | 632 | 1.58 | 12.9 | 안 잼 | 2.0 |
| 가장 빠른 판 | SAVTA 1개(`_st03j`)<br>(LUT 69,694, BRAM 303) | 2,048 | 403.1 / 579.4 | 9.88 | 101.2 | 828 | 76.15 → 75.29 | 127 |
| SAVTA 4개 | multi4 g2b `_rqa`,<br>int8 입력(12-10) | 4 × 512 | 350.0 / 525.0 | 44.84 | 89.2 | 729 | 76.15 → 75.29 | 111.6 |
| Resnet18<br>(호환만) | SAVTA 1개(`_cr_fr`),<br>MXNet Resnet18 | 2,048 | 403.1 / 579.4 | 4.08 | 245.4 | – | – | DPU 표에<br>없음 |

- **ResNet101 / 152 줄:** 모델은 12-17에 처음 돌렸고([evta_model_zoo.md](evta_model_zoo.md)), 표의 값은 12-19에 `_cr_fr`에서 다시 쟀다. GOPS는 우리 bundle이 센 14.389 / 21.813 GOP로 센 것이다(DPU S 677.6 / 698.2 GOPS). 정확도는 12-21에 쟀다: ResNet101 76.45 → 76.16 %, ResNet152 76.78 → 76.46 %(AdaRound [evta_accuracy.md](evta_accuracy.md) §11, 그 전 75.02 / 75.01 %; 반올림 보정 [evta_accuracy.md](evta_accuracy.md) §9; 그 전 74.19 / 74.35 %; calibration을 고친 bundle, 속도도 그 bundle로 12-20에 다시 잼: 26.31 ms, [evta_model_zoo.md](evta_model_zoo.md) §6).
- **SAVTA 1개 ResNet50 줄:** Resnet50Tv(torchvision ResNet50)다. DPU의 벤치마크와 같은 범위(uint8 화소 입력 → int8 변환부터 softmax까지)로 잰 값이다([evta_dpu_compare.md](evta_dpu_compare.md) §6.13). 미리 만든 int8 입력으로는 9.73 ms(102.8 fps, 841 GOPS, DPU S의 129 %)다. 자원은 LUT 69,694 / BRAM36 303 / DSP 605로 DPU B4096 1개의 130 / 118 / 108 %다(맨 앞 "목표와 지금 결과").
- **SAVTA 4개 줄:** 12-10의 값이다. 두 목표를 이뤘지만 SAVTA 1개가 더 빠르다. multi4에는 `_rqa` 뒤의 하드웨어(§5.10–5.34)가 없다.
- **열:** 클럭당 MAC = 밖(데이터) 클럭 한 번의 곱셈-덧셈 수. GEMM이 자기 클럭에서 도는 판은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열 MAC × 2로 적었다(실제 비 1.44 / 1.38). SAVTA 4개 줄의 1장 ms는 copy 하나의 시간(4 × 1000 / fps)이다. GOPS = 8.178 GOP × fps(DPU도 같은 8.178 GOP).
- **top-1:** ImageNet val(DPU와 같은 셋)이다. 시작 줄은 그림 1장(281)만 확인했다. 속도를 위한 단계는 모두 SAVTA 출력 byte가 이전과 같았다. 2b의 weight −127만 출력을 바꾼다.
- **가동률:** SAVTA 1개 846 / 1,186.6 GOPS = 71 %, SAVTA 4개 729 / 1,075.1 GOPS = 68 %, DPU S 57 %.
- **SAVTA 1개가 지나온 값(int8 입력):** 2b `_rqa` 19.70 ms(415 GOPS, DPU S의 64 %) → `_bf` 판과 vtalib 겹치기 11.10 ms(737 GOPS, §5.10–5.19) → STORE pool 판 `_sp` 10.45 ms(783 GOPS, §5.22) → vtalib의 겹치기(§5.25–5.31)와 mux판 `_st03j`(§5.34) **9.73 ms(841 GOPS)** → 자원을 줄인 기본 판 `_cr_fr`(§5.37–5.39) 9.82 ms(833 GOPS) → conv schedule을 다시 찾아([savta_performance_analysis.md](savta_performance_analysis.md) §6) **9.65 ms(847 GOPS)**다. 단계별 표는 §7에, 판별 변화와 남은 하드웨어 일은 §5.36에 있다.
- **측정:** SAVTA 1개(`_cr_fr`)는 12-26에 uint8 입력, 30회 처리량으로 쟀다(명령은 아래; `_st03j` 줄은 12-16 ~ 17)(방법은 [evta_dpu_compare.md](evta_dpu_compare.md) §6.13). SAVTA 4개는 12-10 `run_prof.sh -s _pcsysO -n 100`(copy들이 각자 돎), g2b와 번갈아 3번 평균(§6.4). bitstream: SAVTA 1개 `..._2clka9_opg_bf_dma2_w2i_st03j_sr_sp_wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`(가장 빠른 판은 `..._st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`), SAVTA 4개 `..._4evta_sa_amul_dw_rqa_2clka9_dma2_350mhz_g525_bn_hp333_rq.bin`(둘 다 `SYS_BIN`).

**이 표를 다시 내는 명령** (보드, `vtabundles_xcmpl`에서; 값은 로그의 `THROUGHPUT ... (<ms> ms per image per copy)` 줄).

```bash
sudo sh -c "hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest Resnet18Test"
sudo sh -c "hw/script/run_prof.sh -s _pcsysQ8 -n 30 TfResnet101Test TfResnet152Test"      # Q8: 명령 큐 8 MB로 만든 실행 파일
grep -h THROUGHPUT hw/Resnet50TvTest/pcsys.log hw/Resnet18Test/pcsys.log hw/TfResnet101Test/pcsysQ8.log hw/TfResnet152Test/pcsysQ8.log
# 가장 빠른 판 줄: 저장해 둔 실행 파일 set으로
sudo /bin/sh -c "BIN=vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin \
    ./run_exe_set.sh exe_261217_best_st03j -n 100 hw/Resnet50TvTest"
# EVTA 4개 줄
sudo /bin/sh -c "hw_multievtax4/script/run_prof.sh -s _pcsysO -n 100 MultiEVTAResnet50TvTest"     # PC에서 cross build해 보드 hw_multievtax4/MultiEVTAResnet50TvTest/에 둔 multivtaTvResnet50Bundle_pcsysO(12-10)
# 정확도 (ImageNet val 50,000장): docs/evta_accuracy.md, vtabundles_xcmpl/imagenet_eval/
```
