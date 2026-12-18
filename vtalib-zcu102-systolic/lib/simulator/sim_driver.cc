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
 */

/*!
 * \file sim_driver.cc
 * \brief VTA driver for simulated backend.
 */




#include <driver.h>
#include <hw_spec.h>
#include <sim_tlpp.h>
#include <type_traits>
#include <mutex>
#include <map>
#include <unordered_map>
#include <cstring>
#include <sstream>

#include <virtual_memory.h>
#include <vector>
//#### JO added (2026-11-11): the ALU extension reference model (the zcu102 header dir is not on the simulator include path)
#include "../../include/zcu102/vta/alu_ext_ref.h"

namespace vta {
namespace sim {

/*! \brief debug flag for skipping computation */
enum DebugFlagMask {
  kSkipExec = 1
};

/*!
 * \brief Helper class to pack and unpack bits
 *  Applies truncation when pack to low level bits.
 *
 * \tparam bits The number of bits in integer.
 * \note This implementation relies on little endian.
 */
template<uint32_t bits>
class BitPacker {
 public:
  explicit BitPacker(void* data) {
    data_ = static_cast<uint32_t*>(data);
  }

  uint32_t GetUnsigned(uint32_t index) const {
    if (bits == 32) {
      return data_[index];
    } else if (bits == 16) {
      return reinterpret_cast<uint16_t*>(data_)[index];
    } else if (bits == 8) {
      return reinterpret_cast<uint8_t*>(data_)[index];
    } else {
      uint32_t offset = index / kNumPackElem;
      uint32_t shift = index % kNumPackElem;
      return (data_[offset] >> shift) & kMask;
    }
  }

  int32_t GetSigned(uint32_t index) const {
    if (bits == 32) {
      return reinterpret_cast<int32_t*>(data_)[index];
    } else if (bits == 16) {
      return reinterpret_cast<int16_t*>(data_)[index];
    } else if (bits == 8) {
      return reinterpret_cast<int8_t*>(data_)[index];
    } else {
      uint32_t offset = index / kNumPackElem;
      uint32_t shift = (index % kNumPackElem) * bits;
      int32_t uvalue = static_cast<int32_t>(
          (data_[offset] >> shift) & kMask);
      int kleft = 32 - bits;
      return (uvalue << kleft) >> kleft;
    }
  }

  void SetUnsigned(uint32_t index, uint32_t value) {
    if (bits == 32) {
      data_[index] = value;
    } else if (bits == 16) {
      reinterpret_cast<uint16_t*>(data_)[index] = value;
    } else if (bits == 8) {
      reinterpret_cast<uint8_t*>(data_)[index] = value;
    } else {
      uint32_t offset = index / kNumPackElem;
      uint32_t shift = (index % kNumPackElem) * bits;
      data_[offset] &= (~(kMask << shift));
      data_[offset] |= (value & kMask) << shift;
    }
  }

  void SetSigned(uint32_t index, int32_t value) {
    if (bits == 32) {
      reinterpret_cast<int32_t*>(data_)[index] = value;
    } else if (bits == 16) {
      reinterpret_cast<int16_t*>(data_)[index] = value;
    } else if (bits == 8) {
      reinterpret_cast<int8_t*>(data_)[index] = value;
    } else {
      uint32_t offset = index / kNumPackElem;
      uint32_t shift = (index % kNumPackElem) * bits;
      data_[offset] &= (~(kMask << shift));
      data_[offset] |= static_cast<uint32_t>(value & kMask) << shift;
    }
  }

