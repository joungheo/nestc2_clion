#!/bin/bash
# #### JO added (2026-12-19): rtl/fetch_rtl.v random test (tb_fetch.sv). usage: rtl/tb/run_fetch.sh [seeds...] (default 1 2 3)
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/tb_fetch; mkdir -p $W
export PATH=$HOME/bin_sudo_docker:$PATH
S="source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null"
docker exec -u ubuntu -w $W vivado2020-build bash -c "$S; xvlog -sv $R/fetch_rtl.v $T/tb_fetch.sv > xvlog.log 2>&1 || { grep ERROR xvlog.log | head; exit 1; }; xelab tb_fetch -s tbf > xelab.log 2>&1 || { grep ERROR xelab.log | head; exit 1; }" || exit 1
for s in ${@:-1 2 3}; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "$S; xsim tbf -R -testplusarg seed=$s > xsim_s$s.log 2>&1"; grep -E '^RESULT|^ERR|TIMEOUT' $W/xsim_s$s.log | head -8
done
