# 논문을 위한 관련 연구 조사 (EVTA, 2026-12-14)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

이 저장소의 EVTA 작업으로 논문을 쓸 수 있는지 판단하려고, 겹칠 수 있는 연구를 찾아 정리했다. 찾은 범위는 다음과 같다.
- 하드웨어: 오픈 NPU 대 상용 IP, DSP 패킹 / 2배 클럭, STORE 쪽 fusion, depthwise 회로
- 소프트웨어: 의존 token으로 겹치기, 런타임 명령 오버헤드, 양자화
- 기타: 고장 난 FPGA 영역 피하기

**조사 방법과 한계.**
- 2026-12-14 웹 검색 11번이다(쿼리는 §5).
- 대부분은 검색 결과의 요약만 봤고, 논문 본문은 읽지 않았다. 표에서 "본문 확인 필요"로 적은 숫자는 논문을 쓰기 전에 원문에서 확인해야 한다.
- 학회 proceedings를 하나씩 훑은 것은 아니다. FPL / FPT / FCCM / FPGA / TRETS의 최근 3년 목록은 §4에서 따로 보기로 한다.

## 0. 결론

| 질문 | 답 |
|---|---|
| 하드웨어 IP를 최적화한 것도 논문이 되나 | 된다. FPGA 가속기 분야는 측정과 함께 보인 개선이 주된 논문 형태다(§1.2, §1.10) |
| 같은 MAC으로 상용 DPU를 넘은 오픈 NPU 논문이 있나 | **찾지 못했다.** 면적으로 환산해 DPU와 비교한 것은 있다(§1.2). 같은 보드, 같은 MAC, 같은 모델로 실측해 넘은 것이 우리 줄기 기여가 될 수 있다 |
| ZCU102에서 VTA를 최적화한 논문이 있나 | **찾지 못했다.** VTA 계열은 원 논문, 독립 컴파일러, 다중 FPGA 이식 정도다(§1.1) |
| STORE DMA에서 residual add / max pool을 하는 구조가 있나 | 같은 것은 찾지 못했다. 가까운 것은 conv 출력 쪽에서 pool하는 줄 버퍼, shortcut fusion(ShortcutFusion) 등이다(§1.4) |
| DSP 2배 클럭, DSP 패킹은 새로운가 | **새롭지 않다.** DPU가 쓰고 분석 논문도 있다(§1.3). 쓴다면 "HLS VTA에 BRAM을 clock crossing으로 넣은 방법"으로 좁혀야 한다 |
| 기록 / 재생 런타임은 새로운가 | 같은 것은 찾지 못했다. 다만 GPU의 graph capture(CUDA Graph) 같은 비슷한 생각이 널리 있어 따로 내세우기보다 기여 하나로 넣는다 |

**쓸 만한 논문 형태:** 오픈 NPU(VTA → EVTA)를 같은 보드 / 같은 MAC에서 상용 IP(DPU B4096)보다 빠르게 만든 하드웨어 / 소프트웨어 공동 설계와 그 단계별 ablation이다.
- 기여는 "각 기법"보다 "어느 단계가 왜 몇 % 줄였는지를 같은 측정법으로 끝까지 따라간 기록"이다.
- 그 안에 STORE 쪽 fusion(새로움 중간), BRAM clock crossing 2배 클럭 GEMM(새로움 약–중간), token 기반 겹치기와 기록 / 재생 런타임(공학적 기여)을 넣는다.

## 1. 갈래별 관련 연구

### 1.1 VTA 계열과 NEST-C

VTA 변형들의 이름과 특징을 따로 조사한 것, 그리고 single IP의 새 이름 후보는 [evta_ip_naming.md](evta_ip_naming.md)에 있다(2026-12-19).

| 논문 | 곳 / 해 | 한 것 | 우리와 |
|---|---|---|---|
| Moreau 외, *A Hardware–Software Blueprint for Flexible Deep Learning Specialization*(VTA) | IEEE Micro 2019<br>(arXiv 1807.04188) | fetch / load / compute / store 네 모듈, 의존 token 큐, TVM 통합. Pynq-Z1 / Ultra96에서 5개 모델 | 우리 EVTA의 원본. 우리는 같은 ISA 틀에서 GEMM / DMA / 런타임을 바꿔 Resnet50 160 → 10.45 ms |
| Chen 외, *TVM*(OSDI 2018) | OSDI 2018<br>(arXiv 1802.04799) | VTA에서 virtual thread로 겹치기: 최대 연산 가동률 70 → 88 % | 우리 token 조정(load-ahead, inp2, ST_PP, out page)은 이 겹치기를 더 깊게 한 것 |
| Faure-Gignoux 외, *Open-source Stand-Alone VTA* | arXiv 2509.19790, 2025 | TVM 없이 쓰는 Python 컴파일러, LeNet-5를 시뮬레이터에서. TVM이 VTA를 deprecate했다고 적음 | 우리와 겹치지 않음. "VTA를 이어 쓸 길"이라는 동기는 같다 |
| *Implementing VTA on Flow-in-Cloud* | ACM 2021 | Ultra96 여러 장의 다중 FPGA에 VTA, ARM 대비 최대 10배 | 겹치지 않음 |
| *A Highly Configurable HW/SW Stack for DNN Inference* | arXiv 2111.15024 | 원 VTA의 제약: 64 bit 메모리 버스, Chisel 판 16 × 16 / batch 1, GEMM II 4, ALU 비파이프라인 | 우리가 고친 부분(RTL DMA, systolic GEMM, ALU II 1)과 같은 문제의식. 본문 확인 필요 |
| Park 외, *NEST-C*(ETRI) | ETRI Journal 46(5), 2024<br>(doi 10.4218/etrij.2024-0139) | Glow 기반 컴파일러, NPU / PIM 대상 | 이 저장소의 바탕. 후속 논문으로 이어 쓰기 좋다 |
| *Compilation and Execution of an Embeddable YOLO-NAS on the VTA* | arXiv 2604.24455, 2026 | VTA에서 YOLO-NAS 실행 | 제목만 봄, 본문 확인 필요 |

### 1.2 상용 DPU와의 비교, ZCU102의 CNN 수치