 private:
  uint32_t* data_;
  static constexpr uint32_t kNumPackElem = 32 / bits;
  static constexpr uint32_t kMask = (1U << (bits >= 32U ? 31U : bits)) - 1U;
};

/*!
 * \brief DRAM memory manager
 *  Implements simple paging to allow physical address translation.
 */
using DRAM = ::vta::vmem::VirtualMemoryManager;

/*!
 * \brief Register file.
 * \tparam kBits Number of bits of one value.
 * \tparam kLane Number of lanes in one element.
 * \tparam kMaxNumElem Maximum number of element.
 */
template<int kBits, int kLane, int kMaxNumElem>
class SRAM {
 public:
  /*! \brief Bytes of single vector element */
  static const int kElemBytes = (kBits * kLane + 7) / 8;
  /*! \brief content data type */
  using DType = typename std::aligned_storage<kElemBytes, kElemBytes>::type;
  SRAM() {
    data_ = new DType[kMaxNumElem];
  }
  ~SRAM() {
    delete [] data_;
  }
  // Get the i-th index
  //#### JO changed (2026-12-18, docs/evta_resource_shrink.md 6): EVTA_SIM_WGT_CUT=1 models a "_wc512" bitstream's wgt banks
  //#### (Makefile WCUT=1: entry address bit 9 dropped, entry e of a half = word e % 512): SetCut(true) on wgt_. A read of an
  //#### entry whose word was last LOADed as another entry is reported (the software must not rely on both).
  void SetCut(bool on) {
    cut_ = on;
    if (on && !owner_) { owner_ = new uint32_t[kMaxNumElem]; for (int i = 0; i < kMaxNumElem; i++) owner_[i] = 0xffffffffu; }
  }
  uint32_t Word(uint32_t index) const { return cut_ ? ((index & 0x400u) | (index & 0x1ffu)) : index; }
  void* BeginPtr(uint32_t index) {
    CHECK_LT(index, kMaxNumElem);
    //return &(data_[index]);
    if (cut_ && owner_[Word(index)] != index) {
      static int n = 0;
      if (n++ < 20) fprintf(stderr, "EVTA_SIM_WGT_CUT conflict: read of wgt entry %u, its word %u holds entry %u\n", index, Word(index), owner_[Word(index)]);
      conflicts_++;
    }
    return &(data_[Word(index)]);
  }
  uint64_t conflicts_ = 0;
  // Execute the load instruction on this SRAM
  void Load(const VTAMemInsn* op,
            DRAM* dram,
            uint64_t* load_counter,
            bool skip_exec) {
    load_counter[0] += (op->x_size * op->y_size) * kElemBytes;
    if (skip_exec) return;
    if (cut_) {   //#### JO added (2026-12-18): entry by entry to the cut word (no pads on wgt LOADs)
      CHECK_EQ(op->x_pad_0 + op->x_pad_1 + op->y_pad_0 + op->y_pad_1, 0);
      uint8_t* d = static_cast<uint8_t*>(dram->GetAddr(op->dram_base * kElemBytes));
      CHECK_LE(op->sram_base + (uint64_t)op->x_size * op->y_size, (uint64_t)kMaxNumElem);
      for (uint32_t y = 0; y < op->y_size; ++y, d += kElemBytes * op->x_stride)
        for (uint32_t x = 0; x < op->x_size; ++x) {
          const uint32_t e = op->sram_base + y * op->x_size + x;
          memcpy(&data_[Word(e)], d + (size_t)x * kElemBytes, kElemBytes);
          owner_[Word(e)] = e;
        }
      return;
    }
    DType* sram_ptr = data_ + op->sram_base;
    uint8_t* dram_ptr = static_cast<uint8_t*>(dram->GetAddr(
        op->dram_base * kElemBytes));
    uint64_t xtotal = op->x_size + op->x_pad_0 + op->x_pad_1;
    uint32_t ytotal = op->y_size + op->y_pad_0 + op->y_pad_1;
    uint64_t sram_end = op->sram_base + xtotal * ytotal;
    CHECK_LE(sram_end, kMaxNumElem);
    memset(sram_ptr, 0, kElemBytes * xtotal * op->y_pad_0);
    sram_ptr += xtotal * op->y_pad_0;

    for (uint32_t y = 0; y < op->y_size; ++y) {
      memset(sram_ptr, 0, kElemBytes * op->x_pad_0);
      sram_ptr += op->x_pad_0;
      memcpy(sram_ptr, dram_ptr, kElemBytes * op->x_size);
      sram_ptr += op->x_size;
      memset(sram_ptr, 0, kElemBytes * op->x_pad_1);
      sram_ptr += op->x_pad_1;
      dram_ptr += kElemBytes * op->x_stride;
    }
    memset(sram_ptr, 0, kElemBytes * xtotal * op->y_pad_1);
  }
  // Execute the store instruction on this SRAM apply trucation.
  // This relies on the elements is 32 bits
  template<int target_bits>
  void TruncStore(const VTAMemInsn* op, DRAM* dram) {
    CHECK_EQ(op->x_pad_0, 0);
    CHECK_EQ(op->x_pad_1, 0);
    CHECK_EQ(op->y_pad_0, 0);
    CHECK_EQ(op->y_pad_1, 0);
    int target_width = (target_bits * kLane + 7) / 8;
    BitPacker<kBits> src(data_ + op->sram_base);
    BitPacker<target_bits> dst(dram->GetAddr(op->dram_base * target_width));
    for (uint32_t y = 0; y < op->y_size; ++y) {
      for (uint32_t x = 0; x < op->x_size; ++x) {
        uint32_t sram_base = y * op->x_size + x;
        uint32_t dram_base = y * op->x_stride + x;
        for (int i = 0; i < kLane; ++i) {
          dst.SetSigned(dram_base * kLane + i,
                        src.GetSigned(sram_base * kLane +i));
        }
      }
    }
  }

 private:
  /*! \brief internal data content */
  DType* data_;
  bool cut_ = false;
  uint32_t* owner_ = nullptr;
};


/*!
 * \brief Memory information of special memory region.
 *  Use MemoryInfo as its container type
 */
class Profiler {
 public:
  /*! \brief The memory load statistics */
  uint64_t inp_load_nbytes{0};
  /*! \brief The memory load statistics */
  uint64_t wgt_load_nbytes{0};
  /*! \brief The ACC memory load statistics */
  uint64_t acc_load_nbytes{0};
  /*! \brief The ACC memory load statistics */
  uint64_t uop_load_nbytes{0};
  /*! \brief The ACC memory load statistics */
  uint64_t out_store_nbytes{0};
  /*! \brief instr counter for gemm */
  uint64_t gemm_counter{0};
  /*! \brief instr counter for ALU ops */
  uint64_t alu_counter{0};
  /*! \brief set debug mode */
  int64_t debug_flag{0};
  /*! \brief clear the profiler */
  void Clear() {
    inp_load_nbytes = 0;
    wgt_load_nbytes = 0;
    acc_load_nbytes = 0;
    uop_load_nbytes = 0;
    out_store_nbytes = 0;
    gemm_counter = 0;
    alu_counter = 0;
  }
  /*! \return Whether we should skip execution. */
  bool SkipExec() const {
    return (debug_flag & DebugFlagMask::kSkipExec) != 0;
  }

  std::string AsJSON() {
    std::ostringstream os;
    os << "{\n"
       << " \"inp_load_nbytes\":" << inp_load_nbytes << ",\n"
       << " \"wgt_load_nbytes\":" << wgt_load_nbytes << ",\n"
       << " \"acc_load_nbytes\":" << acc_load_nbytes << ",\n"
       << " \"uop_load_nbytes\":" << uop_load_nbytes << ",\n"
       << " \"out_store_nbytes\":" << out_store_nbytes << ",\n"
       << " \"gemm_counter\":" << gemm_counter << ",\n"
       << " \"alu_counter\":" << alu_counter << "\n"
       <<"}\n";
    return os.str();
  }

