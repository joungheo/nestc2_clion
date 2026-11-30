# 보드 디스크: 어디에 쓰였나, 무엇을 지워도 되나 (2026-11-27)

보드(ZCU102, `/dev/root` 59 GB, swap 없음)의 디스크가 **92 %(52 GB 사용, 4.7 GB 남음)**다.
2026-11-17에는 100 %가 되어 측정 로그가 끊기고 `/tmp/evta_bitstream`을 쓰지 못해 실행이 rc 3으로 끝났다.
이 문서는 큰 것을 나열하고, 각각 지워도 되는지와 지우는 명령을 적는다. **아직 아무것도 지우지 않았다.**
표의 "결정" 칸을 채워 가며 하나씩 지우고, 지운 날짜를 적는다.

- 크기는 2026-11-27 `du -xh`로 쟀다.
- 표의 경로에서 `~`는 `/home/xilinx`다.
- 명령은 보드에서 친다. `sudo`가 붙은 것은 root 소유 파일이다.
- **지우기 전에** 그 dir을 지금 쓰는 실행이 없는지 본다(`pgrep -fa "run_prof|Bundle_"`). ubun과 같이 쓰는 보드이므로 ubun 쪽 것은 ubun에 먼저 묻는다.

## 1. 한눈에

| 위치 | 크기 | 무엇 |
|---|---|---|
| `/home/xilinx` | 28 GB | 이 작업의 모든 것(아래 §2) |
| `/home/jinhu`, `/home/songmi`, `/home/suhyung` | 5.3 / 4.9 / 1.2 GB | 다른 사용자. 건드리지 않는다 |
| `/var/log` | 3.9 GB | journal 3.1 GB, 로그인 실패 기록(`btmp`, `auth.log`) 0.8 GB |
| `/usr` | 3.7 GB | 시스템(OS, 라이브러리, LLVM 등) |
| `/lib` | 2.1 GB | 그중 `/lib/firmware` 1.9 GB(bitstream `.bin` 46개 + 사본 `bit/` 0.3 GB) |
| `/tmp` | 1.6 GB | 그중 1.4 GB가 7일보다 오래된 것 |
| `/JO` | 0.5 GB | 09-22의 옛 트리 사본 |

`/home/xilinx` 안:

| 위치 | 크기 |
|---|---|
| `~/JO/npuprg` | 11 GB: `nestc2_clion` 5.8(트리 5.5 = `Debug2_remote` 2.8 + `vtabundles_xcmpl` 1.7 + …), `bit` 3.0, `nestc3_orig` 1.4 |
| `~/JO/imagenet_val_tf224`, `imagenet_val_tv224` | 4.6 + 4.2 GB(DPU 비교 정확도용 ImageNet val 50,000장) |
| `~/JO`의 날짜 붙은 측정 dir(`*_2611xx`) 32개 | 1.8 GB |
| `~/.local/share/claude/versions` | 1.4 GB |
| `~/JO/ubun_wt` | 1.3 GB |
| `~/JO/deit_tmp` | 1.0 GB |
| `~/JO/imagenetv2_png224` | 0.87 GB(ImageNetV2 10,000장, 정확도 측정용) |
| `~/JO/ubuntu2_wt` | 0.83 GB |
| `~/JO/dwu` | 0.65 GB |
| `~/JO/sched` | 0.33 GB |

## 2. 지워도 되는 것 (결과와 기록은 문서와 git에 있다)

합치면 약 **11 GB**다. 위에서부터 큰 순서다.

