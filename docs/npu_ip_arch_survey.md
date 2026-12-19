# 상용 NPU IP의 구조 조사 (2026-12-18)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

상용 NPU IP 일곱 개의 구조를 공개 자료에서 정리했다. 목적은 최근 흐름을 알고, EVTA의 구조를 어디로 가져갈지 정하는 것이다.

**조사 방법과 한계.**
- 2026-12-18 웹 검색 9번이다. 검색 결과의 요약만 봤고, 원문(제품 문서, 기술 개요)은 읽지 않았다.
- 수치는 거의 다 업체 주장이다. 서로 조건이 달라 견줄 수 없다.
- 내부 회로는 공개되지 않는다. 블록 이름과 구성까지만 알 수 있다.
- "확인 못 함"이라 적은 칸은 검색에 나오지 않은 것이다.

**용어.**
- **NPU IP:** 칩 회사가 사서 자기 SoC(시스템 칩)에 넣는 신경망 가속기 설계다.
- **MAC:** 곱셈 – 덧셈 한 칸이다. NPU 크기를 MAC 수로 말한다.
- **TOPS:** 초당 10^12 연산이다. 대개 MAC 수 × 2 × 클럭으로 센 최대값이다.
- **fallback:** NPU에 없는 연산을 CPU나 DSP로 넘겨 계산하는 것이다.
- **TOSA**(Tensor Operator Set Architecture): Arm이 정한 연산 집합 표준이다. 컴파일러와 하드웨어가 맞출 목록이다.

## 0. 결론

1. **구조는 모두 "큰 MAC 배열 + 나머지 연산용 블록"이다.** 차이는 나머지 연산을 무엇으로 하느냐다. 고정 회로, 프로그램 되는 벡터 유닛, 따로 둔 보조 프로세서의 셋으로 나뉜다.
2. **나머지 연산용 블록이 경쟁의 중심이다.** transformer의 LayerNorm, GELU, softmax가 CPU로 넘어가면 전체가 느려지기 때문이다.
3. **자료형이 넓어졌다.** INT8만에서 INT4 / INT16 / FP16으로. EVTA는 INT8 고정이다.
4. **메모리가 설계의 반이다.** 코어마다 가까운 메모리(L1)와 함께 쓰는 메모리(L2)를 두고, 칩 밖 접근을 줄이는 것을 내세운다.
5. **컴파일러가 제품의 일부다.** 모든 IP가 ONNX / TFLite를 받는 컴파일러와 함께 팔린다. 하드웨어 구성(MAC 수 등)을 컴파일러에 인자로 준다.
6. **EVTA의 자리:** 구조는 같은 틀(GEMM 배열 + ALU + load / store)이다. 다른 점은 MAC 수가 작고(1,024), ALU가 느리고(HLS, GEMM과 번갈아 돈다), 자료형이 하나라는 것이다.

## 1. 한눈에

| IP | MAC 수<br>(코어 하나) | 나머지 연산 | 자료형 | 컴파일러 |
|---|---|---|---|---|
| Arm Ethos-U85 | 128 – 2,048 | 고정 회로(elementwise 등) + Cortex-M으로 fallback | INT8, INT16 | Vela<br>(TFLite / TOSA → 명령 흐름) |
| Synopsys ARC NPX6 | 1K 또는 4K<br>× 1 – 24 코어 | generic tensor accelerator | INT8, INT4,<br>FP16, BF16 | MetaWare 계열<br>(이름 확인 못 함) |
| Ceva NeuPro-M | 4K<br>× 1 – 8 엔진 | 엔진마다 프로그램 되는 벡터 유닛(VPU) | 2 – 16 bit 섞음 | CDNN |
| Cadence Neo<br>+ NeuroEdge 130 | 256 – 32K | 따로 둔 보조 프로세서(DSP 기반) | INT4, INT8, INT16,<br>FP16, BF16 | NeuroWeave<br>(TVM 기반) |
| Expedera Origin | 확인 못 함 | packet 단위 블록(Feed Forward, Attention, Vector) | 확인 못 함 | 자체 stack<br>(packet으로 나눔) |
| Quadric Chimera | PE 64 – 1,024개<br>× PE당 MAC 8 / 16 / 32 | PE마다 32 bit ALU. 따로 없음 | INT8 MAC<br>+ 32 bit 고정소수점 | CGC<br>(ONNX → 명령), C++ |
| VeriSilicon VIP9000 | 48 – (확인 못 함) | Tensor Processing Fabric<br>+ 프로그램 되는 PPU | UINT8, INT8, INT16,<br>BF16 | Acuity<br>(OpenVX) |
| EVTA(`_sp`) | 1,024 | ALU(HLS) + store의 residual / pool + LUT | INT8 | NEST-C(Glow) |