  static Profiler* ThreadLocal(int index=0) {
    static thread_local Profiler inst[VTA_DEVICE_NUM];
    return &inst[index];
  }
};


// Simulate device
// TODO(tqchen,thierry): queue based event driven simulation.
class Device {
 public:
  Device(int index=0) {
    prof_ = Profiler::ThreadLocal(index);
    dram_ = DRAM::Global();
    ptlpp = TlppVerify::Global(index);
    //#### JO added (2026-12-18): the wgt banks of a "_wc512" bitstream (SRAM::SetCut)
    if (getenv("EVTA_SIM_WGT_CUT") && atoi(getenv("EVTA_SIM_WGT_CUT")) > 0) wgt_.SetCut(true);
  }

  int Run(vta_phy_addr_t insn_phy_addr,
          uint32_t insn_count,
          uint32_t wait_cycles) {
    VTAGenericInsn* insn = static_cast<VTAGenericInsn*>(
        dram_->GetAddr(insn_phy_addr));
    finish_counter_ = 0;
    for (uint32_t i = 0; i < insn_count; ++i) {
      this->Run(insn + i);
    }
    this->TlppSynchronization();
    return 0;
  }

 private:
  static void Run_Insn(const VTAGenericInsn* insn, void * dev) {
    Device * device = reinterpret_cast<Device *> (dev);
    const VTAMemInsn* mem = reinterpret_cast<const VTAMemInsn*>(insn);
    const VTAGemInsn* gem = reinterpret_cast<const VTAGemInsn*>(insn);
    const VTAAluInsn* alu = reinterpret_cast<const VTAAluInsn*>(insn);
    switch (mem->opcode) {
      case VTA_OPCODE_LOAD: device->RunLoad(mem); break;
      case VTA_OPCODE_STORE: device->RunStore(mem); break;
      case VTA_OPCODE_GEMM: device->RunGEMM(gem); break;
      case VTA_OPCODE_ALU: device->RunALU(alu); break;
      case VTA_OPCODE_FINISH: ++(device->finish_counter_); break;
      default: {
        //LOG(FATAL) << "Unknown op_code" << mem->opcode;
      }
    }
  }

 private:
  void Run(const VTAGenericInsn* insn) {
    ptlpp->TlppPushInsn(insn);
  }

  void TlppSynchronization(void) {
    ptlpp->TlppSynchronization(Run_Insn, reinterpret_cast<void *> (this));
  }

  void RunLoad(const VTAMemInsn* op) {
    if (op->x_size == 0) return;
    if (op->memory_type == VTA_MEM_ID_INP) {
      //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): index bit VTA_INP_HI_BIT = the upper half of the entries ("_k2")
      if ((op->sram_base >> VTA_INP_HI_BIT) & 1) {
        VTAMemInsn o = *op;
        o.sram_base &= ~(1u << VTA_INP_HI_BIT);
        inp_hi_.Load(&o, dram_, &(prof_->inp_load_nbytes), prof_->SkipExec());
        return;
      }
      inp_.Load(op, dram_, &(prof_->inp_load_nbytes), prof_->SkipExec());
    } else if (op->memory_type == VTA_MEM_ID_WGT) {
      wgt_.Load(op, dram_, &(prof_->wgt_load_nbytes), prof_->SkipExec());
    } else if (op->memory_type == VTA_MEM_ID_ACC) {
      acc_.Load(op, dram_, &(prof_->acc_load_nbytes), prof_->SkipExec());
    } else if (op->memory_type == VTA_MEM_ID_UOP) {
      // always load in uop, since uop is stateful
      // subsequent non-debug mode exec can depend on it.
      uop_.Load(op, dram_, &(prof_->uop_load_nbytes), false);
    } else {
      //LOG(FATAL) << "Unknown memory_type=" << op->memory_type;
    }
  }

