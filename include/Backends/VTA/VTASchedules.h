/*****************************************************************************
 *
 * Copyright Next-Generation System Software Research Group, All rights
 *reserved. Future Computing Research Division, Artificial Intelligence Reserch
 *Laboratory Electronics and Telecommunications Research Institute (ETRI)
 *
 * THESE DOCUMENTS CONTAIN CONFIDENTIAL INFORMATION AND KNOWLEDGE
 * WHICH IS THE PROPERTY OF ETRI. NO PART OF THIS PUBLICATION IS
 * TO BE USED FOR ANY OTHER PURPOSE, AND THESE ARE NOT TO BE
 * REPRODUCED, COPIED, DISCLOSED, TRANSMITTED, STORED IN A RETRIEVAL
 * SYSTEM OR TRANSLATED INTO ANY OTHER HUMAN OR COMPUTER LANGUAGE,
 * IN ANY FORM, BY ANY MEANS, IN WHOLE OR IN PART, WITHOUT THE
 * COMPLETE PRIOR WRITTEN PERMISSION OF ETRI.
 *
 * LICENSE file : LICENSE_ETRI located in the top directory
 *
 *****************************************************************************/
struct ConvolutionTuneElement {
  unsigned_t inputN_;
  unsigned_t inputH_;
  unsigned_t inputW_;
  unsigned_t inputC_;
  unsigned_t filterN_;
  unsigned_t filterH_;
  unsigned_t filterW_;
  unsigned_t filterC_;
  unsigned_t stride_;
  unsigned_t pad_;
  unsigned_t nVirtualThread_;
  unsigned_t tileHSize_;
  unsigned_t tileWSize_;

  bool isMatch(unsigned_t inputN, unsigned_t inputH, unsigned_t inputW,
               unsigned_t inputC, unsigned_t filterN, unsigned_t filterH,
               unsigned_t filterW, unsigned_t filterC, unsigned_t stride,
               unsigned_t pad) {
    if (inputN_ == inputN && inputH_ == inputH && inputW_ == inputW &&
        inputC_ == inputC && filterN_ == filterN && filterH_ == filterH &&
        filterW_ == filterW && filterC_ == filterC && stride_ == stride &&
        pad_ == pad)
      return true;
    return false;
  }
};

struct ConvolutionTune {
  std::vector<ConvolutionTuneElement> ConvolutionTune_;
};

struct ConvolutionTune convTune;
convTune.ConvolutionTune_.clear();

// inputN, inputH, inputW, inputC, filterN, filterH, filterW, filterC, stride,
// pad, nVirtualThread, tileHSize, tileWSize
//#### JO added (2026-10-29): the image conv0 (3 channels zero-filled to 16, generateFirstBNNVTAConvolutionCall);
//#### its default 1, 8, 8 took 12.81 ms on the board (380 MHz), 2, 8, 16 takes 9.48 ms (same output).
//#### Input tile 21 x 37 = 777 entries fits one half of the inp SRAM (1024) of the multi-EVTA buffers too;
//#### 14 x 14 (9.30 ms) needs 33 x 33 = 1089, and tiles that do not divide 112 changed the result (16 x 11).
convTune.ConvolutionTune_.push_back({1, 224, 224, 16, 64, 7, 7, 16, 2, 3, 2, 8,
                                     16});
