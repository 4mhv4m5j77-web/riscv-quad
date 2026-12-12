// Check requests and replies between the four cache banks and memory.
#include "Vmemnet.h"
#include "verilated.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>
#include <unordered_set>

static uint32_t bits(const WData *a, unsigned bit, unsigned width) {
  uint64_t v = uint64_t(a[bit/32])>>(bit%32);
  if ((bit%32)+width>32)v|=uint64_t(a[bit/32+1])<<(32-bit%32);
  return uint32_t(v & (width == 32?0xffffffffull:((1ull<<width)-1)));
}
static void put(WData *a, unsigned bit, unsigned width, uint32_t x) {
  unsigned offset = bit % 32, word = bit / 32;
  uint64_t mask = ((uint64_t(1) << width) - 1) << offset;
  uint64_t value = (uint64_t(x) << offset) & mask;
  a[word] = (a[word] & ~uint32_t(mask)) | uint32_t(value);
  if (offset + width > 32)
    a[word + 1] = (a[word + 1] & ~uint32_t(mask >> 32)) | uint32_t(value >> 32);
}
using Line = std::array<uint32_t, 4>;
static Line response(uint32_t tag) {
  return {tag^0x13579bdfu, tag*0x9e3779b1u, (tag<<13)|(tag>>19), ~tag};
}
struct Req {
  uint32_t tag = 0, addr = 0;
  bool we = false;
  Line line{}, answer{};
};
struct Up {
  bool pending = false, out = false;
  Req q;
};
struct Mem {
  enum S{IDLE, WAIT, RESP}s = IDLE;
  Req q;
  unsigned src = 0, delay = 0;
};