  void RunStore(const VTAMemInsn* op) {
    if (op->x_size == 0) return;
    //#### JO changed to make instruction width = 256bit
    //if (op->memory_type == VTA_MEM_ID_ACC ||
    //    op->memory_type == VTA_MEM_ID_UOP) {
    if (op->memory_type == VTA_MEM_ID_ACC ||
        op->memory_type == VTA_MEM_ID_UOP ||
        op->memory_type == VTA_MEM_ID_OUT) {
      prof_->out_store_nbytes += (
          op->x_size * op->y_size * VTA_BATCH * VTA_BLOCK_OUT * VTA_OUT_WIDTH / 8);
      if (!prof_->SkipExec()) {
        //#### JO changed (2026-11-14): from the out buffer (out_), as the hardware (was: acc truncated)
        // acc_.TruncStore<VTA_OUT_WIDTH>(op, dram_);
        int8_t *d = static_cast<int8_t *>(dram_->GetAddr(op->dram_base * kOutLanes));
        //#### JO added (2026-12-11, "_sr", store_dma.v RES): pad_1 bit 0: add the residual at pad_0 (same offsets), per byte
        const uint64_t c = op->pad_1;
        //#### JO added (2026-12-13, "_sp", store_dma.v POOL): spool: the max pool of a pw x ph conv tile from sram_base
        const uint32_t sp = op->spool;
        if (sp >> 31 & 1) {
          const int pw = sp & 255, ph = sp >> 8 & 255, k3 = sp >> 16 & 1, kk = k3 ? 3 : 2;
          const int ec = 1 + (k3 & (sp >> 17 & 1)), er = 1 + (k3 & (sp >> 18 & 1));
          static uint64_t npool = 0;
          static bool reg = [] { atexit([] { if (npool) fprintf(stderr, "EVTA sim: store pooled entries %llu\n", (unsigned long long)npool); }); return true; }();
          (void)reg;
          for (uint32_t y = 0; y < op->y_size; ++y)
            for (uint32_t x = 0; x < op->x_size; ++x) {
              int8_t *o = d + (size_t)(y * op->x_stride + x) * kOutLanes;
              for (int l = 0; l < (int)kOutLanes; l++) {
                int m = -128;
                for (int r = er - kk + 1 + 2 * (int)y; r <= er + 2 * (int)y; r++)
                  for (int q = ec - kk + 1 + 2 * (int)x; q <= ec + 2 * (int)x; q++)
                    if (r >= 0 && r < ph && q >= 0 && q < pw) m = std::max(m, (int)out_[op->sram_base + r * pw + q][l]);
                o[l] = (int8_t)m;
              }
              npool++;
            }
        } else
        if (c & 1) {
          const int8_t *r = static_cast<const int8_t *>(dram_->GetAddr((uint64_t)op->pad_0 * kOutLanes));
          const int shlV = c >> 1 & 7, shlT = c >> 4 & 7, rnd = c >> 7 & 3, sh = c >> 9 & 15, m2 = c >> 29 & 1, q2 = c >> 30 & 7;
          const int lo = (int8_t)(c >> 13 & 255), hi = (int8_t)(c >> 21 & 255), a2 = (int8_t)(c >> 33 & 255),
                    b2 = (int8_t)(c >> 41 & 255);
          static uint64_t nres = 0;
          static bool reg = [] { atexit([] { if (nres) fprintf(stderr, "EVTA sim: store residual adds %llu\n", (unsigned long long)nres); }); return true; }();
          (void)reg;
          for (uint32_t y = 0; y < op->y_size; ++y)
            for (uint32_t x = 0; x < op->x_size; ++x) {
              const size_t o = (size_t)(y * op->x_stride + x) * kOutLanes;
              const int8_t *v = out_[op->sram_base + y * op->x_size + x];
              for (int l = 0; l < (int)kOutLanes; l++) {
                const int s = v[l] * (1 << shlV) + r[o + l] * (1 << shlT);
                const int h = rnd && sh ? (1 << (sh - 1)) - (rnd == 2 && s < 0) : 0;
                int yv = std::min(hi, std::max(lo, (s + h) >> sh));
                int u = m2 ? (yv + (q2 ? 1 << (q2 - 1) : 0)) >> q2 : yv * (1 << q2);
                d[o + l] = (int8_t)std::min(b2, std::max(a2, u));
              }
              nres++;
            }
        } else
        for (uint32_t y = 0; y < op->y_size; ++y)
          for (uint32_t x = 0; x < op->x_size; ++x)
            memcpy(d + (size_t)(y * op->x_stride + x) * kOutLanes, out_[op->sram_base + y * op->x_size + x], kOutLanes);
      }
    } else {
      //LOG(FATAL) << "Store do not support memory_type="
      //           << op->memory_type;
    }
  }

