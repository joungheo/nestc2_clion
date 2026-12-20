# single IP의 새 이름: 후보, 내세울 방법, VTA 계열 조사

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

이 저장소의 single IP(코드에서는 EVTA로 부른다)에 바깥에 낼 새 이름을 붙이려고 세 가지를 정리했다.
- 왜 이름을 달리하는가 (§1)
- 이름 후보와 권하는 것 (§2)
- 이름과 논문에서 내세울 방법들 (§3)
- 이미 있는 VTA 변형들의 이름과 특징 (§4)

**상태.** 2026-12-20에 이름을 **SAVTA**(Systolic Array VTA)로 정했다. §2의 후보 표에는 없던 이름이고, 계보형(SVTA와 같은 뜻)이다. [resnet50_optimization.md](resnet50_optimization.md)부터 이 이름으로 적는다. 상표와 논문 이름이 겹치는지는 찾지 않았다(§5).

## 1. 왜 이름을 달리하는가

| 항목 | ETRI EVTA | 이 single IP |
|---|---|---|
| 뒤처리 경로 | out buffer → inp buffer로 SRAM 안에서 되돌림<br>(MOV, `gemm_from_output`) | 되돌리는 선이 없음.<br>STORE가 DRAM에 쓰면서 residual 더하기와 max pool을 함 |
| GEMM | HLS 곱셈 루프 16 × 16 | RTL systolic 배열 32 × 32<br>(입력 블록 짝 + DSP 하나에 곱 둘) |
| 클럭 | 하나 | 둘: 밖 403 MHz, GEMM 580 MHz(비동기) |
| 구현 | HLS | fetch, load, compute, store, GEMM 모두 RTL. HLS 블록 없음 |
| VTA에서 남은 것 | 명령 형식, token 큐, runtime 뼈대 | 명령 형식의 틀과 token 큐 구조 |

- ETRI EVTA의 특징인 되돌리는 선은 NEST-C 논문 §4.4와 Figure 4에 있다. 코드와 비교한 것은 [vta_to_evta_diff.md](vta_to_evta_diff.md) §2.2다.
- 같은 이름을 쓰면 읽는 사람이 그 구조로 이해한다. 구조가 반대이므로 이름을 달리한다.

## 2. 이름 후보

| 종류 | 후보 | 뜻 | 장점 | 약점 |
|---|---|---|---|---|
| 계보형 | SVTA | Systolic VTA | 무엇이 바뀌었는지 바로 보임 | "VTA의 변형"으로 읽힘.<br>EVTA와 한 글자 차이 |
| 계보형 | VTA-S32 | systolic 32 × 32 | 규격이 이름에 있음 | 크기를 바꾸면 이름이 틀림 |
| 특징형 | DCS | Dual-Clock Systolic | 구조의 핵심 둘을 담음 | 약어가 흔함 |
| 특징형 | SFA | Store-Fused Accelerator | 가장 새로운 기여를 내세움 | 한 기능만 대표함 |
| 상표형 | **Maek (맥, 脈)** | systolic의 어원이 심장 수축(systole),<br>맥은 그 박동 | 짧고 한국어 뿌리,<br>구조와 뜻이 닿음 | 발음 표기를 정해야 함 |
| 상표형 | Pulse | 같은 뜻의 영어 | 누구나 읽음 | 너무 흔해 검색과 상표가 어려움 |
| 상표형 | Weft / Braid | load · GEMM · store를 겹쳐 짜는 것 | runtime의 겹치기를 대표 | 하드웨어 구조가 안 보임 |
| 상표형 | Gyeop (겹) | 겹치기 | 한국어, 핵심 방법 | 영어권 발음이 어려움 |

**권하는 것:** Maek. 부제는 "a dual-clock systolic int8 NPU with store-side fusion, on the VTA instruction set" 정도다.

- **계보형을 피하는 이유.** VTA 계열은 대부분 컴파일러 이식이나 검증 연구이고(§4), TVM은 VTA를 deprecate했다. 그 이름을 앞에 달면 그 무리의 하나로 읽힌다.
- **그래도 VTA는 밝힌다.** 명령 형식과 vtalib의 뼈대가 VTA(Apache 2.0)에서 왔다. 부제와 논문의 관련 연구에 적는다.
- **코드 안의 이름은 바꾸지 않는다.** `EVTA_*` 환경 변수, 파일 이름, bitstream 이름이 수백 곳이다. 바깥에 내는 이름(논문, 발표, IP 소개)만 새 이름으로 하고, 문서 첫머리에 "코드에서는 EVTA로 부른다"고 적는다.

