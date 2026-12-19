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

# Check if script is running in correct Vivado version.
set scripts_vivado_version 2020.1
set current_vivado_version [version -short]

if { [string first $scripts_vivado_version $current_vivado_version] == -1 } {
   puts ""
   catch {common::send_msg_id "BD_TCL-109" "ERROR" "This script was generated using Vivado \
    <$scripts_vivado_version> and is being run in <$current_vivado_version> of Vivado."}
   return 1
}

# Parse argument list, derive the clock to utilize
#### JO changed: optional <export name> (export/<name>.bit/.hwh/.xsa, default vta), <jobs> (default 8) and
#### <profile> (1 = AXI perf monitor at 0xA0050000, default 0)
#if { [llength $argv] eq 2 } {
if { [llength $argv] >= 2 && [llength $argv] <= 5 } {
  set ip_path     [lindex $argv 0]
  set vta_config  [lindex $argv 1]
  set export_name [expr {[llength $argv] > 2 ? [lindex $argv 2] : "vta"}]
  set num_threads [expr {[llength $argv] > 3 ? [lindex $argv 3] : 8}]
  set profile     [expr {[llength $argv] > 4 ? [lindex $argv 4] : 0}]
} else {
  puts "Arg list incomplete: <path to ip dir> <path to vta_config.py> \[export name\] \[jobs\] \[profile\]"
  return 1
}

# Source vta config variables
source $vta_config

# Get the VTA configuration paramters
set target            $TARGET
set device            $FPGA_DEVICE
set device_family     $FPGA_FAMILY
set clock_freq        $FPGA_FREQ
#### JO added (2026-10-27, systolic Phase A): Makefile FREQ=<MHz> overrides the PLL frequency,
#### MEM_OREG=1 registers port B (compute's read port) of inp_mem/wgt_mem
if {[info exists ::env(VTA_FREQ)] && $::env(VTA_FREQ) ne ""} {
  set clock_freq $::env(VTA_FREQ)
}
set mem_oreg [expr {[info exists ::env(VTA_MEM_OREG)] && $::env(VTA_MEM_OREG) eq "1"}]
#### JO added (2026-10-27, systolic Phase D, docs/evta_systolic_design.md §2): SYSTOLIC=1 (env VTA_SYSTOLIC) -> GEMM in the RTL
#### unit gemm_sa (rtl/gemm_sa_bd.v): acc_mem is a BD BRAM shared by compute and gemm_sa, inp/wgt port B and out port A
#### go through gemm_sa_bd, and inp/wgt port B have their output register (read latency 2 = gemm_sa L_RD).
set systolic [expr {[info exists ::env(VTA_SYSTOLIC)] && $::env(VTA_SYSTOLIC) eq "1"}]
#### JO added (2026-11-30, docs/evta_dma.md): RTL load module (DMA engine), Makefile DMA=1
set rtl_load [expr {[info exists ::env(VTA_RTL_LOAD)] && $::env(VTA_RTL_LOAD) eq "1"}]
puts "RTL load module (load_dma) $rtl_load"
#### JO added (2026-12-01, docs/evta_dma.md): RTL store module, Makefile DMA=2
set rtl_store [expr {[info exists ::env(VTA_RTL_STORE)] && $::env(VTA_RTL_STORE) eq "1"}]
puts "RTL store module (store_dma) $rtl_store"
#### JO added (2026-12-04, docs/evta_gemm_2clk.md §9): Makefile LOAD2P=1 -> load_dma2p_bd: the odd wgt entries through a second
#### read master (m_axi_wgt_port -> axi_smc1 -> S_AXI_HP3_FPD; HP0 is DDR port 3, HP3 DDR port 5)
set load_2p [expr {[info exists ::env(VTA_LOAD_2P)] && $::env(VTA_LOAD_2P) eq "1"}]
puts "RTL load over two HP ports (load_dma2p_bd) $load_2p"
#### JO added (2026-12-11, docs/resnet50_optimization.md §5.10): Makefile STHP1=1 -> the RTL store's master through axi_smc2 to
#### S_AXI_HP1_FPD (DDR port 4), not axi_smc0 / HP0 (DDR port 3, shared with the input LOADs); GRQA=1 -> gemm_2clk_bd GRQA
set st_hp1 [expr {$rtl_store && [info exists ::env(VTA_STORE_HP1)] && $::env(VTA_STORE_HP1) eq "1"}]
puts "RTL store through HP1 (axi_smc2) $st_hp1"
#### JO added (2026-12-11, docs/resnet50_optimization.md §5.13): Makefile STRES=1 -> store_dma RES = 1 (the residual add; it reads on the
#### store's m_axi_data_port, through axi_smc2 to HP1 with STHP1)
set st_res [expr {$rtl_store && [info exists ::env(VTA_STORE_RES)] && $::env(VTA_STORE_RES) eq "1"}]
puts "RTL store residual add (store_dma RES) $st_res"
#### JO added (2026-12-13, docs/resnet50_optimization.md §5.22): Makefile SPOOL=1 -> store_dma POOL = 1 (the max pool in the store)
set st_pool [expr {$rtl_store && [info exists ::env(VTA_STORE_POOL)] && $::env(VTA_STORE_POOL) eq "1"}]
puts "RTL store max pool (store_dma POOL) $st_pool"
#### JO added (2026-12-15, docs/resnet50_optimization.md §5.26): Makefile ST2=1 -> the store with two lanes (rtl/store_dma2.v, "_s2"):
#### store_0 = store_dma2_bd; lane 0 as the store before (m_axi_data_port -> axi_smc2 -> HP1, out through st_out), lane 1's write
#### channels (m_axi_w1) -> axi_smc1 -> HP3 (DDR port 5, beside the weight LOADs' reads), its residual read (m_axi_r1) -> axi_smc3 ->
#### HP2 (DDR port 4), its out read port -> gemm_2clk_bd st_out1 (half 1). Needs STHP1, LOAD2P and O2.
set st_2l [expr {$rtl_store && [info exists ::env(VTA_STORE_2L)] && $::env(VTA_STORE_2L) eq "1"}]
puts "RTL store with two lanes (store_dma2) $st_2l"
#### JO added (2026-12-16, docs/resnet50_optimization.md §5.33): Makefile STALT=1 -> store_0 = store_dma_alt_bd ("_st03"): the store's
#### bursts alternate between m_axi_data_port (axi_smc0 -> HP0, as without STHP1) and m_axi_d1 (axi_smc1 -> HP3, beside the load's
#### second port); no HP1. Needs LOAD2P, not with STHP1 / ST2.
#set st_alt [expr {$rtl_store && [info exists ::env(VTA_STORE_ALT)] && $::env(VTA_STORE_ALT) eq "1"}]
#### JO changed (2026-12-16, §5.34): STALT=2 ("_st03j", st_join): store_0 = store_dma_altj_bd, which joins the load's two read ports
#### (load_0's AR / R pins, wired pin by pin) with its own ports: store_0/m_axi_data_port takes the load's input of axi_smc0 (S01)
#### and store_0/m_axi_d1 the one of axi_smc1 (S00), so the SmartConnects have the inputs of an STHP1 build less axi_smc2
set st_alt [expr {$rtl_store && [info exists ::env(VTA_STORE_ALT)] && ($::env(VTA_STORE_ALT) eq "1" || $::env(VTA_STORE_ALT) eq "2")}]
set st_join [expr {$st_alt && $::env(VTA_STORE_ALT) eq "2"}]
puts "RTL store alternating over HP0 / HP3 (store_dma_alt) $st_alt, joined with the load's ports $st_join"
#### JO added (2026-12-18, docs/evta_resource_shrink.md 7): Makefile THINC=1 ("_tc", env VTA_THINC) -> no SmartConnect on the data
#### path: axi_thin_0 (rtl/axi_thin.v: the four read masters of HP0 on one read channel with the 256 / 64 -> 128 bit conversions,
#### the store's writes passed through) + axi_cc0 (axi_clock_converter, EVTA clock -> HP clock) instead of axi_smc0, and axi_cc1
#### alone instead of axi_smc1 (one master, store_0/m_axi_d1, needs only the clock crossing). Needs STALT=2 and the HP clock split.
#set thinc [expr {[info exists ::env(VTA_THINC)] && $::env(VTA_THINC) eq "1" ? 1 : 0}]
#### JO changed (2026-12-18, 7.7): THINC=2 ("_tcf") = THINC=1 + a 512-beat read FIFO (axi_data_fifo, block RAM, 2 BRAM36 each) on
#### the EVTA clock side of each clock converter (see the block below). The SmartConnects held about a burst of read data per port; without that the inp LOAD's
#### bursts that alternate over HP0 / HP3 (INP2P) no longer overlap (drambench i:512: +20 %).
set thinc [expr {[info exists ::env(VTA_THINC)] && ($::env(VTA_THINC) eq "1" || $::env(VTA_THINC) eq "2") ? 1 : 0}]
set thinc_rf [expr {$thinc && $::env(VTA_THINC) eq "2"}]
#### JO added (2026-12-18, docs/evta_resource_shrink.md 10): VTA_CRTL=1 (Makefile CRTL=1, "_cr"): compute_0 is rtl/compute_rtl.v
#### (module compute_rtl_bd, the HLS compute's interface names) in place of the HLS compute. Needs THINC, GEMM=2clka, OPG, BFOLD.
set crtl [expr {[info exists ::env(VTA_CRTL)] && $::env(VTA_CRTL) eq "1" ? 1 : 0}]
#### JO added (2026-12-19, docs/evta_resource_shrink.md 11): Makefile FRTL=1 -> the RTL fetch (rtl/fetch_rtl_bd.v) in place of the HLS fetch
set frtl [expr {[info exists ::env(VTA_FRTL)] && $::env(VTA_FRTL) eq "1" ? 1 : 0}]
puts "thin connection instead of the SmartConnects (THINC) $thinc"
set grqa [expr {[info exists ::env(VTA_GRQA)] && $::env(VTA_GRQA) eq "1" ? 1 : 0}]
#### JO added (2026-12-11): Makefile INP2P=1 -> load_dma2p_bd IP2: the inp LOAD bursts alternate over m_axi_data_port (HP0) and
#### m_axi_wgt_port (HP3) too
set inp_2p [expr {$load_2p && [info exists ::env(VTA_INP_2P)] && $::env(VTA_INP_2P) eq "1" ? 1 : 0}]
puts "RTL load inp over two HP ports (IP2) $inp_2p"
puts "GEMM rq round 3 into acc (GRQA) $grqa"
#### JO added (2026-12-12, docs/resnet50_optimization.md §5.17): Makefile OPG=1 -> gemm_2clk_bd OPG (two out pages; needs O2)
set opg [expr {[info exists ::env(VTA_OPG)] && $::env(VTA_OPG) eq "1" ? 1 : 0}]
puts "two out pages (OPG) $opg"
#### JO added (2026-12-12, docs/resnet50_optimization.md §5.18): Makefile BFOLD=1 -> gemm_2clk_bd BF (the bias in the first GEMM; needs O2)
set bfold [expr {[info exists ::env(VTA_BFOLD)] && $::env(VTA_BFOLD) eq "1" ? 1 : 0}]
puts "bias fold (BF) $bfold"
if {$load_2p && !$rtl_load} { puts "ERROR: LOAD2P=1 needs DMA=1/2"; exit 1 }
#### JO added (2026-12-01, docs/evta_fusion_gemm_design.md §10): Makefile GEMM=p2c2 (env VTA_SA_MX) -> gemm_sa_mx_bd (two pixels per
#### DSP x two arrays) with the inp / acc / out SRAMs inside it as banks; the load / store modules must be the RTL ones (DMA=2)
set sa_mx [expr {[info exists ::env(VTA_SA_MX)] && $::env(VTA_SA_MX) eq "1"}]
puts "GEMM gemm_sa_mx (p2c2) $sa_mx"
if {$sa_mx && !($rtl_load && $rtl_store)} { puts "ERROR: GEMM=p2c2 needs DMA=2"; exit 1 }
#### JO added (2026-12-03, docs/evta_gemm_2clk.md §6): Makefile GEMM=2clk (env VTA_GEMM_2CLK) -> gemm_2clk_bd (gemm_sa + sa_uexp + uop
#### memory) on clk_f = 2 x the EVTA clock, the second output of pll_clk (one MMCM, edges aligned); the BRAM ports on the GEMM side
#### (acc both, out A, inp / wgt B) on clk_f; multicycle 2 between the two clocks (gemm_2clk.v: pe)
set g2clk [expr {[info exists ::env(VTA_GEMM_2CLK)] && $::env(VTA_GEMM_2CLK) eq "1"}]
puts "GEMM on its own clock (gemm_2clk) $g2clk"
if {$g2clk && $sa_mx} { puts "ERROR: GEMM=2clk is for gemm_sa (not p2c2)"; exit 1 }
#### JO added (2026-12-05, docs/evta_gemm_2clk.md §10): Makefile GEMM=2clka -> VTA_GEMM_ASYNC=1: gemm_2clka (acc / out through a bridge),
#### the GEMM clock at VTA_GFREQ MHz (any ratio, clk_out2 of the same MMCM), the HLS compute's acc read latency VTA_ACC_LAT
set g2async [expr {$g2clk && [info exists ::env(VTA_GEMM_ASYNC)] && $::env(VTA_GEMM_ASYNC) eq "1"}]
if {$g2async} {
  set gfreq $::env(VTA_GFREQ)
  set acclat $::env(VTA_ACC_LAT)
  puts "gemm_2clka: GEMM clock $gfreq MHz, HLS acc latency $acclat"
}
#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): Makefile G2ABN=1 -> the narrow acc B request field (gemm_2clka BN)
set g2abn [expr {$g2async && [info exists ::env(VTA_G2A_BN)] && $::env(VTA_G2A_BN) eq "1" ? 1 : 0}]
puts "gemm_2clka: BN $g2abn"
#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): Makefile K2=1 -> 32 x 16 GEMM: gemm_2clk_bd K2 (inp inside it, written by the
#### load through ld_inp)
set k2 [expr {$g2async && [info exists ::env(VTA_K2)] && $::env(VTA_K2) eq "1" ? 1 : 0}]
puts "32 x 16 GEMM (K2) $k2"
#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): Makefile O2=1 -> 32 x 32 GEMM: gemm_2clk_bd O2 (acc / out inside it, the store
#### reads out through st_out with read latency 2): no acc_mem / out_mem
set o2 [expr {$k2 && [info exists ::env(VTA_O2)] && $::env(VTA_O2) eq "1" ? 1 : 0}]
puts "32 x 32 GEMM (O2) $o2"
#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.10): Makefile PK=1 -> O2 by DSP packing (gemm_2clk_bd PK)
set o2pk [expr {$o2 && [info exists ::env(VTA_PK)] && $::env(VTA_PK) eq "1" ? 1 : 0}]
puts "32 x 32 GEMM by DSP packing (PK) $o2pk"
#### JO added (2026-12-09, docs/evta_gemm_32x32.md §6): Makefile DW2=1 -> two depthwise channel blocks per step (gemm_2clk_bd DW2)
set dw2 [expr {$o2 && [info exists ::env(VTA_DW2)] && $::env(VTA_DW2) eq "1" ? 1 : 0}]
puts "depthwise two blocks per step (DW2) $dw2"
#### JO added (2026-12-01): VTA_DMA_MAXOUT=<n> -> bursts in flight of the RTL load / store (default 16)
set dma_maxout [expr {[info exists ::env(VTA_DMA_MAXOUT)] && $::env(VTA_DMA_MAXOUT) ne "" ? $::env(VTA_DMA_MAXOUT) : 16}]
puts "RTL DMA bursts in flight $dma_maxout"
if {$systolic} { set mem_oreg 1 }
puts "systolic GEMM (gemm_sa) $systolic"
#### JO added (2026-10-28, systolic Phase D8, as vta-hw-zcu102-multi4 70ccf2f7): PS8 S_AXI_HP* allow at most 333 MHz (SAXIGP*CLK
#### min period 3.000 ns, the pulse width check). Above that the HP port and the master side of axi_smc0 get their own
#### clock (hp_pll, VTA_HP_FREQ, default 333); axi_smc0 (NUM_CLKS 2) crosses. Builds at 333 MHz or below are unchanged.
set hp_freq [expr {[info exists ::env(VTA_HP_FREQ)] && $::env(VTA_HP_FREQ) ne "" ? $::env(VTA_HP_FREQ) : 333}]
set hp_split [expr {$clock_freq > $hp_freq}]
if {$hp_split} { puts "HP port on its own clock, $hp_freq MHz" }
puts "PLL $clock_freq MHz, inp/wgt port B output register $mem_oreg"
set board             $FPGA_BOARD
set board_rev         $FPGA_BOARD_REV

