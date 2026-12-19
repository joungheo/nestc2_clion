# 하드웨어 판 관리: 어느 bitstream이 어느 소스와 vtalib의 짝인가 (2026-11-27)

하드웨어는 같은 dir(`vta-hw-zcu102-systolic`, `vta-hw-zcu102-multi4`)에서 계속 고친다. vtalib도 같은 dir(`vtalib-zcu102-systolic`)에서 따라 고친다.
그래서 예전 bitstream을 다시 돌릴 때 필요한 것을 이 문서에 모았다.

- bitstream마다 무엇으로 만들었는지(소스 commit, make 명령, WNS) 남기는 법
- 어떤 vtalib / 실행 파일로 돌리는지
- 정말 예전 vtalib가 필요할 때 어떻게 하는지

판마다 더한 기능과 시간은 [evta_isa_ext.md](evta_isa_ext.md) §5에, 이름 조각의 뜻은 그 절의 "bitstream 이름 읽는 법"에 있다.

용어:

- **tag**: git에서 commit 하나에 붙인 이름(`git tag`). 지워지지 않는 책갈피다.
- **worktree**: 같은 저장소의 다른 commit을 다른 dir에 꺼낸 것(`git worktree add`). 지금 트리를 건드리지 않는다.
- **보관 dir**: 보드의 `/home/xilinx/JO/npuprg/bit/`. 문서에 `bit/…`로 적힌 곳이다. bitstream마다 dir 하나가 있고, 그 안에 `.bin` / `.bit` / 보고서 / `README.md` / `build_info.txt`가 있다.
- **실행 파일 세트**: 시험한 실행 파일을 weights, int8 입력과 함께 보관한 것(`bit/exe_sets/<이름>/`).

## 1. 원칙: 최신 vtalib가 예전 bitstream도 돌린다

- vtalib-systolic은 실행할 때 `/tmp/evta_bitstream`(실행 스크립트가 쓰는 bitstream 이름)을 읽는다. 이름 조각으로 기능을 켜고 끈다.
  - 기능과 이름 조각: `_rq`, `bias`, `_alux<k>`, `_amul`, `_dw`, `<n>evta`
  - 끄는 변수: `EVTA_REQUANT`, `EVTA_BIAS_RESET`, `EVTA_ALUX`, `EVTA_ALUMUL`, `EVTA_DWU`
- 새 ISA 비트는 명령의 빈 비트(pad)에 넣었다(`bias_reset`, `rq_*`, `alu_op_ext*`, `dw_win`, uop `dw` / `emit`). 예전 하드웨어는 그 비트를 보지 않는다.
- 그래서 **대부분은 최신 실행 파일에 `BIN=<예전 판>`만 주면 된다**(§4.1).
  - 예: 2026-11-26의 실행 파일 하나로 `_amul` / `_amul_dw` / `_alux3` / `_alux3_dw`를 모두 돌렸고, 모두 0 differ였다.
- **이 원칙을 지키려고 새 기능마다 이렇게 한다.**
  1. 이름 조각을 새로 정한다.
  2. 빈 비트를 쓴다.
  3. 끄는 `EVTA_*` 변수를 둔다.
  4. 예전 판에서는 예전 경로로 돈다.
- **같은 이름으로 동작이 바뀌는 하드웨어 변경은 하지 않는다.**
  - 예: ALU 깊이가 바뀌어 hazard 규칙이 달라지는 것.
  - 해야 하면 이름을 바꾼다. `_rq2`처럼 고친 판은 vtalib가 같은 것으로 본다.
- 깨지는 경우가 생기면 §4.3으로 예전 vtalib를 다시 빌드한다.
  - 예: 명령 필드의 자리나 폭을 바꿈(2026-09의 `memory_type` 3 → 2 bit 같은 것).
- 버퍼 크기(single 16/16/19/18, multi 16/15/18/17)는 판 종류마다 정해져 있다. 빌드 dir(`BUNDLE_SET`)이 고르므로 판 버전과는 따로다.

- **이름의 단어:** vtalib은 bitstream 파일 이름의 단어로 기능을 켠다. 단어마다의 make 옵션, 읽는 함수, 이름이 회로와 다를 때 생기는 일은 [evta_user_manual.md](evta_user_manual.md) §2.2.1에 있다. 파일 이름은 바꾸지 않는다. 다음 빌드부터는 회로의 기능 레지스터로 읽게 한다(같은 절 끝).

## 2. 기록: 무엇으로 만든 bitstream인가

| 무엇 | 어디에 | 누가 쓰나 |
|---|---|---|
| bitstream의 소스 commit, 고치지 않고 빌드한 파일(diff), make 변수, WNS / WHS, 클럭, 자원 | `build_info.txt`: `make bin`이 export dir에 `<이름>.build_info.txt`로, 보관 dir에는 `build_info.txt`로 | `utils/hwver/build_info.sh`(Makefile이 부른다, 2026-11-27부터) |
| 사람이 읽는 요약 + 기계가 모은 사실 | 보관 dir의 `README.md`: 위는 바뀐 것 / 이전 판 / 쓰는 법 / 보드 확인 / 문서, 아래 `bit_readme` 표시 사이는 파일과 md5, 이름 풀이, `build_info.txt` 요약, WNS, 자원 | 사람 + `utils/hwver/bit_readme.py`(2026-12-03; 그 전 dir에도 모두 돌렸다. README가 없던 옛 dir 14개는 문서에서 채웠다) |
| 기본 판의 소스 | git tag `hw-<종류>-<기능>-<날짜>` | 사람(§3) |
| 실행 파일이 어느 vtalib commit인가 | 실행 파일 안 `NESTC_BUILD` 문자열(`run_prof.sh`, `bininfo.sh`가 출력) | `build_stamp.cmake`(2026-11-24부터) |
| bundle이 어느 컴파일러 commit인가 | bundle `.cpp`의 `// model-compiler:` 줄 | model-compiler |
| 시험한 실행 파일 | `bit/exe_sets/<이름>/`의 `MANIFEST.txt`(md5, `NESTC_BUILD`, model-compiler 줄) | `vtabundles_xcmpl/save_exe_set.sh` |

**`make bin`이 자동으로 하는 것** (네 하드웨어 트리 모두: systolic, multi4, single, multi2):

1. HLS를 시작할 때 `<hls dir>/src_hls.txt`를 쓴다. 거기에 git commit과 commit 안 된 하드웨어 파일 목록이 들어간다. 그런 파일이 있으면 `src_hls.txt.diff`도 쓴다.
2. Vivado를 시작할 때 `<vivado dir>/src_vivado.txt`를 같은 방식으로 쓴다.
3. `.bin`이 생기면 `export/<이름>.build_info.txt`를 쓴다.
   - 내용: 두 stamp, `VTA_*` make 변수(`VTA_SYSTOLIC`, `VTA_DWU`, `VTA_FREQ`, `VTA_IMPL_STRATEGY` …), 타이밍 요약, 클럭, LUT / FF / BRAM / DSP.
   - diff 파일도 옆에 복사한다.

**사람이 하는 것** (make 뒤의 단계, 보드에 올릴 때):