| # | 크기 | 위치 | 무엇이고 왜 지워도 되나 | 명령 | 결정 |
|---|---|---|---|---|---|
| A1 | 2.9 GB | `/var/log/journal` | systemd 시스템 로그(3.1 GB). 오래된 것을 줄여도 동작에 영향이 없다. 줄인 뒤에도 자라지 않게 상한을 둔다 | `sudo journalctl --vacuum-size=200M`; 상한은 `/etc/systemd/journald.conf`에 `SystemMaxUse=200M` 후 `sudo systemctl restart systemd-journald` | |
| A2 | 0.8 GB | `/var/log/btmp`(438 MB), `btmp.1`(94 MB), `auth.log.1`(113 MB), `auth.log.[2-4].gz` | SSH 대입 공격의 실패 기록. 통계는 [board_security.md](board_security.md) §3에 옮겼다. fail2ban(11-27)이 막은 뒤로는 거의 늘지 않는다. 지금 `auth.log`(135 MB)는 fail2ban이 읽으므로 둔다 | `sudo truncate -s 0 /var/log/btmp; sudo rm /var/log/btmp.1 /var/log/auth.log.1 /var/log/auth.log.[2-4].gz` | |
| A3 | 1.8 GB | `~/JO/*_261114` ~ `*_261117` 32개 dir(`alux2_261115`, `la4_261116`, `pr_261116`, `em_261115` …) | 11-14~17 ALU 확장 / DeiT 실험의 측정 dir(dump, 실행 파일 사본, 로그). 결과는 `docs/deit_optimization.md`, `evta_isa_ext.md` §8에 있다. 옆의 작은 `.sh` / `.out`은 남겨도 된다 | `cd ~/JO && ls -d *_26111[4-7]` 로 목록을 본 뒤 `rm -rf $(ls -d *_26111[4-7])` | |
| A4 | 1.4 GB | `/tmp`의 7일보다 오래된 것 | 11-10~12의 `bd_MobileNetV2Test_0/1`(652 MB씩), `bd_Resnet*` / `bd_Vgg*` dump, `deit_*`, 빌드 임시 파일 등. 지금 쓰는 것(`/tmp/evta_bitstream`, `/tmp/evta_run.lock`, 7일 안의 것)은 남긴다 | `sudo find /tmp -maxdepth 1 -mtime +7 ! -name 'evta_*' ! -name '.*' ! -name 'systemd-*' ! -name 'ssh-*'` 로 목록을 본 뒤 같은 명령 끝에 `-exec rm -rf {} +` | |
| A5 | 1.0 GB | `~/JO/deit_tmp` | 11-11 DeiT 정확도 평가의 임시 dir(`eval_*` 7개, 103 MB씩). 결과는 `deit_optimization.md` §6.6 / §6.10 | `rm -rf ~/JO/deit_tmp` | |
| A6 | 0.84 GB | `~/.local/share/claude/versions/2.1.301`, `2.1.302`, `2.1.303` | 보드의 Claude Code 실행 파일 옛 판. 지금 쓰는 것은 `2.1.304`(`~/.local/bin/claude`가 가리킴)이고 `2.1.308`이 최신이다. 그 둘은 남긴다 | `cd ~/.local/share/claude/versions && rm 2.1.301 2.1.302 2.1.303` | |
| A7 | 0.83 GB | `~/JO/ubuntu2_wt/old_bundles_261126`(725 MB), `bit_single_dw383`, `bit_single_dw387`(102 MB) | ubuntu2가 11-26 bundle을 다시 만들기 전에 백업한 옛 bundle(새 bundle은 7모델 모두 0 differ로 검증)과, bitstream 보관 dir(`~/JO/npuprg/bit/`)에 이미 있는 사본 | `cd ~/JO/ubuntu2_wt && rm -rf old_bundles_261126 bit_single_dw383 bit_single_dw387` | |
| A8 | 0.65 GB | `~/JO/dwu/dump_base` | 11-25 창 장치 검증용 MobileNetV2Tf conv dump 5,200개(`_alux3` 기준). 검증이 끝났다([evta_dw_unit.md](evta_dw_unit.md) §8) | `rm -rf ~/JO/dwu/dump_base` | |
| A9 | 0.3 GB | `/lib/firmware/bit` | 11-25 / 26 bitstream dir과 실행 파일 세트를 실수로 둔 곳. `~/JO/npuprg/bit/`로 복사했고 내용이 같은 것을 확인했다(`diff -rq`) | `sudo rm -rf /lib/firmware/bit` | |
| A10 | 0.26 GB | `~/JO/sched/MbTf_m4` | multi4 MobileNetV2Tf schedule 탐색 출력. 고른 schedule은 `VTASchedules.h`에 들어갔다([evta_sched_search.md](evta_sched_search.md)) | `rm -rf ~/JO/sched/MbTf_m4` | |

## 3. 확인하고 정할 것

