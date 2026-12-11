#!/bin/bash
# #### JO added (2026-12-07, 32 x 32 GEMM, docs/evta_gemm_2clk.md §10.9): xsim of gemm_sa K2 = 1, O2 = 1 (tb_gemm_sa_o2.sv, model
# in the bench). usage: rtl/tb/run_gemm_sa_o2.sh [seeds...] (default 1 2 3); NI=<instructions> GAP=<% idle> KPP=<% kp runs>
# OPP=<% op runs> MAXL=<longest run>
# RSP=<% reset instructions> BIP=<% of them bias resets>, PK=1 (2b) the packed arrays, DWP=<% depthwise window instructions>
# (#### JO 2026-12-09, DW2), RQA=<% rq-acc instructions> (#### JO 2026-12-11, GRQA). Work dir: build/rtl_sim_o2
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/rtl_sim_o2
mkdir -p $W
SEEDS=${@:-1 2 3}
export PATH=$HOME/bin_sudo_docker:$PATH
docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
  xvlog -sv $R/sa_pe.v $R/sa_array.v $R/sa_ctrl.v $R/sa_rmw.v $R/sa_dw.v $R/sa_pe_pk.v $R/sa_array_pk.v $R/gemm_sa.v $T/tb_gemm_sa_o2.sv \
    \$XILINX_VIVADO/data/verilog/src/glbl.v > xvlog.log 2>&1 || { grep -E 'ERROR' xvlog.log | head -20; exit 1; }; \
  xelab -L unisims_ver -timescale 1ns/1ps -generic_top PK=${PK:-0} tb_gemm_sa_o2 glbl -s tb > xelab.log 2>&1 || { grep -E 'ERROR' xelab.log | head -20; exit 1; }"
for s in $SEEDS; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg seed=$s -testplusarg ni=${NI:-30} -testplusarg gap=${GAP:-20} -testplusarg kpp=${KPP:-70} -testplusarg maxl=${MAXL:-40} -testplusarg opp=${OPP:-70} -testplusarg rsp=${RSP:-15} -testplusarg bip=${BIP:-50} -testplusarg dwp=${DWP:-0} -testplusarg rqa=${RQA:-0} > xsim_s$s.log 2>&1"
  grep -E '^RESULT|^acc\[|  got|  exp' $W/xsim_s$s.log | head -8
done
