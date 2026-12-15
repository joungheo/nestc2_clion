#### JO added (2026-12-10, docs/evta_alu_rqacc.md): one more placement of a synthesized single-tree design (the opt dcp of a make bin)
#### with another placer directive, as the multi4 Y219 flow does with VTA_PLACE_DIRECTIVE: several run at once and the best one is kept
#### (multi4 _rqa: the same netlist missed timing with four directives and met it at the original clocks with AltSpreadLogic_high).
#### usage (in the build's vivado dir): vivado -mode batch -source impl_var.tcl -tclargs <opt.dcp> <out> <place directive> [route directive]
#### then g2a_retime.tcl <out>.dcp rt_<out> 0 bit (multi4 flow dir) writes the bitstream, lowering the MMCM only if setup is short
set opt [lindex $argv 0]; set out [lindex $argv 1]; set pdir [lindex $argv 2]
set rdir [expr {[llength $argv] > 3 ? [lindex $argv 3] : "AggressiveExplore"}]
open_checkpoint $opt
#### JO added (2026-12-15, docs/resnet50_optimization.md 5.26): the incremental placer / phys_opt put cells above the fence
#### pblock (pb_below_y219, SLICE rows up to Y218) into the board's defective row Y219 ("_s2": lane 1 of the store hung on the
#### board): no SLICE site from row Y219 up may be used
set_property PROHIBIT true [get_sites -regexp {SLICE_X\d+Y(219|2[2-9]\d|[3-9]\d\d)}]
#### the same for the BRAM / DSP sites that reach row Y219 or lie above it (a RAMB36 at Y44 left 9 nets with PIPs in the row)
set_property PROHIBIT true [get_sites -regexp {(RAMB36_X\d+Y(4[3-9]|[5-9]\d|\d{3})|(RAMB18|DSP48E2)_X\d+Y(8[6-9]|9\d|\d{3}))}]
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
#### JO added (2026-12-15): cells and routes in the defective row (both must be 0 for the board)
set y219c [llength [get_cells -quiet -hier -filter {IS_PRIMITIVE && LOC =~ SLICE_X*Y219}]]
set y219n {}
foreach t [get_tiles -regexp {.*_X\d+Y219}] { foreach n [get_nets -quiet -of $t] { if {[llength [get_pips -quiet -of $n -filter "TILE =~ *Y219"]]} { lappend y219n $n } } }
puts "CHK Y219 cells $y219c nets [llength [lsort -unique $y219n]]"
report_timing_summary -file $out.timing.rpt
report_route_status -file $out.route.rpt
