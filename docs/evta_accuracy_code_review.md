# 정확도 개선 코드 리뷰: residual 덧셈 반올림 보정, calibration 그림 고르기, AdaRound와 보드 흉내

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

[evta_accuracy.md](evta_accuracy.md) §9 – 11과 [evta_model_zoo.md](evta_model_zoo.md) §6이 무엇을 왜 했고 얼마나 올랐는지를 적는다. 이 문서는 그 일을 한 코드를 다룬다.
- commit 셋(`e22ebfb`, `0d1e99e`, `8daff41`)과 그 뒤 작업 트리에 더한 것(TF-slim / MXNet 구조, GPU, 흉내의 int8 지점)
- 하드웨어와 vtalib는 바뀌지 않았다. 컴파일러 옵션 하나와 PC 스크립트들이다. bundle은 weight 파일만 바뀐다

float에서 int8로 가며 잃는 top-1이 ResNet50 / 101 / 152에서 −0.86 / −2.26 / −2.43 %p였다(ResNet152는 처음에 52 %). 이 기간에 **−0.22 / −0.29 / −0.32 %p**가 됐다(DPU −0.1 / −0.8 / −2.18 %p). Resnet18은 −1.97 → −0.25 %p다(scale 방식을 ResNet50과 같게 바꾼 것 포함, [evta_accuracy.md](evta_accuracy.md) §11.0).

기능마다 다음을 적는다.
- 무엇을 왜 넣었나
- 어느 파일, 어느 함수인가
- 핵심 코드
- 어떻게 맞는지 확인했나(다시 돌리는 명령 포함)
- 리뷰에서 본 위험

**읽는 법.**
- 코드 위치는 `파일:줄`이다. 작업 트리(2026-12-21)의 줄 번호다.
- 줄임말:
  - `E/` = `vtabundles_xcmpl/imagenet_eval/`
  - `S` = `lib/Backends/VTA/VTASave.cpp`
- 용어:
  - **scale** = int8 값 1이 나타내는 실수 크기. 이 backend에서는 2의 거듭제곱이다.
  - **requantize(RQ)** = 32비트 합을 오른쪽으로 shift하고 반올림해 int8로 만드는 것.
  - **epilogue** = conv 한 번의 호출이 STORE 전에 하는 뒤처리(덧셈, RQ, clip). bundle `.cpp`에 `VTAEpilogue` 표로 나온다.
  - **흉내** = bundle의 int8 계산을 PC에서 torch로 따라 한 것. AdaRound는 그 위에서 weight를 고른다.
  - **calibration 그림** = scale을 정하거나 AdaRound가 층 출력을 견주는 데 쓰는 그림. 평가 그림과 겹치지 않는다.
- 리뷰 의견의 무게:
  - **상**: 틀린 결과(정확도 손실)가 조용히 날 수 있다.
  - **중**: 지금은 맞지만 규칙이 코드 밖(주석, 이름, 사람의 기억)에만 있다.
  - **하**: 정리할 것.

## 0. 한눈에

**구성.** ZCU102, single 기본 bitstream `_cr_fr`, ImageNet val 50,000장, 4코어. 모든 줄에서 실행 파일과 1장 시간이 같다(weight 파일만 다름).

| 기능 | commit | 바꾼 곳 | ResNet50<br>(%) | ResNet101<br>(%) | ResNet152<br>(%) | Resnet18<br>(%) | 위험 |
|---|---|---|---|---|---|---|---|
| float | – | – | 76.15 | 76.45 | 76.78 | 70.68 | – |
| (시작) | – | – | 75.29 | 74.19 | 52.16 | 68.71 | – |
| 폭주하는 calibration 그림 빼기<br>`calib_trim.py` (§1) | `e22ebfb` | PC 스크립트 | – | – | 74.35 | – | 중 2 |
| residual 덧셈 반올림 보정<br>`-vta-res-round-comp` (§2) | `e22ebfb` | 컴파일러 `VTASave.cpp`,<br>`gen_calib_bundle.sh` | 75.56 | 75.02 | 75.01 | 68.98 | 중 2, 하 1 |
| 층별 비교 `layer_cmp.py` (§3) | `e22ebfb` | PC 스크립트 | – | – | – | – | 중 2 |
| AdaRound `adaround.py`와<br>보드 흉내 (§4 – 5) | `8daff41`,<br>작업 트리 | PC 스크립트,<br>`gen_calib_bundle.sh` `ONNX=` | **75.93** | **76.16** | **76.46** | 69.96 | 상 2, 중 4, 하 3 |
| Resnet18의 scale을 KL + pow2-mse로<br>(`gen_calib_bundle.sh`, 새 실행 파일) + AdaRound | 작업 트리 | 스크립트 옵션 | – | – | – | **70.43** | 중 1 (§4.5) |
| 써 보고 넣지 않은 것 (§6)<br>scale 탐색, bias 보정 | `0d1e99e` | PC 스크립트 | 이득 없음 | – | – | – | – |