```bash
# 배선 뒤 단계(phys_opt, mmcm_set.tcl, multi4 y219 흐름)를 거친 최종 .bin은 그 단계의 보고서로 다시 쓴다
utils/hwver/build_info.sh write <최종 .bin> --src <hls dir>/src_hls.txt --src <vivado dir>/src_vivado.txt \
    --timing <마지막 timing.rpt> --util <util.rpt> --step "<단계 1과 WNS>" --step "<단계 2와 WNS>" --out <dir>/build_info.txt
# 보드 보관 dir에 .bin / .bit / 보고서 / build_info.txt / README.md를 둔다 (bit/evta_<종류>_<기능>_<MHz>MHz_<yymmdd>/)
# README.md는 utils/hwver/bit_readme.py로 만든다 (2026-12-03): 위 다섯 줄은 처음 한 번 인자로, 아래 사실은 다시 돌릴 때마다 새로 쓴다
python3 utils/hwver/bit_readme.py bit/<dir> --title "<한 줄 요약>" --what "<이전 판 대비 바뀐 것, make 명령, 클럭 조정>" \
    --base "<이전 판 dir>" --use "<vtalib / 실행 파일 / 환경 변수>" --test "<보드 확인, 성능>" --doc "<자세한 문서 §>"
# 보드 시험이나 쓰임이 정해지면 줄을 더한다 (key: 날짜 내용)
utils/hwver/build_info.sh add bit/<dir>/build_info.txt test "probes 40/40, EVTA_RES_CHECK 7 models 0 differ"
utils/hwver/build_info.sh add bit/<dir>/build_info.txt role "SYS_BIN of hw_multievtax4 since 2026-11-26"
utils/hwver/build_info.sh add bit/<dir>/build_info.txt exe  "exe_sets/<set>: <결과>"
```

- 기본 판이 되면 §3에 줄을 더하고, 빌드에 쓴 commit에 tag를 붙인다(`git tag -a <이름> <commit> -m "<bin> ..."; git push origin <이름>`).
- 2026-11-27 전의 판은 stamp가 없었다. 주요 판 8개(§3 표의 systolic 판)의 `build_info.txt`는 README와 문서, git 기록에서 채워 넣었다(`note: backfilled` 줄).
  - 소스는 날짜로 맞춘 tag commit이다. 빌드할 때 작업 트리가 그 commit과 바이트까지 같았는지는 확인할 수 없다.

## 3. 주요 판 (보드 `/lib/firmware`, 보관 dir `bit/`)