| 논문 | 곳 / 해 | 한 것 | 우리와 |
|---|---|---|---|
| *Heterogeneous Dual-Core Overlay Processor for Light-Weight CNNs* | arXiv 2110.01103 | ZCU102의 DPUv3(B4096 3개)와 비교. 같은 면적으로 환산해 throughput / DSP가 DPU보다 최대 85 % | DPU와 정면 비교한 가장 가까운 예. **면적 환산**이라 우리(같은 MAC 실측)와 다르다 |
| *A reconfigurable processor for mix-precision CNNs on FPGA*<br>(Chang, Zhang) | 서북공업대 학보 2022<br>(doi 10.1051/jnwpu/20224020344) | 혼합 정밀도(층마다 bit 수가 다른) CNN용 프로세서. ZCU102 ResNet-50 931.8 GOPS, 0.40 GOPS/DSP | DSP 약 2,330개(931.8 ÷ 0.40)로 보드 거의 전부를 쓴 값. 우리 783 GOPS는 DSP 605개(1.29 GOPS/DSP, 3.2배). 아래 설명 참고 |
| *Improving the computational efficiency and flexibility … through loop optimization* | Microelectronics J. 2024 | ZCU102 / ZCU111 ResNet-50 546.98 GOPS | 우리가 위 |
| *Towards High-Performance Flexible FPGA-Based Accelerators for CNN Inference* | ACM 2026<br>(doi 10.1145/3800704) | 오픈 toolflow, "같은 DSP에서 더 빠름", DSP48E2 하나로 두 내적 | 같은 DSP 비교 틀이 우리와 비슷. 본문 확인 필요 |
| *Dual-Multiply Packing and Ping-Pong Buffering …* | MDPI Electronics 2026 | ZCU102 YOLOv5s 808.6 GOPS, 0.49 GOPS/DSP, Vitis AI보다 29 % | DPU와 수치 비교한 예(모델이 다름) |
| *Out-of-the-Box Performance of FPGAs for ML Workloads Using Vitis AI* | ARC 2025 | Vitis AI DPU 실측. 다른 연구가 DPU보다 효율이 1.9–3.5배라고 정리 | DPU 기준선을 실측한 예 |
| Gemmini(Genc 외) | DAC 2021<br>(arXiv 1911.09925) | 오픈 생성기, 같은 PE 수에서 NVDLA 비슷 | 오픈 대 상용 비교의 선례. FPGA DPU와는 아님 |
| *DPUV4E: High-Throughput DPU Architecture Design for CNN on Versal ACAP* | arXiv 2506.11441, 2025 | Versal에서 DPU 구조 재설계 | 상용 DPU 구조를 고친 논문 예. 보드가 다름 |

- **931.8 GOPS 논문(Chang, Zhang 2022)에 대해:** 초록만 확인했고 본문은 읽지 못했다(확인 필요).
  - **구조(초록):** 세 부분이다. ① 모델과 자원에 맞춰 다시 짜는 계산 유닛(여러 코어), ② 주소를 동적으로 정하는 on-chip buffer, ③ 매크로 명령 집합(mISA, 층 하나를 큰 명령 하나로 표현).
  - **수치의 뜻:** 0.40 GOPS/DSP에서 거꾸로 세면 DSP 약 2,330개다. ZCU102의 DSP 2,520개의 92 %이므로, 보드 전체를 쓴 값이다. 우리 EVTA 1개(DSP 605)와 총 GOPS로 견주면 안 되고, EVTA 4개(729 GOPS)나 DPU 3개와 견줄 값이다.
  - **조심할 점:** 혼합 정밀도라 8 bit보다 낮은 층이 섞였을 수 있다(DSP 하나에 낮은 bit 곱셈을 여러 개 넣으면 GOPS가 오른다). bit 수, 클럭, 정확도, 실측인지 여부는 초록에 없다. 같은 논문의 Ultra96-V2(작은 보드) 값은 0.63–0.64 GOPS/DSP로 더 높다.
  - **이전 판의 잘못:** 이 수치를 *Performance Modeling for CNN Inference Accelerators on FPGA*의 것으로 적었는데 틀렸다. 고쳤다.
- **GOPS/DSP:** 우리 값은 Resnet50Tv 783 GOPS ÷ DSP 605(지금 기본 판 `_sp` 403 / 580 MHz의 utilization)다. 다른 논문의 값과 바로 견주려면 클럭과 DSP 패킹 여부를 맞춰야 한다.

### 1.3 DSP 패킹과 2배 클럭

| 논문 | 곳 / 해 | 한 것 | 우리와 |
|---|---|---|---|
| *Revealing Untapped DSP Optimization Potentials for FPGA-Based Systolic Matrix Engines* | arXiv 2409.03508, 2024 | DPUCZDX8G의 DSP double data rate(DSP를 주변 논리의 2배 클럭으로)를 netlist 역공학으로 분석하고 더 나은 DSP 사슬 제안 | 우리 2클럭 GEMM(`gemm_2clka`, 403 / 580 MHz)과 같은 생각. **새로움으로 내세우기 어렵다** |
| FireFly v2 | arXiv 2309.16158 | Vitis AI DPU가 DSP 2배 클럭을 쓴다고 명시, SNN 가속기에 적용 | 같은 기법의 다른 적용 |
| Xilinx WP486 | 백서 | DSP48E2 하나에 int8 곱셈 둘(같은 피연산자 공유) | 우리 O2(`PK=1`, 출력 블록 짝)와 같은 방식 |
| *Double MAC on a DSP* | 2018 | DSP 하나에 MAC 둘 | 같은 계열 |
| DP-VSA | IEEE 2025–26 | DSP 패킹 vector systolic, int8 처리량 1.9배 | 같은 계열 |
| *2D Knapsack / evolutionary systolic placement* | CORE 2023 무렵 | DSP48E2 하나를 PE 둘로 | 같은 계열 |

- 우리 쪽에서 다를 수 있는 점: HLS로 된 VTA compute 안에 RTL GEMM을 두 클럭으로 넣고 BRAM을 clock crossing으로 쓴 것, 비동기 클럭(403 / 580, 정수비 아님)과 ring buffer. 이건 구현 기법이라 짧게 다루는 편이 낫다.

### 1.4 residual / pool fusion

| 논문 | 곳 / 해 | 한 것 | 우리와 |
|---|---|---|---|
| ShortcutFusion | arXiv 2106.08167(TCAD) | shortcut 데이터를 칩 안에 두는 메모리 할당, CONV + shortcut fusion으로 off-chip 접근 줄임 | residual fusion의 대표 선행. 우리는 **STORE DMA에서 HP 포트로 residual을 읽어 byte마다 더함**: 칩 안 버퍼가 아니라 쓰기 경로에서 |
| RADAR | JSTS 25(4), 2025 | ZCU102 ResNet-18, skip connection을 칩 안 메모리로 | 국내 저널, ZCU102. 본문 확인 필요 |
| Synetgy | FPGA 2019<br>(arXiv 1811.08634) | 더하는 skip은 FPGA에서 비싸다, concat으로 바꿈 | 동기 인용감 |
| NN2FPGA | 2024 | residual add의 칩 안 버퍼 | 같은 계열 |
| *A Data-Center FPGA Acceleration Platform for CNNs* | arXiv 1909.07973 | residual add를 후처리 파이프라인에 fusion | 가장 가까운 형태(후처리 경로). 본문 확인 필요 |
| Qiu 외, Angel-Eye | FPGA 2016 | max pool 모듈이 줄 버퍼로 흐르는 데이터에서 2 × 2 창 | 줄 버퍼 pool은 오래된 기법. 우리 것은 **명령 하나로 STORE가 tile을 읽어 3 × 3 / 2 pool**: 프로그래머블 ISA 안에 넣은 점이 다름 |
| Line-Buffer Layer Fusion(GitHub) | 2025 무렵 | conv 출력 순서를 바꿔 pool 창마다 바로 줄임 | 개인 공개 코드 |

