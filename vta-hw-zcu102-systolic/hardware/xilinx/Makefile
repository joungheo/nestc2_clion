# Licensed to the Apache Software Foundation (ASF) under one
# or more contributor license agreements.  See the NOTICE file
# distributed with this work for additional information
# regarding copyright ownership.  The ASF licenses this file
# to you under the Apache License, Version 2.0 (the
# "License"); you may not use this file except in compliance
# with the License.  You may obtain a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing,
# software distributed under the License is distributed on an
# "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
# KIND, either express or implied.  See the License for the
# specific language governing permissions and limitations
# under the License.

# Directories
ROOTDIR = $(CURDIR)
VTA_HW_DIR = $(CURDIR)/../..
#### JO added (2026-11-27, docs/evta_hw_versions.md): source commit stamps at HLS / Vivado start, build_info.txt beside the .bin
BUILD_INFO := $(VTA_HW_DIR)/../utils/hwver/build_info.sh
BUILD_DIR = $(VTA_HW_DIR)/build/hardware/xilinx
SCRIPT_DIR = $(CURDIR)/scripts
SRC_DIR = $(CURDIR)/src

# Executables
VIVADO_HLS = vivado_hls
VIVADO = vivado
#### JO added: python3 (the Vivado docker may have no `python`), CSIM=1 runs the HLS C simulation first,
#### JOBS = Vivado implementation threads
PYTHON ?= python3
CSIM ?= 0
JOBS ?= 8
#### JO added: PROFILE=1 adds the compute profiling counters (HLS) and the AXI perf monitor (Vivado);
#### built in separate <CONF>_prof dirs and exported as vtahw_<CONF>_prof
PROFILE ?= 0

# Process VTA JSON config
VTA_CONFIG := $(VTA_HW_DIR)/config/vta_config.py
#### JO added: everything the config tcl is derived from
VTA_CONFIG_DEPS := $(VTA_CONFIG) $(VTA_HW_DIR)/config/pkg_config.py $(VTA_HW_DIR)/config/vta_config.json

