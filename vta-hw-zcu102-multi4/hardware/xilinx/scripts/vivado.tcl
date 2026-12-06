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


#### JO rewritten for the ZCU102 multi-EVTA bitstream (one HLS IP set, NUM_EVTA copies), from the
#### vta-hw-zcu102-single vivado.tcl and vtabundles_xcmpl/evta_hw/vivado.tcl. EVTA i:
####   - control registers at FETCH/LOAD/COMPUTE/STORE_BASE_ADDR + i * 0x10000 (vtalib VTA_*_ADDR_<i>)
####   - its 5 AXI masters -> smc_<i> -> S_AXI_HP<i>_FPD (= S_AXI_GP<2+i>), 128 bit, non-coherent
####   - with <profile> = 1: AXI perf monitor apm_<i> at 0xA0050000 + i * 0x10000 (profile mode,
####     slot 0 = smc_<i> -> HP<i>, slot 1 = load_<i> data port, slot 2 = store_<i> data port)
#### usage (in the Vivado build dir):
####   vivado -mode batch -source vivado.tcl -tclargs <hls ip dir> <config.tcl> <num evta> [export name] [jobs] [profile]

# Check if script is running in correct Vivado version.
set scripts_vivado_version 2020.1
set current_vivado_version [version -short]

if { [string first $scripts_vivado_version $current_vivado_version] == -1 } {
   puts ""
   catch {common::send_msg_id "BD_TCL-109" "ERROR" "This script was generated using Vivado \
    <$scripts_vivado_version> and is being run in <$current_vivado_version> of Vivado."}
   return 1
}

if { [llength $argv] >= 3 && [llength $argv] <= 6 } {
  set ip_path     [lindex $argv 0]
  set vta_config  [lindex $argv 1]
  set num_evta    [lindex $argv 2]
  set export_name [expr {[llength $argv] > 3 ? [lindex $argv 3] : "vta"}]
  set num_threads [expr {[llength $argv] > 4 ? [lindex $argv 4] : 8}]
  set profile     [expr {[llength $argv] > 5 ? [lindex $argv 5] : 0}]
} else {
  puts "Arg list incomplete: <path to ip dir> <path to vta_config.tcl> <num evta> \[export name\] \[jobs\] \[profile\]"
  return 1
}
if { $num_evta < 1 || $num_evta > 4 } {
  puts "num evta must be 1-4 (one PS HP port each)"
  return 1
}

# Source vta config variables
source $vta_config
#### JO added (2026-10-27): Makefile FREQ=<MHz> overrides the PLL frequency (FPGA_FREQ is a const)
set pll_freq $FPGA_FREQ
if {[info exists ::env(VTA_FREQ)] && $::env(VTA_FREQ) ne ""} {
  set pll_freq $::env(VTA_FREQ)
}
puts "PLL $pll_freq MHz"
#### JO added (2026-10-27): PS8 S_AXI_HP* allow at most 333 MHz (SAXIGP*CLK min period 3.000 ns, the pulse width
#### check of report_timing_summary; 360/380 builds had WNS >= 0 but WPWS < 0). Above that hpslice<i>, the HP ports
#### and the master side of smc_<i> get their own clock (hp_pll, VTA_HP_FREQ, default 333); smc_<i> crosses.
set hp_freq [expr {[info exists ::env(VTA_HP_FREQ)] && $::env(VTA_HP_FREQ) ne "" ? $::env(VTA_HP_FREQ) : 333}]
set hp_split [expr {$pll_freq > $hp_freq}]
#### JO added (2026-11-22): command queue register slices above 380 MHz (see the queues below)
set queue_rs [expr {$pll_freq > 380}]
if {[info exists ::env(VTA_QUEUE_RS)] && $::env(VTA_QUEUE_RS) ne ""} { set queue_rs [expr {$::env(VTA_QUEUE_RS) eq "1"}] }
if {$queue_rs} { puts "command queue register slices" }
#### JO added (2026-11-22): VTA_DATA_IC=1 -> AXI Interconnect instead of SmartConnect for the data masters (smc_<i>, below)
set data_ic [expr {[info exists ::env(VTA_DATA_IC)] && $::env(VTA_DATA_IC) eq "1"}]
if {$data_ic} { puts "data masters through axi_interconnect" }
#### JO added (2026-11-23): VTA_DATA_XBAR=1 -> smc_<i> is a hierarchy of an axi_crossbar (SAMD, 128 bit) with read-only width
#### converters for fetch (256 -> 128) and compute uop (64 -> 128) and one axi_clock_converter before M00 (HP clock), instead of
#### the SmartConnect (10.2k LUT per EVTA): multi4 alux3 _ni routed with congestion level 6 at 89 % LUT (docs/evta_multi4_alux3.md)
set data_xbar [expr {[info exists ::env(VTA_DATA_XBAR)] && $::env(VTA_DATA_XBAR) eq "1"}]
if {$data_xbar} { puts "data masters through axi_crossbar + width / clock converters" }
set hp_clk  [expr {$hp_split ? "hp_clk" : "evta_clk"}]
set hp_rstn [expr {$hp_split ? "hp_rstn" : "evta_rstn"}]
if {$hp_split} { puts "HP ports on their own clock, $hp_freq MHz" }
#### JO added (2026-10-28, systolic Phase D): SYSTOLIC=1 (env VTA_SYSTOLIC) -> each EVTA's GEMM in its own gemm_sa (RTL in
#### $::env(VTA_SA_RTL) = vta-hw-zcu102-systolic/hardware/xilinx/rtl), acc_mem_<i> a BD BRAM, see vta-hw-zcu102-systolic vivado.tcl
set systolic [expr {[info exists ::env(VTA_SYSTOLIC)] && $::env(VTA_SYSTOLIC) eq "1"}]
puts "systolic GEMM (gemm_sa) $systolic"
#### JO added (2026-12-01, docs/evta_dma.md): RTL load / store modules (Makefile DMA=1 / 2), VTA_DMA_MAXOUT bursts in flight
set rtl_load [expr {[info exists ::env(VTA_RTL_LOAD)] && $::env(VTA_RTL_LOAD) eq "1"}]
set rtl_store [expr {[info exists ::env(VTA_RTL_STORE)] && $::env(VTA_RTL_STORE) eq "1"}]
set dma_maxout [expr {[info exists ::env(VTA_DMA_MAXOUT)] && $::env(VTA_DMA_MAXOUT) ne "" ? $::env(VTA_DMA_MAXOUT) : 16}]
puts "RTL load $rtl_load, RTL store $rtl_store, bursts in flight $dma_maxout"
#### JO added (2026-12-03, as vta-hw-zcu102-systolic): Makefile GEMM=p2c2 (env VTA_SA_MX) -> gemm_sa_mx_bd per EVTA (inp / acc / out
#### inside it as banks; the RTL load / store write / read them through ld_inp / st_out)
set sa_mx [expr {[info exists ::env(VTA_SA_MX)] && $::env(VTA_SA_MX) eq "1"}]
puts "GEMM gemm_sa_mx (p2c2) $sa_mx"
if {$sa_mx && !($rtl_load && $rtl_store)} { puts "ERROR: GEMM=p2c2 needs DMA=2"; exit 1 }
#### JO added (2026-12-03, as vta-hw-zcu102-systolic, docs/evta_gemm_2clk.md §8): Makefile GEMM=2clk -> gemm_2clk_bd per EVTA on clk_out2 of
#### pll_clk (2 x the EVTA clock), acc / out A / inp, wgt B on that clock, the two-clock BRAMs not synchronous, gemm_2clk.xdc multicycles
set g2clk [expr {[info exists ::env(VTA_GEMM_2CLK)] && $::env(VTA_GEMM_2CLK) eq "1"}]
puts "GEMM on its own clock (gemm_2clk) $g2clk"
if {$g2clk && $sa_mx} { puts "ERROR: GEMM=2clk is for gemm_sa (not p2c2)"; exit 1 }
#### JO added (2026-12-06, as vta-hw-zcu102-systolic, docs/evta_gemm_2clk.md §10.6): Makefile GEMM=2clka -> VTA_GEMM_ASYNC=1: gemm_2clka per
#### EVTA (acc / out through a bridge), the GEMM clock at VTA_GFREQ MHz (clk_out2 of pll_clk, any ratio), HLS acc read latency VTA_ACC_LAT
set g2async [expr {$g2clk && [info exists ::env(VTA_GEMM_ASYNC)] && $::env(VTA_GEMM_ASYNC) eq "1"}]
if {$g2async} {
  set gfreq $::env(VTA_GFREQ)
  set acclat $::env(VTA_ACC_LAT)
  puts "gemm_2clka: GEMM clock $gfreq MHz, HLS acc latency $acclat"
  #### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.7): Makefile G2ABN=1 -> the narrow acc B request field (gemm_2clka BN)
  set g2abn [expr {[info exists ::env(VTA_G2A_BN)] && $::env(VTA_G2A_BN) eq "1" ? 1 : 0}]
  puts "gemm_2clka: BN $g2abn"
}
if { $TARGET ne "zcu102" } {
  puts "this script supports TARGET zcu102 only"
  return 1
}