- 우리 쪽 정리: STORE DMA 하나에 residual add(§5.13)와 max pool(§5.22)을 넣어, ISA로 프로그래밍하는 NPU에서 compute 줄의 ALU 패스를 없앴다. Resnet50 −0.51 ms(4.5 %), Resnet18 −10 %. 같은 형태는 찾지 못했지만, 후처리 경로 fusion은 흔한 생각이라 "프로그래머블 NPU의 STORE 명령 확장"으로 좁혀 써야 한다.

### 1.5 의존 token과 겹치기

| 논문 | 곳 / 해 | 한 것 | 우리와 |
|---|---|---|---|
| Smith, decoupled access / execute | 1982 | 접근과 실행을 나눠 메모리 지연 숨김 | VTA token 큐의 뿌리 |
| Manel 외, *The Latency Hiding Effectiveness of DAE Processors* | Euromicro 1998 | DAE로 긴 지연도 숨김 | 배경 |
| VTA / TVM | 위 §1.1 | virtual thread 2개로 load / compute / store 겹치기 | 우리는 token을 더 앞당김: 한 블록 더 앞 입력 LOAD(INP2), STORE ping-pong, out 두 page, weight ring, run 잇기(chain). Resnet50 15.15 → 11.10 ms의 대부분 |

- token 배치를 체계적으로 다룬 VTA 후속 논문은 찾지 못했다. 우리 작업에서 "token 하나를 어디로 옮겨 몇 % 줄었는지"는 정량 기록이 있어 기여로 쓸 만하다.

### 1.6 런타임 / 명령 오버헤드

| 논문 | 곳 / 해 | 한 것 | 우리와 |
|---|---|---|---|
| *Enabling Efficient and Flexible FPGA Virtualization for DNN* | FCCM 2020 | ISA 가속기의 tiling 명령 묶음을 미리 만들어 재구성 오버헤드 약 1 ms | 명령을 미리 만들어 두는 점이 비슷. 목적(가상화)이 다름 |
| Brainwave | ISCA 2018 | 단일 thread SIMD ISA, 배치 없이 낮은 지연 | 배경 |
| *Comparing the Real Performance of AI-Optimized FPGAs* | FPT 2020 | NPU 시스템 오버헤드 실측 | 배경 |
| *Compiling Halide Programs to Push-Memory Accelerators* | arXiv 2105.12858 | VTA의 명령 fetch가 계산 / 에너지 오버헤드라고 지적 | 우리 기록 / 재생과 run 잇기가 줄인 것 |

- 우리 기록 / 재생(첫 호출에 명령을 만들고 뒤에는 복사본만 돌림, 재배치 표)과 run 잇기는 같은 것을 찾지 못했다. 다만 GPU의 graph capture와 비슷한 생각이라, 독립 기여보다 시스템 기여 하나로 넣는다.

### 1.7 depthwise(MobileNetV2)

| 논문 | 곳 / 해 | 한 것 | 우리와 |
|---|---|---|---|
| *A High-Throughput Full-Dataflow MobileNetv2 Accelerator on Edge FPGA* | IEEE 2022 | ZCU102에서 1,910 fps(모델 전용 dataflow) | 모델 전용 dataflow라 프로그래머블 NPU와 바로 견주기 어렵다. 우리는 EVTA 4개 291 fps(DPU 270) |
| Xi'an Jiaotong 대, depthwise 동적 dataflow | 2021 | 381.7 fps | 같은 계열 |
| *Efficient FPGA DSC Accelerator with Hardware Pruning* | ACM 2023 | pruning 포함 | 같은 계열 |
| Bai 외, *A CNN Accelerator on FPGA Using Depthwise Separable Convolution* | arXiv 1809.01536 | 초기 depthwise 가속기 | 배경 |

- 비교의 축을 "모델 전용 dataflow"가 아니라 "여러 모델을 도는 프로그래머블 NPU와 상용 DPU"로 잡아야 우리가 설 자리가 있다.

### 1.8 양자화(2의 거듭제곱 scale)

| 논문 | 곳 / 해 | 한 것 | 우리와 |
|---|---|---|---|
| Bit-shift integer-only 양자화 | Scientific Reports 2025<br>(doi 10.1038/s41598-025-02544-4) | ResNet-50 int8 top-1 0.5 %p 손실 | 우리 Resnet50Tv −0.86 %p(DPU −0.1 %p). 논문에서는 이 차이를 설명하거나 줄여야 한다 |
| PoTAcc | arXiv 2605.06082, 2026 | 2의 거듭제곱 양자화 + shift PE, PYNQ-Z2 / Kria | 같은 계열 |
| SP2(합으로 된 2의 거듭제곱) | arXiv 2012.04240 | 고정소수점과 비슷한 정확도 | 같은 계열 |
| GSNQ | Sensors 2022 | 저비트 2의 거듭제곱, FPGA 구현 | 같은 계열 |

### 1.9 고장 난 FPGA 영역 피하기

| 논문 | 곳 / 해 | 한 것 | 우리와 |
|---|---|---|---|
| Yu, Lemieux | FPL 2005 | 결함을 피해 설계를 한 행 / 열 옮김 | 우리 row Y219 피하기(`VTA_BRAM_FENCE`)와 같은 생각 |
| 결함 위치를 상용 flow에 넣어 배치 / 배선에서 피함 | TODAES 2015 | 면적 비용 5–10 % | 같은 계열 |
| Rubin / DeHon | FPGA 2009 | 결함 회피 배선 | 같은 계열 |
| *Vulnerability-Weighted Routing … RapidWright* | arXiv 2610.00281, 2026 | RapidWright RWRoute로 UltraScale+ 배선 조작 | 우리 Y219RWRoute와 같은 도구 |

- UltraScale+에서 RapidWright로 고장 행을 넘어 배선한 예는 찾지 못했다. 작은 workshop 논문이나 사례 보고감이다.

### 1.10 고전(인용할 기본 논문)

| 논문 | 곳 / 해 |
|---|---|
| Zhang 외, *Optimizing FPGA-based Accelerator Design for Deep CNNs*(roofline) | FPGA 2015 |
| Qiu 외, *Going Deeper with Embedded FPGA Platform*(Angel-Eye) | FPGA 2016 |
| DNNWeaver | MICRO 2016 |
| FINN | FPGA 2017 |
| Lu 외, FPGA에서 Winograd / FFT | FCCM 2017 |
| DNNBuilder | ICCAD 2018 |

## 2. 우리 기여 후보와 새로움

