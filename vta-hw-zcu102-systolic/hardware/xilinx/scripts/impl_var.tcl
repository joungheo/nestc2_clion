#### JO added (2026-12-10, docs/evta_alu_rqacc.md): one more placement of a synthesized single-tree design (the opt dcp of a make bin)
#### with another placer directive, as the multi4 Y219 flow does with VTA_PLACE_DIRECTIVE: several run at once and the best one is kept
#### (multi4 _rqa: the same netlist missed timing with four directives and met it at the original clocks with AltSpreadLogic_high).
#### usage (in the build's vivado dir): vivado -mode batch -source impl_var.tcl -tclargs <opt.dcp> <out> <place directive> [route directive]
#### then g2a_retime.tcl <out>.dcp rt_<out> 0 bit (multi4 flow dir) writes the bitstream, lowering the MMCM only if setup is short
set opt [lindex $argv 0]; set out [lindex $argv 1]; set pdir [lindex $argv 2]
set rdir [expr {[llength $argv] > 3 ? [lindex $argv 3] : "AggressiveExplore"}]
open_checkpoint $opt
place_design -directive $pdir
phys_opt_design -directive AggressiveExplore
route_design -directive $rdir
foreach d {AggressiveExplore AlternateFlowWithRetiming AggressiveExplore} {
  if {[get_property SLACK [get_timing_paths -max_paths 1 -setup]] >= 0} break
  phys_opt_design -directive $d
  puts "CHK after $d WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold]]"
}
foreach c {clk_out1_vta_pll_clk_0 clk_out2_vta_pll_clk_0 clk_out1_vta_hp_pll_0} {
  puts "CHK $c WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup -group $c]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold -group $c]]"
}
write_checkpoint -force $out.dcp
report_timing_summary -file $out.timing.rpt
report_route_status -file $out.route.rpt