- Resnet18(`Resnet18Test`, MXNet 모델)은 이 Dir의 평가 셋(ImageNetV2)이 아니라 다른 셋 모델과 같은 ImageNet val로 잰 값이다(`PNG=<val dir>`).
- 다시 재기(보드, `vtabundles_xcmpl`): `sudo /bin/sh -c "imagenet_eval/eval_board.sh hw/<Dir>/<exe> <tag> 50000"`. 모델별 명령은 [evta_accuracy.md](evta_accuracy.md) §9.3, §11.2에 있다.

## 1. 폭주하는 calibration 그림 빼기 (`E/calib_trim.py`, `e22ebfb`)

**왜.** TF-slim ResNet152는 calibration 그림 200장 중 15장에서 block3의 activation이 다른 그림의 20 – 40배였다. scale이 그 그림에 맞춰져 나머지 그림은 127단계 중 7 – 20단계만 썼다(top-1 52 %).

**어떻게.** 그림마다 모든 Relu 출력의 최댓값을 구한다. 텐서별로 그림들의 중앙값을 내고, 최댓값이 중앙값의 3배를 넘는 텐서가 10 %를 넘는 그림을 뺀다.

`E/calib_trim.py:28`:
```python
M = np.array(M)                                        # [그림][Relu 텐서] = 최댓값
share = (M > F * np.median(M, axis=0)).mean(axis=1)    # F = 3
drop = share > S                                       # S = 0.1
```

**확인.** ResNet152: 200장 중 15장을 빼고 profile을 다시 만들어 52.16 → 74.35 %(보드 50,000장). ResNet50은 빠지는 그림이 없다. AdaRound의 1,112장에서는 ResNet101이 71장, ResNet152가 79장 빠진다.

| # | 무게 | 의견 |
|---|---|---|
| 1-1 | 중 | 3배, 10 %는 ResNet152 한 모델에서 정한 값이다. 다른 모델에서 정상 그림을 빼거나 폭주 그림을 남겨도 알리는 것이 없다. 빠진 그림 수를 출력하므로 그 수(지금 7 %)를 보고 판단해야 한다 |
| 1-2 | 중 | 폭주의 원인(모델이 그 그림에서 왜 그런 값을 내는지)은 보지 않았다. 실제 입력에도 그런 그림이 오면 그 그림의 결과는 포화로 틀린다. 평가 50,000장에는 그런 그림도 들어 있고 그 손실은 정확도 값에 포함돼 있다 |

## 2. residual 덧셈 반올림 보정 (`-vta-res-round-comp`, `e22ebfb`)

**왜.** conv와 residual 덧셈이 한 호출로 합쳐지면 반올림을 두 번 한다. conv의 shift에서 한 번(반 올림, bias에 2^(shift−1)), 덧셈 뒤 RQ에서 한 번(0에서 먼 쪽). 두 번째 반올림에 들어가는 합은 소수 bit가 k개뿐이라 정확히 .5인 값이 많고, relu가 음수 쪽을 잘라 양수 쪽 올림만 남는다. 블록마다 출력 0.25단계(k = 1)가 위로 치우치고 residual 길을 따라 쌓인다.

**어떻게.** 합쳐진 conv의 반올림 항을 2^(shift−1)에서 2^(shift−1−b)만큼 줄인다(b = 덧셈에서 conv 쪽의 왼쪽 shift). b = 0이면 conv는 버림이 되고, 두 shift가 합쳐 정확한 값을 한 번 반올림한 것과 같다: floor((floor(y) + 2^(k−1)) / 2^k) = floor(y / 2^k + 1/2).