| 기여 후보 | 가장 가까운 선행 연구 | 다른 점 | 새로움 |
|---|---|---|---|
| 같은 보드 / 같은 MAC / 같은 float 모델로 상용 DPU B4096 넘기(Resnet50Tv 95.7 대 79.9 fps, MobileNetV2Tf EVTA 4개 291 대 270 fps) | Dual-core overlay(면적 환산 DPU 비교) | 실측, 같은 MAC, 같은 모델, 출력 byte 검증 | **중–강** |
| 단계별 ablation과 시간 분해(160.3 → 10.45 ms, 하드웨어 / 소프트웨어 몫) | TVM(겹치기 70 → 88 %) | 단계 20여 개를 같은 측정법으로 | **중**(기록의 가치) |
| STORE DMA에서 residual add / max pool | ShortcutFusion, 후처리 fusion, Angel-Eye pool | ISA 명령 확장, HP 포트로 residual을 읽어 byte마다 더함, 3 × 3 / 2 halo tile pool | **중** |
| token 배치(INP2, ST_PP, out page, weight ring, chain) | VTA virtual thread | 더 깊은 겹치기와 그 효과 정량 | 약–중 |
| BRAM clock crossing 2클럭 GEMM + DSP 패킹(K2 / O2) | DPU DSP DDR, WP486, 2409.03508 | HLS VTA에 RTL로, 비동기 클럭 | **약** |
| 기록 / 재생 런타임, run 잇기 | FCCM 2020 가상화, GPU graph capture | 재배치 표, FINISH 없이 run 잇기 | 약–중 |
| 고장 행 Y219를 넘는 배선 | FPL 2005, TODAES 2015 | UltraScale+ + RapidWright | 약(사례 보고) |

## 3. 제안

**본 논문 한 편.** 제목 예: "같은 MAC에서 상용 IP를 넘은 오픈 NPU: VTA 기반 EVTA의 하드웨어 / 소프트웨어 공동 최적화".
- 줄기: §2의 첫 두 줄(DPU와 실측 비교 + 단계별 ablation)
- 기여: STORE 쪽 fusion, token 배치, 2클럭 GEMM
- 투고처: FPL, FPT, FCCM(짧은 논문), 저널 TRETS, 또는 ETRI Journal(NEST-C 후속)

**짧은 논문 / workshop.** 고장 행을 넘는 multi4 배선(Y219, RapidWright).

**논문 전에 채울 것.**

| 항목 | 왜 | 어떻게 |
|---|---|---|
| 전력, 성능 / W | FPGA 가속기 논문의 기본 지표 | ZCU102 INA226 전력 센서(PS / PL 레일), DPU와 같은 방법 |
| DPU B4096 자원량 | GOPS/DSP, GOPS/kLUT 비교 | §3.1–3.2에 넣음. DPU의 FF와 미리 만든 이미지의 설정은 PG338에서 확인 필요 |
| 클럭 차이 정리 | 우리 403 / 580, DPU 281 / 562 MHz | GEMM 클럭 기준 환산 표 |
| 정확도 차이 | Resnet50Tv −0.86 %p 대 DPU −0.1 %p | 2의 거듭제곱 scale의 영향 분석, 개선 여지 |
| 원문 확인 | §1에서 "본문 확인 필요" 항목 | 논문 PDF |

### 3.1 자원량 비교 (DPU B4096 1개 대 EVTA 1개)

| 자원 | DPU B4096 1개 | EVTA 1개(`_sp`) | 우리 / DPU<br>% |
|---|---|---|---|
| DSP | 562 | 605 | +8 |
| LUT | 53,540 | 70,799 | +32 |
| BRAM36 | 257 | 303 | +18 |
| FF | (옮겨 두지 않음) | 95,746 | – |
| 클럭 밖 / GEMM, MHz | 281 / 562 | 403.1 / 579.4 | |
| Resnet50 fps | 79.9 | 95.7 | +20 |

- **DPU:** PG338 3.4 "Resource Use"의 ZCU102 1개 값이다(RAM과 DSP를 적게 쓰는 설정, depthwise 포함; [evta_dpu_compare.md](evta_dpu_compare.md)). 79.9 fps를 낸 AMD의 미리 만든 이미지(B4096 3개)가 같은 설정인지는 확인하지 않았다. FF는 PG338 표에 있으나 우리 문서에 옮기지 않았다.
- **EVTA:** 지금 single 기본 판 `..._sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`의 utilization 보고서다(PS 연결 회로 포함).
- **DSP:** 곱셈 배열은 둘 다 약 512개다(DPU: DSP 하나가 클럭마다 MAC 4개, 우리: 16 × 16 배열 둘 + DSP 패킹). 우리 나머지 93개는 ALU 곱셈, depthwise 창 장치, 주소 계산이다.
- 자원은 우리가 모두 더 쓴다. "자원을 덜 쓴다"는 주장은 할 수 없다.

### 3.2 자원당 성능 (Resnet50)

| 지표 | DPU B4096 1개 | EVTA 1개 | 우리 / DPU<br>% |
|---|---|---|---|
| fps / DSP | 0.142 | 0.158 | +11 |
| fps / BRAM36 | 0.311 | 0.316 | +2 |
| fps / kLUT | 1.49 | 1.35 | −9 |

- 계산: fps ÷ §3.1의 자원 수. DPU 79.9 fps(Model Zoo 3.0, 1 thread), 우리 95.7 fps(`resnet50_optimization.md` §5.22).
- **읽는 법:** DSP와 BRAM당은 같거나 조금 낫고, LUT당은 9 % 못하다. 주장할 수 있는 것은 "비슷한 자원(같은 MAC)에서 20 % 빠르고, 오픈이며 ISA로 프로그래밍된다"이다. LUT를 더 쓰는 것과 클럭이 높은 것(밖 클럭 403 대 281 MHz)은 불리한 점으로 적는다.

### 3.3 HLS로 남은 부분과 자원을 줄일 여지

| 모듈 | 지금 구현 | 비고 |
|---|---|---|
| fetch | HLS(`vta.cc`) | 명령을 세 큐로 나눔 |
| compute(명령 해석, uop / acc LOAD, ALU, GEMM 명령 넘기기) | HLS(`vta.cc`) | ALU 확장(MUL 등)도 여기 |
| GEMM | RTL(`gemm_sa`, `sa_uexp`, `sa_ctrl`, `sa_rmw`, `gemm_2clka`) | systolic 배열, 두 클럭 |
| depthwise 창 장치 | RTL(`sa_dw`) | |
| load | RTL(`load_dma`, 두 포트) | `DMA=2` |
| store | RTL(`store_dma`: residual add, max pool) | `DMA=2` |

- 데이터가 지나는 길(GEMM, load, store)은 모두 Verilog로 바꿨다. HLS로 남은 것은 fetch와 compute의 제어 / ALU다.
- **줄일 후보(속도를 조금 내주더라도):** 모듈별 LUT / BRAM을 먼저 재야 한다(계층별 utilization 보고서, 아직 안 뽑음).
  - LUT: HLS compute(ALU, 명령 해석), 두 클럭 사이 ring(`gemm_2clka`), store의 residual 6단 파이프라인, depthwise 장치
  - BRAM: out 두 page(+16), inp 256 bit(K2), buffer 크기 설정(16 / 16 / 19 / 18)
  - DSP: 배열 밖 93개(ALU MUL, 주소 계산)
- 논문에는 "자원을 DPU 수준으로 맞춘 판"과 "가장 빠른 판" 두 점을 함께 보이는 것도 방법이다.

### 3.4 모듈별 자원량 (EVTA 1개, `_sp` 403 / 580 MHz)

