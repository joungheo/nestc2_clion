// #### JO added (2026-12-14, docs/resnet50_optimization.md 5.24): DRAM throughput of the single EVTA's RTL load / store DMAs
// (rtl/load_dma.v, store_dma.v), measured with runs of LOADs and STOREs only (no GEMM): how many GB/s one HP port, two ports and
// the load and the store together really move. Raw instructions through /dev/mem as rawtest2.cpp (no vtalib), encoded by bit
// position (load_dma.v / store_dma.v header: memory_type 2 bits), so it does not depend on a vtalib version.
//
// usage: sudo ./drambench [-r <repeats>] <spec> [<spec> ...]     (one run holds all the specs, in the order given)
//   spec = <kind>:<x>[x<y>[/<stride>]]:<count>      count instructions of y rows of x entries (stride: DRAM entries between rows,
//          default x = contiguous rows, which the DMAs send as one long row of 4 KB bursts)
//   kind   w  wgt LOAD (256 B entries, one 16-beat burst per entry; even entries on HP0, odd on HP3: x 1 = HP0 only)
//          i  inp LOAD (16 B entries; the bursts of an instruction alternate HP0 / HP3: one burst (x <= 256) = HP0 only)
//          s  STORE (16 B out entries, HP1)
//          r  STORE with the residual add (reads the same number of bytes on HP1's read channel; "_sr" bitstreams)
//          p q  s / r with the par bit, alternating between the out halves ("_s2" bitstreams: the store's two lanes, lane 1
//             writing on HP3 and reading its residual on HP2; x * y <= 2048); on other bitstreams the same as s / r
//          W I S R P Q  the same as background: count is not doubled and the run does not wait for these (no token), so the rate
//             is that of the lower-case kinds while the background runs. The background must outlast them (give it enough
//             instructions, <= 500); a second run (not timed) waits for what is left of it.
// The run ends when the last LOAD has written its SRAM (l2g token) and the last STORE's write responses are back (s2g token).
// Each run is done with <count> and 2 x <count> instructions; the rate is (bytes of 2n - bytes of n) / (time of 2n - time of n),
// so the start / fetch / end overhead drops out. Keep count <= 250 per kind: the command queues hold 512 instructions, and
// a full queue would stop the fetch from feeding the other module (the kinds would then not run at once).
// The SRAM contents are garbage afterwards (the next real run loads its own); the stored DRAM is this program's buffer.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <time.h>

extern "C" {
void *cma_alloc(uint32_t len, uint32_t cacheable);
unsigned long cma_get_phy_addr(void *buf);
void cma_free(void *buf);
}

static const uint32_t kBase[4] = {0xA0000000, 0xA0001000, 0xA0002000, 0xA0003000};
enum { FETCH, LOAD, COMPUTE, STORE };
static volatile uint32_t *regs[4];
static uint32_t rd(int b, uint32_t off) { return regs[b][off / 4]; }
static void wr(int b, uint32_t off, uint32_t v) { regs[b][off / 4] = v; }

struct Insn { uint64_t q[4]; };
enum { OP_LOAD = 0, OP_STORE = 1, OP_FINISH = 3 };
enum { MEM_UOP = 0, MEM_WGT = 1, MEM_INP = 2, MEM_OUT = 0 };   // 2-bit memory_type: vtalib.s OUT (4) is 0 in it; the store does not decode it
// opcode [2:0], pop_prev [3], pop_next [4], push_prev [5], push_next [6], memory_type [8:7], sram_base [24:9], dram_base [56:25],
// y_size [79:64], x_size [95:80], x_stride [111:96]
static Insn mem(int op, int mt, uint32_t dram, uint32_t x, uint32_t y, uint32_t stride, int deps) {
  Insn m; memset(&m, 0, sizeof(m));
  m.q[0] = (uint64_t)op | (uint64_t)deps << 3 | (uint64_t)mt << 7 | (uint64_t)dram << 25;
  m.q[1] = (uint64_t)y | (uint64_t)x << 16 | (uint64_t)stride << 32;
  return m;
}
enum { POP_PREV = 1, POP_NEXT = 2, PUSH_PREV = 4, PUSH_NEXT = 8 };

struct Spec { char kind; bool bg; uint32_t x, y, stride, count; };
struct Region { void *p; unsigned long phy; uint32_t bytes; };
static Region region(uint32_t bytes) {
  Region r; r.bytes = bytes; r.p = cma_alloc(bytes, 0);
  if (!r.p) { fprintf(stderr, "cma_alloc %u failed (xlnk_reset?)\n", bytes); exit(1); }
  r.phy = cma_get_phy_addr(r.p);
  return r;
}