`S:1358` `convRoundHalf`:
```cpp
int32_t half = shift >= 1 ? (int32_t)1 << (shift - 1) : 0;
if (vtaResRoundComp && half) {
  auto *fu = ctx->getFusion(Inst);
  if (fu && fu->relu && fu->residual) {
    int b = -1, k = 0;
    bool ok = true;
    for (auto &s : fu->steps) {
      if (s[0] == 1 && b < 0) {            // VTA_EPI_ADD: (v << b) + (t << c), no multiplier
        ok = ok && s[4] == 0;
        b = s[2];
      } else if (s[0] == 2 && b >= 0) {    // VTA_EPI_RQ after the add
        k += s[2];
      } else if (s[0] != 3) {              // anything but a clip: not this form
        ok = false;
      }
    }
    if (ok && b >= 0 && k >= 1 && shift - 1 - b >= 0)
      half -= (int32_t)1 << (shift - 1 - b);
  }
}
```

- bias 값만 바뀐다. bundle `.cpp`는 주석 한 줄(옵션 값)만 다르고 실행 파일은 그대로다.
- relu가 없으면 하지 않는다(0에서 먼 쪽 반올림이 대칭이라 치우침이 없다: MobileNetV2의 덧셈).
- 옵션은 기본 꺼짐이다. `gen_calib_bundle.sh`가 `Resnet50TvTest`(`gen_tvzoo_bundle.sh`의 모델 포함)에 넣는다. `Resnet18Test`는 명령에 직접 붙인다.

**확인.**
- PC 흉내(`E/res_round_emu.py`, val 20,000장): 보정 없는 흉내 75.37 % = 보드 75.33 %, 보정 75.73 % = 보드 75.73 %.
- 보드 50,000장: 표 §0의 줄. 속도는 다시 재서 같았다.
- 보정 전후 bundle 비교: `.cpp`의 주석 아닌 줄 0개 다름, weight 파일 ResNet50 16,830 byte / Resnet18 1,703 byte 다름.

| # | 무게 | 의견 |
|---|---|---|
| 2-1 | 중 | b = 0일 때만 정확한 반올림과 같다. b ≥ 1(conv 쪽이 더 거친 scale)에서는 평균 치우침만 맞춘 것이고 값마다는 다르다. ResNet50의 k ≥ 1 블록 11개 중 b ≥ 1의 수는 세지 않았다 |
| 2-2 | 중 | 옵션이 Dir마다 스크립트에서 켜진다. 꺼진 채로 만든 bundle도 오류 없이 돌고 정확도만 0.3 – 0.8 %p 낮다. bundle `.cpp` 머리 주석의 `-vta-res-round-comp=` 값으로만 알 수 있다. ImageNetV2로 재는 `Resnet50Test`, RQ를 두 번 하는 형태(§4.3)에는 적용 / 측정하지 않았다 |
| 2-3 | 하 | step 종류를 숫자(1, 2, 3)로 견준다. vtalib의 `VTA_EPI_*` enum과 같은 값이라는 것이 주석에만 있다. SHL step(4)이 있으면 `ok = false`로 빠진다(Resnet18 stage1의 첫 블록) |

## 3. 층별 비교 (`E/layer_cmp.py`, `e22ebfb`)

**왜.** int8 계산이 어느 층에서 float과 벌어지는지, 그리고 bundle이 층마다 쓰는 activation scale이 무엇인지 알아야 했다. scale은 bundle `.cpp`에 shift로만 나온다.

**어떻게.** 보드에서 그림 한 장의 conv 출력 dump(`EVTA_DUMP_CONV`)를 받는다. dump마다 float ONNX의 텐서 중 모양이 같고 상관계수가 가장 큰 것을 짝으로 삼고, 최소제곱으로 scale을 맞춘다.

`E/layer_cmp.py:29`:
```python
q = b.reshape(C // 16, H, W, 16).transpose(0, 3, 1, 2).reshape(C, H, W).astype(np.float32)   # EVTA 배치 -> CHW
c = float(np.corrcoef(q.ravel(), f.ravel())[0, 1])
if best is None or c > best[0]:
    sc = float((q * f).sum() / max((q * q).sum(), 1e-9))
```

- 출력의 `(2^-4.01)` 값을 흉내 스크립트들이 반올림해 그 텐서의 scale 지수로 읽는다.
- 2026-12-21: NHWC 입력 모델(Resnet18)은 RGB 0 – 255를 넣는다. MXNet의 `BatchNormalization`은 `spatial = 0` 속성을 지우고 돌린다(onnxruntime이 conv에 합치지 못하면 위치별 통계를 요구한다).

