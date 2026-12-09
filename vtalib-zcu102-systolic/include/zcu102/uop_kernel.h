#ifndef NPULIB_API_UOP_KERNEL_H_
#define NPULIB_API_UOP_KERNEL_H_


#include <vta/hw_spec.h>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vta {
//#### JO added (2026-12-02, docs/evta_fusion_gemm_design.md §10): the GEMM of the loaded bitstream is gemm_sa_mx (Makefile
//#### GEMM=p2c2: two pixels per DSP x two arrays; "_p2c2" in /tmp/evta_bitstream). EVTA_P2C2=0|1 overrides.
inline bool VTAHasPixelPair() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_P2C2");
    if (e && *e) {
      on = atoi(e) > 0;
    } else {
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_p2c2") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
    }
  }
  return on;
}

class UopKernel {
 public:
  /*! \brief Loop information. */
  struct LoopEntry {
    uint32_t extent;
    uint32_t dst_factor;
    uint32_t src_factor;
    uint32_t wgt_factor;
  };
  /*!
   * \brief Construct UopKernel with signature.
   * \param signature The pointer to signature.
   * \param nbytes Number of bytes.
   */
  UopKernel(const char* signature, int nbytes)
      : signature_(signature, signature + nbytes) {
  }
  /*!
   * \brief Verify if the signature is correct.
   * \param signature Signature ptr.
   * \param nbytes Number of bytes.
   */
  bool MatchSignature(void* signature, int nbytes) const {
    if (static_cast<size_t>(nbytes) != signature_.size()) return false;
    return memcmp(signature, signature_.data(), nbytes) == 0;
  }
  /*! \return Whether the kernel is cached in SRAM. */
  bool cached() const {
    return sram_begin_ != sram_end_;
  }
  /*! \return The length of the micro op sequence. */
  size_t size() const {
    return seq_.size();
  }
  /*! \return The micro-op data. */
  const VTAUop* data() const {
    return seq_.data();
  }
  /*! \return The loop structure. */
  const std::vector<LoopEntry>& loop() const {
    return loop_;
  }
  /*!
   * \brief Declare loop start.
   * \param extent The loop extent.
   * \param dst_factor Loop factor of accum index.
   * \param src_factor Loop factor of input index
   * \param wgt_factor Loop factor of weight index.
   */
  void PushLoopBegin(uint32_t extent,
                     uint32_t dst_factor,
                     uint32_t src_factor,
                     uint32_t wgt_factor) {
    LoopEntry le;
    le.extent = extent;
    le.dst_factor = dst_factor;
    le.src_factor = src_factor;
    le.wgt_factor = wgt_factor;
    CHECK_EQ(seq_.size(), 0U);
    CHECK_LT(loop_.size(), 2U);
    loop_.push_back(le);
    ++loop_ptr_;
  }
  /*!
   * \brief Declare loop end.
   */
  void PushLoopEnd() {
    --loop_ptr_;
  }
  /*!
   * \brief Push micro op into kernel.
   * \param mode Set to GEMM mode if set to 0, ALU mode is set to 1.
   * \param reset_out Resets the accum to 0.
   * \param dst_index The accum memory index.
   * \param src_index The input memory (gemm) / accum memory (alu) index.
   * \param wgt_index The weight memory index.
   * \param opcode The ALU opcode.
   * \param use_imm Use immediate in ALU mode if set to true.
   * \param imm_val Immediate value in ALU mode.
   */
  void Push(uint32_t mode,
            uint32_t reset_out,
            uint32_t dst_index,
            uint32_t src_index,
            uint32_t wgt_index,
            uint32_t opcode,
            uint32_t use_imm,
            int32_t imm_val) {
    // The loop nest structure
    VerifyDep(dst_index);
    VTAUop op;
    //#### JO added (2026-12-02): the unused bits zeroed (bit 62 = pixel pair on GEMM=p2c2 bitstreams, 63 = dw emit; they were
    //#### whatever the stack held)
    memset(&op, 0, sizeof op);
    op.dst_idx = dst_index;
    op.src_idx = src_index;
    op.wgt_idx = wgt_index;
    seq_.push_back(op);
    // Ensure that mode is consistent if set
    if (mode_ == 0xFFFFFFFF) {
      mode_ = mode;
    } else {
      CHECK(mode_ == mode);
    }
    // Set reset_out field if unset
    if (reset_out_ == 0xFFFFFFFF) {
      reset_out_ = reset_out;
    } else {
      CHECK(reset_out_ == reset_out);
    }
    // Check kernel op and imm/imm_val in ALU mode
    if (mode == 1) {
      if (opcode_ == 0xFFFFFFFF) {
        opcode_ = opcode;
        use_imm_ = use_imm;
        imm_val_ = imm_val;
      } else {
        CHECK(opcode_ == opcode);
        CHECK(use_imm_ == use_imm);
        CHECK(imm_val_ == imm_val);
      }
    }
  }
  //#### JO added (2026-11-24, docs/evta_dw_unit.md 3): a step of a depthwise window GEMM (dw_win): uop bit VTA_UOP_DW_EMIT =
  //#### emit; no VerifyDep (the window-filling steps do not write acc)
  void PushDw(uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, bool emit) {
    VTAUop op;
    memset(&op, 0, sizeof op);
    op.dst_idx = dst_index;
    op.src_idx = src_index;
    op.wgt_idx = wgt_index;
    if (emit) {
      uint64_t b;
      memcpy(&b, &op, sizeof b);
      b |= 1ull << VTA_UOP_DW_EMIT;
      memcpy(&op, &b, sizeof b);
    }
    seq_.push_back(op);
    if (mode_ == 0xFFFFFFFF) mode_ = 0; else CHECK(mode_ == 0);
    if (reset_out_ == 0xFFFFFFFF) reset_out_ = 0; else CHECK(reset_out_ == 0);
    dw_ = true;
  }
  bool dw_{false};
  //#### JO added (2026-12-09, 32-channel depthwise, docs/evta_gemm_32x32.md §6): a depthwise window step of two channel blocks
  //#### (bitstreams "_o2" with "_dw"): uop bit VTA_UOP_O2, wgt2; acc[dst] from the window of the lower inp half x wgt,
  //#### acc[dst | VTA_ACC_HALF] from the upper half x wgt2
  void PushDwO2(uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, bool emit) {
    PushDw(dst_index, src_index, wgt_index, emit);
    uint64_t b;
    memcpy(&b, &seq_.back(), sizeof b);
    const uint64_t m = (uint64_t)((1u << VTA_LOG_WGT_BUFF_DEPTH) - 1) << VTA_UOP_WGT2_0;
    b = (b & ~m) | (1ull << VTA_UOP_O2) | ((uint64_t)wgt2_index << VTA_UOP_WGT2_0 & m);
    memcpy(&seq_.back(), &b, sizeof b);
  }
  //#### JO added (2026-12-09, docs/evta_gemm_32x32.md §7): a reset (reset_out 1) or bias reset (2) step of both acc halves (bitstreams
  //#### "_o2"): uop bit VTA_UOP_O2; gemm_sa writes acc[dst] and acc[dst | VTA_ACC_HALF], a bias reset from src in each half
  void PushResetO2(uint32_t reset_out, uint32_t dst_index, uint32_t src_index) {
    Push(0, reset_out, dst_index, src_index, 0, 0, 0, 0);
    uint64_t b;
    memcpy(&b, &seq_.back(), sizeof b);
    b |= 1ull << VTA_UOP_O2;
    memcpy(&seq_.back(), &b, sizeof b);
  }
  //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): a paired step of a 32 x 16 GEMM (bitstreams "_k2"): uop bit VTA_UOP_K2,
  //#### wgt2 in bits VTA_UOP_WGT2_0.. (the instruction's wgt offsets apply to both)
  void PushK2(uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index) {
    Push(0, 0, dst_index, src_index, wgt_index, 0, 0, 0);
    uint64_t b;
    memcpy(&b, &seq_.back(), sizeof b);
    const uint64_t m = (uint64_t)((1u << VTA_LOG_WGT_BUFF_DEPTH) - 1) << VTA_UOP_WGT2_0;
    b = (b & ~m) | (1ull << VTA_UOP_K2) | ((uint64_t)wgt2_index << VTA_UOP_WGT2_0 & m);
    memcpy(&seq_.back(), &b, sizeof b);
  }
  //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): an output-pair step of a 32 x 32 GEMM (bitstreams "_o2"): uop bit
  //#### VTA_UOP_O2, with the input pair (kp, wgt2) when kp
  void PushO2(uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, bool kp) {
    if (kp) PushK2(dst_index, src_index, wgt_index, wgt2_index);
    else Push(0, 0, dst_index, src_index, wgt_index, 0, 0, 0);
    uint64_t b;
    memcpy(&b, &seq_.back(), sizeof b);
    b |= 1ull << VTA_UOP_O2;
    memcpy(&seq_.back(), &b, sizeof b);
  }
  //#### JO added (2026-12-02, docs/evta_fusion_gemm_design.md §10): on a GEMM=p2c2 bitstream (VTAHasPixelPair) a GEMM kernel's uop
  //#### followed by the next pixel (dst + 1, src + 1 or any src for a plain reset, the same wgt) becomes one uop with bit
  //#### VTA_UOP_PAIR and the second is dropped: gemm_sa_mx computes both pixels in one step. Once per kernel, before its
  //#### uops go to the uop SRAM.
  bool paired_{false};
  void PairPixels() {
    if (paired_) return;
    paired_ = true;
    if (mode_ != 0 || dw_ || seq_.size() < 2) return;
    std::vector<VTAUop> out;
    for (size_t i = 0; i < seq_.size(); i++) {
      const VTAUop &a = seq_[i];
      if (i + 1 < seq_.size()) {
        const VTAUop &b = seq_[i + 1];
        if (b.dst_idx == a.dst_idx + 1 && b.wgt_idx == a.wgt_idx && (reset_out_ == 1 || b.src_idx == a.src_idx + 1)) {
          VTAUop p = a;
          uint64_t w;
          memcpy(&w, &p, sizeof w);
          w |= 1ull << VTA_UOP_PAIR;
          memcpy(&p, &w, sizeof w);
          out.push_back(p);
          i++;
          continue;
        }
      }
      out.push_back(a);
    }
    seq_.swap(out);
  }
  /*! \brief Dump kernel micro ops to stdout. */
  void Dump() {
    uint32_t size = seq_.size();
    printf("There are %u uops\n", size);
    for (uint32_t i = 0; i < size; ++i) {
      printf("[%04u]\t acc=%u, inp=%u, wgt=%u\n",
             i,
             seq_[i].dst_idx,
             seq_[i].src_idx,
             seq_[i].wgt_idx);
    }
    printf("\n");
  }