# SRAM dimensions
set inp_part          $INP_MEM_BANKS
set inp_mem_width     $INP_MEM_WIDTH
set inp_mem_depth     $INP_MEM_DEPTH
set wgt_part          $WGT_MEM_BANKS
set wgt_mem_width     $WGT_MEM_WIDTH
set wgt_mem_depth     $WGT_MEM_DEPTH
#### JO added (2026-12-18, docs/evta_resource_shrink.md 6): Makefile WCUT=1 (env VTA_WGT_CUT) -> the wgt banks half as deep
#### (2 x 512 entries: BRAM36 128 -> 64). The ISA and the address widths stay: load_dma*_bd / gemm_2clk_bd WCUT drop entry address
#### bit 9, so entry e of a half is BRAM word e % 512 (the identity entry 1023 = word 511). vtalib-systolic uses 512 entries per
#### half on a "_wc512" bitstream (evtaWgtCap).
set wgt_cut [expr {[info exists ::env(VTA_WGT_CUT)] && $::env(VTA_WGT_CUT) eq "1" ? 1 : 0}]
set wgt_bram_depth [expr {$wgt_cut ? $wgt_mem_depth / 2 : $wgt_mem_depth}]
puts "wgt banks: WCUT $wgt_cut, BRAM depth $wgt_bram_depth"
set out_part          $OUT_MEM_BANKS
set out_mem_width     $OUT_MEM_WIDTH
set out_mem_depth     $OUT_MEM_DEPTH
set num_wgt_mem_uram  $NUM_WGT_MEM_URAM

# AXI bus signals
set axi_cache         $AXI_CACHE_BITS
set axi_prot          $AXI_PROT_BITS

# Address map
set ip_reg_map_range  $IP_REG_MAP_RANGE
set fetch_base_addr   $FETCH_BASE_ADDR
set load_base_addr    $LOAD_BASE_ADDR
set compute_base_addr $COMPUTE_BASE_ADDR
set store_base_addr   $STORE_BASE_ADDR
#### JO added: vtalib pynq_driver.cc AXI_PERF_MONITOR
set apm_base_addr     0xA0050000

# Paths to IP library of VTA modules
set proj_name vta
set design_name $proj_name
set proj_path "."
set ip_lib "ip_lib"
set fetch_ip "${ip_path}/vta_fetch/soln/impl/ip/xilinx_com_hls_fetch_1_0.zip"
set load_ip "${ip_path}/vta_load/soln/impl/ip/xilinx_com_hls_load_1_0.zip"
set compute_ip "${ip_path}/vta_compute/soln/impl/ip/xilinx_com_hls_compute_1_0.zip"
set store_ip "${ip_path}/vta_store/soln/impl/ip/xilinx_com_hls_store_1_0.zip"

# Create custom project
create_project -force $proj_name $proj_path -part $device

# Apply board preset if exists
if {$board != "None" && $board_rev != "None"} {
  set_property board_part $board:$board_rev [current_project]
}

# Update IP repository with generated IP
file mkdir $ip_lib
set_property ip_repo_paths $ip_lib [current_project]
update_ip_catalog
if {!$frtl} { update_ip_catalog -add_ip $fetch_ip -repo_path $ip_lib }   ;#### JO changed (2026-12-19): no HLS IP for a block that is RTL
if {!$rtl_load} { update_ip_catalog -add_ip $load_ip -repo_path $ip_lib }   ;#### JO changed (2026-12-19): no HLS IP for a block that is RTL
if {!$crtl} { update_ip_catalog -add_ip $compute_ip -repo_path $ip_lib }   ;#### JO changed (2026-12-19): no HLS IP for a block that is RTL
if {!$rtl_store} { update_ip_catalog -add_ip $store_ip -repo_path $ip_lib }   ;#### JO changed (2026-12-19): no HLS IP for a block that is RTL
#### JO added (systolic Phase D): RTL sources of gemm_sa_bd
if {$systolic} {
  set rtl_dir [file normalize [file join [file dirname [info script]] .. rtl]]
  add_files -norecurse [list $rtl_dir/sa_pe.v $rtl_dir/sa_array.v $rtl_dir/sa_ctrl.v $rtl_dir/sa_rmw.v $rtl_dir/sa_dw.v $rtl_dir/gemm_sa.v $rtl_dir/gemm_sa_bd.v]
  if {$rtl_load} { add_files -norecurse [list $rtl_dir/load_dma.v [expr {$load_2p ? "$rtl_dir/load_dma2p_bd.v" : "$rtl_dir/load_dma_bd.v"}]] }
  #### JO changed (2026-12-07, 2b): + the packed arrays (gemm_sa PK)
  if {$g2clk} { add_files -norecurse [list $rtl_dir/sa_uexp.v $rtl_dir/gemm_2clk.v $rtl_dir/gemm_2clka.v $rtl_dir/gemm_2clk_bd.v \
                                           $rtl_dir/sa_pe_pk.v $rtl_dir/sa_array_pk.v] }
  if {$rtl_store} { add_files -norecurse [list $rtl_dir/store_dma.v $rtl_dir/store_dma_bd.v] }
  if {$st_2l} { add_files -norecurse [list $rtl_dir/store_dma2.v $rtl_dir/store_dma2_bd.v] }   ;#### JO added (2026-12-15)
  if {$st_alt} { add_files -norecurse [list $rtl_dir/store_dma_alt.v [expr {$st_join ? "$rtl_dir/store_dma_altj_bd.v" : "$rtl_dir/store_dma_alt_bd.v"}]] }   ;#### JO added (2026-12-16)
  if {$thinc} { add_files -norecurse [list $rtl_dir/axi_thin.v] }   ;#### JO added (2026-12-18)
  if {$crtl} { add_files -norecurse [list $rtl_dir/compute_rtl.v $rtl_dir/alu_lane.v $rtl_dir/compute_rtl_bd.v] }   ;#### JO added (2026-12-18)
  if {$frtl} { add_files -norecurse [list $rtl_dir/fetch_rtl.v $rtl_dir/fetch_rtl_bd.v] }   ;#### JO added (2026-12-19)
  if {$sa_mx} { add_files -norecurse [list $rtl_dir/sa_pe_px.v $rtl_dir/sa_array_px.v $rtl_dir/sa_ctrl_px.v $rtl_dir/gemm_sa_mx.v \
                                           $rtl_dir/sa_mem_mx.v $rtl_dir/gemm_sa_mx_bd.v] }
  update_compile_order -fileset sources_1
}


##################################################################
# CONFIGURE BLOCK DIAGRAM DESIGN
##################################################################

# Create bd design
create_bd_design $design_name
current_bd_design $design_name

# Procedure to initialize FIFO
proc init_fifo_property {fifo width_bytes depth} {
  set_property -dict [ list \
    CONFIG.FIFO_Implementation_rach {Common_Clock_Distributed_RAM} \
    CONFIG.FIFO_Implementation_wach {Common_Clock_Distributed_RAM} \
    CONFIG.FIFO_Implementation_wrch {Common_Clock_Distributed_RAM} \
    CONFIG.Full_Flags_Reset_Value {1} \
    CONFIG.INTERFACE_TYPE {AXI_STREAM} \
    CONFIG.Input_Depth_axis $depth \
    CONFIG.Reset_Type {Asynchronous_Reset} \
    CONFIG.TDATA_NUM_BYTES $width_bytes \
  ] $fifo
}

# Procedure to initialize BRAM
#### JO changed (2026-10-27): regb = Register_PortB_Output_of_Memory_Primitives
#proc init_bram_property {bram width depth} {
proc init_bram_property {bram width depth {regb false}} {
  set_property -dict [ list \
    CONFIG.use_bram_block {Stand_Alone} \
    CONFIG.Assume_Synchronous_Clk {true} \
    CONFIG.Byte_Size {8} \
    CONFIG.Enable_32bit_Address {true} \
    CONFIG.Enable_B {Use_ENB_Pin} \
    CONFIG.Memory_Type {True_Dual_Port_RAM} \
    CONFIG.Read_Width_A $width \
    CONFIG.Read_Width_B $width \
    CONFIG.Register_PortA_Output_of_Memory_Primitives {false} \
    CONFIG.Register_PortB_Output_of_Memory_Primitives $regb \
    CONFIG.Use_Byte_Write_Enable {true} \
    CONFIG.Use_RSTA_Pin {true} \
    CONFIG.Use_RSTB_Pin {true} \
    CONFIG.Write_Depth_A $depth \
    CONFIG.Write_Width_A $width \
    CONFIG.Write_Width_B $width \
  ] $bram
}

# Create instance: proc_sys_reset, and set properties
set proc_sys_reset \
  [ create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:5.0 proc_sys_reset ]

# Create instance: pll_clk, and set properties
set pll_clk [ create_bd_cell -type ip -vlnv xilinx.com:ip:clk_wiz:6.0 pll_clk ]
set_property -dict [ list \
  CONFIG.CLKOUT1_REQUESTED_OUT_FREQ $clock_freq \
  CONFIG.USE_RESET {false} \
] $pll_clk
#### JO added (2026-12-03): GEMM=2clk -> clk_out2 = 2 x clk_out1 (the GEMM clock)
if {$g2clk} {
  set g_freq [expr {$g2async ? $gfreq : 2 * $clock_freq}]
  set_property -dict [ list CONFIG.CLKOUT2_USED {true} CONFIG.CLKOUT2_REQUESTED_OUT_FREQ $g_freq ] $pll_clk
  puts "GEMM clock $g_freq MHz requested"
}
#### JO changed (2026-10-23): no MMCM reset (was CONFIG.RESET_PORT resetn / RESET_TYPE ACTIVE_LOW on
#### pl_resetn0): a pl_resetn0 pulse stopped the EVTA clock, so the 333 MHz proc_sys_reset never reset the
#### HLS blocks and FIFOs (ILA _ila2/_ila3). Now both proc_sys_resets reset with their clocks running.
#### JO changed: keep the design in reset until the PLL locks (locked -> proc_sys_reset/dcm_locked below)
#  CONFIG.USE_LOCKED {false} \

