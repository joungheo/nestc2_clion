/*
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 *
 * \file pynq_driver.c
 * \brief VTA driver for Zynq SoC boards with Pynq support (see pynq.io).
 */

#include <vta/driver.h>
#include <thread>
#include <mutex>  //#### JO added (2026-10-29): profile tables of several EVTAs one after another
#include "pynq_driver.h"
#include <vta/hw_spec.h>   //#### JO added (2026-12-11, EVTA_CHAIN): the FINISH instruction
#include <sys/time.h>
#include <cstdio>   //#### JO added (2026-11-01): CheckLoadedBitstream
#include <cstdlib>
#include <cstring>


void* VTAMemAlloc(size_t size, int cached) {
  assert(size <= VTA_MAX_XFER);
  // Rely on the pynq-specific cma library
  return cma_alloc(size, cached);
}

void VTAMemFree(void* buf) {
  // Rely on the pynq-specific cma library
  cma_free(buf);
}

vta_phy_addr_t VTAMemGetPhyAddr(void* buf) {
  return cma_get_phy_addr(buf);
}

void VTAMemCopyFromHost(void* dst, const void* src, size_t size) {
  // For SoC-based FPGAs that used shared memory with the CPU, use memcopy()
  memcpy(dst, src, size);
}

void VTAMemCopyToHost(void* dst, const void* src, size_t size) {
  // For SoC-based FPGAs that used shared memory with the CPU, use memcopy()
  memcpy(dst, src, size);
}

//#### JO added (2026-11-02): libcma's cma_flush_cache / cma_invalidate_cache are a loop of dc civac without a dsb
//#### (objdump of PYNQ 2.4 /usr/lib/libcma.so): the cache maintenance is complete only after a dsb, so the MMIO writes
//#### that start the EVTA could go out before the cleaned instructions / uops reached DRAM. The multi4 hangs (about once per
//#### 400 inferences per copy, gone with a 5 us wait after the flush, not before it) came from that. EVTA_NO_DSB=1 leaves it out.
static inline void CacheMaintenanceBarrier() {
#if defined(__aarch64__)
  static const bool off = [] {
    const char *e = getenv("EVTA_NO_DSB");
    return e && atoi(e);
  }();
  if (!off)
    __asm__ __volatile__("dsb sy" ::: "memory");
#endif
}

void VTAFlushCache(void* vir_addr, vta_phy_addr_t phy_addr, int size) {
  // Call the cma_flush_cache on the CMA buffer
  // so that the FPGA can read the buffer data.
  cma_flush_cache(vir_addr, phy_addr, size);
  CacheMaintenanceBarrier();
}

void VTAInvalidateCache(void* vir_addr, vta_phy_addr_t phy_addr, int size) {
  // Call the cma_invalidate_cache on the CMA buffer
  // so that the host needs to read the buffer data.
  cma_invalidate_cache(vir_addr, phy_addr, size);
  CacheMaintenanceBarrier();
}

void *VTAMapRegister(uint32_t addr) {
  // Align the base address with the pages
  uint32_t virt_base = addr & ~(getpagesize() - 1);
  // Calculate base address offset w.r.t the base address
  uint32_t virt_offset = addr - virt_base;
  // Open file and mmap
  uint32_t mmap_file = open("/dev/mem", O_RDWR|O_SYNC);
  void* rtn =  mmap(NULL,
              (VTA_IP_REG_MAP_RANGE + virt_offset),
              PROT_READ|PROT_WRITE,
              MAP_SHARED,
              mmap_file,
              virt_base);
  close(mmap_file);
  return rtn;
}

void VTAUnmapRegister(void *vta) {
  // Unmap memory
  int status = munmap(vta, VTA_IP_REG_MAP_RANGE);
  assert(status == 0);
}

void VTAWriteMappedReg(void* base_addr, uint32_t offset, uint32_t val) {
  *((volatile uint32_t *) (reinterpret_cast<char *>(base_addr) + offset)) = val;
}

uint32_t VTAReadMappedReg(void* base_addr, uint32_t offset) {
  return *((volatile uint32_t *) (reinterpret_cast<char *>(base_addr) + offset));
}