# Derive config name
#CONF := $(shell python ${VTA_CONFIG} --cfg-str)
CONF := $(shell $(PYTHON) ${VTA_CONFIG} --cfg-str)
#### JO changed: _prof suffix with PROFILE=1
#IP_BUILD_PATH := $(BUILD_DIR)/hls/$(CONF)
#HW_BUILD_PATH := $(BUILD_DIR)/vivado/$(CONF)
#### JO changed (2026-10-27, systolic Phase A): MEM_OREG=1 registers compute's inp/wgt BRAM reads
#### (HLS latency 2, _oreg IP dir), FREQ=<MHz> overrides the PLL (_<FREQ>mhz vivado dir, same IP)
#BUILD_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)
#IP_BUILD_PATH := $(BUILD_DIR)/hls/$(BUILD_NAME)
MEM_OREG ?= 0
FREQ ?=
#### JO changed (2026-10-27, systolic Phase D): SYSTOLIC=1 -> GEMM in the RTL unit gemm_sa (-DVTA_SYSTOLIC, _sa dirs)
SYSTOLIC ?= 0
#IP_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(MEM_OREG)),_oreg)
#### JO changed (2026-11-11, ALU extension, docs/evta_isa_ext.md 8.8): ALUX=1 -> ALU operations 4-11 and the ALU lut_en
#### (-DVTA_ALUX, needs SYSTOLIC=1; _alux dirs and bitstream name, which vtalib checks)
ALUX ?= 0
#### JO added (2026-11-22): ALUX_NOIMM=1 -> vta.cc VTA_ALUX_NO_IMM_LOOP (imm ops in the slot loop only; fewer LUTs), _ni in the IP name
ALUX_NOIMM ?= 0
#### JO added (2026-11-23): ALUMUL=1 -> vta.cc VTA_ALU_MUL: only ALU MUL with an immediate (operation 4) in the imm loop,
#### no other extended operation (the one the CNN bundles use; multi4 fits); _amul in the IP name, which vtalib checks
ALUMUL ?= 0
ifeq ($(ALUMUL)$(ALUX),11)
$(error ALUMUL=1 with ALUX=1: ALUX already has MUL)
endif
ifeq ($(ALUMUL)$(SYSTOLIC),10)
$(error ALUMUL=1 needs SYSTOLIC=1 (the imm loop of the systolic compute))
endif
#### JO added (2026-11-23): ALUBC=1 (with ALUMUL=1) -> vta.cc VTA_ALU_BC: a vector MIN / MAX / ADD / SHR with one uop and
#### src_factor_in 0 (broadcast src, e.g. the depthwise per-channel shift) in the imm loop at II 1; _bc in the IP name
ALUBC ?= 0
ifeq ($(ALUBC)$(ALUMUL),10)
$(error ALUBC=1 needs ALUMUL=1)
endif
#IP_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(MEM_OREG)),_oreg)$(if $(filter 1,$(SYSTOLIC)),_sa)
#### JO added (2026-11-23): ALUX_STEP1=1 (with ALUX=1) -> src/vta_alux1.cc, the ALU extension step 1 (11-14 source), "_alux1" in the IP name
ALUX_STEP1 ?= 0
#IP_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(MEM_OREG)),_oreg)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux)$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)
#### JO added (2026-11-24, docs/evta_dw_unit.md): DWU=1 -> the depthwise window unit (gemm_sa sa_dw.v, vta.cc VTA_DWU), "_dw" in the name
DWU ?= 0
ifeq ($(DWU)$(SYSTOLIC),10)
$(error DWU=1 needs SYSTOLIC=1 (the unit is in gemm_sa))
endif
#IP_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(MEM_OREG)),_oreg)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux$(if $(filter 1,$(ALUX_STEP1)),1))$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)
#### JO added (2026-11-30, docs/evta_dma.md): DMA=1 -> the RTL load module (rtl/load_dma.v, vivado.tcl VTA_RTL_LOAD), "_dma" in
#### the Vivado build name (not in the HLS IP name: the HLS IPs are the same; the HLS load is listed but not used)
#### 2026-12-01: DMA=2 -> also the RTL store module (rtl/store_dma.v, VTA_RTL_STORE), "_dma2"
DMA ?= 0
#### JO added (2026-12-01, docs/evta_fusion_gemm_design.md §10): GEMM=p2c2 -> gemm_sa_mx (two pixels per DSP x two arrays, 4 x the
#### MACs), the HLS compute with VTA_SA_MX ("_p2c2" in the IP name); needs SYSTOLIC=1, DMA=2
#### 2026-12-02: DWU=1 allowed (sa_dw beside array 0 of gemm_sa_mx, docs/evta_fusion_gemm_design.md §11)
GEMM ?=
ifeq ($(GEMM),p2c2)
ifneq ($(SYSTOLIC)$(DMA),12)
$(error GEMM=p2c2 needs SYSTOLIC=1 DMA=2)
endif
endif
#### JO added (2026-12-03, docs/evta_gemm_2clk.md §6): GEMM=2clk -> gemm_sa + sa_uexp (the uop loops) on their own clock
#### (rtl/gemm_2clk.v) at 2 x FREQ (the crossings assume aligned edges, one MMCM); the HLS compute sends one GEMM instruction
#### (vta.cc VTA_GEMM_2CLK, "_2clk" in the IP name); needs SYSTOLIC=1, FREQ and no GEMM=p2c2
ifeq ($(GEMM),2clk)
ifneq ($(SYSTOLIC),1)
$(error GEMM=2clk needs SYSTOLIC=1)
endif
ifeq ($(FREQ),)
$(error GEMM=2clk needs FREQ=<MHz of the EVTA clock>)
endif
endif
#### JO added (2026-12-05, docs/evta_gemm_2clk.md §10): GEMM=2clka GFREQ=<MHz> -> the GEMM clock at GFREQ, any ratio to FREQ (clk_f
#### >= about 1.3 x FREQ; rtl/gemm_2clka.v: acc / out through a bridge of two LUT RAM rings), the HLS compute reads acc with latency
#### ACCLAT (default 9, at most 9; vta.cc VTA_ACC_LAT; rtl/gemm_2clka.v has the latency budget), "_2clka<ACCLAT>" in the IP name, "_g<GFREQ>" in the build name
ACCLAT ?= 9
GFREQ ?=
ifeq ($(GEMM),2clka)
ifneq ($(SYSTOLIC),1)
$(error GEMM=2clka needs SYSTOLIC=1)
endif
ifeq ($(and $(FREQ),$(GFREQ)),)
$(error GEMM=2clka needs FREQ=<MHz of the EVTA clock> GFREQ=<MHz of the GEMM clock>)
endif
endif
#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): K2=1 -> 32 x 16 GEMM (gemm_sa K2: inp entries of 32 channels, a second
#### array for the upper 16; uop bit 61 = kp, bits 35.. = wgt2), "_k2" in the build name (the HLS IP is the same); needs GEMM=2clka
#### and DMA=2 (the load writes the inp half picked by index bit 15)
K2 ?= 0
export VTA_K2 := $(K2)
#### JO added (2026-12-07, as vta-hw-zcu102-multi4, docs/evta_gemm_2clk.md §10.8): G2ABN=1 -> gemm_2clka BN (acc B write data as one
#### 128-bit lane in the request ring, 1,492 -> 1,048 bit), "_bn" in the build name (the HLS IP is the same)
G2ABN ?= 0
export VTA_G2A_BN := $(G2ABN)
ifeq ($(K2),1)
ifneq ($(GEMM)$(DMA),2clka2)
$(error K2=1 needs GEMM=2clka DMA=2)
endif
endif
#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): O2=1 -> 32 x 32 GEMM (gemm_sa O2: two more arrays for kernel k + 1, acc / out
#### in two halves inside gemm_2clk_bd, the store reads out through st_out; uop bit 60 = op), "_o2" in the build name (the HLS IP is
#### the same); needs K2=1
O2 ?= 0
export VTA_O2 := $(O2)
#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.10): PK=1 (with O2=1) -> the output pair by DSP packing (gemm_sa PK: two packed
#### 16 x 16 arrays instead of four; weights must be -127..127, vtalib clamps them on "_o2pk"), "_o2pk" in the build name
#### JO changed (2026-12-08): the name piece is "_o2pkh" (h: the load clips the weights, load_dma WCLIP; "_o2pk" bitstreams before it
#### need the vtalib clip)
PK ?= 0
export VTA_PK := $(PK)
#### JO added (2026-12-09, docs/evta_gemm_32x32.md §6): DW2=1 (with O2=1, DWU=1) -> two depthwise channel blocks per step (gemm_sa DW2: a
#### second window unit over the upper inp half and wgt2 into the upper acc half), "_dw2" after "_o2[pkh]"; vtalib uses it on "_dw2"
DW2 ?= 0
export VTA_DW2 := $(DW2)
ifeq ($(DW2),1)
ifneq ($(O2)$(DWU),11)
$(error DW2=1 needs O2=1 and DWU=1)
endif
endif
ifeq ($(O2),1)
ifneq ($(K2),1)
$(error O2=1 needs K2=1)
endif
endif
ifneq ($(filter 10 20,$(DMA)$(SYSTOLIC)),)
$(error DMA=1/2 needs SYSTOLIC=1)
endif
#### JO added (2026-12-04, docs/evta_gemm_2clk.md §9): LOAD2P=1 -> the RTL load reads the weights over two HP ports (HP0 and
#### HP3; rtl/load_dma.v WP2, load_dma2p_bd.v, vivado.tcl VTA_LOAD_2P), "_w2" after "_dma<n>"; needs DMA=1/2
LOAD2P ?= 0
ifeq ($(LOAD2P),1)
ifeq ($(filter 1 2,$(DMA)),)
$(error LOAD2P=1 needs DMA=1 or DMA=2)
endif
endif
#IP_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(MEM_OREG)),_oreg)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux$(if $(filter 1,$(ALUX_STEP1)),1))$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)$(if $(filter 1,$(DWU)),_dw)
#IP_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(MEM_OREG)),_oreg)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux$(if $(filter 1,$(ALUX_STEP1)),1))$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)$(if $(filter 1,$(DWU)),_dw)$(if $(filter p2c2,$(GEMM)),_p2c2)$(if $(filter 2clk,$(GEMM)),_2clk)$(if $(filter 2clka,$(GEMM)),_2clka$(ACCLAT))
#IP_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(MEM_OREG)),_oreg)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux$(if $(filter 1,$(ALUX_STEP1)),1))$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)$(if $(filter 1,$(DWU)),_dw)$(if $(filter 1,$(RQACC)),_rqa)$(if $(filter p2c2,$(GEMM)),_p2c2)$(if $(filter 2clk,$(GEMM)),_2clk)$(if $(filter 2clka,$(GEMM)),_2clka$(ACCLAT))
#### JO changed (2026-12-12): + _opg (OPG, the HLS IP sends out_page) after _2clka<LH>
IP_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(MEM_OREG)),_oreg)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux$(if $(filter 1,$(ALUX_STEP1)),1))$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)$(if $(filter 1,$(DWU)),_dw)$(if $(filter 1,$(RQACC)),_rqa)$(if $(filter p2c2,$(GEMM)),_p2c2)$(if $(filter 2clk,$(GEMM)),_2clk)$(if $(filter 2clka,$(GEMM)),_2clka$(ACCLAT))$(if $(filter 1,$(OPG)),_opg)$(if $(filter 1,$(BFOLD)),_bf)
#### JO changed (2026-10-28, systolic D8): IMPL_STRATEGY=<Vivado impl strategy>, BUILD_TAG=<suffix of the vivado dir>
#BUILD_NAME := $(IP_NAME)$(if $(FREQ),_$(FREQ)mhz)
IMPL_STRATEGY ?=
BUILD_TAG ?=
#BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(filter 1,$(LOAD2P)),_w2)$(if $(FREQ),_$(FREQ)mhz)$(if $(filter 2clka,$(GEMM)),_g$(GFREQ))$(if $(BUILD_TAG),_$(BUILD_TAG))
#BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(filter 1,$(LOAD2P)),_w2)$(if $(FREQ),_$(FREQ)mhz)$(if $(filter 2clka,$(GEMM)),_g$(GFREQ)$(if $(filter 1,$(G2ABN)),_bn))$(if $(filter 1,$(K2)),_k2)$(if $(filter 1,$(O2)),_o2$(if $(filter 1,$(PK)),pkh))$(if $(filter 1,$(DW2)),_dw2)$(if $(BUILD_TAG),_$(BUILD_TAG))
#### JO changed (2026-12-11): + _st1 (STHP1) after _w2, _grqa (GRQA) after _dw2
#BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(filter 1,$(LOAD2P)),_w2)$(if $(filter 1,$(STHP1)),_st1)$(if $(FREQ),_$(FREQ)mhz)$(if $(filter 2clka,$(GEMM)),_g$(GFREQ)$(if $(filter 1,$(G2ABN)),_bn))$(if $(filter 1,$(K2)),_k2)$(if $(filter 1,$(O2)),_o2$(if $(filter 1,$(PK)),pkh))$(if $(filter 1,$(DW2)),_dw2)$(if $(filter 1,$(GRQA)),_grqa)$(if $(BUILD_TAG),_$(BUILD_TAG))
#### JO changed (2026-12-11): _w2i with INP2P=1
#BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(filter 1,$(LOAD2P)),_w2$(if $(filter 1,$(INP2P)),i))$(if $(filter 1,$(STHP1)),_st1)$(if $(FREQ),_$(FREQ)mhz)$(if $(filter 2clka,$(GEMM)),_g$(GFREQ)$(if $(filter 1,$(G2ABN)),_bn))$(if $(filter 1,$(K2)),_k2)$(if $(filter 1,$(O2)),_o2$(if $(filter 1,$(PK)),pkh))$(if $(filter 1,$(DW2)),_dw2)$(if $(filter 1,$(GRQA)),_grqa)$(if $(BUILD_TAG),_$(BUILD_TAG))
#### JO changed (2026-12-11): + _sr (STRES) after _st1
#BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(filter 1,$(LOAD2P)),_w2$(if $(filter 1,$(INP2P)),i))$(if $(filter 1,$(STHP1)),_st1)$(if $(filter 1,$(STRES)),_sr)$(if $(filter 1,$(SPOOL)),_sp)$(if $(filter 1,$(ST2)),_s2)$(if $(FREQ),_$(FREQ)mhz)$(if $(filter 2clka,$(GEMM)),_g$(GFREQ)$(if $(filter 1,$(G2ABN)),_bn))$(if $(filter 1,$(K2)),_k2)$(if $(filter 1,$(O2)),_o2$(if $(filter 1,$(PK)),pkh))$(if $(filter 1,$(DW2)),_dw2)$(if $(filter 1,$(GRQA)),_grqa)$(if $(BUILD_TAG),_$(BUILD_TAG))
#### JO changed (2026-12-16): + _st03 (STALT)
#BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(filter 1,$(LOAD2P)),_w2$(if $(filter 1,$(INP2P)),i))$(if $(filter 1,$(STHP1)),_st1)$(if $(filter 1,$(STALT)),_st03)$(if $(filter 2,$(STALT)),_st03j)$(if $(filter 1,$(STRES)),_sr)$(if $(filter 1,$(SPOOL)),_sp)$(if $(filter 1,$(ST2)),_s2)$(if $(FREQ),_$(FREQ)mhz)$(if $(filter 2clka,$(GEMM)),_g$(GFREQ)$(if $(filter 1,$(G2ABN)),_bn))$(if $(filter 1,$(K2)),_k2)$(if $(filter 1,$(O2)),_o2$(if $(filter 1,$(PK)),pkh))$(if $(filter 1,$(DW2)),_dw2)$(if $(filter 1,$(GRQA)),_grqa)$(if $(BUILD_TAG),_$(BUILD_TAG))
#### JO changed (2026-12-18): + _wc512 (WCUT), + _tc (THINC)
BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(filter 1,$(LOAD2P)),_w2$(if $(filter 1,$(INP2P)),i))$(if $(filter 1,$(STHP1)),_st1)$(if $(filter 1,$(STALT)),_st03)$(if $(filter 2,$(STALT)),_st03j)$(if $(filter 1,$(STRES)),_sr)$(if $(filter 1,$(SPOOL)),_sp)$(if $(filter 1,$(ST2)),_s2)$(if $(filter 1,$(WCUT)),_wc512)$(if $(filter 1,$(THINC)),_tc)$(if $(filter 2,$(THINC)),_tcf)$(if $(filter 1,$(CRTL)),_cr)$(if $(filter 1,$(FRTL)),_fr)$(if $(FREQ),_$(FREQ)mhz)$(if $(filter 2clka,$(GEMM)),_g$(GFREQ)$(if $(filter 1,$(G2ABN)),_bn))$(if $(filter 1,$(K2)),_k2)$(if $(filter 1,$(O2)),_o2$(if $(filter 1,$(PK)),pkh))$(if $(filter 1,$(DW2)),_dw2)$(if $(filter 1,$(GRQA)),_grqa)$(if $(BUILD_TAG),_$(BUILD_TAG))
export VTA_IMPL_STRATEGY := $(IMPL_STRATEGY)
IP_BUILD_PATH := $(BUILD_DIR)/hls/$(IP_NAME)
export VTA_MEM_OREG := $(MEM_OREG)
export VTA_SYSTOLIC := $(SYSTOLIC)
export VTA_ALUX := $(ALUX)
export VTA_ALUX_NOIMM := $(ALUX_NOIMM)
export VTA_ALU_MUL := $(ALUMUL)
#### JO added (2026-12-10): RQACC=1 -> vta.cc VTA_RQ_ACC: the ALU imm loop writes the requantized int8 into acc with rq_acc
#### (a conv's requantize in acc in one instruction; vtalib-systolic VTAHasRqAcc, "_rqa" in the IP name); needs ALUMUL=1 (the
#### imm loop without the ALU extension)
RQACC ?= 0
ifeq ($(RQACC)$(ALUMUL),10)
$(error RQACC=1 needs ALUMUL=1)
endif
export VTA_RQ_ACC := $(RQACC)
export VTA_ALU_BC := $(ALUBC)
export VTA_DWU := $(DWU)
export VTA_RTL_LOAD := $(if $(filter 1 2,$(DMA)),1,0)
export VTA_RTL_STORE := $(if $(filter 2,$(DMA)),1,0)
export VTA_LOAD_2P := $(if $(filter 1,$(LOAD2P)),1,0)
#### JO added (2026-12-11, docs/resnet50_optimization.md §5.10): STHP1=1 -> the RTL store writes through its own HP port (axi_smc2 ->
#### S_AXI_HP1_FPD, DDR port 4; the rest stays on HP0 = DDR port 3, LOAD2P's weights on HP3 = DDR port 5), "_st1" after "_w2";
#### needs DMA=2. GRQA=1 -> gemm_sa / sa_rmw GRQA: a GEMM instruction with rq round 3 also writes the requantized int8 into acc
#### (vtalib-systolic evtaGemmRqAcc: a 1 x 1 conv's requantize for its epilogue without the ALU pass), "_grqa" after "_dw2"; needs
#### GEMM=2clka (the HLS IP is the same)
STHP1 ?= 0
ifeq ($(STHP1)$(DMA),12)
else ifeq ($(STHP1),1)
$(error STHP1=1 needs DMA=2)
endif
GRQA ?= 0
#### JO added (2026-12-11): INP2P=1 (with LOAD2P=1) -> load_dma IP2: the inp LOAD bursts alternate over the two read ports (HP0 /
#### HP3) as the weights do, "_w2i" for "_w2"
INP2P ?= 0
ifeq ($(INP2P)$(LOAD2P),10)
$(error INP2P=1 needs LOAD2P=1)
endif
export VTA_INP_2P := $(if $(filter 1,$(INP2P)),1,0)
export VTA_STORE_HP1 := $(if $(filter 1,$(STHP1)),1,0)
export VTA_GRQA := $(if $(filter 1,$(GRQA)),1,0)
#### JO added (2026-12-11, docs/resnet50_optimization.md §5.13): STRES=1 -> store_dma RES: the store reads a residual tensor and adds it
#### (requantize, clips) before the write (VTAMemInsn pad bits; vtalib-systolic evtaStoreRes), "_sr" after "_st1"; needs DMA=2
STRES ?= 0
ifeq ($(STRES)$(DMA),12)
else ifeq ($(STRES),1)
$(error STRES=1 needs DMA=2)
endif
export VTA_STORE_RES := $(if $(filter 1,$(STRES)),1,0)
#### JO added (2026-12-13, docs/resnet50_optimization.md §5.22): SPOOL=1 -> store_dma POOL: the store reads a conv tile and writes its
#### 3 x 3 / 2 or 2 x 2 / 2 max pool (VTAMemInsn spool [191:160]; vtalib-systolic evtaStorePool), "_sp" after "_sr"; needs DMA=2
SPOOL ?= 0
ifeq ($(SPOOL)$(DMA),12)
else ifeq ($(SPOOL),1)
$(error SPOOL=1 needs DMA=2)
endif
export VTA_STORE_POOL := $(if $(filter 1,$(SPOOL)),1,0)
#### JO added (2026-12-15, docs/resnet50_optimization.md §5.26): ST2=1 -> the store with two lanes (rtl/store_dma2.v): two STOREs at
#### once, one per out half, lane 1 writing through HP3 and reading its residual through HP2; "_s2" after "_sp". Needs STHP1=1,
#### LOAD2P=1, O2=1. vtalib marks the STOREs that lie in one half (VTAMemInsn bit 241) on a "_s2" bitstream.
ST2 ?= 0
ifeq ($(ST2)$(STHP1)$(LOAD2P)$(O2),1111)
else ifeq ($(ST2),1)
$(error ST2=1 needs STHP1=1 LOAD2P=1 O2=1)
endif
export VTA_STORE_2L := $(if $(filter 1,$(ST2)),1,0)
#### JO added (2026-12-16, docs/resnet50_optimization.md §5.33): STALT=1 -> rtl/store_dma_alt.v: the store's bursts (<= 32 beats)
#### alternate between HP0 and HP3, the ports of the load (no port of its own: two HP ports in all), "_st03" in the place of
#### "_st1". Needs DMA=2 LOAD2P=1, not with STHP1=1 / ST2=1. vtalib: the same instructions (write QoS of HP0 / HP3, pynq_driver.cc).
STALT ?= 0
#### JO changed (2026-12-16, §5.34): STALT=2 -> "_st03j": the store's two ports take the load's SmartConnect inputs (store_dma_altj_bd,
#### sda_rjoin joins the read channels; the load's read pins go to store_0), no SmartConnect input of the store's own
ifeq ($(filter 1 2,$(STALT)),)
else ifneq ($(DMA)$(LOAD2P)$(STHP1)$(ST2),2100)
$(error STALT=1|2 needs DMA=2 LOAD2P=1 STHP1=0 ST2=0)
endif
#export VTA_STORE_ALT := $(if $(filter 1,$(STALT)),1,0)
export VTA_STORE_ALT := $(if $(filter 1 2,$(STALT)),$(STALT),0)
#### JO added (2026-12-12, docs/resnet50_optimization.md §5.17): OPG=1 -> two out pages: VTAGemInsn out_page (the HLS IP sends it,
#### vta.cc VTA_OPG) -> sa_uexp / sa_ctrl / gemm_sa: the GEMM's out writes at entry + page x 2^DW, the out halves of gemm_2clk_bd
#### twice as deep (vtalib-systolic evtaOutPage: the STOREs of a group read its page while the next group writes the other one),
#### "_opg" after "_2clka<LH>"; needs O2=1
OPG ?= 0
ifeq ($(OPG)$(O2),10)
$(error OPG=1 needs O2=1)
endif
export VTA_OPG := $(if $(filter 1,$(OPG)),1,0)
#### JO added (2026-12-12, docs/resnet50_optimization.md §5.18): BFOLD=1 -> the bias in the first GEMM: VTAGemInsn bias_add / bias_base
#### (the HLS IP sends them, vta.cc VTA_BFOLD) -> sa_uexp counts bias_base + it_out, sa_rmw reads that acc row instead of dst (vtalib-systolic
#### evtaBiasFold: a 1 x 1 conv's first input block's GEMM starts from the bias, no bias reset pass), "_bf" after "_opg"; needs O2=1
BFOLD ?= 0
ifeq ($(BFOLD)$(O2),10)
$(error BFOLD=1 needs O2=1)
endif
export VTA_BFOLD := $(if $(filter 1,$(BFOLD)),1,0)
#### JO added (2026-12-18, docs/evta_resource_shrink.md 6): WCUT=1 -> the wgt banks half as deep (2 x 512 entries, BRAM36 128 -> 64):
#### vivado.tcl VTA_WGT_CUT, load_dma*_bd / gemm_2clk_bd WCUT drop entry address bit 9; the ISA stays. "_wc512" after "_sp" / "_s2";
#### needs DMA=1|2 and GEMM=2clk|2clka (the wrappers with the parameter). vtalib-systolic: 512 entries per half on a "_wc512" bitstream
WCUT ?= 0
ifeq ($(WCUT),1)
ifeq ($(filter 1 2,$(DMA)),)
$(error WCUT=1 needs DMA=1|2)
endif
ifeq ($(filter 2clk 2clka,$(GEMM)),)
$(error WCUT=1 needs GEMM=2clk|2clka)
endif
endif
export VTA_WGT_CUT := $(if $(filter 1,$(WCUT)),1,0)
#### JO added (2026-12-18, docs/evta_resource_shrink.md 7): THINC=1 -> no SmartConnect on the data path (vivado.tcl VTA_THINC:
#### rtl/axi_thin.v + two axi_clock_converters instead of axi_smc0 / axi_smc1). "_tc" after "_wc512". Needs STALT=2.
THINC ?= 0
ifneq ($(filter 1 2,$(THINC)),)
ifneq ($(STALT),2)
$(error THINC=1 needs STALT=2)
endif
endif
#export VTA_THINC := $(if $(filter 1,$(THINC)),1,0)
#### JO changed (2026-12-18): THINC=2 ("_tcf") = THINC=1 + a 512-beat read FIFO per HP port (2 BRAM36 each)
export VTA_THINC := $(if $(filter 1 2,$(THINC)),$(THINC),0)
#### JO added (2026-12-18, docs/evta_resource_shrink.md 10): CRTL=1 -> compute in RTL (rtl/compute_rtl.v, vivado.tcl VTA_CRTL), "_cr"
#### after "_tcf". Needs THINC, GEMM=2clka, OPG=1, BFOLD=1 (checked in vivado.tcl).
CRTL ?= 0
export VTA_CRTL := $(if $(filter 1,$(CRTL)),1,0)
#### JO added (2026-12-19, docs/evta_resource_shrink.md 11): FRTL=1 -> fetch in RTL (rtl/fetch_rtl.v, vivado.tcl VTA_FRTL), "_fr"; needs THINC
FRTL ?= 0
export VTA_FRTL := $(if $(filter 1,$(FRTL)),1,0)
export VTA_SA_MX := $(if $(filter p2c2,$(GEMM)),1,0)
export VTA_GEMM_2CLK := $(if $(filter 2clk 2clka,$(GEMM)),1,0)
export VTA_GEMM_ASYNC := $(if $(filter 2clka,$(GEMM)),1,0)
export VTA_ACC_LAT := $(if $(filter 2clka,$(GEMM)),$(ACCLAT))
export VTA_GFREQ := $(GFREQ)
export VTA_ALUX_STEP1 := $(ALUX_STEP1)
export VTA_FREQ := $(FREQ)
HW_BUILD_PATH := $(BUILD_DIR)/vivado/$(BUILD_NAME)