| 블록 | 구현 | LUT | FF | BRAM36 | DSP | LUT 몫<br>% |
|---|---|---|---|---|---|---|
| `gemm_sa_0`(GEMM, 두 클럭 ring, inp / acc / out 메모리 포함) | RTL | 24,147 | 45,153 | 137 | 560 | 34 |
| `compute_0`(명령 해석, ALU, uop 메모리) | HLS | 20,142 | 18,527 | 19 | 44 | 29 |
| `axi_smc0` – `axi_smc2`(HP 포트 SmartConnect 3개) | Xilinx IP | 13,475 | 18,393 | 0 | 0 | 19 |
| `store_0`(residual add, max pool 포함) | RTL | 5,499 | 3,678 | 0 | 0 | 8 |
| `load_0`(두 포트) | RTL | 2,520 | 1,293 | 0 | 1 | 4 |
| `fetch_0` | HLS | 1,780 | 4,009 | 4 | 0 | 3 |
| 레지스터 버스(`axi_xbar`, `reg_dwc`), 큐 register slice | Xilinx IP | 2,479 | 3,810 | 0 | 0 | 4 |
| `wgt_mem*`(weight 메모리 16개) | BRAM IP | 220 | 137 | 128 | 0 | 0 |
| 명령 큐(`*_queue`) | FIFO IP | 18 | 12 | 12 | 0 | 0 |
| 합 | | 70,290 | 95,084 | 300 | 605 | 100 |

- 배선이 끝난 checkpoint(`rt_v_incr2.dcp`)에서 `report_utilization -hierarchical`로 뽑았다(2026-12-14). 합이 §3.1의 값(LUT 70,799, BRAM 303)과 조금 다른 것은 세는 법 차이다(BRAM18 6개 = BRAM36 3개 등).
- **LUT:** GEMM 34 %, HLS compute 29 %, SmartConnect 19 %가 대부분이다.
  - SmartConnect 13.5k LUT는 연산과 무관한 연결 회로다. `axi_smc0`이 9.4k로 크다(HP0: load 두 포트와 명령 / uop 읽기가 모임).
  - DPU B4096과의 LUT 차이는 17.3k(70,799 − 53,540)다. SmartConnect를 줄이면 이 차이의 절반 이상이 메워질 수 있다.
  - HLS compute 20.1k는 ALU와 명령 해석이다. DSP 44개도 여기 있다.
- **BRAM:** GEMM 쪽 137(inp 256 bit, acc, out 두 page), weight 128, compute 19(uop), 큐 12다.
- **DSP:** GEMM 560(곱셈 배열 512 + depthwise 창 / 주소 48), compute 44(ALU MUL).

**줄일 후보의 크기(어림):**

| 후보 | 줄 수 있는 몫 | 치를 값 |
|---|---|---|
| SmartConnect를 얇은 AXI 연결로(포트마다 master가 하나면 직접 연결) | LUT 최대 약 10k | 포트 배치를 다시 정해야 함 |
| HLS compute를 RTL로(또는 ALU 확장 축소) | LUT 수천 | 큰 일, ALU 기능 |
| compute의 ALU MUL DSP 44개 | DSP 44 | avgpool / 일부 epilogue를 다른 길로 |
| out 두 page 끔 | BRAM 16 | Resnet50 약 +0.4 ms |
| weight buffer 반으로(18 → 17 bit) | BRAM 64 | 큰 1×1 conv의 weight 재LOAD 증가 |

- "줄 수 있는 몫"은 블록 크기에서 본 어림이다. 실제 값은 하나씩 빌드해 봐야 한다.

## 4. 더 찾아볼 것

- FPL / FPT / FCCM / FPGA / TRETS 2023–2026 목록에서 "overlay", "NPU", "DPU", "ResNet-50 ZCU102"로 걸러 보기
- PG338(DPUCZDX8G)의 B4096 자원량과 ZCU102 공식 fps
- "fused post-processing" / "epilogue fusion" ASIC NPU 논문(예: NVDLA의 SDP, 출력 쪽 단계) — 우리 STORE fusion과 가장 가까운 상용 구조일 수 있다
- 국내 학회(대한전자공학회, JSTS)에서 ZCU102 / VTA 관련 논문

## 5. 검색 쿼리(2026-12-14)

1. open-source CNN accelerator compared with Xilinx DPU ZCU102 ResNet-50 throughput same DSP
2. VTA versatile tensor accelerator FPGA improvement paper optimization Ultra96 ZCU102
3. NEST-C deep learning compiler ETRI Journal VTA EVTA accelerator
4. FPGA CNN accelerator fused pooling in output DMA write-back stage max pooling streaming line buffer residual add fusion
5. double-pumped DSP48 systolic array FPGA CNN accelerator INT8 DSP packing
6. DSP double data rate double pumping DPUCZDX8G DSP48E2 2x clock
7. FPGA CNN accelerator ResNet-50 ZCU102 INT8 fps GOPS 2023–2025 DSP efficiency DPU B4096
8. FPGA accelerator residual skip connection fused element-wise add ResNet
9. DNN accelerator runtime instruction stream record replay command buffer FPGA NPU
10. FPGA design avoiding defective configuration frames RapidWright UltraScale+
11. Gemmini NVDLA vs Vitis AI DPU; decoupled access-execute token VTA; depthwise MobileNetV2 ZCU102; power-of-two quantization ResNet-50

## 6. 구조가 좋은 / 유연한 가속기와 그 소프트웨어

질문 넷에 답한다. ① 어떤 구조가 좋은가, ② 유연하려면 구조를 어떻게 잡는가, ③ 컴파일러는 그 하드웨어에 어떻게 맞추는가, ④ 논문들은 소프트웨어를 어떻게 쓰는가.

- **근거의 수준:** 검색 요약과 초록까지 확인했다. 표에 "기억"이라 적은 항목은 본문을 다시 보지 않은 내용이므로 논문에 인용하기 전에 확인해야 한다.

### 6.1 두 갈래

| 갈래 | 뜻 | 예 | 좋은 점 | 나쁜 점 |
|---|---|---|---|---|
| 엔진 하나<br>(overlay) | 계산 배열 하나를 층마다 돌려 쓴다. 명령으로 층을 바꾼다 | Angel-Eye, DPU, OPU, Intel DLA, VTA, Gemmini, 우리 EVTA | bitstream 하나로 여러 모델. 컴파일이 초 단위 | 층 모양이 배열과 안 맞으면 MAC이 논다 |
| 층마다 회로<br>(streaming) | 층마다 전용 회로를 만들어 줄로 잇는다 | fpgaConvNet, FINN, HPIPE, hls4ml | 층마다 병렬도를 맞춰 자원을 다 쓴다. 최고 fps | 모델마다 bitstream. 합성 몇 시간. 큰 모델은 weight가 칩에 안 들어감 |

- **overlay:** FPGA 위에 올린, 명령으로 움직이는 프로세서다.
- **조사 논문(Venieris 외, ACM CSUR 2018)의 정리:** 구조가 고른 CNN은 엔진 하나 쪽이, 모델 전용 최고 성능은 streaming 쪽이 유리하다.
- **우리 자리:** 엔진 하나 쪽이다. 아래는 이 갈래만 본다.