//#### JO added (2026-12-24): EVTA_TRACE=<file>: the times (ns, CLOCK_MONOTONIC) the driver starts a run and waits for one, kept
//#### in memory and written at exit, one line "<kind> <ns> <insn_count>" per event: S a run started (RunStart), c / C a chained
//#### run asked for / handed to fetch (ChainStart), F a chain's FINISH asked for (ChainFence), W / D the wait for the done
//#### begins / the done seen (RunWait). Between a D and the next S or C the EVTA has no instruction: it waits for the CPU.
//#### vtabundles_xcmpl/trace_gaps.py sums these per image. Off (one getenv at the first run) without the variable.
struct EvtaTraceEv { char k; uint32_t n; uint64_t ns; };
static EvtaTraceEv *gTrace = nullptr;
static size_t gTraceN = 0;
static const size_t kTraceMax = 1u << 20;
static const char *gTraceFile = nullptr;
static void EvtaTraceDump() {
  FILE *fp = gTraceFile ? fopen(gTraceFile, "w") : nullptr;
  if (!fp) return;
  for (size_t i = 0; i < gTraceN; i++)
    fprintf(fp, "%c %llu %u\n", gTrace[i].k, (unsigned long long)gTrace[i].ns, gTrace[i].n);
  fclose(fp);
}
static inline void EvtaTrace(char k, uint32_t n) {
  static const bool on = [] {
    gTraceFile = getenv("EVTA_TRACE");
    if (!gTraceFile || !*gTraceFile) return false;
    gTrace = static_cast<EvtaTraceEv *>(malloc(kTraceMax * sizeof(EvtaTraceEv)));
    if (!gTrace) return false;
    memset(gTrace, 0, kTraceMax * sizeof(EvtaTraceEv));   // pages touched now, not in the timed part
    atexit(EvtaTraceDump);
    return true;
  }();
  if (!on || gTraceN >= kTraceMax) return;
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  gTrace[gTraceN].k = k; gTrace[gTraceN].n = n; gTrace[gTraceN].ns = (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
  gTraceN++;
}

struct ProfileEvent {
  enum class EventType {
    DEFAULT = 0,
    VTA_SYNC = 1
  };

  uint64_t begin_timestamp_us;
  uint64_t end_timestamp_us;
  EventType event_type;
  uint32_t event_num;
  uint32_t ops;
  uint32_t read_write_bits;
  uint32_t read_bytes;
  uint32_t read_latency;
  uint32_t read_transactions;
  uint32_t write_bytes;
  uint32_t write_latency;
  uint32_t write_transactions;
  uint32_t gemm_count;
  uint32_t alu_count;
  uint32_t load_count;
  double exe_time;
};


static int log_count = 0;
#define AXI_PERF_MONITOR 0xA0050000
//#### JO added: one monitor per EVTA in vta-hw-zcu102-multi2/multi4 PROFILE=1 (EVTA i at AXI_PERF_MONITOR + i * 0x10000);
//#### the single EVTA (index 0) of vta-hw-zcu102-single PROFILE=1 has its monitor at AXI_PERF_MONITOR
#define AXI_PERF_MONITOR_STRIDE 0x10000
#define CONTROL_OFFSET 0x300
#define SLOT0_OFFSET 0x100
#define SLOT1_OFFSET 0x160
#define SLOT2_OFFSET 0x500
#define WRITE_BYTE_COUNT 0x0
#define WRITE_TRANSACTION_COUNT 0x10
#define WRITE_LATENCY_COUNT 0x20
#define READ_BYTE_COUNT 0x30
#define READ_TRANSACTION_COUNT 0x40
#define READ_LATENCY_COUNT 0x50


#define COMPUTE_LOAD_COUNT_OFFSET 0x50
#define COMPUTE_GEMM_COUNT_OFFSET 0x60
#define COMPUTE_ALU_COUNT_OFFSET 0x70

//#define PROFILE_ENABLE 0

//#### JO added: the zcu102_1x16_i8w8a32_16_16_19_18 bitstream has no AXI perf monitor at
//#### AXI_PERF_MONITOR (reading it -> SIGBUS), so PROFILE_ENABLE alone records only timing and
//#### the compute-module counters. Build with -DPROFILE_AXI_MONITOR=1 for a design that has one
//#### (vta-hw-zcu102-single/multi2/multi4 `make bin PROFILE=1`, cmake -DNESTC_EVTA_PROFILE_AXI_MONITOR=ON).
#ifndef PROFILE_AXI_MONITOR
#define PROFILE_AXI_MONITOR 0
#endif
//#### JO changed (2026-10-29): 8192 (heap, ~80 B each): run_prof.sh -n 25 runs Resnet50 = 1300 VTA_SYNC events
//#define PROFILE_MAX_EVENTS 1024
#define PROFILE_MAX_EVENTS 8192

// device handle
static VTADeviceHandle createdVTADeviceHandle[VTA_DEVICE_NUM] = {};

//#### JO added (2026-11-01): EVTA <index> must exist in the loaded bitstream before its registers are touched: on a
//#### bitstream with fewer EVTAs the access is an AXI SError (kernel Oops, processes killed, CMA left fragmented until a
//#### reboot). The register map gives no safe way to probe, so the run scripts (hw*/script/run_all.sh, run_prof.sh,
//#### load_bit.sh) write the name of the bitstream they loaded to /tmp/evta_bitstream ("FAILED <name>" if the load
//#### failed); the EVTA count comes from the name ("<n>evta" or "multi<n>", else 1). No file (nothing loaded by the
//#### scripts since boot) or a failed load -> exit. EVTA_NO_BIT_CHECK=1 skips the check (a bitstream loaded another way).
//#### JO changed (2026-12-02): returns the EVTA count of the loaded bitstream (0 with EVTA_NO_BIT_CHECK: not known)
// static void CheckLoadedBitstream(int index) {
static int CheckLoadedBitstream(int index) {
  const char *skip = getenv("EVTA_NO_BIT_CHECK");
  if (skip && atoi(skip) > 0)
    return 0;
  const char *path = "/tmp/evta_bitstream";
  char name[256] = {0};
  FILE *f = fopen(path, "r");
  if (!f || !fgets(name, sizeof(name), f)) {
    fprintf(stderr, "EVTA%d: no bitstream recorded in %s (load one with vtabundles_xcmpl/hw/script/load_bit.sh, "
                    "or EVTA_NO_BIT_CHECK=1 if it was loaded another way)\n", index, path);
    if (f) fclose(f);
    exit(3);
  }
  fclose(f);
  name[strcspn(name, "\r\n")] = 0;
  if (!strncmp(name, "FAILED", 6)) {
    fprintf(stderr, "EVTA%d: the last bitstream load failed (%s: %s); reload it (a reboot if it keeps failing)\n",
            index, path, name);
    exit(3);
  }
  int n = 1;
  for (const char *q = name; *q; q++) {
    if (q[0] >= '1' && q[0] <= '9' && !strncmp(q + 1, "evta", 4)) { n = q[0] - '0'; break; }
    if (!strncmp(q, "multi", 5) && q[5] >= '1' && q[5] <= '9') { n = q[5] - '0'; break; }
  }
  if (index >= n) {
    fprintf(stderr, "EVTA%d: the loaded bitstream %s has %d EVTA(s) (%s); load a bitstream with more EVTAs "
                    "(e.g. hw_multievtax4/script/run_all.sh, or load_bit.sh <..._4evta_...bin>)\n", index, name, n, path);
    exit(3);
  }
  return n;
}

//#### JO added (2026-12-02, docs/evta_dma.md §8): the read / write QoS of the HP ports' AFI (AFIFM2..5 RDQoS / WRQoS at
//#### 0xFD380000 + i * 0x10000, + 0x08 / + 0x1C). The DDR controller serves its ports 3 (HP0), 4 (HP1 and HP2) and 5 (HP3)
//#### in turn, so with 4 EVTAs reading as fast as they can (the RTL load / store, _dma2) EVTA 1 and 2 got half of what EVTA 0
//#### and 3 got (VGG16 multi4: their runs up to 2 x as long). QoS 0 on HP0 / HP3 maps them to the DDR controller's
//#### low-priority reads / writes (PCFGQOS0 level 3), HP1 / HP2 keep 7 (variable priority: high once they waited past the
//#### timeout): VGG16 multi4 _dma2 484 -> 590 images/s. Default: 0,7,7,0 on a bitstream with 4 EVTAs, else 7,7,7,7
//#### (the boot value). EVTA_AFI_QOS=<hp0>,<hp1>,<hp2>,<hp3> sets these instead, EVTA_AFI_QOS=keep leaves the registers.
//#### Written once per process (the registers stay after it: every EVTA executable writes them).
//#### JO changed (2026-12-15, docs/resnet50_optimization.md §5.25): the write QoS apart from the read QoS. On a single-EVTA bitstream
//#### the store's port HP1 gets write QoS 0 (read 7 as before): the DDR controller then takes its writes as normal priority (NPW)
//#### instead of variable priority (VPW, which expires after PCFGWQOS1's timeout and then cuts into the reads). Fewer read / write
//#### turns: STORE + residual 3.94 -> 4.92 GB/s, STORE during an inp LOAD 2.81 -> 4.85 GB/s, Resnet50Tv 10.45 -> 10.32 ms.
//#### EVTA_AFI_WQOS=<hp0>,<hp1>,<hp2>,<hp3>: the write values (EVTA_AFI_QOS alone sets read and write to the same values).
static void SetAfiQos(int nEvta) {
  static std::once_flag once;
  std::call_once(once, [nEvta] {
    const char *e = getenv("EVTA_AFI_QOS");
    const char *ew = getenv("EVTA_AFI_WQOS");
    if (e && !strcmp(e, "keep")) return;
    unsigned q[4] = {7, 7, 7, 7}, w[4] = {7, 7, 7, 7};
    if (e && *e) {
      if (sscanf(e, "%u,%u,%u,%u", &q[0], &q[1], &q[2], &q[3]) != 4 || q[0] > 15 || q[1] > 15 || q[2] > 15 || q[3] > 15) {
        fprintf(stderr, "EVTA_AFI_QOS=%s: give 4 values 0..15 (HP0..HP3) or keep\n", e);
        exit(3);
      }
      for (int i = 0; i < 4; i++) w[i] = q[i];
    } else if (nEvta == 0) {
      if (!(ew && *ew)) return;   // EVTA_NO_BIT_CHECK: the EVTA count is not known
    } else if (nEvta >= 4) {
      //#### JO changed (2026-12-03): 4 EVTAs only (was >= 3). A 3-EVTA bitstream (multi3 p2c2, vivado.tcl VTA_HP_MAP=0,1,3) uses
      //#### HP0 / HP1 / HP3 = DDR ports 3 / 4 / 5, none shared: all 7
      q[0] = q[3] = 0; w[0] = w[3] = 0;
    } else if (nEvta == 1) {
      //w[1] = w[3] = 0;   //#### JO added (2026-12-15): the single EVTA's store ports (STHP1; "_s2": lane 1 writes on HP3)
      //#### JO changed (2026-12-16): + HP0 ("_st03", store_dma_alt: the store writes on HP0 and HP3; nothing writes on HP0 otherwise)
      w[0] = w[1] = w[3] = 0;
    }
    if (ew && *ew) {
      if (sscanf(ew, "%u,%u,%u,%u", &w[0], &w[1], &w[2], &w[3]) != 4 || w[0] > 15 || w[1] > 15 || w[2] > 15 || w[3] > 15) {
        fprintf(stderr, "EVTA_AFI_WQOS=%s: give 4 values 0..15 (HP0..HP3)\n", ew);
        exit(3);
      }
    }
    for (int i = 0; i < 4; i++) {
      volatile uint32_t *r = static_cast<volatile uint32_t *>(VTAMapRegister(0xFD380000u + i * 0x10000u));
      if (r == MAP_FAILED) return;
      r[0x08 / 4] = q[i];
      r[0x1C / 4] = w[i];
      VTAUnmapRegister((void *)r);
    }
  });
}


//#### JO added (2026-11-27): VTASetWaitWork (Bundle/VTAInputInt8.h): this thread's work during its EVTA run waits
static thread_local int (*tWaitWork)(void *) = nullptr;
static thread_local void *tWaitArg = nullptr;

class VTADevice {
 public:
  VTADevice(int index=0) {      

    assert(index < VTA_DEVICE_NUM);
    // CheckLoadedBitstream(index);  //#### JO added (2026-11-01)
    SetAfiQos(CheckLoadedBitstream(index));  //#### JO changed (2026-12-02): and the HP ports' QoS

    uint32_t fetch_addr;
    uint32_t load_addr;
    uint32_t compute_addr;
    uint32_t store_addr;

    vta_index_ = index;

    //defautl init
    fetch_addr=VTA_FETCH_ADDR;
    load_addr=VTA_LOAD_ADDR;
    compute_addr=VTA_COMPUTE_ADDR;
    store_addr=VTA_STORE_ADDR;      

    switch(index) {
      case 0:
        fetch_addr=VTA_FETCH_ADDR;
        load_addr=VTA_LOAD_ADDR;
        compute_addr=VTA_COMPUTE_ADDR;
        store_addr=VTA_STORE_ADDR;
        break;
      case 1:
        fetch_addr=VTA_FETCH_ADDR_1;
        load_addr=VTA_LOAD_ADDR_1;
        compute_addr=VTA_COMPUTE_ADDR_1;
        store_addr=VTA_STORE_ADDR_1;      
      break;
      case 2:
        fetch_addr=VTA_FETCH_ADDR_2;
        load_addr=VTA_LOAD_ADDR_2;
        compute_addr=VTA_COMPUTE_ADDR_2;
        store_addr=VTA_STORE_ADDR_2;      

      break;
      case 3:
        fetch_addr=VTA_FETCH_ADDR_3;
        load_addr=VTA_LOAD_ADDR_3;
        compute_addr=VTA_COMPUTE_ADDR_3;
        store_addr=VTA_STORE_ADDR_3;      

      break;
      default:
        printf("ERROR. no index.");

      break;

    }

    // VTA stage handles
    vta_fetch_handle_ = VTAMapRegister(fetch_addr);
    vta_load_handle_ = VTAMapRegister(load_addr);
    vta_compute_handle_ = VTAMapRegister(compute_addr);
    vta_store_handle_ = VTAMapRegister(store_addr);
    //#### JO changed: map the AXI perf monitor only when the design has one
    //if(PROFILE_ENABLE) {
    if(PROFILE_ENABLE && PROFILE_AXI_MONITOR) {
      //#### JO changed: one monitor per EVTA (vta-hw-zcu102-multi* PROFILE=1), EVTA i at + i * 0x10000
      //vta_axiperfmonitor_handle_ = VTAMapRegister(AXI_PERF_MONITOR);
      vta_axiperfmonitor_handle_ = VTAMapRegister(AXI_PERF_MONITOR + index * AXI_PERF_MONITOR_STRIDE);
    }

#ifdef VTA_DEBUG_MODE
    printf("VTA Device created idx=%d\n", index);
    printf("fetch(%p) = %p\n", vta_fetch_handle_,fetch_addr);
    printf("load(%p) = %p\n", vta_load_handle_,load_addr);
    printf("compute(%p) = %p\n", vta_compute_handle_,compute_addr);
    printf("store(%p) = %p\n", vta_store_handle_,store_addr);
#endif	

    current_event_index_ = 0;
  }

  ~VTADevice() {
    // Close VTA stage handle
    VTAUnmapRegister(vta_fetch_handle_);
    VTAUnmapRegister(vta_load_handle_);
    VTAUnmapRegister(vta_compute_handle_);
    VTAUnmapRegister(vta_store_handle_);
    //#### JO changed: nothing recorded -> event_buffer_[-1] below; also report dropped events
    //if (PROFILE_ENABLE) {
    if (PROFILE_ENABLE && current_event_index_ > 0) {
      //#### JO added (2026-10-29): the threads of a multi-EVTA executable end together; print each table whole
      static std::mutex print_mutex;
      std::lock_guard<std::mutex> print_lock(print_mutex);
      fflush(stdout);
      if (dropped_events_)
        printf("[profile] VTA%u: event buffer full, %u later events not recorded\n", vta_index_, dropped_events_);
      //#### JO added (2026-10-29): which EVTA the table below belongs to (multi-EVTA executables print one per EVTA;
      //#### vtabundles_xcmpl/prof_summary.py splits the log by this line)
      printf("[profile] VTA%u events\n", vta_index_);
      PrintProfilingInfo();

      double total_time = 0.0;
      double total_vta_time = 0.0;
      for (int i = 0; i < current_event_index_; i++)
        total_vta_time += event_buffer_[i].exe_time;

      total_time = double(event_buffer_[current_event_index_ - 1].end_timestamp_us - event_buffer_[0].begin_timestamp_us) / 1000.0;

      printf("total_time : %.3f ms, total_vta_time : %.3f ms\n", total_time, total_vta_time);
      fflush(stdout);


    }
  }

  void PrintProfilingInfo() {
    //#### JO changed (2026-10-29): + evta column (index of the EVTA) at the end of every line
    printf("event_type event_num GOPS Gbits read_latency read_bytes read_transactions write_latency write_bytes write_transactions gemm_count alu_count load_count exe_time begin_timestamp_us end_timestamp_us evta\n");
    for (int i = 0; i < current_event_index_; i++) {
      struct ProfileEvent *e = &event_buffer_[i];
      printf("%s %d %.3f %.3f %d %d %d %d %d %d %d %d %d %.3f %lld %lld %u\n",
             e->event_type == ProfileEvent::EventType::VTA_SYNC ? "VTA_SYNC" : "Unknown",
             e->event_num,
             (double)e->ops / e->exe_time / 1000000,
             (double)e->read_write_bits / e->exe_time / 1000000,
             e->read_latency,
             e->read_bytes,
             e->read_transactions,
             e->write_latency,
             e->write_bytes,
             e->write_transactions,
             e->gemm_count,
             e->alu_count,
             e->load_count,
             e->exe_time,
             e->begin_timestamp_us,
             e->end_timestamp_us,
             vta_index_
      );
    }
  }

  int Run(vta_phy_addr_t insn_phy_addr,
          uint32_t insn_count,
          uint32_t wait_cycles) {
    RunStart(insn_phy_addr, insn_count);
    return RunWait(wait_cycles);
  }

  //#### JO changed (2026-11-05): Run split into the start and the wait for the done (VTADeviceRunStart / VTADeviceRunWait:
  //#### the CPU can work between them, cmd_queue.h RunReplay's segment hook)
  void RunStart(vta_phy_addr_t insn_phy_addr, uint32_t insn_count) {
    if (chain_active_) ChainFence(1u << 31);   //#### JO added (2026-12-11, EVTA_CHAIN): a full run after a chain

#ifdef VTA_DEBUG_MODE
	printf("VTA RUN (IDX=%d)\n", vta_index_);
	printf("insn_phyaddr=%p\n",insn_phy_addr);
	printf("insn_count=%d\n",insn_count);
#endif	

    VTAWriteMappedReg(vta_fetch_handle_, VTA_FETCH_INSN_COUNT_OFFSET, insn_count);
    VTAWriteMappedReg(vta_fetch_handle_, VTA_FETCH_INSN_ADDR_OFFSET, insn_phy_addr);
    VTAWriteMappedReg(vta_load_handle_, VTA_LOAD_INP_ADDR_OFFSET, 0);
    VTAWriteMappedReg(vta_load_handle_, VTA_LOAD_WGT_ADDR_OFFSET, 0);
    VTAWriteMappedReg(vta_compute_handle_, VTA_COMPUTE_UOP_ADDR_OFFSET, 0);
    VTAWriteMappedReg(vta_compute_handle_, VTA_COMPUTE_BIAS_ADDR_OFFSET, 0);
    VTAWriteMappedReg(vta_store_handle_, VTA_STORE_OUT_ADDR_OFFSET, 0);


    //#### JO changed: the monitor's counters are disabled after reset; clear them (bit 1) and enable
    //#### them (bit 0) for every run so each event holds this run's counts
    //if(PROFILE_ENABLE) {
    //  VTAWriteMappedReg(vta_axiperfmonitor_handle_, CONTROL_OFFSET, 2);
    //  VTAWriteMappedReg(vta_axiperfmonitor_handle_, CONTROL_OFFSET, 1);
    //}
    if(PROFILE_ENABLE && PROFILE_AXI_MONITOR) {
      VTAWriteMappedReg(vta_axiperfmonitor_handle_, CONTROL_OFFSET, 2);
      VTAWriteMappedReg(vta_axiperfmonitor_handle_, CONTROL_OFFSET, 1);
    }
    

    //#### JO added (2026-10-23): clear done_o_ap_vld (clear on read) before the start; see the done poll below
    VTAReadMappedReg(vta_compute_handle_, VTA_COMPUTE_DONE_RD_OFFSET + 4);

    // VTA start
    VTAWriteMappedReg(vta_fetch_handle_, 0x0, VTA_START);
    VTAWriteMappedReg(vta_load_handle_, 0x0, VTA_AUTORESTART);
    VTAWriteMappedReg(vta_compute_handle_, 0x0, VTA_AUTORESTART);
    VTAWriteMappedReg(vta_store_handle_, 0x0, VTA_AUTORESTART);

    EvtaTrace('S', insn_count);   //#### JO added (2026-12-24)
    gettimeofday(&run_start_, nullptr);
    run_count_++;
    in_run_ = true;
    insn_count_ = insn_count;
    insn_phy_ = insn_phy_addr;
  }

  int RunWait(uint32_t wait_cycles) {
    struct timeval start_time = run_start_, stop_time;
    EvtaTrace('W', insn_count_);   //#### JO added (2026-12-24)
    // Loop until the VTA is done
    //#### JO changed (2026-10-23): done race. compute's done_o register (0x18) keeps the 1 of the previous
    //#### run's FINISH: compute (vta.cc) pops the instruction, then blocks on the l2g/s2g dependence pops, and
    //#### only then writes done = 0. So right after the start done_o still reads 1 while compute waits for
    //#### load (e.g. the first GEMM of a conv waits for the weights), and the old loop returned before the
    //#### run had finished (the original upstream loop breaks on the first read; `t > 10` only delayed it a
    //#### few reads). HLS keeps done_o_ap_vld (0x1c, clear on read, cleared before the start above), set by
    //#### every write of done: once it has been seen, done_o holds a value of this run, and 1 can only come
    //#### from this run's FINISH.
    //unsigned t, flag = 0;
    //for (t = 0; t < wait_cycles; ++t) {
    //  flag = VTAReadMappedReg(vta_compute_handle_, VTA_COMPUTE_DONE_RD_OFFSET);
    //  if (t > 10 && flag == VTA_DONE) break;
    //  std::this_thread::yield();
    //}
    unsigned t, flag = 0;
    bool written = false;
    //#### JO added (2026-11-01): EVTA_RUN_TIMEOUT_MS (default 5000, 0 = none): a run that does not finish in time prints
    //#### the state of every EVTA (DumpHang) and returns the timeout (CHECK in Synchronize, the process aborts) instead of
    //#### polling for hours (wait_cycles 1 << 31 with a yield per poll)
    static const uint64_t timeout_us = [] {
      const char *e = getenv("EVTA_RUN_TIMEOUT_MS");
      return (uint64_t)(e ? atoll(e) : 5000) * 1000;
    }();
    for (t = 0; t < wait_cycles; ++t) {
      if (!written)
        written = VTAReadMappedReg(vta_compute_handle_, VTA_COMPUTE_DONE_RD_OFFSET + 4) & 1;
      if (written) {
        flag = VTAReadMappedReg(vta_compute_handle_, VTA_COMPUTE_DONE_RD_OFFSET);
        if (flag == VTA_DONE) break;
      }
      if (timeout_us && (t & 1023) == 1023) {
        gettimeofday(&stop_time, nullptr);
        uint64_t us = (stop_time.tv_sec - start_time.tv_sec) * 1000000ull + stop_time.tv_usec - start_time.tv_usec;
        if (us >= timeout_us) {
          DumpHang(us, written, flag);
          in_run_ = false;
          return 1;
        }
      }
      //#### JO added (2026-11-27): work of this thread while it waits (VTASetWaitWork, INPUT_PIPELINE=2): one piece per poll
      if (tWaitWork && !tWaitWork(tWaitArg))
        tWaitWork = nullptr;
      else
        std::this_thread::yield();
    }
    in_run_ = false;
    EvtaTrace('D', insn_count_);   //#### JO added (2026-12-24)
    gettimeofday(&stop_time, nullptr);



    //#### JO changed: event_buffer_ has PROFILE_MAX_EVENTS entries and was written without a bound check
    //if (PROFILE_ENABLE) {
    if (PROFILE_ENABLE && current_event_index_ >= PROFILE_MAX_EVENTS) {
      dropped_events_++;
    } else if (PROFILE_ENABLE) {
      //#### JO added: AXI perf monitor reads only when the design has one (else they read as 0)
#if PROFILE_AXI_MONITOR
      unsigned slot0_wr_bytes = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT0_OFFSET + WRITE_BYTE_COUNT);
      unsigned slot0_wr_transactions = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT0_OFFSET + WRITE_TRANSACTION_COUNT);
      unsigned slot0_wr_latency = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT0_OFFSET + WRITE_LATENCY_COUNT);

      unsigned slot0_rd_bytes = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT0_OFFSET + READ_BYTE_COUNT);
      unsigned slot0_rd_transactions = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT0_OFFSET + READ_TRANSACTION_COUNT);
      unsigned slot0_rd_latency = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT0_OFFSET + READ_LATENCY_COUNT);

      unsigned slot1_wr_bytes = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT1_OFFSET + WRITE_BYTE_COUNT);
      unsigned slot1_wr_transactions = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT1_OFFSET + WRITE_TRANSACTION_COUNT);
      unsigned slot1_wr_latency = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT1_OFFSET + WRITE_LATENCY_COUNT);

      unsigned slot1_rd_bytes = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT1_OFFSET + READ_BYTE_COUNT);
      unsigned slot1_rd_transactions = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT1_OFFSET + READ_TRANSACTION_COUNT);
      unsigned slot1_rd_latency = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT1_OFFSET + READ_LATENCY_COUNT);

      unsigned slot2_wr_bytes = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT2_OFFSET + WRITE_BYTE_COUNT);
      unsigned slot2_wr_transactions = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT2_OFFSET + WRITE_TRANSACTION_COUNT);
      unsigned slot2_wr_latency = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT2_OFFSET + WRITE_LATENCY_COUNT);

      unsigned slot2_rd_bytes = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT2_OFFSET + READ_BYTE_COUNT);
      unsigned slot2_rd_transactions = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT2_OFFSET + READ_TRANSACTION_COUNT);
      unsigned slot2_rd_latency = VTAReadMappedReg(vta_axiperfmonitor_handle_, SLOT2_OFFSET + READ_LATENCY_COUNT);
