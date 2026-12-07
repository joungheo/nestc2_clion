#### JO added (2026-12-06, docs/evta_gemm_2clk.md §10.6)
# multi4 2clka (rs_mg2a): add the reset multicycles the build lost (XDC 'if'), lower the MMCM (both clocks by the same
# factor; clk_f / clk_s stays 1.375 >= 9 / 7) until setup is met, hold fix, write <out>.dcp / .edf for Y219RWRoute.
# usage: -tclargs <in.dcp> <out> [first step k: mult - 0.125 k] [bit]
#### JO changed (2026-12-07): also the single tree's routed design (one EVTA, HP clock clk_out1_vta_hp_pll_0): EVTAs that are not
#### there are skipped, clocks that are not there are not printed; "bit" writes <out>.bit (no row Y219 step on the single tree)
set in [lindex $argv 0]; set out [lindex $argv 1]
open_checkpoint $in
set rf {IS_SEQUENTIAL && (NAME =~ vta_i/proc_sys_reset*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/hpslice_rst*/U0/ACTIVE_LOW_PR_OUT_DFF* || NAME =~ vta_i/smc_*/*areset_reg* || NAME =~ vta_i/axi_xbar*/*areset_reg*)}
set r [get_cells -quiet -hier -filter $rf]
puts "CHK reset ffs [llength $r]"
set_multicycle_path -setup 2 -from $r
set_multicycle_path -hold 1 -from $r
foreach c {clk_out1_vta_pll_clk_0 clk_out2_vta_pll_clk_0 clk_out1_vta_hp_pll_0_1 clk_out1_vta_hp_pll_0} {
  if {![llength [get_clocks -quiet $c]]} continue
  puts "CHK $c WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup -group $c]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold -group $c]]"
}
set m [get_cells vta_i/pll_clk/inst/mmcme4_adv_inst]
set m0 [get_property CLKFBOUT_MULT_F $m]; set d [get_property DIVCLK_DIVIDE $m]
puts "CHK MMCM DIV $d MULT $m0 O0 [get_property CLKOUT0_DIVIDE_F $m] O1 [get_property CLKOUT1_DIVIDE $m]"
#### the gemm_2clka max delays are numbers (one clk_f period at read time): set them again to the new clk_f period at every step
#### (the round trip 9 Tf <= 7 Ts holds since the ratio is fixed)
proc g2a_md {} {
  set cs [get_clocks clk_out1_vta_pll_clk_0]; set cf [get_clocks clk_out2_vta_pll_clk_0]; set tf [get_property PERIOD $cf]
  for {set i 0} {$i < 4} {incr i} {
    set xa [get_cells -quiet -hier -filter "NAME =~ vta_i/gemm_sa_$i/* && (NAME =~ *xa_* || NAME =~ *qrg_r_reg*)"]
    if {![llength $xa]} continue
    set_max_delay -datapath_only $tf -from $xa -to $cf
    set_max_delay -datapath_only $tf -from $xa -to $cs
    set_max_delay -datapath_only $tf -from $cs -to [get_cells -hier -filter "NAME =~ vta_i/gemm_sa_$i/*xa_rn1_reg*"]
  }
}
set k0 [expr {[llength $argv] > 2 ? [lindex $argv 2] : 1}]
set ok 0
for {set k $k0} {$k <= 200} {incr k} {
  set mult [expr {$m0 - 0.125 * $k}]
  if {100.0 * $mult / $d < 800.0} { puts "CHK VCO below 800"; break }
  set_property CLKFBOUT_MULT_F $mult $m
  g2a_md
  set w [get_property SLACK [get_timing_paths -max_paths 1 -setup]]
  if {$k % 4 == 0 || $w >= 0} { puts "CHK mult $mult periods [get_property PERIOD [get_clocks clk_out1_vta_pll_clk_0]] [get_property PERIOD [get_clocks clk_out2_vta_pll_clk_0]] WNS $w" }
  if {$w >= 0} { set ok 1; break }
}
if {!$ok} { puts "CHK no multiplier met setup"; report_timing -max_paths 3 -file $out.worst.rpt; exit 1 }
foreach c {clk_out1_vta_pll_clk_0 clk_out2_vta_pll_clk_0 clk_out1_vta_hp_pll_0_1 clk_out1_vta_hp_pll_0} {
  if {![llength [get_clocks -quiet $c]]} continue
  puts "CHK $c WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup -group $c]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold -group $c]]"
}
if {[get_property SLACK [get_timing_paths -max_paths 1 -hold]] < 0} {
  phys_opt_design -directive ExploreWithAggressiveHoldFix
  puts "CHK after hold fix WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold]]"
}
report_timing_summary -file $out.timing.rpt
write_checkpoint -force $out.dcp
write_edif -force $out.edf
if {[lindex $argv 3] eq "bit"} { write_bitstream -force $out.bit }
puts CHK_DONE