//#### JO added (2026-11-02): the same conv0 over its packed input (VTASave.cpp -vta-conv0-pack: 4 x 1 / stride 1 over
//#### 115 x 112 x 48): input tile 19 x 16 x 3 blocks = 912 entries (half of the multi-EVTA inp SRAM is 1024)
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 16, 16
//#### JO changed (2026-12-11, docs/resnet50_optimization.md §5.10): 1, 28, 28 (was 1, 8, 28): with vtalib-systolic's conv + pool
//#### K2 / O2 pairs (EVTA_POOL_PAIR) on 2b _rqa, Resnet50Tv 15.95 -> 15.83, Resnet18 6.57 -> 6.49 ms (EVTA_SCHED); one input
//#### block's tile 32 x 29 = 928 entries (getConv0Pack). The multi4 bundles keep 1, 8, 28 (vtaSchedMulti list below)
//convTune.ConvolutionTune_.push_back({1, 115, 112, 48, 64, 4, 1, 48, 1, 0, 1, 8, 28});
//#### JO changed (2026-12-26, sched_search.py on the default _tcf_cr_fr bitstream, docs/savta_performance_analysis.md §6): 2, 28, 28
//#### (was 1, 28, 28): Resnet50Tv 9.75 -> 9.69 ms. Needs the vtalib-systolic of 2026-12-26 or later and a bitstream with the pool
//#### in the STORE ("_sp"): convolution_wo_tr_pool counted the pooled area in acc (1,038 entries per thread, 1,024 there), so an
//#### older vtalib or a bitstream without "_sp" runs the conv and the max pool apart (same bytes, Resnet50Tv 11.12 ms)
//convTune.ConvolutionTune_.push_back({1, 115, 112, 48, 64, 4, 1, 48, 1, 0, 1, 28, 28});
convTune.ConvolutionTune_.push_back({1, 115, 112, 48, 64, 4, 1, 48, 1, 0, 2, 28, 28});
//#### JO added (2026-12-15, -vta-conv0-rows=4, docs/resnet50_optimization.md §5.29): the same conv0 with 4 image rows per packed
//#### row: 3 x 1 (taps 0 and 2) over 114 x 112 x 96; one input block's tile 31 x 29 = 899 entries
convTune.ConvolutionTune_.push_back({1, 114, 112, 96, 64, 3, 1, 96, 1, 0, 1, 28, 28});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 8, 56
convTune.ConvolutionTune_.push_back({1, 56, 56, 64, 64, 3, 3, 64, 1, 1, 2, 28, 28});
convTune.ConvolutionTune_.push_back({1, 56, 56, 64, 128, 1, 1, 64, 2, 0, 2, 7,
                                     28});
//#### JO changed (2026-11-22, sched_search.py): was 2, 8, 28
convTune.ConvolutionTune_.push_back({1, 56, 56, 64, 128, 3, 3, 64, 2, 1, 2, 7, 28});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 14, 28
//#### JO changed (2026-12-26, sched_search.py on the default _tcf_cr_fr bitstream + a check of each pick in the chained run, docs/savta_performance_analysis.md): was 2, 28, 28
//convTune.ConvolutionTune_.push_back({1, 28, 28, 128, 128, 3, 3, 128, 1, 1, 2, 28, 28});
convTune.ConvolutionTune_.push_back({1, 28, 28, 128, 128, 3, 3, 128, 1, 1, 2, 7, 14});
convTune.ConvolutionTune_.push_back({1, 28, 28, 128, 256, 1, 1, 128, 2, 0, 2, 7,
                                     14});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 14, 14
convTune.ConvolutionTune_.push_back({1, 28, 28, 128, 256, 3, 3, 128, 2, 1, 2, 7, 14});
//#### JO changed (2026-12-26, sched_search.py on the default _tcf_cr_fr bitstream + a check of each pick in the chained run, docs/savta_performance_analysis.md): was 2, 14, 14
//convTune.ConvolutionTune_.push_back({1, 14, 14, 256, 256, 3, 3, 256, 1, 1, 2,
//                                     14, 14});
convTune.ConvolutionTune_.push_back({1, 14, 14, 256, 256, 3, 3, 256, 1, 1, 2, 7, 14});
convTune.ConvolutionTune_.push_back({1, 14, 14, 256, 512, 3, 3, 256, 2, 0, 2, 7,
                                     7});
convTune.ConvolutionTune_.push_back({1, 14, 14, 256, 512, 1, 1, 256, 2, 0, 2, 7,
                                     7});
convTune.ConvolutionTune_.push_back({1, 14, 14, 256, 512, 3, 3, 256, 2, 1, 2, 7,
                                     7});
convTune.ConvolutionTune_.push_back({1, 7, 7, 512, 512, 3, 3, 512, 1, 1, 2, 7,
                                     7});
