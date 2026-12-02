# #### JO added (2026-12-02, GEMM clock study, docs/evta_gemm_2clk.md): out-of-context place and route of ooc_gemm_2clk.v
# (gemm_sa + DWU and its BRAMs, GEMM on clk_f, LOAD / STORE ports on clk_s; the two clocks asynchronous, the BRAMs are the
# crossing) in the y219 fence region of ooc.tcl.
# usage: vivado -mode batch -source ooc_gemm_2clk.tcl -tclargs <clk_f period ns> <clk_s period ns> <out prefix> [DWU 1|0]
set pf [lindex $argv 0]; set ps [lindex $argv 1]; set out [lindex $argv 2]
set dwu [expr {[llength $argv] > 3 ? [lindex $argv 3] : 1}]
set R [file normalize [file join [file dirname [info script]] ..]]
read_verilog [list $R/sa_pe.v $R/sa_array.v $R/sa_ctrl.v $R/sa_rmw.v $R/sa_dw.v $R/gemm_sa.v $R/syn/ooc_gemm_2clk.v]
synth_design -top ooc_gemm_2clk -part xczu9eg-ffvb1156-2-e -mode out_of_context -flatten_hierarchy rebuilt -generic DWU=$dwu
create_clock -period $pf -name clk_f [get_ports clk_f]
create_clock -period $ps -name clk_s [get_ports clk_s]
set_clock_groups -asynchronous -group clk_f -group clk_s
create_pblock pb_below_y219
resize_pblock [get_pblocks pb_below_y219] -add {SLICE_X0Y0:SLICE_X96Y218 RAMB36_X0Y0:RAMB36_X12Y42 RAMB18_X0Y0:RAMB18_X12Y85 DSP48E2_X0Y0:DSP48E2_X17Y85}
add_cells_to_pblock [get_pblocks pb_below_y219] [get_cells -hierarchical -filter {IS_PRIMITIVE}]
opt_design
place_design -directive Explore
phys_opt_design -directive AggressiveExplore
report_timing_summary -max_paths 10 -file $out.place_timing.rpt
route_design -directive Explore
phys_opt_design -directive AggressiveExplore
report_timing_summary -max_paths 20 -file $out.timing.rpt
report_utilization -file $out.util.rpt
report_timing -max_paths 300 -nworst 1 -path_type summary -file $out.paths.rpt
report_pulse_width -file $out.pulse.rpt
report_design_analysis -timing -max_paths 20 -file $out.analysis.rpt
report_route_status -file $out.route_status.rpt
write_checkpoint -force $out.dcp