| 번호 | bitstream<br>(`vtahw_zcu102_1x16_i8w8a32_` 뒤) | md5<br>앞 8자 | 소스 tag<br>(= commit) | 쓰임 |
|---|---|---|---|---|
| 1 | `16_16_19_18_380mhz.bin`, `16_15_18_17_4evta_380mhz.bin` 등 |  | `hw-hls-380-261028`<br>(`709b616`) | `BIN` 기본(`run_all.sh`, HLS vtalib) |
| 2 | `16_16_19_18_sa_400mhz_rq.bin` | 56645900 | `hw-single-sa-rq-261104`<br>(`8ff0e4b`) | single 기본 11-04 ~ 11-21 |
| 3 | `16_15_18_17_4evta_sa_400mhz_`<br>`rq.bin` | 6a7b3df3 | `hw-multi4-sa-rq-261104`<br>(`797a4ad`) | multi4 기본 11-04 ~ 11-23 |
| 4 | `16_16_19_18_sa_alux3_400mhz_`<br>`rq.bin` | 52616f85 | `hw-single-alux3-261115`<br>(`8191320`) | **single 기본(11-22부터)** |
| 5 | `16_15_18_17_4evta_sa_amul_`<br>`400mhz_hp322_rq.bin` | 12824472 | `hw-multi4-amul-261123`<br>(`4b80d48`) | multi4 기본 11-24 ~ 11-25 |
| 6 | `16_15_18_17_4evta_sa_amul_dw_`<br>`400mhz_hp304_rq.bin` | 8ebdfbb4 | `hw-multi4-amul-dw-261125`<br>(`818a73c`) | multi4 기본 11-26 ~ 12-01 |
| 7 | `16_16_19_18_sa_alux3_dw_387mhz_`<br>`rq.bin` | 641d91ba | `hw-single-alux3-dw387-261126`<br>(`818a73c`) | MobileNetV2용(`BIN=`) |
| 8 | `16_16_19_18_sa_alux3_dw_383mhz_`<br>`rq.bin`, `_375mhz_rq.bin` | 93ce01ba<br>3680407d | (387과 같음), 375는 tag 없음 | 쓰지 않음 / 첫 시험판 |
| 9 | `16_15_18_17_4evta_sa_amul_dw_`<br>`dma2_396mhz_hp333_rq.bin` | 7bbe32c4 | `hw-multi4-amul-dw-dma2-261201`<br>(12-02 커밋) | multi4 기본 12-02 ~ 12-06 |
| 10 | `16_16_19_18_sa_alux3_p2c2_dma2_`<br>`333mhz_rq.bin` | c15dac36 | `hw-single-p2c2-333-261202`<br>(12-02 커밋) | GEMM 4배 시험판(`BIN=`) |
| 11 | `16_16_19_18_sa_amul_dw_p2c2_`<br>`dma2_392mhz_rq.bin` | f0251da5 | `hw-single-amdw-p2c2-392-261202`<br>(12-02 커밋) | CNN이 가장 빠른 시험판(`BIN=`; DeiT는 느림) |
| 12 | `16_16_19_18_sa_amul_dw_2clk_`<br>`dma2_278mhz_rq.bin` | cfba01c0 | (12-03 커밋) | 2-clock GEMM 시험판(`BIN=`) |
| 13 | `16_15_18_17_3evta_sa_amul_p2c2_`<br>`dma2_379mhz_hp333_rq.bin` | cbce7f5e | (12-03 커밋) | EVTA 3개 p2c2 크기 시험(`BIN=`, `MULTI_MASK=7`) |
| 14 | `16_15_18_17_4evta_sa_amul_dw_`<br>`2clk_dma2_263mhz_rq.bin` | 577ed139 | (12-03 다음 커밋) | EVTA 4개 2-clock GEMM 시험판(`BIN=`) |
| 15 | `16_16_19_18_sa_amul_dw_2clk_`<br>`dma2_w2u_290mhz_rq.bin` | 39011107 | (12-05 커밋) | 2-clock 기준판 12-04 ~ 12-05(`BIN=`) |
| 16 | `16_16_19_18_sa_amul_dw_2clka9_`<br>`dma2_w2_403mhz_g580_rq.bin` | fbb797bc | (12-05 커밋) | 2-clock 기준판, single 기본 12-06(`BIN=`) |
| 17 | `16_15_18_17_4evta_sa_amul_dw_`<br>`2clka9_dma2_360mhz_g495_bn_`<br>`hp313_rq.bin` | 7d10c03f | `hw-multi4-g2b-261207`<br>(`8465730`) | **multi4 기본(12-07부터)**: 4개 동시 Resnet18 215.4 fps |
| 18 | `16_16_19_18_sa_amul_dw_2clka9_`<br>`dma2_w2_363mhz_g522_k2_rq.bin` | 22ef4099 | `hw-single-k2-261207`<br>(`8465730`) | single 기본 12-07 오전: 32 x 16 GEMM, Resnet18 11.80 ms |
| 19 | `16_16_19_18_sa_amul_dw_2clka9_`<br>`dma2_w2_403mhz_g580_bn_k2_`<br>`rq.bin` | 3483a8f6 | (12-07 다음 커밋) | **single 기본(12-07 오후부터)**: Resnet18 10.86 ms |
| 20 | `16_16_19_18_sa_amul_dw_2clka9_`<br>`dma2_w2_403mhz_g580_bn_k2_`<br>`o2pkh_rq.bin` | e0cdec32 | `hw-single-o2pkh-261208`<br>(12-08 커밋) | **single `SYS_BIN` 12-08부터** |
| 21 | `16_16_19_18_sa_amul_dw_2clka9_`<br>`dma2_w2_373mhz_g537_bn_k2_`<br>`o2pkh_dw2_rq.bin` | 64958f03 | (12-09 커밋) | 시험판(`BIN=`) |
| 22 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_dma2_w2_398mhz_g572_bn_`<br>`k2_o2pkh_rq.bin` | 594553be | (12-10 커밋) | single 기본 12-10 ~ 11 |
| 23 | `16_15_18_17_4evta_sa_amul_dw_`<br>`rqa_2clka9_dma2_360mhz_g495_bn_`<br>`hp282_rq.bin` | 552dc484 | (12-10 커밋) | multi4 기본 12-10 오전 |
| 24 | `16_15_18_17_4evta_sa_amul_dw_`<br>`rqa_2clka9_dma2_360mhz_g495_bn_`<br>`hp333_rq.bin` | 90a99c3a | (12-10 커밋 다음) | multi4 기본 12-10 낮 |
| 25 | `16_15_18_17_4evta_sa_amul_dw_`<br>`rqa_2clka9_dma2_350mhz_g525_bn_`<br>`hp333_rq.bin` | 41fec193 | (12-10 커밋 다음) | **multi4 기본(12-10 저녁부터)** |
| 26 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_dma2_w2_st1_387mhz_g556_`<br>`bn_k2_o2pkh_grqa_rq.bin` | – | (12-11, 커밋 전) | 시험판: Resnet50Tv 15.59, Resnet18 6.58 ms(클럭이 낮아 gsi보다 느림) |
| 27 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_dma2_w2i_st1_396mhz_`<br>`g569_bn_k2_o2pkh_grqa_rq.bin` | 780ed677 | (12-11, 커밋 전) | single 기본(12-11): Resnet50Tv 15.15 ms(처리량) |
| 28 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_dma2_w2i_st1_sr_390mhz_`<br>`g560_bn_k2_o2pkh_grqa_rq.bin` | 6c14f61a | (12-11, 커밋 전) | single 기본(12-11 밤 ~ 12-12) |
| 29 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_opg_dma2_w2i_st1_sr_`<br>`378mhz_g544_bn_k2_o2pkh_grqa_`<br>`rq.bin` | 062a0787 | (12-12 커밋) | single 기본(12-12 낮 잠깐) |
| 30 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_opg_dma2_w2i_st1_sr_`<br>`396mhz_g569_bn_k2_o2pkh_grqa_`<br>`rq.bin` | 66cd879f | (12-12 커밋) | single 기본(12-12 저녁) |
| 31 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_opg_bf_dma2_w2i_st1_sr_`<br>`392mhz_g564_bn_k2_o2pkh_grqa_`<br>`rq.bin` | 0052e9dc | (12-12 밤, 커밋 전) | single 기본(12-12 밤 ~ 12-13) |
| 32 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_opg_bf_dma2_w2i_st1_sr_`<br>`sp_403mhz_g580_bn_k2_o2pkh_`<br>`grqa_rq.bin` | 3b0f6988 | c7d8cbf | single 기본(12-13 밤 ~ 12-16) |
| 33 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_opg_bf_dma2_w2i_st03j_`<br>`sr_sp_403mhz_g580_bn_k2_o2pkh_`<br>`grqa_rq.bin` | 5a008569 | `hw-single-best-st03j-261217` | single 기본(12-16 ~ 18), **가장 빠른 single 판(§3.1)** |
| 34 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_opg_bf_dma2_w2i_st03j_`<br>`sr_sp_wc512_403mhz_g580_bn_k2_`<br>`o2pkh_grqa_rq.bin` | a5c89ad1 | `hw-single-wc512-261218` | single 기본(12-18 낮): weight 버퍼 반(BRAM 239), vtalib-systolic 12-18 이후만 ([evta_resource_shrink.md](evta_resource_shrink.md) §6) |
| 35 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_opg_bf_dma2_w2i_st03j_`<br>`sr_sp_wc512_tcf_403mhz_g580_bn_k2_`<br>`o2pkh_grqa_rq.bin` | 3b758010 | `hw-single-tcf-261218` | single 기본(12-18 저녁 ~ 12-19): 34 + SmartConnect 대신 얇은 연결과 읽기 FIFO(LUT 59,354, BRAM 243), 실행 파일은 34의 것 그대로 ([evta_resource_shrink.md](evta_resource_shrink.md) §7) |
| 36 | `16_16_19_18_sa_amul_dw_rqa_`<br>`2clka9_opg_bf_dma2_w2i_st03j_`<br>`sr_sp_wc512_tcf_cr_fr_403mhz_`<br>`g580_bn_k2_o2pkh_grqa_rq.bin` | 41d7fc3a | `hw-single-crfr-261219` | **single 기본(12-19부터)**: 35 + compute와 fetch를 RTL로(HLS 블록 없음, LUT 47,731, BRAM 225.5). placer `EarlyBlockPlacement` 배치(EVTA 클럭 여유 +0.049 ns). 12-19 오전의 같은 이름 파일(md5 9c2bfc1f, `ExtraTimingOpt` 배치, 같은 소스와 출력)을 대신한다, 실행 파일은 34의 것 그대로 ([evta_resource_shrink.md](evta_resource_shrink.md) §10 – 11) |

- **줄의 순서는 만든 때의 순서다**(위가 오래된 것, 맨 아래가 가장 새 것). 같은 날의 판은 만든 순서대로다. 날짜는 tag 이름 끝(`-26MMDD`)이나 tag 칸의 커밋 날짜에 있다.
- **표의 bitstream 이름은 폭 때문에 여러 줄로 끊어 썼다.** 끊긴 조각을 이으면 한 이름이다. 끊지 않은 이름과 만든 법, vtalib, 결과, 보관 dir은 아래 "판별 기록"에 같은 번호로 있다.
- 위 표에 없는 판(`_alu1_epr`, `_bias`, `_alux`, `_alux2`, `_amul`, `_amul_bc` …)과 그 vtalib는 [evta_isa_ext.md](evta_isa_ext.md) §5 표에 있다. 보관 dir README에 빌드 기록이 있는 것도 많다.
- 같은 commit에 두 판(`818a73c`)이 있는 것은 multi4와 single을 같은 소스로 만들었기 때문이다.
- tag 목록: `git tag -l 'hw-*' -n1`. ubun 쪽은 `git fetch --tags`로 받는다.

### 3.0 판별 기록 (표의 번호 순)

- **1. `16_16_19_18_380mhz.bin`, `16_15_18_17_4evta_380mhz.bin` 등**
  - 만든 법, WNS(ns): HLS GEMM 380 MHz, HP 333
  - vtalib-systolic: (`vta/vtalib`)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_380MHz_pass_261028/` 등