# Config files
#### JO changed: one config tcl per CONF, so a different vta_config.json does not reuse a stale one
#CONFIG_TCL = $(BUILD_DIR)/include/vta_config.tcl
CONFIG_TCL = $(BUILD_DIR)/include/$(CONF)/vta_config.tcl

# IP file path
#### JO changed: a stamp written after all four stages are exported (was the compute zip only)
#IP_PATH := $(BUILD_DIR)/hls/$(CONF)/vta_compute/soln/impl/ip/xilinx_com_hls_compute_1_0.zip
IP_PATH := $(IP_BUILD_PATH)/.done
IP_ZIPS := $(foreach s,fetch load compute store,$(IP_BUILD_PATH)/vta_$(s)/soln/impl/ip/xilinx_com_hls_$(s)_1_0.zip)

# Bitstream file path
#### JO changed: export name vtahw_<CONF>, so the .bin never overwrites the bitstream in use on the board
#### (/lib/firmware/zcu102_1x16_i8w8a32_16_16_19_18.bin has the same CONF string)
#BIT_PATH := $(BUILD_DIR)/vivado/$(CONF)/export/$(CONF).bit
EXPORT_NAME ?= vtahw_$(BUILD_NAME)
BIT_PATH := $(HW_BUILD_PATH)/export/$(EXPORT_NAME).bit
#### JO added: .bin for /lib/firmware (fpga_manager)
BIN_PATH := $(BIT_PATH:.bit=.bin)

