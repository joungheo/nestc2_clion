#!/bin/bash
# #### JO added (2026-11-30, docs/evta_dma.md): store_dma testbench in xsim (Vivado 2020.1 docker).
#   rtl/tb/run_store_dma.sh [seed ...]            random instructions, DRAM contents against the model of the HLS store (RDLAT=1|2)
#   RES=1 rtl/tb/run_store_dma.sh [seed ...]    #### JO (2026-12-11): with the residual add (random parameters, read slave)
#   POOL=1 [RES=1] rtl/tb/run_store_dma.sh [seed ...]   #### JO (2026-12-13): with max pool instructions
#   PERF=1 ROWB=256 ROWS=512 LAT=100 rtl/tb/run_store_dma.sh   cycles per row of one big LOAD
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/rtl_sim_store
mkdir -p $W
docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
  xvlog -sv $R/store_dma.v $T/tb_store_dma.sv > xvlog.log 2>&1 || { grep -E 'ERROR|WARNING' xvlog.log | head -20; exit 1; }; \
  xelab -timescale 1ns/1ps tb_store_dma -generic_top RDLAT=${RDLAT:-1} -generic_top RES=${RES:-0} -generic_top POOL=${POOL:-0} -s tb > xelab.log 2>&1 || { grep -E 'ERROR|WARNING: \[VRFC' xelab.log | head -20; exit 1; }"
if [ -n "$PERF" ]; then
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg perf=1 -testplusarg rowb=${ROWB:-256} -testplusarg rows=${ROWS:-512} -testplusarg lat=${LAT:-100} -testplusarg perfres=${PERFRES:-0} -testplusarg rbp=${RBP:-0} > xsim_perf.log 2>&1"
  grep -E '^PERF|ERROR' $W/xsim_perf.log
  exit 0
fi
for s in "${@:-1}"; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg seed=$s -testplusarg n=${N:-300} -testplusarg lat=${LAT:-40} -testplusarg jit=${JIT:-20} -testplusarg bp=${BP:-20} -testplusarg dbg=${DBG:-0} -testplusarg rbp=${RBP:-20} > xsim_$s.log 2>&1"
  grep -E '^RESULT|^ERROR' $W/xsim_$s.log | head -12
done