#else
      unsigned slot0_wr_bytes = 0, slot0_rd_bytes = 0;
      unsigned slot1_rd_bytes = 0, slot1_rd_transactions = 0, slot1_rd_latency = 0;
      unsigned slot2_wr_bytes = 0, slot2_wr_transactions = 0, slot2_wr_latency = 0;
#endif

      unsigned load_count = VTAReadMappedReg(vta_compute_handle_, COMPUTE_LOAD_COUNT_OFFSET);
      unsigned gemm_count = VTAReadMappedReg(vta_compute_handle_, COMPUTE_GEMM_COUNT_OFFSET);
      unsigned alu_count = VTAReadMappedReg(vta_compute_handle_, COMPUTE_ALU_COUNT_OFFSET);

      unsigned ops = (gemm_count * 2 * 256) + (alu_count / 2 * 16);
      unsigned read_write_bits = (slot0_wr_bytes + slot0_rd_bytes) * 8;


      uint64_t begin_timestamp_us = static_cast<uint64_t>(start_time.tv_sec) * 1000000 + start_time.tv_usec;
      uint64_t end_timestamp_us= static_cast<uint64_t>(stop_time.tv_sec) * 1000000 + stop_time.tv_usec;

      event_buffer_[current_event_index_].begin_timestamp_us = begin_timestamp_us;
      event_buffer_[current_event_index_].end_timestamp_us = end_timestamp_us;
      event_buffer_[current_event_index_].exe_time = double(end_timestamp_us - begin_timestamp_us) / 1000.0;
      event_buffer_[current_event_index_].ops = ops;
      event_buffer_[current_event_index_].read_write_bits = read_write_bits;
      event_buffer_[current_event_index_].read_latency = slot1_rd_latency;
      event_buffer_[current_event_index_].read_transactions = slot1_rd_transactions;
      event_buffer_[current_event_index_].write_latency = slot2_wr_latency;
      event_buffer_[current_event_index_].read_bytes = slot1_rd_bytes;
      event_buffer_[current_event_index_].write_bytes = slot2_wr_bytes;
      event_buffer_[current_event_index_].write_transactions = slot2_wr_transactions;

      event_buffer_[current_event_index_].event_type = ProfileEvent::EventType::VTA_SYNC;
      event_buffer_[current_event_index_].event_num = current_event_index_;
      event_buffer_[current_event_index_].gemm_count = gemm_count;
      event_buffer_[current_event_index_].load_count = load_count;
      event_buffer_[current_event_index_].alu_count = alu_count;

      current_event_index_++;
    }

    // Report error if timeout
    return t < wait_cycles ? 0 : 1;
  }

  uint32_t GetIndex() {
    return vta_index_;
  }

  //#### JO added (2026-12-11, EVTA_CHAIN, docs/resnet50_optimization.md §5.12): runs chained without waiting for the done.
  //#### A chained run (cmd_queue.h ChainFormat) has no FINISH: it ends with the compute NOP that pops its last STORE's and
  //#### LOAD's tokens, and its first LOAD waits for a token of its own first compute instruction, so the next run's LOADs and
  //#### compute come after this run's work in the compute order. ChainStart hands the next run to fetch as soon as fetch has
  //#### read the previous one (control register: start 0 and idle 1; the count / address registers are written only then);
  //#### load / compute / store keep running (auto-restart). ChainFence runs one FINISH after the chain and waits for its done
  //#### (no other FINISH is in flight, so done 1 is this one). 0, or 1 on a timeout.
  int ChainStart(vta_phy_addr_t insn_phy_addr, uint32_t insn_count) {
    if (!chain_active_) {
      RunStart(insn_phy_addr, insn_count);
      chain_active_ = true;
      return 0;
    }
    EvtaTrace('c', insn_count);   //#### JO added (2026-12-24)
    if (WaitFetchIdle()) return 1;
    VTAWriteMappedReg(vta_fetch_handle_, VTA_FETCH_INSN_COUNT_OFFSET, insn_count);
    VTAWriteMappedReg(vta_fetch_handle_, VTA_FETCH_INSN_ADDR_OFFSET, insn_phy_addr);
    VTAWriteMappedReg(vta_fetch_handle_, 0x0, VTA_START);
    EvtaTrace('C', insn_count);   //#### JO added (2026-12-24)
    run_count_++;
    insn_count_ = insn_count;
    insn_phy_ = insn_phy_addr;
    return 0;
  }
  int ChainFence(uint32_t wait_cycles) {
    if (!chain_active_) return 0;
    chain_active_ = false;
    if (!finish_insn_) {
      finish_insn_ = VTAMemAlloc(sizeof(VTAGenericInsn), 1);
      memset(finish_insn_, 0, sizeof(VTAGenericInsn));
      static_cast<VTAGenericInsn *>(finish_insn_)->opcode = VTA_OPCODE_FINISH;
      finish_phy_ = VTAMemGetPhyAddr(finish_insn_);
      VTAFlushCache(finish_insn_, finish_phy_, sizeof(VTAGenericInsn));
    }
    EvtaTrace('F', 1);   //#### JO added (2026-12-24)
    if (WaitFetchIdle()) {
      in_run_ = false;
      return 1;
    }
    VTAWriteMappedReg(vta_fetch_handle_, VTA_FETCH_INSN_COUNT_OFFSET, 1);
    VTAWriteMappedReg(vta_fetch_handle_, VTA_FETCH_INSN_ADDR_OFFSET, finish_phy_);
    VTAReadMappedReg(vta_compute_handle_, VTA_COMPUTE_DONE_RD_OFFSET + 4);   // clear done_o_ap_vld (RunWait)
    VTAWriteMappedReg(vta_fetch_handle_, 0x0, VTA_START);
    gettimeofday(&run_start_, nullptr);
    run_count_++;
    in_run_ = true;
    insn_count_ = 1;
    insn_phy_ = finish_phy_;
    return RunWait(wait_cycles);
  }
  int WaitFetchIdle() {
    struct timeval t0, t1;
    gettimeofday(&t0, nullptr);
    for (uint32_t t = 1;; t++) {
      const uint32_t c = VTAReadMappedReg(vta_fetch_handle_, 0x0);
      if (!(c & 1) && (c & 4)) return 0;
      if ((t & 1023) == 0) {
        gettimeofday(&t1, nullptr);
        const uint64_t us = (t1.tv_sec - t0.tv_sec) * 1000000ull + t1.tv_usec - t0.tv_usec;
        if (us >= 5000000ull) {
          DumpHang(us, false, 0);
          return 1;
        }
      }
    }
  }

  //#### JO added (2026-11-01): one line of this EVTA's state: the HLS control register (offset 0: bit 0 start, 1 done,
  //#### 2 idle, 3 ready, 7 auto-restart) of fetch / load / compute / store, compute's done_o and done_o_ap_vld (reading
  //#### 0x1c clears it, so it is only read here when this EVTA is not running), its run count and whether a run is waiting
  void StateLine(char *buf, size_t n, bool readVld) {
    struct timeval now;
    gettimeofday(&now, nullptr);
    double ms = in_run_ ? ((now.tv_sec - run_start_.tv_sec) * 1e3 + (now.tv_usec - run_start_.tv_usec) / 1e3) : 0;
    snprintf(buf, n, "EVTA%u: fetch 0x%02x load 0x%02x compute 0x%02x store 0x%02x, done_o %u%s, fetch insn_count %u; "
             "run %u %s (%.1f ms), insn_count %u at 0x%08x",
             vta_index_, VTAReadMappedReg(vta_fetch_handle_, 0), VTAReadMappedReg(vta_load_handle_, 0),
             VTAReadMappedReg(vta_compute_handle_, 0), VTAReadMappedReg(vta_store_handle_, 0),
             VTAReadMappedReg(vta_compute_handle_, VTA_COMPUTE_DONE_RD_OFFSET),
             readVld ? (VTAReadMappedReg(vta_compute_handle_, VTA_COMPUTE_DONE_RD_OFFSET + 4) & 1 ? " (vld 1)" : " (vld 0)") : "",
             VTAReadMappedReg(vta_fetch_handle_, VTA_FETCH_INSN_COUNT_OFFSET), run_count_,
             in_run_ ? "waiting" : "not in a run", ms, insn_count_, (unsigned)insn_phy_);
  }
  void DumpHang(uint64_t us, bool written, unsigned flag);

 private:
  // VTA handles (register maps)
  void* vta_fetch_handle_{nullptr};
  void* vta_load_handle_{nullptr};
  void* vta_compute_handle_{nullptr};
  void* vta_store_handle_{nullptr};
  void* vta_axiperfmonitor_handle_{nullptr};

  //#### JO changed: size named so Run() can bound-check it
  //struct ProfileEvent event_buffer_[1024];
  struct ProfileEvent event_buffer_[PROFILE_MAX_EVENTS];
  uint32_t current_event_index_;
  //#### JO added
  uint32_t dropped_events_{0};
  uint32_t vta_index_;
  //#### JO added (2026-11-01): for DumpHang
  uint32_t run_count_{0};
  volatile bool in_run_{false};
  struct timeval run_start_{};
  uint32_t insn_count_{0};
  vta_phy_addr_t insn_phy_{0};
  //#### JO added (2026-12-11, EVTA_CHAIN)
  bool chain_active_{false};
  void *finish_insn_{nullptr};
  vta_phy_addr_t finish_phy_{0};
};

