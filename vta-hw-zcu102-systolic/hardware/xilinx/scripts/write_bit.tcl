#### JO added (2026-12-19, docs/evta_resource_shrink.md 11): bitstream and utilization reports of a routed checkpoint as it is (no
#### clock change; scripts/y219route/flow/retarget.tcl lowers the MMCM when setup is short).
#### usage: vivado -mode batch -nojournal -log wb.log -source write_bit.tcl -tclargs <routed.dcp> <out>
####   -> <out>.bit, <out>.utilization.rpt, <out>.hier_util.rpt; then python3 vtabundles_xcmpl/hwtest/bit2bin.py <out>.bit <name>.bin
lassign $argv in out
open_checkpoint $in
puts "CHK all WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold]]"
report_utilization -file $out.utilization.rpt
report_utilization -hierarchical -hierarchical_depth 3 -file $out.hier_util.rpt
write_bitstream -force $out.bit
puts CHK_DONE