- **2. `16_16_19_18_sa_400mhz_rq.bin`**
  - 만든 법, WNS(ns): ExplorePostRoutePhysOpt, +0.039
  - vtalib-systolic: `d26c3e3` 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_sys_rq_400MHz_pass_261104/`
- **3. `16_15_18_17_4evta_sa_400mhz_rq.bin`**
  - 만든 법, WNS(ns): ExtraNetDelay_high + y219 흐름, +0.002
  - vtalib-systolic: `d26c3e3` 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_multi4_rq_400MHz_pass_261104/`
- **4. `16_16_19_18_sa_alux3_400mhz_rq.bin`**
  - 만든 법, WNS(ns): ExplorePostRoutePhysOpt, +0.022
  - vtalib-systolic: `8191320` 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_single_alux3_400MHz_261115/`; `exe_261126_38e3da6`, `exe_261123_398f358`
- **5. `16_15_18_17_4evta_sa_amul_400mhz_hp322_rq.bin`**
  - 만든 법, WNS(ns): y219 흐름 + HP 321.7 MHz, 0.000
  - vtalib-systolic: `398f358` 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_multi4_amul_400MHz_pass_261123/`
- **6. `16_15_18_17_4evta_sa_amul_dw_400mhz_hp304_rq.bin`**
  - 만든 법, WNS(ns): `VTA_CONTAIN=1` y219 흐름 + HP 304.3 MHz, +0.002
  - vtalib-systolic: `818a73c` 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_multi4_amul_dw_400MHz_261125/`; `exe_261126_38e3da6`, `exe_261127_6c862f4`
- **7. `16_16_19_18_sa_alux3_dw_387mhz_rq.bin`**
  - 만든 법, WNS(ns): ExtraTimingOpt → phys_opt → PLL 387.5, +0.010
  - vtalib-systolic: `818a73c` 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_single_alux3_dw_387MHz_261126/`; `exe_261127_6c862f4`
- **8. `16_16_19_18_sa_alux3_dw_383mhz_rq.bin`, `_375mhz_rq.bin`**
  - 만든 법, WNS(ns): PLL 383.3 / 375
  - vtalib-systolic: `818a73c` 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_single_alux3_dw_383MHz_261126/`, `..._375MHz_261125/`
- **9. `16_15_18_17_4evta_sa_amul_dw_dma2_396mhz_hp333_rq.bin`**
  - 만든 법, WNS(ns): `DMA=2`, `VTA_CONTAIN=1` y219 흐름 + PLL 395.8 MHz, HP 333 MHz, +0.002
  - vtalib-systolic: 12-02 커밋 이후(HP AFI QoS, [evta_dma.md](evta_dma.md) §8)
  - 보관 dir, 실행 파일 세트: `bit/evta_multi4_amul_dw_dma2_396MHz_261201/`
- **10. `16_16_19_18_sa_alux3_p2c2_dma2_333mhz_rq.bin`**
  - 만든 법, WNS(ns): `GEMM=p2c2 DMA=2`, `Performance_NetDelay_high`, `VTA_FENCE_EDGE=1`, +0.025
  - vtalib-systolic: 12-02 커밋 이후(`_p2c2`, bias 4벌; 그 전 vtalib은 결과가 틀림)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_alux3_p2c2_dma2_333MHz_261202/`
- **11. `16_16_19_18_sa_amul_dw_p2c2_dma2_392mhz_rq.bin`**
  - 만든 법, WNS(ns): `ALUMUL=1 DWU=1 GEMM=p2c2 DMA=2`, `Congestion_SpreadLogic_high` 400 → PLL 391.7 MHz, +0.011
  - vtalib-systolic: 12-02 p2c2 커밋 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_p2c2_dma2_392MHz_261202/`
- **12. `16_16_19_18_sa_amul_dw_2clk_dma2_278mhz_rq.bin`**
  - 만든 법, WNS(ns): `ALUMUL=1 DWU=1 GEMM=2clk DMA=2 FREQ=290`, `Performance_ExplorePostRoutePhysOpt` → MMCM 11.125: EVTA 278.1 / GEMM 556.25 MHz, +0.006
  - vtalib-systolic: 12-03 커밋 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_2clk_dma2_278MHz_261203/`
- **13. `16_15_18_17_3evta_sa_amul_p2c2_dma2_379mhz_hp333_rq.bin`**
  - 만든 법, WNS(ns): multi4 tree `NUM_EVTA=3 VTA_EVTA_LO=1 VTA_HP_MAP=0,1,3 ALUMUL=1 GEMM=p2c2 DMA=2`, Y219 흐름 → PLL 379.2 MHz, +0.003
  - vtalib-systolic: 12-03 커밋 이후(`EVTA_AFI_QOS=7,7,7,7`)
  - 보관 dir, 실행 파일 세트: `bit/evta_multi3_amul_p2c2_dma2_379MHz_261203/`
- **14. `16_15_18_17_4evta_sa_amul_dw_2clk_dma2_263mhz_rq.bin`**
  - 만든 법, WNS(ns): multi4 tree `ALUMUL=1 DWU=1 GEMM=2clk DMA=2 FREQ=290`, Y219 흐름 → MMCM 10.5: EVTA / HP 262.5, GEMM 525 MHz, +0.008
  - vtalib-systolic: 12-03 커밋 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_multi4_amul_dw_2clk_dma2_263MHz_261203/`
- **15. `16_16_19_18_sa_amul_dw_2clk_dma2_w2u_290mhz_rq.bin`**
  - 만든 법, WNS(ns): `ALUMUL=1 DWU=1 GEMM=2clk DMA=2 LOAD2P=1 FREQ=290 BUILD_TAG=w2u`, Explore, 290 / 580 MHz, 0.000
  - vtalib-systolic: 12-03 커밋 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_2clk_dma2_w2u_290MHz_261204/`
- **16. `16_16_19_18_sa_amul_dw_2clka9_dma2_w2_403mhz_g580_rq.bin`**
  - 만든 법, WNS(ns): `ALUMUL=1 DWU=1 GEMM=2clka ACCLAT=9 DMA=2 LOAD2P=1 FREQ=403 GFREQ=580`, Explore: EVTA 403.07 / GEMM 579.41 MHz 비동기, 0.000
  - vtalib-systolic: 12-03 커밋 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_2clka9_dma2_w2_403MHz_g580_261205/`
- **17. `16_15_18_17_4evta_sa_amul_dw_2clka9_dma2_360mhz_g495_bn_hp313_rq.bin`**
  - 만든 법, WNS(ns): multi4 tree `ALUMUL=1 DWU=1 GEMM=2clka ACCLAT=9 DMA=2 G2ABN=1`, Y219 흐름 + `g2a_retime.tcl` + HP `mmcm_hp_set.tcl` 45.0: EVTA 360 / GEMM 495 / HP 313 MHz
  - vtalib-systolic: 12-02 커밋 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_multi4_amul_dw_2clka9_dma2_360MHz_g495_bn_261207/`