# Create instance: axi_smc0, and set properties
set axi_smc0 [ create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:1.0 axi_smc0 ]
set_property -dict [ list \
  CONFIG.NUM_MI {1} \
  CONFIG.NUM_SI {5} \
] $axi_smc0
if {$hp_split} { set_property CONFIG.NUM_CLKS {2} $axi_smc0 }
#### JO added (2026-12-11): STHP1: axi_smc0 without the store, axi_smc2 (store_0/m_axi_data_port -> HP1), clocked like axi_smc0
if {$st_hp1} {
  set_property CONFIG.NUM_SI {4} $axi_smc0
  set axi_smc2 [ create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:1.0 axi_smc2 ]
  set_property -dict [ list CONFIG.NUM_MI {1} CONFIG.NUM_SI {1} ] $axi_smc2
  if {$hp_split} { set_property CONFIG.NUM_CLKS {2} $axi_smc2 }
}
#### JO added (2026-12-04): LOAD2P: axi_smc1 (load_0/m_axi_wgt_port -> HP3), clocked like axi_smc0
if {$load_2p} {
  set axi_smc1 [ create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:1.0 axi_smc1 ]
  set_property -dict [ list CONFIG.NUM_MI {1} CONFIG.NUM_SI {1} ] $axi_smc1
  if {$hp_split} { set_property CONFIG.NUM_CLKS {2} $axi_smc1 }
}
#### JO added (2026-12-15): ST2: axi_smc1 takes the store's lane 1 writes too; axi_smc3 (lane 1's residual read -> HP2)
if {$st_2l} {
  if {!($st_hp1 && $load_2p && $o2)} { puts "ERROR: ST2=1 needs STHP1=1, LOAD2P=1 and O2=1"; exit 1 }
  set_property CONFIG.NUM_SI {2} $axi_smc1
  set axi_smc3 [ create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:1.0 axi_smc3 ]
  set_property -dict [ list CONFIG.NUM_MI {1} CONFIG.NUM_SI {1} ] $axi_smc3
  if {$hp_split} { set_property CONFIG.NUM_CLKS {2} $axi_smc3 }
}

#### JO added (2026-12-16): STALT: axi_smc1 takes the store's second port
if {$st_alt} {
  if {!$load_2p || $st_hp1 || $st_2l} { puts "ERROR: STALT=1 needs LOAD2P=1 and neither STHP1 nor ST2"; exit 1 }
  #set_property CONFIG.NUM_SI {2} $axi_smc1
  if {$st_join} { set_property CONFIG.NUM_SI {4} $axi_smc0 } else { set_property CONFIG.NUM_SI {2} $axi_smc1 }   ;#### JO changed (2026-12-16): st_join
}

# Create instance: axi_xbar, and set properties
set axi_xbar \
  [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_interconnect:2.1 axi_xbar ]
set_property -dict [ list \
  CONFIG.NUM_MI {4} \
  CONFIG.NUM_SI {1} \
] $axi_xbar
#### JO added: one more register slave for the perf monitor
if {$profile} {
  set_property CONFIG.NUM_MI {5} $axi_xbar
}

# Create instance: fetch_0, and set properties
#### JO changed (2026-12-19): FRTL: the RTL fetch
if {$frtl} {
  if {!$thinc} { puts "ERROR: FRTL=1 needs THINC"; exit 1 }
  set fetch_0 [ create_bd_cell -type module -reference fetch_rtl_bd fetch_0 ]
} else {
set fetch_0 [ create_bd_cell -type ip -vlnv xilinx.com:hls:fetch:1.0 fetch_0 ]
set_property -dict [ list \
  CONFIG.C_M_AXI_INS_PORT_CACHE_VALUE $axi_cache \
  CONFIG.C_M_AXI_INS_PORT_PROT_VALUE $axi_prot \
] $fetch_0
}

# Create instance: load_0, and set properties
#### JO changed (2026-11-30, docs/evta_dma.md): Makefile DMA=1 (env VTA_RTL_LOAD) -> the RTL load (rtl/load_dma_bd.v), which
#### sends the read bursts of the next rows ahead instead of one row at a time; the same interfaces as the HLS load
if {$rtl_load} {
  set load_0 [ create_bd_cell -type module -reference [expr {$load_2p ? "load_dma2p_bd" : "load_dma_bd"}] load_0 ]
  #### JO added (2026-11-30): VTA_DMA_BANKREG=1 -> a register stage per SRAM bank (the first build failed to route, congestion)
  set dma_bankreg [expr {[info exists ::env(VTA_DMA_BANKREG)] && $::env(VTA_DMA_BANKREG) eq "1" ? 1 : 0}]
  set_property -dict [ list CONFIG.AXI_CACHE [expr 0b$axi_cache] CONFIG.AXI_PROT [expr 0b$axi_prot] CONFIG.BANK_REG $dma_bankreg CONFIG.MAX_OUT $dma_maxout ] $load_0
  puts "load_dma BANK_REG $dma_bankreg"
  #### JO added (2026-12-08, docs/evta_gemm_2clk.md §10.10): PK -> the load writes weight bytes -128 as -127 (load_dma WCLIP)
  if {$o2pk} { set_property CONFIG.WCLIP 1 $load_0; puts "load_dma WCLIP 1" }
  if {$inp_2p} { set_property CONFIG.IP2 1 $load_0; puts "load_dma IP2 1" }   ;#### JO added (2026-12-11)
  if {$wgt_cut} { set_property CONFIG.WCUT 1 $load_0; puts "load_dma WCUT 1" }   ;#### JO added (2026-12-18)
} else {
set load_0 [ create_bd_cell -type ip -vlnv xilinx.com:hls:load:1.0 load_0 ]
set_property -dict [ list \
  CONFIG.C_M_AXI_DATA_PORT_CACHE_VALUE $axi_cache \
  CONFIG.C_M_AXI_DATA_PORT_PROT_VALUE $axi_prot \
] $load_0
}

# Create instance: compute_0, and set properties
#### JO changed (2026-12-18): CRTL: the RTL compute
if {$crtl} {
  #if {!$thinc || !$opg || !$bfold || !$g2clk} { puts "ERROR: CRTL=1 needs THINC, GEMM=2clka, OPG=1, BFOLD=1"; exit 1 }
  #### JO changed (2026-12-19, docs/evta_resource_shrink_code_review.md 4): GEMM=2clka only (g2async, not the synchronous 2clk); the RTL
  #### compute always has the ALU MUL immediate and rq_acc, so the name must say so (ALUMUL=1 RQACC=1: vtalib reads "_amul" / "_rqa");
  #### its acc read latency is gemm_2clka's (ACCLAT), it was the module's default 9 whatever ACCLAT was.
  if {!$thinc || !$opg || !$bfold || !$g2async} { puts "ERROR: CRTL=1 needs THINC, GEMM=2clka, OPG=1, BFOLD=1"; exit 1 }
  foreach {ev mk} {VTA_ALU_MUL ALUMUL VTA_RQ_ACC RQACC} {
    if {![info exists ::env($ev)] || $::env($ev) ne "1"} { puts "ERROR: CRTL=1 needs $mk=1 (the RTL compute has it built in)"; exit 1 }
  }
  set compute_0 [ create_bd_cell -type module -reference compute_rtl_bd compute_0 ]
  set_property -dict [ list CONFIG.LH $acclat ] $compute_0
  puts "RTL compute: acc read latency $acclat"
} else {
set compute_0 [ create_bd_cell -type ip -vlnv xilinx.com:hls:compute:1.0 compute_0 ]
set_property -dict [ list \
  CONFIG.C_M_AXI_DATA_PORT_CACHE_VALUE $axi_cache \
  CONFIG.C_M_AXI_DATA_PORT_PROT_VALUE $axi_prot \
  CONFIG.C_M_AXI_UOP_PORT_CACHE_VALUE $axi_cache \
  CONFIG.C_M_AXI_UOP_PORT_PROT_VALUE $axi_prot \
] $compute_0
}

# Create instance: store_0, and set properties
#### JO changed (2026-12-01, docs/evta_dma.md): Makefile DMA=2 (env VTA_RTL_STORE) -> the RTL store (rtl/store_dma_bd.v), which
#### sends the write bursts of the next rows without waiting for the write responses; the same interfaces as the HLS store
if {$rtl_store} {
  #### JO changed (2026-12-15): ST2 -> store_dma2_bd (two lanes)
  set store_0 [ create_bd_cell -type module -reference [expr {$st_join ? "store_dma_altj_bd" : $st_alt ? "store_dma_alt_bd" : $st_2l ? "store_dma2_bd" : "store_dma_bd"}] store_0 ]   ;#### JO: + STALT (2026-12-16)
  set_property -dict [ list CONFIG.AXI_CACHE [expr 0b$axi_cache] CONFIG.AXI_PROT [expr 0b$axi_prot] CONFIG.MAX_OUT $dma_maxout ] $store_0
  #### JO added (2026-12-11): STRES
  if {$st_res} { set_property CONFIG.RES 1 $store_0 }
  if {$st_pool} { set_property CONFIG.POOL 1 $store_0 }   ;#### JO added (2026-12-13, SPOOL)
} else {
set store_0 [ create_bd_cell -type ip -vlnv xilinx.com:hls:store:1.0 store_0 ]
set_property -dict [ list \
  CONFIG.C_M_AXI_DATA_PORT_CACHE_VALUE $axi_cache \
  CONFIG.C_M_AXI_DATA_PORT_PROT_VALUE $axi_prot \
] $store_0
}

