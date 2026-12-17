# 다른 모델들이 EVTA 1개에서 도는가 (AMD Model Zoo와 비교)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

지금까지 손본 모델(Resnet18 / 50, VGG16 CIFAR-10, MobileNetV2, DeiT-tiny)이 아닌 모델을 가져와 EVTA 1개에서
돌려 본 기록이다. 묻는 것은 둘이다.

- 컴파일러와 EVTA 1개 IP가 손보지 않은 모델을 받아 돌리는가.
- 돌면 AMD DPU B4096 1개(DPU S)의 공개 값과 견주어 어디에 있는가.

**지금 답:** 일곱 모델이 보드에서 돌고 분류가 맞다. 하드웨어는 고치지 않았다. 컴파일러 규칙 다섯 개와 vtalib 함수
하나를 넓혔다(§3). DPU S가 600 GOPS를 넘는 모델 가운데 ResNet101 / 152는 DPU와 같은 float 모델(TF-slim)로
DPU S의 114 % / 119 %다. VGG16과 Inception v3는 아직 남았다(§4).

## 구성

| 항목 | 값 |
|---|---|
| bitstream | EVTA 1개 `_st03j` (EVTA 403.1 / GEMM 579.4 MHz, 32 × 32 GEMM). 바꾸지 않음 |
| 실행 | `run_prof.sh -s _pcsysQ8 -n 100`, 그림 1장, uint8 입력, OMP 1, 명령 큐 8 MB |
| 모델 `Tf*` | TF-slim checkpoint (DPU `tf_*`의 float 모델), `export_tfslim_model.py`로 ONNX |
| 모델 `Tv*` | torchvision `IMAGENET1K_V1`, `export_tv_model.py`로 ONNX |
| calibration | ImageNetV2 200장, 2,048 bin, KL + pow2 MSE (Resnet50Tv와 같음) |
| DPU S | Model Zoo 3.0 ZCU102 표의 B4096 1개 fps |

- 정확도는 아직 재지 않았다. 고양이 그림 1장의 분류(281)가 맞는 것과, 새로 EVTA로 간 연산이 CPU 계산과
  바이트까지 같은 것(`EVTA_RES_CHECK`, `EVTA_EPI_CHECK`: 다른 바이트 0)만 확인했다.
- TF-slim 모델의 전처리(평균 빼기, 채널 순서)는 ONNX 안에 넣었다. calibration 그림은 torchvision 방식으로 자른 것이다.

## 1. 결과

| 모델 | float 모델 | 연산량<br>(GOP) | 처음<br>(ms) | 지금<br>(ms) | 지금<br>(fps) | DPU S<br>(fps) | DPU S 대비<br>(%) |
|---|---|---|---|---|---|---|---|
| ResNet50 (참고) | torchvision = DPU | 8.18 | – | 9.88 | 101.2 | 79.92 | 127 |
| ResNet101 | TF-slim = DPU | 14.46 | 26.1 | 18.63 | 53.7 | 47.09 | 114 |
| ResNet152 | TF-slim = DPU | 21.83 | – | 26.17 | 38.2 | 32.01 | 119 |
| ResNet101 | torchvision | 15.68 | 47.7 | 17.68 | 56.6 | (47.09) | (120) |
| ResNet152 | torchvision | 약 23 | 38.5 | 25.62 | 39.0 | (32.01) | (122) |
| Inception v1 | TF-slim = DPU | 3.0 | – | 12.27 | 81.5 | 192.6 | 42 |
| GoogLeNet | torchvision | 2.79 | 85.6 | 11.28 | 88.6 | (192.6) | (46) |
| SqueezeNet 1.1 | torchvision | 0.70 | 425 | 6.80 | 147.1 | 572.15 | 26 |

- 괄호 안은 DPU 쪽이 다른 float 모델(TF-slim)이라 참고로만 적은 값이다.
- 연산량은 우리 bundle이 센 값이다. TF-slim ResNet152와 Inception v1은 재지 않아 DPU 표의 값을 적었다.
- "처음"은 컴파일러를 고치기 전에 돈 시간이다. "–"는 고친 뒤에 처음 돌린 모델이다.
- DPU의 SqueezeNet은 판이 표에 없다. 여기서는 1.1을 썼다.
- 속도 목표는 DPU S가 600 GOPS를 넘는 모델에서 DPU S + 5 %다. 그 범위는 ResNet50 / 101 / 152, VGG16,
  Inception v3다. Inception v1(578 GOPS)과 SqueezeNet(402 GOPS)은 범위 밖이다.

## 2. 아직 돌지 않거나 느린 것

| 모델 | 상태 | 원인 |
|---|---|---|
| VGG16 (ImageNet) | 메모리 부족으로 멈춤 | 25,088 → 4,096 fc의 weight 98 MB가 CMA 128 MB에 안 들어감.<br>그 fc는 입력 블록 1,568개가 weight buffer 절반(512)을 넘어 CPU로 감 |
| Inception v3 | 컴파일됨, 보드 실행 안 함 | 1 × 7, 7 × 1, 1 × 3, 3 × 1 conv 34개가 CPU에 남음<br>(EVTA conv가 가로 / 세로 pad가 같을 때만 받음). 3 × 3 평균 pool 9개도 CPU |
| DenseNet121 | 컴파일 실패 | 아직 보지 않음 |
| MobileNetV2 (tv) | 컴파일만 함 | depthwise 17개가 CPU에 남음 (채널별 양자화 옵션을 안 줌) |
| Inception v1, SqueezeNet | 돌지만 DPU S보다 느림 | conv schedule을 찾지 않았고(기본값), concat 복사와 cache 무효화가 2.9 ms(GoogLeNet) |