#.PHONY: all ip bit clean clean_all
.PHONY: all ip bit bin clean cleanall

all: bit
ip: $(IP_PATH)
bit: $(BIT_PATH)
bin: $(BIN_PATH)

#### JO changed: order-only dependency on the dir, config tcl rebuilt when its inputs change
#$(BUILD_DIR)/include:
#	mkdir -p $@
#
#$(CONFIG_TCL): | $(BUILD_DIR)/include
#	python $(VTA_CONFIG) --export-tcl $@
$(CONFIG_TCL): $(VTA_CONFIG_DEPS) $(VTA_HW_DIR)/include/vta/hw_spec.h
	mkdir -p $(dir $@)
	$(PYTHON) $(VTA_CONFIG) --export-tcl $@

#### JO changed: also depends on hw_spec.h and hls.tcl; fails unless all four IPs exist
#$(IP_PATH): $(SRC_DIR)/* $(CONFIG_TCL)
$(IP_PATH): $(SRC_DIR)/* $(VTA_HW_DIR)/include/vta/hw_spec.h $(SCRIPT_DIR)/hls.tcl $(CONFIG_TCL)
	mkdir -p $(IP_BUILD_PATH)
	-$(BUILD_INFO) src $(IP_BUILD_PATH)/src_hls.txt
	cd $(IP_BUILD_PATH) && \
		$(VIVADO_HLS) \
		-f $(SCRIPT_DIR)/hls.tcl \
		-tclargs \
			$(VTA_HW_DIR) \
			$(CONFIG_TCL) \
			$(CSIM) \
			$(PROFILE)
	ls $(IP_ZIPS)
	touch $@

#### JO changed: batch mode, export name = EXPORT_NAME, JOBS threads; rebuilt when vivado.tcl changes
#$(BIT_PATH): $(IP_PATH)
#### JO changed (2026-10-27, systolic Phase D): with SYSTOLIC=1 the bitstream also depends on the gemm_sa RTL
#$(BIT_PATH): $(IP_PATH) $(SCRIPT_DIR)/vivado.tcl
SA_RTL := $(if $(filter 1,$(SYSTOLIC)),$(wildcard $(SCRIPT_DIR)/../rtl/*.v))
#### JO changed (2026-12-19, docs/evta_resource_shrink.md 11): with fetch, load, compute and store all in RTL (FRTL=1 CRTL=1 DMA=2)
#### no HLS IP is used: the bitstream does not depend on the HLS step (no vivado_hls run, src/vta.cc not compiled)
#$(BIT_PATH): $(IP_PATH) $(SCRIPT_DIR)/vivado.tcl $(SA_RTL)
NO_HLS := $(if $(and $(filter 1,$(FRTL)),$(filter 1,$(CRTL)),$(filter 2,$(DMA))),1)
$(BIT_PATH): $(if $(NO_HLS),,$(IP_PATH)) $(SCRIPT_DIR)/vivado.tcl $(SA_RTL)
	mkdir -p $(HW_BUILD_PATH)
	-$(BUILD_INFO) src $(HW_BUILD_PATH)/src_vivado.txt
	cd $(HW_BUILD_PATH) && \
		$(VIVADO) \
		-mode batch \
		-source $(SCRIPT_DIR)/vivado.tcl \
		-tclargs \
			$(IP_BUILD_PATH) \
			$(CONFIG_TCL) \
			$(EXPORT_NAME) \
			$(JOBS) \
			$(PROFILE)

#### JO added
$(BIN_PATH): $(BIT_PATH)
	$(PYTHON) $(SCRIPT_DIR)/bit2bin.py $< $@
	-$(BUILD_INFO) write $@ --src $(IP_BUILD_PATH)/src_hls.txt --src $(HW_BUILD_PATH)/src_vivado.txt \
		--timing $(@:.bin=.timing.rpt) --util $(@:.bin=.utilization.rpt)

clean:
	rm -rf *.out *.log

cleanall: clean
	rm -rf $(BUILD_DIR)