- **18. `16_16_19_18_sa_amul_dw_2clka9_dma2_w2_363mhz_g522_k2_rq.bin`**
  - 만든 법, WNS(ns): `ALUMUL=1 DWU=1 GEMM=2clka ACCLAT=9 DMA=2 LOAD2P=1 K2=1`, 403 / 580에서 못 맞춰 `g2a_retime.tcl`로 EVTA 363.4 / GEMM 522.2 MHz, 0.000 이상
  - vtalib-systolic: 12-07 커밋 이후(`evtaK2`: `_k2` 판에서 입력 block 짝 지음; 그 전 vtalib도 돌지만 짝 없이 느림)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_363MHz_g522_261207/`
- **19. `16_16_19_18_sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_rq.bin`**
  - 만든 법, WNS(ns): 위 + `G2ABN=1 BUILD_TAG=dwp`, `sa_array` `gcr` max_fanout, inp `cascade_height 1`, `sa_dw` 곱 2단; 빌드만으로 EVTA 403.07 +0.030 / GEMM 579.41 0.000 ns(이름에서 `_dwp` 뺌)
  - vtalib-systolic: `8465730` 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_403MHz_g580_261207/`
- **20. `16_16_19_18_sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_o2pkh_rq.bin`**
  - 만든 법, WNS(ns): 위 + `O2=1 PK=1`(32 × 32, DSP 패킹, load의 weight clip `WCLIP`), `sa_rmw` `OREG`, `sa_ctrl` 레지스터 tready, `Congestion_SpreadLogic_medium` + 배선 뒤 phys_opt: EVTA 403.07 +0.031 / GEMM 579.41 0.000 / HP +0.180
  - vtalib-systolic: 12-08 커밋 이후(`_o2pkh`: O2, 소프트웨어 clip 없음)
  - 결과: Resnet18 8.97, Resnet50Tv 21.82, MobileNetV2Tf 7.17 ms(vtalib 두 반쪽 합치기 / 커널 수 2배 포함); −128 weight가 있는 모델은 출력이 조금 다름
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pkh_403MHz_g580_261208/`
- **21. `16_16_19_18_sa_amul_dw_2clka9_dma2_w2_373mhz_g537_bn_k2_o2pkh_dw2_rq.bin`**
  - 만든 법, WNS(ns): 2b + `DW2=1`(depthwise 블록 둘 / step), `Congestion_SpreadLogic_medium` −0.124 → `g2a_retime.tcl` MMCM 75.125: EVTA 373.29 +0.117 / GEMM 536.6 +0.001 / HP +0.102
  - vtalib-systolic: 12-09 DW2 커밋 이후(`_dw2`)
  - 결과: MobileNetV2Tf 7.157 ms(DW2 끔 7.459), Resnet 계열은 2b보다 4–5 % 느림
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pkh_dw2_373MHz_g537_261209/`
- **22. `16_16_19_18_sa_amul_dw_rqa_2clka9_dma2_w2_398mhz_g572_bn_k2_o2pkh_rq.bin`**
  - 만든 법, WNS(ns): 2b + `RQACC=1`(ALU `rq_acc`), `Performance_ExtraTimingOpt` → `po.tcl` → `g2a_retime.tcl` MMCM 80.125: EVTA 398.10 +0.028 / GEMM 572.26 +0.002
  - vtalib-systolic: 12-10 커밋 이후(`_rqa`: `VTARequantAcc`; 그 전 vtalib도 결과는 같고 빠르지 않을 뿐)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_rqa_2clka9_dma2_w2_k2_bn_o2pkh_398MHz_g572_261210/`
- **23. `16_15_18_17_4evta_sa_amul_dw_rqa_2clka9_dma2_360mhz_g495_bn_hp282_rq.bin`**
  - 만든 법, WNS(ns): g2b + `RQACC=1`, Y219 흐름 배치 `ExtraTimingOpt` → 배선 뒤 phys_opt → RapidWright → HP `mmcm_hp_set.tcl` 40.5: EVTA 360 / GEMM 495 / HP 281.7 MHz, +0.008
  - vtalib-systolic: 12-10 커밋 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_multi4_amul_dw_rqa_2clka9_dma2_360MHz_g495_bn_hp282_261210/`
- **24. `16_15_18_17_4evta_sa_amul_dw_rqa_2clka9_dma2_360mhz_g495_bn_hp333_rq.bin`**
  - 만든 법, WNS(ns): 바로 위 hp282 판과 같은 opt dcp, Y219 흐름 배치 `AltSpreadLogic_high`: 클럭 그대로 EVTA 360 / GEMM 495 / HP 333 MHz, +0.004
  - vtalib-systolic: 12-10 커밋 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_multi4_amul_dw_rqa_2clka9_dma2_360MHz_g495_bn_hp333_261210/`
- **25. `16_15_18_17_4evta_sa_amul_dw_rqa_2clka9_dma2_350mhz_g525_bn_hp333_rq.bin`**
  - 만든 법, WNS(ns): 바로 위 hp333 판의 배치 / 배선 그대로 MMCM만 DIV 1 MULT 10.5 O0 3.0 O1 2(`retarget.tcl`) + 배선 뒤 phys_opt: EVTA 350 / GEMM 525 / HP 333 MHz, 0.000
  - vtalib-systolic: 12-10 커밋 이후
  - 보관 dir, 실행 파일 세트: `bit/evta_multi4_amul_dw_rqa_2clka9_dma2_350MHz_g525_bn_hp333_261210/`
- **26. `16_16_19_18_sa_amul_dw_rqa_2clka9_dma2_w2_st1_387mhz_g556_bn_k2_o2pkh_grqa_rq.bin`**
  - 만든 법, WNS(ns): `_rqa` + `GRQA=1 STHP1=1`, `BUILD_TAG=gs1`, ETO −0.064 → MMCM 77.875: EVTA 386.8 / GEMM 556.2
  - vtalib-systolic: gsi 판(다음 줄)과 같음
  - 보관 dir, 실행 파일 세트: `/lib/firmware`만
- **27. `16_16_19_18_sa_amul_dw_rqa_2clka9_dma2_w2i_st1_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin`**
  - 만든 법, WNS(ns): `_rqa` + `GRQA=1`(`sa_rmw` rq round 3을 acc에도) + `STHP1=1`(store → HP1) + `INP2P=1`(inp LOAD 두 HP 포트), `BUILD_TAG=gsi`: 배선 −0.042 → `po.tcl` −0.028 → `g2a_retime.tcl` MMCM 79.625: EVTA 395.65 +0.072 / GEMM 568.75 +0.001 / HP +0.191
  - vtalib-systolic: 12-11 vtalib 이후(`_grqa`: `evtaGemmRqAcc`; 그 전 vtalib도 결과는 같음)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_rqa_2clka9_dma2_w2i_st1_k2_bn_o2pkh_grqa_396MHz_g569_261211/`