struct TB {
  Vmemnet d;
  uint64_t cycle = 0, issued = 0, accepted = 0, received = 0, boundary_checks = 0;
  uint32_t next_tag = 1;
  std::array<Up, 4> u{};
  Mem m;
  std::unordered_set<uint32_t> done;
  std::mt19937 rng{0x4d454d4e};
  bool boundary_inflight = false;
  [[noreturn]]void fail(const char*s, unsigned n = 0, uint32_t x = 0) {
    std::fprintf(stderr,"FAIL unit-memnet cycle=%llu node=%u value=%08x: %s\n", (unsigned long
                                                                                 long)cycle, n, x, s);
    std::exit(1);
  }
  void tick() {
    d.clk = 1;
    d.eval();
    d.clk = 0;
    d.eval();
    cycle++;
  }
  void reset() {
    d.rst = 1;
    d.up_req_val = 0;
    d.up_resp_rdy = 0;
    d.mem_req_rdy = 0;
    d.mem_resp_val = 0;
    for (int i = 0;i<4;i++)tick();
    d.rst = 0;
  }
  Req make_req() {
    Req q;
    q.tag = next_tag++;
    q.addr = rng()&0x0fffffffu;
    q.we = rng()&1;
    for (auto &w:q.line)w = rng();
    q.line[3] = q.tag;
    q.answer = response(q.tag);
    return q;
  }
  static bool same_line(const Line&a, const Line&b) {
    return a == b;
  }
  Line get_line(const WData*a, unsigned base = 0) {
    Line x;
    for (unsigned w = 0;w<4;w++)x[w] = bits(a, base+32*w, 32);
    return x;
  }
  void set_line(WData*a, unsigned base, const Line&x) {
    for (unsigned w = 0;w<4;w++)put(a, base+32*w, 32, x[w]);
  }
  void drive(bool random_bp = true) {
    d.up_req_val = 0;
    d.up_req_we = 0;
    for (unsigned i = 0;i<4;i++)if (u[i].pending) {
      d.up_req_val|=1u<<i;
      if (u[i].q.we)d.up_req_we|=1u<<i;
      put(d.up_req_addr, 28*i, 28, u[i].q.addr);
      set_line(d.up_req_wline, 128*i, u[i].q.line);
    }
    d.up_resp_rdy = random_bp?(rng()&15):15;
    d.mem_req_rdy = (m.s == Mem::IDLE) && (!random_bp || (rng()%100)<70);
    d.mem_resp_val = m.s == Mem::RESP;
    if (m.s == Mem::RESP)set_line(d.mem_resp_rline, 0, m.q.answer);
    d.eval();
  }
  void step(bool random_bp = true) {
    drive(random_bp);
    std::array<bool, 4> ui{}, ur{};
    for (unsigned i = 0;i<4;i++) {
      ui[i] = u[i].pending && ((d.up_req_rdy>>i)&1);
      ur[i] = ((d.up_resp_val>>i)&1) && ((d.up_resp_rdy>>i)&1);
    }
    bool ma = d.mem_req_val && d.mem_req_rdy, mr = d.mem_resp_val && d.mem_resp_rdy;
    if (ma) {
      if (boundary_inflight) {
        fail("blocking endpoint accepted a second in-flight request");
      }
      if (m.s != Mem::IDLE)fail("memory accepted while non-idle");
      Req got;
      got.we = d.mem_req_we;
      got.addr = d.mem_req_addr;
      got.line = get_line(d.mem_req_wline);
      unsigned matches = 0, src = 0;
      for (unsigned i = 0;i<4;i++)if (u[i].out && u[i].q.we == got.we && u[i].q.addr == got.addr &&
                                      same_line(u[i].q.line, got.line)) {
        matches++;
        src = i;
        got = u[i].q;
      }
      if (matches != 1)
        fail("memory request differs from the waiting request", matches, got.line[3]);
      m.q = got;
      m.src = src;
      m.delay = 1+(rng()%23);
      accepted++;
    }
    for (unsigned i = 0;i<4;i++)if (ur[i]) {
      if (!u[i].out)fail("orphan/duplicate or wrong-requester response", i);
      Line got = get_line(d.up_resp_rline, 128*i);
      if (!same_line(got, u[i].q.answer))fail("requester received the wrong cache line", i,
                                              got[0]);
      if (!done.insert(u[i].q.tag).second)fail("duplicate response tag", i, u[i].q.tag);
    }
    tick();
    boundary_checks++;
    if (ma)boundary_inflight = true;
    if (mr)boundary_inflight = false;
    for (unsigned i = 0;i<4;i++) {
      if (ui[i]) {
        if (u[i].out)fail("requester exceeded one outstanding", i);
        u[i].pending = false;
        u[i].out = true;
        issued++;
      }
      if (ur[i]) {
        u[i].out = false;
        received++;
      }
    }
    if (ma)m.s = Mem::WAIT;
    if (m.s == Mem::WAIT && !ma) {
      if (m.delay)m.delay--;
      if (!m.delay)m.s = Mem::RESP;
    }
    if (mr)m.s = Mem::IDLE;
  }
  bool empty()const{for (auto&x:u)if (x.pending || x.out) return false;
    return m.s == Mem::IDLE;
  }
  void drain(unsigned lim = 20000) {
    while (!empty() && lim--)step(false);
    if (!empty())fail("drain timeout/deadlock");
    if (issued != accepted || issued != received)
      fail("request and reply counts differ", 0, uint32_t(issued-received));
  }
};