**확인.** 네 모델에서 짝을 못 찾은 dump 0개, 같은 텐서가 두 번 짝지어진 것 0개, 상관계수 0.5 아래 0개(ResNet50 0.99대, Resnet18 0.89 – 0.998).

| # | 무게 | 의견 |
|---|---|---|
| 3-1 | 중 | 짝은 모양과 상관계수로만 정한다. 모양이 같은 텐서가 많은 망(ResNet의 같은 stage)에서 틀린 짝이 나와도 오류가 없다. 틀리면 그 텐서의 scale이 흉내에서 빠지거나 틀리고, 흉내와 보드가 어긋나는 것으로만 드러난다(§5의 비교가 잡는다) |
| 3-2 | 중 | scale을 그림 한 장의 맞춤값에서 읽고 지수로 반올림한다. Resnet18은 2^−4.15, 2^−5.19처럼 정수에서 0.2 가까이 벗어난 줄이 있다. 컴파일러가 bundle에 scale을 직접 적어 주면(주석으로) 이 추정이 필요 없다 |

## 4. AdaRound (`E/adaround.py`, `8daff41` + 작업 트리)

**왜.** §2 뒤에 남은 손실(−0.59 / −1.43 / −1.77 %p)은 scale을 바꿔도(§6) 줄지 않았다. weight를 가까운 격자로 반올림하면 weight마다의 오차가 층 출력에서 같은 쪽으로 쌓일 수 있다. 올림 / 내림을 층 출력이 float과 가장 가깝게 되도록 같이 정하면 scale과 하드웨어를 그대로 두고 줄일 수 있다.

### 4.1 한 층의 최적화

`E/adaround.py:185` (층마다, 그래프 순서):
```python
Xq, Xf = xin(True), xin(False)                 # 이 층의 입력: 양자화된 망 / float 망 (calibration 그림 전체)
T = batched(lambda x: act(f(x, w0)), Xf)       # 목표: float 입력, float weight의 출력 (relu가 붙으면 그 뒤)
fl = torch.floor(w0 / s); rest = w0 / s - fl   # s = 이 층의 weight scale
V = torch.nn.Parameter(-torch.log(1.2 / (rest.clamp(0.01, 0.99) + 0.1) - 1))     # 시작: h(V) = rest (float weight 그대로)
h = lambda: torch.clamp(torch.sigmoid(V) * 1.2 - 0.1, 0, 1)
wsoft = lambda: torch.clamp(fl + h(), -127, 127) * s
for it in range(iters):
    idx = torch.randint(0, len(Xq), (bs,), device=Xq.device)                      # bs = 32
    rec = ((act(f(Xq[idx].float(), wsoft())) - T[idx].float()) ** 2).sum(1).mean()
    if it < iters * 0.2: loss = rec
    else:
        beta = 20 - (20 - 2) * (it - iters * 0.2) / (iters * 0.8)
        loss = rec + 0.01 * (1 - (2 * h() - 1).abs().pow(beta)).sum()             # 0 / 1로 미는 벌점
    opt.zero_grad(); loss.backward(); opt.step()                                  # Adam, lr 0.01
wq = torch.clamp(fl + (h() >= 0.5).float(), -127, 127) * s
if err(wq) < err(Wn[wn]): W[wn] = wq           # 가까운 쪽 반올림보다 출력 오차가 작을 때만 채택
```

- 입력은 양자화된 망의 값(앞 층들은 이미 고른 weight), 목표는 float 망의 값이다. 그래서 앞에서 넘어온 오차도 이 층이 메운다.
- 2026-12-21: 층의 입력과 목표를 GPU에 float16으로 둔다(int8 × 2의 거듭제곱은 float16에서 정확하다). ResNet50 2시간 → 7분.

### 4.2 weight scale: 컴파일러와 같은 규칙

`E/adaround.py:159`:
```python
def wexp(w):
    e0 = int(np.ceil(np.log2(float(w.abs().max()) / 127.0)))
    if os.environ.get('WSCALE') == 'max': return e0        # a bundle made without -quantization-pow2-mse (Resnet18Test)
    return min((e0, e0 - 1, e0 - 2), key=lambda e: float(((torch.clamp(torch.round(w / 2.0 ** e), -127, 127) * 2.0 ** e - w) ** 2).sum()))
```

