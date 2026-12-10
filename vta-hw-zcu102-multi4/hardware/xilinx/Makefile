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
#### JO added: number of EVTA cores in the bitstream (1-4, one PS HP port each)
NUM_EVTA ?= 4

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
#### JO changed: + _<N>evta
#BUILD_NAME := $(CONF)$(if $(filter 1,$(PROFILE)),_prof)
#BUILD_NAME := $(CONF)_$(NUM_EVTA)evta$(if $(filter 1,$(PROFILE)),_prof)
#IP_BUILD_PATH := $(BUILD_DIR)/hls/$(BUILD_NAME)
#### JO changed (2026-10-27): FREQ=<MHz> overrides the PLL frequency of the config (same IP, _<FREQ>mhz vivado dir)
FREQ ?=
#### JO changed (2026-10-28, systolic Phase D, docs/evta_systolic_design.md): SYSTOLIC=1 -> GEMM in the RTL unit gemm_sa per EVTA
#### (RTL from vta-hw-zcu102-systolic/hardware/xilinx/rtl, _sa dirs), IMPL_STRATEGY / BUILD_TAG as in that tree
SYSTOLIC ?= 0
IMPL_STRATEGY ?=
BUILD_TAG ?=
#IP_NAME := $(CONF)_$(NUM_EVTA)evta$(if $(filter 1,$(PROFILE)),_prof)
#BUILD_NAME := $(IP_NAME)$(if $(FREQ),_$(FREQ)mhz)
#IP_NAME := $(CONF)_$(NUM_EVTA)evta$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(SYSTOLIC)),_sa)
#### JO changed (2026-11-22, as vta-hw-zcu102-systolic): ALUX=1 -> the ALU extension (-DVTA_ALUX, needs SYSTOLIC=1; _alux in
#### the dirs and the bitstream name, which vtalib checks)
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
#### JO added (2026-11-23): ALUX_STEP1=1 (with ALUX=1) -> src/vta_alux1.cc, the ALU extension step 1 (11-14 source), "_alux1" in the IP name
ALUX_STEP1 ?= 0
#IP_NAME := $(CONF)_$(NUM_EVTA)evta$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux)$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)
#### JO added (2026-11-25, docs/evta_dw_unit.md): DWU=1 -> the depthwise window unit (gemm_sa sa_dw.v, vta.cc VTA_DWU), "_dw" in the name
DWU ?= 0
ifeq ($(DWU)$(SYSTOLIC),10)
$(error DWU=1 needs SYSTOLIC=1 (the unit is in gemm_sa))
endif
#IP_NAME := $(CONF)_$(NUM_EVTA)evta$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux$(if $(filter 1,$(ALUX_STEP1)),1))$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)
#IP_NAME := $(CONF)_$(NUM_EVTA)evta$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux$(if $(filter 1,$(ALUX_STEP1)),1))$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)$(if $(filter 1,$(DWU)),_dw)
IP_NAME := $(CONF)_$(NUM_EVTA)evta$(if $(filter 1,$(PROFILE)),_prof)$(if $(filter 1,$(SYSTOLIC)),_sa)$(if $(filter 1,$(ALUX)),_alux$(if $(filter 1,$(ALUX_STEP1)),1))$(if $(filter 1,$(ALUX_NOIMM)),_ni)$(if $(filter 1,$(ALUMUL)),_amul)$(if $(filter 1,$(ALUBC)),_bc)$(if $(filter 1,$(DWU)),_dw)$(if $(filter 1,$(RQACC)),_rqa)
#### JO added (2026-12-01, docs/evta_dma.md): DMA=1 -> the RTL load module of vta-hw-zcu102-systolic (rtl/load_dma.v) in every
#### EVTA, DMA=2 -> also the RTL store (rtl/store_dma.v); "_dma" / "_dma2" in the Vivado build name (the HLS IPs are the same)
DMA ?= 0
ifneq ($(filter 10 20,$(DMA)$(SYSTOLIC)),)
$(error DMA=1/2 needs SYSTOLIC=1)
endif
#### JO added (2026-12-03, as vta-hw-zcu102-systolic, docs/evta_fusion_gemm_design.md §12): GEMM=p2c2 -> gemm_sa_mx (two pixels per
#### DSP x two arrays) in every EVTA, the HLS compute with VTA_SA_MX ("_p2c2" in the IP name); needs SYSTOLIC=1 DMA=2
GEMM ?=
ifeq ($(GEMM),p2c2)
ifneq ($(SYSTOLIC)$(DMA),12)
$(error GEMM=p2c2 needs SYSTOLIC=1 DMA=2)
endif
endif
#### JO added (2026-12-03, as vta-hw-zcu102-systolic, docs/evta_gemm_2clk.md §8): GEMM=2clk -> gemm_2clk (gemm_sa + sa_uexp) per EVTA on
#### a second PLL output at 2 x FREQ; needs SYSTOLIC=1 and FREQ ("_2clk" in the IP name)
ifeq ($(GEMM),2clk)
ifneq ($(SYSTOLIC),1)
$(error GEMM=2clk needs SYSTOLIC=1)
endif
ifeq ($(FREQ),)
$(error GEMM=2clk needs FREQ=<MHz of the EVTA clock>)
endif
endif
#### JO added (2026-12-06, as vta-hw-zcu102-systolic, docs/evta_gemm_2clk.md §10.6): GEMM=2clka GFREQ=<MHz> -> gemm_2clka per EVTA (acc / out
#### through a bridge, the GEMM clock at GFREQ, any ratio to FREQ with clk_f >= 9 / 7 x FREQ), HLS acc read latency ACCLAT (default 9),
#### "_2clka<ACCLAT>" in the IP name, "_g<GFREQ>" in the build name
ACCLAT ?= 9
GFREQ ?=
#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.7): G2ABN=1 -> gemm_2clka BN (acc B write data as one 128-bit lane in the request
#### ring, 1,492 -> 1,048 bit), "_bn" in the build name (the HLS IP is the same)
G2ABN ?= 0
export VTA_G2A_BN := $(G2ABN)
ifeq ($(GEMM),2clka)
ifneq ($(SYSTOLIC),1)
$(error GEMM=2clka needs SYSTOLIC=1)
endif
ifeq ($(and $(FREQ),$(GFREQ)),)
$(error GEMM=2clka needs FREQ=<MHz of the EVTA clock> GFREQ=<MHz of the GEMM clock>)
endif
endif
#IP_NAME := $(IP_NAME)$(if $(filter p2c2,$(GEMM)),_p2c2)$(if $(filter 2clk,$(GEMM)),_2clk)
IP_NAME := $(IP_NAME)$(if $(filter p2c2,$(GEMM)),_p2c2)$(if $(filter 2clk,$(GEMM)),_2clk)$(if $(filter 2clka,$(GEMM)),_2clka$(ACCLAT))
export VTA_SA_MX := $(if $(filter p2c2,$(GEMM)),1,0)
#export VTA_GEMM_2CLK := $(if $(filter 2clk,$(GEMM)),1,0)
export VTA_GEMM_2CLK := $(if $(filter 2clk 2clka,$(GEMM)),1,0)
export VTA_GEMM_ASYNC := $(if $(filter 2clka,$(GEMM)),1,0)
export VTA_ACC_LAT := $(if $(filter 2clka,$(GEMM)),$(ACCLAT))
export VTA_GFREQ := $(GFREQ)
#BUILD_NAME := $(IP_NAME)$(if $(FREQ),_$(FREQ)mhz)$(if $(BUILD_TAG),_$(BUILD_TAG))
#BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(FREQ),_$(FREQ)mhz)$(if $(BUILD_TAG),_$(BUILD_TAG))
#BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(FREQ),_$(FREQ)mhz)$(if $(filter 2clka,$(GEMM)),_g$(GFREQ))$(if $(BUILD_TAG),_$(BUILD_TAG))
BUILD_NAME := $(IP_NAME)$(if $(filter 1,$(DMA)),_dma)$(if $(filter 2,$(DMA)),_dma2)$(if $(FREQ),_$(FREQ)mhz)$(if $(filter 2clka,$(GEMM)),_g$(GFREQ)$(if $(filter 1,$(G2ABN)),_bn))$(if $(BUILD_TAG),_$(BUILD_TAG))
export VTA_RTL_LOAD := $(if $(filter 1 2,$(DMA)),1,0)
export VTA_RTL_STORE := $(if $(filter 2,$(DMA)),1,0)
export VTA_SYSTOLIC := $(SYSTOLIC)
export VTA_ALUX := $(ALUX)
export VTA_ALUX_NOIMM := $(ALUX_NOIMM)
export VTA_ALU_MUL := $(ALUMUL)
#### JO added (2026-12-10): RQACC=1 -> vta.cc VTA_RQ_ACC: the ALU imm loop writes the requantized int8 into acc with rq_acc
#### (a conv's requantize in acc in one instruction; vtalib-systolic VTAHasRqAcc, "_rqa" in the IP name); needs ALUMUL=1
RQACC ?= 0
ifeq ($(RQACC)$(ALUMUL),10)
$(error RQACC=1 needs ALUMUL=1)
endif
export VTA_RQ_ACC := $(RQACC)
export VTA_ALU_BC := $(ALUBC)
export VTA_DWU := $(DWU)
export VTA_ALUX_STEP1 := $(ALUX_STEP1)
export VTA_IMPL_STRATEGY := $(IMPL_STRATEGY)
#### JO added (2026-11-04): IMPL_TO_STEP=opt_design stops impl_1 after opt_design (multi4 Y219 flow input)
IMPL_TO_STEP ?=
export VTA_IMPL_TO_STEP := $(IMPL_TO_STEP)
SA_RTL_DIR := $(abspath $(CURDIR)/../../../vta-hw-zcu102-systolic/hardware/xilinx/rtl)
export VTA_SA_RTL := $(SA_RTL_DIR)
SA_RTL := $(if $(filter 1,$(SYSTOLIC)),$(wildcard $(SA_RTL_DIR)/*.v))
IP_BUILD_PATH := $(BUILD_DIR)/hls/$(IP_NAME)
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
$(BIT_PATH): $(IP_PATH) $(SCRIPT_DIR)/vivado.tcl $(SA_RTL)
	mkdir -p $(HW_BUILD_PATH)
	-$(BUILD_INFO) src $(HW_BUILD_PATH)/src_vivado.txt
	cd $(HW_BUILD_PATH) && \
		$(VIVADO) \
		-mode batch \
		-source $(SCRIPT_DIR)/vivado.tcl \
		-tclargs \
			$(IP_BUILD_PATH) \
			$(CONFIG_TCL) \
			$(NUM_EVTA) \
			$(EXPORT_NAME) \
			$(JOBS) \
			$(PROFILE)

#### JO added
#### JO changed (2026-11-04): no .bit with IMPL_TO_STEP (impl_1 stopped before write_bitstream) -> no .bin either, rc 0
#$(BIN_PATH): $(BIT_PATH)
#	$(PYTHON) $(SCRIPT_DIR)/bit2bin.py $< $@
$(BIN_PATH): $(BIT_PATH)
	@if [ -n "$(IMPL_TO_STEP)" ]; then echo "IMPL_TO_STEP=$(IMPL_TO_STEP): no bitstream, $@ not made"; \
	else $(PYTHON) $(SCRIPT_DIR)/bit2bin.py $< $@; fi
	-$(BUILD_INFO) write $@ --src $(IP_BUILD_PATH)/src_hls.txt --src $(HW_BUILD_PATH)/src_vivado.txt \
		--timing $(@:.bin=.timing.rpt) --util $(@:.bin=.utilization.rpt)

clean:
	rm -rf *.out *.log

cleanall: clean
	rm -rf $(BUILD_DIR)