### 6.2 엔진 하나 갈래의 논문

| 논문 | 계산 구조 | 명령의 크기 | 소프트웨어 | 내세운 수치 |
|---|---|---|---|---|
| Angel-Eye<br>(Guo 외, TCAD 2018) | conv 배열 + 데이터 이동 | LOAD / SAVE / CALC 세 종(기억). 명령 하나가 tile 하나 | 동적 고정소수점 양자화, 컴파일러 | 같은 보드의 다른 구현보다 6배 |
| DNNVM<br>(Xing 외, arXiv 1902.07463) | Angel-Eye 계열(DPU의 앞선 형태) | 같음 | XGraph(틀과 무관한 그래프), fusion 탐색, loop / 데이터 배치 최적화, assembler, runtime | fusion으로 GoogLeNet 최대 1.26배 |
| Vitis AI + DPU<br>(UG1414, PG338) | B512–B4096 conv 엔진 | DPU 명령 흐름 | XIR 그래프, DPU가 되는 부분 / 안 되는 부분으로 나눔, `arch.json` fingerprint로 하드웨어 판 확인, VART runtime | – |
| OPU<br>(Yu 외, TVLSI 2020) | 모듈 6개 + buffer 4개 | CNN 전용 명령 집합 | 컴파일러가 모델을 명령으로 바꿈. 재합성 없음 | 실행 중 MAC 효율 평균 91 % |
| dual-OPU<br>(Zhao 외, FCCM 2021) | 일반 conv 코어 + depthwise 코어 | OPU와 같음 | 두 코어에 층을 나눠 주는 scheduling, 코어 크기 자동 조정 | 같은 면적 한 코어보다 throughput 31 % |
| Intel DLA<br>(Abdelfattah 외, FPL 2018) | PE 배열 + pool / LRN 등을 crossbar로 이음 | VLIW 식 제어망(overhead 약 1 %) | graph compiler: slicing(자원에 맞게 자름), allocation(buffer 읽기 / 쓰기), scheduling | 손으로 한 mapping보다 ResNet-101 3배 |
| ShortcutFusion<br>(Nguyen 외, TCAS-I 2022) | conv 엔진 + shortcut buffer | residual 블록 단위 명령 묶음 | shortcut 데이터를 칩 안에서 다시 쓰는 정적 메모리 배정 | 칩 밖 feature map 접근 5.27배 감소 |
| VTA<br>(Moreau 외, 2019) | GEMM + ALU, load / compute / store 큐 | 작은 명령(uop). loop는 명령 쪽 | TVM schedule, JIT runtime, 자동 탐색 | – |
| Gemmini<br>(Genc 외, DAC 2021) | systolic 배열 생성기 | RISC-V 사용자 명령(기억) | 여러 층의 소프트웨어(C 라이브러리, ONNX Runtime; 기억), SoC 전체 평가 | 상용 가속기와 비슷, CPU의 2,670배 |
| *Towards High-Performance Flexible …*<br>(ACM TRETS 2026) | 완전 pipeline systolic 코어 | – | ONNX 기반 toolflow. 배열 모양 4개 × 모델 12개 | 같은 DSP에서 관련 연구보다 빠름 |

- **PE**(processing element): 곱셈 – 덧셈 한 칸이다.
- **fusion:** 여러 층을 하드웨어 한 번 실행으로 묶는 것이다.

### 6.3 ① 어떤 구조가 좋은가

논문들이 "좋다"를 재는 자는 셋이다.

| 자 | 뜻 | 쓰는 논문 |
|---|---|---|
| GOPS / DSP | 곱셈기 하나가 내는 처리량 | 대부분 |
| 실행 중 MAC 효율 | 실제 GOPS ÷ (MAC 수 × 클럭). 배열이 일하는 시간의 몫 | OPU(91 %), dual-OPU |
| 전체 stack 성능 | OS, runtime, 메모리 경쟁까지 넣은 end-to-end 시간 | Gemmini |

**우리 값을 둘째 자로 재면(ResNet-50):**

| 항목 | 최대<br>GOPS | 실제<br>GOPS | 효율<br>% |
|---|---|---|---|
| EVTA 1개(`_sp`, 1,024 MAC × 579.4 MHz) | 1,187 | 783 | 66 |
| DPU B4096 1개(2,048 MAC × 281 MHz) | 1,151 | 654 | 57 |

- 최대 GOPS는 MAC 수 × 2 × 클럭이다(MAC 하나를 연산 둘로 센다).
- EVTA의 66 %는 시간 나누기(GEMM 7.21 ms ÷ 10.45 ms = 69 %)와 맞는다.
- OPU의 91 %는 모델과 세는 법이 다를 수 있다(확인 필요). 그래도 우리가 더 올릴 여지가 있다는 뜻이다.

**좋은 구조의 공통점(논문들에서):**

1. **배열이 놀지 않는다.** load / store가 계산과 겹치고(ping-pong buffer, token), 층이 바뀌는 사이가 짧다.
2. **층 모양이 달라도 MAC이 찬다.** 채널이 적은 첫 층, depthwise, 1 × 1을 같은 배열에 채우는 길이 있다. 없으면 전용 코어를 따로 둔다(dual-OPU).
3. **칩 밖 메모리 접근이 적다.** residual 데이터를 칩 안에서 다시 쓴다(ShortcutFusion).
4. **제어가 싸다.** DLA는 제어망이 약 1 %다. 우리는 HLS compute + SmartConnect가 LUT의 48 %다(§3.4). 여기가 약점이다.

### 6.4 ② 유연하려면 구조를 어떻게 잡는가

유연함은 세 층에서 온다.

| 층 | 언제 정하나 | 무엇을 | 예 |
|---|---|---|---|
| 생성 인자 | 합성 때 | 배열 모양, buffer 크기, bit 수, 코어 수 | Gemmini, DPU B512–B4096, TRETS 2026, 우리 Makefile 스위치 |
| 명령 | 실행 때 | 층의 크기, stride, tile, 어떤 후처리 | Angel-Eye, OPU, DLA, VTA |
| CPU로 넘김 | 실행 때 | 하드웨어에 없는 연산 | Vitis AI의 subgraph 나누기, NEST-C partition |

**명령의 크기가 갈림길이다.**

| 명령 크기 | loop는 어디 | 좋은 점 | 나쁜 점 | 예 |
|---|---|---|---|---|
| 큰 명령(층 / tile 하나) | 하드웨어 FSM | 명령 수가 적고 runtime이 얇다 | 새 연산은 회로를 고쳐야 한다 | Angel-Eye, DPU, OPU |
| 작은 명령(uop) | 소프트웨어 | 새 연산을 명령 조합으로 만든다 | 명령 만들기 / 보내기 시간, 실행 사이 틈 | VTA |