// One run: returns its seconds, < 0 on a timeout (5 s)
static double runOnce(uint32_t insPhy, size_t count) {
  wr(FETCH, 0x10, count);
  wr(FETCH, 0x18, insPhy);
  wr(LOAD, 0x10, 0); wr(LOAD, 0x18, 0); wr(COMPUTE, 0x20, 0); wr(COMPUTE, 0x28, 0); wr(STORE, 0x10, 0);
  rd(COMPUTE, 0x1c);                    // clear done_o_ap_vld (pynq_driver.cc RunStart)
  struct timespec t0, t;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  wr(FETCH, 0x0, 0x1);
  wr(LOAD, 0x0, 0x81); wr(COMPUTE, 0x0, 0x81); wr(STORE, 0x0, 0x81);
  bool written = false, done = false;
  double sec = 0;
  do {
    if (!written) written = rd(COMPUTE, 0x1c) & 1;
    if (written) done = rd(COMPUTE, 0x18) == 1;
    clock_gettime(CLOCK_MONOTONIC, &t);
    sec = (t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) * 1e-9;
  } while (!done && sec < 5.0);
  if (!done) {
    for (int b = 0; b < 4; b++) printf("  blk%d ctrl=%#x 0x10=%#x 0x18=%#x 0x1c=%#x\n", b, rd(b, 0), rd(b, 0x10), rd(b, 0x18), rd(b, 0x1c));
    return -1;
  }
  return sec;
}