  void RunGEMM(const VTAGemInsn* op) {
    //#### JO added (2026-12-12, docs/resnet50_optimization.md §5.17, "_opg"): out_page: the out writes at entry + VTA_ACC_BUFF_DEPTH
    const uint32_t opg = op->out_page ? VTA_ACC_BUFF_DEPTH : 0;
    //#### JO added (2026-11-24, docs/evta_dw_unit.md 3): depthwise window mode (bitstreams "_dw"): every step shifts the
    //#### window {win1, win2, inp[src]}; an emit step (uop bit VTA_UOP_DW_EMIT) adds sum_k w[wgt][j][k] * win_k[j] to acc[dst][j]
    if (op->dw_win && !op->reset_reg) {
      prof_->gemm_counter += op->iter_out * op->iter_in * (op->uop_end - op->uop_bgn);
      if (prof_->SkipExec()) return;
      //#### JO changed (2026-12-09, 32-channel depthwise, docs/evta_gemm_32x32.md §6): a second window over the upper inp half
      //#### (win2, gemm_sa's second sa_dw); a dw step with uop bit VTA_UOP_O2 writes acc[dst without VTA_ACC_HALF] from win x
      //#### wgt and acc[dst | VTA_ACC_HALF] from win2 x wgt2 (the instruction's wgt offsets on both)
      int8_t win[2][3][VTA_BLOCK_IN] = {};
      static uint64_t ndw2 = 0;
      static bool reg = [] { atexit([] { if (ndw2) fprintf(stderr, "EVTA sim: DW2 paired depthwise emits %llu\n", (unsigned long long)ndw2); }); return true; }();
      (void)reg;
      for (uint32_t y = 0; y < op->iter_out; ++y)
        for (uint32_t x = 0; x < op->iter_in; ++x)
          for (uint32_t uindex = op->uop_bgn; uindex < op->uop_end; ++uindex) {
            VTAUop* uop_ptr = static_cast<VTAUop*>(uop_.BeginPtr(uindex));
            uint64_t bits;
            memcpy(&bits, uop_ptr, sizeof bits);
            uint32_t acc_idx = uop_ptr->dst_idx + y * op->dst_factor_out + x * op->dst_factor_in;
            uint32_t inp_idx = uop_ptr->src_idx + y * op->src_factor_out + x * op->src_factor_in;
            uint32_t wgt_idx = uop_ptr->wgt_idx + y * op->wgt_factor_out + x * op->wgt_factor_in;
            uint32_t wgt2_idx = (uint32_t)((bits >> VTA_UOP_WGT2_0) & ((1u << VTA_LOG_WGT_BUFF_DEPTH) - 1)) +
                                y * op->wgt_factor_out + x * op->wgt_factor_in;
            const bool op2 = (bits >> VTA_UOP_O2) & 1;
            BitPacker<VTA_INP_WIDTH> inp(inp_.BeginPtr(inp_idx));
            BitPacker<VTA_INP_WIDTH> inp2(inp_hi_.BeginPtr(inp_idx));
            for (uint32_t j = 0; j < VTA_BLOCK_IN; ++j)
              for (int h = 0; h < 2; h++) {
                win[h][0][j] = win[h][1][j];
                win[h][1][j] = win[h][2][j];
                win[h][2][j] = (int8_t)(h ? inp2.GetSigned(j) : inp.GetSigned(j));
              }
            if (!((bits >> VTA_UOP_DW_EMIT) & 1)) continue;
            if (op2) ndw2++;
            for (uint32_t h = 0; h < (op2 ? 2u : 1u); h++) {
              const uint32_t ai = op2 ? ((acc_idx & ~VTA_ACC_HALF) | (h ? VTA_ACC_HALF : 0)) : acc_idx;
              BitPacker<VTA_ACC_WIDTH> acc(acc_.BeginPtr(ai));
              BitPacker<VTA_WGT_WIDTH> wgt(wgt_.BeginPtr(h ? wgt2_idx : wgt_idx));
              for (uint32_t j = 0; j < VTA_BLOCK_OUT; ++j) {
                int32_t sum = acc.GetSigned(j);
                for (uint32_t k = 0; k < 3; ++k) sum += win[h][k][j] * wgt.GetSigned(j * VTA_BLOCK_IN + k);
                acc.SetSigned(j, sum);
                out_[ai + opg][j] = vta_alu_ref::requant(sum, (int8_t)(sum & 255), op->rq_en, (int)op->rq_round,
                                                   (int)op->rq_shift, (int)op->rq_lo, (int)op->rq_hi);
              }
            }
          }
      return;
    }
    if (!op->reset_reg) {
      prof_->gemm_counter += op->iter_out * op->iter_in * (op->uop_end - op->uop_bgn);
      if (prof_->SkipExec()) return;
      for (uint32_t y = 0; y < op->iter_out; ++y) {
        for (uint32_t x = 0; x < op->iter_in; ++x) {
          for (uint32_t uindex = op->uop_bgn; uindex < op->uop_end; ++uindex) {
            VTAUop* uop_ptr = static_cast<VTAUop*>(uop_.BeginPtr(uindex));
            // Read in memory indices
            uint32_t acc_idx = uop_ptr->dst_idx;
            uint32_t inp_idx = uop_ptr->src_idx;
            uint32_t wgt_idx = uop_ptr->wgt_idx;

            acc_idx += y * op->dst_factor_out + x * op->dst_factor_in;
            inp_idx += y * op->src_factor_out + x * op->src_factor_in;
            wgt_idx += y * op->wgt_factor_out + x * op->wgt_factor_in;
            //#### JO changed (2026-12-07, docs/evta_gemm_2clk.md §10.9): an output-pair step (uop bit VTA_UOP_O2) runs the step body
            //#### twice: acc[dst without VTA_ACC_HALF] with wgt / wgt2, acc[dst | VTA_ACC_HALF] with wgt / wgt2 ^ VTA_WGT_HALF
            uint64_t ub0;
            memcpy(&ub0, uop_ptr, sizeof ub0);
            const bool op2 = (ub0 >> VTA_UOP_O2) & 1;
            if (op2) {
              static uint64_t no = 0;
              static bool reg = [] { atexit([] { fprintf(stderr, "EVTA sim: O2 output-pair steps %llu\n", (unsigned long long)no); }); return true; }();
              (void)reg;
              no++;
            }
            for (uint32_t half = 0; half < (op2 ? 2u : 1u); half++) {
            if (op2) acc_idx = (acc_idx & ~VTA_ACC_HALF) | (half ? VTA_ACC_HALF : 0);
            const uint32_t wx = half ? VTA_WGT_HALF : 0;
            BitPacker<VTA_ACC_WIDTH> acc(acc_.BeginPtr(acc_idx));
            //#### JO added (2026-12-12, "_bf", docs/resnet50_optimization.md §5.18): bias_add: the sum starts from acc[bias_base + y] in the
            //#### half of dst (gemm_sa: separate half memories) instead of acc[dst]
            const uint32_t rd_idx = op->bias_add ? (((op->bias_base + y) & (VTA_ACC_HALF - 1)) | (acc_idx & VTA_ACC_HALF)) : acc_idx;
            BitPacker<VTA_ACC_WIDTH> accr(acc_.BeginPtr(rd_idx));
            if (op->bias_add) {   // the bias-add steps, printed at exit
              static uint64_t nb = 0;
              static bool reg = [] { atexit([] { fprintf(stderr, "EVTA sim: bias-add steps %llu\n", (unsigned long long)nb); }); return true; }();
              (void)reg;
              nb++;
            }
            BitPacker<VTA_INP_WIDTH> inp(inp_.BeginPtr(inp_idx));
            BitPacker<VTA_WGT_WIDTH> wgt(wgt_.BeginPtr(wgt_idx ^ wx));
            //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): a paired step (uop bit VTA_UOP_K2) adds the upper half of the
            //#### inp entry times wgt[wgt2] (wgt2 with the same offsets)
            uint64_t ub;
            memcpy(&ub, uop_ptr, sizeof ub);
            const bool kp = (ub >> VTA_UOP_K2) & 1;
            uint32_t wgt2_idx = (uint32_t)((ub >> VTA_UOP_WGT2_0) & ((1u << VTA_LOG_WGT_BUFF_DEPTH) - 1)) +
                                y * op->wgt_factor_out + x * op->wgt_factor_in;
            if (kp && half == 0) {   // the paired steps, printed at exit (tests/run_k2_test.sh)
              static uint64_t nk = 0;
              static bool reg = [] { atexit([] { fprintf(stderr, "EVTA sim: K2 paired steps %llu\n", (unsigned long long)nk); }); return true; }();
              (void)reg;
              nk++;
            }
            BitPacker<VTA_INP_WIDTH> inp2(inp_hi_.BeginPtr(inp_idx));
            BitPacker<VTA_WGT_WIDTH> wgt2(wgt_.BeginPtr((kp ? wgt2_idx : wgt_idx) ^ wx));

            // gemm loop
            for (uint32_t i = 0; i < VTA_BATCH; ++i) {
              for (uint32_t j = 0; j < VTA_BLOCK_OUT; ++j) {
                uint32_t acc_offset = i * VTA_BLOCK_OUT + j;
                //int32_t sum = acc.GetSigned(acc_offset);
                int32_t sum = accr.GetSigned(acc_offset);   //#### JO: accr (bias_add, 2026-12-12)
                for (uint32_t k = 0; k < VTA_BLOCK_IN; ++k) {
                  sum +=
                      inp.GetSigned(i * VTA_BLOCK_IN + k) *
                      wgt.GetSigned(j * VTA_BLOCK_IN + k);
                }
                if (kp)
                  for (uint32_t k = 0; k < VTA_BLOCK_IN; ++k)
                    sum += inp2.GetSigned(i * VTA_BLOCK_IN + k) * wgt2.GetSigned(j * VTA_BLOCK_IN + k);
                acc.SetSigned(acc_offset, sum);
                //#### JO added (2026-11-14): out = the low 8 bits, or the requantize (rq_*)
                out_[acc_idx + opg][acc_offset] = vta_alu_ref::requant(sum, (int8_t)(sum & 255), op->rq_en, (int)op->rq_round,
                                                                  (int)op->rq_shift, (int)op->rq_lo, (int)op->rq_hi);
                //#### JO added (2026-12-11, "_grqa", sa_rmw GRQA): rq round 3 also puts the requantized int8 into acc
                if (op->rq_en && op->rq_round == 3) acc.SetSigned(acc_offset, out_[acc_idx + opg][acc_offset]);
              }
            }
            }   //#### JO: half (2026-12-07)
          }
        }
      }
    } else {
      if (prof_->SkipExec()) return;
      // reset
      for (uint32_t y = 0; y < op->iter_out; ++y) {
        for (uint32_t x = 0; x < op->iter_in; ++x) {
          for (uint32_t uindex = op->uop_bgn; uindex < op->uop_end; ++uindex) {
            VTAUop* uop_ptr = static_cast<VTAUop*>(uop_.BeginPtr(uindex));
            uint32_t acc_idx = uop_ptr->dst_idx;
            acc_idx += y * op->dst_factor_out + x * op->dst_factor_in;
            //#### JO added (2026-12-09, docs/evta_gemm_32x32.md §7): a reset step with uop bit VTA_UOP_O2 zeroes both acc halves
            uint64_t ub0;
            memcpy(&ub0, uop_ptr, sizeof ub0);
            const bool op2 = (ub0 >> VTA_UOP_O2) & 1;
            if (op2) {
              static uint64_t nr = 0;
              static bool reg = [] { atexit([] { fprintf(stderr, "EVTA sim: O2 reset steps %llu\n", (unsigned long long)nr); }); return true; }();
              (void)reg;
              nr++;
            }
            //#### JO added (2026-12-09): bias reset: acc[dst] = acc[src] (src in acc, in the half written; out as a GEMM step)
            uint32_t src_idx = uop_ptr->src_idx + y * op->src_factor_out + x * op->src_factor_in;
            for (uint32_t half = 0; half < (op2 ? 2u : 1u); half++) {
            if (op2) acc_idx = (acc_idx & ~VTA_ACC_HALF) | (half ? VTA_ACC_HALF : 0);
            if (op2) src_idx = (src_idx & ~VTA_ACC_HALF) | (half ? VTA_ACC_HALF : 0);
            BitPacker<VTA_ACC_WIDTH> acc(acc_.BeginPtr(acc_idx));
            BitPacker<VTA_ACC_WIDTH> bsrc(acc_.BeginPtr(src_idx & (VTA_ACC_BUFF_DEPTH - 1)));
            for (uint32_t i = 0; i < VTA_BATCH * VTA_BLOCK_OUT; ++i) {
              const int32_t v = op->bias_reset ? (int32_t)bsrc.GetSigned(i) : 0;
              acc.SetSigned(i, v);
              //out_[acc_idx][i] = 0;   //#### JO added (2026-11-14)
              out_[acc_idx + opg][i] = op->bias_reset ? vta_alu_ref::requant(v, (int8_t)(v & 255), op->rq_en, (int)op->rq_round,
                                                                       (int)op->rq_shift, (int)op->rq_lo, (int)op->rq_hi) : 0;
            }
            }   //#### JO: half (2026-12-09)
          }
        }
      }
    }
  }

