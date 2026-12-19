#!/bin/bash
#### JO added (2026-12-19, docs/evta_resource_shrink.md 10.7): place and route one synthesized netlist (the opt dcp of
#### "VTA_IMPL_TO_STEP=opt_design make bin ...") from scratch with several placer directives at once (scripts/impl_var.tcl each) and
#### print each one's slack per clock and the defective-row check. Use a result only with both clock WNS >= 0 and "Y219 cells 0 nets 0".
#### usage (host): scripts/place_variants.sh <build vivado dir> [directive ...]
####   default directives: Explore ExtraNetDelay_high ExtraNetDelay_low AltSpreadLogic_high AltSpreadLogic_medium
####                       ExtraPostPlacementOpt ExtraTimingOpt EarlyBlockPlacement   (8 Vivados, about 7 GB and 8 threads each, 1-1.5 h)
####   results: <dir>/s_<directive>.dcp / .log / .timing.rpt; then scripts/write_bit.tcl on the one chosen
D=$(cd "$1" && pwd) || exit 1; shift
S=$(cd "$(dirname "$0")" && pwd)
DIRS=${@:-Explore ExtraNetDelay_high ExtraNetDelay_low AltSpreadLogic_high AltSpreadLogic_medium ExtraPostPlacementOpt ExtraTimingOpt EarlyBlockPlacement}
export PATH=$HOME/bin_sudo_docker:$PATH
[ -f $D/vta.runs/impl_1/vta_wrapper_opt.dcp ] || { echo "no $D/vta.runs/impl_1/vta_wrapper_opt.dcp"; exit 1; }
{ echo "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh"; echo "cd $D"
  for d in $DIRS; do echo "vivado -mode batch -nojournal -log s_$d.log -source $S/impl_var.tcl -tclargs $D/vta.runs/impl_1/vta_wrapper_opt.dcp s_$d $d > /dev/null 2>&1 &"; done
  echo wait; } > $D/place_variants_run.sh
docker exec -u ubuntu vivado2020-build bash $D/place_variants_run.sh
for d in $DIRS; do echo "$d: $(grep '^CHK clk_out[12]\|^CHK Y219\|^ERROR' $D/s_$d.log | sed 's/clk_out1_vta_pll_clk_0/EVTA/; s/clk_out2_vta_pll_clk_0/GEMM/; s/^CHK //' | tr '\n' ';')"; done
