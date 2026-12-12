// Check all four ring routes per source, queue occupancy and delivery under backpressure.
#include "Vring_net4.h"
#include "Vring_net4___024root.h"
#include "verilated.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>
#include <unordered_set>

static constexpr unsigned PAY = 16, W = PAY + 12;
static uint32_t flit(unsigned s, unsigned d, unsigned tag) {
  return (tag & 0xffffu) | ((tag & 0xffu) << PAY) | (d << (PAY+8)) | (s << (PAY+10));
}
static unsigned src(uint32_t f) {
  return (f >> (PAY+10)) & 3;
}
static unsigned dst(uint32_t f) {
  return (f >> (PAY+8)) & 3;
}
static unsigned tag(uint32_t f) {
  return f & 0xffffu;
}

struct TB {
  Vring_net4 d;
  uint64_t cyc = 0;
  std::array<std::deque<uint32_t>, 16> expect;
  std::unordered_set<uint32_t> live, seen;
  uint64_t injected = 0, ejected = 0;
  std::array<bool, 4> held{};
  std::array<uint32_t, 4> held_flit{};
  std::array<bool, 4> outstanding{};

  void eval0() {
    d.clk = 0;
    d.eval();
  }
  void tick() {
    d.clk = 1;
    d.eval();
    d.clk = 0;
    d.eval();
    ++cyc;
  }
  static uint32_t get(const WData *a, unsigned bit) {
    uint64_t v = uint64_t(a[bit/32]) >> (bit%32);
    if ((bit%32)+W>32) v |= uint64_t(a[bit/32+1]) << (32-bit%32);
    return v & ((1u<<W)-1);
  }
  uint32_t out(unsigned n) const {
    return get(d.term_out_flit, n*W);
  }
  void set_in(unsigned n, uint32_t f) {
    unsigned bit = n*W, wi = bit/32, sh = bit%32;
    uint64_t mask = (1ull<<W)-1;
    uint64_t pair = uint64_t(d.term_in_flit[wi]) | (uint64_t((wi < 3 ? d.term_in_flit[wi+1] : 0))<<32);
    pair = (pair & ~(mask<<sh)) | (uint64_t(f)<<sh);
    d.term_in_flit[wi] = pair;
    if (wi < 3) d.term_in_flit[wi+1] = pair>>32;
  }
  [[noreturn]] void fail(const char *why, unsigned n = 0, uint32_t f = 0) {
    std::fprintf(stderr,"FAIL cycle=%llu node=%u flit=%07x: %s\n",
                 (unsigned long long)cyc, n, f, why);
    auto *r = d.rootp;
    std::fprintf(stderr,"signals in_r=%x out_v=%x cw(v/r)=%x/%x ccw(v/r)=%x/%x live=%zu\n",
                 d.term_in_rdy, d.term_out_val, r->ring_net4__DOT__cw_v, r->ring_net4__DOT__cw_r,
                 r->ring_net4__DOT__cc_v, r->ring_net4__DOT__cc_r, live.size());
    std::exit(1);
  }
  void reset() {
    d.rst = 1;
    d.term_in_val = 0;
    d.term_out_rdy = 0xf;
    for (int i = 0;i<3;i++) tick();
    d.rst = 0;
    eval0();
  }
  void monitor() {
    eval0();
    for (unsigned n = 0;n<4;n++) {
      bool v = (d.term_out_val>>n)&1, r = (d.term_out_rdy>>n)&1;
      uint32_t f = out(n);
      if (held[n] && (!v || f != held_flit[n])) fail("sender changed val/flit while stalled", n, f);
      held[n] = v && !r;
      if (held[n]) held_flit[n] = f;
      if (v && r) {
        if (dst(f) != n) fail("wrong ejection terminal", n, f);
        if (!live.erase(tag(f))) fail("duplicate or unknown ejection", n, f);
        if (!seen.insert(tag(f)).second) fail("duplicate tag", n, f);
        auto &q = expect[src(f)*4+dst(f)];
        if (q.empty() || q.front() != f) fail("flit changed or arrived out of order", n, f);
        q.pop_front();
        ++ejected;
        outstanding[src(f)] = false;
      }
    }
  }
  struct Queue {
    unsigned count = 0;
    bool stalled = false;
    uint32_t head = 0;
  };
  std::array<Queue, 12> queues{};

  void check_queue(unsigned index, unsigned count, bool valid, bool ready,
                   bool offered, bool pop, uint32_t head) {
    auto &q = queues[index];
    if (q.count != count || ready != (count < 4) || valid != (count != 0))
      fail("queue count or readiness", index);
    if (q.stalled && (!valid || head != q.head)) fail("stalled queue head changed", index, head);
    q.stalled = valid && !pop;
    q.head = head;
    q.count += unsigned(ready && offered);
    q.count -= unsigned(valid && pop);
  }

