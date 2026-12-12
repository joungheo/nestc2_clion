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

# Command line arguments:
# Arg 1: path to vta root
# Arg 2: path of config param script
#### JO added: Arg 3 (optional): 1 = run the C simulation first (default 0; the testbench in
#### tests/hardware/common is written for vta-hw's own 128-bit ISA and may not build against the EVTA hw_spec.h)
#### JO added: Arg 4 (optional): 1 = profiling counters in compute (-DVTA_HW_PROFILE, default 0)

#if { [llength $argv] eq 4 } {
if { [llength $argv] >= 4 && [llength $argv] <= 6 } {
    set root_dir        [lindex $argv 2]
    set vta_config      [lindex $argv 3]
    set run_csim        [expr {[llength $argv] >= 5 ? [lindex $argv 4] : 0}]
    set profile         [expr {[llength $argv] >= 6 ? [lindex $argv 5] : 0}]
} else {
    puts "Not enough arguments provided!"
    exit
}

# Derive paths
set src_dir "$root_dir/hardware/xilinx/src"
set sim_dir "$root_dir/hardware/xilinx/sim"
set test_dir "$root_dir/tests/hardware/common"

# Source vta config variables
source $vta_config

# C define flags that we want to pass to the compiler
set cflags $CFLAGS
#### JO added
if {$profile} {
    append cflags " -DVTA_HW_PROFILE"
}
#### JO added (2026-10-27, systolic Phase A): Makefile MEM_OREG=1 -> inp/wgt read latency 2 in compute
if {[info exists ::env(VTA_MEM_OREG)] && $::env(VTA_MEM_OREG) eq "1"} {
    append cflags " -DVTA_MEM_OREG"
}
#### JO added (2026-10-27, systolic Phase D): Makefile SYSTOLIC=1 -> GEMM steps streamed to the RTL unit gemm_sa
if {[info exists ::env(VTA_SYSTOLIC)] && $::env(VTA_SYSTOLIC) eq "1"} {
    append cflags " -DVTA_SYSTOLIC"
}
#### JO added (2026-11-11, ALU extension): Makefile ALUX=1 -> ALU operations 4-11 and lut_en (vta.cc VTA_ALUX)
if {[info exists ::env(VTA_ALUX)] && $::env(VTA_ALUX) eq "1"} {
    append cflags " -DVTA_ALUX"
}
if {[info exists ::env(VTA_ALUX_NOIMM)] && $::env(VTA_ALUX_NOIMM) eq "1"} {
    append cflags " -DVTA_ALUX_NO_IMM_LOOP"
}
#### JO added (2026-11-23): Makefile ALUMUL=1 -> only ALU MUL with an immediate (vta.cc VTA_ALU_MUL, "_amul")
if {[info exists ::env(VTA_ALU_MUL)] && $::env(VTA_ALU_MUL) eq "1"} {
    append cflags " -DVTA_ALU_MUL"
}
#### JO added (2026-12-10): Makefile RQACC=1 -> the ALU imm loop writes the requantized int8 into acc with rq_acc (vta.cc VTA_RQ_ACC, "_rqa")
if {[info exists ::env(VTA_RQ_ACC)] && $::env(VTA_RQ_ACC) eq "1"} {
    append cflags " -DVTA_RQ_ACC"
}
#### JO added (2026-11-23): Makefile ALUBC=1 -> broadcast vector ops in the imm loop (vta.cc VTA_ALU_BC, "_bc")
if {[info exists ::env(VTA_ALU_BC)] && $::env(VTA_ALU_BC) eq "1"} {
    append cflags " -DVTA_ALU_BC"
}
#### JO added (2026-11-24): Makefile DWU=1 -> the depthwise window mode bits on the gemm_sa uops (vta.cc VTA_DWU, "_dw")
if {[info exists ::env(VTA_DWU)] && $::env(VTA_DWU) eq "1"} {
    append cflags " -DVTA_DWU"
}
#### JO added (2026-12-01): Makefile GEMM=p2c2 -> the gemm_sa_mx uops (vta.cc VTA_SA_MX)
if {[info exists ::env(VTA_SA_MX)] && $::env(VTA_SA_MX) eq "1"} {
    append cflags " -DVTA_SA_MX"
}
#### JO added (2026-12-03, docs/evta_gemm_2clk.md §6): Makefile GEMM=2clk -> one GEMM instruction to gemm_2clk instead of the steps,
#### the uop LOADs also into its uop memory (vta.cc VTA_GEMM_2CLK)
if {[info exists ::env(VTA_GEMM_2CLK)] && $::env(VTA_GEMM_2CLK) eq "1"} {
    append cflags " -DVTA_GEMM_2CLK"
}
#### JO added (2026-12-05, docs/evta_gemm_2clk.md §10): Makefile GEMM=2clka -> acc read latency VTA_ACC_LAT (gemm_2clka's bridge)
#### JO added (2026-12-12): Makefile OPG=1 -> the GEMM instruction word to gemm_2clk with out_page on top (vta.cc VTA_OPG)
if {[info exists ::env(VTA_OPG)] && $::env(VTA_OPG) eq "1"} {
    append cflags " -DVTA_OPG"
}
#### JO added (2026-12-12): Makefile BFOLD=1 -> + {bias_base, bias_add} on top of the GEMM instruction word (vta.cc VTA_BFOLD)
if {[info exists ::env(VTA_BFOLD)] && $::env(VTA_BFOLD) eq "1"} {
    append cflags " -DVTA_BFOLD"
}
if {[info exists ::env(VTA_ACC_LAT)] && $::env(VTA_ACC_LAT) ne ""} {
    append cflags " -DVTA_ACC_LAT=$::env(VTA_ACC_LAT)"
}
#### JO added (2026-11-23): Makefile ALUX_STEP1=1 -> src/vta_alux1.cc (ALU extension step 1, the 11-14 source) instead of vta.cc
set vta_src vta.cc
if {[info exists ::env(VTA_ALUX_STEP1)] && $::env(VTA_ALUX_STEP1) eq "1"} {
    set vta_src vta_alux1.cc
}