- CMA는 EVTA가 읽는 연속 메모리다. 크기는 보드의 부팅 설정이고 IP의 한계가 아니다.
- ResNet152도 weight 60 MB + 명령 큐 64 MB가 CMA를 넘어 처음에는 멈췄다. 명령 큐를 8 MB로 줄여 돌렸다
  (`vtabundles_xcmpl` cmake `-DNESTC_EVTA_MAX_XFER=8388608`, build dir `build_pcsysQ8`). ResNet101은 두 크기에서 같은 시간이다.

## 3. 고친 것

모두 컴파일러와 vtalib이다. 기존 bundle(Resnet50Tv, MobileNetV2Tf)은 다시 만들어도 같은 코드, 같은 weight다.

| 무엇 | 어디 | 옵션 (기본 켬) | 효과 |
|---|---|---|---|
| residual add를 conv에 합치는 조건:<br>residual을 conv 앞에서 읽는 곳이 있어도 됨 | `VTASave.cpp` `findResidualFusions` | – | tv ResNet101 47.7 → 17.7 ms<br>tv ResNet152 38.5 → 25.6 ms |
| shortcut의 max pool을 conv 앞으로 옮김<br>(TF-slim ResNet: conv, pool, add 순서) | `VTASave.cpp` `hoistShortcutPools` | `-vta-hoist-shortcut-pool` | tf ResNet101 26.1 → 18.6 ms |
| relu를 concat 아래로 내리지 않음<br>(relu가 conv 호출 안에 남음) | `GraphOptimizer.cpp` | `-sink-relu-below-concat`<br>(기본 끔) | GoogLeNet의 CPU relu 19 ms 없어짐 |
| 채널 concat을 EVTA layout 그대로<br>(16채널 블록 복사) | `VTASave.cpp` `isChannelBlockInsert` | `-vta-pack-concat` | layout 변환 68개 없어짐 |
| EVTA max pool: 네 방향 pad가 달라도,<br>pool / concat 뒤의 입력도 받음 | `VTASave.cpp` `findEvtaMaxPools`,<br>vtalib `maxpool_evta2` (두 벌) | `-vta-evta-maxpool-pads` | GoogLeNet의 CPU pool 52 ms → 1.0 ms |
| 출력 채널을 16의 배수로 0 채움,<br>relu / pool 뒤에서 잘라냄 | `VTA.cpp` `padChannelsTo16` | `-vta-pad-tail-channels` | SqueezeNet 마지막 conv 381 ms → EVTA |

- relu 옵션은 profile을 만드는 image-classifier와 bundle을 만드는 model-compiler가 같은 값을 써야 한다.
- CPU max pool은 pad를 하나만 받는다. 네 방향이 다른 pool이 EVTA로 못 가면 이제 컴파일을 멈춘다
  (전에는 출력의 일부만 쓰고 지나갔다).
- `VTA_PAD_TAIL_LOG=1`을 주면 model-compiler가 채널을 채운 conv와 잘라낸 곳을 찍는다.

## 4. 남은 일

| 순서 | 할 일 | 풀리는 모델 |
|---|---|---|
| 1 | EVTA conv가 가로 / 세로 pad를 따로 받게 (vtalib `conv_kernel`) | Inception v3 (DPU S 695 GOPS) |
| 2 | 3 × 3 / stride 1 평균 pool을 EVTA로 | Inception v3 |
| 3 | 큰 fc: 입력 블록을 나눠 EVTA로. 보드 CMA를 키워야 함(부팅 설정) | VGG16 (DPU S 635 GOPS) |
| 4 | ImageNet val 50,000장 정확도 (TF-slim은 그 전처리의 테스트 셋) | 전부 |
| 5 | 새 모양의 conv schedule 찾기, concat을 conv가 바로 쓰게 | Inception v1, SqueezeNet |

## 5. 다시 하는 법

```bash
# PC: 모델 내보내기
vtabundles_xcmpl/gen_tvzoo_bundle.sh export resnet101 TvResnet101Test              # torchvision, venv ~/.venvs/onnxeval
~/.venvs/tfconv/bin/python vtabundles_xcmpl/export_tfslim_model.py resnet_v1_101 \
    ~/data/tfslim/resnet_v1_101.ckpt Debug2_remote/vta/bundles/TfResnet101Test/resnet50.onnx
# nestc-build 안: 200장 profile + bundle (저장된 profile이 있으면 세 번째 인자로)
IMGDIR=/home/jerry/data/imagenetv2_png224 vtabundles_xcmpl/gen_tvzoo_bundle.sh gen TfResnet101Test
# PC: 모으고 cross build (nestc-build 안)
cd vtabundles_xcmpl && ./collect_hw_bundles.py TfResnet101Test
cd build_pcsysQ8 && cmake . && make -j12 vtaTfResnet101Bundle
# 보드: 실행 파일과 resnet50.weights.bin을 hw/TfResnet101Test/ 에 복사한 뒤
sudo sh -c "hw/script/run_prof.sh -s _pcsysQ8 -n 100 TfResnet101Test"
```

- TF-slim checkpoint: `http://download.tensorflow.org/models/<name>_2016_08_28.tar.gz`
  (resnet_v1_101, resnet_v1_152, vgg_16, inception_v1). venv `~/.venvs/tfconv`: tensorflow-cpu 2.13, tf_slim, tf2onnx.
- 폴더: `vta/bundles/{Tv,Tf}<이름>Test` (main은 Resnet50TvTest의 것을 링크). 새 모델은 폴더를 만들고
  `vtabundles_xcmpl/CMakeLists.txt`의 목록에 이름을 넣는다.
- 입력이 224가 아닌 모델은 `SIZE=299`를 준다(Inception v3).
