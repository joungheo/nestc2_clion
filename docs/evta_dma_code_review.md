# EVTA DMA 코드 리뷰: RTL load / store 모듈, uop LOAD 합치기, EVTA 4개와 HP 포트 QoS

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

2026-12-02. [evta_dma.md](evta_dma.md)의 결과(EVTA 1개 Resnet50 59.29 → 54.75 ms, VGG16 6.66 → 4.98 ms; EVTA 4개 VGG16 527 → 590 fps)를 만든 코드를 기능마다 설명한다.
기능마다 다음을 적는다.
- 무엇을 왜 넣었나
- 어느 파일, 어느 함수인가
- 핵심 코드(전 / 후)
- 어떻게 맞는지 확인했나
- 리뷰에서 본 위험과 한계

**읽는 법.**
- 코드 위치는 `파일:줄`이다(2026-12-02 `main`). RTL은 `vta-hw-zcu102-systolic/hardware/xilinx/rtl/`, HLS는 같은 dir의 `src/vta.cc`다.
- 우리가 고친 곳에는 `//#### JO added (<날짜>)` 표식이 있다. 그 주석이 설계 설명이므로 함께 읽는다.
- 효과 숫자는 [evta_dma.md](evta_dma.md) §4, §5, §7, §8의 보드 측정이다.

## 0. 한눈에

| § | 기능 | 층 | 주 파일 | 스위치 | 첫 commit |
|---|---|---|---|---|---|
| 1 | RTL load 모듈 | HW | `rtl/load_dma.v`, `load_dma_bd.v` | Makefile `DMA=1` | `26a87bb` 11-30 |
| 2 | RTL store 모듈 | HW | `rtl/store_dma.v`, `store_dma_bd.v` | `DMA=2` | `8292d17` 12-01 |
| 3 | Vivado 연결, 결함 행 가장자리 | HW 빌드 | `scripts/vivado.tcl` | `VTA_RTL_LOAD` / `STORE`,<br>`VTA_FENCE_EDGE`, `VTA_DMA_MAXOUT` | `26a87bb`, `8292d17` |
| 4 | uop LOAD 합치기 | vtalib | `cmd_queue.h` `EmitUopLoad` | `EVTA_UOP_MERGE` | `f1ef50d` 12-01 |
| 5 | EVTA 4개에 넣기 | HW 빌드 | multi4 `Makefile`, `vivado.tcl` | `DMA=2` | 12-02 commit |
| 6 | HP 포트 AFI QoS | vtalib | `pynq_driver.cc` `SetAfiQos` | `EVTA_AFI_QOS` | 12-02 commit |

- 명령 형식, token, SRAM / DRAM 내용은 HLS load / store와 같다. 그래서 컴파일러와 vtalib의 명령 생성은 바뀌지 않는다(§4, §6은 따로 넣은 개선).
- HLS IP는 그대로 만들고 Vivado 단계에서만 RTL 모듈로 바꿔 끼운다. 이름에 `_dma`(load만) / `_dma2`(둘 다)가 붙는다.

## 1. RTL load 모듈 (`load_dma.v`, 256줄)

### 1.1 왜

- HLS load는 행 하나를 `memcpy`로 읽고, 데이터가 다 온 뒤에 다음 행을 요청한다. 행마다 DDR 왕복(약 250 ns)을 기다린다.
- 짧은 행이 많은 층에서 손해가 크다. 256 B 행은 약 0.85 GB/s밖에 나오지 않는다.

전(`src/vta.cc:111` `load_2d`):

```cpp
  for (int y = 0; y < y_size; y++) {
    memcpy(&dst[sram_idx][0],
           (const DATA_T*) &src[dram_idx * MAT_AXI_RATIO],
           x_size * ELEM_BYTES);       // 행 하나: AR -> R 다 받을 때까지 기다림
    sram_idx += x_size;
    dram_idx += x_stride;
  }
```

### 1.2 구조

두 부분이 명령 FIFO(8개)로 이어진다.

