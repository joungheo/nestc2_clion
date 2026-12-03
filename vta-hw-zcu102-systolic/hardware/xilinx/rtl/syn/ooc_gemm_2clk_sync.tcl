# #### JO added (2026-12-02, GEMM on its own clock, docs/evta_gemm_2clk.md §5): out-of-context place and route of
# ooc_gemm_2clk_sync.v (gemm_2clk: gemm_sa + sa_uexp + uop memory on clk_f, clk_s = clk_f / 2 from the same source, the
# EVTA buffers) in the y219 fence region of ooc.tcl.
# usage: vivado -mode batch -source ooc_gemm_2clk_sync.tcl -tclargs <clk_f period ns> <out prefix> [DWU 1|0]
set pf [lindex $argv 0]; set out [lindex $argv 1]
set dwu [expr {[llength $argv] > 2 ? [lindex $argv 2] : 1}]
set R [file normalize [file join [file dirname [info script]] ..]]
read_verilog [list $R/sa_pe.v $R/sa_array.v $R/sa_ctrl.v $R/sa_rmw.v $R/sa_dw.v $R/gemm_sa.v $R/sa_uexp.v $R/gemm_2clk.v \
  $R/syn/ooc_gemm_2clk_sync.v]
synth_design -top ooc_gemm_2clk_sync -part xczu9eg-ffvb1156-2-e -mode out_of_context -flatten_hierarchy rebuilt -generic DWU=$dwu
create_clock -period $pf -name clk_f [get_ports clk_f]
# clk_s = clk_f / 2, edges aligned (in the EVTA both come from one MMCM). As OOC ports: a second clock with twice the
# period and the same origin, so the two are timed as related clocks.
create_clock -period [expr {2 * $pf}] -name clk_s [get_ports clk_s]
# clk_s -> clk_f: everything clk_s drives in is taken only on pe edges (one clk_s period); clk_f -> clk_s: everything driven
# back changes only on pe edges (gemm_2clk.v). Except the phase sampler, which must see xs_ts within one clk_f cycle.
set_multicycle_path 2 -setup -end -from [get_clocks clk_s] -to [get_clocks clk_f]
set_multicycle_path 1 -hold  -end -from [get_clocks clk_s] -to [get_clocks clk_f]
set_multicycle_path 2 -setup -start -from [get_clocks clk_f] -to [get_clocks clk_s]
set_multicycle_path 1 -hold  -start -from [get_clocks clk_f] -to [get_clocks clk_s]
set_multicycle_path 1 -setup -end -from [get_cells -hier -filter {NAME =~ *xs_ts_reg*}] -to [get_cells -hier -filter {NAME =~ *ph1_reg*}]
set_multicycle_path 0 -hold  -end -from [get_cells -hier -filter {NAME =~ *xs_ts_reg*}] -to [get_cells -hier -filter {NAME =~ *ph1_reg*}]
# #### JO added (2026-12-03): xs_dv / xs_lv / xs_sv / xs_irdy -> clk_f cells (also through the clk_s side's ready / valid logic): 2 cycles
set xs [get_cells -hier -filter {NAME =~ *xs_dv_reg* || NAME =~ *xs_lv_reg* || NAME =~ *xs_sv_reg* || NAME =~ *xs_irdy_reg*}]
set_multicycle_path 2 -setup -from $xs -to [get_clocks clk_f]
set_multicycle_path 1 -hold -from $xs -to [get_clocks clk_f]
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
report_timing -from [get_clocks clk_s] -to [get_clocks clk_f] -max_paths 10 -file $out.s2f.rpt
report_timing -from [get_clocks clk_f] -to [get_clocks clk_s] -max_paths 10 -file $out.f2s.rpt
report_exceptions -file $out.exceptions.rpt
report_design_analysis -timing -max_paths 20 -file $out.analysis.rpt
report_route_status -file $out.route_status.rpt
write_checkpoint -force $out.dcp