  //#### JO added (2026-11-11, ALU extension, docs/evta_isa_ext.md 8): the extended operations (VTA_ALUX_*), rq_* and lut_en
  //#### through the reference model (include/zcu102/vta/alu_ext_ref.h).
  //#### JO changed (2026-11-14): the out values go to out_ (STORE reads it), acc keeps the 32-bit result as the hardware.
  //#### Was: no out buffer, an instruction with rq_en / lut_en wrote its int8 out value into acc sign-extended.
  uint8_t lut_[256] = {0};
  //#### JO added (2026-11-12, ALU extension): EVTA_ALU_HAZARD=<window> (17 for the HLS ALUX vector loop): count the steps of
  //#### each ALU instruction that read an acc entry written by one of the <window> steps before them (vta_alu_ref::hazards;
  //#### no forwarding in the HLS ALU loop); printed at exit, and the first such instruction
  void HazardCheck(const VTAAluInsn* op) {
    static const int w = getenv("EVTA_ALU_HAZARD") ? atoi(getenv("EVTA_ALU_HAZARD")) : 0;
    if (w <= 0 || (op->use_imm && VTA_ALU_FULL_OP(*op) < 4 && !op->lut_en)) return;   // the imm loop (II 1) has no hazard
    struct Count {
      long insns = 0, steps = 0, bad = 0;
      ~Count() { fprintf(stderr, "EVTA_ALU_HAZARD: %ld vector ALU instructions, %ld steps, %ld read an entry written within the last %d steps\n", insns, steps, bad, w); }
    };
    static Count c;
    const long h = vta_alu_ref::hazards(*op, static_cast<VTAUop*>(uop_.BeginPtr(0)), w);
    if (h && !c.bad)
      fprintf(stderr, "EVTA_ALU_HAZARD: first at ALU op %d, %u x %u steps, %ld hazards\n", VTA_ALU_FULL_OP(*op), op->iter_out, op->iter_in, h);
    c.insns++, c.steps += (long)op->iter_out * op->iter_in * (op->uop_end - op->uop_bgn), c.bad += h;
  }
  //#### JO added (2026-11-15, docs/evta_isa_ext.md 8.14): EVTA_ALU_SLOTS=<wslots> for the II 1 slot loop (_alux2): counts the
  //#### slots (cycles) of the extended-loop instructions and the steps with a stale read (vta_alu_ref::hazard_slots); at exit
  void SlotCheck(const VTAAluInsn* op) {
    static const int w = getenv("EVTA_ALU_SLOTS") ? atoi(getenv("EVTA_ALU_SLOTS")) : -1;
    if (w < 0 || (op->use_imm && VTA_ALU_FULL_OP(*op) < 4 && !op->lut_en)) return;
    struct Count {
      long insns = 0, steps = 0, slots = 0, bad = 0;
      ~Count() { fprintf(stderr, "EVTA_ALU_SLOTS: %ld slot-loop instructions, %ld steps, %ld slots, %ld steps with a stale read (window %d slots)\n", insns, steps, slots, bad, w); }
    };
    static Count c;
    long ns = 0;
    const long h = vta_alu_ref::hazard_slots(*op, static_cast<VTAUop*>(uop_.BeginPtr(0)), w, &ns);
    if (h && !c.bad)
      fprintf(stderr, "EVTA_ALU_SLOTS: first at ALU op %d, %u x %u steps, %ld stale\n", VTA_ALU_FULL_OP(*op), op->iter_out, op->iter_in, h);
    c.insns++, c.steps += (long)op->iter_out * op->iter_in * (op->uop_end - op->uop_bgn), c.slots += ns, c.bad += h;
  }
  void RunALUExt(const VTAAluInsn* op) {
    HazardCheck(op);
    SlotCheck(op);
    prof_->alu_counter += op->iter_out * op->iter_in * (op->uop_end - op->uop_bgn);
    if (prof_->SkipExec()) return;
    static_assert(VTA_ACC_WIDTH == 32, "the reference model takes int32 acc entries");
    int32_t (*acc)[vta_alu_ref::kLanes] = reinterpret_cast<int32_t (*)[vta_alu_ref::kLanes]>(acc_.BeginPtr(0));
    std::vector<int8_t> outv((size_t)VTA_ACC_BUFF_DEPTH * vta_alu_ref::kLanes);
    int8_t (*out)[vta_alu_ref::kLanes] = reinterpret_cast<int8_t (*)[vta_alu_ref::kLanes]>(outv.data());
    //#### JO changed (2026-11-14): the out values into out_ (the STORE reads it), acc keeps the 32-bit result as the hardware
    //#### (was: with rq_en / lut_en the out value written into acc)
    //#### JO changed (2026-12-12): page 0 only (the ALU writes out there; out_ has two pages)
    memcpy(outv.data(), out_, outv.size());
    vta_alu_ref::run(*op, static_cast<VTAUop*>(uop_.BeginPtr(0)), acc, out, lut_);
    memcpy(out_, outv.data(), outv.size());
  }