  void cycle() {
    if (cyc > 100000) fail("cycle limit");
    monitor();
#define FIELD(N,Q,F) d.rootp->ring_net4__DOT__g_node__BRA__##N##__KET____DOT__u_r__DOT__u_iq_##Q##__DOT__##F
#define CHECK(N,Q,I) check_queue(I, FIELD(N,Q,cnt), FIELD(N,Q,rd_val), FIELD(N,Q,wr_rdy), \
                                 FIELD(N,Q,wr_val), FIELD(N,Q,rd_deq), FIELD(N,Q,rd_flit))
#define ROUTER(N) CHECK(N,t,3*N); CHECK(N,cw,3*N+1); CHECK(N,ccw,3*N+2)
    ROUTER(0);
    ROUTER(1);
    ROUTER(2);
    ROUTER(3);
#undef ROUTER
#undef CHECK
#undef FIELD
    unsigned occupancy = 0;
    for (const auto &q : queues) occupancy += q.count;
    if (occupancy != live.size()) fail("ring occupancy differs from accepted less delivered");
    tick();
  }
  void accepted(unsigned n, uint32_t f, bool bounded = false) {
    if (bounded && outstanding[n]) fail("bounded source accepted a second outstanding flit", n, f);
    if (!live.insert(tag(f)).second || seen.count(tag(f))) fail("test tag collision", n, f);
    expect[src(f)*4+dst(f)].push_back(f);
    ++injected;
    if (bounded) outstanding[n] = true;
  }
  void drain(unsigned lim = 2000) {
    d.term_in_val = 0;
    d.term_out_rdy = 0xf;
    unsigned idle = 0;
    uint64_t last = ejected;
    while (!live.empty() && lim--) {
      cycle();
      if (ejected == last) ++idle;
      else {
        idle = 0;
        last = ejected;
      }
      if (idle == 64) {
        fail("deadlock: no ejection for 64 cycles during all-ready drain");
      }
    }
    if (!live.empty() || injected != ejected) fail("ring did not deliver every accepted flit");
    cycle();
  }
};

int main(int argc, char **argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  TB t;
  t.reset();
  uint32_t next = 1;
  // Fill a terminal queue with self deliveries. Hold a fifth flit until space opens.
  t.d.term_out_rdy = 0;
  t.d.term_in_val = 1;
  for (unsigned i = 0; i < 4; ++i) {
    uint32_t f = flit(0, 0, next++);
    t.set_in(0, f);
    t.eval0();
    if (!(t.d.term_in_rdy & 1)) t.fail("terminal queue filled early");
    t.accepted(0, f);
    t.cycle();
  }
  uint32_t waiting = flit(0, 0, next++);
  t.set_in(0, waiting);
  t.eval0();
  if (t.d.term_in_rdy & 1) t.fail("full terminal queue accepted a flit");
  t.cycle();
  t.d.term_out_rdy = 1;
  t.cycle();
  t.eval0();
  if (!(t.d.term_in_rdy & 1)) t.fail("terminal queue did not release a slot");
  t.accepted(0, waiting);
  t.cycle();
  t.drain();
  // Opposite nodes are two hops apart and use the clockwise route.
  for (unsigned s = 0;s<4;s++) for (unsigned d = 0;d<4;d++) {
    uint32_t f = flit(s, d, next++);
    t.set_in(s, f);
    t.d.term_in_val = 1u<<s;
    do {
      t.eval0();
      if ((t.d.term_in_rdy>>s)&1) {
        t.accepted(s, f);
        t.cycle();
        break;
      }
      t.cycle();
    } while (true);
    t.d.term_in_val = 0;
    t.d.term_out_rdy = 0xf;
    t.drain();
  }
  // Hold every receiver stalled. Its flit must stay unchanged until accepted.
  for (unsigned n = 0;n<4;n++) {
    uint32_t f = flit(n, n, next++);
    t.set_in(n, f);
    t.d.term_in_val = 1u<<n;
    t.d.term_out_rdy = 0xf&~(1u<<n);
    while (true) {
      t.eval0();
      if ((t.d.term_in_rdy>>n)&1) {
        t.accepted(n, f);
        t.cycle();
        break;
      }
      t.cycle();
    }
    t.d.term_in_val = 0;
    for (int k = 0;k<8;k++) t.cycle();
    t.d.term_out_rdy = 0xf;
    t.drain();
  }
  // Allow one outstanding message per source while receivers apply backpressure.
  std::mt19937 rng(0x52494e47);
  std::array<bool, 4> pending{};
  std::array<uint32_t, 4> pf{};
  for (unsigned c = 0;c<20000;c++) {
    t.d.term_out_rdy = rng()&15;
    t.d.term_in_val = 0;
    for (unsigned s = 0;s<4;s++) {
      if (!pending[s] && !t.outstanding[s] && (rng()%100)<55) {
        pending[s] = true;
        pf[s] = flit(s, rng()&3, next++);
      }
      if (pending[s]) {
        t.set_in(s, pf[s]);
        t.d.term_in_val|=1u<<s;
      }
    }
    t.eval0();
    for (unsigned s = 0;s<4;s++) if (pending[s] && ((t.d.term_in_rdy>>s)&1)) {
      t.accepted(s, pf[s], true);
      pending[s] = false;
    }
    t.cycle();
  }
  t.d.term_in_val = 0;
  t.d.term_out_rdy = 0xf;
  t.drain(10000);
  std::printf("PASS ring cycles=%llu injected=%llu ejected=%llu bound=one-outstanding "
              "randomized=20000\n",
              (unsigned long long)t.cyc, (unsigned long long)t.injected, (unsigned long long)t.ejected);

  return 0;
}