set evta_addr_stride 0x10000
set apm_base_addr    0xA0050000

# Paths to IP library of VTA modules
set proj_name vta
set design_name $proj_name
set proj_path "."
set ip_lib "ip_lib"

# Create custom project
create_project -force $proj_name $proj_path -part $FPGA_DEVICE

# Apply board preset if exists
if {$FPGA_BOARD != "None" && $FPGA_BOARD_REV != "None"} {
  set_property board_part $FPGA_BOARD:$FPGA_BOARD_REV [current_project]
}

# Update IP repository with generated IP
file mkdir $ip_lib
set_property ip_repo_paths $ip_lib [current_project]
update_ip_catalog
foreach stage {fetch load compute store} {
  update_ip_catalog -add_ip "$ip_path/vta_$stage/soln/impl/ip/xilinx_com_hls_${stage}_1_0.zip" -repo_path $ip_lib
}
#### JO added (systolic Phase D): RTL sources of gemm_sa_bd (from vta-hw-zcu102-systolic, Makefile VTA_SA_RTL)
if {$systolic} {
  set rtl_dir $::env(VTA_SA_RTL)
  add_files -norecurse [list $rtl_dir/sa_pe.v $rtl_dir/sa_array.v $rtl_dir/sa_ctrl.v $rtl_dir/sa_rmw.v $rtl_dir/sa_dw.v $rtl_dir/gemm_sa.v $rtl_dir/gemm_sa_bd.v]
  #### JO added (2026-12-01, docs/evta_dma.md): Makefile DMA=1 / 2 -> RTL load / load + store of every EVTA
  if {$::rtl_load} { add_files -norecurse [list $rtl_dir/load_dma.v $rtl_dir/load_dma_bd.v] }
  if {$::rtl_store} { add_files -norecurse [list $rtl_dir/store_dma.v $rtl_dir/store_dma_bd.v] }
  #if {$::g2clk} { add_files -norecurse [list $rtl_dir/sa_uexp.v $rtl_dir/gemm_2clk.v $rtl_dir/gemm_2clk_bd.v] }
  if {$::g2clk} { add_files -norecurse [list $rtl_dir/sa_uexp.v $rtl_dir/gemm_2clk.v $rtl_dir/gemm_2clka.v $rtl_dir/gemm_2clk_bd.v] }
  if {$::sa_mx} { add_files -norecurse [list $rtl_dir/sa_pe_px.v $rtl_dir/sa_array_px.v $rtl_dir/sa_ctrl_px.v $rtl_dir/gemm_sa_mx.v \
                                             $rtl_dir/sa_mem_mx.v $rtl_dir/gemm_sa_mx_bd.v] }
  update_compile_order -fileset sources_1
}

##################################################################
# CONFIGURE BLOCK DIAGRAM DESIGN
##################################################################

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
#### JO changed (systolic Phase D): optional output registers (read latency 2) on port B / A
#proc init_bram_property {bram width depth} {
proc init_bram_property {bram width depth {regb false} {rega false}} {
  set_property -dict [ list \
    CONFIG.use_bram_block {Stand_Alone} \
    CONFIG.Assume_Synchronous_Clk {true} \
    CONFIG.Byte_Size {8} \
    CONFIG.Enable_32bit_Address {true} \
    CONFIG.Enable_B {Use_ENB_Pin} \
    CONFIG.Memory_Type {True_Dual_Port_RAM} \
    CONFIG.Read_Width_A $width \
    CONFIG.Read_Width_B $width \
    CONFIG.Register_PortA_Output_of_Memory_Primitives $rega \
    CONFIG.Register_PortB_Output_of_Memory_Primitives $regb \
    CONFIG.Use_Byte_Write_Enable {true} \
    CONFIG.Use_RSTA_Pin {true} \
    CONFIG.Use_RSTB_Pin {true} \
    CONFIG.Write_Depth_A $depth \
    CONFIG.Write_Width_A $width \
    CONFIG.Write_Width_B $width \
  ] $bram
}

# ---- shared: PS, clock, reset, control crossbar
set processing_system [ create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e:3.3 processing_system ]
apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {apply_board_preset "1" }  [get_bd_cells processing_system]
set ps_cfg [ list \
  CONFIG.PSU__FPGA_PL0_ENABLE {1} \
  CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ {100} \
  CONFIG.PSU__USE__M_AXI_GP0 {1} \
  CONFIG.PSU__USE__M_AXI_GP1 {0} \
  CONFIG.PSU__USE__M_AXI_GP2 {0} \
  CONFIG.PSU__USE__S_AXI_GP0 {0} ]
#### JO added (2026-12-03, docs/evta_fusion_gemm_design.md §12): VTA_HP_MAP=<hp of EVTA 0>,<hp of EVTA 1>,... (default i): the PS
#### HP port of each EVTA. HP1 and HP2 share DDR controller port 4 (docs/evta_dma.md §8), so 3 EVTAs take 0,1,3 (DDR ports 3, 4, 5)
proc hp_of {i} {
  if {[info exists ::env(VTA_HP_MAP)] && $::env(VTA_HP_MAP) ne ""} { return [lindex [split $::env(VTA_HP_MAP) ,] $i] }
  return $i
}
for {set i 0} {$i < $num_evta} {incr i} {
  # S_AXI_GP2..5 = S_AXI_HP0..3_FPD
  #lappend ps_cfg CONFIG.PSU__USE__S_AXI_GP[expr {2 + $i}] {1} CONFIG.PSU__SAXIGP[expr {2 + $i}]__DATA_WIDTH {128}
  set h [hp_of $i]
  lappend ps_cfg CONFIG.PSU__USE__S_AXI_GP[expr {2 + $h}] {1} CONFIG.PSU__SAXIGP[expr {2 + $h}]__DATA_WIDTH {128}
  puts "EVTA $i -> S_AXI_HP${h}_FPD"
}
set_property -dict $ps_cfg $processing_system

set proc_sys_reset [ create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:5.0 proc_sys_reset ]
# keep the design in reset until the PLL locks
set pll_clk [ create_bd_cell -type ip -vlnv xilinx.com:ip:clk_wiz:6.0 pll_clk ]
set_property -dict [ list \
  CONFIG.CLKOUT1_REQUESTED_OUT_FREQ $pll_freq \
  CONFIG.USE_RESET {false} \
] $pll_clk
#### JO added (2026-12-03): GEMM=2clk -> clk_out2 = 2 x clk_out1 (the GEMM clock of every EVTA)
#### JO changed (2026-12-06): GEMM=2clka -> clk_out2 at GFREQ
if {$g2clk} {
  set g_freq [expr {$g2async ? $gfreq : 2 * $pll_freq}]
  set_property -dict [ list CONFIG.CLKOUT2_USED {true} CONFIG.CLKOUT2_REQUESTED_OUT_FREQ $g_freq ] $pll_clk
  puts "GEMM clock $g_freq MHz"
}
#### JO changed (2026-10-24, from vta-hw-zcu102-single): no MMCM reset (was CONFIG.RESET_PORT resetn / RESET_TYPE
#### ACTIVE_LOW on pl_resetn0): a pl_resetn0 pulse stopped the EVTA clock, so proc_sys_reset never reset the HLS
#### blocks and FIFOs (single, ILA _ila2/_ila3).

# control crossbar: 4 register slaves per EVTA (+1 perf monitor per EVTA with profile)
set n_ctrl [expr {($profile ? 5 : 4) * $num_evta}]
set axi_xbar [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_interconnect:2.1 axi_xbar ]
set_property -dict [ list CONFIG.NUM_MI $n_ctrl CONFIG.NUM_SI {1} ] $axi_xbar

#### JO changed (2026-10-28, systolic D8): with SYSTOLIC=1 above 333 MHz the 128 -> 32 bit downsizing of the register port is done
#### by reg_dwc on the PS clock before axi_xbar (inside axi_xbar it sits on the EVTA clock: worst path at 400 MHz in the single)
if {$systolic && $hp_split} {
  set reg_dwc [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_dwidth_converter:2.1 reg_dwc ]
  set_property -dict [ list CONFIG.SI_DATA_WIDTH {128} CONFIG.MI_DATA_WIDTH {32} ] $reg_dwc
  connect_bd_intf_net -intf_net processing_system_m_axi [get_bd_intf_pins processing_system/M_AXI_HPM0_FPD] \
    [get_bd_intf_pins reg_dwc/S_AXI]
  connect_bd_intf_net -intf_net reg_dwc_m_axi [get_bd_intf_pins reg_dwc/M_AXI] [get_bd_intf_pins axi_xbar/S00_AXI]
} else {
connect_bd_intf_net -intf_net processing_system_m_axi [get_bd_intf_pins axi_xbar/S00_AXI] \
  [get_bd_intf_pins processing_system/M_AXI_HPM0_FPD]
}
connect_bd_net -net processing_system_reset [get_bd_pins processing_system/pl_resetn0] \
  [get_bd_pins proc_sys_reset/ext_reset_in]