| 부분 | 줄 | 하는 일 |
|---|---|---|
| 명령 FIFO | `:68–86` | issuer → writer: `{push, mem, sram_base, y_size, x_size, pads}` |
| issuer | `:88–159` | 명령을 받고 `pop_next_dep`이면 g2l token을 먼저 받는다. 행마다 AR burst(≤ 256 beat, 4 KB를 넘지 않게). 데이터를 기다리지 않고 다음 행, 다음 명령으로 간다. 날아가는 burst ≤ `MAX_OUT` |
| writer | `:161–256` | FIFO 순서대로 SRAM에 쓴다. inp: 위 pad 행, 행마다 왼쪽 pad · 데이터 · 오른쪽 pad, 아래 pad 행. wgt: beat 16개를 bank 0–15에. 끝에 `push_next_dep`이면 l2g token |

핵심 코드(burst 길이와 날아가는 수, `:109–113`):

```verilog
  wire [12:0] to4k = 13'd4096 - {1'b0, cur[11:0]};
  wire [8:0]  max4k = to4k[12:4];              // beats to the 4 KB boundary (1..256)
  wire [8:0]  blen = (rem < {12'd0, max4k}) ? rem[8:0] : max4k;
  wire can_issue = inflight < MAX_OUT || (inflight == MAX_OUT && r_done);
```

- **순서 보장:** writer는 issuer가 g2l token을 받은 명령만 FIFO에서 꺼낸다. 그래서 덮어쓰는 SRAM은 HLS 때처럼 compute가 다 쓴 자리다. l2g token은 그 명령의 마지막 SRAM 쓰기 뒤에 나간다(`W_TOK`, `:246`).
- **AXI 읽기 순서:** AXI는 같은 ID의 R을 요청 순서대로 돌려준다. 모듈은 ID 하나만 쓰므로 writer가 beat를 받은 순서대로 쓰면 된다.

### 1.3 wrapper (`load_dma_bd.v`, `gen_load_dma_bd.py`가 만듦)

- HLS load IP와 같은 interface 이름(`m_axi_data_port`, `load_queue_V_V`, `g2l_dep_queue_V`, `l2g_dep_queue_V`, `inp_mem_V_PORTA`, `wgt_mem_<i>_V_PORTA`, `s_axi_CONTROL_BUS`)을 가진다. 그래서 `vivado.tcl`의 연결 코드를 거의 그대로 쓴다.
- AXI-Lite 레지스터는 드라이버가 쓰는 주소(0x00 제어, 0x10 inp base, 0x18 wgt base)만 받는다. 모듈은 리셋 뒤 늘 돈다.
- `BANK_REG=1`(`:6`)은 SRAM bank마다 레지스터 한 단을 둔다(`TOK_DELAY` 2로 token을 그만큼 늦춤, `:215`). 첫 빌드가 혼잡으로 실패해 만들었지만, 그 빌드도 배선에 실패해 기본은 꺼짐이다.

### 1.4 확인

- `rtl/tb/tb_load_dma.sv`: 무작위 inp(pad 포함) / wgt LOAD 명령, 지연과 정지가 무작위인 AXI read slave. 끝난 뒤 SRAM 전체를 HLS load의 기준 모델과 비교하고, burst 규칙과 token 수를 본다. seed 9개 PASS.
- 처음에 한 seed가 멈췄다. 명령 FIFO의 "꽉 참"을 4-bit 포인터의 뺄셈으로 보는데, 그 뺄셈이 32-bit로 계산돼 포인터가 한 바퀴 돈 뒤 틀렸다. `cq_cnt`를 4-bit wire로 고쳤다(`:74`).
- 보드: conv 출력 dump가 `_alux3`(HLS load)와 7개 모델 모두 같다.

### 1.5 위험과 한계

- **RRESP를 보지 않는다.** DDR 쪽 오류(SLVERR / DECERR)가 나도 데이터를 그대로 쓴다. HLS load도 보지 않았으므로 같은 수준이다.
- **ID 하나만 쓴다.** 다른 ID를 섞으면 R 순서가 바뀔 수 있으므로, ID를 늘리려면 writer에 재정렬이 필요하다.
- **compute의 uop / acc LOAD와 같은 AXI 포트를 쓴다.** load가 burst 16개를 앞서 보내면 compute의 읽기가 그 뒤에 줄을 선다. load만 RTL일 때 DeiT가 0.2 ms 느려진 것이 이것으로 보인다(store까지 RTL로 바꾸자 사라짐, §2).
- **pad 크기는 4 bit**(명령 필드 그대로)다. HLS load와 같다.