void VTADevice::DumpHang(uint64_t us, bool written, unsigned flag) {
  static std::mutex m;
  std::lock_guard<std::mutex> lock(m);
  fprintf(stderr, "EVTA%u: run %u (%u instructions at 0x%08x) not done after %.1f ms (done_o_ap_vld seen %d, done_o %u)\n",
          vta_index_, run_count_, insn_count_, (unsigned)insn_phy_, us / 1e3, written, flag);
  char line[512];
  for (int i = 0; i < VTA_DEVICE_NUM; i++) {
    VTADevice *d = static_cast<VTADevice *>(createdVTADeviceHandle[i]);
    if (!d) continue;
    d->StateLine(line, sizeof(line), false);
    fprintf(stderr, "  %s\n", line);
  }
  fflush(stderr);
}

VTADeviceHandle VTADeviceAlloc(int index) {
#ifdef VTA_DEBUG_MODE
  printf("devAlloc idx=%d\n",index);
#endif
  if (createdVTADeviceHandle[index] == nullptr) createdVTADeviceHandle[index] = new VTADevice(index);
#ifdef VTA_DEBUG_MODE
  printf("addr = %p\n",createdVTADeviceHandle[index]);
#endif
  return createdVTADeviceHandle[index];
}

void VTADeviceFree(VTADeviceHandle handle) {
  int index = ((VTADevice*)handle)->GetIndex();
  if(index >= VTA_DEVICE_NUM) {
    printf("[ERROR] invalid vta device handle: %p. index: %d\n", handle, index);
    return;

  }
  createdVTADeviceHandle[index]=nullptr;  
  delete static_cast<VTADevice*>(handle);
}

