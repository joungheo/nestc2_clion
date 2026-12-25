# 문서 쓰는 규칙 (2026-11-30)

<style>table { border-collapse: collapse; } table, th, td { border: 1.5px solid #000 !important; } th, td { padding: 3px 6px; }</style>

`docs/` 아래 문서를 새로 쓰거나 고칠 때 따른다. 보고서·발표 자료로 옮겨 쓸 수 있게 하는 것이 목적이다.
처음 적용한 문서: [mobilenetv2_optimization.md](mobilenetv2_optimization.md), [resnet18_optimization.md](resnet18_optimization.md).

## 1. 표

| 규칙 | 예 |
|---|---|
| **표 폭은 문서(문장) 폭 안에.**<br>보고서에 넣을 때 문장 폭보다 넓으면 넣기 힘들다 | 열이 많으면 머리줄과 긴 칸을 여러 줄로 쓴다 |
| **내용을 너무 줄이지 않는다.**<br>긴 칸은 `<br>`로 여러 줄로 쓴다.<br>뜻 모를 약어나 각주로 빼지 않는다 | ② 24채널 → 32채널<br>(`-vta-pad-channels`) |
| **단위는 머리줄에만 쓰고, 칸에는 숫자만 쓴다.**<br>ms, %, GOPS, MHz 같은 단위를 칸에 반복하지 않는다 | 머리줄 1장 시간<br>ms, 칸 13.73 |
| **첫 열은 구성(장치·조건 이름)이다.**<br>비교하는 값은 그 뒤에 온다 | `DPU S`, `EVTA ×4`, `EVTA ×1` |
| **칸마다 세로 줄이 보이게 한다.**<br>제목 바로 밑에 아래 `<style>` 줄을 넣는다 | §1.1 |
| **표 바로 밑에 열의 뜻을 적는다.**<br>계산식, 측정 날짜, bundle·bitstream 이름도 여기에 둔다 | `GOPS = 0.658 GOP × fps` |
| **줄마다 단위가 다르면 단위 열을 둔다**(측정, 단위, 값 세 열).<br>후보의 예상처럼 칸마다 단위가 다른 글 칸은 칸에 단위를 쓰고 표 밑에 그렇다고 적는다 | GEMM 반복 / cycle / 1.0 |
| **값이 없는 칸은 비우거나 `–`로 쓴다.**<br>재지 않았으면 표 밑에 그 까닭을 적는다 | |
| **"a → b"는 같은 때 번갈아 잰 전후 값이다** | 24.30 →<br>**18.74** |

### 1.1 세로 줄 스타일

제목(`# ...`) 바로 다음 줄에 넣는다.

```html
<style>table { border-collapse: collapse; } table, th, td { border: 1.5px solid #000 !important; } th, td { padding: 3px 6px; }</style>
```

- CLion / VS Code 미리보기, HTML로 바꾼 파일에서 모든 칸에 테두리가 생긴다.
- GitHub / GitLab 웹은 `<style>`을 무시하지만 원래 테두리를 그린다.
- pandoc으로 Word(docx)를 만들면 `<style>`과 `<br>`이 쓰이지 않는다. Word로 만들 때는 그 형식에 맞게 다시 맞춘다.

### 1.2 보고서용 Word(docx)로 바꾸기

md는 브라우저 화면 폭을 따라 표 폭이 늘고 준다. Word는 종이 폭이 정해져 있어 표가 본문 폭에 맞는다.

```bash
utils/md2docx/md2docx.py docs/mobilenetv2_optimization.md          # -> docs/docx/mobilenetv2_optimization.docx
```

| 파일 | 하는 일 |
|---|---|
| `utils/md2docx/md2docx.py` | 표마다 열 폭 비율을 정하고(숫자는 끊기지 않게 가장 긴 숫자 폭, 글 칸은 남는 폭을 나눠 가짐), pandoc을 부른다. `-pdf`는 LibreOffice로 PDF도 만든다(결과를 보는 용도) |
| `utils/md2docx/br.lua` | pandoc 필터. 칸 안 `<br>`을 Word 줄바꿈으로, `<style>` 줄은 뺀다 |
| `utils/md2docx/reference.docx` | 스타일 기준 문서. A4, 여백 2 cm, 본문 10 pt, 표와 목록 9 pt, 코드 8.5 pt, 표 칸마다 테두리, 한글은 맑은 고딕(Malgun Gothic) |

- 필요한 것: `pandoc`(2.5에서 확인, `sudo apt install pandoc`), PDF를 볼 때 LibreOffice와 Carlito 글꼴(`fonts-crosextra-carlito`, Calibri와 글자 폭이 같다).
- 결과 docx는 `docs/docx/`에 둔다(이름은 md와 같다). 원본은 md이고, md를 고치면 docx를 다시 만든다. `-pdf`의 PDF는 보는 용도라 git에 넣지 않는다.
- 열이 10개쯤 되면 글 칸이 좁아져 여러 줄이 된다. 그래도 표는 본문 폭 안에 있다.

## 2. 성능 표

**성능 비교 표의 열 순서:**

| 구성 | 클럭당 op<br>(MAC) | 클럭<br>MHz | peak<br>GOPS | 가동률<br>% | 1장 시간<br>ms | fps | GOPS | top-1 %<br>float → int8 | 기준 대비<br>% |
|---|---|---|---|---|---|---|---|---|---|

- **클럭당 op와 MAC을 구별한다.** MAC(곱하고 더하기) 하나는 2 op다.
  - AMD DPU B4096은 클럭당 4,096 op = 2,048 MAC다.
  - EVTA 하나(16 × 16)는 512 op = 256 MAC다. EVTA 4개는 2,048 op = 1,024 MAC다.
- **1장 시간은 진짜 1장의 시간만 쓴다.** 한 장을 넣고 결과가 나올 때까지의 시간이다.
  - 처리량을 장 수로 나눈 값은 쓰지 않는다.
  - EVTA 4개는 구성 이름(`EVTA ×4`)으로 4장을 동시에 돈다는 것을 보인다. 그래서 fps = 4 × 1000 / 1장 시간이다.
- **fps와 GOPS는 열을 나눈다.** `11.0 (41)`처럼 한 칸에 두 값을 넣지 않는다.
- **GOPS = 모델 1장의 GOP × fps다.** GOP는 `run_prof.sh`가 찍는 값을 쓴다: Resnet18 3.700, Resnet50 / Resnet50Tv 8.178, VGG16 0.630, MobileNetV2 / MobileNetV2Tf 0.658, DeiT 2.182.
- **멀티 EVTA의 두 GOPS를 구별한다.**
  - busy union은 EVTA가 일한 시간만 센다(`_sysprof`).
  - 그림 기준은 CPU 일까지 든 시간이다(`_sys`, `perf_record.sh`).

## 3. 정확도

- **성능 표에는 항상 정확도를 넣는다.** float → int8 top-1과 데이터셋을 쓴다(예: ImageNet val 50,000, ImageNetV2 10,000).
- **정확도를 거의 유지하면서 빨라졌다는 것을 보인다.**
  - 속도 단계에서 출력 byte가 같았으면 그 근거(conv dump, `EVTA_RES_CHECK`)를 적는다.
  - 정확도가 바뀐 단계는 따로 줄을 둔다.
- **float에서 얼마나 떨어졌는지(%p)를 함께 쓴다.** 셀은 `58.16 → 55.67<br>(−2.49)` 꼴, 헤더에 `top-1 float → int8<br>% (%p)`.
- **출력이 같으면 다시 재지 않고 잰 값을 쓴다(2026-12-05).** 알고리즘, 코드, bitstream이 바뀌어도 출력 byte가 같으면(conv dump, 출력 hash) 앞서 잰 값이 그대로다.
  - 판마다 쓰지 않는다. 표에서 모든 판이 같으면 모델당 한 번(열 하나, 판이 행이면 표 아래 한 줄) 쓴다.
  - 출력이 다른 판(예: p2c2 x 제한 −127)은 값을 빌리지 않고 "안 잼"으로 쓴다.
  - 값의 출처: `vtabundles_xcmpl/hw/script/accuracy.txt`.
- **DPU와 견줄 때는 int8 top-1과 float 대비 손실을 둘 다 쓴다.** 불리한 값도 그대로 쓴다.
  - 예: MobileNetV2Tf int8은 68.43 대 67.67 %로 높지만, 손실은 −3.37 대 −2.46 %p로 크다.

## 4. 문서 앞부분

- **최적화 문서의 맨 앞에는 "목표와 지금 결과" 절을 둔다.**
- 목표는 세 가지다.
  1. **모델 1개 개발.** MobileNetV2와 Resnet18 두 개를 최적화해 개발했다. Resnet50, VGG16, DeiT-tiny 등 다른 모델도 어느 정도 최적화했다.
  2. **600 GOPS 달성.** Resnet18 EVTA 4개로 642 GOPS(그림 기준), 610.4 GOPS(busy union)다.
  3. **같은 ZCU102의 AMD DPU보다 5 % 더 좋게.** MobileNetV2Tf EVTA 4개 291.4 fps로 DPU S의 108 %다.
- 그 절에는 처음과 지금을 견주는 짧은 표(fps, GOPS, 정확도)와 강조할 점, 불리한 점을 둔다.

## 5. 그 밖

- 문서는 한국어로 쓴다. 용어와 약어는 처음 나올 때 짧게 풀어 쓴다.
- 날짜는 `2026-11-30` 또는 같은 해 안에서 `11-30`으로 쓴다.
- **판(bitstream, 실행 파일, 단계)은 날짜로 부르지 않고 기호로 부른다**(2026-12-08). 예: "12-07 판", "지금(12-08)", "single 기본 12-08" 대신 "K2 판", "2b 판", "g2b", "(single 기본)", "(이전 single 기본)". 날짜는 언제 했는지 알려 주는 정보로만 괄호나 절 제목에 둔다.
- **이름**(2026-12-23): 전체 기술(컴파일러, 커널 라이브러리, runtime, 드라이버, 하드웨어의 다섯 층)은 **Vertune(벌튠)**, 그중 하드웨어 NPU IP만 **SAVTA**라고 쓴다. ETRI의 원래 것은 EVTA다. 새로 만드는 파일(그림, 문서, 스크립트)의 이름에는 evta 대신 savta를 쓴다(2026-12-24, 예: `docs/figs/savta_11_systolic_gemm.svg`). 이미 있는 코드와 파일 이름, 옵션, 환경 변수는 EVTA 그대로 두고, 이미 쓴 문서는 고칠 때 맞춘다.
  - 예: "Vertune의 다섯 층", "Vertune 컴파일러", "SAVTA의 LUT / BRAM / DSP", "SAVTA bitstream".
- **신경망의 층은 "layer"라고 쓴다**(2026-12-25). 예: "layer 사이", "다음 layer", "깊은 layer". 이미 쓴 문서의 "층"은 고칠 때 맞춘다.
- 다른 문서는 상대 링크(`[evta_dpu_compare.md](evta_dpu_compare.md) §1`)로 가리킨다.
- **결과를 적으면 그 결과를 다시 내는 명령을 같이 적는다**(2026-12-19). 표나 수치 가까이에 빌드, simulation 시험, 보드 시험, 보고서에서 값을 뽑는 명령을 code block으로 둔다. 읽는 사람이 그대로 돌려 같은 결과를 볼 수 있어야 한다.
  - 명령에 쓰는 스크립트는 git에 둔다(`scripts/`, `rtl/tb/`, `vtabundles_xcmpl/hwtest/` 등). 빌드 dir이나 보드의 개인 dir에만 있는 스크립트를 가리키지 않는다.
  - 걸리는 시간과, 어느 컨테이너 / 보드에서 돌리는지를 주석으로 적는다.
