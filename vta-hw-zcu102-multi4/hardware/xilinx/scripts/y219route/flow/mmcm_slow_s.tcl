#### JO added (2026-12-06, docs/evta_gemm_2clk.md §10.6)
# lower only clk_out1 (EVTA clock) of pll_clk in a routed design: CLKOUT0_DIVIDE_F up in 0.125 steps until setup and hold pass;
# clk_out2 (GEMM) keeps its divider, so the gemm_2clka max delays (one clk_f period) stay valid.  usage: -tclargs <in.dcp> <out>
set in [lindex $argv 0]; set out [lindex $argv 1]
open_checkpoint $in
set m [get_cells vta_i/pll_clk/inst/mmcme4_adv_inst]
foreach k {CLKFBOUT_MULT_F DIVCLK_DIVIDE CLKOUT0_DIVIDE_F CLKOUT1_DIVIDE} { puts "CHK $k [get_property $k $m]" }
set d [get_property CLKOUT0_DIVIDE_F $m]
for {set i 0} {$i < 12} {incr i} {
  set w [get_property SLACK [get_timing_paths -max_paths 1]]; set h [get_property SLACK [get_timing_paths -hold -max_paths 1]]
  puts "CHK div $d clk_s [format %.2f [expr {1000.0/[get_property PERIOD [get_clocks clk_out1_vta_pll_clk_0]]}]] clk_f [format %.2f [expr {1000.0/[get_property PERIOD [get_clocks clk_out2_vta_pll_clk_0]]}]] WNS $w WHS $h"
  if {$w >= 0 && $h >= 0} break
  set d [expr {$d + 0.125}]; set_property CLKOUT0_DIVIDE_F $d $m
}
report_timing_summary -file $out.timing.rpt
report_route_status -file $out.route.rpt
write_checkpoint -force $out.dcp
if {$w >= 0 && $h >= 0} { write_bitstream -force $out.bit; puts "CHK bit written" }