#### JO added (systolic Phase D): gemm_sa_0 and acc_mem (4096 x 512 for 16/16/19/18, output registers on both ports = latency 2)
if {$systolic} {
  set sa_dw [expr {int(round(log($out_mem_depth) / log(2)))}]
  set sa_sw [expr {int(round(log($inp_mem_depth) / log(2)))}]
  set sa_ww [expr {int(round(log($wgt_mem_depth) / log(2)))}]
  if {$sa_mx} {
  #### JO added (2026-12-01): gemm_sa_mx_bd; uop = VTA_SA_UOP_B + 34 + DW + WW bits (vta.h VTA_SA_MX), TDATA in bytes
  set gemm_sa_0 [ create_bd_cell -type module -reference gemm_sa_mx_bd gemm_sa_0 ]
  #### JO changed (2026-12-02): + CONFIG.DWU (Makefile DWU=1 with GEMM=p2c2; the uop already has the dw / emit bits)
  set sa_mx_dwu [expr {[info exists ::env(VTA_DWU)] && $::env(VTA_DWU) eq "1" ? 1 : 0}]
  puts "gemm_sa_mx depthwise window unit (DWU) $sa_mx_dwu"
  set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww CONFIG.CA 2 CONFIG.LS 2 CONFIG.DWU $sa_mx_dwu \
    CONFIG.UB [expr {(($sa_dw + $sa_sw + $sa_ww + 34 + $sa_dw + $sa_ww + 7) / 8) * 8}] ] $gemm_sa_0
  connect_bd_intf_net [get_bd_intf_pins compute_0/acc_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/hls_acc_a]
  connect_bd_intf_net [get_bd_intf_pins compute_0/acc_mem_V_PORTB] [get_bd_intf_pins gemm_sa_0/hls_acc_b]
  connect_bd_intf_net [get_bd_intf_pins compute_0/out_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/hls_out]
  connect_bd_intf_net [get_bd_intf_pins compute_0/gemm_uop_V_V] [get_bd_intf_pins gemm_sa_0/s_uop]
  connect_bd_intf_net [get_bd_intf_pins gemm_sa_0/m_done] [get_bd_intf_pins compute_0/gemm_done_V]
  connect_bd_intf_net [get_bd_intf_pins load_0/inp_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/ld_inp]
  connect_bd_intf_net [get_bd_intf_pins store_0/out_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/st_out]
  set_property CONFIG.RD_LAT 2 $store_0
  } elseif {$g2clk} {
  #### JO added (2026-12-03): gemm_2clk_bd; the instruction (vta.h VTA_SA_INSN_WIDTH) in whole bytes
  set sa_dwu [expr {[info exists ::env(VTA_DWU)] && $::env(VTA_DWU) eq "1" ? 1 : 0}]
  puts "gemm_2clk depthwise window unit (DWU) $sa_dwu"
  set sa_iw [expr {2 * 13 + 1 + 2 * 14 + 2 * ($sa_dw + $sa_sw + $sa_ww) + 29 + $opg + $bfold * ($sa_dw + 1)}]
  set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww CONFIG.DWU $sa_dwu \
    CONFIG.UB [expr {(($sa_iw + 7) / 8) * 8}] ] [ create_bd_cell -type module -reference gemm_2clk_bd gemm_sa_0 ]
  if {$g2async} { set_property -dict [ list CONFIG.ASYNC 1 CONFIG.LH $acclat CONFIG.BN $g2abn ] [get_bd_cells gemm_sa_0] }
  if {$k2} {
    set_property CONFIG.K2 1 [get_bd_cells gemm_sa_0]
    connect_bd_intf_net [get_bd_intf_pins load_0/inp_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/ld_inp]
  }
  set gemm_sa_0 [get_bd_cells gemm_sa_0]
  if {$wgt_cut} { set_property CONFIG.WCUT 1 $gemm_sa_0; puts "gemm_2clk_bd WCUT 1" }   ;#### JO added (2026-12-18)
  if {$o2} {
    #### JO added (2026-12-07): acc / out inside gemm_2clk_bd; the store reads out through st_out (latency 2)
    set_property CONFIG.O2 1 $gemm_sa_0
    if {$o2pk} { set_property CONFIG.PK 1 $gemm_sa_0 }
    if {$grqa} { set_property CONFIG.GRQA 1 $gemm_sa_0 }   ;#### JO added (2026-12-11)
    if {$opg} { set_property CONFIG.OPG 1 $gemm_sa_0 }     ;#### JO added (2026-12-12)
    if {$bfold} { set_property CONFIG.BF 1 $gemm_sa_0 }    ;#### JO added (2026-12-12)
    if {$dw2} { set_property CONFIG.DW2 1 $gemm_sa_0 }
    connect_bd_intf_net [get_bd_intf_pins store_0/out_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/st_out]
    set_property CONFIG.RD_LAT 2 $store_0
    if {$st_2l} {   #### JO added (2026-12-15): lane 1 reads half 1
      connect_bd_intf_net [get_bd_intf_pins store_0/out_mem1_V_PORTA] [get_bd_intf_pins gemm_sa_0/st_out1]
    }
  } else {
  set acc_mem [ create_bd_cell -type ip -vlnv xilinx.com:ip:blk_mem_gen:8.4 acc_mem ]
  [ init_bram_property $acc_mem 512 $out_mem_depth true ]
  set_property CONFIG.Register_PortA_Output_of_Memory_Primitives {true} $acc_mem
  connect_bd_intf_net [get_bd_intf_pins gemm_sa_0/mem_acc_a] [get_bd_intf_pins acc_mem/BRAM_PORTA]
  connect_bd_intf_net [get_bd_intf_pins gemm_sa_0/mem_acc_b] [get_bd_intf_pins acc_mem/BRAM_PORTB]
  }
  connect_bd_intf_net [get_bd_intf_pins compute_0/acc_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/hls_acc_a]
  connect_bd_intf_net [get_bd_intf_pins compute_0/acc_mem_V_PORTB] [get_bd_intf_pins gemm_sa_0/hls_acc_b]
  connect_bd_intf_net [get_bd_intf_pins compute_0/out_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/hls_out]
  connect_bd_intf_net [get_bd_intf_pins compute_0/uop_ext_V_PORTA] [get_bd_intf_pins gemm_sa_0/hls_uop]
  connect_bd_intf_net [get_bd_intf_pins compute_0/gemm_uop_V_V] [get_bd_intf_pins gemm_sa_0/s_uop]
  connect_bd_intf_net [get_bd_intf_pins gemm_sa_0/m_done] [get_bd_intf_pins compute_0/gemm_done_V]
  } else {
  set gemm_sa_0 [ create_bd_cell -type module -reference gemm_sa_bd gemm_sa_0 ]
  #### JO changed (2026-11-04, bias reset): uop + 1 bit (bias), was
  #set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww \
  #  CONFIG.UB [expr {(($sa_dw + $sa_sw + $sa_ww + 5 + 7) / 8) * 8}] ] $gemm_sa_0
  #### JO changed (2026-11-04, requantize): + 24 bits (rq), was + 6
  #### JO changed (2026-11-24, docs/evta_dw_unit.md): Makefile DWU=1 (env VTA_DWU) -> gemm_sa DWU, uop + 2 bits (dw, emit)
  #set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww \
  #  CONFIG.UB [expr {(($sa_dw + $sa_sw + $sa_ww + 30 + 7) / 8) * 8}] ] $gemm_sa_0
  set sa_dwu [expr {[info exists ::env(VTA_DWU)] && $::env(VTA_DWU) eq "1" ? 1 : 0}]
  puts "gemm_sa depthwise window unit (DWU) $sa_dwu"
  set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww CONFIG.DWU $sa_dwu \
    CONFIG.UB [expr {(($sa_dw + $sa_sw + $sa_ww + 30 + 2 * $sa_dwu + 7) / 8) * 8}] ] $gemm_sa_0
  set acc_mem [ create_bd_cell -type ip -vlnv xilinx.com:ip:blk_mem_gen:8.4 acc_mem ]
  [ init_bram_property $acc_mem 512 $out_mem_depth true ]
  set_property CONFIG.Register_PortA_Output_of_Memory_Primitives {true} $acc_mem
  connect_bd_intf_net [get_bd_intf_pins gemm_sa_0/mem_acc_a] [get_bd_intf_pins acc_mem/BRAM_PORTA]
  connect_bd_intf_net [get_bd_intf_pins gemm_sa_0/mem_acc_b] [get_bd_intf_pins acc_mem/BRAM_PORTB]
  connect_bd_intf_net [get_bd_intf_pins compute_0/acc_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/hls_acc_a]
  connect_bd_intf_net [get_bd_intf_pins compute_0/acc_mem_V_PORTB] [get_bd_intf_pins gemm_sa_0/hls_acc_b]
  connect_bd_intf_net [get_bd_intf_pins compute_0/out_mem_V_PORTA] [get_bd_intf_pins gemm_sa_0/hls_out]
  connect_bd_intf_net [get_bd_intf_pins compute_0/gemm_uop_V_V] [get_bd_intf_pins gemm_sa_0/s_uop]
  connect_bd_intf_net [get_bd_intf_pins gemm_sa_0/m_done] [get_bd_intf_pins compute_0/gemm_done_V]
  }
}

# Create command queues and set properties
set cmd_queue_list {load_queue gemm_queue store_queue}
foreach cmd_queue $cmd_queue_list {
  set tmp_cmd_queue [ create_bd_cell -type ip -vlnv xilinx.com:ip:fifo_generator:13.2 $cmd_queue ]
  # Width is 16B (128b, as set in hw_spec.h), depth is 512 (depth of FIFO on Zynq 7000 and Zynq Ultrascale+)
  # TODO: derive it from vta_config.h
  #### JO changed: width = INSN_BYTES from hw_spec.h (32B for the 256-bit EVTA instructions)
  #[ init_fifo_property $tmp_cmd_queue 16 512 ]
  [ init_fifo_property $tmp_cmd_queue $INSN_BYTES 512 ]
}

# Create dependence queues and set properties
set dep_queue_list {l2g_queue g2l_queue g2s_queue s2g_queue}
foreach dep_queue $dep_queue_list {
  set tmp_dep_queue [ create_bd_cell -type ip -vlnv xilinx.com:ip:fifo_generator:13.2 $dep_queue ]
  # Width is 1B (min width), depth is 1024
  # TODO: derive it from vta_config.h
  [ init_fifo_property $tmp_dep_queue 1 1024 ]
}

# Create and connect inp_mem partitions
#### JO changed (2026-12-01): none with gemm_sa_mx_bd (inp is inside it, the load writes it through ld_inp)
#### JO changed (2026-12-07): none with K2 either (inp inside gemm_2clk_bd)
for {set i 0} {$i < ($sa_mx || $k2 ? 0 : $inp_part)} {incr i} {
  # Create instance: inp_mem, and set properties
  set inp_mem [ create_bd_cell -type ip -vlnv xilinx.com:ip:blk_mem_gen:8.4 inp_mem_${i} ]
  [ init_bram_property $inp_mem $inp_mem_width $inp_mem_depth [expr {$mem_oreg ? "true" : "false"}] ]
  #### JO added (2026-12-03, board): GEMM=2clk -> the two ports of inp_mem are on different clocks: blk_mem_gen must not assume
  #### synchronous clocks (Assume_Synchronous_Clk true = RAMB CLOCK_DOMAINS COMMON; the first 2clk bitstreams computed wrong
  #### GEMM results, different from run to run)
  if {$g2clk} { set_property CONFIG.Assume_Synchronous_Clk {false} $inp_mem }
  # If module has more than 1 mem port, the naming convention changes
  if {$inp_part > 1} {
    set porta [get_bd_intf_pins load_0/inp_mem_${i}_V_PORTA]
    set portb [get_bd_intf_pins compute_0/inp_mem_${i}_V_PORTA]
  } else {
    set porta [get_bd_intf_pins load_0/inp_mem_V_PORTA]
    set portb [get_bd_intf_pins compute_0/inp_mem_V_PORTA]
  }
  if {$systolic} { set portb [get_bd_intf_pins gemm_sa_0/mem_inp] }
  # Create interface connections
  connect_bd_intf_net -intf_net load_0_inp_mem_V_PORTA \
    [get_bd_intf_pins $inp_mem/BRAM_PORTA] \
    $porta
  connect_bd_intf_net -intf_net compute_0_inp_mem_V_PORTA \
    [get_bd_intf_pins $inp_mem/BRAM_PORTB] \
    $portb
}

# Create and connect wgt_mem partitions
for {set i 0} {$i < $wgt_part} {incr i} {
  # Create instance: wgt_mem, and set properties
  set wgt_mem [ create_bd_cell -type ip -vlnv xilinx.com:ip:blk_mem_gen:8.4 wgt_mem_${i} ]
  #### JO changed (2026-12-18): $wgt_bram_depth (WCUT), was $wgt_mem_depth
  [ init_bram_property $wgt_mem $wgt_mem_width $wgt_bram_depth [expr {$mem_oreg ? "true" : "false"}] ]
  #### JO added (2026-12-03, board): GEMM=2clk -> the two ports of wgt_mem are on different clocks: blk_mem_gen must not assume
  #### synchronous clocks (Assume_Synchronous_Clk true = RAMB CLOCK_DOMAINS COMMON; the first 2clk bitstreams computed wrong
  #### GEMM results, different from run to run)
  if {$g2clk} { set_property CONFIG.Assume_Synchronous_Clk {false} $wgt_mem }
  # If module has more than 1 mem port, the naming convention changes
  if {$wgt_part > 1} {
    set porta [get_bd_intf_pins load_0/wgt_mem_${i}_V_PORTA]
    set portb [get_bd_intf_pins compute_0/wgt_mem_${i}_V_PORTA]
  } else {
    set porta [get_bd_intf_pins load_0/wgt_mem_V_PORTA]
    set portb [get_bd_intf_pins compute_0/wgt_mem_V_PORTA]
  }
  if {$systolic} { set portb [get_bd_intf_pins gemm_sa_0/mem_wgt${i}] }
  # Create interface connections
  connect_bd_intf_net -intf_net load_0_wgt_mem_${i}_V_PORTA \
    [get_bd_intf_pins $wgt_mem/BRAM_PORTA] \
    $porta
  connect_bd_intf_net -intf_net compute_0_wgt_mem_${i}_V_PORTA \
    [get_bd_intf_pins $wgt_mem/BRAM_PORTB] \
    $portb
  if { $device_family eq "zynq-ultrascale+" && $i < $num_wgt_mem_uram } {
    set_property -dict [list CONFIG.PRIM_type_to_Implement {URAM}] $wgt_mem
  }
}

# Create and connect out_mem partitions
#### JO changed (2026-12-01): none with gemm_sa_mx_bd (out is inside it, the store reads it through st_out)
#### JO changed (2026-12-07): none with O2 either (out inside gemm_2clk_bd)
for {set i 0} {$i < ($sa_mx || $o2 ? 0 : $out_part)} {incr i} {
  # Create instance: out_mem, and set properties
  set out_mem [ create_bd_cell -type ip -vlnv xilinx.com:ip:blk_mem_gen:8.4 out_mem_${i} ]
  [ init_bram_property $out_mem $out_mem_width $out_mem_depth ]
  #### JO added (2026-12-03, board): GEMM=2clk -> the two ports of out_mem are on different clocks: blk_mem_gen must not assume
  #### synchronous clocks (Assume_Synchronous_Clk true = RAMB CLOCK_DOMAINS COMMON; the first 2clk bitstreams computed wrong
  #### GEMM results, different from run to run)
  if {$g2clk} { set_property CONFIG.Assume_Synchronous_Clk {false} $out_mem }
  # If module has more than 1 mem port, the naming convention changes
  if {$out_part > 1} {
    set porta [get_bd_intf_pins compute_0/out_mem_${i}_V_PORTA]
    set portb [get_bd_intf_pins store_0/out_mem_${i}_V_PORTA]
  } else {
    set porta [get_bd_intf_pins compute_0/out_mem_V_PORTA]
    set portb [get_bd_intf_pins store_0/out_mem_V_PORTA]
  }
  if {$systolic} { set porta [get_bd_intf_pins gemm_sa_0/mem_out] }
  # Create interface connections
  connect_bd_intf_net -intf_net compute_0_out_mem_${i}_V_PORTA \
    [get_bd_intf_pins $out_mem/BRAM_PORTA] \
    $porta
  connect_bd_intf_net -intf_net store_0_out_mem_${i}_V_PORTA \
    [get_bd_intf_pins $out_mem/BRAM_PORTB] \
    $portb
}