## 3. 내세울 방법들

Resnet50Tv 1장 632 → 9.97 ms, DPU S의 125 %를 LUT 89 %로 낸 방법들이다. 굵은 것이 이름과 논문에서 앞세울 만하다. 단계마다의 시간과 재현 명령은 [resnet50_optimization.md](resnet50_optimization.md), 자원은 [evta_resource_shrink.md](evta_resource_shrink.md)에 있다.

### 3.1 하드웨어

| 번호 | 방법 | 내용 | 문서 |
|---|---|---|---|
| 1 | systolic GEMM | HLS 곱셈 루프를 weight가 머무는 RTL 배열로. 400 MHz | [evta_systolic.md](evta_systolic.md) |
| 2 | 쓰면서 requantize | int8로 줄이는 일을 GEMM이 out에 쓸 때. bias도 첫 GEMM에 | [evta_isa_ext.md](evta_isa_ext.md) |
| 3 | RTL DMA | load / store를 RTL로, HP 포트 둘로 나눠 읽고 씀 | [evta_dma.md](evta_dma.md) |
| 4 | **GEMM만 빠른 클럭에** | 밖 403, GEMM 580 MHz. 버퍼 BRAM이 클럭 경계 | [evta_gemm_2clk.md](evta_gemm_2clk.md) |
| 5 | **32 × 32 GEMM** | 입력 블록 짝 + DSP 하나에 곱 둘. 41.3 → 21.3 ms | [evta_gemm_32x32.md](evta_gemm_32x32.md) |
| 6 | **STORE에서 합치기** | residual 더하기와 max pool을 store DMA가 DRAM에 쓰면서 함 | [evta_store_residual_guide.md](evta_store_residual_guide.md) |
| 7 | 자원 줄이기 | weight 버퍼 절반, 얇은 연결, ALU 경로 하나 + 세우기.<br>LUT 69.7k → 47.7k | [evta_resource_shrink.md](evta_resource_shrink.md) |

### 3.2 runtime과 컴파일러

| 번호 | 방법 | 내용 | 문서 |
|---|---|---|---|
| 8 | 층 사이를 EVTA 배치 그대로 | transpose 없이 넘기고 conv + residual + relu + pool을 한 호출로 | [evta_fusion_rules.md](evta_fusion_rules.md) |
| 9 | 기록 / 재생 | 첫 호출의 명령을 기록하고 다음부터는 복사본만 돌림 | [evta_runtime_aot.md](evta_runtime_aot.md) |
| 10 | **token을 앞당겨 겹치기** | 다음 입력 LOAD 두 블록 앞서 보내기, STORE ping-pong, out 두 page,<br>weight 고리, run 잇기, run 끝의 STORE를 다음 run과 겹치기.<br>15.2 → 9.8 ms의 대부분 | [evta_overlap_code_review.md](evta_overlap_code_review.md) |
| 11 | 첫 conv 묶기 | 7 × 7 stride 2를 채널로 접어 4 × 1로 | [resnet18_optimization.md](resnet18_optimization.md) |
| 12 | conv schedule 탐색 | 모양마다 tile과 thread를 보드에서 찾음 | [evta_sched_search.md](evta_sched_search.md) |

- **새로움의 순서**([paper_related_work.md](paper_related_work.md) §2의 평가): 6번(중간), 4번과 10번(약 – 중간).
- **내세울 문장:** "systolic GEMM을 따로 빠른 클럭에 두고, 뒤처리를 STORE에 합치고, token으로 겹쳐 같은 MAC 수의 DPU보다 빠르고 작다."
- **후보와의 대응:** Maek / Pulse는 1번과 4번, SFA는 6번, Weft / Gyeop은 10번을 대표한다.

## 4. VTA 계열 조사

**조사 방법과 한계.** 2026-12-19 웹 검색 11번이다. 검색 결과의 요약과 초록만 봤고 논문 본문은 읽지 않았다. "찾지 못했다"는 없다는 증명이 아니다.