 public:
  // The kernel's mode, opcode, immediate setting and value
  uint32_t mode_{0xFFFFFFFF};  // UOP type: 0xFFFFFFFF - unset, 0 - GEMM, 1 - ALU
  uint32_t opcode_{0xFFFFFFFF};
  uint32_t reset_out_{0xFFFFFFFF};
  bool use_imm_{false};
  int16_t imm_val_{0};

 private:
  // Verify that we don't write to the same acc_mem index two cycles in a row
  void VerifyDep(uint32_t dst_index) {
    size_t step = std::min(static_cast<size_t>(2U), seq_.size());
    for (size_t i = seq_.size() - step; i < seq_.size(); ++i) {
      CHECK(seq_[i].dst_idx != dst_index);
    }
  }
  // The uop buffer
  template<int, bool, bool>
  friend class UopQueue;
  friend class CommandQueue;
  // SRAM location if begin != end
  uint32_t sram_begin_{0};
  uint32_t sram_end_{0};
  // The signature used for verification
  std::vector<char> signature_;
  // Internal sequence
  std::vector<VTAUop> seq_;
  // The loop nest structure specific to ALU instructions
  std::vector<LoopEntry> loop_;
  // The loop pointer
  size_t loop_ptr_{0};
};

// Internal kernel structure
class UopKernelMap {
 public:
  // Simple hash map
  UopKernel** Get(void* signature,
                  int nbytes) {
    //printf("kmap_size=%d",kmap_.size() );
    uint32_t key = 0;
    CHECK(nbytes == 0 || nbytes == sizeof(int));
    if (nbytes == sizeof(int)) {
      memcpy(&key, signature, sizeof(int));
      key = key + 1;
    }
    CHECK_LT(key, 100);
    if (kmap_.size() <= key) {
      kmap_.resize(key + 1, nullptr);
    }
    //printf("UK get - key:%d, sig = %p, n=%d ... kmapsize=%d \n ", key, signature,nbytes,kmap_.size());
   // for(int i=0;i<km)
    return &(kmap_[key]);
  }

 private:
  std::vector<UopKernel*> kmap_;
};


}

#endif