- **PE**(processing element): 배열의 한 칸이다.
- **BF16:** 16 bit 부동소수점의 한 형식이다.

## 2. IP별 구조

### 2.1 Arm Ethos-U85

- **자리:** 마이크로컨트롤러급에서 작은 응용 프로세서급까지. 1 GHz에서 최대 4 TOPS.
- **데이터 경로:** DMA → weight decoder(압축된 weight를 푼다) → MAC 유닛 → activation output 유닛. 한 줄이다.
- **MAC 유닛:** conv, depthwise conv, 벡터 곱을 같은 배열로 한다.
- **U65에서 고친 것:** chaining(연산을 이어서 중간 저장을 없앰), 빠른 weight decoder, elementwise 효율.
- **컴파일러 Vela:** TFLite / TOSA 모델을 받아 명령 흐름과 압축한 상수 데이터로 바꾼다. 대상 구성을 `ethos-u85-128` – `-2048`로 준다. NPU가 되는 연산만 골라 묶고 나머지는 CPU(CMSIS-NN)로 넘긴다.
- **우리와:** 가장 닮았다. 명령 흐름으로 움직이는 한 줄 파이프라인, 생성 인자(MAC 수), 컴파일러가 구성을 인자로 받는 점이 같다. Vela는 공개 소스라 읽어 볼 수 있다.

### 2.2 Synopsys ARC NPX6

- **구성:** 코어 하나 = 4K MAC convolution accelerator + generic tensor accelerator. 코어 1 – 24개로 NPU 하나, NPU 최대 8개로 묶음.
- **메모리:** 코어마다 L1, 코어 넷이 L2(가까이 붙은 SRAM)를 나눠 쓴다. 코어 사이는 빠른 연결망이다.
- **generic tensor accelerator:** conv가 아닌 부분을 맡는다. TOSA 전체를 지원한다고 한다.
- **2026-05 개정:** 미리 양자화한 block 단위 자료형을 하드웨어 선택 사항으로 넣었다. 메모리 크기와 대역폭을 줄이려는 것이다. LLM을 표준 API로 돌리는 길을 넣었다.
- **우리와:** conv 가속기와 나머지 가속기를 나눈 점이 GEMM / ALU 분리와 같다. 차이는 나머지 가속기가 TOSA 전체를 덮는다는 점이다.

### 2.3 Ceva NeuPro-M

- **구성:** 엔진 하나 = 4K MAC 배열(2 – 16 bit 섞음) + Winograd 엔진 + sparsity 엔진 + 벡터 유닛(VPU) + 자체 제어기. 엔진 1 – 8개.
- **Winograd 엔진:** 3 × 3 conv의 곱셈 수를 줄이는 변환이다. 2배 빠르고 정확도 손실 0.5 % 미만이라 주장한다.
- **sparsity 엔진:** 0인 weight / activation을 건너뛴다. 최대 4배라 주장한다(분석 보고서는 0이 반일 때 약 2배).
- **VPU:** 완전히 프로그램 되는 벡터 프로세서다. 32 bit 부동소수점부터 2 bit까지. 새 연산을 여기서 한다.
- **컴파일러 CDNN:** 메모리 관리와 엔진 사이 부하 나누기를 한다.
- **우리와:** "엔진마다 제어기와 벡터 유닛"은 EVTA 여러 개 구성과 같은 생각이다. Winograd와 sparsity는 우리에게 없다.