| 이름 | 누가, 언제 | 무엇을 바꿨나 | 우리와 |
|---|---|---|---|
| VTA (원본) | UW, Moreau 외, 2018 | GEMM + tensor ALU, load / compute / store 큐와 token,<br>두 단계 명령(명령 + uop). GEMM은 reduction tree.<br>"systolic으로 바꿀 수 있다"고 적음 | 뿌리 |
| VTA Chisel 판 | TVM 커뮤니티,<br>2019 ~ 2021 | HLS 대신 Chisel RTL, 시뮬레이터(tsim), pipelined ALU,<br>DE10-Nano / Intel OpenCL 지원 | 이름은 그대로 VTA |
| 이름 없음<br>(Intel) | Banerjee 외,<br>arXiv 2111.15024, 2021 | ALU / GEMM 완전 pipeline(ResNet-18 cycle 4.9배 감소),<br>8 bit 원소별 곱 명령(depthwise용),<br>pad 값을 고르는 LOAD(max pool용), 넓은 메모리 버스 | **가장 가까운 선행 작업.**<br>ALU MUL, pipelined ALU가 겹침.<br>반드시 인용하고 비교 |
| Transprecision<br>VTA overlay | arXiv 2004.10854, 2020 | 정밀도, batch, FPGA 종류를 자동 탐색 변수로 | 겹치지 않음 |
| EVTA | ETRI, NEST-C<br>(ETRI Journal 2024) | 명령 256 bit, uop 64 bit, binary GEMM,<br>out → inp 경로(MOV), 여러 EVTA가 DRAM 공유. HLS | 출발점. 구조는 §1 |
| Stand-Alone VTA | Faure-Gignoux 외,<br>arXiv 2509.19790, 2025 | TVM 없이 쓰는 Python 컴파일러. 동기는 인증.<br>하드웨어는 그대로 | 겹치지 않음 |
| YOLO-NAS on VTA | arXiv 2604.24455, 2026 | 위 컴파일러를 int8 ONNX까지 확장,<br>SRAM을 넘는 연산을 자동으로 나눔 | 컴파일러 쪽 |
| VTA on<br>Flow-in-Cloud | ACM 2021 | 여러 FPGA에 VTA | 겹치지 않음 |
| VTA FPGA cluster | arXiv 2305.18332, 2023 | Zynq-7000 / UltraScale+ 묶음에 VTA 분산 | 겹치지 않음 |
| 3LA의 VTA | arXiv 2408.15429 | VTA를 형식 모델(ILA)로 써서 컴파일러 매핑 검증 | 검증 연구 |

- **이름 규칙.** 접두사 한 글자(EVTA)거나 이름을 붙이지 않는다. 성능을 내세운 것은 Intel 논문 하나다.
- **EVTA의 E.** 무엇의 약자인지 검색에서는 찾지 못했다.
- **"VTA++".** Intel의 TVM 발표 제목으로 있었다는 기억이 있으나 검색에서 확인하지 못했다.
- **찾지 못한 것.** systolic GEMM을 넣은 VTA, 두 클럭 VTA, STORE에서 뒤처리를 하는 VTA, RISC-V SoC나 ASIC으로 만든 VTA.
- **Intel 논문과의 차이로 쓸 것.** 보드 실측(그쪽 요약은 cycle 수), 두 클럭, 32 × 32, STORE 합치기, token 배치.

## 5. 남은 일

1. ~~이름을 정한다.~~ SAVTA로 정했다(2026-12-20).
2. 정한 이름의 상표(KIPRIS, USPTO)와 논문 / 제품 이름이 겹치는지 찾는다.
3. Intel 논문(2111.15024) 본문을 읽고 우리 수치와 비교할 항목을 정한다.
4. 문서 첫머리들에 "바깥 이름 / 코드 이름" 한 줄을 넣는다.

## 6. 출처

- [VTA 원 논문, arXiv 1807.04188](https://arxiv.org/pdf/1807.04188) · [VTA 발표](https://tvm.apache.org/2018/07/12/vta-release-announcement) · [VTA 문서](https://tvm.apache.org/docs/topic/vta/index.html) · [tvm-vta log](https://apache.googlesource.com/tvm-vta/+log)
- [A Highly Configurable Hardware/Software Stack for DNN Inference Acceleration, arXiv 2111.15024](https://arxiv.org/abs/2111.15024)
- [Agile Autotuning of a Transprecision Tensor Accelerator Overlay, arXiv 2004.10854](https://arxiv.org/pdf/2004.10854)
- [NEST-C, ETRI Journal 2024](https://onlinelibrary.wiley.com/doi/10.4218/etrij.2024-0139)
- [Open-source Stand-Alone VTA, arXiv 2509.19790](https://arxiv.org/pdf/2509.19790) · [YOLO-NAS on the VTA, arXiv 2604.24455](https://arxiv.org/pdf/2604.24455)
- [Implementing VTA on Flow-in-Cloud](https://dl.acm.org/doi/10.1145/3468081.3471121) · [FPGA cluster, arXiv 2305.18332](https://arxiv.org/pdf/2305.18332)
- [Generation of Compiler Backends from Formal Models of Hardware, arXiv 2408.15429](https://arxiv.org/pdf/2408.15429)