- 스크립트가 고른 격자가 컴파일러의 격자와 다르면, 컴파일러가 그 weight를 자기 격자로 다시 반올림해 고른 것이 사라진다. 첫 판이 그랬다(보드 76.42 → 76.10 %).

### 4.3 덧셈과 그 반올림을 bundle에서 읽기

`E/adaround.py:63`:
```python
for name, body in re.findall(r'VTAEpilogue (\w+?)__2_epi = \{\d+, \{(.*?)\}\};', open(cpp).read()):
    st = [[int(x) for x in s.split(',')] for s in re.findall(r'\{([-\d, ]+)\}', body)]
    add = [s for s in st if s[0] == 1]; rq = [s for s in st if s[0] == 2]; sh = sum(s[1] for s in st if s[0] == 4)
    ...
    vi = san[name].output[0]; a = [x for x in adds if vi in x.input][0]; ti = [x for x in a.input if x != vi][0]
    pre = sc[ro] + sh - e['last'] - e['n']          # 합의 격자 지수 (ro = 덧셈 뒤 relu의 출력)
    if e['last'] and e['n'] and 'two' in QP: two[ro] = e['last']      # RQ, clip, RQ: 반올림 두 번
    sc[vi] = pre + e['b']                           # 합쳐진 conv 출력의 격자
    off[vi] = 0.5 - 0.5 / 2.0 ** b if k >= 1 and COMP and not sh else 0.5      # §2의 보정
assert nep == len(adds), (nep, len(adds))
```

- epilogue의 conv를 ONNX 노드 이름으로 찾는다(이름의 글자 아닌 것을 `_`로 바꾼 것 = bundle의 변수 이름). torchvision, TF-slim, MXNet 이름이 모두 이렇게 맞는다.
- `COMP`는 bundle `.cpp` 머리 주석의 `-vta-res-round-comp=1`에서 읽는다.

### 4.4 BatchNorm이 남아 있는 모델 (Resnet18)

`E/adaround.py:32`: conv 뒤의 `BatchNormalization`을 컴파일러처럼 conv에 합친 뒤 최적화하고, 저장할 때는 원래 구조를 그대로 두고 conv weight를 BN 배율로 다시 나눈다.

```python
f_ = ga / torch.sqrt(va + eps)
init[cv.input[1]] = (init[cv.input[1]].double() * f_[:, None, None, None]).float(); bnf[cv.input[1]] = f_
...
if i.name in bnf: f_ = bnf[i.name]; w_ = torch.where(f_.abs()[:, None, None, None] > 1e-20, w_ / f_[:, None, None, None], init_raw[i.name].double())
```

### 4.5 bundle 만들기

`vtabundles_xcmpl/gen_calib_bundle.sh`: `ONNX=<file>`이 `Resnet50TvTest`(TF-slim 모델 포함)와 `Resnet18Test`의 모델 파일을 바꾼다. profile은 있던 것을 그대로 준다(activation scale이 바뀌지 않게).

2026-12-21 밤: `Resnet18Test`의 기본 옵션을 `Resnet50TvTest`와 같게 했다(KL + `-quantization-pow2-mse=2` + `-vta-res-round-comp`; `OLDCFG=1`이 그 전 것). 이 경우는 scale이 바뀌어 `.cpp`의 shift가 달라지므로 실행 파일을 다시 빌드한다. 그 전 실행 파일과 weight는 `hw/Resnet18Test/old_cfg/`에 같이 둔다(**중**: 한 Dir의 실행 파일들이 weight 파일 하나를 같이 읽으므로, `.cpp`가 바뀌는 변경은 옛 실행 파일을 오류 없이 틀리게 만든다. 실행 파일이 weight 파일과 짝인지 확인하는 것이 없다).

**확인.**
- 모든 층에서 층 출력 오차가 가까운 쪽 반올림보다 작았다(네 모델, `NOT kept` 0줄).
- 만든 bundle을 원래 bundle과 견줌: `.cpp`의 주석 아닌 줄 0개 다름. weight byte는 19 – 23 %가 ±1 다르고 2 이상 다른 것은 0 – 0.01 %다(스크립트의 격자 = 컴파일러의 격자).
- 보드 50,000장: §0의 표. 속도는 다시 재서 같았다(ResNet50 9.97 ms, ResNet152 26.28 ms; ResNet101은 18.66 ms로 0.5 % 길게 나왔고 편차로 보았다).

