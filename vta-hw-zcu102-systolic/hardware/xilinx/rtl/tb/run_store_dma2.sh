#!/bin/bash
# #### JO added (2026-12-15, docs/resnet50_optimization.md §5.26): store_dma2 (the store with two lanes) testbench in xsim.
#   [RES=1] [POOL=1] rtl/tb/run_store_dma2.sh [seed ...]     random instructions (par / not, both halves), DRAM against the model
#   PERF=1|2 [RES=1 PERFRES=1] ROWB=256 ROWS=8 LAT=100 rtl/tb/run_store_dma2.sh   two STOREs, one per half (1: par, 2: not)
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/rtl_sim_store2
mkdir -p $W
docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
  xvlog -sv $R/store_dma.v $R/store_dma2.v $T/tb_store_dma2.sv > xvlog.log 2>&1 || { grep -E 'ERROR|WARNING' xvlog.log | head -20; exit 1; }; \
  xelab -timescale 1ns/1ps tb_store_dma2 -generic_top RES=${RES:-0} -generic_top POOL=${POOL:-0} -s tb > xelab.log 2>&1 || { grep -E 'ERROR|WARNING: \[VRFC' xelab.log | head -20; exit 1; }"
if [ -n "$PERF" ]; then
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg perf=$PERF -testplusarg rowb=${ROWB:-256} -testplusarg rows=${ROWS:-8} -testplusarg lat=${LAT:-100} -testplusarg perfres=${PERFRES:-0} -testplusarg rbp=${RBP:-0} > xsim_perf.log 2>&1"
  grep -E '^PERF|ERROR' $W/xsim_perf.log
  exit 0
fi
for s in "${@:-1}"; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg seed=$s -testplusarg n=${N:-300} -testplusarg lat=${LAT:-40} -testplusarg jit=${JIT:-20} -testplusarg bp=${BP:-20} -testplusarg dbg=${DBG:-0} -testplusarg rbp=${RBP:-20} > xsim_$s.log 2>&1"
  grep -E '^RESULT|^ERROR' $W/xsim_$s.log | head -12
done
