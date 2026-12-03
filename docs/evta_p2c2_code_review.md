# GEMM 4배(`GEMM=p2c2`) 코드 리뷰: ISA, vtalib, HLS compute, RTL

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

2026-12-02. [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §10의 GEMM 4배를 만든 코드를 기능마다 설명한다. 결과는 EVTA 1개 333 MHz, Resnet18 1장 22.92 → 12.24 ms, Resnet50 58.19 → 42.37 ms다(§10.5).
기능마다 다음을 적는다.
- 무엇을 왜 넣었나
- 어느 파일, 어느 함수인가
- 핵심 코드(전 / 후)
- 어떻게 맞는지 확인했나
- 리뷰에서 본 위험과 한계

**읽는 법.**
- 코드 위치는 `파일:줄`이다(2026-12-02 `main`). `X/`는 `vta-hw-zcu102-systolic/hardware/xilinx/`, `L/`은 `vtalib-zcu102-systolic/`이다.
- 우리가 고친 곳에는 `//#### JO added (<날짜>)` 표식이 있다. 그 주석이 설계 설명이므로 함께 읽는다.

## 0. 한눈에

GEMM 한 step이 픽셀 2개 × 출력 채널 block 2개를 한다(지금의 4배, DSP 556).
- **픽셀 2개:** DSP 하나에 두 픽셀의 곱을 packing한다. 입력 x는 −127..127이어야 한다.
- **채널 block 2개:** 배열을 2벌 두고 같은 x를 넣는다. weight는 배열마다 다르다.
- 출력 4개는 acc / out의 서로 다른 bank 4개(entry % 4)에 써야 한 cycle에 들어간다. 그래서 출력 tile 간격 KS를 KS % 4 == 2로 둔다.

| § | 기능 | 층 | 주 파일 | 스위치 |
|---|---|---|---|---|
| 1 | 픽셀 쌍 uop bit | ISA | `hw_spec.h` `VTA_UOP_PAIR` | – |
| 2.1 | 픽셀 쌍 만들기 | vtalib | `L/include/zcu102/uop_kernel.h` `PairPixels` | `_p2c2`, `EVTA_P2C2` |
| 2.2 | KS % 4 == 2 | vtalib | `L/lib/Bundle/VTABundle.cpp` `evtaAccKStride` | `EVTA_ACC_KMOD` |
| 2.3 | bias 4벌 | vtalib | `VTABundle.cpp` `biasRep4`, `conv_kernel` | bias reset과 `_p2c2` |
| 2.4 | x 제한 흉내 | vtalib | `L/include/zcu102/cmd_queue.h` `XclipEmu` | `EVTA_XCLIP_EMU` |
| 3 | 채널 쌍 묶기, uop 필드 | HLS | `X/src/vta.cc` `gemm_sa_issue`, `vta.h` | `VTA_SA_MX` |
| 4.1 | 계산부 | RTL | `X/rtl/gemm_sa_mx.v` | `GEMM=p2c2` |
| 4.2 | uop 옆 필드 운반 | RTL | `X/rtl/sa_ctrl_px.v` | – |
| 4.3 | bias 줄 forwarding 끔 | RTL | `X/rtl/sa_rmw.v` | `BFWD` |
| 4.4 | SRAM bank | RTL | `X/rtl/sa_mem_mx.v`, `gemm_sa_mx_bd.v` | – |
| 5 | 빌드 | Make / Tcl | `X/Makefile`, `X/scripts/vivado.tcl`, `hls.tcl` | `GEMM=p2c2` |
| 6 | 시험 | tb / C sim | `X/rtl/tb/tb_gemm_sa_mx*.sv`, `X/sim/mx_test.cc` | – |
| 8.1 | DWU를 p2c2에 | RTL / HLS | `X/rtl/gemm_sa_mx.v` `DWU`, `sa_dw.v` `D`, `X/src/vta.cc` | `GEMM=p2c2 DWU=1` |
| 8.2 | depthwise uop를 픽셀 순서로 | vtalib | `L/lib/Bundle/VTABundle.cpp` `gemmMxnRow` | `EVTA_MXN_ROW` |
| 9 | EVTA 3개에 p2c2(multi3) | 빌드 / vtalib | multi4 tree `Makefile`, `vivado.tcl`; `L/lib/zcu102/pynq_driver.cc` `SetAfiQos` | `GEMM=p2c2`, `VTA_EVTA_LO`, `VTA_HP_MAP` |

## 1. ISA: 픽셀 쌍 uop bit (`hw_spec.h:545`, 두 벌)

```c
//#### JO added (2026-12-02, docs/evta_fusion_gemm_design.md §10): uop bit 62 = pixel pair (GEMM=p2c2 bitstreams, gemm_sa_mx):
//#### this uop is the two pixels (src, dst) and (src + 1, dst + 1) with the same wgt; vtalib sets it, the next uop is not sent
#define VTA_UOP_PAIR 62
```

- **왜:** 처음에는 HLS compute가 다음 uop를 읽어 dst + 1, src + 1인지 비교했다. 그러면 다음 uop 주소가 같은 cycle에 읽은 uop에 달려 400 MHz에서 −2.46 ns였다(빌드 1). 짝 여부를 vtalib가 미리 정해 bit로 보내 이 고리를 없앴다.
- bit 63은 depthwise 창 장치의 emit이고, 62는 비어 있었다. vtalib의 uop은 쓰지 않는 bit가 stack 값 그대로였으므로 0으로 채우게 바꿨다(§2.1).

## 2. vtalib (`vtalib-zcu102-systolic`)

### 2.1 픽셀 쌍 만들기 (`uop_kernel.h:14` `VTAHasPixelPair`, `:178` `PairPixels`, `dat_queue.h:257`)

```cpp
  void PairPixels() {
    if (paired_) return;
    paired_ = true;
    if (mode_ != 0 || dw_ || seq_.size() < 2) return;      // GEMM kernel만, 창 모드 아님
    std::vector<VTAUop> out;
    for (size_t i = 0; i < seq_.size(); i++) {
      const VTAUop &a = seq_[i];
      if (i + 1 < seq_.size()) {
        const VTAUop &b = seq_[i + 1];
        if (b.dst_idx == a.dst_idx + 1 && b.wgt_idx == a.wgt_idx && (reset_out_ == 1 || b.src_idx == a.src_idx + 1)) {
          VTAUop p = a; ... w |= 1ull << VTA_UOP_PAIR; ...
          out.push_back(p);
          i++;            // 두 번째 uop는 보내지 않는다
          continue;
        }
      }
      out.push_back(a);
    }
    seq_.swap(out);
  }
```

- `UopQueue::Push`가 uop을 SRAM에 올리기 전에 한 번 부른다(`dat_queue.h:257`). 이미 SRAM에 있는 kernel(`cached()`)은 건너뛴다.
- `VTAHasPixelPair()`는 `/tmp/evta_bitstream`의 이름에 `_p2c2`가 있으면 참이다(`EVTA_P2C2=0|1`이 우선).
- `UopKernel::Push`가 uop을 `memset`으로 0에서 시작한다(`:123`, `:157`). 전에는 쓰지 않는 bit가 stack 값이라 bit 62가 우연히 켜질 수 있었다.
- 짝을 짓는 조건이 엄격하다. stride 2 conv는 src가 2씩 늘어 짝이 안 된다. 그런 uop는 픽셀 하나로 간다(맞지만 느림).

### 2.2 KS % 4 == 2 (`VTABundle.cpp:1351` `evtaP2c2`, `:1369` `evtaAccKStride`)

```cpp
static uint32_t evtaAccKStride(uint32_t T) {
  //static const uint32_t M = getenv("EVTA_ACC_KMOD") ? (uint32_t)atoi(getenv("EVTA_ACC_KMOD")) : 0;
  static const uint32_t M = getenv("EVTA_ACC_KMOD") ? (uint32_t)atoi(getenv("EVTA_ACC_KMOD")) : (evtaP2c2() ? 4 : 0);
  static const uint32_t R = getenv("EVTA_ACC_KRES") ? (uint32_t)atoi(getenv("EVTA_ACC_KRES")) : M / 2;
  if (M < 2) return T;
  uint32_t k = T;
  while (k % M != R % M) k++;
  return k;
}
```

- 11-29에 넣은 `EVTA_ACC_KMOD`(출력 block 사이 간격을 tile 크기 T보다 늘림)의 기본값을 `_p2c2`에서 4로 바꿨다.
- 배열 j, 픽셀 i의 출력은 `dst + j KS + i`다. KS % 4 == 2면 네 entry가 bank (d, d + 1, d + 2, d + 3) % 4로 모두 다르다.
- **비용:** tile 사이에 최대 3 entry가 빈다. acc에 들어가는 block 수(`nFilterinLoop`)가 조금 줄 수 있다.

### 2.3 bias 4벌 (`VTABundle.cpp:1382` `biasRep4`, `conv_kernel` `:1465`, `:1567`, `:1600`)

- **왜:** bias reset GEMM은 acc의 bias entry를 읽어 출력 자리에 쓴다. gemm_sa_mx의 bank b는 자기 bank만 읽는다. bias가 block마다 entry 하나면 출력 bank와 같은 1/4만 맞는다(보드 c300에서 conv 출력 40–65 % 틀림, 설계 §10.3).
- **고친 것:** block마다 bias를 4번 이어서 LOAD한다. 모든 bank가 자기 사본을 가진다.

```cpp
static void *biasRep4(void *bias, uint32_t KN) {
  if (!bias || !evtaBiasRep4()) return bias;
  ...
  Rep &r = reps[bias];
  if (r.buf && r.src.size() == KN && !memcmp(r.src.data(), s, KN * 4)) return r.buf;   // 같은 내용이면 그대로
  if (r.buf && r.src.size() != KN) { VTABufferFree(r.buf); r.buf = nullptr; }
  if (!r.buf) r.buf = VTABufferAlloc(KN * 16);
  r.src.assign(s, s + KN);
  int32_t *d = (int32_t *)VTABufferGetVirtAddr(r.buf);
  for (uint32_t k = 0; k < KN / 16; k++)
    for (int c = 0; c < 4; c++) memcpy(d + (k * 4 + c) * 16, s + k * 16, 64);   // block k를 4번
  VTABufferFlush(r.buf, 0, KN * 16);
  return r.buf;
}
```

`conv_kernel`의 bias reset(전 → 후):

```diff
-        uint32_t sram_offset = outputSramBaseAddr + T * nFilterinLoop;
+        const uint32_t R = rep4 ? 4 : 1;
+        uint32_t sram_offset = outputSramBaseAddr + biasAt;          // biasAt: 4의 배수로 올림
         VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_bias_buf,
-                        filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop,
-                        nFilterinLoop, 1, 16 * nFilterinLoop, 0, 0, 0, 0, sram_offset, 3);
-        pushBiasReset(vtaCmdH, idEVTA, outputSramBaseAddr, sram_offset, T, nFilterinLoop);
+                        R * (filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop),
+                        R * nFilterinLoop, 1, 16 * R * nFilterinLoop, 0, 0, 0, 0, sram_offset, 3);
+        pushBiasReset(vtaCmdH, idEVTA, outputSramBaseAddr, sram_offset, T, nFilterinLoop, R);
```

- `bias_reset_acc`(`:956`)의 바깥 uop loop src 간격이 1 → `srcF_`(4)다. HLS가 채널 쌍을 묶으면 배열 j는 `src + 4j`를 읽는다.
- bias 뒤에 오던 것(depthwise shift, residual Y, pool 결과)은 `afterBias`(= `biasAt + 4 nF`) 뒤로 옮겼다.
- `pickNF`(`:1466`)가 thread마다 최대 3 entry(정렬)를 뺀다. bias entry 수는 `biasRows` 4로 센다.
- 사본은 conv 진입점에서 바꿔 넘긴다. `convolution_wo_tr_impl`(`:4355`), replay relocation 표(`:4373`), conv batch(`:4392`, `:4535`), 옛 `convolution` / `convolution_wo_tr_wo_ch`(`:3607–3985`)다. `conv_kernel`을 부르는 곳은 이것이 전부다. fc(`fullyconnected_evta_packed`)는 bias reset을 쓰지 않는다.

### 2.4 x 제한 흉내 (`cmd_queue.h:1165` `XclipEmu`)

- **왜:** packing한 DSP는 x가 −127..127이어야 맞다. 하드웨어를 만들기 전에 옛 bitstream에서 정확도 영향을 재고, 새 bitstream의 출력과 byte 단위로 견줄 기준이 필요했다.
- 매 run 전에 그 run의 inp LOAD가 읽는 DRAM 행의 −128을 −127로 바꾼다(`/dev/mem`, flush 뒤). weight는 건드리지 않는다.
- 같은 run의 STORE가 쓴 것을 읽는 inp LOAD는 덮지 못한다. 그 수를 세어 `EVTA_XCLIP_EMU=2`가 출력한다. 7개 모델 dump가 B와 같았으므로 그런 LOAD는 결과에 영향이 없었다.
- 측정용이다. 느리고, `/dev/mem`으로 입력 buffer를 고친다.

## 3. HLS compute (`X/src/vta.cc:403` `gemm_sa_issue`, `vta.h:62`)

전(`VTA_SA_MX`가 아닐 때, 지금도 그대로): iter_out × iter_in × uop마다 uop 하나를 gemm_sa로 보낸다.

후(핵심, `:411–461`):

```cpp
  bool cpair = insn.iter_out >= 2 && (insn.iter_out & 1) == 0 && (insn.dst_factor_out & 3) == 2 &&
               (insn.reset_reg ? (!insn.bias_reset || insn.src_factor_out == 4) : insn.src_factor_out == 0);
  int ostep = cpair ? 2 : 1;
  MX_OUT_LOOP: for (int it_out = 0; it_out < insn.iter_out; it_out += ostep) {
    ...
        bool pp = uop[VTA_UOP_PAIR];
        ...
        u[VTA_SA_PAIR] = pp;
        u[VTA_SA_C1] = !cpair;
        u.range(VTA_SA_KS + VTA_LOG_ACC_BUFF_DEPTH - 1, VTA_SA_KS) = cpair ? (acc_idx_T) insn.dst_factor_out : (acc_idx_T) 0;
        u.range(VTA_SA_WKO + VTA_LOG_WGT_BUFF_DEPTH - 1, VTA_SA_WKO) = cpair ? (wgt_idx_T) insn.wgt_factor_out : (wgt_idx_T) 0;
        gemm_uop.write(u);
    ...
    dst_offset_out += cpair ? (acc_idx_T) (insn.dst_factor_out * 2) : (acc_idx_T) insn.dst_factor_out;
```

- **채널 쌍 조건:** iter_out가 짝수, KS(`dst_factor_out`) % 4 == 2, 두 block이 같은 inp를 읽음(`src_factor_out` 0). bias reset은 src 간격 4(§2.3)일 때만이다.
- 조건이 안 맞으면 `c1`(배열 0만)이다. 결과는 맞고 느려지기만 한다.
- KS / WKO를 uop에 싣는 까닭: 명령마다 상수지만 앞뒤 명령이 RTL 파이프라인에서 겹쳐 흐른다. 포트로 주면 진행 중인 step이 다음 명령의 값을 본다.
- `vta.h:62–71`: uop 폭에 pair, c1, KS(12 bit), WKO(11 bit)를 더했다. TDATA는 8의 배수로 올린다(`vivado.tcl` `UB`).
- C simulation(`gemm_sa_csim`, `:562`)은 step 하나를 배열 j < (c1 ? 1 : 2), 픽셀 i < (pair ? 2 : 1)의 단일 step들로 풀어 원래 GEMM 코드로 계산한다. XCLIP도 같은 곳에서 흉내 낸다(`VTA_SA_NOXCLIP=1`은 기준 GEMM 시험용).
- `VTA_SA_STAT=1`이면 C sim 끝에 step 종류(단일, 쌍, 배열 2, 둘 다)를 센다.

## 4. RTL

### 4.1 계산부 (`X/rtl/gemm_sa_mx.v`, 226줄)

11-29의 OOC 모듈(KS / WKO가 상수 포트)을 시스템에 넣으며 바꾼 것이다.

| 바뀐 것 | 줄 | 내용 |
|---|---|---|
| KS / WKO / c1 | `:31–48`, `:79–102` | 포트를 없애고 uop 옆 필드로 받는다. `{ks, c1}`은 tag와 함께(`tag_side`), WKO는 그 run의 weight 채우기와 함께(`wgt_side`) 간다 |
| WKO 더하기 | `:113–131` | 배열 j는 배열 j − 1의 weight 주소에 bank마다 WKO를 더해 1 cycle 늦게 읽는다 |
| XCLIP | `:86–91` | inp byte 0x80(−128)을 0x81(−127)로 바꿔 배열에 넣는다 |
| bias 읽기 | `:171` | 배열 j의 bias source = `ts + j NB`(bank마다 자기 사본, §2.3) |
| c1 | `:172` | `c1`이면 배열 1의 slot을 쓰지 않는다 |
| rmw | `:193` | `sa_rmw`를 `BFWD(0)`으로 |
| PX 0 | `:106` | 지원하지 않음(`$fatal`) |

전 → 후(bias source):

```diff
-        assign es[j*P+i] = ts[DW-1:0] + j * P + i;     // 출력 bank에서 읽음: src = dst mod NB일 때만 맞음
+        assign es[j*P+i] = ts[DW-1:0] + j * NB;        // 배열 j의 사본, 모든 bank에 있음
-        assign sv[j*P+i] = (i == 0 || tp);
+        assign sv[j*P+i] = (i == 0 || tp) && (j == 0 || !tc1);
```

- 그 사이의 첫 고침(bias entry의 bank에서 읽어 오는 읽기 crossbar)은 2,048 bit 4:1 mux로 배선 혼잡을 키워 300 MHz도 못 맞췄다(설계 §10.4 b300 / b333). 지운 코드는 git에 남기지 않았고 이 문서와 설계 문서에만 기록한다.

### 4.2 uop 옆 필드 운반 (`X/rtl/sa_ctrl_px.v`, `XT` / `XF`)

- `XT`: tag와 함께 가는 bit 수(`{ks, c1}`), `XF`: run의 weight 채우기와 함께 가는 bit 수(WKO).
- uop FIFO 옆에 `fifo_xt`를 두고(`:142`), run queue 옆에 `runq_xf`를 둔다(`:145`). tag 파이프라인(`TD` 단) 옆에 `tagx`를 같은 길이로 둔다(`:197–205`). weight 주소처럼 bank마다 한 cycle씩 밀리는 `wside`를 만든다(`:169–175`).
- `XT = XF = 0`이면 예전과 같다. gemm_sa(일반 systolic)는 이 모듈을 쓰지 않는다.

### 4.3 bias 줄 forwarding 끔 (`X/rtl/sa_rmw.v:28` `BFWD`)

```diff
-    g2 <= v3  && d3  == a1;   g2z <= z3;
+    g2 <= v3  && d3  == a1 && (BFWD || !b1);   g2z <= z3;
```

- rmw는 읽은 entry를 바로 앞 step들이 쓰고 있으면 그 값을 받아 쓴다(forwarding). bias 줄은 src entry를 읽는다. gemm_sa_mx에서는 bank 주소가 entry / 4라, 다른 entry가 같은 row 번호로 보여 잘못 forwarding될 수 있다.
- 어떤 step도 bias entry를 쓰지 않으므로(bias는 LOAD가 쓴다) bias 줄은 forwarding하지 않는다. 기본 `BFWD = 1`이라 다른 bitstream은 그대로다.

### 4.4 SRAM bank (`X/rtl/sa_mem_mx.v`, 159줄; `gemm_sa_mx_bd.v`, `gen_gemm_sa_mx_bd.py`가 만듦)

| SRAM | bank | 포트 |
|---|---|---|
| acc | 4(entry % 4), 512 bit, 읽기 지연 2 | A = `sel` ? mx 읽기(bank마다) : HLS acc A, B = `sel` ? mx 쓰기 : HLS acc B |
| out | 4, 128 bit | A = `sel` ? mx 쓰기 : HLS out(지연 1), B = store 읽기(지연 `LS`) |
| inp | 2(entry 짝 / 홀), 128 bit | A = load 쓰기, B = mx 읽기(지연 2) |

- 논리 포트(HLS, load, store)는 entry e를 bank e % 4의 row e / 4로 보낸다. 읽기 데이터는 지연만큼 전의 주소의 bank에서 고른다.
- `sel`은 gemm_sa_mx의 busy를 레지스터한 것이다. gemm_sa_bd와 같이, gemm_sa가 일하는 동안 HLS compute는 acc / out을 건드리지 않는다.
- bank는 XPM 메모리(`xpm_memory_tdpram` / `sdpram`)다. 처음에는 RTL로 추론시켰는데, BRAM의 읽기 레지스터가 BRAM 밖 logic에 남아 −1.72 ns였다(빌드 2).
- wrapper가 inp / acc / out BRAM을 가지므로 `vivado.tcl`은 BD에서 그 BRAM cell을 만들지 않는다. load / store는 RTL 모듈의 포트(`ld_inp`, `st_out`)로 이어진다. 그래서 `DMA=2`가 필요하다.

## 5. 빌드 (`X/Makefile:94–122`, `X/scripts/hls.tcl`, `X/scripts/vivado.tcl:68–72`, `:145`, `:285–301`, `:345`)

- `make ip bin SYSTOLIC=1 ALUX=1 GEMM=p2c2 DMA=2 FREQ=333 IMPL_STRATEGY=Performance_NetDelay_high`, 환경 `VTA_FENCE_EDGE=1`.
- `GEMM=p2c2`는 `SYSTOLIC=1 DMA=2 DWU=0`이 아니면 오류다. IP 이름에 `_p2c2`가 붙고 HLS에 `-DVTA_SA_MX`가 간다.
- `vivado.tcl`은 `gemm_sa_mx_bd`를 만들고 HLS compute의 acc / out 포트, uop stream, load의 inp 포트, store의 out 포트를 잇는다. store의 읽기 지연은 2(`RD_LAT`)다.
- 보드 bitstream 이름은 `..._sa_alux3_p2c2_dma2_333mhz_rq.bin`이다. vtalib는 `_p2c2`로 픽셀 쌍 / KS / bias 4벌을 켜고, `_rq`로 bias reset을 켠다.

## 6. 시험

| 시험 | 파일 | 무엇을 | 결과 |
|---|---|---|---|
| 계산부 | `rtl/tb/tb_gemm_sa_mx.sv`, `run_gemm_sa_mx.sh` | 무작위 명령(c1, 명령마다 다른 KS / WKO, x = −128, bias 4벌)을 `gemm_sa` 기준과 비교 | seed 1–8 PASS |
| wrapper | `tb_gemm_sa_mx_bd.sv`, `run_gemm_sa_mx_bd.sh` | load / HLS 포트로 채우고 HLS / store 포트로 읽어 비교 | seed 1–4 PASS |
| HLS C sim | `sim/mx_test.cc`, `sim/run_csim.sh` | vtalib처럼 낸 1×1 conv(쌍, 배열 2, 홀수 픽셀, KS % 4 == 0, bias reset)를 C conv와 비교 | 12가지 ok |
| 보드 | `run_prof.sh` | golden 13개, 7개 모델 conv dump = A + `EVTA_XCLIP_EMU=1` | 모두 같음 |

- testbench의 bias 자리(`tb_gemm_sa_mx.sv:136`, `:155`, `:163`): bias 줄은 block마다 4벌(`acc_init[k] = acc_init[k - k % NB]`), 배열 j는 `src + j NB`를 읽는다.
- **testbench가 버그를 놓친 까닭:** 처음 testbench는 "bias는 출력과 같은 bank에 있다"는 RTL의 가정대로 bias 자리를 만들었다. 기준과 RTL이 같은 가정을 쓰면 시험이 잡지 못한다. 고친 뒤에는 bias를 아무 bank에서나 고르게 했고, 고치기 전 RTL에서 FAIL이 나는 것을 확인했다.
- Csim의 Blocked GEMM 시험 실패(38,238 / 42,078개)는 12-01 이전에도 같았다. 그 시험은 x를 자르지 않는 기준이라 XCLIP 때문에 다르다.

## 7. 위험과 한계

- **vtalib와 bitstream이 짝이 맞아야 한다.** p2c2 bitstream에서 `EVTA_P2C2=0`을 주거나 이 commit 전의 vtalib 실행 파일을 쓰면 bias가 1벌만 놓여 bias reset 결과가 틀린다(c300과 같은 증상). 다른 bitstream에서 `EVTA_P2C2=1`을 주면 쌍 bit가 무시되어 픽셀 하나가 빠진다.
- **`biasRep4` 사본은 지우지 않는다.** bias buffer(포인터)마다 하나씩 남는다. 모델의 bias 수만큼이라 크지 않다. 매 호출마다 원본과 `memcmp`(KN × 4 byte)를 한다.
- **KN이 16의 배수라고 가정한다**(`KN / 16` block). vtalib의 conv는 출력 채널을 16 단위로 다룬다.
- **짝을 짓지 못하는 명령이 많으면 느려진다.** DeiT는 13 % 느려졌다(설계 §10.5). 짝 / c1 step 수를 보드에서 세는 방법이 아직 없다.
- **클럭 333 MHz.** 400 MHz는 HLS compute 경로의 배선 혼잡에 막힌다. ALU와 DMA도 같이 느려져 MobileNetV2 / DeiT에는 손해다.
- **DWU가 없다.** depthwise 창 장치(`_dw`)와 같이 쓸 수 없다.
- **PC simulator(vtalib)는 bias reset을 지원하지 않는다.** vtalib의 bias 배치는 보드에서만 확인된다.

## 8. 2026-12-02 / 03에 더한 것 (`evta_fusion_gemm_design.md` §10.7, §11)

### 8.1 DWU를 p2c2에 (`X/rtl/gemm_sa_mx.v:20–24`, `:164–175`; commit `1c60d52`)

- **왜:** `_alux3_p2c2`는 depthwise를 GEMM의 대각 weight로 돌려 MobileNetV2가 느렸다. single `_alux3_dw`의 depthwise window unit(`sa_dw`)을 p2c2 옆에 붙인다.
- **어떻게:** `sa_dw`를 배열 0 옆에 둔다. dw step은 배열 0의 단일 step이다(vtalib은 pair bit를 붙이지 않고, HLS는 `c1`). `sa_dw`는 배열과 같은 clip된 inp(x −127..127)의 픽셀 0을 받고, dw tag가 붙은 step에서는 그 줄이 배열 0 픽셀 0의 줄을 대신한다.

```verilog
if (DWU) begin : g_dw
  wire [PW*N-1:0] drow;
  sa_dw #(.N(N), .PW(PW), .D(30)) dwu (
    .clk(clk), .rst(rst), .x_in(xin[8*N-1:0]), .f_in(flag), .dv(dv), .go(go), .wd(wgt_data), .row_out(drow));
  assign arow0 = {arow[0][P*PW*N-1:PW*N], tdw ? drow : arow[0][PW*N-1:0]};
end
```
- `sa_dw.v`의 지연 `D`를 parameter로 했다(`gemm_sa` 29, `gemm_sa_mx` 30: `sa_array_px`가 한 cycle 길다).
- HLS(`X/src/vta.cc` MX 판): `cpair = cpair && !insn.dw_win;`(dw 명령은 채널 쌍을 만들지 않는다), dw / emit bit를 MX uop에도 싣는다.
- **확인:** mx testbench `DW=1`(dw step을 섞은 무작위 명령, `gemm_sa` 참조) seed 1–2 PASS. 보드 `..._sa_amul_dw_p2c2_dma2_392mhz_rq.bin`: golden 13 PASS, 6개 CNN dump = `_alux3_dma2` + `EVTA_XCLIP_EMU=1`.
- **위험:** dw 명령의 x도 −127..127로 clip된다. `EVTA_XCLIP_EMU`가 같은 일을 하므로 byte는 맞지만, x 제한이 없는 판과는 depthwise 결과도 다를 수 있다.

### 8.2 depthwise uop를 픽셀 순서로 (`L/lib/Bundle/VTABundle.cpp:237–262` `gemmMxnRow`)

- **왜:** 옛 순서에서는 이웃 uop가 tile 한 줄씩 떨어져 있어(dst + tile_w) `_p2c2`에서 depthwise uop가 하나도 쌍이 되지 않았다(MobileNetV2Tf의 stride 1 depthwise: GEMM step 3.6 ms 중 1.41 ms).
- **어떻게:** `_p2c2`, depthwise(`in_kernel_factor_ > 0`), stride 1, tile 너비 2 이상일 때만 loop를 바꾼다. 바깥 loop = kernel, 안 loop = tile 줄, uop = ky × kx × x(x가 가장 안쪽). 이웃 uop가 dst + 1, src + 1, 같은 wgt라 `PairPixels`가 쌍으로 묶는다.

```cpp
VTAUopLoopBegin(cmdh, ctx->n_kernel_, ctx->outKF(), ctx->in_kernel_factor_, ctx->kernel_w_ * ctx->kernel_h_);
VTAUopLoopBegin(cmdh, ctx->tile_size_h_, ctx->tile_size_w_, ctx->stride_h_ * ctx->in_tile_size_w_, 0);
for (uint32_t dy = 0; dy < ctx->kernel_h_; dy++)
  for (uint32_t dx = 0; dx < ctx->kernel_w_; dx++)
    for (uint32_t x = 0; x < ctx->tile_size_w_; x++)
      VTAUopPush(cmdh, 0, 0, ctx->output_base_addr_ + x, ctx->input_base_addr_ + dy * ctx->in_tile_size_w_ + dx + x,
                 ctx->weight_base_addr_ + dy * ctx->kernel_w_ + dx, 0, 0, 0);
```
- 같은 step을 다른 순서로 낼 뿐이다. 각 dst는 (ky, kx)마다 한 번씩 더해진다.
- **확인:** `_alux3_p2c2`에서 7개 모델 dump가 같다. MobileNetV2Tf 13.51 → 12.37 ms.
- **위험:** uop 수가 KH × KW × tile_w라 `GEMM_UOP_BUFF_DEPTH / 4`를 넘으면 쓰지 않는다. 일반 conv(VGG16 3 × 3)에 쓰면 weight 묶음이 tile_w / 2 step으로 짧아져 0.3–2 % 느렸다. 그래서 depthwise만이다.

## 9. EVTA 3개에 p2c2: multi3 (2026-12-03, `evta_fusion_gemm_design.md` §12)

### 9.1 multi4 tree에 p2c2

- `src/vta.cc` / `vta.h`를 systolic 판과 같게 했다(p2c2 부분이 빠진 사본이었다). `include/vta/hw_spec.h`에 `VTA_UOP_PAIR` 62.
- Makefile `GEMM=p2c2`(`SYSTOLIC=1 DMA=2` 필요, IP 이름 `_p2c2`), `hls.tcl` `VTA_SA_MX`.
- `vivado.tcl` `add_evta`: `$::sa_mx`이면 EVTA마다 `gemm_sa_mx_bd`. inp / out은 그 안에 있으므로 SRAM loop에서 `wgt_mem`만 만들고, RTL load / store를 `ld_inp` / `st_out`에 잇고, store `RD_LAT 2`.

### 9.2 왜 4개가 아니고 3개인가

- p2c2 EVTA 하나가 DSP 558개를 쓴다. 결함 행 Y219 아래 영역은 PS가 왼쪽 아래를 차지해 DSP가 약 1044개뿐이다(`pb_evta_0` 범위 `DSP48E2_X7Y0:X17Y85` + `X0Y72:X6Y85`). EVTA 2개(1116)가 들어가지 않아 `place_d.tcl`의 배치가 "DSP utilization in constrained region pb_evta_0 ... 826 %"로 멈췄다.
- 위 영역(DSP 1440)에는 2개가 들어간다.

### 9.3 `VTA_EVTA_LO`, `VTA_HP_MAP` (multi4 `vivado.tcl`)

```tcl
proc hp_of {i} {
  if {[info exists ::env(VTA_HP_MAP)] && $::env(VTA_HP_MAP) ne ""} { return [lindex [split $::env(VTA_HP_MAP) ,] $i] }
  return $i
}
...
set nlo [expr {[info exists ::env(VTA_EVTA_LO)] && $::env(VTA_EVTA_LO) ne "" ? $::env(VTA_EVTA_LO) : 2}]
puts $f "resize_pblock \[get_pblocks pb_evta_$i\] -add {[expr {$i < $nlo ? $fence_lo : $fence_hi}]}"
```
- `hp_of`는 PS 설정(`PSU__USE__S_AXI_GP<2+h>`), `hpslice`의 연결, HP 클럭 pin, 주소 공간(`SAXIGP<2+h>/HP<h>_DDR_LOW`)에 쓴다.
- HP1과 HP2는 DDR controller 포트 4를 같이 쓰므로([evta_dma.md](evta_dma.md) §8) 3개는 `0,1,3`(DDR 포트 3 / 4 / 5)으로 둔다.
- `m4_build.sh`의 make 변수로 주면 recipe 환경에 들어간다(GNU make는 명령 줄 변수를 export한다). 값에 빈칸이 있으면 docker `bash -c`에서 갈라지므로 쉼표로 구분한다.

### 9.4 vtalib `SetAfiQos` (`L/lib/zcu102/pynq_driver.cc:243`)

```cpp
} else if (nEvta >= 4) {     // was nEvta >= 3
  q[0] = q[3] = 0;
}
```
- 0,7,7,0은 HP1 / HP2가 DDR 포트를 나눠 쓰는 4개일 때를 위한 것이다. EVTA 3개(HP0 / 1 / 3)는 포트가 다 다르므로 모두 7이다.
- 12-03 전에 빌드한 실행 파일은 `EVTA_AFI_QOS=7,7,7,7`로 같은 효과를 낸다.

### 9.5 확인과 한계

- 빌드: 400 MHz Y219 흐름 뒤 −0.133 ns → PLL 379.2 MHz +0.003 ns. LUT 188.7k, BRAM 546, DSP 1674.
- 보드: multi4 실행 파일을 `MULTI_MASK`로 한 copy씩(EVTA 0 / 1 / 2). 7개 모델 dump가 세 EVTA 모두 multi4 `_amul_dw_dma2` + `EVTA_XCLIP_EMU=1`과 같다(`build/g2clk/m3cmp.sh`).
- 한계: fps는 아직 재지 않았다. vtalib이 EVTA 3개짜리 실행 파일(copy 3개 bundle)을 따로 만들지 않아, multi4 실행 파일을 `MULTI_MASK=7`로 돌린다. DWU는 넣지 않았다(LUT, 아래 영역의 DSP).

