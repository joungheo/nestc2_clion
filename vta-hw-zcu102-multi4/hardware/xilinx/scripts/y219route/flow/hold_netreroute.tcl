#### JO added (2026-12-06, docs/evta_gemm_2clk.md §10.6)
# unroute the whole source net of the last failing hold path and let the incremental timing-driven router (with its hold fix) route it
# usage: -tclargs <in.dcp> <out>
# The full route_design may move nets into row Y219: then write_edif, Y219RWRoute.java -Dtd=0 and route_s.tcl again (README).
set in [lindex $argv 0]; set out [lindex $argv 1]
open_checkpoint $in
proc rown {} { set r 0; foreach t [get_tiles -regexp {INT_X\d+Y219}] { foreach n [get_nets -quiet -of $t] { if {[llength [get_pips -quiet -of $n -filter "TILE == $t"]]} { incr r } } }; return $r }
set p [get_timing_paths -hold -max_paths 1]
set n [get_nets -of [lindex [get_pins -of $p] 0]]
puts "CHK net $n slack [get_property SLACK $p] row [rown]"
route_design -unroute -nets $n
if {[catch {route_design} e]} { puts "CHK route failed: $e" }
set err [llength [get_nets -quiet -hier -filter {TYPE == SIGNAL && ROUTE_STATUS != ROUTED && ROUTE_STATUS != INTRASITE && ROUTE_STATUS != NOLOADS}]]
set h [get_property SLACK [get_timing_paths -hold -max_paths 1]]; set w [get_property SLACK [get_timing_paths -max_paths 1]]
set rn [rown]
puts "CHK WHS $h WNS $w row $rn open $err"
report_timing_summary -file $out.timing.rpt
report_route_status -file $out.route.rpt
write_checkpoint -force $out.dcp
if {$err == 0 && $h >= 0 && $w >= 0 && $rn == 0} { write_bitstream -force $out.bit; puts "CHK bit written" }