## 2. RTL store 모듈 (`store_dma.v`, 171줄)

### 2.1 왜

HLS store는 행 하나를 `memcpy`로 out SRAM에서 DRAM으로 쓰고, 쓰기 응답(B)이 온 뒤 다음 행을 쓴다.

전(`src/vta.cc:1385` `store`):

```cpp
  for (int y = 0; y < insn.y_size; y++) {
#pragma HLS PIPELINE
    memcpy(
      const_cast<bus_T*>(&outputs[dram_idx * OUT_MAT_AXI_RATIO]),
      (const bus_T*) &out_mem[sram_idx][0],
      insn.x_size * VTA_OUT_ELEM_BYTES);   // AW, W 다 보내고 B 받을 때까지
    sram_idx += insn.x_size;
    dram_idx += insn.x_stride;
  }
```

### 2.2 구조

세 부분이 따로 돈다.

| 부분 | 줄 | 하는 일 |
|---|---|---|
| issuer | `:56–121` | 명령, g2s token, 행마다 AW burst. burst마다 `{sram 시작, len − 1}`을 W 엔진 FIFO(16)에 넣는다. 명령 끝에 `{지금까지 보낸 burst 수, push}`를 token FIFO(16)에 넣는다 |
| W 엔진 | `:123–156` | 설명자 순서대로 out SRAM을 읽어(읽기 지연 `RD_LAT`) FIFO(8)를 거쳐 W로 보낸다. burst 마지막 beat에 WLAST |
| B 엔진 | `:158–171` | 응답 수(`answered`)를 센다. token FIFO 머리의 burst 수까지 응답이 오면 `push`일 때 s2g token |

핵심 코드(token, `:161–169`):

```verilog
      if (bvalid) answered <= answered + 1'b1;
      if (s2g_tvalid) begin
        if (s2g_tready) begin s2g_tvalid <= 1'b0; tq_rp <= tq_rp + 1'b1; end
      end else if (tq_cnt != 0 && answered >= tq[tq_rp[3:0]][31:0]) begin
        if (tq[tq_rp[3:0]][32]) s2g_tvalid <= 1'b1;
        else tq_rp <= tq_rp + 1'b1;
      end
```

- **순서 보장:** s2g token은 그 명령까지의 burst가 모두 응답받은 뒤에만 나간다. compute가 out을 다시 쓰거나 FINISH로 run이 끝날 때, 데이터는 HLS store 때처럼 이미 DRAM에 있다.
- **W 쪽 흐름 제어:** `can_read`(`:133`)가 FIFO에 있는 것과 읽기 파이프라인에 있는 것을 합쳐 7 이하일 때만 읽는다. 그래서 W가 멈춰도 FIFO가 넘치지 않는다.

### 2.3 확인

- `rtl/tb/tb_store_dma.sv`: 무작위 STORE 명령, AW / W 정지와 응답 지연이 무작위인 write slave. 데이터는 응답과 함께 DRAM 모델에 들어가고, s2g token마다 그 명령까지의 쓰기가 다 들어가 있는지 본다. seed 9개(SRAM 읽기 지연 1 / 2) PASS.
- 보드: `_dma2`의 conv 출력 dump가 `_alux3`와 7개 모델 모두 같다.

### 2.4 위험과 한계

- **`issued` / `answered`가 32-bit이고 `>=`로 비교한다(`:165`).** 2^32 burst를 넘으면 `issued`가 먼저 0 근처로 돌아온다. 그때 token FIFO의 값(작은 수)보다 `answered`(큰 수)가 커서 token이 응답 전에 나간다.
  - 리셋은 bitstream을 올릴 때뿐이라, 한 프로세스 안에서 계속 쌓인다.
  - 추정: STORE 행 하나가 burst 하나(행은 수백 B)이고, Resnet50 출력 activation이 한 장에 약 11 MB면 한 장에 수만 burst다. 초당 수십만 burst면 몇 시간 연속 실행에서 넘는다. 실제 burst 수는 재지 않았다.
  - 고칠 것: `$signed(answered - tq[..][31:0]) >= 0`처럼 차이로 비교한다(날아가는 burst가 2^31보다 적으면 맞음). bitstream을 다시 만들어야 한다.