//#### JO changed (2026-11-22): searched again after EVTA_CONV_BURST / EVTA_LOAD_AHEAD / minimum tile 1 (vtabundles_xcmpl/sched_search.py:
//#### every shape one candidate per run, per-statement time of _systimed, docs/evta_sched_search.md), "was" on each changed line;
//#### layer dumps byte-identical, OMP 1 on _alux3: MobileNetV2 15.35 -> 14.42, Resnet50 65.46 -> 64.11 ms, Resnet18 / VGG16 unchanged
//#### JO added (2026-11-05): Resnet50 and VGG16 (CIFAR-10) shapes, measured on the board (systolic _rq bitstream, single EVTA):
//#### the bundle schedule replaced at run time (vtalib-zcu102-systolic EVTA_SCHED) by candidates nVirtualThread 1 / 2 x output
//#### tiles that divide the output, per-conv time from _sysprof, fastest kept; layer dumps byte-identical to the default
//#### schedule (1, 14, 14). Resnet50 EVTA 115.3 -> 78.1 ms, VGG16 15.2 -> 13.3 ms (docs/evta_runtime_compare.md 7.19).
//#### Outputs smaller than 7 x 7 (VGG16 4 x 4 / 2 x 2, last three entries, 2026-11-05): nVirtualThread 2 was wrong there until
//#### the vtalib fix of the dummy-padded tiles (vtalib 020d041); with it and the systolic vtalib's minimum tile 1 (EVTA_MIN_TILE)
//#### VGG16 EVTA 13.3 -> 7.0 ms, dumps identical.
convTune.ConvolutionTune_.push_back({1, 56, 56, 64, 64, 1, 1, 64, 1, 0, 2, 8, 56});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 8, 56
//#### JO changed (2026-12-26, sched_search.py on the default _tcf_cr_fr bitstream + a check of each pick in the chained run, docs/savta_performance_analysis.md): was 2, 4, 28 (picked by the whole image time: a run of at most about 600 instructions is read by fetch at once, so the next run (the downsample conv) starts its LOADs under this one; 2, 1, 56, the fastest conv alone, is 0.39 ms slower in the chained run)
//convTune.ConvolutionTune_.push_back({1, 56, 56, 64, 256, 1, 1, 64, 1, 0, 2, 4, 28});
convTune.ConvolutionTune_.push_back({1, 56, 56, 64, 256, 1, 1, 64, 1, 0, 2, 7, 28});
//#### JO changed (2026-12-26, sched_search.py on the default _tcf_cr_fr bitstream + a check of each pick in the chained run, docs/savta_performance_analysis.md): was 2, 8, 56
//convTune.ConvolutionTune_.push_back({1, 56, 56, 256, 64, 1, 1, 256, 1, 0, 2, 8, 56});
convTune.ConvolutionTune_.push_back({1, 56, 56, 256, 64, 1, 1, 256, 1, 0, 2, 28, 28});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 8, 56
//#### JO changed (2026-12-26, sched_search.py on the default _tcf_cr_fr bitstream + a check of each pick in the chained run, docs/savta_performance_analysis.md): was 2, 14, 14
//convTune.ConvolutionTune_.push_back({1, 56, 56, 256, 128, 1, 1, 256, 1, 0, 2, 14, 14});
convTune.ConvolutionTune_.push_back({1, 56, 56, 256, 128, 1, 1, 256, 1, 0, 2, 28, 14});
convTune.ConvolutionTune_.push_back({1, 56, 56, 128, 128, 3, 3, 128, 2, 1, 2, 7, 28});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 7, 28
convTune.ConvolutionTune_.push_back({1, 28, 28, 128, 512, 1, 1, 128, 1, 0, 2, 2, 28});
//#### JO changed (2026-11-22, sched_search.py): was 2, 7, 28
convTune.ConvolutionTune_.push_back({1, 56, 56, 256, 512, 1, 1, 256, 2, 0, 2, 2, 28});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 7, 28
//#### JO changed (2026-12-26, sched_search.py on the default _tcf_cr_fr bitstream + a check of each pick in the chained run, docs/savta_performance_analysis.md): was 2, 28, 7
//convTune.ConvolutionTune_.push_back({1, 28, 28, 512, 128, 1, 1, 512, 1, 0, 2, 28, 7});
convTune.ConvolutionTune_.push_back({1, 28, 28, 512, 128, 1, 1, 512, 1, 0, 2, 28, 14});
//#### JO changed (2026-11-22, sched_search.py): was 2, 7, 28
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 14, 28
convTune.ConvolutionTune_.push_back({1, 28, 28, 512, 256, 1, 1, 512, 1, 0, 2, 14, 7});
convTune.ConvolutionTune_.push_back({1, 28, 28, 256, 256, 3, 3, 256, 2, 1, 2, 7, 14});
//#### JO changed (2026-11-22, sched_search.py): was 2, 7, 14
convTune.ConvolutionTune_.push_back({1, 14, 14, 256, 1024, 1, 1, 256, 1, 0, 2, 14, 14});
convTune.ConvolutionTune_.push_back({1, 28, 28, 512, 1024, 1, 1, 512, 2, 0, 2, 7, 14});
//#### JO changed (2026-11-22, sched_search.py): was 2, 7, 14
convTune.ConvolutionTune_.push_back({1, 14, 14, 1024, 256, 1, 1, 1024, 1, 0, 2, 14, 14});
//#### JO changed (2026-11-22, sched_search.py): was 2, 7, 14
convTune.ConvolutionTune_.push_back({1, 14, 14, 1024, 512, 1, 1, 1024, 1, 0, 2, 14, 14});
convTune.ConvolutionTune_.push_back({1, 14, 14, 512, 512, 3, 3, 512, 2, 1, 2, 7, 7});
convTune.ConvolutionTune_.push_back({1, 7, 7, 512, 2048, 1, 1, 512, 1, 0, 2, 7, 7});
//#### JO changed (2026-12-26, sched_search.py on the default _tcf_cr_fr bitstream + a check of each pick in the chained run, docs/savta_performance_analysis.md): was 2, 7, 7
//convTune.ConvolutionTune_.push_back({1, 14, 14, 1024, 2048, 1, 1, 1024, 2, 0, 2, 7, 7});
convTune.ConvolutionTune_.push_back({1, 14, 14, 1024, 2048, 1, 1, 1024, 2, 0, 1, 7, 7});
convTune.ConvolutionTune_.push_back({1, 7, 7, 2048, 512, 1, 1, 2048, 1, 0, 2, 7, 7});
//#### JO changed (2026-11-22, sched_search.py): was 2, 16, 32
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 1, 16, 32
convTune.ConvolutionTune_.push_back({1, 34, 32, 16, 64, 3, 1, 16, 1, 0, 1, 16, 8});
convTune.ConvolutionTune_.push_back({1, 32, 32, 64, 64, 3, 3, 64, 1, 1, 2, 8, 32});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 16, 16
convTune.ConvolutionTune_.push_back({1, 16, 16, 64, 128, 3, 3, 64, 1, 1, 2, 4, 16});
//#### JO changed (2026-11-22, sched_search.py): was 2, 16, 16
convTune.ConvolutionTune_.push_back({1, 16, 16, 128, 128, 3, 3, 128, 1, 1, 2, 8, 16});
convTune.ConvolutionTune_.push_back({1, 8, 8, 128, 256, 3, 3, 128, 1, 1, 2, 8, 8});
convTune.ConvolutionTune_.push_back({1, 8, 8, 256, 256, 3, 3, 256, 1, 1, 2, 8, 8});
convTune.ConvolutionTune_.push_back({1, 4, 4, 256, 512, 3, 3, 256, 1, 1, 2, 4, 4});
convTune.ConvolutionTune_.push_back({1, 4, 4, 512, 512, 3, 3, 512, 1, 1, 2, 4, 4});
convTune.ConvolutionTune_.push_back({1, 2, 2, 512, 512, 3, 3, 512, 1, 1, 2, 2, 2});
//#### JO added (2026-11-07): MobileNetV2 (TFLite QAT) shapes, found as the Resnet50 ones above (EVTA_SCHED candidates, per-conv
//#### time of _systimed; nVirtualThread 2 only with an even number of output channel blocks, an odd one does not run);
//#### layer dumps byte-identical to the default schedule; EVTA convs 20.0 -> 13.4 ms (docs/evta_runtime_compare.md 7.20).
//#### The first is conv0 over its packed input (3x3 / 2 as 2 x 1 / 1 over 113 x 112 x 32; input tile 17 x 28 x 2 = 952).
//#### (2026-11-22: sched_search.py found 1, 16, 112 0.02 ms faster, not taken: its input tile 17 x 112 is more than the 1024
//#### entries VTASave getConv0Pack allows, the bundle would fall back to the zero-filled conv0)
convTune.ConvolutionTune_.push_back({1, 113, 112, 32, 32, 2, 1, 32, 1, 0, 2, 16, 28});
//#### JO added (2026-12-15, -vta-conv0-rows=3): the same conv0 with 3 image rows per packed row: 1 x 1 over 112 x 112 x 32
convTune.ConvolutionTune_.push_back({1, 112, 112, 32, 32, 1, 1, 32, 1, 0, 2, 16, 28});
//#### JO added (2026-11-09): DeiT-tiny patch embedding (16x16 / 16 over 224 x 224 x 3) over its packed input: 1x1 over
//#### 14 x 14 x 768 -> 192; input tile 7 x 2 x 48 = 672 entries (the HLS GEMM pads it to 7 x 7: 2352, single-EVTA inp SRAM)
// convTune.ConvolutionTune_.push_back({1, 14, 14, 768, 192, 1, 1, 768, 1, 0, 1, 7, 2});
//#### JO changed (2026-11-10): 2 threads, 7 x 14 (EVTA_SCHED on the systolic _rq bitstream: 4.75 -> ~1 ms less; the 1x1 conv
//#### LOADs its input one channel block at a time, 7 x 14 entries, VTASave getConv0Pack checks a block for KH2 = 1);
//#### the linear layers (MatMul as a 1x1 conv over the 198 rows as 18 x 11, VTA.cpp matMulToConv) and the attention
//#### matmuls (VTASave matmul_evta_n / _qk: h x w over K channels -> N filters, N padded to an even number of blocks with
//#### 2 threads by vtalib matmulSched): 1, 14, 14 -> these (EVTA_SCHED, conv dumps identical), EVTA 55.8 -> ~38 ms (docs/evta_runtime_compare.md 7.28)
convTune.ConvolutionTune_.push_back({1, 14, 14, 768, 192, 1, 1, 768, 1, 0, 2, 7, 14});
convTune.ConvolutionTune_.push_back({1, 18, 11, 192, 192, 1, 1, 192, 1, 0, 2, 9, 11});
convTune.ConvolutionTune_.push_back({1, 18, 11, 192, 768, 1, 1, 192, 1, 0, 2, 9, 11});
convTune.ConvolutionTune_.push_back({1, 18, 11, 768, 192, 1, 1, 768, 1, 0, 2, 9, 11});
convTune.ConvolutionTune_.push_back({1, 18, 11, 208, 64, 1, 1, 208, 1, 0, 2, 18, 11});
//#### Q K^T (64 -> 208, 13 blocks, padded to 14 for 2 threads): 2, 18, 11 took 0.77 ms per call, 2, 9, 11 0.44 -> ~0.36 ms
convTune.ConvolutionTune_.push_back({1, 18, 11, 64, 208, 1, 1, 64, 1, 0, 2, 9, 11});
//#### JO changed (2026-11-22, sched_search.py): was 1, 16, 56
// convTune.ConvolutionTune_.push_back({1, 112, 112, 32, 16, 1, 1, 32, 1, 0, 1, 14, 112});
//#### JO changed (2026-11-24, sched_search.py with 4 copies at once on multi4, docs/evta_sched_search.md 5): was 1, 14, 112
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 1, 16, 112
convTune.ConvolutionTune_.push_back({1, 112, 112, 32, 16, 1, 1, 32, 1, 0, 1, 56, 28});
//#### JO changed (2026-11-22, sched_search.py): was 2, 16, 28
// convTune.ConvolutionTune_.push_back({1, 112, 112, 16, 96, 1, 1, 16, 1, 0, 2, 8, 112});
//#### JO changed (2026-11-24, sched_search.py with 4 copies at once on multi4, docs/evta_sched_search.md 5): was 2, 8, 112
convTune.ConvolutionTune_.push_back({1, 112, 112, 16, 96, 1, 1, 16, 1, 0, 2, 2, 112});
//#### JO changed (2026-11-22, sched_search.py): was 2, 8, 56
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 14, 56
convTune.ConvolutionTune_.push_back({1, 56, 56, 96, 32, 1, 1, 96, 1, 0, 2, 56, 14});
//#### JO changed (2026-11-22, sched_search.py): was 1, 8, 56
convTune.ConvolutionTune_.push_back({1, 56, 56, 32, 144, 1, 1, 32, 1, 0, 1, 4, 56});
//#### JO changed (2026-11-22, sched_search.py): was 2, 8, 56
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 14, 56
convTune.ConvolutionTune_.push_back({1, 56, 56, 144, 32, 1, 1, 144, 1, 0, 2, 56, 14});
//#### JO changed (2026-11-22, sched_search.py): was 2, 14, 28
convTune.ConvolutionTune_.push_back({1, 28, 28, 144, 32, 1, 1, 144, 1, 0, 2, 28, 28});
//#### JO changed (2026-11-22, sched_search.py): was 2, 7, 28
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 14, 28
convTune.ConvolutionTune_.push_back({1, 28, 28, 32, 192, 1, 1, 32, 1, 0, 2, 4, 28});
//#### JO changed (2026-11-22, sched_search.py): was 2, 14, 28
convTune.ConvolutionTune_.push_back({1, 28, 28, 192, 32, 1, 1, 192, 1, 0, 2, 28, 28});
convTune.ConvolutionTune_.push_back({1, 14, 14, 192, 64, 1, 1, 192, 1, 0, 2, 14, 14});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 14, 14
convTune.ConvolutionTune_.push_back({1, 14, 14, 64, 384, 1, 1, 64, 1, 0, 2, 7, 7});
convTune.ConvolutionTune_.push_back({1, 14, 14, 384, 64, 1, 1, 384, 1, 0, 2, 14, 14});
convTune.ConvolutionTune_.push_back({1, 14, 14, 384, 96, 1, 1, 384, 1, 0, 2, 14, 14});
//#### JO changed (2026-11-22, sched_search.py): was 2, 7, 14
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 14, 14
convTune.ConvolutionTune_.push_back({1, 14, 14, 96, 576, 1, 1, 96, 1, 0, 2, 7, 7});
convTune.ConvolutionTune_.push_back({1, 14, 14, 576, 96, 1, 1, 576, 1, 0, 2, 14, 14});
convTune.ConvolutionTune_.push_back({1, 7, 7, 576, 160, 1, 1, 576, 1, 0, 2, 7, 7});
convTune.ConvolutionTune_.push_back({1, 7, 7, 160, 960, 1, 1, 160, 1, 0, 2, 7, 7});
convTune.ConvolutionTune_.push_back({1, 7, 7, 960, 160, 1, 1, 960, 1, 0, 2, 7, 7});
convTune.ConvolutionTune_.push_back({1, 7, 7, 960, 320, 1, 1, 960, 1, 0, 2, 7, 7});
convTune.ConvolutionTune_.push_back({1, 7, 7, 320, 1280, 1, 1, 320, 1, 0, 2, 7, 7});
//#### JO added (2026-11-08): MobileNetV2's depthwise convs on the EVTA (dw_convolution_evta, -vta-evta-depthwise): filterN 0,
//#### found with EVTA_SCHED (key KN 0; nVirtualThread 2 only with an even number of 16-channel blocks); dumps identical to
//#### the default 1, 8, 8; depthwise 19.6 -> 8.4 ms (docs/evta_runtime_compare.md 7.21)
// convTune.ConvolutionTune_.push_back({1, 112, 112, 32, 0, 3, 3, 32, 1, 1, 2, 14, 56});
//#### JO changed (2026-11-24, sched_search.py with 4 copies at once on multi4, docs/evta_sched_search.md 5): was 2, 14, 56
convTune.ConvolutionTune_.push_back({1, 112, 112, 32, 0, 3, 3, 32, 1, 1, 2, 4, 112});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 4, 56
convTune.ConvolutionTune_.push_back({1, 112, 112, 96, 0, 3, 3, 96, 2, 0, 2, 2, 28});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 1, 28, 56
convTune.ConvolutionTune_.push_back({1, 56, 56, 144, 0, 3, 3, 144, 1, 1, 1, 4, 28});
convTune.ConvolutionTune_.push_back({1, 56, 56, 144, 0, 3, 3, 144, 2, 0, 1, 14, 28});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 28, 28
convTune.ConvolutionTune_.push_back({1, 28, 28, 192, 0, 3, 3, 192, 1, 1, 2, 7, 14});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 14, 14
convTune.ConvolutionTune_.push_back({1, 28, 28, 192, 0, 3, 3, 192, 2, 0, 2, 2, 14});
convTune.ConvolutionTune_.push_back({1, 14, 14, 384, 0, 3, 3, 384, 1, 1, 2, 14, 14});
convTune.ConvolutionTune_.push_back({1, 14, 14, 576, 0, 3, 3, 576, 1, 1, 2, 14, 14});
//#### JO changed (2026-12-06, sched_search.py on the 2-clock B bitstream, docs/evta_gemm_2clk.md 10.4): was 2, 7, 7
convTune.ConvolutionTune_.push_back({1, 14, 14, 576, 0, 3, 3, 576, 2, 0, 1, 7, 7});
convTune.ConvolutionTune_.push_back({1, 7, 7, 960, 0, 3, 3, 960, 1, 1, 2, 7, 7});

