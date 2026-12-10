#### JO added (2026-12-10, docs/evta_alu_rqacc.md): a routed multi4 2clka design at other EVTA / GEMM clocks, placement and routing
#### kept: the pll_clk MMCM set to DIVCLK <div>, MULT <mult>, CLKOUT0 (EVTA) <o0>, CLKOUT1 (GEMM) <o1> (100 MHz in: EVTA =
#### 100 mult / (div o0), GEMM = 100 mult / (div o1); GEMM >= 9/7 EVTA for the gemm_2clka round trip), the gemm_2clka max delays set
#### again to the new GEMM period (as g2a_retime.tcl), then post-route phys_opt while setup is short. Rows Y219: route_s.tcl on <out>.dcp
#### (and Y219RWRoute.java if phys_opt moved nets into the row).  usage: -tclargs <in.dcp> <out> <div> <mult> <o0> <o1>
lassign $argv in out div mult o0 o1
open_checkpoint $in
set m [get_cells vta_i/pll_clk/inst/mmcme4_adv_inst]
puts "CHK MMCM was DIV [get_property DIVCLK_DIVIDE $m] MULT [get_property CLKFBOUT_MULT_F $m] O0 [get_property CLKOUT0_DIVIDE_F $m] O1 [get_property CLKOUT1_DIVIDE $m]"
set_property DIVCLK_DIVIDE $div $m
set_property CLKFBOUT_MULT_F $mult $m
set_property CLKOUT0_DIVIDE_F $o0 $m
set_property CLKOUT1_DIVIDE $o1 $m
set cs [get_clocks clk_out1_vta_pll_clk_0]; set cf [get_clocks clk_out2_vta_pll_clk_0]; set tf [get_property PERIOD $cf]
puts "CHK periods EVTA [get_property PERIOD $cs] GEMM $tf"
for {set i 0} {$i < 4} {incr i} {
  set xa [get_cells -quiet -hier -filter "NAME =~ vta_i/gemm_sa_$i/* && (NAME =~ *xa_* || NAME =~ *qrg_r_reg*)"]
  if {![llength $xa]} continue
  set_max_delay -datapath_only $tf -from $xa -to $cf
  set_max_delay -datapath_only $tf -from $xa -to $cs
  set_max_delay -datapath_only $tf -from $cs -to [get_cells -hier -filter "NAME =~ vta_i/gemm_sa_$i/*xa_rn1_reg*"]
}
proc chk {tag} {
  foreach c {clk_out1_vta_pll_clk_0 clk_out2_vta_pll_clk_0 clk_out1_vta_hp_pll_0_1} {
    puts "CHK $tag $c WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup -group $c]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold -group $c]]"
  }
}
chk before
foreach d {AggressiveExplore AlternateFlowWithRetiming AggressiveExplore AggressiveFanoutOpt} {
  if {[get_property SLACK [get_timing_paths -max_paths 1 -setup]] >= 0} break
  phys_opt_design -directive $d
  puts "CHK after $d WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup]]"
}
chk after
report_timing_summary -file $out.timing.rpt
write_checkpoint -force $out.dcp
write_edif -force $out.edf