### 2.4 Cadence Neo + NeuroEdge 130

- **Neo NPU:** 256 – 32K MAC을 코어 하나로. 1.25 GHz(7 nm)에서 최대 80 TOPS. AXI 폭 128 / 256 / 512.
- **NeuroEdge 130(2025-05):** NPU 옆에 두는 보조 프로세서다. Vision DSP에서 출발했다. MAC이 아닌 연산(ReLU, sigmoid, tanh 등)을 맡고, NPU에 명령을 내리는 제어 프로세서 역할도 한다. 다른 회사 NPU와도 짝지을 수 있다.
- **컴파일러 NeuroWeave:** TVM 기반이다. Cadence의 모든 AI IP에 하나의 SDK.
- **우리와:** "NPU + 제어 겸 나머지 연산 프로세서"는 EVTA + ARM CPU와 같은 꼴이다. 차이는 보조 프로세서가 NPU와 같은 칩 안에서 가깝게 붙는다는 점이다. TVM 기반이라는 점도 우리 뿌리(VTA)와 닿는다.

### 2.5 Expedera Origin

- **생각:** 층을 packet(신경망의 이어진 조각)으로 쪼개 실행 순서를 다시 짠다. 한 층을 끝내고 다음 층으로 가는 대신, 메모리 이동이 적은 순서로 여러 층의 packet을 섞는다.
- **주장:** 칩 밖 메모리 이동 75 % 이상 감소(작은 LLM), 이용률 60 – 90 %(쪽마다 수치가 다르다), 업계 보통 20 – 40 %.
- **소프트웨어:** 자체 stack이 모델을 분석해 packet으로 나눈다.
- **우리와:** tile 단위로 자르고 순서와 겹침을 정하는 우리 schedule과 같은 방향이다. 우리는 층 안에서만 하고, 층을 넘는 순서 바꾸기는 하지 않는다.

### 2.6 Quadric Chimera

- **생각:** 고정 회로 NPU가 아니라 프로그램 되는 프로세서 하나로 다 한다. fallback이 없다.
- **구성:** PE 배열(64 – 1,024개). PE마다 INT8 MAC 8 / 16 / 32개, 32 bit ALU, 레지스터 32개. 명령 흐름 하나가 배열 전체를 움직인다(2D SIMD). 7단 파이프라인.
- **메모리:** 두 단계 모두 소프트웨어가 관리하는 scratchpad다. cache가 없다.
- **소프트웨어:** Chimera Graph Compiler가 ONNX를 명령으로 바꾼다. 사용자가 C++로 연산을 쓸 수 있다.
- **주장:** 새 모델은 소프트웨어 갱신으로 지원한다. ConvNext에서 NPU + DSP 조합보다 28배(자기 측정).
- **우리와:** VTA의 "작은 명령 + ALU" 생각을 끝까지 민 형태다. 값은 면적당 성능이다(고정 회로보다 낮다는 반론이 있고, 검색에서 독립 비교는 찾지 못했다).

### 2.7 VeriSilicon VIP9000

- **구성:** NN 엔진(conv) + Tensor Processing Fabric(shuffle, 정규화, pool, LUT 등 conv 아닌 층) + PPU(프로그램 되는 병렬 유닛, OpenCL). 각 수를 따로 정한다.
- **소프트웨어 Acuity:** 변환, 양자화, 컴파일. 미리 컴파일한 binary 또는 OpenVX 코드(실행 때 JIT)로 낸다.
- **우리와:** 세 단(conv / 고정 후처리 / 프로그램 유닛)이 우리의 GEMM / store 쪽 후처리 / ALU와 같은 나눔이다.

## 3. 공통 구조와 갈리는 곳

### 3.1 공통

