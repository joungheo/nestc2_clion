#### JO added (2026-12-10, docs/evta_alu_rqacc.md): place and route a single-tree design incrementally from a routed design that met
#### timing (e.g. the 2b build's rt_t8.dcp for the 2b + RQACC=1 netlist: only the ALU loop of compute changed), so the cells and nets
#### with the same names keep their sites and routes; then post-route phys_opt as po.tcl. g2a_retime.tcl (multi4 flow dir) on <out>.dcp
#### writes the bitstream (and lowers the MMCM if setup is still short).
#### usage (in the build's vivado dir): vivado -mode batch -source incr_impl.tcl -tclargs <opt.dcp> <reference routed.dcp> <out> [directive] [fix pattern] [oc ns]
####   directive (read_checkpoint -incremental -directive): TimingClosure (default here) | RuntimeOptimized | Quick
#### Vivado 2020.1 runs the incremental flow only when at least 80 % of the cells and 75 % of the nets match (config_implementation
#### autoIncr.cellMatch / autoIncr.netMatch, 80..100 / 75..100: cannot go lower); else it silently runs the default flow. Here it
#### stops instead. The HLS compute modules get new internal names when HLS reschedules: the 2b + RQACC=1 netlist matched 79.84 %
#### of the cells of the 2b build (multi4: 59 %), so it did not apply there.
set opt [lindex $argv 0]; set ref [lindex $argv 1]; set out [lindex $argv 2]
set dir [expr {[llength $argv] > 3 ? [lindex $argv 3] : "TimingClosure"}]
open_checkpoint $opt
#### JO added (2026-12-15, docs/resnet50_optimization.md 5.26): the incremental placer / phys_opt put cells above the fence
#### pblock (pb_below_y219, SLICE rows up to Y218) into the board's defective row Y219 ("_s2": lane 1 of the store hung on the
#### board): no SLICE site from row Y219 up may be used
set_property PROHIBIT true [get_sites -regexp {SLICE_X\d+Y(219|2[2-9]\d|[3-9]\d\d)}]
#### the same for the BRAM / DSP sites that reach row Y219 or lie above it (a RAMB36 at Y44 left 9 nets with PIPs in the row)
set_property PROHIBIT true [get_sites -regexp {(RAMB36_X\d+Y(4[3-9]|[5-9]\d|\d{3})|(RAMB18|DSP48E2)_X\d+Y(8[6-9]|9\d|\d{3}))}]
catch {config_implementation {autoIncr.Impl.RejectBehavior Terminate}}
#### JO added (2026-12-19, docs/evta_resource_shrink.md 10.7): two more optional arguments
####   [fix pattern]  the reused primitive cells whose name matches it stay at the reference's sites (read_checkpoint -fix_objects),
####                  e.g. vta_i/gemm_sa_0/* (the GEMM kept where it met its clock; "-" = none). Fixing everything outside a new
####                  block made the new block's paths worse (the placer can only use the holes left).
####   [oc ns]        extra setup uncertainty on the EVTA clock during place / route, removed before the last phys_opt (0 = none;
####                  0.03 never helped on this design)
set fixp [expr {[llength $argv] > 4 ? [lindex $argv 4] : "-"}]
set oc [expr {[llength $argv] > 5 ? [lindex $argv 5] : 0}]
if {$oc > 0} { set_clock_uncertainty -setup $oc [get_clocks clk_out1_vta_pll_clk_0] }
if {$fixp ne "-"} {
  set fx [get_cells -hier -filter "IS_PRIMITIVE && NAME =~ $fixp && PRIMITIVE_LEVEL != INTERNAL"]
  puts "CHK fix_objects [llength $fx] cells"
  read_checkpoint -incremental $ref -directive $dir -fix_objects $fx
} else {
read_checkpoint -incremental $ref -directive $dir
}
place_design
phys_opt_design -directive AggressiveExplore
route_design
report_incremental_reuse -file $out.reuse.rpt
foreach d {AggressiveExplore AlternateFlowWithRetiming AggressiveExplore} {
  if {[get_property SLACK [get_timing_paths -max_paths 1 -setup]] >= 0} break
  phys_opt_design -directive $d
  puts "CHK after $d WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold]]"
}
if {$oc > 0} {
  set_clock_uncertainty -setup 0 [get_clocks clk_out1_vta_pll_clk_0]
  foreach d {AggressiveExplore AggressiveExplore} { if {[get_property SLACK [get_timing_paths -max_paths 1 -setup]] >= 0} break; phys_opt_design -directive $d }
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
