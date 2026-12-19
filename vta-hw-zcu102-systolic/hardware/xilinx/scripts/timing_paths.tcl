#### JO added (2026-12-19, docs/evta_resource_shrink.md 10.6): where a routed design's timing is tight. Per EVTA / GEMM clock: the
#### number of endpoints whose setup slack is below 0 / 0.01 / 0.02 / 0.03 / 0.05 / 0.1 ns, then the 12 worst paths with slack,
#### logic levels, logic and net delay, clock skew, uncertainty, whether the incremental flow reused the two end cells, their sites
#### and pins; and report_design_analysis -congestion into ta_<tag>.cong.rpt. Reads only.
#### usage: vivado -mode batch -nojournal -log ta_<tag>.log -source timing_paths.tcl -tclargs <routed.dcp> <tag>;  grep '^TA' ta_<tag>.log
lassign $argv dcp tag
open_checkpoint $dcp
foreach c {clk_out1_vta_pll_clk_0 clk_out2_vta_pll_clk_0} {
  set per [get_property PERIOD [get_clocks $c]]
  set ps [get_timing_paths -max_paths 20000 -nworst 1 -setup -group $c -slack_lesser_than 0.100]
  foreach b {0 0.010 0.020 0.030 0.050 0.100} { set n 0; foreach p $ps { if {[get_property SLACK $p] < $b} { incr n } }; puts "TA $tag $c period $per endpoints with slack < $b : $n" }
  set i 0
  foreach p [lrange $ps 0 11] {
    set dp [get_property DATAPATH_DELAY $p]; set ld [get_property DATAPATH_LOGIC_DELAY $p]; set nd [get_property DATAPATH_NET_DELAY $p]
    set ec [get_cells -of [get_property ENDPOINT_PIN $p]]; set sc [get_cells -of [get_property STARTPOINT_PIN $p]]
    set ru "?"; catch { set ru "[get_property REUSE_STATUS $sc]/[get_property REUSE_STATUS $ec]" }
    puts "TA $tag $c #$i slack [get_property SLACK $p] lv [get_property LOGIC_LEVELS $p] data $dp logic $ld net $nd skew [get_property SKEW $p] unc [get_property UNCERTAINTY $p] reuse $ru loc [get_property LOC $sc] -> [get_property LOC $ec] : [get_property STARTPOINT_PIN $p] -> [get_property ENDPOINT_PIN $p]"
    incr i
  }
}
report_design_analysis -congestion -file ta_$tag.cong.rpt