// Send several requests without waiting for replies to fill the response queue at node 0.
// Withdraw one blocked reply, then offer it again. It should arrive exactly once.
struct RetractTB {
  Vmemnet d;
  uint64_t cycle = 0, requests = 0, injected = 0, delivered = 0, rdy_low = 0, clocked_presentations = 0,
           retract_cycles = 0, late_observe_cycles = 0;
  std::deque<Line> expected;
  [[noreturn]]void fail(const char*s, uint32_t x = 0) {
    std::fprintf(stderr,"FAIL unit-memnet retract cycle=%llu value=%08x: %s\n", (unsigned long
                                                                                 long)cycle, x, s);
    std::exit(1);
  }
  void tick() {
    d.clk = 1;
    d.eval();
    d.clk = 0;
    d.eval();
    cycle++;
  }
  void reset() {
    d.rst = 1;
    d.up_req_val = 0;
    d.up_req_we = 0;
    d.up_resp_rdy = 0;
    d.mem_req_rdy = 0;
    d.mem_resp_val = 0;
    for (int i = 0;i<4;i++)tick();
    d.rst = 0;
  }
  static bool payload_ok(const Line&a, const Line&b) {
    return a == b;
  }
  void check_outputs() {
    d.eval();
    if (d.up_resp_val&~2u)fail("reply went to the wrong requester", d.up_resp_val);
    if (d.up_resp_val&2u) {
      if (!(d.up_resp_rdy&2u))fail("received a reply while the requester was stalled");
      if (expected.empty())fail("duplicate/orphan response");
      Line got;
      for (unsigned w = 0;w<4;w++)got[w] = bits(d.up_resp_rline, 128+32*w, 32);
      if (!payload_ok(got, expected.front()))fail("response payload/order corruption", got[0]);
      expected.pop_front();
      delivered++;
    }
  }
  void request(uint32_t tag) {
    d.up_req_val = 2;
    d.up_req_we = 0;
    put(d.up_req_addr, 28, 28, tag);
    Line q = {tag, tag^1u, tag^2u, tag^3u};
    for (unsigned w = 0;w<4;w++)put(d.up_req_wline, 128+32*w, 32, q[w]);
    bool sent = false;
    for (unsigned lim = 0;lim<200 && !sent;lim++) {
      d.eval();
      sent = (d.up_req_rdy&2u);
      tick();
    }
    if (!sent)fail("request injection timeout");
    d.up_req_val = 0;
    for (unsigned lim = 0;lim<200;lim++) {
      d.eval();
      if (d.mem_req_val && d.mem_req_rdy) {
        tick();
        requests++;
        return;
      }
      tick();
    }
    fail("memory request accept timeout");
  }
  bool present(const Line&line) {
    for (unsigned w = 0;w<4;w++)put(d.mem_resp_rline, 32*w, 32, line[w]);
    d.mem_resp_val = 1;
    d.eval();
    if (!d.mem_resp_rdy) {
      rdy_low++;
      // Hold the reply across a clock edge so the chip sees it before we withdraw it.
      tick();
      d.eval();
      if (d.mem_resp_rdy)fail("memory became ready while the reply was held");
      clocked_presentations++;
      return false;
    }
    tick();
    d.mem_resp_val = 0;
    expected.push_back(line);
    injected++;
    return true;
  }
  void run() {
    reset();
    d.mem_req_rdy = 1;
    d.up_resp_rdy = 0;
    Line held{};
    bool full = false;
    for (uint32_t tag = 1;tag<=128 && !full;tag++) {
      request(0x80000000u|tag);
      held = response(0x80000000u|tag);
      full = !present(held);
    }
    if (!full || !rdy_low)fail("node-0 response injector never became not-ready");
    if (!clocked_presentations)fail("no reply was held across a clock edge before withdrawal");
    // Retract for two complete cycles while the FIFO remains full.
    d.mem_resp_val = 0;
    for (unsigned i = 0;i<2;i++) {
      d.eval();
      if (d.mem_resp_rdy)fail("memory became ready while the reply was withdrawn");
      tick();
      retract_cycles++;
    }
    // Offer the same reply again. Let requester 1 accept replies to free up queue space.
    for (unsigned w = 0;w<4;w++)put(d.mem_resp_rline, 32*w, 32, held[w]);
    d.mem_resp_val = 1;
    d.up_resp_rdy = 2;
    bool accepted = false;
    for (unsigned lim = 0;lim<2000 && !accepted;lim++) {
      check_outputs();
      d.eval();
      accepted = d.mem_resp_rdy;
      tick();
      if (accepted) {
        expected.push_back(held);
        injected++;
        d.mem_resp_val = 0;
      }
    }
    if (!accepted)fail("reasserted response never completed handshake");
    for (unsigned lim = 0;lim<4000 && (!expected.empty() || delivered<injected);lim++) {
      check_outputs();
      tick();
    }
    check_outputs();
    if (!expected.empty() || delivered != injected || requests !=
        injected)fail("request and reply counts differ after retry", uint32_t(requests-delivered));
    // Keep clocking after the last reply to catch a late duplicate.
    for (unsigned i = 0;i<64;i++) {
      check_outputs();
      tick();
      late_observe_cycles++;
    }
    check_outputs();
  }
};

int main(int argc, char**argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  TB t;
  t.reset();
  // Have two, three, then four requesters compete for memory.
  for (unsigned ways = 2;ways<=4;ways++) {
    for (unsigned i = 0;i<ways;i++) {
      t.u[i].q = t.make_req();
      t.u[i].pending = true;
    }
    t.drain();
  }
  for (unsigned c = 0;c<20000;c++) {
    for (unsigned i = 0;i<4;i++)if (!t.u[i].pending && !t.u[i].out && (t.rng()%100)<45) {
      t.u[i].q = t.make_req();
      t.u[i].pending = true;
    }
    t.step(true);
  }
  t.drain();
  RetractTB retract;
  retract.run();
  return 0;
}
