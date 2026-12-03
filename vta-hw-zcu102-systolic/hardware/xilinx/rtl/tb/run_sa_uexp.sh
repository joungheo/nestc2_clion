#!/bin/bash
# #### JO added (2026-12-02, docs/evta_gemm_2clk.md §4): xsim of sa_uexp (uop loop expander) against gemm_sa_issue's loops
# (tb_sa_uexp.sv). usage: rtl/tb/run_sa_uexp.sh [seeds...] (default 1 2 3); GAP=<% idle insn> RDY=<% ready> N=<insns>
# Work dir: build/rtl_sim_uexp
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/rtl_sim_uexp
mkdir -p $W
SEEDS=${@:-1 2 3}
export PATH=$HOME/bin_sudo_docker:$PATH
docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
  xvlog -sv $R/sa_uexp.v $T/tb_sa_uexp.sv > xvlog.log 2>&1 || { tail -20 xvlog.log; exit 1; }; \
  xelab -timescale 1ns/1ps tb_sa_uexp -s tb > xelab.log 2>&1 || { grep -E 'ERROR' xelab.log | head -20; exit 1; }"
for s in $SEEDS; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg seed=$s -testplusarg gap=${GAP:-20} -testplusarg rdy=${RDY:-70} -testplusarg n=${N:-400} > xsim_s$s.log 2>&1"
  grep -E '^RESULT|^ERR|TIMEOUT' $W/xsim_s$s.log | head -12
done