int VTADeviceRun(VTADeviceHandle handle,
                 vta_phy_addr_t insn_phy_addr,
                 uint32_t insn_count,
                 uint32_t wait_cycles) {
  return static_cast<VTADevice*>(handle)->Run(
      insn_phy_addr, insn_count, wait_cycles);
}

//#### JO added (2026-11-05): VTADeviceRun in two halves
void VTADeviceRunStart(VTADeviceHandle handle, vta_phy_addr_t insn_phy_addr, uint32_t insn_count) {
  static_cast<VTADevice*>(handle)->RunStart(insn_phy_addr, insn_count);
}

void VTASetWaitWork(int (*fn)(void *), void *arg) {
  tWaitWork = fn;
  tWaitArg = arg;
}
int VTADeviceRunWait(VTADeviceHandle handle, uint32_t wait_cycles) {
  return static_cast<VTADevice*>(handle)->RunWait(wait_cycles);
}
//#### JO added (2026-12-11, EVTA_CHAIN)
int VTADeviceChainStart(VTADeviceHandle handle, vta_phy_addr_t insn_phy_addr, uint32_t insn_count) {
  return static_cast<VTADevice*>(handle)->ChainStart(insn_phy_addr, insn_count);
}
int VTADeviceChainFence(VTADeviceHandle handle, uint32_t wait_cycles) {
  return static_cast<VTADevice*>(handle)->ChainFence(wait_cycles);
}

