#### JO added (2026-12-10, docs/evta_alu_rqacc.md): place and route a single-tree design incrementally from a routed design that met
#### timing (e.g. the 2b build's rt_t8.dcp for the 2b + RQACC=1 netlist: only the ALU loop of compute changed), so the cells and nets
#### with the same names keep their sites and routes; then post-route phys_opt as po.tcl. g2a_retime.tcl (multi4 flow dir) on <out>.dcp
#### writes the bitstream (and lowers the MMCM if setup is still short).
#### usage (in the build's vivado dir): vivado -mode batch -source incr_impl.tcl -tclargs <opt.dcp> <reference routed.dcp> <out> [directive]
####   directive (read_checkpoint -incremental -directive): TimingClosure (default here) | RuntimeOptimized | Quick
#### Vivado 2020.1 runs the incremental flow only when at least 80 % of the cells and 75 % of the nets match (config_implementation
#### autoIncr.cellMatch / autoIncr.netMatch, 80..100 / 75..100: cannot go lower); else it silently runs the default flow. Here it
#### stops instead. The HLS compute modules get new internal names when HLS reschedules: the 2b + RQACC=1 netlist matched 79.84 %
#### of the cells of the 2b build (multi4: 59 %), so it did not apply there.
set opt [lindex $argv 0]; set ref [lindex $argv 1]; set out [lindex $argv 2]
set dir [expr {[llength $argv] > 3 ? [lindex $argv 3] : "TimingClosure"}]
open_checkpoint $opt
catch {config_implementation {autoIncr.Impl.RejectBehavior Terminate}}
read_checkpoint -incremental $ref -directive $dir
place_design
phys_opt_design -directive AggressiveExplore
route_design
report_incremental_reuse -file $out.reuse.rpt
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