# Create instance: processing_system, and set properties
if { $device_family eq "zynq-7000" } {
  set processing_system [ create_bd_cell -type ip -vlnv xilinx.com:ip:processing_system7:5.5 processing_system ]
  set_property -dict [ list \
    CONFIG.PCW_EN_CLK0_PORT {1} \
    CONFIG.PCW_FPGA0_PERIPHERAL_FREQMHZ {100} \
    CONFIG.PCW_USE_DEFAULT_ACP_USER_VAL {1} \
    CONFIG.PCW_USE_S_AXI_ACP {1} \
    CONFIG.preset {ZC702} \
  ] $processing_system
  # Get ports that are specific to the Zynq 7000 processing system
  set ps_clk    [get_bd_pins processing_system/FCLK_CLK0]
  set ps_rstn   [get_bd_pins processing_system/FCLK_RESET0_N]
  set maxi_clk  [get_bd_pins processing_system/M_AXI_GP0_ACLK]
  set saxi_clk  [get_bd_pins processing_system/S_AXI_ACP_ACLK]
  set maxi      [get_bd_intf_pins processing_system/M_AXI_GP0]
  set saxi      [get_bd_intf_pins processing_system/S_AXI_ACP]
#### JO added: ZCU102 EVTA: non-coherent S_AXI_HP0_FPD (= S_AXI_GP2), 128 bit; vtalib flushes/invalidates
} elseif { $target eq "zcu102" } {
  set processing_system [ create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e:3.3 processing_system ]
  apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {apply_board_preset "1" }  [get_bd_cells processing_system]
  set_property -dict [ list \
    CONFIG.PSU__FPGA_PL0_ENABLE {1} \
    CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ {100} \
    CONFIG.PSU__USE__M_AXI_GP0 {1} \
    CONFIG.PSU__USE__M_AXI_GP1 {0} \
    CONFIG.PSU__USE__M_AXI_GP2 {0} \
    CONFIG.PSU__USE__S_AXI_GP0 {0} \
    CONFIG.PSU__USE__S_AXI_GP2 {1} \
    CONFIG.PSU__SAXIGP2__DATA_WIDTH {128}
  ] $processing_system
  if {$load_2p} {
    set_property -dict [ list CONFIG.PSU__USE__S_AXI_GP5 {1} CONFIG.PSU__SAXIGP5__DATA_WIDTH {128} ] $processing_system
  }
  if {$st_hp1} {   #### JO added (2026-12-11): S_AXI_HP1_FPD = S_AXI_GP3
    set_property -dict [ list CONFIG.PSU__USE__S_AXI_GP3 {1} CONFIG.PSU__SAXIGP3__DATA_WIDTH {128} ] $processing_system
  }
  if {$st_2l} {   #### JO added (2026-12-15): S_AXI_HP2_FPD = S_AXI_GP4
    set_property -dict [ list CONFIG.PSU__USE__S_AXI_GP4 {1} CONFIG.PSU__SAXIGP4__DATA_WIDTH {128} ] $processing_system
  }
  set ps_clk    [get_bd_pins processing_system/pl_clk0]
  set ps_rstn   [get_bd_pins processing_system/pl_resetn0]
  set maxi_clk  [get_bd_pins processing_system/maxihpm0_fpd_aclk]
  set saxi_clk  [get_bd_pins processing_system/saxihp0_fpd_aclk]
  set maxi      [get_bd_intf_pins processing_system/M_AXI_HPM0_FPD]
  set saxi      [get_bd_intf_pins processing_system/S_AXI_HP0_FPD]
} elseif { $device_family eq "zynq-ultrascale+" } {
  set processing_system [ create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e:3.3 processing_system ]
  apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {apply_board_preset "1" }  [get_bd_cells processing_system]
  set_property -dict [ list \
    CONFIG.PSU__FPGA_PL0_ENABLE {1} \
    CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ {100} \
    CONFIG.PSU__USE__M_AXI_GP0 {1} \
    CONFIG.PSU__USE__M_AXI_GP1 {0} \
    CONFIG.PSU__USE__M_AXI_GP2 {0} \
    CONFIG.PSU__USE__S_AXI_GP0 {1}
  ] $processing_system
  # Get ports that are specific to the Zynq Ultrascale MPSoC processing system
  set ps_clk    [get_bd_pins processing_system/pl_clk0]
  set ps_rstn   [get_bd_pins processing_system/pl_resetn0]
  set maxi_clk  [get_bd_pins processing_system/maxihpm0_fpd_aclk]
  set saxi_clk  [get_bd_pins processing_system/saxihpc0_fpd_aclk]
  set maxi      [get_bd_intf_pins processing_system/M_AXI_HPM0_FPD]
  set saxi      [get_bd_intf_pins processing_system/S_AXI_HPC0_FPD]
}

# Create interface connections
connect_bd_intf_net -intf_net axi_xbar_M00_AXI [get_bd_intf_pins axi_xbar/M00_AXI] [get_bd_intf_pins fetch_0/s_axi_CONTROL_BUS]
connect_bd_intf_net -intf_net axi_xbar_M01_AXI [get_bd_intf_pins axi_xbar/M01_AXI] [get_bd_intf_pins load_0/s_axi_CONTROL_BUS]
connect_bd_intf_net -intf_net axi_xbar_M02_AXI [get_bd_intf_pins axi_xbar/M02_AXI] [get_bd_intf_pins compute_0/s_axi_CONTROL_BUS]
connect_bd_intf_net -intf_net axi_xbar_M03_AXI [get_bd_intf_pins axi_xbar/M03_AXI] [get_bd_intf_pins store_0/s_axi_CONTROL_BUS]
connect_bd_intf_net -intf_net fetch_0_l2g_dep_queue_V [get_bd_intf_pins l2g_queue/S_AXIS] [get_bd_intf_pins load_0/l2g_dep_queue_V]
connect_bd_intf_net -intf_net fetch_0_load_queue_V_V [get_bd_intf_pins fetch_0/load_queue_V_V] [get_bd_intf_pins load_queue/S_AXIS]
connect_bd_intf_net -intf_net fetch_0_gemm_queue_V_V [get_bd_intf_pins fetch_0/gemm_queue_V_V] [get_bd_intf_pins gemm_queue/S_AXIS]
connect_bd_intf_net -intf_net fetch_0_store_queue_V_V [get_bd_intf_pins fetch_0/store_queue_V_V] [get_bd_intf_pins store_queue/S_AXIS]
#### JO changed (systolic Phase D): with gemm_sa the g2l / g2s queues are fed by gemm_sa_bd (gemm_sa's tokens + compute's)
if {$systolic} {
  connect_bd_intf_net [get_bd_intf_pins compute_0/g2l_dep_queue_V] [get_bd_intf_pins gemm_sa_0/s_g2l]
  connect_bd_intf_net [get_bd_intf_pins gemm_sa_0/m_g2l] [get_bd_intf_pins g2l_queue/S_AXIS]
  connect_bd_intf_net [get_bd_intf_pins compute_0/g2s_dep_queue_V] [get_bd_intf_pins gemm_sa_0/s_g2s]
  connect_bd_intf_net [get_bd_intf_pins gemm_sa_0/m_g2s] [get_bd_intf_pins g2s_queue/S_AXIS]
} else {
connect_bd_intf_net -intf_net compute_0_g2l_dep_queue_V [get_bd_intf_pins compute_0/g2l_dep_queue_V] [get_bd_intf_pins g2l_queue/S_AXIS]
connect_bd_intf_net -intf_net compute_0_g2s_dep_queue_V [get_bd_intf_pins compute_0/g2s_dep_queue_V] [get_bd_intf_pins g2s_queue/S_AXIS]
}
connect_bd_intf_net -intf_net store_0_s2g_dep_queue_V [get_bd_intf_pins s2g_queue/S_AXIS] [get_bd_intf_pins store_0/s2g_dep_queue_V]
#### JO changed (2026-11-14): above 380 MHz a fully registered AXIS register slice sits between each command queue and
#### its consumer (VTA_QUEUE_RS=0|1 overrides). Without it the path FIFO EMPTY -> HLS regslice TREADY -> RDEN of the
#### 8 cascaded FIFO36 (256-bit instructions) missed 400 MHz by 0.030 ns. Only one cycle more per instruction fetch.
set queue_rs [expr {$clock_freq > 380}]
if {[info exists ::env(VTA_QUEUE_RS)] && $::env(VTA_QUEUE_RS) ne ""} { set queue_rs [expr {$::env(VTA_QUEUE_RS) eq "1"}] }
set queue_rs_cells {}
foreach {q dst} {load_queue load_0/load_queue_V_V gemm_queue compute_0/gemm_queue_V_V store_queue store_0/store_queue_V_V} {
  if {$queue_rs} {
    set rs [ create_bd_cell -type ip -vlnv xilinx.com:ip:axis_register_slice:1.1 ${q}_rs ]
    set_property -dict [ list CONFIG.REG_CONFIG {8} ] $rs
    connect_bd_intf_net -intf_net ${q}_M_AXIS [get_bd_intf_pins ${q}/M_AXIS] [get_bd_intf_pins ${q}_rs/S_AXIS]
    connect_bd_intf_net -intf_net ${q}_rs_M_AXIS [get_bd_intf_pins ${q}_rs/M_AXIS] [get_bd_intf_pins $dst]
    lappend queue_rs_cells ${q}_rs
  } else {
    connect_bd_intf_net -intf_net ${q}_M_AXIS [get_bd_intf_pins $dst] [get_bd_intf_pins ${q}/M_AXIS]
  }
}
if {$queue_rs} { puts "command queue register slices: $queue_rs_cells" }
connect_bd_intf_net -intf_net l2g_queue_M_AXIS [get_bd_intf_pins compute_0/l2g_dep_queue_V] [get_bd_intf_pins l2g_queue/M_AXIS]
connect_bd_intf_net -intf_net g2l_queue_M_AXIS [get_bd_intf_pins g2l_queue/M_AXIS] [get_bd_intf_pins load_0/g2l_dep_queue_V]
connect_bd_intf_net -intf_net g2s_queue_M_AXIS [get_bd_intf_pins g2s_queue/M_AXIS] [get_bd_intf_pins store_0/g2s_dep_queue_V]
connect_bd_intf_net -intf_net s2g_queue_M_AXIS [get_bd_intf_pins compute_0/s2g_dep_queue_V] [get_bd_intf_pins s2g_queue/M_AXIS]
if {!$frtl} {   #### JO (2026-12-19): the RTL fetch's read master is plain pins (to axi_thin_0 below)
connect_bd_intf_net -intf_net fetch_0_m_axi_ins_port [get_bd_intf_pins axi_smc0/S00_AXI] [get_bd_intf_pins fetch_0/m_axi_ins_port]
}
#### JO changed (2026-12-16): st_join: the load's read pins to store_0 (l0_* = m_axi_data_port, l1_* = m_axi_wgt_port)
if {$st_join} {
  connect_bd_intf_net -intf_net store_0_m_axi_data_port [get_bd_intf_pins axi_smc0/S01_AXI] [get_bd_intf_pins store_0/m_axi_data_port]
  foreach {k port} {0 m_axi_data_port 1 m_axi_wgt_port} {
    foreach sig {araddr arlen arvalid arready rdata rlast rvalid rready} {
      connect_bd_net [get_bd_pins load_0/${port}_[string toupper $sig]] [get_bd_pins store_0/l${k}_$sig]
    }
  }
} else {
connect_bd_intf_net -intf_net load_0_m_axi_data_port [get_bd_intf_pins axi_smc0/S01_AXI] [get_bd_intf_pins load_0/m_axi_data_port]
}
if {!$crtl} {   #### JO (2026-12-18): the RTL compute's read masters are plain pins (to axi_thin_0 below)
connect_bd_intf_net -intf_net compute_0_m_axi_uop_port [get_bd_intf_pins axi_smc0/S02_AXI] [get_bd_intf_pins compute_0/m_axi_uop_port]
connect_bd_intf_net -intf_net compute_0_m_axi_data_port [get_bd_intf_pins axi_smc0/S03_AXI] [get_bd_intf_pins compute_0/m_axi_data_port]
}
if {$st_hp1} {   #### JO added (2026-12-11)
  connect_bd_intf_net -intf_net store_0_m_axi_data_port [get_bd_intf_pins axi_smc2/S00_AXI] [get_bd_intf_pins store_0/m_axi_data_port]
  connect_bd_intf_net -intf_net axi_smc2_M00_AXI [get_bd_intf_pins axi_smc2/M00_AXI] [get_bd_intf_pins processing_system/S_AXI_HP1_FPD]
} elseif {!$st_join} {
connect_bd_intf_net -intf_net store_0_m_axi_data_port [get_bd_intf_pins axi_smc0/S04_AXI] [get_bd_intf_pins store_0/m_axi_data_port]
}
connect_bd_intf_net -intf_net axi_smc0_M00_AXI [get_bd_intf_pins axi_smc0/M00_AXI] $saxi
if {$load_2p} {
  if {$st_join} {
    connect_bd_intf_net -intf_net store_0_m_axi_d1 [get_bd_intf_pins axi_smc1/S00_AXI] [get_bd_intf_pins store_0/m_axi_d1]
  } else {
  connect_bd_intf_net -intf_net load_0_m_axi_wgt_port [get_bd_intf_pins axi_smc1/S00_AXI] [get_bd_intf_pins load_0/m_axi_wgt_port]
  }
  connect_bd_intf_net -intf_net axi_smc1_M00_AXI [get_bd_intf_pins axi_smc1/M00_AXI] [get_bd_intf_pins processing_system/S_AXI_HP3_FPD]
}
if {$st_alt && !$st_join} {   #### JO added (2026-12-16)
  connect_bd_intf_net -intf_net store_0_m_axi_d1 [get_bd_intf_pins axi_smc1/S01_AXI] [get_bd_intf_pins store_0/m_axi_d1]
}
if {$st_2l} {   #### JO added (2026-12-15)
  connect_bd_intf_net -intf_net store_0_m_axi_w1 [get_bd_intf_pins axi_smc1/S01_AXI] [get_bd_intf_pins store_0/m_axi_w1]
  connect_bd_intf_net -intf_net store_0_m_axi_r1 [get_bd_intf_pins axi_smc3/S00_AXI] [get_bd_intf_pins store_0/m_axi_r1]
  connect_bd_intf_net -intf_net axi_smc3_M00_AXI [get_bd_intf_pins axi_smc3/M00_AXI] [get_bd_intf_pins processing_system/S_AXI_HP2_FPD]
}
#### JO changed (2026-10-28, systolic D8): above 333 MHz (hp_split) the 128 -> 32 bit downsizing of the register port is done by
#### reg_dwc on the PS clock, before axi_xbar; inside axi_xbar it sat after the clock converter on the EVTA clock and was the
#### worst path at 400 MHz (-0.112 ns). The PS side stays 128 bits (its port width comes from the boot image, not the bitstream).
if {$hp_split} {
  set reg_dwc [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_dwidth_converter:2.1 reg_dwc ]
  set_property -dict [ list CONFIG.SI_DATA_WIDTH {128} CONFIG.MI_DATA_WIDTH {32} ] $reg_dwc
  connect_bd_intf_net -intf_net processing_system_m_axi $maxi [get_bd_intf_pins reg_dwc/S_AXI]
  connect_bd_intf_net -intf_net reg_dwc_m_axi [get_bd_intf_pins reg_dwc/M_AXI] [get_bd_intf_pins axi_xbar/S00_AXI]
} else {
connect_bd_intf_net -intf_net processing_system_m_axi [get_bd_intf_pins axi_xbar/S00_AXI] $maxi
}