- **28. `16_16_19_18_sa_amul_dw_rqa_2clka9_dma2_w2i_st1_sr_390mhz_g560_bn_k2_o2pkh_grqa_rq.bin`**
  - 만든 법, WNS(ns): gsi + `STRES=1`(store가 residual을 HP1 read로 읽어 더함, `store_dma` RES), `BUILD_TAG=gsr`: 전체 배치 GEMM −0.178(보드에서 lane 15 출력이 틀림, 낮은 클럭에서도) → gsi 배선에서 `incr_impl.tcl`(cell 92.6 % 재사용) −0.052 → `g2a_retime.tcl` MMCM 78.5: EVTA 390.0 / GEMM 560.5, hold −0.006(store `w_rpar`)
  - vtalib-systolic: 12-11 저녁 vtalib 이후(`_sr_`: `evtaStoreRes`; 그 전 vtalib은 gsi처럼 돈다)
  - 결과: Resnet50Tv 15.06 → 14.24, Resnet18 6.39 → 5.25 ms(처리량)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_rqa_2clka9_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_390MHz_g560_261211/`
- **29. `16_16_19_18_sa_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_378mhz_g544_bn_k2_o2pkh_grqa_rq.bin`**
  - 만든 법, WNS(ns): `_sr` + `OPG=1`(out 버퍼 두 page, GEMM 명령 `out_page`, BRAM 287 → 303): 전체 배치 GEMM −0.101 → `g2a_retime.tcl` MMCM 76.125: EVTA 378.2 / GEMM 543.8. gsr 배선 incremental(cell 83 %)은 −0.397이라 버림
  - vtalib-systolic: 12-12 vtalib 이후(`_opg`: `evtaOutPage`; 그 전 vtalib은 `_sr` 판처럼 돈다)
  - 결과: Resnet50Tv 12.27 → 12.13, MobileNetV2Tf 5.35 → 5.24 ms(처리량, `_sr` 판 대비)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_378MHz_g544_261212/`
- **30. `16_16_19_18_sa_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin`**
  - 만든 법, WNS(ns): 378 MHz `_opg` 판과 같은 opt dcp를 배치 지시어 `AltSpreadLogic_high`로(`scripts/impl_var.tcl`): GEMM −0.026 → `g2a_retime.tcl` MMCM 79.75: EVTA 396.2 / GEMM 569.5. 다른 지시어: ExtraPostPlacementOpt −0.085, 기본(ExtraTimingOpt) −0.101
  - vtalib-systolic: 12-12 vtalib 이후(`_opg`)
  - 결과: Resnet50Tv 12.27 → 11.76, Resnet18 5.22 → 4.97, MobileNetV2Tf 5.35 → 5.09 ms(처리량, `_sr` 판 대비)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_396MHz_g569_261212/`
- **31. `16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_392mhz_g564_bn_k2_o2pkh_grqa_rq.bin`**
  - 만든 법, WNS(ns): `_opg` + `BFOLD=1`(GEMM `bias_add` / `bias_base`, `sa_ctrl` 주소 셈 + `tag_ra`, newrun을 `sa_uexp`로), `BUILD_TAG=b4`: 기본 배치는 혼잡으로 7 net 미배선 → `impl_var.tcl` AltSpreadLogic_medium GEMM −0.041 → `g2a_retime.tcl` MMCM 79.0: EVTA 392.5 / GEMM 564.3
  - vtalib-systolic: 12-12 밤 vtalib 이후(`_bf_`: `evtaBiasFold`; 그 전 vtalib은 `_opg` 판처럼 돈다)
  - 결과: Resnet50Tv 11.31 → 11.10, MobileNetV2Tf 5.09 → 5.03 ms(처리량, `EVTA_WGT_PP` 포함)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_392MHz_g564_261212/`
- **32. `16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`**
  - 만든 법, WNS(ns): `_bf` + `SPOOL=1`(`store_dma.v` `POOL`: STORE가 conv tile을 읽어 max pool, 명령 `spool` [191:160]): 기본 배치 GEMM −0.121, 배치 지시어 8가지 가장 좋은 것 −0.075 → `_bf` 392 판(`rt_med.dcp`)에서 `scripts/incr_impl.tcl` TimingClosure(셀 98.4 % 재사용): EVTA +0.022 / GEMM 0.000 → `g2a_retime.tcl` 원래 MMCM 81.125: EVTA 403.1 / GEMM 579.4
  - vtalib-systolic: c7d8cbf vtalib 이후(`_sp_`: `evtaStorePool`; 그 전 vtalib은 `_bf` 판처럼 돈다)
  - 결과: Resnet50Tv 11.11 → 10.45, Resnet18 5.00 → 4.42, MobileNetV2Tf 5.04 → 4.95 ms, 출력 같음(`resnet50_optimization.md` §5.22)
- **33. `16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`**
  - 만든 법, WNS(ns): `_sp`에서 `STHP1=1` 대신 `STALT=2`(store가 load의 SmartConnect 입력을 같이 씀: `store_dma_altx` + `sda_rjoin`, HP1 / `axi_smc2` 없음): 받아 두는 레지스터가 없는 첫 netlist EVTA −0.474 → AW / AR 레지스터를 넣고 `_sp`의 `v_incr2.dcp`에서 `scripts/incr_impl.tcl` TimingClosure(셀 94.3 % 재사용): EVTA +0.004 / GEMM 0.000 / HP +0.186, MMCM 그대로: EVTA 403.1 / GEMM 579.4. LUT 70,290 → 69,694
  - vtalib-systolic: dd68f77 vtalib 이후(HP0 쓰기 QoS 0; 그 전 것도 같은 결과로 돈다)
  - 결과: HP 포트 3 → 2, Resnet50Tv 9.78 → 9.73, MobileNetV2Tf 4.55 → 4.44 ms, 출력 같음(`resnet50_optimization.md` §5.34)
  - 보관 dir, 실행 파일 세트: `bit/evta_single_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_k2_bn_o2pkh_grqa_403MHz_g580_261216/`

**실행 파일 세트** (보드 `bit/exe_sets/`, 2026-11-27 저장, 모두 `run_exe_set.sh`로 다시 돌려 0 differ를 확인했다)

| 세트 | vtalib (`NESTC_BUILD`) | 들어 있는 것 | 크기 |
|---|---|---|---|
| `exe_261126_38e3da6` | `38e3da6` 11-26(= `evta_perf_latest.md`의 측정 판), 보드 `build_sys` / `build_multievtax4_sys` | single Resnet18, VGG16, DeiT, MobileNetV2; multi4 Resnet18, MobileNetV2 | 112 MB |
| `exe_261127_6c862f4` | `6c862f4` 11-27(ubun의 `INPUT_PIPELINE`까지) | single / multi4 MobileNetV2Tf | 26 MB |
| `exe_261123_398f358` | `398f358` 11-23(`old_vtalib.sh hw-multi4-amul-261123`로 만든 것, §4.3) | single MobileNetV2Tf | 5.5 MB |
| `exe_261217_best_st03j` | `fa24e9c` 12-17(`_pcsysU8d`, uint8 입력 기본) | single Resnet50Tv, Resnet50, Resnet18, MobileNetV2Tf, MobileNetV2, VGG16, DeiT (§3.1) | 103 MB |

### 3.1 가장 빠른 single 판 (2026-12-17 기록)

자원(LUT, FF, BRAM, DSP)을 줄이는 일을 시작하기 전의 성능 기준이다. 이 뒤의 판은 하드웨어를 줄이면서 조금씩 느려질 수 있으므로, 이 판을 그대로 다시 쓸 수 있게 묶어 둔다.