- **우리의 흐름:** VTA의 작은 명령에서 출발해 큰 명령 쪽으로 옮겨 왔다. uop loop를 RTL로(`sa_uexp`), requantize / residual / pool을 명령 한 필드로, 실행 기록 – 재생(replay)으로 명령 만드는 시간을 없앴다.
- **권하는 형태:** 둘의 사이다. 기본 연산 몇 개를 직교하게 두고, 각 연산에 고를 수 있는 후처리를 단다.
  - 계산: GEMM(loop는 하드웨어, 모양은 명령) + 원소별 ALU / LUT.
  - 이동: load / store에 변환을 단다(padding, pool, residual add, requantize).
  - 순서: token으로 겹침을 명령이 정한다.
- **하드웨어 판을 알리는 길:** DPU는 `arch.json`의 fingerprint로 컴파일러와 runtime이 하드웨어 기능을 확인한다. 우리는 bitstream 파일 이름(`_rq`, `_sp` 등)으로 판단한다. 기능 레지스터나 기술 파일로 바꾸면 "여러 구성에 한 컴파일러"를 논문에서 주장하기 쉽다.

### 6.5 ③ 컴파일러는 하드웨어에 어떻게 맞추는가

논문들의 컴파일러가 하는 일은 거의 같다.

| 단계 | 하는 일 | 하드웨어의 어떤 점에 맞추나 | 우리 |
|---|---|---|---|
| 양자화 | scale을 2의 거듭제곱 등으로 제한 | 하드웨어는 shift만 한다 | `-vta-pow2-ratio`, calibration |
| fusion | conv + relu + pool + add를 한 실행으로 | store 전에 하는 후처리 회로 | `evtaTails`, epilogue |
| 나누기 | 되는 연산 / 안 되는 연산 | 지원 연산 목록 | `isOpSupported`, partition |
| 자르기(tiling) | 층을 buffer에 들어가는 조각으로 | inp / wgt / acc buffer 크기 | `VTASchedules.h`, schedule 탐색 |
| 메모리 배정 | 어느 데이터를 칩 안 어디에 | buffer 수, ping-pong | `EVTA_ST_PP`, `EVTA_WGT_PP`, out page |
| 배치(layout) | 채널 묶음 순서를 하드웨어 꼴로 | 배열의 채널 병렬 폭 | `-vta-keep-layout` |
| 명령 생성 | 명령 흐름과 weight 파일 | 명령 집합 | bundle, replay |
| 탐색(DSE) | 여러 후보를 재서 고름 | 실측 또는 성능 모델 | `sched_search.py`(보드 실측) |

- **DSE**(design space exploration): 가능한 설정을 훑어 가장 좋은 것을 고르는 일이다.
- **두 방향이 있다.**
  - 하드웨어 고정, 소프트웨어를 맞춤: DNNVM, Vitis AI, DLA의 graph compiler.
  - 모델에 하드웨어를 맞춤: dual-OPU의 코어 크기 조정, fpgaConvNet, HPIPE.
- **우리에게 없는 것:** 성능 모델이다. 지금은 보드에서 재서 고른다. 모델이 있으면 "N × M 배열에서 이 모델은 몇 ms"를 합성 전에 말할 수 있고, 생성 인자 탐색을 논문에 넣을 수 있다.

### 6.6 ④ 논문들은 소프트웨어를 어떻게 쓰는가

| 쓰는 법 | 주장의 꼴 | 예 |
|---|---|---|
| 소프트웨어가 기여 자체 | "같은 하드웨어에서 컴파일러 최적화로 N배" | DNNVM 1.26배, DLA 3배, ShortcutFusion 5.27배 |
| 유연함의 증거 | "재합성 없이 모델 K개가 돈다" | OPU, TRETS 2026(모델 12개) |
| 하드웨어를 정하는 도구 | "탐색으로 이 구성을 골랐다" | dual-OPU, fpgaConvNet, HPIPE |
| 전체 stack 평가 | "따로 재면 틀린다. OS와 runtime까지 넣어 잰다" | Gemmini |
| 거의 없음 | 층 하나나 손으로 옮긴 모델 하나의 GOPS | 많은 하드웨어 논문 |

- **"하드웨어만 좋다"는 주장의 약점은 논문들도 안다.** Gemmini의 중심 주장이 그것이다. 가속기를 따로 떼어 재면 SoC 자원 경쟁, OS overhead, 소프트웨어 stack의 낭비가 빠진다.
- **좋은 논문의 꼴:** 같은 하드웨어에서 소프트웨어를 켜고 끈 차이를 수치로 보인다.
- **우리에게 맞는 점:**
  - 단계별 ablation이 이미 이 꼴이다. bitstream이 같고 소프트웨어만 바꿔 얻은 값이 있다(`EVTA_INP2` 14.24 → 13.48 ms, `EVTA_ST_PP` 13.48 → 12.27 ms).
  - 모델 7개가 한 bitstream에서 돈다(CNN 6 + DeiT). 유연함의 증거다.
  - 수치는 보드 end-to-end 실측이다. Gemmini의 기준에 맞는다.
- **모자란 점:** 생성 인자 여럿(배열 모양)에서 같은 컴파일러가 도는 것을 보인 표가 없다. 16 × 16, 32 × 16, 32 × 32 판의 결과를 한 표로 모으면 된다(값은 이미 있다).

### 6.7 정리

1. **좋은 구조 = 배열이 노는 시간이 적은 구조다.** 재는 자는 실행 중 MAC 효율이다. 우리 66 %, DPU 57 %다.
2. **유연함 = 생성 인자 + 중간 크기의 명령 + CPU로 넘김이다.** 우리는 이미 이 꼴에 가깝고, 하드웨어 기능을 알리는 길(이름 대신 기술 파일)이 빠졌다.
3. **컴파일러의 일 = 양자화, fusion, 자르기, 메모리 배정, 탐색이다.** 우리는 다 있고, 성능 모델이 없다.
4. **논문의 틀로는 "하드웨어 – 컴파일러 – runtime을 같이 고쳐 상용 DPU를 넘었고, 단계마다 어느 층의 기여인지 쟀다"가 맞다.** 하드웨어 IP 논문이 아니라 co-design(같이 설계) 논문이다.

## 출처