# Create port connections
#### JO changed (2026-10-23): pll_clk/resetn removed from this net (see pll_clk above)
connect_bd_net -net processing_system_reset \
  [get_bd_pins proc_sys_reset/ext_reset_in] \
  $ps_rstn
connect_bd_net -net ps_clk_net \
  [get_bd_pins pll_clk/clk_in1] \
  $ps_clk
#### JO added
connect_bd_net -net pll_clk_locked \
  [get_bd_pins pll_clk/locked] \
  [get_bd_pins proc_sys_reset/dcm_locked]
connect_bd_net -net proc_sys_reset_interconnect_aresetn \
  [get_bd_pins axi_xbar/ARESETN] \
  [get_bd_pins proc_sys_reset/interconnect_aresetn]
connect_bd_net -net proc_sys_reset_peripheral_aresetn \
  [get_bd_pins proc_sys_reset/peripheral_aresetn] \
  [get_bd_pins axi_smc0/aresetn] \
  [get_bd_pins axi_xbar/M00_ARESETN] \
  [get_bd_pins axi_xbar/M01_ARESETN] \
  [get_bd_pins axi_xbar/M02_ARESETN] \
  [get_bd_pins axi_xbar/M03_ARESETN] \
  [get_bd_pins fetch_0/ap_rst_n] \
  [get_bd_pins load_0/ap_rst_n] \
  [get_bd_pins store_0/ap_rst_n] \
  [get_bd_pins compute_0/ap_rst_n] \
  [get_bd_pins load_queue/s_aresetn] \
  [get_bd_pins gemm_queue/s_aresetn] \
  [get_bd_pins store_queue/s_aresetn] \
  [get_bd_pins l2g_queue/s_aresetn] \
  [get_bd_pins g2l_queue/s_aresetn] \
  [get_bd_pins g2s_queue/s_aresetn] \
  [get_bd_pins s2g_queue/s_aresetn]
connect_bd_net -net processing_system_clk \
  [get_bd_pins pll_clk/clk_out1] \
  [get_bd_pins proc_sys_reset/slowest_sync_clk] \
  [get_bd_pins axi_smc0/aclk] \
  [get_bd_pins axi_xbar/ACLK] \
  [get_bd_pins axi_xbar/M00_ACLK] \
  [get_bd_pins axi_xbar/M01_ACLK] \
  [get_bd_pins axi_xbar/M02_ACLK] \
  [get_bd_pins axi_xbar/M03_ACLK] \
  [get_bd_pins fetch_0/ap_clk] \
  [get_bd_pins load_0/ap_clk] \
  [get_bd_pins compute_0/ap_clk] \
  [get_bd_pins store_0/ap_clk] \
  [get_bd_pins load_queue/s_aclk] \
  [get_bd_pins gemm_queue/s_aclk] \
  [get_bd_pins store_queue/s_aclk] \
  [get_bd_pins l2g_queue/s_aclk] \
  [get_bd_pins g2l_queue/s_aclk] \
  [get_bd_pins g2s_queue/s_aclk] \
  [get_bd_pins s2g_queue/s_aclk]
foreach c $queue_rs_cells {
  connect_bd_net -net processing_system_clk [get_bd_pins $c/aclk]
  connect_bd_net -net proc_sys_reset_peripheral_aresetn [get_bd_pins $c/aresetn]
}
#### JO changed (2026-10-28): the HP port clock is the EVTA clock up to 333 MHz, else hp_pll (hp_split above)
if {$load_2p} {
  connect_bd_net -net processing_system_clk [get_bd_pins axi_smc1/aclk]
  connect_bd_net -net proc_sys_reset_peripheral_aresetn [get_bd_pins axi_smc1/aresetn]
}
if {$st_hp1} {   #### JO added (2026-12-11)
  connect_bd_net -net processing_system_clk [get_bd_pins axi_smc2/aclk]
  connect_bd_net -net proc_sys_reset_peripheral_aresetn [get_bd_pins axi_smc2/aresetn]
}
if {$st_2l} {   #### JO added (2026-12-15)
  connect_bd_net -net processing_system_clk [get_bd_pins axi_smc3/aclk]
  connect_bd_net -net proc_sys_reset_peripheral_aresetn [get_bd_pins axi_smc3/aresetn]
}
if {!$hp_split} {
  connect_bd_net -net processing_system_clk $saxi_clk
  if {$st_2l} { connect_bd_net -net processing_system_clk [get_bd_pins processing_system/saxihp2_fpd_aclk] }
  if {$load_2p} { connect_bd_net -net processing_system_clk [get_bd_pins processing_system/saxihp3_fpd_aclk] }
  if {$st_hp1} { connect_bd_net -net processing_system_clk [get_bd_pins processing_system/saxihp1_fpd_aclk] }
} else {
  set hp_pll [ create_bd_cell -type ip -vlnv xilinx.com:ip:clk_wiz:6.0 hp_pll ]
  set_property -dict [ list CONFIG.CLKOUT1_REQUESTED_OUT_FREQ $hp_freq CONFIG.USE_RESET {false} ] $hp_pll
  create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:5.0 hp_rst
  connect_bd_net -net ps_clk_net [get_bd_pins hp_pll/clk_in1]
  connect_bd_net -net hp_clk [get_bd_pins hp_pll/clk_out1] [get_bd_pins hp_rst/slowest_sync_clk] \
    [get_bd_pins axi_smc0/aclk1] $saxi_clk
  connect_bd_net -net hp_pll_locked [get_bd_pins hp_pll/locked] [get_bd_pins hp_rst/dcm_locked]
  connect_bd_net -net processing_system_reset [get_bd_pins hp_rst/ext_reset_in]
  connect_bd_net -net hp_rstn [get_bd_pins hp_rst/peripheral_aresetn]
  if {$load_2p} { connect_bd_net -net hp_clk [get_bd_pins axi_smc1/aclk1] [get_bd_pins processing_system/saxihp3_fpd_aclk] }
  if {$st_hp1} { connect_bd_net -net hp_clk [get_bd_pins axi_smc2/aclk1] [get_bd_pins processing_system/saxihp1_fpd_aclk] }
  if {$st_2l} { connect_bd_net -net hp_clk [get_bd_pins axi_smc3/aclk1] [get_bd_pins processing_system/saxihp2_fpd_aclk] }
}
#### JO added (systolic Phase D): gemm_sa_0 on the EVTA clock and the peripheral reset, like compute_0
if {$systolic} {
  connect_bd_net -net processing_system_clk [get_bd_pins gemm_sa_0/clk]
  connect_bd_net -net proc_sys_reset_peripheral_aresetn [get_bd_pins gemm_sa_0/rstn]
  if {$g2clk} { connect_bd_net -net gemm_clk [get_bd_pins pll_clk/clk_out2] [get_bd_pins gemm_sa_0/clk_f] }
}
#### JO changed: the PS register port (M_AXI_HPM0) and the crossbar's slave side run on the PS clock
#### (pl_clk0, 100 MHz); at 333 MHz the paths into PS8 MAXIGP0* missed timing (-0.039 ns). The crossbar
#### inserts the clock converter; register accesses are rare, so the slower clock costs nothing.
#  [get_bd_pins axi_xbar/S00_ACLK] \
#  $maxi_clk \
#  [get_bd_pins axi_xbar/S00_ARESETN] (was on proc_sys_reset/peripheral_aresetn)
set proc_sys_reset_ps \
  [ create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:5.0 proc_sys_reset_ps ]
connect_bd_net -net ps_clk_net [get_bd_pins proc_sys_reset_ps/slowest_sync_clk] \
  [get_bd_pins axi_xbar/S00_ACLK] $maxi_clk
connect_bd_net -net processing_system_reset [get_bd_pins proc_sys_reset_ps/ext_reset_in]
connect_bd_net -net proc_sys_reset_ps_peripheral_aresetn \
  [get_bd_pins proc_sys_reset_ps/peripheral_aresetn] [get_bd_pins axi_xbar/S00_ARESETN]
if {$hp_split} {
  connect_bd_net -net ps_clk_net [get_bd_pins reg_dwc/s_axi_aclk]
  connect_bd_net -net proc_sys_reset_ps_peripheral_aresetn [get_bd_pins reg_dwc/s_axi_aresetn]
}

#### JO added: AXI perf monitor (profile mode) for vtalib's PROFILE_ENABLE + PROFILE_AXI_MONITOR build.
#### Profile-mode counters per slot: +0x00 wr bytes, +0x10 wr transactions, +0x20 wr latency,
#### +0x30 rd bytes, +0x40 rd transactions, +0x50 rd latency; slots at 0x100 / 0x160 / 0x500, control 0x300.
#### slot 0 = all EVTA DRAM traffic (smartconnect -> HP0), slot 1 = load data port (inp/wgt reads),
#### slot 2 = store data port (out writes) -- what pynq_driver.cc reports as total / read / write.
if {$profile} {
  set axi_perf_mon [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_perf_mon:5.0 axi_perf_mon ]
  set_property -dict [ list \
    CONFIG.C_ENABLE_PROFILE {1} \
    CONFIG.C_ENABLE_ADVANCED {0} \
    CONFIG.C_ENABLE_TRACE {0} \
    CONFIG.C_NUM_MONITOR_SLOTS {3} \
  ] $axi_perf_mon
  connect_bd_intf_net -intf_net axi_xbar_M04_AXI [get_bd_intf_pins axi_xbar/M04_AXI] [get_bd_intf_pins axi_perf_mon/S_AXI]
  connect_bd_intf_net -intf_net [get_bd_intf_nets axi_smc0_M00_AXI] [get_bd_intf_pins axi_perf_mon/SLOT_0_AXI] [get_bd_intf_pins axi_smc0/M00_AXI]
  connect_bd_intf_net -intf_net [get_bd_intf_nets load_0_m_axi_data_port] [get_bd_intf_pins axi_perf_mon/SLOT_1_AXI] [get_bd_intf_pins load_0/m_axi_data_port]
  connect_bd_intf_net -intf_net [get_bd_intf_nets store_0_m_axi_data_port] [get_bd_intf_pins axi_perf_mon/SLOT_2_AXI] [get_bd_intf_pins store_0/m_axi_data_port]
  connect_bd_net [get_bd_pins pll_clk/clk_out1] \
    [get_bd_pins axi_xbar/M04_ACLK] \
    [get_bd_pins axi_perf_mon/s_axi_aclk] \
    [get_bd_pins axi_perf_mon/core_aclk] \
    [get_bd_pins axi_perf_mon/slot_1_axi_aclk] \
    [get_bd_pins axi_perf_mon/slot_2_axi_aclk]
  connect_bd_net [get_bd_pins proc_sys_reset/peripheral_aresetn] \
    [get_bd_pins axi_xbar/M04_ARESETN] \
    [get_bd_pins axi_perf_mon/s_axi_aresetn] \
    [get_bd_pins axi_perf_mon/core_aresetn] \
    [get_bd_pins axi_perf_mon/slot_1_axi_aresetn] \
    [get_bd_pins axi_perf_mon/slot_2_axi_aresetn]
  #### JO changed (2026-10-28): slot 0 (axi_smc0 -> HP0) on the HP clock when hp_split
  connect_bd_net -net [expr {$hp_split ? "hp_clk" : "processing_system_clk"}] [get_bd_pins axi_perf_mon/slot_0_axi_aclk]
  connect_bd_net -net [expr {$hp_split ? "hp_rstn" : "proc_sys_reset_peripheral_aresetn"}] [get_bd_pins axi_perf_mon/slot_0_axi_aresetn]
}