- **BRESP를 보지 않는다.** HLS store와 같다.
- **wstrb는 늘 전부 1이다.** out entry가 16 B이고 burst가 entry 단위라 문제없다.
- **burst 사이에 1 cycle 빈다.** W 엔진이 마지막 beat를 읽은 다음 cycle에 다음 설명자를 꺼낸다. 행당 cycle이 HLS의 1/8 수준이라 지금은 작다.

## 3. Vivado 연결 (`scripts/vivado.tcl`)

- `:63–75`: `VTA_RTL_LOAD`, `VTA_RTL_STORE`(Makefile `DMA=1 / 2`), `VTA_DMA_MAXOUT`(기본 16)를 읽는다.
- `:243–275`: 켜져 있으면 HLS IP 대신 `load_dma_bd` / `store_dma_bd`를 `load_0` / `store_0`으로 만든다. interface 이름이 같으므로 이후 연결은 그대로다. HP 포트 쪽 SmartConnect 연결에서만 port 이름이 다르다(`:681–682`).
- `:765–770` `VTA_FENCE_EDGE=1`: 결함 행 Y219를 피하는 pblock의 맨 윗줄(SLICE Y218)에 logic을 놓지 않는다.
  - `DMA=2`는 처음에 배선이 3–4개 겹친 채 실패했다. 겹친 곳이 모두 `INT_X10-11Y218`이었다. 그 줄은 위쪽 배선을 쓸 수 없는(`CONTAIN_ROUTING`) 자리다.
  - Y218 SLICE를 금지하자 같은 전략으로 400 MHz WNS +0.011 ns가 나왔다.
- **위험:** `VTA_FENCE_EDGE`는 단일 EVTA의 `y219` fence에서만 의미가 있다. multi4는 Y219를 건너는 RapidWright 흐름이라 쓰지 않는다.

## 4. uop LOAD 합치기 (`vtalib-zcu102-systolic/include/zcu102/cmd_queue.h:971` `EmitUopLoad`)

### 4.1 왜

- compute 모듈은 uop LOAD(HLS `memcpy`, `src/vta.cc:1305`)를 끝낸 뒤에 다음 명령으로 간다. 이 LOAD는 RTL로 바꾸지 않았다.
- vtalib은 GEMM / ALU 명령마다 uop LOAD를 하나씩 냈다. DeiT는 한 장에 5,202번, Resnet50은 2,832번 DDR 지연을 기다렸다.

### 4.2 코드

```cpp
    if (merge && last_uop_ld_ >= 0 && (uint32_t)last_uop_ld_ < insn_queue_.count()) {
      VTAMemInsn *p = reinterpret_cast<VTAMemInsn *>(insn_queue_.data() + last_uop_ld_);
      if (p->opcode == VTA_OPCODE_LOAD && p->memory_type == VTA_MEM_ID_UOP && p->x_size && p->y_size == 1 &&
          (uint32_t)p->sram_base + p->x_size == (uint32_t)t.sram_base &&
          (uint32_t)p->dram_base + p->x_size == (uint32_t)t.dram_base && (uint32_t)p->x_size + t.x_size < 65536) {
        p->x_size += t.x_size;      // 앞 LOAD를 늘리고 새 명령은 만들지 않는다
        p->x_stride = p->x_size;
        return;
      }
    }
```

- 새 uop LOAD가 같은 run의 바로 앞 uop LOAD와 SRAM · DRAM 둘 다 이어지면 앞 LOAD의 `x_size`를 늘린다.
- **왜 맞나:** uop SRAM은 위로만 채워진다. 미리 들어오는 uop의 자리는 그 사이 어떤 명령도 쓰지 않는다. SRAM이 0으로 돌아가면 이어지지 않으므로 합치지 않는다.
- 합쳐진 LOAD가 가졌을 token pop은 명령 queue에 남아 바로 뒤 GEMM / ALU 명령이 갖는다.
- 확인: `_alux3` / `_dma2`에서 켬 / 끔의 conv dump가 7개 모델 모두 같다. 1장 DeiT −1.75 ms, Resnet50 −1.04 ms(`_dma2`).