- [VTA, arXiv 1807.04188](https://arxiv.org/pdf/1807.04188) · [VTA (UW PDF)](https://homes.cs.washington.edu/~arvind/papers/vta.pdf) · [VTA 발표(TVM 블로그)](https://tvm.apache.org/2018/07/12/vta-release-announcement)
- [TVM, arXiv 1802.04799](https://arxiv.org/pdf/1802.04799)
- [Open-source Stand-Alone VTA, arXiv 2509.19790](https://arxiv.org/abs/2509.19790)
- [Implementing VTA on Flow-in-Cloud](https://dl.acm.org/doi/10.1145/3468081.3471121)
- [A Highly Configurable HW/SW Stack, arXiv 2111.15024](https://arxiv.org/pdf/2111.15024)
- [YOLO-NAS on the VTA, arXiv 2604.24455](https://arxiv.org/pdf/2604.24455)
- [NEST-C, ETRI Journal (DOAJ)](https://doaj.org/article/a94f0974947b454984dc245bbc413c74) · [koreascience](https://koreascience.kr/article/JAKO202472758313110.page)
- [Heterogeneous Dual-Core Overlay Processor, arXiv 2110.01103](https://arxiv.org/pdf/2110.01103)
- [A reconfigurable processor for mix-precision CNNs on FPGA](https://www.sciengine.com/JNPU/doi/10.1051/jnwpu/20224020344) (초록만 확인)
- [Performance Modeling for CNN Inference Accelerators on FPGA](https://www.researchgate.net/publication/330893774_Performance_Modeling_for_CNN_Inference_Accelerators_on_FPGA)
- [Loop optimization CNN accelerator (ScienceDirect)](https://www.sciencedirect.com/science/article/abs/pii/S0026269224001095)
- [Towards High-Performance Flexible FPGA-Based Accelerators (ACM)](https://dl.acm.org/doi/full/10.1145/3800704)
- [Dual-Multiply Packing and Ping-Pong Buffering (MDPI)](https://www.mdpi.com/2079-9292/15/11/2442)
- [Out-of-the-Box Performance of FPGAs Using Vitis AI (ARC 2025)](https://labs.engineering.asu.edu/advent/wp-content/uploads/sites/123/2025/04/ARC_2025.pdf)
- [Gemmini, arXiv 1911.09925](https://arxiv.org/pdf/1911.09925v3) · [DAC 2021 PDF](https://people.eecs.berkeley.edu/~ysshao/assets/papers/genc2021-dac.pdf)
- [DPUV4E, arXiv 2506.11441](https://arxiv.org/pdf/2506.11441)
- [Revealing Untapped DSP Optimization Potentials, arXiv 2409.03508](https://arxiv.org/html/2409.03508)
- [FireFly v2, arXiv 2309.16158](https://arxiv.org/pdf/2309.16158)
- [Double MAC on a DSP](https://www.researchgate.net/publication/324265271_Double_MAC_on_a_DSP_Boosting_the_Performance_of_Convolutional_Neural_Networks_on_FPGAs)
- [DP-VSA (IEEE)](https://ieeexplore.ieee.org/document/11433267/)
- [Systolic arrays with 2D Knapsack (CORE)](https://pdf.core.ac.uk/corefilesystem/pdf/2306/534414400.pdf)
- [Real-Time FPGA-Based CNNs survey, arXiv 2509.04153](https://arxiv.org/pdf/2509.04153)
- [ShortcutFusion, arXiv 2106.08167](https://arxiv.org/pdf/2106.08167)
- [RADAR, JSTS 2025](http://journal.auric.kr/AURIC_OPEN_temp/RDOC/ieie02/ieiejsts_202508_014.pdf)
- [Synetgy, arXiv 1811.08634](https://arxiv.org/pdf/1811.08634)
- [NN2FPGA](https://www.researchgate.net/publication/386201937_NN2FPGA_Optimizing_CNN_Inference_on_FPGAs_With_Binary_Integer_Programming)
- [Data-Center FPGA Acceleration Platform, arXiv 1909.07973](https://arxiv.org/pdf/1909.07973)
- [Going Deeper with Embedded FPGA Platform](https://www.cse.wustl.edu/~roger/565M.s23/2847263.2847265.pdf)
- [Line-Buffer Layer Fusion (GitHub)](https://github.com/ImJ9y/Line-Buffer-Layer-Fusion-for-FPGA-CNN-Acceleration)
- [Decoupled Access/Execute latency hiding (Euromicro 1998)](https://ieeexplore.ieee.org/document/711813/)
- [FPGA Virtualization for DNN (FCCM 2020)](https://www.fccm.org/past/2020/proceedings/2020/pdfs/FCCM2020-65FOvhMqzyMYm99lfeVKyl/580300a102/580300a102.pdf)
- [Brainwave (ISCA 2018)](https://www.microsoft.com/en-us/research/wp-content/uploads/2018/06/ISCA18-Brainwave-CameraReady.pdf)
- [AI-Optimized FPGAs (FPT 2020)](https://users.ece.cmu.edu/~jhoe/distribution/2020/fpt2020.pdf)
- [Halide to Push-Memory Accelerators, arXiv 2105.12858](https://arxiv.org/pdf/2105.12858)
- [Full-Dataflow MobileNetv2 on Edge FPGA (IEEE)](https://ieeexplore.ieee.org/document/9857939/)
- [DSC accelerator with hardware pruning (ACM)](https://doi.org/10.1145/3615661)
- [Depthwise dataflow scheduling (XJTU)](https://scholar.xjtu.edu.cn/en/publications/dynamic-dataflow-scheduling-and-computation-mapping-techniques-fo/)
- [CNN Accelerator Using Depthwise Separable Convolution, arXiv 1809.01536](https://arxiv.org/pdf/1809.01536)
- [Bit-shift integer-only quantization (Scientific Reports)](https://doaj.org/article/610a8536bbd04a4585dce3002ddf67b3)
- [PoTAcc, arXiv 2605.06082](https://arxiv.org/html/2605.06082v1)
- [SP2, arXiv 2012.04240](https://arxiv.org/pdf/2012.04240v1)
- [GSNQ (Sensors 2022)](https://www.ncbi.nlm.nih.gov/pmc/articles/PMC9460272/)
- [Yu / Lemieux, FPL 2005](https://people.ece.ubc.ca/lemieux/publications/yu-fpl2005.pdf)
- [Fault-aware toolchain (iastate)](https://rcl.ece.iastate.edu/sites/default/files/papers/GupVya15A.pdf)
- [Rubin / DeHon, FPGA 2009](https://ic.ese.upenn.edu/pdf/cya_fpga2009.pdf)
- [Vulnerability-Weighted Routing (RapidWright), arXiv 2610.00281](https://arxiv.org/pdf/2610.00281)
- [OPU: An FPGA-Based Overlay Processor for CNNs](https://www.aminer.cn/pub/5e0b4083df1a9c0c416e56ed/opu-an-fpga-based-overlay-processor-for-convolutional-neural-networks)
- [DNNVM, arXiv 1902.07463](https://arxiv.org/pdf/1902.07463)
- [Angel-Eye, TCAD 2018](https://people.eecs.berkeley.edu/~alanmi/publications/other/tcad18_angeleye.pdf)
- [DLA: Compiler and FPGA Overlay, arXiv 1807.06434](https://arxiv.org/pdf/1807.06434)
- [ShortcutFusion, arXiv 2106.08167](https://arxiv.org/pdf/2106.08167)
- [Gemmini, arXiv 1911.09925](https://arxiv.org/pdf/1911.09925)
- [Vitis AI UG1414, Compiling for DPU](https://docs.amd.com/r/2.0-English/ug1414-vitis-ai/Compiling-for-DPU)
- [Toolflows for Mapping CNNs on FPGAs: A Survey, arXiv 1803.05900](https://arxiv.org/pdf/1803.05900)
- [HPIPE, arXiv 2007.10451](https://arxiv.org/pdf/2007.10451)
- [Towards High-Performance Flexible FPGA-Based Accelerators, ACM TRETS](https://dl.acm.org/doi/full/10.1145/3800704)