int main(int argc, char **argv) {
  int reps = 5, a = 1;
  if (argc > 2 && !strcmp(argv[1], "-r")) { reps = atoi(argv[2]); a = 3; }
  std::vector<Spec> specs;
  std::string name;
  for (; a < argc; a++) {
    Spec s; s.y = 1; s.stride = 0;
    char k; unsigned x, y = 1, st = 0, n;
    if (sscanf(argv[a], "%c:%ux%u/%u:%u", &k, &x, &y, &st, &n) == 5) {}
    else if (st = 0, sscanf(argv[a], "%c:%ux%u:%u", &k, &x, &y, &n) == 4) {}
    else if (y = 1, sscanf(argv[a], "%c:%u:%u", &k, &x, &n) == 3) {}
    else { fprintf(stderr, "bad spec %s\n", argv[a]); return 2; }
    if (!strchr("wisrpqWISRPQ", k) || !x || !y || !n || x > 65535 || y > 65535) { fprintf(stderr, "bad spec %s\n", argv[a]); return 2; }
    s.bg = k < 'a'; k |= 0x20;
    s.kind = k; s.x = x; s.y = y; s.stride = st ? st : x; s.count = n;
    if (s.stride < s.x) { fprintf(stderr, "stride < x in %s\n", argv[a]); return 2; }
    specs.push_back(s);
    name += (name.empty() ? "" : " ") + std::string(argv[a]);
  }
  if (specs.empty()) { fprintf(stderr, "usage: %s [-r reps] <kind>:<x>[x<y>[/<stride>]]:<count> ...\n", argv[0]); return 2; }

  int fd = open("/dev/mem", O_RDWR | O_SYNC);
  if (fd < 0) { perror("open /dev/mem (run with sudo)"); return 1; }
  for (int b = 0; b < 4; b++) {
    void *p = mmap(nullptr, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, kBase[b]);
    if (p == MAP_FAILED) { perror("mmap"); return 1; }
    regs[b] = static_cast<volatile uint32_t *>(p);
  }
  close(fd);

  const uint32_t kReg = 16u << 20;   // per DRAM region; an instruction's rows must fit
  Region src = region(kReg), dst = region(kReg), res = region(kReg), ins = region(1u << 20);
  memset(src.p, 1, kReg); memset(res.p, 2, kReg);

  double tn[2] = {0, 0}, bl[2] = {0, 0}, bs[2] = {0, 0};
  std::vector<std::pair<uint32_t, uint32_t>> pat;
  if (const char *e = getenv("DRAMBENCH_PAT")) {
    for (const char *c = e; *c;) {
      unsigned d = 0, sr = 0; int n = 0;
      if (sscanf(c, "%u:%u%n", &d, &sr, &n) != 2) { fprintf(stderr, "DRAMBENCH_PAT=%s: <dram entry>:<sram entry>,...\n", e); return 2; }
      pat.push_back({d, sr}); c += n; if (*c == ',') c++;
    }
  }
  const uint32_t patStep = getenv("DRAMBENCH_STEP") ? (uint32_t)atoi(getenv("DRAMBENCH_STEP")) : 0;
  for (int pass = 0; pass < 2; pass++) {
    std::vector<Insn> prog;
    double bytesL = 0, bytesS = 0;
    int lastL = -1, lastS = -1;
    bool bgL = false, bgS = false;
    std::vector<int> sid, kindOf;   //#### JO added (2026-12-16, DRAMBENCH_MIX): spec index and 0 load / 1 store / 2 background per instruction
    for (const Spec &s : specs) {
      const bool isL = s.kind == 'w' || s.kind == 'i';
      const uint32_t eb = s.kind == 'w' ? 256 : 16;                                   // entry bytes
      const uint64_t span = ((uint64_t)(s.y - 1) * s.stride + s.x) * eb;              // DRAM bytes an instruction spans
      if (span > kReg) { fprintf(stderr, "spec spans %llu B > %u\n", (unsigned long long)span, kReg); return 2; }
      const uint32_t n = s.bg ? s.count : s.count << pass;
      if (n > 500 && specs.size() > 1) fprintf(stderr, "warning: %u instructions of one kind (> 500): the fetch may stall the others\n", n);
      uint64_t off = 0;
      for (uint32_t i = 0; i < n; i++) {
        if (off + span > kReg) off = 0;
        //#### DRAMBENCH_IFIX=<bytes> (2026-12-16): every input LOAD reads at this offset of the region (address experiments)
        const uint64_t o = (s.kind == 'i' && getenv("DRAMBENCH_IFIX")) ? strtoull(getenv("DRAMBENCH_IFIX"), 0, 0) & ~15ull : off & ~4095ull;   // 4 KB aligned starts
        Insn m = mem(isL ? OP_LOAD : OP_STORE, s.kind == 'w' ? MEM_WGT : s.kind == 'i' ? MEM_INP : MEM_OUT,
                     (uint32_t)(((isL ? src.phy : dst.phy) + o) / eb), s.x, s.y, s.stride, 0);
        //#### JO added (2026-12-16, docs/resnet50_optimization.md 5.32): DRAMBENCH_PAT="<dram entry>:<sram entry>,..." (weight
        //#### LOADs): instruction i reads at the region's start + entry d[i % n] + (i / n) * DRAMBENCH_STEP entries and writes
        //#### at sram s[i % n], e.g. a 1 x 1 conv's pair LOADs "0:0,512:1024,1024:512,1536:1536" with DRAMBENCH_STEP=2
        if (s.kind == 'w' && !pat.empty()) {
          //#### several weight specs (with DRAMBENCH_MIX=1: "i:49:64 i:49:64 w:.. w:.. w:.. w:.." = a conv's step order):
          //#### weight spec k takes pattern entry k, its instruction i the step i
          int nW = 0, wIdx = 0;
          for (const Spec &t : specs) { if (&t == &s) wIdx = nW; nW += t.kind == 'w'; }
          const auto &pe = pat[(nW > 1 ? (size_t)wIdx : i) % pat.size()];
          uint64_t e = pe.first + (uint64_t)(nW > 1 ? i : i / pat.size()) * patStep;
          if ((e + (uint64_t)(s.y - 1) * s.stride + s.x) * eb > kReg) e = pe.first + (e - pe.first) % s.stride;
          m = mem(OP_LOAD, MEM_WGT, (uint32_t)(src.phy / eb + e), s.x, s.y, s.stride, 0);
          m.q[0] |= (uint64_t)pe.second << 9;
        }
        //#### JO added (2026-12-15, "_s2" bitstreams, store_dma2.v): p / q = s / r with the par bit (241), the instructions
        //#### alternating between the out halves (sram_base 0 / 2048), so the store's two lanes run them at once
        if (s.kind == 'p' || s.kind == 'q') {
          if (s.x * s.y > 2048) { fprintf(stderr, "p / q: x * y must be <= 2048 (one out half)\n"); return 2; }
          m.q[0] |= (uint64_t)((i & 1) * 2048) << 9;
          m.q[3] |= 1ull << 49;
        }
        if (s.kind == 'r' || s.kind == 'q') {   // r_dram [159:128], r_en [192], lo [212:205] = -128, hi [220:213] = 127, a2 [232:225], b2 [240:233]
          m.q[2] = (uint64_t)((res.phy + o) / 16);
          m.q[3] |= 1ull | 0x80ull << 13 | 0x7full << 21 | 0x80ull << 33 | 0x7full << 41;
        }
        prog.push_back(m);
        sid.push_back((int)(&s - &specs[0])); kindOf.push_back(s.bg ? 2 : isL ? 0 : 1);
        if (s.bg) { (isL ? bgL : bgS) = true; }
        else {
          (isL ? lastL : lastS) = (int)prog.size() - 1;
          (isL ? bytesL : bytesS) += (double)s.x * s.y * eb;
        }
        off = o + ((span + 4095) & ~4095ull);
      }
    }
    //#### JO added (2026-12-16): DRAMBENCH_MIX=1: the specs' instructions taken in turn (spec 0's first, spec 1's first, ...), e.g.
    //#### "w:2x8/32:240 i:98:240" = a weight LOAD and an input LOAD alternating as a conv's input block steps do
    if (getenv("DRAMBENCH_MIX") && atoi(getenv("DRAMBENCH_MIX"))) {
      std::vector<std::vector<size_t>> by(specs.size());
      for (size_t i = 0; i < prog.size(); i++) by[sid[i]].push_back(i);
      std::vector<Insn> np; std::vector<int> nk;
      for (size_t k = 0; np.size() < prog.size(); k++)
        for (auto &v : by) if (k < v.size()) { np.push_back(prog[v[k]]); nk.push_back(kindOf[v[k]]); }
      prog = np; lastL = lastS = -1;
      for (size_t i = 0; i < prog.size(); i++) { if (nk[i] == 0) lastL = (int)i; if (nk[i] == 1) lastS = (int)i; }
    }
    //#### JO added (2026-12-16, docs/resnet50_optimization.md 5.32): DRAMBENCH_PING=<k> (LOAD specs only): every k-th LOAD waits
    //#### for a token of a compute NOP that waited for the LOAD k before it (load -> compute -> load ...), as a conv's LOADs wait
    //#### for its GEMMs (without the GEMM): the time added per waiting LOAD is the round trip of the two tokens
    const int ping = getenv("DRAMBENCH_PING") ? atoi(getenv("DRAMBENCH_PING")) : 0;
    if (ping > 0) {
      if (lastS >= 0 || bgL || bgS) { fprintf(stderr, "DRAMBENCH_PING: LOAD specs only\n"); return 2; }
      std::vector<Insn> np;
      const size_t n = prog.size(), last = (n - 1) / ping * ping;
      for (size_t i = 0; i < n; i++) {
        Insn m = prog[i];
        if (i % ping == 0) m.q[0] |= (uint64_t)((i ? POP_NEXT : 0) | PUSH_NEXT) << 3;
        np.push_back(m);
        if (i % ping == 0) np.push_back(mem(OP_LOAD, MEM_UOP, 0, 0, 0, 0, POP_PREV | (i < last ? PUSH_PREV : 0)));
      }
      prog = np; lastL = -1;
    }
    if (lastL >= 0) prog[lastL].q[0] |= (uint64_t)PUSH_NEXT << 3;                     // l2g token after its last SRAM write
    if (lastS >= 0) prog[lastS].q[0] |= (uint64_t)PUSH_PREV << 3;                     // s2g token after its last write response
    if (lastL >= 0) prog.push_back(mem(OP_LOAD, MEM_UOP, 0, 0, 0, 0, POP_PREV));      // compute NOPs take them
    if (lastS >= 0) prog.push_back(mem(OP_LOAD, MEM_UOP, 0, 0, 0, 0, POP_NEXT));
    { Insn f; memset(&f, 0, sizeof(f)); f.q[0] = OP_FINISH; prog.push_back(f); }
    if (lastL < 0 && lastS < 0 && ping <= 0) { fprintf(stderr, "only background specs\n"); return 2; }
    if ((bgL && lastL >= 0) || (bgS && lastS >= 0)) { fprintf(stderr, "a background kind in the module of a timed kind\n"); return 2; }
    // the run that waits for the background left over: one more instruction behind it in its module, with the token
    std::vector<Insn> drain;
    if (bgL) { drain.push_back(mem(OP_LOAD, MEM_INP, (uint32_t)(src.phy / 16), 1, 1, 1, PUSH_NEXT));
               drain.push_back(mem(OP_LOAD, MEM_UOP, 0, 0, 0, 0, POP_PREV)); }
    if (bgS) { drain.push_back(mem(OP_STORE, MEM_OUT, (uint32_t)(dst.phy / 16), 1, 1, 1, PUSH_PREV));
               drain.push_back(mem(OP_LOAD, MEM_UOP, 0, 0, 0, 0, POP_NEXT)); }
    if (!drain.empty()) { Insn f; memset(&f, 0, sizeof(f)); f.q[0] = OP_FINISH; drain.push_back(f); }
    const size_t dOff = 16384;   // instructions; the drain program's place in the instruction buffer
    if (prog.size() > dOff || (dOff + drain.size()) * sizeof(Insn) > ins.bytes) { fprintf(stderr, "too many instructions\n"); return 2; }
    volatile uint64_t *w = static_cast<volatile uint64_t *>(ins.p);
    for (size_t i = 0; i < prog.size(); i++) for (int k = 0; k < 4; k++) w[i * 4 + k] = prog[i].q[k];
    for (size_t i = 0; i < drain.size(); i++) for (int k = 0; k < 4; k++) w[(dOff + i) * 4 + k] = drain[i].q[k];
    __asm__ volatile("dsb sy");

    if (getenv("DRAMBENCH_CHK")) memset(dst.p, 0xA5, kReg);
    std::vector<double> us;
    double drainUs = 0;
    for (int r = 0; r < reps + 1; r++) {   // the first run is a warm-up
      const double sec = runOnce((uint32_t)ins.phy, prog.size());
      if (sec < 0) {
        printf("DRAMBENCH %s: TIMEOUT (pass %d run %d; reload the bitstream)\n", name.c_str(), pass, r);
        //#### JO added (2026-12-15): DRAMBENCH_CHK=1: which STOREs reached DRAM (dst was filled with 0xA5 before the run)
        if (getenv("DRAMBENCH_CHK")) for (size_t i = 0; i < prog.size(); i++) {
          if ((prog[i].q[0] & 7) != OP_STORE) continue;
          const uint64_t o = ((prog[i].q[0] >> 25) & 0xffffffffull) * 16 - dst.phy, nb = ((prog[i].q[1] >> 16) & 0xffff) * 16;
          uint64_t ch = 0; for (uint64_t k = 0; k < nb; k++) ch += static_cast<uint8_t *>(dst.p)[o + k] != 0xA5;
          printf("  STORE %zu sram %u: %llu of %llu bytes written\n", i, (unsigned)((prog[i].q[0] >> 9) & 0xffff), (unsigned long long)ch, (unsigned long long)nb);
        }
        return 1;
      }
      if (r) us.push_back(sec * 1e6);
      if (!drain.empty()) {
        const double d = runOnce((uint32_t)(ins.phy + dOff * sizeof(Insn)), drain.size());
        if (d < 0) { printf("DRAMBENCH %s: TIMEOUT in the drain run (pass %d run %d; reload the bitstream)\n", name.c_str(), pass, r); return 1; }
        drainUs = d * 1e6;
        if (d < 20e-6) fprintf(stderr, "warning: the background ended before the timed kinds (drain run %.1f us)\n", d * 1e6);
      }
    }
    std::sort(us.begin(), us.end());
    tn[pass] = us[us.size() / 2]; bl[pass] = bytesL; bs[pass] = bytesS;
    printf("  pass %d: %zu insns, load %.2f MB, store %.2f MB, median %.1f us (min %.1f, max %.1f)", pass, prog.size(),
           bytesL / 1e6, bytesS / 1e6, tn[pass], us.front(), us.back());
    if (!drain.empty()) printf(", background left %.1f us", drainUs);
    printf("\n");
  }
  const double dt = (tn[1] - tn[0]) * 1e-6, dL = bl[1] - bl[0], dS = bs[1] - bs[0];
  printf("DRAMBENCH %-40s load %6.2f MB store %6.2f MB in %8.1f us : load %5.2f store %5.2f total %5.2f GB/s\n", name.c_str(),
         dL / 1e6, dS / 1e6, dt * 1e6, dL / dt / 1e9, dS / dt / 1e9, (dL + dS) / dt / 1e9);
  cma_free(src.p); cma_free(dst.p); cma_free(res.p); cma_free(ins.p);
  return 0;
}