| 무엇 | 어디 |
|---|---|
| 소스 (하드웨어, vtalib, 공통 main, 문서) | git tag `hw-single-best-st03j-261217` |
| bitstream | 보드 `/lib/firmware/vtahw_..._st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin` (md5 5a008569) |
| 보관 dir (`.bin`, `.bit`, `.hwh`, 보고서, `build_info.txt`, `README.md`,<br>배선까지 끝난 checkpoint `k_incr.dcp` md5 8b158ea9) | 보드 `bit/evta_single_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_k2_bn_o2pkh_grqa_403MHz_g580_261216/` |
| 실행 파일 7개 + weights + 입력 | 보드 `bit/exe_sets/exe_261217_best_st03j/` |
| 빌드 dir (합성 결과 `opt_j2.dcp`, `k_incr.dcp`; git에 없음) | ubuntu2 `vta-hw-zcu102-systolic/build/hardware/xilinx/vivado/zcu102_..._st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa/` |

- **구성:** EVTA 1개, 32 × 32 GEMM(1,024 DSP 곱셈 = 2,048 MAC / GEMM clock), EVTA 403.1 / GEMM 579.4 / HP 333 MHz, HP 포트 2개.
- **자원:** LUT 69,694, FF 94,348, BRAM36 303, DSP 605 (DPU B4096 1개: LUT 53,540, BRAM36 257, DSP 562).
- **성능 (uint8 입력 = DPU 벤치마크와 같은 범위, 100장 연속, 1 core):**

| 모델 | 1장<br>ms | fps | 비고 |
|---|---|---|---|
| Resnet50Tv | 9.88 | 101.2 | 828 GOPS, DPU S(79.92 fps)의 127 % |
| Resnet50 | 9.85 | 101.6 | |
| Resnet18 | 4.11 | 243.1 | |
| MobileNetV2Tf | 4.46 | 224.3 | |
| MobileNetV2 | 4.46 | 224.2 | |
| VGG16 (CIFAR-10) | 1.88 | 531.7 | |
| DeiT-tiny | 67.1 | 14.9 | 이 판에는 ALU 확장이 없다 |

- **다시 돌리기 (보드, 빌드 없이):**

```bash
cd /home/xilinx/JO/npuprg/nestc2_clion/nest-compiler
sudo /bin/sh -c "BIN=vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin \
  vtabundles_xcmpl/run_exe_set.sh exe_261217_best_st03j -n 100"
```

- **소스로 되돌리기:** `git checkout hw-single-best-st03j-261217`(또는 `utils/hwver/old_vtalib.sh`, §4.3). bitstream을 다시 만들 일이 있으면 `k_incr.dcp`에서 `write_bitstream`만 하면 된다(배치·배선을 다시 하면 같은 timing이 나온다는 보장이 없다).
- 자세한 과정: [resnet50_optimization.md](resnet50_optimization.md) §5.34–5.36, 입력 범위: [evta_dpu_compare.md](evta_dpu_compare.md) §6.13.

## 4. 예전 판을 다시 돌리기

### 4.1 대부분: 최신 실행 파일 + `BIN=`

```bash
# 보드, vtabundles_xcmpl/
sudo /bin/sh -c "BIN=vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_400mhz_hp322_rq.bin hw_multievtax4/script/run_prof.sh -s _sys -n 25 MultiEVTAMobileNetV2TfTest"
sudo /bin/sh -c "EVTA_DWU=0 BIN=<_dw 판> ..."          # 같은 판에서 새 기능만 끄고 비교
```

- 실행 스크립트가 판 이름을 `/tmp/evta_bitstream`에 쓰므로, vtalib가 그 판에 있는 기능만 쓴다.
- 결과는 "그 판의 하드웨어 + 지금 소프트웨어"다. 예전에 문서에 적힌 시간과 다를 수 있다. 소프트웨어가 그 뒤 빨라졌기 때문이다.

### 4.2 그때 잰 실행 파일 그대로: 저장한 세트

```bash
# 보드, vtabundles_xcmpl/ (bitstream을 실행 파일마다 다시 올리고, 세트 dir의 weights / i8 입력으로 돈다)
sudo /bin/sh -c "BIN=<판> ./run_exe_set.sh exe_261126_38e3da6 -n 25 hw/Resnet18Test hw/MobileNetV2Test"
sudo /bin/sh -c "EVTA_RES_CHECK=1 BIN=<판> ./run_exe_set.sh exe_261127_6c862f4 -n 2"      # Dir를 안 주면 세트 전체
# 새 세트 저장 (sudo 필요 없음): 실행 파일(*Bundle_sys 또는 -s <끝 이름>), *.weights.bin, i8/, multi_model.h
./save_exe_set.sh exe_<yymmdd>_<vtalib commit> hw/<Dir> hw_multievtax4/<Dir> ...
./save_exe_set.sh -s _pcsysv_hw-multi4-amul-261123 exe_261123_398f358 hw/MobileNetV2TfTest
```

- **언제 저장하나:** 판을 기본으로 바꿀 때, 또는 문서에 시간을 적을 때. 그 측정에 쓴 실행 파일을 남긴다.
  - 크기를 생각해 모델 전부가 아니라 대표 몇 개만 남긴다. 보드 디스크(`/`)는 2026-11-27에 92 % 차 있다.
- 세트 이름은 `exe_<날짜>_<vtalib commit>`이다. bitstream의 `build_info.txt`에 `exe:` 줄로 어느 세트로 무엇을 확인했는지 적는다.
- 세트 실행 파일은 그때의 main을 쓴다. 그래서 출력 형식이 다를 수 있다.
  - 예: `exe_261123_398f358`은 PC `hw/`의 옛 main이라 `THROUGHPUT` 줄이 없고 `Inference time`(100회 합)만 나온다. `run_exe_set.sh`는 둘 다 보여 준다.

### 4.3 정말 예전 vtalib가 필요할 때: worktree + 새 build dir

```bash
# PC (nestc-build 컨테이너에서 cross build) 또는 보드 (native, make -j2)
utils/hwver/old_vtalib.sh <tag|commit> [single|multievtax4] <target> ...
#   예: utils/hwver/old_vtalib.sh hw-multi4-amul-261123 single vtaMobileNetV2TfBundle
```

- 하는 일:
  1. `<tree>/../nestc_hwver/<이름>/`에 그 commit을 worktree로 꺼낸다(343 MB, 처음 한 번). 지금 트리와 main 브랜치는 그대로다.
  2. `vtabundles_xcmpl/build_pc[_m4]_pcsysv_<이름>`(PC) 또는 `build[_multievtax4]_sysv_<이름>`(보드)를 만든다. `-DVTALIB=<worktree>/vtalib-zcu102-systolic`이다.
  3. target을 빌드한다.
- 실행 파일은 `hw*/<Dir>/<target>_pcsysv_<이름>` / `_sysv_<이름>`이다. 이름이 `_pcsys` / `_sys`로 시작하므로 `run_prof.sh -s <그 이름>`이 systolic 판을 올린다. PC에서 만든 것은 scp로 보드에 보낸다.
- **bundle은 지금 것을 쓴다**(`hw*/<Dir>/`의 `.cpp` / weights). 예전 vtalib에 없는 함수를 bundle이 부르면 link가 실패한다.
  - 그때는 같은 worktree에서 컴파일러(`Debug2_remote`)를 빌드하고 bundle을 다시 만들어야 한다. 시간이 많이 든다. 거의 필요 없을 것이다.