connect_bd_net -net ps_clk_net [get_bd_pins processing_system/pl_clk0] [get_bd_pins pll_clk/clk_in1]
connect_bd_net -net pll_clk_locked [get_bd_pins pll_clk/locked] [get_bd_pins proc_sys_reset/dcm_locked]
connect_bd_net -net evta_clk [get_bd_pins pll_clk/clk_out1] [get_bd_pins proc_sys_reset/slowest_sync_clk] \
  [get_bd_pins axi_xbar/ACLK]
connect_bd_net -net evta_ic_rstn [get_bd_pins proc_sys_reset/interconnect_aresetn] [get_bd_pins axi_xbar/ARESETN]
connect_bd_net -net evta_rstn [get_bd_pins proc_sys_reset/peripheral_aresetn]
#### JO added (2026-10-27): HP clock domain (hp_split above); hpslice_rst goes below row Y219 with hpslice<i>
if {$hp_split} {
  set hp_pll [ create_bd_cell -type ip -vlnv xilinx.com:ip:clk_wiz:6.0 hp_pll ]
  set_property -dict [ list CONFIG.CLKOUT1_REQUESTED_OUT_FREQ $hp_freq CONFIG.USE_RESET {false} ] $hp_pll
  create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:5.0 hpslice_rst
  connect_bd_net -net ps_clk_net [get_bd_pins hp_pll/clk_in1]
  connect_bd_net -net hp_clk [get_bd_pins hp_pll/clk_out1] [get_bd_pins hpslice_rst/slowest_sync_clk]
  connect_bd_net -net hp_pll_locked [get_bd_pins hp_pll/locked] [get_bd_pins hpslice_rst/dcm_locked]
  connect_bd_net -net processing_system_reset [get_bd_pins hpslice_rst/ext_reset_in]
  connect_bd_net -net hp_rstn [get_bd_pins hpslice_rst/peripheral_aresetn]
}
# the PS register port (M_AXI_HPM0) and the crossbar's slave side run on pl_clk0 (100 MHz): at 333 MHz the
# paths into PS8 MAXIGP0* miss timing (single EVTA: -0.039 ns); the crossbar inserts the clock converter
set proc_sys_reset_ps [ create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:5.0 proc_sys_reset_ps ]
connect_bd_net -net ps_clk_net [get_bd_pins proc_sys_reset_ps/slowest_sync_clk] \
  [get_bd_pins axi_xbar/S00_ACLK] [get_bd_pins processing_system/maxihpm0_fpd_aclk]
connect_bd_net -net processing_system_reset [get_bd_pins proc_sys_reset_ps/ext_reset_in]
connect_bd_net -net ps_rstn_100 [get_bd_pins proc_sys_reset_ps/peripheral_aresetn] [get_bd_pins axi_xbar/S00_ARESETN]
if {$systolic && $hp_split} {
  connect_bd_net -net ps_clk_net [get_bd_pins reg_dwc/s_axi_aclk]
  connect_bd_net -net ps_rstn_100 [get_bd_pins reg_dwc/s_axi_aresetn]
}

# control crossbar master port k -> slave pin s (and its clock / reset)
proc connect_ctrl {k s} {
  set m [format "M%02d" $k]
  connect_bd_intf_net [get_bd_intf_pins axi_xbar/${m}_AXI] [get_bd_intf_pins $s]
  connect_bd_net -net evta_clk [get_bd_pins axi_xbar/${m}_ACLK]
  connect_bd_net -net evta_rstn [get_bd_pins axi_xbar/${m}_ARESETN]
}