| # | 무게 | 의견 |
|---|---|---|
| 4-1 | 상 | **weight scale 규칙이 컴파일러와 스크립트에 따로 있다.** `wexp`는 컴파일러의 `-quantization-pow2-mse=2`를 다시 쓴 것이고, Resnet18은 `WSCALE=max`를 사람이 줘야 한다. 틀려도 오류가 없고 보드 정확도만 떨어진다(실제로 겪음). 지금의 방어는 만든 뒤의 byte 비교(±2 이상 0 %)와 `DUMP_CMP`(§5)뿐이고 둘 다 손으로 한다. 스크립트가 bundle의 weight 파일에서 격자를 직접 읽거나, 컴파일한 뒤 byte 비교를 자동으로 하고 어긋나면 멈추게 해야 한다 |
| 4-2 | 상 | **AdaRound 모델 파일(`resnet50_ada.onnx` 등)이 git 밖(`Debug2_remote`)에 있다.** 없이 bundle을 다시 만들면 오류 없이 그 전 정확도(−0.4 – −1.5 %p)의 bundle이 된다. `recent_changes.md`와 문서에 적었을 뿐이다. 4-EVTA bundle(`MultiEVTAResnet50TvTest`)은 실제로 아직 전 weight다 |
| 4-3 | 중 | bundle `.cpp`의 글자를 정규식으로 읽는다(`VTAEpilogue`, `avgpool_evta(`, `dequantize(`, `preprocess_lut`, `preprocess_conv0pack`). 컴파일러가 내는 글이 바뀌면 그 지점이 흉내에서 조용히 빠진다. 덧셈 수는 `assert`로 견주지만 나머지는 출력 줄(`avgpool out scale ...`)이 나왔는지 눈으로 봐야 한다 |
| 4-4 | 중 | BN 배율로 나눴다 다시 곱하는 길(§4.4)은 float32 오차가 격자 반 칸보다 훨씬 작다는 데 기대고 있다. 배율이 아주 작은 채널은 원래 weight를 둔다(그 채널의 AdaRound 결과를 버림). 지금은 byte 비교로만 확인한다 |
| 4-5 | 중 | 받는 구조가 정해져 있다: ResNet류(덧셈 하나 + relu, conv마다 bias 또는 BN), 연산 13가지. 모르는 연산은 멈추지만, depthwise의 채널별 scale, relu 없는 덧셈, concat은 넣지 않았고 넣으면 흉내부터 맞춰야 한다 |
| 4-6 | 중 | 흉내를 고칠 때 val 앞 5,000 – 20,000장의 보드 값과 견줬고 최종 값도 같은 val 50,000장이다. 고른 것은 "보드와 같은가"이지 정확도가 아니지만, 설정(1,024장, 2,000회, 벌점 0.01)은 한 번 정한 뒤 바꾸지 않았다는 것을 적어 둔다. 설정을 val로 고르기 시작하면 따로 떼어 둔 그림이 필요하다 |
| 4-7 | 하 | 한 파일에 위에서 아래로 쓴 스크립트이고 스위치가 환경 변수다(`QPTS`, `WSCALE`, `EMU_ONLY`, `DUMP_CMP`). `forward`의 Gemm 줄에 쓰지 않는 `w` 계산이 있다 |
| 4-8 | 하 | activation을 −127 – 127로 자른다(보드는 −128까지). relu 뒤 텐서가 대부분이라 차이는 relu 없는 conv 출력의 −128뿐이다 |
| 4-9 | 하 | 난수 seed는 0으로 고정이지만 GPU 연산 순서 때문에 다시 돌리면 weight가 조금 다를 수 있다(다시 돌려 견주지 않았다) |

## 5. 흉내가 보드와 같은지 (`adaround.py`의 `forward`, `DUMP_CMP`, `EMU_ONLY`)

**왜.** AdaRound가 고른 weight는 흉내에서 좋은 것이다. 흉내가 보드와 다른 만큼 효과가 준다. ResNet50의 첫 판은 흉내 +0.30 %p가 보드 +0.14 %p였다.

