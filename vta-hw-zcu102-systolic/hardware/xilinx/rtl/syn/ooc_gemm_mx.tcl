# #### JO added (2026-11-29, MAC scaling study, docs/evta_gemm_scaling.md): out-of-context place and route of gemm_sa_mx with
# its memories (ooc_gemm_mx_mem.v), PX (0: one pixel, 1: two pixels per DSP) x CA arrays, in the y219 fence region of ooc.tcl.
# usage: vivado -mode batch -source ooc_gemm_mx.tcl -tclargs <PX> <CA> <period ns> <out prefix> [fence 1|0]
#   fence 0: no pblock (the whole device; the lab board's PL row Y219 is not usable, docs: CLAUDE.md): 1024 DSPs (CA 4) do
#   not fit below Y219 (about 11 DSP columns x 86 rows, 16-deep cascades: 880)
set px [lindex $argv 0]; set ca [lindex $argv 1]; set period [lindex $argv 2]; set out [lindex $argv 3]
set fence [expr {[llength $argv] > 4 ? [lindex $argv 4] : 1}]
set R [file normalize [file join [file dirname [info script]] ..]]
read_verilog -sv [list $R/sa_pe.v $R/sa_array.v $R/sa_ctrl.v $R/sa_rmw.v $R/sa_pe_px.v $R/sa_array_px.v $R/sa_ctrl_px.v \
  $R/gemm_sa_mx.v $R/syn/ooc_gemm_mem.v $R/syn/ooc_gemm_mx_mem.v]
synth_design -top ooc_gemm_mx_mem -part xczu9eg-ffvb1156-2-e -mode out_of_context -flatten_hierarchy rebuilt -generic PX=$px -generic CA=$ca
report_utilization -file $out.synth_util.rpt
create_clock -period $period -name clk [get_ports clk]
if {$fence} {
  create_pblock pb_below_y219
  resize_pblock [get_pblocks pb_below_y219] -add {SLICE_X0Y0:SLICE_X96Y218 RAMB36_X0Y0:RAMB36_X12Y42 RAMB18_X0Y0:RAMB18_X12Y85 DSP48E2_X0Y0:DSP48E2_X17Y85}
  add_cells_to_pblock [get_pblocks pb_below_y219] [get_cells -hierarchical -filter {IS_PRIMITIVE}]
}
opt_design
place_design -directive Explore
phys_opt_design -directive AggressiveExplore
report_timing_summary -max_paths 10 -file $out.place_timing.rpt
route_design -directive Explore
phys_opt_design -directive AggressiveExplore
report_timing_summary -max_paths 20 -file $out.timing.rpt
report_utilization -file $out.util.rpt
report_timing -max_paths 300 -nworst 1 -path_type summary -file $out.paths.rpt
report_design_analysis -congestion -complexity -timing -max_paths 20 -file $out.analysis.rpt
report_route_status -file $out.route_status.rpt
write_checkpoint -force $out.dcp