  void RunALU(const VTAAluInsn* op) {
    if (VTA_ALU_FULL_OP(*op) > VTA_ALU_OPCODE_SHR || op->rq_en || op->lut_en) {
      RunALUExt(op);
      return;
    }
    HazardCheck(op);
    SlotCheck(op);
    if (op->use_imm) {
      RunALU_<true>(op);
    } else {
      RunALU_<false>(op);
    }
  }

  template<bool use_imm>
  void RunALU_(const VTAAluInsn* op) {
    switch (op->alu_opcode) {
      case VTA_ALU_OPCODE_ADD: {
        return RunALULoop<use_imm>(op, [](int32_t x, int32_t y) {
            return x + y;
          });
      }
      case VTA_ALU_OPCODE_MAX: {
        return RunALULoop<use_imm>(op, [](int32_t x, int32_t y) {
            return std::max(x, y);
          });
      }
      case VTA_ALU_OPCODE_MIN: {
        return RunALULoop<use_imm>(op, [](int32_t x, int32_t y) {
            return std::min(x, y);
          });
      }
      case VTA_ALU_OPCODE_SHR: {
        return RunALULoop<use_imm>(op, [](int32_t x, int32_t y) {
            if (y >= 0) {
              return x >> y;
            } else {
              return x << (-y);
            }
          });
      }
      default: {
        //LOG(FATAL) << "Unknown ALU code " << op->alu_opcode;
      }
    }
  }