### 4.3 위험과 한계

- `last_uop_ld_`는 명령 queue 안의 위치다. queue가 비워지면(run 끝) `count()`보다 커지거나 다른 명령을 가리킨다. 그래서 `< count()`와 opcode / memory_type을 다시 확인한다. 같은 위치에 우연히 다른 uop LOAD가 오면 그 LOAD를 늘리게 되는데, 그 경우도 SRAM · DRAM이 이어지는 조건을 다 만족해야 하므로 결과는 맞다.
- 첫 uop LOAD가 커지면 compute가 처음에 더 오래 기다린다. 이어서 쓸 uop를 미리 받는 것이므로 합계는 준다.

## 5. EVTA 4개에 넣기 (multi4 `Makefile`, `scripts/vivado.tcl`)

- `Makefile`: `DMA ?= 0`, `SYSTOLIC=1`이 아니면 오류, 이름에 `_dma` / `_dma2`, `VTA_RTL_LOAD` / `VTA_RTL_STORE`를 export한다. single과 같은 규칙이다.
- `vivado.tcl:88–91`: 세 환경 변수를 읽는다. `:126–127`: RTL 파일을 single의 `rtl/` dir에서 더한다. `:270–285`: EVTA마다 `load_<i>` / `store_<i>`를 RTL 모듈로 만든다. HP 포트 쪽 연결 이름도 고른다.
- 빌드: `VTA_CONTAIN=1` Y219 흐름. 400 MHz에서 배선, Y219 재배선, 배선 뒤 최적화까지 WNS −0.024 ns. PLL 배수만 바꿔(`mmcm_set.tcl ... 11.875`) 395.8 MHz WNS +0.002 ns. HP 포트는 333 MHz.
- **위험:** 400 MHz 판과 클럭이 1 % 다르다. 실행 파일은 클럭을 모르므로 그대로 돈다. bitstream 이름의 `396mhz`가 그 기록이다.

## 6. HP 포트 AFI QoS (`vtalib-zcu102-systolic/lib/zcu102/pynq_driver.cc:230` `SetAfiQos`)

### 6.1 왜

- EVTA 4개에서 VGG16만 `_dma2`가 `_amul_dw`보다 느렸다(514 → 484 fps). 1 copy는 7.04 → 4.93 ms로 빨랐다.
- ZynqMP DDR controller는 포트 3(HP0), 4(HP1 + HP2), 5(HP3)를 돌아가며 받는다. 보드 설정은 셋이 같다(`PCFGR` 0x200f, AFI QoS 모두 7). DDR이 꽉 차면 EVTA 1과 2는 포트 하나의 절반씩만 받는다.
- RTL load는 EVTA마다 약 3 GB/s를 요구해 DDR을 채운다. VGG16의 weight가 큰 층에서 EVTA 1 / 2의 run이 0 / 3의 2배까지 걸렸다(run 8: 758 / 1526 / 1579 / 763 us). 가장 늦은 copy가 전체를 정한다.

### 6.2 코드

```cpp
static void SetAfiQos(int nEvta) {
  static std::once_flag once;
  std::call_once(once, [nEvta] {
    const char *e = getenv("EVTA_AFI_QOS");
    if (e && !strcmp(e, "keep")) return;
    unsigned q[4] = {7, 7, 7, 7};
    if (e && *e) {
      ... sscanf(e, "%u,%u,%u,%u", ...) ...
    } else if (nEvta == 0) {
      return;   // EVTA_NO_BIT_CHECK: the EVTA count is not known
    } else if (nEvta >= 3) {
      q[0] = q[3] = 0;
    }
    for (int i = 0; i < 4; i++) {
      volatile uint32_t *r = static_cast<volatile uint32_t *>(VTAMapRegister(0xFD380000u + i * 0x10000u));
      if (r == MAP_FAILED) return;
      r[0x08 / 4] = q[i];   // AFIFM RDQoS
      r[0x1C / 4] = q[i];   // AFIFM WRQoS
      VTAUnmapRegister((void *)r);
    }
  });
}
```