- 2026-11-27 시험: `hw-multi4-amul-261123`(vtalib `398f358`, 11-23)으로 MobileNetV2Tf를 PC에서 cross build했다. 11-25 컴파일러 bundle이 그대로 link됐다.
  - `_sa_amul_400mhz_rq` / `_alux3` 판에서 `EVTA_RES_CHECK` 152건 0 differ, 282였다.
  - 1장 약 15.4 ms였다(옛 main, 100회 합 1538–1567 ms, float 입력, 첫 장 포함). 지금 판(int8 입력, 첫 장 뺌)은 13.06 ms인데, 조건이 달라 그대로 비교하지는 않는다.
- 정리: `git worktree remove <tree>/../nestc_hwver/<이름>`, build dir은 `rm -rf`.

### 4.4 예전 컴파일러까지 그대로: 단계별로 다시 재기 (2026-12-17)

§4.3은 vtalib만 예전 것이고 bundle은 지금 것이다. 예전 최적화 단계를 그때의 조건으로 다시 재려면 컴파일러도 그 commit의 것이어야 한다(bundle이 부르는 함수와 schedule이 commit마다 다르다). Resnet50Tv의 앞 단계를 이렇게 다시 쟀다([resnet50_optimization.md](resnet50_optimization.md) §0).

```bash
# PC, 트리의 루트에서 (nestc-build 컨테이너를 쓴다. commit마다 컴파일러 빌드 약 10분)
utils/hwver/old_step.sh <commit> <tag>
#   예: utils/hwver/old_step.sh 46afca1 p3
#   EXTRA="<model-compiler 옵션>"  PROF=<profile .yaml[.gz]>  MODELS="c t"(기본) | c | t
#   예: EXTRA="-vta-evta-avgpool=false" utils/hwver/old_step.sh bf20900 q3n
scp -r ../nestc_hwver/steps_out/<tag>_* xilinx@<보드>:/home/xilinx/JO/steps/

# 보드, 트리의 루트에서. cfg 파일의 한 줄: <tag> <bitstream 끝 이름> [환경변수=값 ...]
#   예: p4 sa_400mhz_rq EVTA_CONV_BURST=0
sudo sh utils/hwver/old_step_run.sh <cfg 파일>
```

- **하는 일(PC, `old_step.sh` → `old_step_docker.sh`):**
  1. `<tree>/../nestc_hwver/r50tv_steps/`에 그 commit을 worktree로 꺼낸다. 처음 한 번 만들고(2.0 GB, `glow`와 `vta/vtalib`도 그 commit의 submodule commit으로), 다음부터는 commit만 바꾼다. 지금 트리와 `Debug2_remote`는 그대로다.
  2. 그 안의 `Debug2_remote`에서 `model-compiler` / `image-classifier`를 빌드한다.
  3. Caffe2(`c`)와 torchvision(`t`) Resnet50을 그때의 `Resnet50Test` 생성 명령(그림 1장 profile)으로 컴파일한다. 모델 파일은 지금 트리의 `Debug2_remote`에 있는 것이다.
  4. 그 commit의 `vtabundles_xcmpl`, `vtalib-zcu102-systolic`, main으로 문장별 시간 실행 파일을 cross build한다(`-DBUNDLE_TIMED=ON`). 결과는 `../nestc_hwver/steps_out/<tag>_<c|t>/`다.
- **보드(`old_step_run.sh`):** cfg의 줄마다 bitstream을 올리고 두 모델을 8번씩 돌려 뒤 3번의 시간과 분류 결과를 찍는다. 목록 전체를 두 번 돈다. 끝에 single `SYS_BIN`을 다시 올린다.
- **bitstream은 다시 만들지 않는다.** 보드 `/lib/firmware`에 남아 있는 그때의 `.bin`을 쓴다.
- **대조:** Caffe2 Resnet50을 함께 만들어 그때 문서에 적은 값과 같은지 본다. 12-17에 13개 단계가 모두 0.1 ms 안팎으로 같았다.

| commit | 단계 | bitstream (`vtahw_..._18_` 뒤) |
|---|---|---|
| `37a0d57` (10-02) | 맨 처음 판<br>(따로 `../nestc_hwver/first_37a0d57`, vtalib `9629ceb`) | ETRI `zcu102_1x16_i8w8a32_16_16_19_18.bin` |
| `ca028f3` (11-05) | 처음 잼, 하드웨어 세 단계 | `sa_400mhz`, `sa_400mhz_rq` |
| `e5bf5db`, `46afca1`, `f071fe0` (11-05) | residual 합치기, schedule, fc | `sa_400mhz_rq` |
| `93799e8` (11-06) | conv0 입력 겹침(`EVTA_INPUT_STREAM`) | `sa_400mhz_rq` |
| `d8de578` (11-10) | DMA 묶기(`EVTA_CONV_BURST`) | `sa_400mhz_rq` |
| `bf20900` (11-14) | avgpool(`-vta-evta-avgpool`) | `sa_alux_380mhz_rq` |
| `7a128c5` (11-14) | conv epilogue, ALU 확장 400 MHz | `sa_alux_380mhz_rq`, `sa_alux_400mhz_rq` |
| `76fa924` (11-16) | LOAD 앞당기기(`EVTA_LOAD_AHEAD`) | `sa_alux_400mhz_rq` |
| `fd1a93b`, `860d8d3` (11-22) | schedule 다시 찾기 | `sa_alux3_400mhz_rq` |
| `a9b4ad1` (11-22) | calibration 200장<br>(`PROF=`그 commit의 `calib/` profile, `EXTRA=-vta-round-shift` …) | `sa_alux3_400mhz_rq` |

- **주의:**
  - `docker`를 sudo로 부르는 환경에서는 환경변수가 컨테이너로 넘어가지 않는다. 스크립트가 `-e`로 값을 직접 넘긴다.
  - 11-22보다 뒤의 commit은 main과 CMake가 달라(공통 main, int8 입력) 이 스크립트 그대로는 시험하지 않았다. 그 뒤 단계는 §4.1 – §4.3으로 충분하다.
- 정리: `git worktree remove`로 `r50tv_steps/glow`, `r50tv_steps/vta/vtalib`(각 submodule 저장소에서), `r50tv_steps`를 지우고 `steps_out`과 보드의 `/home/xilinx/JO/steps`를 지운다.

## 5. 새 판을 만들 때 할 일 (요약)

1. `make bin ...`: `build_info.txt`가 자동으로 생긴다. 하드웨어 파일을 고친 채 빌드하면 diff도 남는다. 되도록 commit한 뒤 빌드한다.
2. 배선 뒤 단계가 있으면 `build_info.sh write ... --step`으로 최종 `.bin`의 것을 쓴다(§2).
3. 보드에 올린다.
   - `/lib/firmware/<이름>.bin`
   - 보관 dir `bit/evta_<종류>_<기능>_<MHz>MHz_<yymmdd>/`: `.bin`, `.bit`, 보고서, `build_info.txt`, `README.md`
4. 시험한 결과를 `build_info.sh add ... test`로 적는다. 측정에 쓴 실행 파일은 `save_exe_set.sh`로 저장하고 `add ... exe`로 적는다.
5. 기본 판이 되면 tag를 붙이고 §3에 줄을 더한다. `docs/recent_changes.md`에도 적는다.