  template<bool use_imm, typename F>
  void RunALULoop(const VTAAluInsn* op, F func) {
    prof_->alu_counter += op->iter_out * op->iter_in * (op->uop_end - op->uop_bgn);
    if (prof_->SkipExec()) return;
    for (int y = 0; y < op->iter_out; ++y) {
      for (int x = 0; x < op->iter_in; ++x) {
        for (int k = op->uop_bgn; k < op->uop_end; ++k) {
          // Read micro op
          VTAUop* uop_ptr = static_cast<VTAUop*>(uop_.BeginPtr(k));
          uint32_t dst_index = uop_ptr->dst_idx;
          uint32_t src_index = uop_ptr->src_idx;
          dst_index += y * op->dst_factor_out + x * op->dst_factor_in;
          src_index += y * op->src_factor_out + x * op->src_factor_in;
          BitPacker<VTA_ACC_WIDTH> dst(acc_.BeginPtr(dst_index));
          BitPacker<VTA_ACC_WIDTH> src(acc_.BeginPtr(src_index));
          for (int k = 0; k < VTA_BATCH * VTA_BLOCK_OUT; ++k) {
            if (use_imm) {
              dst.SetSigned(k, func(dst.GetSigned(k), op->imm));
            } else {
              dst.SetSigned(k, func(dst.GetSigned(k), src.GetSigned(k)));
            }
            out_[dst_index][k] = (int8_t)(dst.GetSigned(k) & 255);   //#### JO added (2026-11-14)
          }
        }
      }
    }
  }
  // the finish counter
  int finish_counter_{0};
  // Prof_
  Profiler* prof_;
  // The DRAM interface
  DRAM* dram_;
  TlppVerify* ptlpp;
  // The SRAM
  SRAM<VTA_INP_WIDTH, VTA_BATCH * VTA_BLOCK_IN, VTA_INP_BUFF_DEPTH> inp_;
  SRAM<VTA_INP_WIDTH, VTA_BATCH * VTA_BLOCK_IN, VTA_INP_BUFF_DEPTH> inp_hi_;   //#### JO added (2026-12-07): upper halves ("_k2")
  SRAM<VTA_WGT_WIDTH, VTA_BLOCK_IN * VTA_BLOCK_OUT, VTA_WGT_BUFF_DEPTH> wgt_;
  SRAM<VTA_ACC_WIDTH, VTA_BATCH * VTA_BLOCK_OUT, VTA_ACC_BUFF_DEPTH> acc_;
  SRAM<VTA_UOP_WIDTH, 1, VTA_UOP_BUFF_DEPTH> uop_;
  //#### JO added (2026-11-14): the out buffer (int8, at the acc entries): GEMM / ALU write it (the low 8 bits, or rq_* /
  //#### lut_en), STORE reads it; an acc LOAD does not touch it (as the hardware)
  static const int kOutLanes = VTA_BATCH * VTA_BLOCK_OUT;
  //#### JO changed (2026-12-12, "_opg"): two pages (GEMM out_page; the STORE reads entry + VTA_ACC_BUFF_DEPTH for page 1)
  int8_t out_[2 * VTA_ACC_BUFF_DEPTH][VTA_BATCH * VTA_BLOCK_OUT] = {};
};

  /* //yikwon
using tvm::runtime::TVMRetValue;
using tvm::runtime::TVMArgs;
  */
  /* //yikwon
TVM_REGISTER_GLOBAL("vta.simulator.profiler_clear")
.set_body([](TVMArgs args, TVMRetValue* rv) {
    Profiler::ThreadLocal()->Clear();
  });
TVM_REGISTER_GLOBAL("vta.simulator.profiler_status")
.set_body([](TVMArgs args, TVMRetValue* rv) {
    *rv = Profiler::ThreadLocal()->AsJSON();
  });
TVM_REGISTER_GLOBAL("vta.simulator.profiler_debug_mode")
.set_body([](TVMArgs args, TVMRetValue* rv) {
    Profiler::ThreadLocal()->debug_flag = args[0];
  });
  */
}  // namespace sim
}  // namespace vta

void* VTAMemAlloc(size_t size, int cached) {
  return vta::sim::DRAM::Global()->Alloc(size);
}

void VTAMemFree(void* buf) {
  vta::sim::DRAM::Global()->Free(buf);
}

vta_phy_addr_t VTAMemGetPhyAddr(void* buf) {
  return vta::sim::DRAM::Global()->GetPhyAddr(buf);
}

void VTAMemCopyFromHost(void* dst, const void* src, size_t size) {
  memcpy(dst, src, size);
}

void VTAMemCopyToHost(void* dst, const void* src, size_t size) {
  memcpy(dst, src, size);
}

void VTAFlushCache(void* vir_addr, vta_phy_addr_t phy_addr, int size) {
}

void VTAInvalidateCache(void* vir_addr, vta_phy_addr_t phy_addr, int size) {
}

VTADeviceHandle VTADeviceAlloc(int index) {
  return new vta::sim::Device(index);
}

void VTADeviceFree(VTADeviceHandle handle) {
  delete static_cast<vta::sim::Device*>(handle);
}

int VTADeviceRun(VTADeviceHandle handle,
                 vta_phy_addr_t insn_phy_addr,
                 uint32_t insn_count,
                 uint32_t wait_cycles) {
  return static_cast<vta::sim::Device*>(handle)->Run(
      insn_phy_addr, insn_count, wait_cycles);
}

void VTAProgram(const char* bitstream) {
}

//#### JO added (2026-11-27): VTASetWaitWork (Bundle/VTAInputInt8.h): the simulator runs synchronously, never waits: ignored
void VTASetWaitWork(int (*fn)(void *), void *arg) {
  (void)fn;
  (void)arg;
}