# ---- one EVTA core: instance suffix i, crossbar ports 4i..4i+3, PS HP port i
proc add_evta {i} {
  global AXI_CACHE_BITS AXI_PROT_BITS INSN_BYTES INP_MEM_BANKS INP_MEM_WIDTH INP_MEM_DEPTH \
         WGT_MEM_BANKS WGT_MEM_WIDTH WGT_MEM_DEPTH OUT_MEM_BANKS OUT_MEM_WIDTH OUT_MEM_DEPTH \
         IP_REG_MAP_RANGE FETCH_BASE_ADDR LOAD_BASE_ADDR COMPUTE_BASE_ADDR STORE_BASE_ADDR evta_addr_stride \
         hp_split hp_clk hp_rstn systolic
  set c $AXI_CACHE_BITS
  set p $AXI_PROT_BITS
  set fetch   [ create_bd_cell -type ip -vlnv xilinx.com:hls:fetch:1.0 fetch_$i ]
  set_property -dict [ list CONFIG.C_M_AXI_INS_PORT_CACHE_VALUE $c CONFIG.C_M_AXI_INS_PORT_PROT_VALUE $p ] $fetch
  #### JO changed (2026-12-01, docs/evta_dma.md): the RTL load / store (same interface names as the HLS IPs)
  if {$::rtl_load} {
    set load [ create_bd_cell -type module -reference load_dma_bd load_$i ]
    set_property -dict [ list CONFIG.AXI_CACHE [expr 0b$c] CONFIG.AXI_PROT [expr 0b$p] CONFIG.MAX_OUT $::dma_maxout ] $load
  } else {
  set load    [ create_bd_cell -type ip -vlnv xilinx.com:hls:load:1.0 load_$i ]
  set_property -dict [ list CONFIG.C_M_AXI_DATA_PORT_CACHE_VALUE $c CONFIG.C_M_AXI_DATA_PORT_PROT_VALUE $p ] $load
  }
  set compute [ create_bd_cell -type ip -vlnv xilinx.com:hls:compute:1.0 compute_$i ]
  set_property -dict [ list CONFIG.C_M_AXI_DATA_PORT_CACHE_VALUE $c CONFIG.C_M_AXI_DATA_PORT_PROT_VALUE $p \
                            CONFIG.C_M_AXI_UOP_PORT_CACHE_VALUE $c CONFIG.C_M_AXI_UOP_PORT_PROT_VALUE $p ] $compute
  if {$::rtl_store} {
    set store [ create_bd_cell -type module -reference store_dma_bd store_$i ]
    set_property -dict [ list CONFIG.AXI_CACHE [expr 0b$c] CONFIG.AXI_PROT [expr 0b$p] CONFIG.MAX_OUT $::dma_maxout ] $store
  } else {
  set store   [ create_bd_cell -type ip -vlnv xilinx.com:hls:store:1.0 store_$i ]
  set_property -dict [ list CONFIG.C_M_AXI_DATA_PORT_CACHE_VALUE $c CONFIG.C_M_AXI_DATA_PORT_PROT_VALUE $p ] $store
  }
  #### JO added (2026-10-28, systolic Phase D): gemm_sa_<i> and acc_mem_<i> (both in pb_evta_<i> by their names)
  if {$systolic} {
    set sa_dw [expr {int(round(log($OUT_MEM_DEPTH) / log(2)))}]
    set sa_sw [expr {int(round(log($INP_MEM_DEPTH) / log(2)))}]
    set sa_ww [expr {int(round(log($WGT_MEM_DEPTH) / log(2)))}]
    if {$::g2clk} {
    #### JO added (2026-12-03): gemm_2clk_bd as vta-hw-zcu102-systolic vivado.tcl (the instruction in whole bytes, uop_ext port)
    set sa_dwu [expr {[info exists ::env(VTA_DWU)] && $::env(VTA_DWU) eq "1" ? 1 : 0}]
    if {$i == 0} { puts "gemm_2clk depthwise window unit (DWU) $sa_dwu" }
    set sa_iw [expr {2 * 13 + 1 + 2 * 14 + 2 * ($sa_dw + $sa_sw + $sa_ww) + 29}]
    set sa [ create_bd_cell -type module -reference gemm_2clk_bd gemm_sa_$i ]
    set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww CONFIG.DWU $sa_dwu \
      CONFIG.UB [expr {(($sa_iw + 7) / 8) * 8}] ] $sa
    #### JO added (2026-12-06): GEMM=2clka -> the bridge (gemm_2clka) inside gemm_2clk_bd, HLS acc latency LH
    #if {$::g2async} { set_property -dict [ list CONFIG.ASYNC 1 CONFIG.LH $::acclat ] $sa }
    if {$::g2async} { set_property -dict [ list CONFIG.ASYNC 1 CONFIG.LH $::acclat CONFIG.BN $::g2abn ] $sa }
    set acc [ create_bd_cell -type ip -vlnv xilinx.com:ip:blk_mem_gen:8.4 acc_mem_$i ]
    init_bram_property $acc 512 $OUT_MEM_DEPTH true true
    connect_bd_intf_net [get_bd_intf_pins gemm_sa_$i/mem_acc_a] [get_bd_intf_pins acc_mem_$i/BRAM_PORTA]
    connect_bd_intf_net [get_bd_intf_pins gemm_sa_$i/mem_acc_b] [get_bd_intf_pins acc_mem_$i/BRAM_PORTB]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/acc_mem_V_PORTA] [get_bd_intf_pins gemm_sa_$i/hls_acc_a]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/acc_mem_V_PORTB] [get_bd_intf_pins gemm_sa_$i/hls_acc_b]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/uop_ext_V_PORTA] [get_bd_intf_pins gemm_sa_$i/hls_uop]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/gemm_uop_V_V] [get_bd_intf_pins gemm_sa_$i/s_uop]
    connect_bd_intf_net [get_bd_intf_pins gemm_sa_$i/m_done] [get_bd_intf_pins compute_$i/gemm_done_V]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/g2l_dep_queue_V] [get_bd_intf_pins gemm_sa_$i/s_g2l]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/g2s_dep_queue_V] [get_bd_intf_pins gemm_sa_$i/s_g2s]
    } elseif {$::sa_mx} {
    #### JO added (2026-12-03): gemm_sa_mx_bd as vta-hw-zcu102-systolic vivado.tcl (uop = VTA_SA_UOP_B + 34 + DW + WW bits)
    set sa_dwu [expr {[info exists ::env(VTA_DWU)] && $::env(VTA_DWU) eq "1" ? 1 : 0}]
    if {$i == 0} { puts "gemm_sa_mx depthwise window unit (DWU) $sa_dwu" }
    set sa [ create_bd_cell -type module -reference gemm_sa_mx_bd gemm_sa_$i ]
    set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww CONFIG.CA 2 CONFIG.LS 2 CONFIG.DWU $sa_dwu \
      CONFIG.UB [expr {(($sa_dw + $sa_sw + $sa_ww + 34 + $sa_dw + $sa_ww + 7) / 8) * 8}] ] $sa
    connect_bd_intf_net [get_bd_intf_pins compute_$i/acc_mem_V_PORTA] [get_bd_intf_pins gemm_sa_$i/hls_acc_a]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/acc_mem_V_PORTB] [get_bd_intf_pins gemm_sa_$i/hls_acc_b]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/out_mem_V_PORTA] [get_bd_intf_pins gemm_sa_$i/hls_out]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/gemm_uop_V_V] [get_bd_intf_pins gemm_sa_$i/s_uop]
    connect_bd_intf_net [get_bd_intf_pins gemm_sa_$i/m_done] [get_bd_intf_pins compute_$i/gemm_done_V]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/g2l_dep_queue_V] [get_bd_intf_pins gemm_sa_$i/s_g2l]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/g2s_dep_queue_V] [get_bd_intf_pins gemm_sa_$i/s_g2s]
    connect_bd_intf_net [get_bd_intf_pins load_$i/inp_mem_V_PORTA] [get_bd_intf_pins gemm_sa_$i/ld_inp]
    connect_bd_intf_net [get_bd_intf_pins store_$i/out_mem_V_PORTA] [get_bd_intf_pins gemm_sa_$i/st_out]
    set_property CONFIG.RD_LAT 2 $store
    } else {
    set sa [ create_bd_cell -type module -reference gemm_sa_bd gemm_sa_$i ]
    #### JO changed (2026-11-04, bias reset): uop + 1 bit (bias), was
    #set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww \
    #  CONFIG.UB [expr {(($sa_dw + $sa_sw + $sa_ww + 5 + 7) / 8) * 8}] ] $sa
    #### JO changed (2026-11-04, requantize): + 24 bits (rq), was + 6
    #### JO changed (2026-11-25, docs/evta_dw_unit.md): Makefile DWU=1 (env VTA_DWU) -> gemm_sa DWU, uop + 2 bits (dw, emit)
    #set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww \
    #  CONFIG.UB [expr {(($sa_dw + $sa_sw + $sa_ww + 30 + 7) / 8) * 8}] ] $sa
    set sa_dwu [expr {[info exists ::env(VTA_DWU)] && $::env(VTA_DWU) eq "1" ? 1 : 0}]
    if {$i == 0} { puts "gemm_sa depthwise window unit (DWU) $sa_dwu" }
    set_property -dict [ list CONFIG.DW $sa_dw CONFIG.SW $sa_sw CONFIG.WW $sa_ww CONFIG.DWU $sa_dwu \
      CONFIG.UB [expr {(($sa_dw + $sa_sw + $sa_ww + 30 + 2 * $sa_dwu + 7) / 8) * 8}] ] $sa
    set acc [ create_bd_cell -type ip -vlnv xilinx.com:ip:blk_mem_gen:8.4 acc_mem_$i ]
    init_bram_property $acc 512 $OUT_MEM_DEPTH true true
    connect_bd_intf_net [get_bd_intf_pins gemm_sa_$i/mem_acc_a] [get_bd_intf_pins acc_mem_$i/BRAM_PORTA]
    connect_bd_intf_net [get_bd_intf_pins gemm_sa_$i/mem_acc_b] [get_bd_intf_pins acc_mem_$i/BRAM_PORTB]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/acc_mem_V_PORTA] [get_bd_intf_pins gemm_sa_$i/hls_acc_a]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/acc_mem_V_PORTB] [get_bd_intf_pins gemm_sa_$i/hls_acc_b]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/gemm_uop_V_V] [get_bd_intf_pins gemm_sa_$i/s_uop]
    connect_bd_intf_net [get_bd_intf_pins gemm_sa_$i/m_done] [get_bd_intf_pins compute_$i/gemm_done_V]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/g2l_dep_queue_V] [get_bd_intf_pins gemm_sa_$i/s_g2l]
    connect_bd_intf_net [get_bd_intf_pins compute_$i/g2s_dep_queue_V] [get_bd_intf_pins gemm_sa_$i/s_g2s]
    }
  }

  # command queues carry whole instructions (INSN_BYTES, 32 B for the 256-bit EVTA ISA); dependence queues 1 B
  foreach q {load_queue gemm_queue store_queue} {
    init_fifo_property [ create_bd_cell -type ip -vlnv xilinx.com:ip:fifo_generator:13.2 ${q}_$i ] $INSN_BYTES 512
  }
  foreach q {l2g_queue g2l_queue g2s_queue s2g_queue} {
    init_fifo_property [ create_bd_cell -type ip -vlnv xilinx.com:ip:fifo_generator:13.2 ${q}_$i ] 1 1024
  }
  #### JO changed (systolic Phase D): with gemm_sa the g2l / g2s queues are fed by gemm_sa_<i> (its tokens + compute's)
  set g2l_src [expr {$systolic ? "gemm_sa_$i/m_g2l" : "compute_$i/g2l_dep_queue_V"}]
  set g2s_src [expr {$systolic ? "gemm_sa_$i/m_g2s" : "compute_$i/g2s_dep_queue_V"}]
  foreach {q src_pin dst_pin} [list \
      load_queue  fetch_$i/load_queue_V_V      load_$i/load_queue_V_V \
      gemm_queue  fetch_$i/gemm_queue_V_V      compute_$i/gemm_queue_V_V \
      store_queue fetch_$i/store_queue_V_V     store_$i/store_queue_V_V \
      l2g_queue   load_$i/l2g_dep_queue_V      compute_$i/l2g_dep_queue_V \
      g2l_queue   $g2l_src                     load_$i/g2l_dep_queue_V \
      g2s_queue   $g2s_src                     store_$i/g2s_dep_queue_V \
      s2g_queue   store_$i/s2g_dep_queue_V     compute_$i/s2g_dep_queue_V ] {
    connect_bd_intf_net [get_bd_intf_pins $src_pin] [get_bd_intf_pins ${q}_$i/S_AXIS]
    #### JO changed (2026-11-22, as vta-hw-zcu102-systolic 7a128c5): above 380 MHz a fully registered AXIS register slice
    #### ${q}_rs_<i> (in pb_evta_<i> by its name) between each command queue and its consumer (VTA_QUEUE_RS=0|1 overrides):
    #### the FIFO EMPTY -> HLS regslice TREADY -> RDEN path of the 8 cascaded FIFO36 missed 400 MHz on the single EVTA.
    #connect_bd_intf_net [get_bd_intf_pins ${q}_$i/M_AXIS] [get_bd_intf_pins $dst_pin]
    if {$::queue_rs && [lsearch {load_queue gemm_queue store_queue} $q] >= 0} {
      set rs [ create_bd_cell -type ip -vlnv xilinx.com:ip:axis_register_slice:1.1 ${q}_rs_$i ]
      set_property -dict [ list CONFIG.REG_CONFIG {8} ] $rs
      connect_bd_intf_net [get_bd_intf_pins ${q}_$i/M_AXIS] [get_bd_intf_pins ${q}_rs_$i/S_AXIS]
      connect_bd_intf_net [get_bd_intf_pins ${q}_rs_$i/M_AXIS] [get_bd_intf_pins $dst_pin]
    } else {
      connect_bd_intf_net [get_bd_intf_pins ${q}_$i/M_AXIS] [get_bd_intf_pins $dst_pin]
    }
  }

  # SRAMs between the stages (pin names: <mem>_V_PORTA, or <mem>_<k>_V_PORTA when partitioned)
  foreach {mem banks width depth a b} [list \
      inp_mem $INP_MEM_BANKS $INP_MEM_WIDTH $INP_MEM_DEPTH load_$i    compute_$i \
      wgt_mem $WGT_MEM_BANKS $WGT_MEM_WIDTH $WGT_MEM_DEPTH load_$i    compute_$i \
      out_mem $OUT_MEM_BANKS $OUT_MEM_WIDTH $OUT_MEM_DEPTH compute_$i store_$i ] {
    #### JO added (2026-12-03): with gemm_sa_mx inp and out are inside it
    if {$::sa_mx && $mem ne "wgt_mem"} { continue }
    for {set k 0} {$k < $banks} {incr k} {
      set bram [ create_bd_cell -type ip -vlnv xilinx.com:ip:blk_mem_gen:8.4 ${mem}_${i}_$k ]
      set pin [expr {$banks > 1 ? "${mem}_${k}_V_PORTA" : "${mem}_V_PORTA"}]
      set pa [get_bd_intf_pins $a/$pin]
      set pb [get_bd_intf_pins $b/$pin]
      #### JO changed (systolic Phase D): inp/wgt port B -> gemm_sa (output register on, latency 2), out port A <- gemm_sa
      #### (compute's out port goes through gemm_sa_bd's mux)
      set regb false
      if {$systolic && $mem eq "inp_mem"} { set pb [get_bd_intf_pins gemm_sa_$i/mem_inp]; set regb true }
      if {$systolic && $mem eq "wgt_mem"} { set pb [get_bd_intf_pins gemm_sa_$i/mem_wgt$k]; set regb true }
      if {$systolic && $mem eq "out_mem"} {
        connect_bd_intf_net $pa [get_bd_intf_pins gemm_sa_$i/hls_out]
        set pa [get_bd_intf_pins gemm_sa_$i/mem_out]
      }
      init_bram_property $bram $width $depth $regb
      #### JO added (2026-12-03): GEMM=2clk -> port B (inp / wgt) or A (out) on the GEMM clock: not synchronous (docs/evta_gemm_2clk.md §6.2)
      if {$::g2clk} { set_property CONFIG.Assume_Synchronous_Clk {false} $bram }
      connect_bd_intf_net [get_bd_intf_pins $bram/BRAM_PORTA] $pa
      connect_bd_intf_net [get_bd_intf_pins $bram/BRAM_PORTB] $pb
    }
  }

  # data: 5 masters -> smc_i -> S_AXI_HP<i>_FPD
  #### JO added (2026-11-22): VTA_DATA_IC=1 -> smc_i is an AXI Interconnect (crossbar SAMD, clock converter on M00) instead of a
  #### SmartConnect, meant to save LUTs (11.5k per EVTA) for multi4 with the ALU extension. Same cell name, so the pblocks, the
  #### reset multicycle list and the Y219 flow are unchanged. Tried 2026-11-22 (multi4 alux3 _ni): LUT 243.9k -> 245.1k,
  #### BRAM 580 -> 742 (its clock converter / FIFOs); not used.
  if {$::data_xbar} {
    #### the hierarchy keeps the SmartConnect's pin names (S0<k>_AXI, M00_AXI, aclk, aclk1, aresetn) + aresetn1 (HP reset)
    set smc [ create_bd_cell -type hier smc_$i ]
    for {set k 0} {$k < 5} {incr k} {
      create_bd_intf_pin -mode Slave -vlnv xilinx.com:interface:aximm_rtl:1.0 smc_$i/S0${k}_AXI
    }
    create_bd_intf_pin -mode Master -vlnv xilinx.com:interface:aximm_rtl:1.0 smc_$i/M00_AXI
    create_bd_pin -dir I -type clk smc_$i/aclk
    create_bd_pin -dir I -type rst smc_$i/aresetn
    create_bd_pin -dir I -type clk smc_$i/aclk1
    create_bd_pin -dir I -type rst smc_$i/aresetn1
    set xb [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_crossbar:2.1 smc_$i/xbar ]
    set_property -dict [ list CONFIG.NUM_SI {5} CONFIG.NUM_MI {1} CONFIG.STRATEGY {2} CONFIG.DATA_WIDTH {128} \
      CONFIG.M00_READ_ISSUING {8} CONFIG.M00_WRITE_ISSUING {8} ] $xb
    for {set k 0} {$k < 5} {incr k} {
      set_property -dict [ list CONFIG.S0${k}_READ_ACCEPTANCE {4} CONFIG.S0${k}_WRITE_ACCEPTANCE {4} ] $xb
    }
    #### S00 = fetch (256 bit), S02 = compute uop (64 bit): read-only width converters; S01 / S03 / S04 are 128 bit
    foreach {k w} {0 256 2 64} {
      set dw [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_dwidth_converter:2.1 smc_$i/dw$k ]
      set_property -dict [ list CONFIG.SI_DATA_WIDTH $w CONFIG.MI_DATA_WIDTH {128} CONFIG.READ_WRITE_MODE {READ_ONLY} ] $dw
      connect_bd_intf_net [get_bd_intf_pins smc_$i/S0${k}_AXI] [get_bd_intf_pins smc_$i/dw$k/S_AXI]
      connect_bd_intf_net [get_bd_intf_pins smc_$i/dw$k/M_AXI] [get_bd_intf_pins smc_$i/xbar/S0${k}_AXI]
      connect_bd_net [get_bd_pins smc_$i/aclk] [get_bd_pins smc_$i/dw$k/s_axi_aclk]
      connect_bd_net [get_bd_pins smc_$i/aresetn] [get_bd_pins smc_$i/dw$k/s_axi_aresetn]
    }
    foreach k {1 3 4} {
      connect_bd_intf_net [get_bd_intf_pins smc_$i/S0${k}_AXI] [get_bd_intf_pins smc_$i/xbar/S0${k}_AXI]
    }
    connect_bd_net [get_bd_pins smc_$i/aclk] [get_bd_pins smc_$i/xbar/aclk]
    connect_bd_net [get_bd_pins smc_$i/aresetn] [get_bd_pins smc_$i/xbar/aresetn]
    if {$hp_split} {
      set cc [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_clock_converter:2.1 smc_$i/cc ]
      set_property -dict [ list CONFIG.ACLK_ASYNC {1} ] $cc
      connect_bd_intf_net [get_bd_intf_pins smc_$i/xbar/M00_AXI] [get_bd_intf_pins smc_$i/cc/S_AXI]
      connect_bd_intf_net [get_bd_intf_pins smc_$i/cc/M_AXI] [get_bd_intf_pins smc_$i/M00_AXI]
      connect_bd_net [get_bd_pins smc_$i/aclk] [get_bd_pins smc_$i/cc/s_axi_aclk]
      connect_bd_net [get_bd_pins smc_$i/aresetn] [get_bd_pins smc_$i/cc/s_axi_aresetn]
      connect_bd_net [get_bd_pins smc_$i/aclk1] [get_bd_pins smc_$i/cc/m_axi_aclk]
      connect_bd_net [get_bd_pins smc_$i/aresetn1] [get_bd_pins smc_$i/cc/m_axi_aresetn]
    } else {
      connect_bd_intf_net [get_bd_intf_pins smc_$i/xbar/M00_AXI] [get_bd_intf_pins smc_$i/M00_AXI]
    }
  } elseif {$::data_ic} {
    set smc [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_interconnect:2.1 smc_$i ]
    set_property -dict [ list CONFIG.NUM_MI {1} CONFIG.NUM_SI {5} CONFIG.STRATEGY {2} ] $smc
  } else {
  set smc [ create_bd_cell -type ip -vlnv xilinx.com:ip:smartconnect:1.0 smc_$i ]
  set_property -dict [ list CONFIG.NUM_MI {1} CONFIG.NUM_SI {5} ] $smc
  if {$hp_split} { set_property CONFIG.NUM_CLKS {2} $smc }
  }
  set k 0
  foreach m [list fetch_$i/m_axi_ins_port load_$i/m_axi_data_port compute_$i/m_axi_uop_port \
                  compute_$i/m_axi_data_port store_$i/m_axi_data_port] {
    connect_bd_intf_net -intf_net [string map {/ _} $m] [get_bd_intf_pins $m] [get_bd_intf_pins smc_$i/S0${k}_AXI]
    incr k
  }
  #### JO changed (2026-10-25): an AXI register slice (every channel registered) between smc_i and the HP port,
  #### placed below row Y219 by the split fence: at 333 MHz the paths smc_2/3 (above the row) -> S_AXI_HP2/3 (PS
  #### pins at Y99-118) missed by up to 0.49 ns once they had to avoid every PIP in the row (y219route/README.md).
  #### The name hpslice<i> keeps it out of the pb_evta_<i> regexp.
  set hps [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_register_slice:2.1 hpslice$i ]
  set_property -dict [ list CONFIG.REG_AW {1} CONFIG.REG_AR {1} CONFIG.REG_W {1} CONFIG.REG_R {1} CONFIG.REG_B {1} ] $hps
  connect_bd_intf_net -intf_net smc_${i}_M00_AXI [get_bd_intf_pins smc_$i/M00_AXI] [get_bd_intf_pins hpslice$i/S_AXI]
  connect_bd_intf_net -intf_net hpslice${i}_M_AXI [get_bd_intf_pins hpslice$i/M_AXI] \
    [get_bd_intf_pins processing_system/S_AXI_HP[hp_of $i]_FPD]
  #### JO changed (2026-10-27): on the HP clock ($hp_clk = evta_clk without the split)
  connect_bd_net -net $hp_clk [get_bd_pins hpslice$i/aclk]
  connect_bd_net -net $hp_rstn [get_bd_pins hpslice$i/aresetn]

  # control: crossbar M(4i+0..3) -> fetch/load/compute/store
  set k 0
  foreach s [list fetch_$i load_$i compute_$i store_$i] {
    connect_ctrl [expr {4 * $i + $k}] $s/s_axi_CONTROL_BUS
    incr k
  }

  # clocks / resets of this core
  #### JO changed (2026-10-26): a reset block per core (proc_sys_reset_<i>, in pb_evta_<i> by its name): with the
  #### one proc_sys_reset the reset of EVTA 3 crossed row Y219 and missed 333 MHz by 0.2 ns (rs_hp, 97 % route).
  #### Its inputs (pl_resetn0, the MMCM's locked) are asynchronous and synchronized inside.
  set rst [ create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset:5.0 proc_sys_reset_$i ]
  connect_bd_net -net processing_system_reset [get_bd_pins proc_sys_reset_$i/ext_reset_in]
  connect_bd_net -net pll_clk_locked [get_bd_pins proc_sys_reset_$i/dcm_locked]
  connect_bd_net -net evta_clk [get_bd_pins proc_sys_reset_$i/slowest_sync_clk]
  connect_bd_net -net evta_rstn_$i [get_bd_pins proc_sys_reset_$i/peripheral_aresetn]
  foreach s [list fetch_$i load_$i compute_$i store_$i] {
    connect_bd_net -net evta_clk [get_bd_pins $s/ap_clk]
    connect_bd_net -net evta_rstn_$i [get_bd_pins $s/ap_rst_n]
  }
  if {$systolic} {
    connect_bd_net -net evta_clk [get_bd_pins gemm_sa_$i/clk]
    if {$::g2clk} { connect_bd_net -net gemm_clk [get_bd_pins pll_clk/clk_out2] [get_bd_pins gemm_sa_$i/clk_f] }
    connect_bd_net -net evta_rstn_$i [get_bd_pins gemm_sa_$i/rstn]
  }
  foreach q {load_queue gemm_queue store_queue l2g_queue g2l_queue g2s_queue s2g_queue} {
    connect_bd_net -net evta_clk [get_bd_pins ${q}_$i/s_aclk]
    connect_bd_net -net evta_rstn_$i [get_bd_pins ${q}_$i/s_aresetn]
  }
  #### JO added (2026-11-22): the command queue register slices (queue_rs)
  if {$::queue_rs} {
    foreach q {load_queue gemm_queue store_queue} {
      connect_bd_net -net evta_clk [get_bd_pins ${q}_rs_$i/aclk]
      connect_bd_net -net evta_rstn_$i [get_bd_pins ${q}_rs_$i/aresetn]
    }
  }
  #### JO changed (2026-10-27): HP port (and smc aclk1) on $hp_clk
  if {$::data_ic} {
    connect_bd_net -net evta_clk [get_bd_pins smc_$i/ACLK]
    connect_bd_net -net evta_rstn_$i [get_bd_pins smc_$i/ARESETN]
    for {set k 0} {$k < 5} {incr k} {
      connect_bd_net -net evta_clk [get_bd_pins smc_$i/S0${k}_ACLK]
      connect_bd_net -net evta_rstn_$i [get_bd_pins smc_$i/S0${k}_ARESETN]
    }
    connect_bd_net -net $hp_clk [get_bd_pins smc_$i/M00_ACLK]
    connect_bd_net -net [expr {$hp_split ? $hp_rstn : "evta_rstn_$i"}] [get_bd_pins smc_$i/M00_ARESETN]
  } else {
  connect_bd_net -net evta_clk [get_bd_pins smc_$i/aclk]
  if {$hp_split} { connect_bd_net -net hp_clk [get_bd_pins smc_$i/aclk1] }
  connect_bd_net -net evta_rstn_$i [get_bd_pins smc_$i/aresetn]
  #### JO added (2026-11-23): VTA_DATA_XBAR: the clock converter's master side reset (HP domain)
  if {$::data_xbar && $hp_split} { connect_bd_net -net $hp_rstn [get_bd_pins smc_$i/aresetn1] }
  }
  connect_bd_net -net $hp_clk [get_bd_pins processing_system/saxihp[hp_of $i]_fpd_aclk]

  # address map: control registers of EVTA i, and the low 2 GB of DDR through HP<i>
  foreach {s base} [list fetch_$i $FETCH_BASE_ADDR load_$i $LOAD_BASE_ADDR \
                         compute_$i $COMPUTE_BASE_ADDR store_$i $STORE_BASE_ADDR] {
    set addr [format "0x%08X" [expr {$base + $i * $evta_addr_stride}]]
    create_bd_addr_seg -range $IP_REG_MAP_RANGE -offset $addr [get_bd_addr_spaces processing_system/Data] \
      [lindex [get_bd_addr_segs $s/s_axi_CONTROL_BUS/*] 0] SEG_${s}_Reg
  }
  set gp [expr {2 + [hp_of $i]}]
  #### JO changed (2026-12-01): an RTL module's address space is named after its interface
  set load_sp [expr {$::rtl_load ? "load_$i/m_axi_data_port" : "load_$i/Data_m_axi_data_port"}]
  set store_sp [expr {$::rtl_store ? "store_$i/m_axi_data_port" : "store_$i/Data_m_axi_data_port"}]
  foreach sp [list fetch_$i/Data_m_axi_ins_port $load_sp compute_$i/Data_m_axi_uop_port \
                   compute_$i/Data_m_axi_data_port $store_sp] {
    create_bd_addr_seg -range 0x80000000 -offset 0x00000000 [get_bd_addr_spaces $sp] \
      [get_bd_addr_segs processing_system/SAXIGP${gp}/HP[hp_of $i]_DDR_LOW] SEG_HP${i}_DDR_LOW
  }
}

# ---- AXI perf monitor of EVTA i (profile mode), crossbar port 4 * num_evta + i.
# Profile-mode counters per slot: +0x00 wr bytes, +0x10 wr transactions, +0x20 wr latency,
# +0x30 rd bytes, +0x40 rd transactions, +0x50 rd latency; slots at 0x100 / 0x160 / 0x500, control 0x300
# (vtalib pynq_driver.cc AXI_PERF_MONITOR + i * 0x10000).
proc add_apm {i num_evta} {
  global apm_base_addr evta_addr_stride hp_clk hp_rstn
  set apm [ create_bd_cell -type ip -vlnv xilinx.com:ip:axi_perf_mon:5.0 apm_$i ]
  set_property -dict [ list \
    CONFIG.C_ENABLE_PROFILE {1} \
    CONFIG.C_ENABLE_ADVANCED {0} \
    CONFIG.C_ENABLE_TRACE {0} \
    CONFIG.C_NUM_MONITOR_SLOTS {3} \
  ] $apm
  connect_ctrl [expr {4 * $num_evta + $i}] apm_$i/S_AXI
  connect_bd_intf_net -intf_net [get_bd_intf_nets smc_${i}_M00_AXI] [get_bd_intf_pins apm_$i/SLOT_0_AXI] [get_bd_intf_pins smc_$i/M00_AXI]
  connect_bd_intf_net -intf_net [get_bd_intf_nets load_${i}_m_axi_data_port] [get_bd_intf_pins apm_$i/SLOT_1_AXI] [get_bd_intf_pins load_$i/m_axi_data_port]
  connect_bd_intf_net -intf_net [get_bd_intf_nets store_${i}_m_axi_data_port] [get_bd_intf_pins apm_$i/SLOT_2_AXI] [get_bd_intf_pins store_$i/m_axi_data_port]
  foreach pin {s_axi core slot_0_axi slot_1_axi slot_2_axi} {
    set clk [expr {$pin eq "core" ? "core_aclk" : "${pin}_aclk"}]
    set rst [expr {$pin eq "core" ? "core_aresetn" : "${pin}_aresetn"}]
    #### JO changed (2026-10-27): slot 0 (smc_i -> hpslice_i) on the HP clock
    connect_bd_net -net [expr {$pin eq "slot_0_axi" ? $hp_clk : "evta_clk"}] [get_bd_pins apm_$i/$clk]
    connect_bd_net -net [expr {$pin eq "slot_0_axi" ? $hp_rstn : "evta_rstn"}] [get_bd_pins apm_$i/$rst]
  }
  set addr [format "0x%08X" [expr {$apm_base_addr + $i * $evta_addr_stride}]]
  create_bd_addr_seg -range 0x10000 -offset $addr [get_bd_addr_spaces processing_system/Data] \
    [get_bd_addr_segs apm_$i/S_AXI/Reg] SEG_apm_${i}_Reg
}

for {set i 0} {$i < $num_evta} {incr i} {
  add_evta $i
}
if {$profile} {
  for {set i 0} {$i < $num_evta} {incr i} {
    add_apm $i $num_evta
  }
}

# fail early on connection / address errors
validate_bd_design
save_bd_design


##################################################################
# COMPILATION FLOW
##################################################################

# Create top-level wrapper file
make_wrapper -files \
  [get_files $proj_path/$proj_name.srcs/sources_1/bd/$proj_name/$proj_name.bd] -top
add_files -norecurse $proj_path/$proj_name.srcs/sources_1/bd/$proj_name/hdl/${proj_name}_wrapper.v
#### JO added (systolic Phase D): with the gemm_sa RTL in sources_1 the automatic top would be gemm_sa_bd
set_property top ${proj_name}_wrapper [current_fileset]
update_compile_order -fileset sources_1
update_compile_order -fileset sim_1

#### JO added (2026-10-24, from vta-hw-zcu102-single): keep the HLS blocks and the queues as they are in
#### implementation. Without this opt_design/phys_opt pulled FIFO EMPTY logic and reset replicas across the IP
#### boundaries, and the result differed per run (single, board: compute stuck at the first GEMM, _ila6).
set dt_xdc $proj_path/$proj_name.srcs/constrs_1/new/dont_touch.xdc
file mkdir [file dirname $dt_xdc]
set f [open $dt_xdc w]
for {set i 0} {$i < $num_evta} {incr i} {
  set cells {}
  foreach c {fetch load compute store load_queue gemm_queue store_queue l2g_queue g2l_queue g2s_queue s2g_queue} {
    lappend cells vta_i/${c}_$i
  }
  puts $f "set_property DONT_TOUCH true \[get_cells {$cells}\]"
}
close $f
add_files -fileset constrs_1 $dt_xdc
set_property used_in_synthesis false [get_files $dt_xdc]
#### JO added (2026-11-22, as vta-hw-zcu102-systolic e1a7924): the resets as 2-cycle paths (setup 2, hold 1) from their
#### reset flops (proc_sys_reset_<i> outputs drive every HLS block's ap_rst_n; DONT_TOUCH keeps Vivado from replicating
#### them). The resets change only while the EVTAs are idle. Also the smartconnects' areset flops. VTA_RESET_MC=0 leaves it out.
if {![info exists ::env(VTA_RESET_MC)] || $::env(VTA_RESET_MC) ne "0"} {
  set mc_xdc $proj_path/$proj_name.srcs/constrs_1/new/reset_multicycle.xdc
  set f [open $mc_xdc w]
  #### JO changed (2026-12-06): XDC has no 'if' (CRITICAL WARNING Designutils 20-1307: the whole line was dropped, so no multi4 build since
  #### 2026-11-22 had these multicycles); the cells inline in the two commands, was
  #puts $f {set rst_ffs [get_cells -quiet -hier -filter {IS_SEQUENTIAL && (NAME =~ vta_i/proc_sys_reset*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/hpslice_rst*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/smc_*/*areset_reg* || NAME =~ vta_i/axi_xbar*/*areset_reg*)}]}
  #puts $f {if {[llength $rst_ffs]} { set_multicycle_path -setup 2 -from $rst_ffs; set_multicycle_path -hold 1 -from $rst_ffs }}
  puts $f "set_multicycle_path -setup 2 -from \[get_cells -quiet -hier -filter {IS_SEQUENTIAL && (NAME =~ vta_i/proc_sys_reset*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/hpslice_rst*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/smc_*/*areset_reg* || NAME =~ vta_i/axi_xbar*/*areset_reg*)}\]"
  puts $f "set_multicycle_path -hold 1 -from \[get_cells -quiet -hier -filter {IS_SEQUENTIAL && (NAME =~ vta_i/proc_sys_reset*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/hpslice_rst*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/smc_*/*areset_reg* || NAME =~ vta_i/axi_xbar*/*areset_reg*)}\]"
  close $f
  add_files -fileset constrs_1 $mc_xdc
  set_property used_in_synthesis false [get_files $mc_xdc]
  puts "reset multicycle: $mc_xdc"
}
#### JO added (2026-12-03, as vta-hw-zcu102-systolic): GEMM=2clk multicycles between the EVTA clock and the GEMM clock (gemm_2clk.v pe),
#### except the phase samplers xs_ts -> ph1 (1 cycle); the handshake registers xs_* -> GEMM clock cells also 2 cycles
#### JO added (2026-12-06, as vta-hw-zcu102-systolic): GEMM=2clka: no multicycle; the paths between the clocks are each gemm_2clka's xa_*
#### cells and qrg_r and the reset into xa_rn1: datapath max delay of one GEMM clock period, bus skew on the gray codes
if {$g2async} {
  set g2_xdc $proj_path/$proj_name.srcs/constrs_1/new/gemm_2clka.xdc
  set f [open $g2_xdc w]
  puts $f {set cs [get_clocks -of_objects [get_pins -hier -filter {NAME =~ vta_i/pll_clk/*/CLKOUT0 && REF_PIN_NAME == CLKOUT0}]]}
  puts $f {set cf [get_clocks -of_objects [get_pins -hier -filter {NAME =~ vta_i/pll_clk/*/CLKOUT1 && REF_PIN_NAME == CLKOUT1}]]}
  puts $f {set tf [get_property PERIOD $cf]}
  for {set i 0} {$i < $num_evta} {incr i} {
    puts $f "set xa \[get_cells -hier -filter {NAME =~ vta_i/gemm_sa_$i/* && (NAME =~ *xa_* || NAME =~ *qrg_r_reg*)}\]"
    puts $f {set_max_delay -datapath_only $tf -from $xa -to $cf}
    puts $f {set_max_delay -datapath_only $tf -from $xa -to $cs}
    puts $f "set_max_delay -datapath_only \$tf -from \$cs -to \[get_cells -hier -filter {NAME =~ vta_i/gemm_sa_$i/*xa_rn1_reg*}\]"
    foreach {a b} {xa_qwg_reg xa_qwg1_reg qrg_r_reg xa_qrg1_reg xa_dg_reg xa_dg1_reg xa_lg_reg xa_lg1_reg xa_sg_reg xa_sg1_reg} {
      puts $f "set_bus_skew -from \[get_cells -hier -filter {NAME =~ vta_i/gemm_sa_$i/*/${a}*}\] -to \[get_cells -hier -filter {NAME =~ vta_i/gemm_sa_$i/*/${b}*}\] \$tf"
    }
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
  puts $f {set ts [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_*/*xs_ts_reg*}]}
  puts $f {set p1 [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_*/*ph1_reg*}]}
  puts $f {set_multicycle_path 1 -setup -end -from $ts -to $p1}
  puts $f {set_multicycle_path 0 -hold -end -from $ts -to $p1}
  puts $f {set xs [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_*/*/xs_dv_reg* || NAME =~ vta_i/gemm_sa_*/*/xs_lv_reg* || NAME =~ vta_i/gemm_sa_*/*/xs_sv_reg* || NAME =~ vta_i/gemm_sa_*/*/xs_irdy_reg*}]}
  puts $f {set_multicycle_path 2 -setup -from $xs -to $cf}
  puts $f {set_multicycle_path 1 -hold -from $xs -to $cf}
  close $f
  add_files -fileset constrs_1 $g2_xdc
  set_property used_in_synthesis false [get_files $g2_xdc]
  puts "gemm_2clk multicycle: $g2_xdc"
}
#### JO added (2026-10-24): fence for the lab ZCU102 (192.168.20.2), environment VTA_BRAM_FENCE. Its PL has one
#### defective configuration row (vta-hw-zcu102-single, JTAG readback, hwtest/brambist/cfgdiff.py): clock-region
#### row 3, tile row SLICE Y219 / RAMB36 Y43 / RAMB18 Y86-87 / DSP Y86-87, 8 cells per frame stuck at 0, so whatever
#### is configured in that row (LUT, FF, routing, BRAM settings) may lose bits.
####   y219 (default for 1-2 EVTAs): all PL cells but the PS and the MMCM in a pblock below the row (Y0..218) with
####          CONTAIN_ROUTING, as in vta-hw-zcu102-single (379 RAMB36 below the row; multi2 needs 286)
####   split (default for 3-4 EVTAs): pblock pb_fence = the device below (Y0..218) and above (Y220..419) the row;
####          EVTA i in child pblock pb_evta_<i> (0, 1 below, 2, 3 above; multi4 needs 572 RAMB36), each with
####          CONTAIN_ROUTING. 2026-10-24 multi2/multi4 builds: CONTAIN_ROUTING of a pblock made of two rectangles
####          does not keep its nets out of the row between them (nets of child pblocks used row-Y219 PIPs), and
####          nets that cross the row (PS HP2/HP3 <-> smc_2/3) are not contained by any pblock: multi4 still sets 26
####          stuck cells (stuckchk.py), not usable on the lab board yet.
####   The row's sites and the MMCMs of rows 3..6 are prohibited.
####   upper: PROHIBIT every BRAM from RAMB36 Y36 up (the first workaround)
####   none:  no fence (other boards)
#### Check the bitstream with hwtest/brambist/stuckchk.py -b <a working bitstream>: 0 extra cells set.
set bram_fence [expr {[info exists ::env(VTA_BRAM_FENCE)] ? $::env(VTA_BRAM_FENCE) : ($num_evta <= 2 ? "y219" : "split")}]
set fence_lo {SLICE_X0Y0:SLICE_X96Y218 RAMB36_X0Y0:RAMB36_X12Y42 RAMB18_X0Y0:RAMB18_X12Y85 DSP48E2_X0Y0:DSP48E2_X17Y85}
set fence_hi {SLICE_X0Y220:SLICE_X96Y419 RAMB36_X0Y44:RAMB36_X12Y83 RAMB18_X0Y88:RAMB18_X12Y167 DSP48E2_X0Y88:DSP48E2_X17Y167}
if {$bram_fence eq "split" || $bram_fence eq "y219"} {
  set pb_xdc $proj_path/$proj_name.srcs/constrs_1/new/fence_y219.xdc
  set f [open $pb_xdc w]
  puts $f "create_pblock pb_fence"
  puts $f "resize_pblock \[get_pblocks pb_fence\] -add {$fence_lo[expr {$bram_fence eq "split" ? " $fence_hi" : ""}]}"
  puts $f "set_property CONTAIN_ROUTING true \[get_pblocks pb_fence\]"
  if {$bram_fence eq "split"} {
    for {set i 0} {$i < $num_evta} {incr i} {
      puts $f "create_pblock pb_evta_$i"
      #### JO changed (2026-12-03): VTA_EVTA_LO = EVTAs below the row (default 2; GEMM=p2c2: 1, the PS leaves ~1044 DSPs below)
      #puts $f "resize_pblock \[get_pblocks pb_evta_$i\] -add {[expr {$i < 2 ? $fence_lo : $fence_hi}]}"
      set nlo [expr {[info exists ::env(VTA_EVTA_LO)] && $::env(VTA_EVTA_LO) ne "" ? $::env(VTA_EVTA_LO) : 2}]
      puts $f "resize_pblock \[get_pblocks pb_evta_$i\] -add {[expr {$i < $nlo ? $fence_lo : $fence_hi}]}"
      puts $f "set_property PARENT pb_fence \[get_pblocks pb_evta_$i\]"
      puts $f "set_property CONTAIN_ROUTING true \[get_pblocks pb_evta_$i\]"
      puts $f "add_cells_to_pblock \[get_pblocks pb_evta_$i\] \[get_cells -regexp {vta_i/\[a-z_\]+_${i}(_\\d+)?}\]"
    }
    #### JO added (2026-10-25): the HP register slices below the row, next to the PS ports
    puts $f "create_pblock pb_hpslice"
    puts $f "resize_pblock \[get_pblocks pb_hpslice\] -add {$fence_lo}"
    puts $f "set_property PARENT pb_fence \[get_pblocks pb_hpslice\]"
    puts $f "add_cells_to_pblock \[get_pblocks pb_hpslice\] \[get_cells {vta_i/hpslice*}\]"
  }
  puts $f {add_cells_to_pblock [get_pblocks pb_fence] [get_cells -filter {NAME !~ vta_i/processing_system && NAME !~ vta_i/pll_clk && NAME !~ vta_i/hp_pll && PBLOCK == ""} vta_i/*]}
  puts $f {set_property PROHIBIT true [get_sites -regexp {MMCM_X\d+Y[3-6]}]}
  #### one line per site type: with SLICE first in one -regexp alternation get_sites returned only the SLICEs
  #### (multi2 build 2026-10-24: 2 RAMB36 placed at Y43)
  foreach re {{SLICE_X\d+Y219} {RAMB36_X\d+Y43} {RAMB18_X\d+Y8[67]} {DSP48E2_X\d+Y8[67]}} {
    puts $f "set_property PROHIBIT true \[get_sites -regexp {$re}\]"
  }
  close $f
  add_files -fileset constrs_1 $pb_xdc
  set_property used_in_synthesis false [get_files $pb_xdc]
} elseif {$bram_fence eq "upper"} {
  set pb_xdc $proj_path/$proj_name.srcs/constrs_1/new/prohibit_upper_bram.xdc
  set f [open $pb_xdc w]
  puts $f {set_property PROHIBIT true [get_sites -regexp {RAMB36_X\d+Y(3[6-9]|[4-8]\d)}]}
  puts $f {set_property PROHIBIT true [get_sites -regexp {RAMB18_X\d+Y(7[2-9]|[89]\d|1[0-6]\d)}]}
  close $f
  add_files -fileset constrs_1 $pb_xdc
  set_property used_in_synthesis false [get_files $pb_xdc]
} elseif {$bram_fence ne "none"} {
  puts "VTA_BRAM_FENCE must be split, y219, upper or none"
  return 1
}
#### JO added (2026-10-28): Makefile IMPL_STRATEGY -> implementation strategy
if {[info exists ::env(VTA_IMPL_STRATEGY)] && $::env(VTA_IMPL_STRATEGY) ne ""} {
  set_property strategy $::env(VTA_IMPL_STRATEGY) [get_runs impl_1]
  puts "impl strategy $::env(VTA_IMPL_STRATEGY)"
}
#### JO changed (2026-11-04): Makefile IMPL_TO_STEP (e.g. opt_design for the multi4 Y219 flow, which only reads
#### vta_wrapper_opt.dcp) stops impl_1 there instead of placing and routing a run that cannot make a bitstream
#launch_runs impl_1 -to_step write_bitstream -jobs $num_threads
set impl_to_step write_bitstream
if {[info exists ::env(VTA_IMPL_TO_STEP)] && $::env(VTA_IMPL_TO_STEP) ne ""} {
  set impl_to_step $::env(VTA_IMPL_TO_STEP)
}
launch_runs impl_1 -to_step $impl_to_step -jobs $num_threads
wait_on_run impl_1
if {$impl_to_step ne "write_bitstream"} {
  set opt_dcp $proj_path/$proj_name.runs/impl_1/${proj_name}_wrapper_opt.dcp
  if {$impl_to_step eq "opt_design" && ![file exist $opt_dcp]} {
    puts "ERROR: no $opt_dcp (see $proj_name.runs/impl_1/runme.log)"
    exit 1
  }
  puts "impl_1 stopped after $impl_to_step: [file normalize $proj_path/$proj_name.runs/impl_1]"
  exit
}

# Export export/<export name>.bit plus .hwh, .xsa and utilization / timing reports
# (check WNS >= 0 in <export name>.timing.rpt before using the bitstream)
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