# Get the VTA configuration paramters
set ::device $FPGA_DEVICE
set ::period $FPGA_PERIOD

# Get the VTA SRAM reshape/partition factors to get all memories
# to be of the same axi width.
set ::inp_reshape_factor    $INP_MEM_AXI_RATIO
set ::inp_partition_factor  $INP_MEM_BANKS
set ::wgt_reshape_factor    $WGT_MEM_AXI_RATIO
set ::wgt_partition_factor  $WGT_MEM_BANKS
set ::out_reshape_factor    $OUT_MEM_AXI_RATIO
set ::out_partition_factor  $OUT_MEM_BANKS


# Initializes the HLS design and sets HLS pragmas for memory partitioning.
# This is necessary because of a Vivado restriction that doesn't allow for
# buses wider than 1024 bits.
proc init_design {} {

    # Set device id
    set_part $::device

    # Set the clock frequency
    create_clock -period $::period -name default

    # HLS pragmas to reshape/partition the input memory read/write port
    set_directive_array_reshape -type block -factor $::inp_reshape_factor -dim 2 "load" inp_mem
    set_directive_array_reshape -type block -factor $::inp_reshape_factor -dim 2 "compute" inp_mem
    if {$::inp_partition_factor > 1} {
        set_directive_array_partition -type block -factor $::inp_partition_factor -dim 2 "load" inp_mem
        set_directive_array_partition -type block -factor $::inp_partition_factor -dim 2 "compute" inp_mem
    }
    # HLS pragmas to reshape/partition the weight memory read/write port
    set_directive_array_reshape -type block -factor $::wgt_reshape_factor -dim 2 "load" wgt_mem
    set_directive_array_reshape -type block -factor $::wgt_reshape_factor -dim 2 "compute" wgt_mem
    if {$::wgt_partition_factor >1} {
        set_directive_array_partition -type block -factor $::wgt_partition_factor -dim 2 "load" wgt_mem
        set_directive_array_partition -type block -factor $::wgt_partition_factor -dim 2 "compute" wgt_mem
    }
    # HLS pragmas to reshape/partition the output memory read/write port
    set_directive_array_reshape -type block -factor $::out_reshape_factor -dim 2 "compute" out_mem
    set_directive_array_reshape -type block -factor $::out_reshape_factor -dim 2 "store" out_mem
    if {$::out_partition_factor > 1} {
        set_directive_array_partition -type block -factor $::out_partition_factor -dim 2 "compute" out_mem
        set_directive_array_partition -type block -factor $::out_partition_factor -dim 2 "store" out_mem
    }
}

# HLS behavioral sim
#### JO changed: only with Arg 3 = 1
if {$run_csim} {
open_project vta_sim
set_top vta
add_files $src_dir/$vta_src -cflags $cflags
add_files -tb $sim_dir/vta_test.cc -cflags $cflags
#### JO added (2026-11-11): random ALU programs against the reference model (only with VTA_ALUX)
add_files -tb $sim_dir/alux_test.cc -cflags $cflags
add_files -tb $test_dir/test_lib.cc -cflags $cflags
open_solution "soln"
init_design
csim_design -clean
close_project
}

#### JO added (2026-11-11): environment VTA_HLS_STAGES = the stages to synthesize (default "fetch load compute store"),
#### VTA_HLS_NO_EXPORT=1 = C synthesis only (reports, no IP), for a quick II / resource check of one stage
proc stage_on {st} {
    if {[info exists ::env(VTA_HLS_STAGES)]} { return [expr {[lsearch $::env(VTA_HLS_STAGES) $st] >= 0}] }
    return 1
}
proc export_ip {} {
    if {[info exists ::env(VTA_HLS_NO_EXPORT)] && $::env(VTA_HLS_NO_EXPORT) eq "1"} { return }
    export_design -format ip_catalog
}

# Generate fetch stage
if {[stage_on fetch]} {
open_project vta_fetch
set_top fetch
add_files $src_dir/$vta_src -cflags $cflags
open_solution "soln"
init_design
csynth_design
export_ip
close_project
}

# Generate load stage
if {[stage_on load]} {
open_project vta_load
set_top load
add_files $src_dir/$vta_src -cflags $cflags
open_solution "soln"
init_design
csynth_design
export_ip
close_project
}

# Generate compute stage
if {[stage_on compute]} {
open_project vta_compute
set_top compute
add_files $src_dir/$vta_src -cflags $cflags
open_solution "soln"
init_design
csynth_design
export_ip
close_project
}

# Generate store stage
if {[stage_on store]} {
open_project vta_store
set_top store
add_files $src_dir/$vta_src -cflags $cflags
open_solution "soln"
init_design
csynth_design
export_ip
close_project
}

exit