| 항목 | 상용 IP | EVTA |
|---|---|---|
| 큰 MAC 배열 | 있다. 1K – 32K | 있다. 1,024 |
| 생성 인자로 크기 조절 | 있다 | 있다(Makefile 스위치) |
| 코어 여러 개로 늘림 | 있다(NPX6 24, NeuPro-M 8) | 있다(EVTA 4개) |
| conv 뒤 고정 후처리(activation, pool, add) | 있다 | 있다(rq, store의 residual / pool) |
| 명령 흐름으로 움직임 | 있다 | 있다 |
| 컴파일러가 구성을 인자로 받음 | 있다(Vela `ethos-u85-512` 등) | 없다. bitstream 이름으로 판단 |
| 코어 가까운 메모리 + 함께 쓰는 메모리 | 있다(L1 / L2) | 일부. buffer는 있고 함께 쓰는 단은 DDR |
| weight 압축 | 있다(Ethos weight decoder) | 없다 |

### 3.2 갈리는 곳: 나머지 연산을 무엇으로 하나

| 방식 | IP | 좋은 점 | 나쁜 점 |
|---|---|---|---|
| 고정 회로 + CPU fallback | Ethos-U85 | 작고 전력이 낮다 | 새 연산은 CPU로 가서 느리다 |
| 나머지 전용 가속기 | NPX6, VIP9000 | 표준 연산 집합(TOSA)을 다 덮는다 | 면적 |
| 프로그램 되는 벡터 유닛을 엔진 안에 | NeuPro-M | 새 연산을 소프트웨어로 | 엔진마다 면적 |
| 옆에 둔 보조 프로세서 | Neo + NeuroEdge | NPU는 단순하게 둔다 | 두 블록 사이 데이터 이동 |
| 전부 프로그램 | Chimera | fallback이 없다 | MAC당 면적 |

- **EVTA:** 둘째와 셋째 사이다. ALU(명령으로 조합) + LUT + store 쪽 고정 후처리가 있다. DeiT에서 LayerNorm, softmax, GELU를 EVTA 안에서 한다.
- **약점:** ALU가 HLS이고 GEMM과 번갈아 돈다. ALU가 도는 동안 GEMM이 쉰다. 상용 IP는 나머지 블록이 MAC 배열과 따로 돈다.

### 3.3 최근에 더해진 것

| 흐름 | IP | EVTA |
|---|---|---|
| INT4, 섞인 bit | NPX6, NeuPro-M, Neo | 없다 |
| FP16 / BF16 | NPX6, Neo, VIP9000 | 없다 |
| 0 건너뛰기(sparsity) | NeuPro-M, NPX6 | 없다 |
| 층을 넘는 순서 바꾸기 | Expedera | 없다(층 안에서만) |
| LLM 지원(메모리 병목 대응) | NPX6, Expedera, Neo | 없다 |
| 표준 연산 집합(TOSA) | Ethos-U85, NPX6 | 없다(Glow 연산) |

## 4. EVTA에 주는 뜻

**이미 맞는 것.**
- 틀이 같다. GEMM 배열 + 후처리 + 명령 흐름 + 컴파일러.
- fallback을 줄이는 방향이 업계와 같다.

**차이가 큰 것(큰 순).**

| 차이 | 뜻 | 할 수 있는 일 |
|---|---|---|
| ALU가 GEMM과 번갈아 돈다 | 나머지 연산이 많은 모델(DeiT)에서 배열이 논다 | ALU를 RTL로 옮기고 GEMM과 따로 돌게 한다 |
| 하드웨어 구성을 이름으로 판단 | 구성이 늘면 컴파일러 / runtime이 못 따라간다 | 기능 레지스터 또는 기술 파일(Vela의 구성 인자처럼) |
| INT8 하나 | INT4면 같은 DSP로 곱셈 2배 | DSP 하나에 4 bit 곱셈 4개(검토만. 양자화 정확도가 먼저) |
| weight 압축 없음 | 큰 1 × 1 conv에서 weight LOAD가 병목 | load에 푸는 회로(검토만) |
| 층을 넘는 순서 없음 | 층 사이 DDR 왕복 | 작은 층 둘을 칩 안에서 잇기(chaining) |