//#### JO added (2026-12-09): the multi-EVTA bundles (model-compiler -vta-sched-multi, gen_multi4_bundles.sh): these entries
//#### come first (the first match is taken). Found with sched_search.py with 4 copies at once on the multi4 g2b bitstream
//#### (..._4evta_sa_amul_dw_2clka9_dma2_360mhz_g495_bn_hp313_rq.bin, 16 x 16 GEMM, buffers 16_15_18_17), where the single
//#### list (found on the 32 x 32 GEMM 2b / the 2-clock B with the single buffers) is not the fastest (docs/resnet50_optimization.md 6.3).
if (vtaSchedMulti) {
  static const ConvolutionTuneElement multiTune[] = {
      // inputN, inputH, inputW, inputC, filterN, filterH, filterW, filterC, stride, pad, nVirtualThread, tileHSize, tileWSize
      // Resnet50 (torchvision and Caffe2; the 3 x 3 56 x 56 x 64 one is Resnet18's too), 4 copies of MultiEVTAResnet50TvTest each on
      // its own: 82.2 -> 83.6 fps against the bundles of 11-26 (VTASchedules.h of 11-22 / 24), the single list 83.0
      // conv0 pack: 1, 16, 28 was 0.6 % faster at run time (EVTA_SCHED), but its input tile (16 + 3) x 28 x 3 blocks does not fit
      // the 1024 entries getConv0Pack asks for (the zero-filled conv then); 1, 8, 28 (as fast: 2.704 against 2.687 ms) fits
      {1, 115, 112, 48, 64, 4, 1, 48, 1, 0, 1, 8, 28},      // = single
      {1, 56, 56, 64, 64, 3, 3, 64, 1, 1, 2, 7, 28},        // single 2, 28, 28
      {1, 56, 56, 64, 256, 1, 1, 64, 1, 0, 2, 4, 28},       // = single
      {1, 56, 56, 256, 128, 1, 1, 256, 1, 0, 2, 8, 28},     // single 2, 14, 14
      {1, 28, 28, 128, 512, 1, 1, 128, 1, 0, 2, 28, 7},     // single 2, 2, 28
      {1, 56, 56, 256, 512, 1, 1, 256, 2, 0, 2, 4, 28},     // single 2, 2, 28
      {1, 28, 28, 128, 128, 3, 3, 128, 1, 1, 2, 28, 28},    // = single
      {1, 28, 28, 512, 256, 1, 1, 512, 1, 0, 2, 14, 7},     // = single
  };
  convTune.ConvolutionTune_.insert(convTune.ConvolutionTune_.begin(), std::begin(multiTune), std::end(multiTune));
}