#### JO added (2026-12-18): THINC: the SmartConnects built above are taken out again (so the code above stays as it is) and the
#### thin connection is wired in their place. The masters' pins go to axi_thin_0 one by one (as the load's to the store with
#### STALT=2); their unused write channels stay open (the ready / valid inputs of the HLS masters read 0).
if {$thinc} {
  if {!$st_join || !$hp_split || $profile} { puts "ERROR: THINC=1 needs STALT=2, a clock above the HP clock, and no PROFILE"; exit 1 }
  if {!$frtl} { delete_bd_objs [get_bd_intf_nets fetch_0_m_axi_ins_port] }   ;#### JO changed (2026-12-19)
  delete_bd_objs [get_bd_intf_nets store_0_m_axi_data_port] \
    [get_bd_intf_nets axi_smc0_M00_AXI] [get_bd_intf_nets store_0_m_axi_d1] [get_bd_intf_nets axi_smc1_M00_AXI]
  if {!$crtl} { delete_bd_objs [get_bd_intf_nets compute_0_m_axi_uop_port] [get_bd_intf_nets compute_0_m_axi_data_port] }
  delete_bd_objs [get_bd_cells axi_smc0] [get_bd_cells axi_smc1]
  create_bd_cell -type module -reference axi_thin_bd axi_thin_0
  foreach {k cell port} {f fetch_0 m_axi_ins_port u compute_0 m_axi_uop_port c compute_0 m_axi_data_port d store_0 m_axi_data_port} {
    foreach sig {araddr arlen arvalid arready rdata rlast rvalid rready} {
      #### JO changed (2026-12-18): the RTL compute's pins are u_<sig> / c_<sig>
      if {($crtl && $cell eq "compute_0") || ($frtl && $cell eq "fetch_0")} { connect_bd_net [get_bd_pins $cell/${k}_$sig] [get_bd_pins axi_thin_0/${k}_$sig]
      } else {
      connect_bd_net [get_bd_pins $cell/${port}_[string toupper $sig]] [get_bd_pins axi_thin_0/${k}_$sig]
      }
    }
  }
  foreach sig {awaddr awlen awvalid awready wdata wstrb wlast wvalid wready bvalid bready} {
    connect_bd_net [get_bd_pins store_0/m_axi_data_port_[string toupper $sig]] [get_bd_pins axi_thin_0/d_$sig]
  }
  foreach cc {axi_cc0 axi_cc1} {
    create_bd_cell -type ip -vlnv xilinx.com:ip:axi_clock_converter:2.1 $cc
    set_property -dict [list CONFIG.ACLK_ASYNC {1}] [get_bd_cells $cc]
    connect_bd_net -net processing_system_clk [get_bd_pins $cc/s_axi_aclk]
    connect_bd_net -net proc_sys_reset_peripheral_aresetn [get_bd_pins $cc/s_axi_aresetn]
    connect_bd_net -net hp_clk [get_bd_pins $cc/m_axi_aclk]
    connect_bd_net -net hp_rstn [get_bd_pins $cc/m_axi_aresetn]
  }
  connect_bd_net -net processing_system_clk [get_bd_pins axi_thin_0/ap_clk]
  connect_bd_net -net proc_sys_reset_peripheral_aresetn [get_bd_pins axi_thin_0/ap_rst_n]
  #### JO changed (2026-12-18, 7.7): with THINC=2 the read FIFOs sit on the EVTA clock side of the converters (thin -> rf -> cc -> HP).
  #### The first _tcf build had them on the HP clock side: no gain, since what crosses the converter is still bound by the HP clock;
  #### the data of the port that is not being consumed has to wait on the consumer's clock.
  if {$thinc_rf} {
    foreach rf {axi_rf0 axi_rf1} {
      create_bd_cell -type ip -vlnv xilinx.com:ip:axi_data_fifo:2.1 $rf
      set_property -dict [list CONFIG.READ_FIFO_DEPTH {512} CONFIG.WRITE_FIFO_DEPTH {0}] [get_bd_cells $rf]
      connect_bd_net -net processing_system_clk [get_bd_pins $rf/aclk]
      connect_bd_net -net proc_sys_reset_peripheral_aresetn [get_bd_pins $rf/aresetn]
    }
    connect_bd_intf_net -intf_net axi_thin_0_m_axi [get_bd_intf_pins axi_thin_0/m_axi] [get_bd_intf_pins axi_rf0/S_AXI]
    connect_bd_intf_net -intf_net axi_rf0_M_AXI [get_bd_intf_pins axi_rf0/M_AXI] [get_bd_intf_pins axi_cc0/S_AXI]
    connect_bd_intf_net -intf_net store_0_m_axi_d1 [get_bd_intf_pins store_0/m_axi_d1] [get_bd_intf_pins axi_rf1/S_AXI]
    connect_bd_intf_net -intf_net axi_rf1_M_AXI [get_bd_intf_pins axi_rf1/M_AXI] [get_bd_intf_pins axi_cc1/S_AXI]
  } else {
    connect_bd_intf_net -intf_net axi_thin_0_m_axi [get_bd_intf_pins axi_thin_0/m_axi] [get_bd_intf_pins axi_cc0/S_AXI]
    connect_bd_intf_net -intf_net store_0_m_axi_d1 [get_bd_intf_pins store_0/m_axi_d1] [get_bd_intf_pins axi_cc1/S_AXI]
  }
  connect_bd_intf_net -intf_net axi_cc0_M_AXI [get_bd_intf_pins axi_cc0/M_AXI] $saxi
  connect_bd_intf_net -intf_net axi_cc1_M_AXI [get_bd_intf_pins axi_cc1/M_AXI] [get_bd_intf_pins processing_system/S_AXI_HP3_FPD]
}
# Create address segments
create_bd_addr_seg -range $ip_reg_map_range -offset $fetch_base_addr [get_bd_addr_spaces processing_system/Data] [lindex [get_bd_addr_segs fetch_0/s_axi_CONTROL_BUS/*] 0] SEG_fetch_0_Reg
create_bd_addr_seg -range $ip_reg_map_range -offset $load_base_addr [get_bd_addr_spaces processing_system/Data] [lindex [get_bd_addr_segs load_0/s_axi_CONTROL_BUS/*] 0] SEG_load_0_Reg
create_bd_addr_seg -range $ip_reg_map_range -offset $compute_base_addr [get_bd_addr_spaces processing_system/Data] [lindex [get_bd_addr_segs compute_0/s_axi_CONTROL_BUS/*] 0] SEG_compute_0_Reg
create_bd_addr_seg -range $ip_reg_map_range -offset $store_base_addr [get_bd_addr_spaces processing_system/Data] [lindex [get_bd_addr_segs store_0/s_axi_CONTROL_BUS/*] 0] SEG_store_0_Reg
#### JO added
if {$profile} {
  create_bd_addr_seg -range 0x10000 -offset $apm_base_addr [get_bd_addr_spaces processing_system/Data] [get_bd_addr_segs axi_perf_mon/S_AXI/Reg] SEG_axi_perf_mon_Reg
}
if { $device_family eq "zynq-7000" } {
  create_bd_addr_seg -range 0x40000000 -offset 0x00000000 [get_bd_addr_spaces compute_0/Data_m_axi_uop_port] [get_bd_addr_segs processing_system/S_AXI_ACP/ACP_DDR_LOWOCM] SEG_processing_system_ACP_DDR_LOWOCM
  create_bd_addr_seg -range 0x40000000 -offset 0x00000000 [get_bd_addr_spaces compute_0/Data_m_axi_data_port] [get_bd_addr_segs processing_system/S_AXI_ACP/ACP_DDR_LOWOCM] SEG_processing_system_ACP_DDR_LOWOCM
  create_bd_addr_seg -range 0x40000000 -offset 0x00000000 [get_bd_addr_spaces fetch_0/Data_m_axi_ins_port] [get_bd_addr_segs processing_system/S_AXI_ACP/ACP_DDR_LOWOCM] SEG_processing_system_ACP_DDR_LOWOCM
  create_bd_addr_seg -range 0x40000000 -offset 0x00000000 [get_bd_addr_spaces load_0/Data_m_axi_data_port] [get_bd_addr_segs processing_system/S_AXI_ACP/ACP_DDR_LOWOCM] SEG_processing_system_ACP_DDR_LOWOCM
  create_bd_addr_seg -range 0x40000000 -offset 0x00000000 [get_bd_addr_spaces store_0/Data_m_axi_data_port] [get_bd_addr_segs processing_system/S_AXI_ACP/ACP_DDR_LOWOCM] SEG_processing_system_ACP_DDR_LOWOCM
#### JO added: low 2 GB of DDR through HP0
} elseif { $target eq "zcu102" } {
  #### JO changed (2026-11-30): the RTL load's address space is named after its interface
  set load_sp [expr {$rtl_load ? "load_0/m_axi_data_port" : "load_0/Data_m_axi_data_port"}]
  set store_sp [expr {$rtl_store ? "store_0/m_axi_data_port" : "store_0/Data_m_axi_data_port"}]
  #### JO changed (2026-12-11): STHP1: the store's space on HP1
  #### JO changed (2026-12-18): THINC: the one space on HP0 is axi_thin_0's
  #foreach sp [list fetch_0/Data_m_axi_ins_port {*}[expr {$st_join ? {} : [list $load_sp]}] compute_0/Data_m_axi_uop_port \
  #            compute_0/Data_m_axi_data_port {*}[expr {$st_hp1 ? {} : [list $store_sp]}]] 
  foreach sp [expr {$thinc ? [list axi_thin_0/m_axi] : [list fetch_0/Data_m_axi_ins_port {*}[expr {$st_join ? {} : [list $load_sp]}] \
              compute_0/Data_m_axi_uop_port compute_0/Data_m_axi_data_port {*}[expr {$st_hp1 ? {} : [list $store_sp]}]]}] {
    create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces $sp] [get_bd_addr_segs processing_system/SAXIGP2/HP0_DDR_LOW] SEG_processing_system_HP0_DDR_LOW
  }
  if {$st_hp1} {
    create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces $store_sp] [get_bd_addr_segs processing_system/SAXIGP3/HP1_DDR_LOW] SEG_processing_system_HP1_DDR_LOW
  }
  if {$load_2p && !$st_join} {
    create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces load_0/m_axi_wgt_port] [get_bd_addr_segs processing_system/SAXIGP5/HP3_DDR_LOW] SEG_processing_system_HP3_DDR_LOW
  }
  if {$st_alt} {   #### JO added (2026-12-16)
    create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces store_0/m_axi_d1] [get_bd_addr_segs processing_system/SAXIGP5/HP3_DDR_LOW] SEG_processing_system_HP3_DDR_LOW
  }
  if {$st_2l} {   #### JO added (2026-12-15)
    create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces store_0/m_axi_w1] [get_bd_addr_segs processing_system/SAXIGP5/HP3_DDR_LOW] SEG_processing_system_HP3_DDR_LOW
    create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces store_0/m_axi_r1] [get_bd_addr_segs processing_system/SAXIGP4/HP2_DDR_LOW] SEG_processing_system_HP2_DDR_LOW
  }
} elseif { $device_family eq "zynq-ultrascale+"} {
  create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces fetch_0/Data_m_axi_ins_port] [get_bd_addr_segs processing_system/SAXIGP0/HPC0_DDR_LOW] SEG_processing_system_HPC0_DDR_LOW
  create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces load_0/Data_m_axi_data_port] [get_bd_addr_segs processing_system/SAXIGP0/HPC0_DDR_LOW] SEG_processing_system_HPC0_DDR_LOW
  create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces compute_0/Data_m_axi_uop_port] [get_bd_addr_segs processing_system/SAXIGP0/HPC0_DDR_LOW] SEG_processing_system_HPC0_DDR_LOW
  create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces compute_0/Data_m_axi_data_port] [get_bd_addr_segs processing_system/SAXIGP0/HPC0_DDR_LOW] SEG_processing_system_HPC0_DDR_LOW
  create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces store_0/Data_m_axi_data_port] [get_bd_addr_segs processing_system/SAXIGP0/HPC0_DDR_LOW] SEG_processing_system_HPC0_DDR_LOW
}

#### JO added: fail early on connection / address errors
validate_bd_design
save_bd_design


##################################################################
# COMPILATION FLOW
##################################################################

# Create top-level wrapper file
make_wrapper -files \
  [get_files $proj_path/$proj_name.srcs/sources_1/bd/$proj_name/$proj_name.bd] -top
add_files -norecurse $proj_path/$proj_name.srcs/sources_1/bd/$proj_name/hdl/${proj_name}_wrapper.v
#### JO added (systolic Phase D): with the gemm_sa RTL files in sources_1 the automatic top would be gemm_sa_bd
set_property top ${proj_name}_wrapper [current_fileset]
update_compile_order -fileset sources_1
update_compile_order -fileset sim_1

# Run bistream generation on 8 threads with performance oriented P&R strategy
#### JO changed: thread count from the argument list; the default implementation strategy is used
#### (the comment above never matched the code)
#set num_threads 8
#### JO added (2026-10-23): keep the HLS blocks and the queues as they are in implementation. Without this
#### opt_design/phys_opt pulled FIFO EMPTY logic and reset replicas across the IP boundaries, and the
#### result differed per run (board: compute stuck at the first GEMM, _ila6); with it the run completes (_ila7).
set dt_xdc $proj_path/$proj_name.srcs/constrs_1/new/dont_touch.xdc
file mkdir [file dirname $dt_xdc]
set f [open $dt_xdc w]
puts $f "set_property DONT_TOUCH true \[get_cells {vta_i/fetch_0 vta_i/load_0 vta_i/compute_0 vta_i/store_0 \
vta_i/load_queue vta_i/gemm_queue vta_i/store_queue vta_i/l2g_queue vta_i/g2l_queue vta_i/g2s_queue vta_i/s2g_queue}\]"
close $f
add_files -fileset constrs_1 $dt_xdc
set_property used_in_synthesis false [get_files $dt_xdc]

#### JO added (2026-11-14): the resets as 2-cycle paths (setup 2, hold 1) from their reset flops. The proc_sys_reset output
#### drives every HLS block's ap_rst_n (fanout 5,344 in fetch; DONT_TOUCH above keeps Vivado from replicating it across the
#### IP boundaries) and was the worst path of the 400 MHz _rq build (143 failing endpoints, -0.118 ns: reset -> fetch m_axi
#### rs_rdata CE). The resets change only while the EVTA is idle (the CPU starts it thousands of cycles after the release),
#### so a flop seeing the release one cycle later does not matter. Also the smartconnect's internal areset flops.
#### VTA_RESET_MC=0 leaves it out.
if {![info exists ::env(VTA_RESET_MC)] || $::env(VTA_RESET_MC) ne "0"} {
  set mc_xdc $proj_path/$proj_name.srcs/constrs_1/new/reset_multicycle.xdc
  set f [open $mc_xdc w]
  #### JO changed (2026-12-06): XDC has no 'if' (CRITICAL WARNING Designutils 20-1307: the whole line was dropped, so no build since
  #### 2026-11-14 had these multicycles); the cells inline in the two commands, was
  #puts $f {set rst_ffs [get_cells -quiet -hier -filter {IS_SEQUENTIAL && (NAME =~ vta_i/proc_sys_reset*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/axi_smc*/*areset_reg*)}]}
  #puts $f {if {[llength $rst_ffs]} { set_multicycle_path -setup 2 -from $rst_ffs; set_multicycle_path -hold 1 -from $rst_ffs }}
  puts $f "set_multicycle_path -setup 2 -from \[get_cells -quiet -hier -filter {IS_SEQUENTIAL && (NAME =~ vta_i/proc_sys_reset*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/axi_smc*/*areset_reg*)}\]"
  puts $f "set_multicycle_path -hold 1 -from \[get_cells -quiet -hier -filter {IS_SEQUENTIAL && (NAME =~ vta_i/proc_sys_reset*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/axi_smc*/*areset_reg*)}\]"
  close $f
  add_files -fileset constrs_1 $mc_xdc
  set_property used_in_synthesis false [get_files $mc_xdc]
  puts "reset multicycle: $mc_xdc"
}
#### JO added (2026-12-03, docs/evta_gemm_2clk.md §6): GEMM=2clk: the paths between the EVTA clock and the GEMM clock have two GEMM
#### clock cycles (gemm_2clk.v: the clk side is taken / changed only on pe edges; rtl/syn/ooc_gemm_2clk_sync.tcl), except the phase
#### sampler xs_ts -> ph1 (one cycle). The clocks are pll_clk's two outputs.
#### JO added (2026-12-05, docs/evta_gemm_2clk.md §10): GEMM=2clka: no multicycle (the clocks have any ratio); the only paths between
#### them are gemm_2clka's xa_* cells (gray pointers / counters, the two LUT RAM rings) and qrg_r, and the reset into xa_rn1: datapath
#### max delay of one GEMM clock period (the rings' round-trip budget in gemm_2clka.v assumes it), bus skew on the gray codes
if {$g2async} {
  set g2_xdc $proj_path/$proj_name.srcs/constrs_1/new/gemm_2clka.xdc
  set f [open $g2_xdc w]
  puts $f {set cs [get_clocks -of_objects [get_pins -hier -filter {NAME =~ vta_i/pll_clk/*/CLKOUT0 && REF_PIN_NAME == CLKOUT0}]]}
  puts $f {set cf [get_clocks -of_objects [get_pins -hier -filter {NAME =~ vta_i/pll_clk/*/CLKOUT1 && REF_PIN_NAME == CLKOUT1}]]}
  puts $f {set tf [get_property PERIOD $cf]}
  puts $f {set xa [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/* && (NAME =~ *xa_* || NAME =~ *qrg_r_reg*)}]}
  puts $f {set_max_delay -datapath_only $tf -from $xa -to $cf}
  puts $f {set_max_delay -datapath_only $tf -from $xa -to $cs}
  puts $f {set_max_delay -datapath_only $tf -from $cs -to [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/*xa_rn1_reg*}]}
  foreach {a b} {xa_qwg_reg xa_qwg1_reg qrg_r_reg xa_qrg1_reg xa_dg_reg xa_dg1_reg xa_lg_reg xa_lg1_reg xa_sg_reg xa_sg1_reg} {
    puts $f "set_bus_skew -from \[get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/*/${a}*}\] -to \[get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/*/${b}*}\] \$tf"
  }
  close $f
  add_files -fileset constrs_1 $g2_xdc
  set_property used_in_synthesis false [get_files $g2_xdc]
  puts "gemm_2clka constraints: $g2_xdc"
} elseif {$g2clk} {
  set g2_xdc $proj_path/$proj_name.srcs/constrs_1/new/gemm_2clk.xdc
  set f [open $g2_xdc w]
  puts $f {set cs [get_clocks -of_objects [get_pins -hier -filter {NAME =~ vta_i/pll_clk/*/CLKOUT0 && REF_PIN_NAME == CLKOUT0}]]}
  puts $f {set cf [get_clocks -of_objects [get_pins -hier -filter {NAME =~ vta_i/pll_clk/*/CLKOUT1 && REF_PIN_NAME == CLKOUT1}]]}
  puts $f {set_multicycle_path 2 -setup -end -from $cs -to $cf}
  puts $f {set_multicycle_path 1 -hold -end -from $cs -to $cf}
  puts $f {set_multicycle_path 2 -setup -start -from $cf -to $cs}
  puts $f {set_multicycle_path 1 -hold -start -from $cf -to $cs}
  puts $f {set_multicycle_path 1 -setup -end -from [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/*xs_ts_reg*}] -to [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/*ph1_reg*}]}
  puts $f {set_multicycle_path 0 -hold -end -from [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/*xs_ts_reg*}] -to [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/*ph1_reg*}]}
  #### JO added (2026-12-03): the handshake registers xs_dv / xs_lv / xs_sv / xs_irdy (clk_f, changed only on pe edges) reach clk_f cells
  #### again through the HLS ready / valid logic (xs_dv -> compute gemm_done TREADY -> dc: -0.196 ns as a 1-cycle path); those cells use
  #### them only with pe: 2 cycles
  puts $f {set xs [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/*/xs_dv_reg* || NAME =~ vta_i/gemm_sa_0/*/xs_lv_reg* || NAME =~ vta_i/gemm_sa_0/*/xs_sv_reg* || NAME =~ vta_i/gemm_sa_0/*/xs_irdy_reg*}]}
  puts $f {set_multicycle_path 2 -setup -from $xs -to $cf}
  puts $f {set_multicycle_path 1 -hold -from $xs -to $cf}
  close $f
  add_files -fileset constrs_1 $g2_xdc
  set_property used_in_synthesis false [get_files $g2_xdc]
  puts "gemm_2clk multicycle: $g2_xdc"
}
#### JO added (2026-10-23): fence for the lab ZCU102 (192.168.20.2), environment VTA_BRAM_FENCE (zcu102 only):
####   y219 (default): its PL has one defective configuration row (JTAG readback, hwtest/brambist/cfgdiff.py):
####          clock-region row 3, frame words 61/62 = tile row SLICE Y219 / RAMB36 Y43 / DSP Y86-87, 8 cells per
####          frame stuck at 0, so whatever is configured in that row (LUT, FF, routing, BRAM settings) may lose bits.
####          Keep the PL design (all but the PS) in a pblock below that row with CONTAIN_ROUTING and the MMCM out of
####          rows 3..6. Board 2026-10-24: wgt BRAMs at RAMB36 Y36..42, sramscan clean, all 35 bundles pass.
####   upper: the first workaround, PROHIBIT every BRAM from RAMB36 Y36 up (the "upper BRAMs return wrong data"
####          finding that the readback later traced to row Y219)
####   none:  no fence (other boards)
set bram_fence [expr {[info exists ::env(VTA_BRAM_FENCE)] ? $::env(VTA_BRAM_FENCE) : "y219"}]
if {$target eq "zcu102" && $bram_fence eq "y219"} {
  set pb_xdc $proj_path/$proj_name.srcs/constrs_1/new/fence_y219.xdc
  set f [open $pb_xdc w]
  puts $f {create_pblock pb_below_y219}
  puts $f {add_cells_to_pblock [get_pblocks pb_below_y219] [get_cells -filter {NAME !~ vta_i/processing_system && NAME !~ vta_i/pll_clk && NAME !~ vta_i/hp_pll} vta_i/*]}
  puts $f {resize_pblock [get_pblocks pb_below_y219] -add {SLICE_X0Y0:SLICE_X96Y218 RAMB36_X0Y0:RAMB36_X12Y42 RAMB18_X0Y0:RAMB18_X12Y85 DSP48E2_X0Y0:DSP48E2_X17Y85}}
  puts $f {set_property CONTAIN_ROUTING true [get_pblocks pb_below_y219]}
  puts $f {set_property PROHIBIT true [get_sites -regexp {MMCM_X\d+Y[3-6]}]}
  #### the placer still put a cascaded BRAM pair across the pblock edge (ramloop[5] Y42, ramloop[6] Y43): prohibit the row
  puts $f {set_property PROHIBIT true [get_sites -regexp {RAMB36_X\d+Y43|RAMB18_X\d+Y8[67]|DSP48E2_X\d+Y8[67]}]}
  #### JO added (2026-12-01, docs/evta_dma.md): VTA_FENCE_EDGE=1 -> no logic in the pblock's top row SLICE Y218: its
  #### interconnect cannot reach up (CONTAIN_ROUTING), the DMA=2 routes failed with 3-4 overlaps all at INT_X10-11Y218
  if {[info exists ::env(VTA_FENCE_EDGE)] && $::env(VTA_FENCE_EDGE) eq "1"} {
    puts $f {set_property PROHIBIT true [get_sites -regexp {SLICE_X\d+Y218}]}
    puts "fence: SLICE row Y218 prohibited"
  }
  close $f
  add_files -fileset constrs_1 $pb_xdc
  set_property used_in_synthesis false [get_files $pb_xdc]
} elseif {$target eq "zcu102" && $bram_fence eq "upper"} {
  set pb_xdc $proj_path/$proj_name.srcs/constrs_1/new/prohibit_upper_bram.xdc
  set f [open $pb_xdc w]
  puts $f {set_property PROHIBIT true [get_sites -regexp {RAMB36_X\d+Y(3[6-9]|[4-8]\d)}]}
  puts $f {set_property PROHIBIT true [get_sites -regexp {RAMB18_X\d+Y(7[2-9]|[89]\d|1[0-6]\d)}]}
  close $f
  add_files -fileset constrs_1 $pb_xdc
  set_property used_in_synthesis false [get_files $pb_xdc]
} elseif {$target eq "zcu102" && $bram_fence ne "none"} {
  puts "VTA_BRAM_FENCE must be y219, upper or none"
  return 1
}
#### JO added (2026-10-28, systolic D8): Makefile IMPL_STRATEGY -> implementation strategy (default: the run's default)
if {[info exists ::env(VTA_IMPL_STRATEGY)] && $::env(VTA_IMPL_STRATEGY) ne ""} {
  set_property strategy $::env(VTA_IMPL_STRATEGY) [get_runs impl_1]
  puts "impl strategy $::env(VTA_IMPL_STRATEGY)"
}
#### JO added (2026-12-04, docs/evta_gemm_2clk.md §9.2): VTA_INCR_DCP=<routed dcp of an earlier build> -> incremental place / route:
#### cells and nets with the same names keep that build's placement and routing (the 580 MHz GEMM of the _w2 290 MHz build)
if {[info exists ::env(VTA_INCR_DCP)] && $::env(VTA_INCR_DCP) ne ""} {
  set_property incremental_checkpoint $::env(VTA_INCR_DCP) [get_runs impl_1]
  if {[info exists ::env(VTA_INCR_DIRECTIVE)] && $::env(VTA_INCR_DIRECTIVE) ne ""} {
    set_property incremental_checkpoint.directive $::env(VTA_INCR_DIRECTIVE) [get_runs impl_1]
  }
  puts "incremental from $::env(VTA_INCR_DCP)"
}
#### JO added (2026-12-15): VTA_IMPL_TO_STEP=opt_design -> stop after that step (vta.runs/impl_1/vta_wrapper_opt.dcp for
#### scripts/incr_impl.tcl / impl_var.tcl; no bitstream, so make bin ends with an error)
set to_step [expr {[info exists ::env(VTA_IMPL_TO_STEP)] && $::env(VTA_IMPL_TO_STEP) ne "" ? $::env(VTA_IMPL_TO_STEP) : "write_bitstream"}]
launch_runs impl_1 -to_step $to_step -jobs $num_threads
wait_on_run impl_1

# Export hardware description file and bitstream files to export/ dir
#### JO changed: export/<export name>.bit (the Makefile's target, was vta.bit) plus .hwh, .xsa and
#### utilization / timing reports (check WNS >= 0 in <export name>.timing.rpt before using the bitstream)
if {[file exist $proj_path/$proj_name.runs/impl_1/${proj_name}_wrapper.bit]} {
  file mkdir $proj_path/export
  file copy -force $proj_path/$proj_name.runs/impl_1/${proj_name}_wrapper.bit \
    $proj_path/export/$export_name.bit
  open_run impl_1
  report_utilization -file $proj_path/export/$export_name.utilization.rpt
  report_timing_summary -file $proj_path/export/$export_name.timing.rpt
  write_hw_platform -fixed -include_bit -force -file $proj_path/export/$export_name.xsa
  foreach hwh [glob -nocomplain $proj_path/$proj_name.srcs/sources_1/bd/$proj_name/hw_handoff/$proj_name.hwh] {
    file copy -force $hwh $proj_path/export/$export_name.hwh
  }
  puts "bitstream: [file normalize $proj_path/export/$export_name.bit]"
} else {
  puts "ERROR: no bitstream (see $proj_name.runs/impl_1/runme.log)"
  exit 1
}

exit