**어떻게.** `forward`가 ONNX 그래프를 따라가며 bundle이 int8로 만드는 지점마다 같은 반올림을 한다.

`E/adaround.py:133`:
```python
if quant and LUT is not None and o == LUT[2]:       # 입력: 1/qin 단계로 std::round, 채널별 256칸 정규화 표
    kx = torch.clamp(torch.floor((x.permute(0, 3, 1, 2) if NHWC else x) * LUT[1] + 0.5), 0, 127).long(); tb = LUT[0].to(x.device)
    y = torch.stack([tb[c][kx[:, c]] for c in range(kx.shape[1])], 1)
if quant and o in extra and o not in sc:            # 평균 pool 출력, 마지막 층(fc) 출력
    y = torch.clamp(torch.floor(y / extra[o] + 0.5), -128, 127) * extra[o]
if quant and o in sc:                               # conv / relu / pool 출력
    s = 2.0 ** sc[o]
    if o in two: y = torch.clamp(torch.floor(y / (s / 2 ** two[o]) + 0.5), -128, 127) / 2 ** two[o] * s     # 첫 RQ의 반올림
    if o in shl: y = torch.clamp(torch.clamp(torch.floor(y / (s * 2 ** shl[o]) + 0.5), -128, 127) * 2 ** shl[o], -128, 127) * s
    else: y = torch.clamp(torch.floor(y / s + off.get(o, 0.5)), -127, 127) * s
```

| 흉내에 넣은 것 | 넣기 전 (흉내 / 보드) | 넣은 뒤 |
|---|---|---|
| 컴파일러의 weight scale (§4.2) | ResNet50 보드 5,000장 76.42 → 76.10 % | 76.42 → 76.28 % |
| 입력 표, 평균 pool, fc 출력의 int8 | ResNet50 20,000장 15,211 / 15,174 | 15,170 / 15,174 |
| RQ를 두 번 하는 덧셈 (`two`) | ResNet101 5,000장 3,819 / 3,801 | 3,812 / 3,801 |
| 입력 반올림을 `std::round`로,<br>weight scale `WSCALE=max` | Resnet18 5,000장 3,490 / 3,470 | 3,477 / 3,470 |

- `EMU_ONLY=1`: 최적화 없이 흉내의 val top-1만 낸다. `QPTS=in,avg,fc,two`에서 지점을 빼며 어느 것이 얼마인지 본다.
- `DUMP_CMP=<png>,<dump dir>`: 그 그림의 흉내 텐서를 보드 dump와 byte로 견준다(텐서마다 같은 비율, 평균 차, 최대 차). Resnet18의 두 차이를 이것으로 찾았다: 첫 텐서 93.5 → 100 %, 둘째 77.7 → 99.5 %.

**확인.** 네 모델에서 흉내와 보드의 맞은 수가 0.1 – 0.2 %p 안이다(위 표, 그리고 ResNet152 5,000장 3,774 / 3,780, Resnet18 보정 판 20,000장 13,773 / 13,778).

| # | 무게 | 의견 |
|---|---|---|
| 5-1 | 중 | 흉내는 byte까지 같지는 않다. Resnet18은 뒤 층에서 텐서의 65 – 92 %만 같다(평균 차 0.01단계 아래, 최대 4 – 7). 남은 차이의 원인은 찾지 않았다. top-1 수는 맞지만 AdaRound가 그 차이만큼 덜 맞는 weight를 고를 수 있다 |
| 5-2 | 중 | 보드와의 비교(`EMU_ONLY`의 수와 보드 로그, `DUMP_CMP`)를 새 모델마다 손으로 해야 한다. 하지 않고 AdaRound를 돌려도 결과가 나오고, 틀린 흉내면 보드에서 오히려 떨어진다. 스크립트가 `DUMP_CMP`를 먼저 돌려 같은 비율이 낮으면 멈추는 식이 맞다 |
| 5-3 | 하 | 흉내가 `res_round_emu.py`, `scale_search.py`, `bias_corr.py`, `adaround.py`에 네 번 따로 있다. 뒤의 고침(입력 표, `two`, TF-slim / MXNet 구조)은 `adaround.py`에만 있다. 앞의 셋은 torchvision ResNet50에서만 맞다 |

## 6. 써 보고 넣지 않은 것 (`0d1e99e`)