**하지 않아도 되는 것.**
- LLM 지원. 메모리 대역폭이 한계인 일이고, ZCU102의 DDR로는 겨룰 수 없다.
- FP16. 대상 모델이 INT8로 충분하다.

## 5. 다음에 볼 것

1. **Arm Vela 소스.** 공개돼 있다. 명령 흐름의 꼴, 구성 인자, tile 나누기를 우리 것과 견준다. 가장 값이 크다.
2. **Ethos-U85 Technical Overview**(문서 102684). 블록별 설명이 있다.
3. **Quadric 문서**(Chimera processor databook). PE와 명령의 꼴.
4. **오픈소스 IP:** Coral NPU, Gemmini, NVDLA, pccx. 회로를 읽을 수 있다.

## 출처

- [Arm Ethos-U85 제품 쪽](https://www.arm.com/products/silicon-ip-cpu/ethos/ethos-u85)
- [Arm Ethos-U85 Technical Overview](https://documentation-service.arm.com/static/67b5b9e6fdbd9d54ee93e7d0)
- [Arm newsroom: Ethos-U85](https://newsroom.arm.com/blog/ethos-u85)
- [Vela 문서(CMSIS-Ethos-U)](https://github.com/ARM-software/CMSIS-Ethos-U/blob/main/documentation/doxygen/vela/src/main.md)
- [Synopsys ARC NPX6](https://www.synopsys.com/dw/ipdir.php?ds=arc-npx6)
- [Bigger, Faster and Better AI: Synopsys NPUs (SemiWiki)](https://semiwiki.com/eda/synopsys/312336-bigger-faster-and-better-ai-synopsys-npus/)
- [NPX6 NPU IP Accelerates Physical AI SoC Performance](https://www.edge-ai-vision.com/2026/05/npx6-npu-ip-accelerates-physical-ai-soc-performance/)
- [Ceva NeuPro-M 발표](https://www.ceva-ip.com/press/ceva-redefines-high-performance-ai-ml-processing-for-edge-ai-and-edge-compute-devices-with-its-neupro-m-heterogeneous-and-secure-processor-architecture/)
- [Linley: Ceva Tackles Unstructured Sparsity](https://www.ceva-ip.com/wp-content/uploads/Linley-Microprocessor-report-Ceva-Tackles-Unstructured-Sparsity_NeuPro-M.pdf)
- [Cadence Neo NPU](https://www.cadence.com/en_US/home/tools/ip/ai-ip-platform/neo-npu.html)
- [Cadence NeuroEdge 130](https://www.edge-ai-vision.com/2025/05/cadence-accelerates-physical-ai-applications-with-tensilica-neuroedge-130-ai-co-processor/)
- [Cadence AI IP Platform Tech Brief](https://www.cadence.com/en_US/home/resources/technical-briefs/ai-ip-platform-tb.html)
- [Expedera: packet 기반 구조 소개](https://www.expedera.com/blog/2024/06/14/expederas-packet-based-ai-processing-architecture-an-introduction/)
- [Expedera Origin Evolution](https://www.edge-ai-vision.com/2025/06/expederas-origin-evolution-npu-ip-brings-generative-ai-to-edge-devices/)
- [Quadric 구조](https://quadric.ai/architecture)
- [Quadric Chimera 개요(databook)](https://app.quadric.ai/docs/24.04/chimera-processor-databook/chimera-gpnpu-concept-overview)
- [The Fallacy of Operator Fallback (SemiWiki)](https://semiwiki.com/ip/345571-the-fallacy-of-operator-fallback-and-the-future-of-machine-learning-accelerators/)
- [VeriSilicon VIP9000](https://verisilicon.com/en/IPPortfolio/VivanteVIP9000)
- [Vivante NPU SDK(Acuity) 안내, Radxa](https://docs.radxa.com/en/cubie/a7a/app-dev/npu-dev/cubie_acuity_sdk)