- `CheckLoadedBitstream`가 이제 EVTA 수를 돌려준다(`:189`). `VTADevice` 생성자가 `SetAfiQos(CheckLoadedBitstream(index))`를 부른다(`:267`).
- QoS 0–3은 DDR controller의 낮은 우선순위 줄(LPR)로 간다(`PCFGQOS0` 경계 3). 7은 정해진 시간을 넘게 기다리면 높은 우선순위가 되는 줄(VPR)로 간다. 그래서 포트 4가 오래 기다리면 먼저 받는다.
- 확인: 6개 모델 dump hash 묶음이 `_amul_dw`와 같다. VGG16 4 copy 484 → 590 fps, MobileNetV2Tf 332 → 340 fps, 나머지는 그대로다. 1 copy는 바뀌지 않는다.

### 6.3 위험과 한계

- **레지스터는 프로세스가 끝나도 남는다.** 새 vtalib 실행 파일은 모두 자기 bitstream에 맞는 값을 쓴다. 그러나 이 변경 전에 빌드한 single EVTA 실행 파일은 multi4 실행 뒤에 HP0 QoS 0인 상태로 돈다. single은 HP0만 쓰고 CPU와만 경쟁하므로 영향은 작을 것으로 보지만 재지 않았다.
- **DDR controller 쪽 설정(`PCFGR` 우선순위, aging, VPR timeout)은 건드리지 않았다.** 그 레지스터는 동작 중에 바꾸면 안전한지 확인하지 않았다.
- **근본 해결은 포트 배치다.** EVTA 2를 HPC 포트(DDR 포트 1 / 2, CCI 경유)로 옮기면 포트 4를 나누지 않는다. bitstream을 다시 만들어야 한다.
- `VTAMapRegister`가 페이지 하나(`VTA_IP_REG_MAP_RANGE`)를 매핑한다. AFIFM 레지스터는 페이지 맨 앞이라 맞다.

## 6.1 wgt를 HP 포트 2개로 (`load_dma.v` `WP2`, 2026-12-04 / 05)

- 바뀐 것: 둘째 AXI read 포트(`araddr1` … `rready1`)와 wgt 쓰기 lane 1(`wgt_addr1` / `wgt_we1` / `wgt_din1`). wgt 명령은 entry를 포트 0(짝), 1(홀)에 번갈아 burst 하나씩 보낸다(`pt`). writer는 상태 `W_W2`에서 두 lane이 beat k를 bank k에 동시에 쓴다. 같은 beat면 lane 1이 한 cycle 기다린다. inp는 포트 0만. BD는 `load_dma2p_bd.v`(`gen_load_dma_bd.py`), `vivado.tcl` `VTA_LOAD_2P`가 HP3를 연다.
- 400 MHz용(12-05): `w_width`를 `W_NEXT`에서 레지스터로, 홀짝 entry 남음 `a0` / `a1`을 미리 계산(`a0nx`, 새 상태 `W_W2S`). 코드와 메모: [evta_gemm_2clk_code_review.md](evta_gemm_2clk_code_review.md) §11.1.1.
- 시험: `rtl/tb/run_load_dma2p.sh` seed 1–4(무작위 명령, SRAM 내용을 HLS load 모델과 비교), `run_load_dma.sh`(WP2 0) PASS. 보드 `_w2` 판들 dump 같음.
- 위험: 홀짝 entry가 다른 DRAM 영역이 아니라 같은 버퍼의 이웃이라, 두 HP 포트가 같은 DDR 포트로 가면 이득이 준다(HP0와 HP3은 다른 포트). wgt entry가 16 beat가 아닌 설정에서는 `a0nx`의 한 cycle 늦음이 틀린다.

## 7. 남은 것

- store의 burst 수 비교를 차이 비교로 고치기(§2.4). 다음 bitstream을 만들 때 같이 넣는다.
- compute 모듈의 uop / bias LOAD도 RTL로(§4).
- multi4에서 EVTA 2를 HPC 포트로(§6.3).