| # | 크기 | 위치 | 무엇 | 판단에 필요한 것 | 결정 |
|---|---|---|---|---|---|
| B1 | 1.3 GB | `~/JO/ubun_wt` | ubun의 작업 dir. `vtabundles_xcmpl` 483 MB, `gen` 294 MB, `deitrev` 280 MB, `r18rev` 102 MB, 11-27 ablation 로그(`abl_261127_*`, [mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md)의 원자료) 등 | ubun에 물어본다. 논문 원자료(`abl_261127_*`, `m4_261127`)는 작으니 남기고 나머지만 지우는 것도 된다 | |
| B2 | 1.4 GB | `~/JO/npuprg/nestc3_orig` | 09-21의 ETRI 원본 nest-compiler 트리. 비교용 참고 | 둔다, tar.gz로 줄인다(`tar czf nestc3_orig.tgz nestc3_orig && rm -rf nestc3_orig`), 또는 지운다(같은 것이 PC에 있으면) | |
| B3 | 0.5 GB | `/JO/npuprg/nestc2_clion` | 09-22의 옛 트리 사본(`nest-compiler` 454 MB + `Debug2_remote` 33 MB). 지금 트리는 `~/JO/npuprg/nestc2_clion` | CLion remote가 처음 이 경로를 썼던 것으로 보인다. 쓰는 곳이 없으면 지운다(`sudo rm -rf /JO`) | |
| B4 | 약 1.5 GB | `~/JO/npuprg/bit/`의 10월 판 | `y219_wiretest_261025` 380 MB, `evtaorig` 253 MB, `evta_single_phaseA_261027` / `evta_single_systolic_261027` 156 MB씩, `evta_wgt16_261023`, `evta261019`, `evta_multi4_y219_261025` 127 MB씩, phaseA multi2 / 4 | 지금은 쓰지 않는 옛 판의 기록. 각 dir의 `.bit`는 `.bin`과 내용이 같아서(+`.hwh`, 보고서는 작다), **`.bit`만 지워도 절반쯤** 준다. 기본 판과 [evta_hw_versions.md](evta_hw_versions.md) §3 표의 dir은 그대로 둔다 | |
| B5 | 8.8 GB | `~/JO/imagenet_val_tf224`, `imagenet_val_tv224` | DPU 비교 정확도(ImageNet val 50,000장, 224 × 224 PNG) | 다시 받으려면 HF에서 오래 걸린다. 정확도를 다시 잴 일이 있으면 둔다. 공간이 정말 모자랄 때만 지운다 | |
| B6 | 0.87 GB | `~/JO/imagenetv2_png224` | ImageNetV2 10,000장(CNN / DeiT 정확도, `imagenet_eval/`) | 자주 쓴다. 둔다 | |
| B7 | 2.8 GB | `~/JO/npuprg/nestc2_clion/nest-compiler/Debug2_remote` | 보드의 컴파일러 빌드 dir(model-compiler, bundle 생성) | 필요하다. 둔다. 안의 `vta/bundles/AblMnv2_*`(ablation bundle 18개)는 논문 측정이 끝났으면 지울 수 있다 | |
| B8 | 1.7 GB | `…/vtabundles_xcmpl/hw`, `hw_multievtax4` | 지금 bundle과 실행 파일. `hw/AblMnv2_*`(ablation), 옛 `_pc*` 실행 파일 등이 섞여 있다 | 지금 쓰는 Dir은 둔다. `hw/AblMnv2_*`와 오래된 `*_pcsys*` 실행 파일은 지울 수 있다(`ls -la hw/*/ \| grep _pcsys`로 날짜를 본다) | |
| B9 | 11.4 GB | `/home/jinhu`, `/home/songmi`, `/home/suhyung` | 다른 사용자 | 그분들에게 알린다. 여기서 건드리지 않는다 | |

## 4. 지우고 나서

```bash
df -h /                                                        # 남은 공간
sudo du -xh --max-depth=1 / 2>/dev/null | sort -h | tail       # 큰 dir 다시 보기
du -xh --max-depth=1 ~/JO 2>/dev/null | sort -h | tail -20
```

- 이 문서의 "결정" 칸에 `지움 11-28`, `둠`처럼 적고 commit한다.
- 앞으로의 규칙:
  - 큰 dump(`EVTA_DUMP_CONV`, `EVTA_REPLAY_DUMP`)는 비교가 끝나면 바로 지운다. 시험 dir은 결과를 문서에 옮긴 뒤 지운다.
  - 새 bitstream은 `~/JO/npuprg/bit/<dir>/` 한곳에만 둔다(`/lib/firmware`에는 `.bin`만).
  - journal 상한(A1)을 걸어 두면 로그가 다시 GB 단위로 자라지 않는다.