| 스크립트 | 한 일 | 결과 (ResNet50, 흉내 val 20,000장) |
|---|---|---|
| `E/scale_search.py` | 텐서마다 activation scale을 2배 / 절반으로 바꿔 보며<br>출력의 KL이 줄면 채택 | 75.73 → 75.75 % (6개 텐서 바뀜). 이득 없음 |
| `E/bias_corr.py` | 층마다 int8 출력의 평균 오차를 bias에서 뺌 | 75.72 → 74.38 %. 나빠짐 |

- 둘 다 bundle에 들어가지 않았다. 기록과 명령은 [evta_accuracy.md](evta_accuracy.md) §10에 있다.
- `scale_search.py`의 첫 판은 §2의 보정을 흉내에 넣지 않아, 탐색이 반올림 치우침을 피해 가는 scale을 골랐다(21개 바뀜, 75.38 → 75.68 %). 흉내가 보드와 다르면 탐색이 그 차이를 "고친다"는 예다.

## 7. 시험 모음

| 무엇 | 명령 | 통과 기준 |
|---|---|---|
| 보정 / AdaRound bundle이 코드를 바꾸지 않음 | `diff <(grep -av '^//' new.cpp) <(grep -av '^//' old.cpp) \| wc -l` | 0 |
| 스크립트의 격자 = 컴파일러의 격자 | 두 weight 파일의 byte 차 (numpy) | ±2 이상 0.01 % 아래 |
| 흉내 = 보드 (top-1) | `EMU_ONLY=1 ... adaround.py ... <val dir> 5000`의 `nearest`와<br>보드 `result/<tag>.log`의 `EV 5000` | 0.2 %p 안 |
| 흉내 = 보드 (텐서) | `DUMP_CMP=<png>,<dump dir> ... adaround.py ...` | 앞 층 99 % 이상 같음 |
| 보드 정확도 | `eval_board.sh <exe> <tag> 50000` | – |
| 보드 속도 | `hw/script/run_prof.sh -s _pcsysWC -n 30 Resnet50TvTest` | 전과 같음 |

## 8. 위험 모음

| # | 무게 | 한 줄 |
|---|---|---|
| 4-1 | 상 | weight scale 규칙이 컴파일러와 스크립트에 따로 있고, 어긋나도 오류가 없다 |
| 4-2 | 상 | AdaRound 모델 파일이 git 밖에 있고, 없이 만든 bundle은 조용히 전 정확도다 |
| 1-1 | 중 | 그림을 빼는 기준(3배, 10 %)은 한 모델에서 정한 값이다 |
| 1-2 | 중 | 폭주하는 그림의 원인은 보지 않았다 |
| 2-1 | 중 | 반올림 보정은 b = 0에서만 정확하다 |
| 2-2 | 중 | 보정 옵션이 Dir마다 스크립트에서 켜지고, 꺼져도 오류가 없다 |
| 3-1 | 중 | 층 짝을 모양과 상관계수로만 정한다 |
| 3-2 | 중 | activation scale을 그림 한 장의 맞춤값에서 읽는다 |
| 4-3 | 중 | bundle `.cpp`의 글자를 정규식으로 읽는다 |
| 4-4 | 중 | BN 배율을 나눴다 곱하는 길이 float32 오차에 기대고 있다 |
| 4-5 | 중 | ResNet류 구조만 받는다 |
| 4-6 | 중 | 흉내를 맞출 때 본 그림과 최종 평가 그림이 같은 val이다 |
| 5-1 | 중 | 흉내가 byte까지 같지는 않다 (Resnet18 뒤 층 65 – 92 %) |
| 5-2 | 중 | 보드와의 비교를 새 모델마다 손으로 해야 한다 |
| 2-3, 4-7, 4-8, 4-9, 5-3 | 하 | 숫자로 견주는 step 종류, 스크립트 구조, −127 clip, 재현성, 흉내가 네 벌 |

**먼저 할 것.** 4-1과 5-2는 한 가지로 줄일 수 있다: 컴파일러가 bundle에 텐서별 activation scale과 weight scale을 주석으로 적고, 스크립트가 그것을 읽는다(§3의 추정과 `wexp`가 없어진다). 4-2는 AdaRound 모델 파일을 `vta/bundles/<Dir>/`에 두고(git LFS 또는 차이만 저장) `gen_calib_bundle.sh`가 있으면 쓰게 하면 된다.
