// Check request routing, contention, backpressure and bank response ownership.
#include "Vcachenet_tb.h"
using Vcachenet = Vcachenet_tb;
#include "verilated.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <unordered_set>

static uint32_t mix(uint32_t tag, uint32_t addr, unsigned hart, unsigned bank, unsigned op) {
  uint32_t x = tag*0x9e3779b1u ^ addr ^ (hart*0x13579bdu) ^ (bank*0x2468aceu) ^ (op*0x10204081u);
  return (x<<7)|(x>>25);
}
struct Req {
  uint32_t tag = 0, addr = 0, wdata = 0, answer = 0;
  unsigned op = 0, wstrb = 0, bank = 0;
  bool sc = false;
};
struct Core {
  bool pending = false, out = false;
  Req q;
};
struct Bank {
  enum S{IDLE, WAIT, RESP} s = IDLE;
  Req q;
  unsigned hart = 0, delay = 0;
};

struct TB {
  Vcachenet d;
  uint64_t cycle = 0, issued = 0, banked = 0, received = 0;
  uint32_t next_tag = 1;
  std::array<Core, 4> c{};
  std::array<Bank, 4> b{};
  std::unordered_set<uint32_t> completed;
  std::mt19937 rng{0x43414348};
  unsigned inject_block = 0;
  bool fixed_latency = false, fast_turnover = false;
  unsigned max_simul_resp = 0;
  uint64_t turnovers = 0, fast_responses = 0, blocked_inject = 0, service_beats = 0, service_response = 0;
  std::array<bool, 4> serviced{}, held{}, held_once{}, held_sc{};
  std::array<uint64_t, 4> hart_turnovers{}, held_turnovers{}, held_sc_turnovers{}, first_turnovers{},
    sc_turnovers{}, blocked_accepts{};
  std::array<uint32_t, 4> held_data{};
  std::array<bool, 4> boundary_inflight{};
  uint64_t boundary_checks = 0;
  [[noreturn]] void fail(const char *s, unsigned n = 0, uint32_t x = 0) {
    std::fprintf(stderr,"FAIL unit-cachenet cycle=%llu node=%u value=%08x: %s\n", (unsigned long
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
    d.core_req_val = 0;
    d.core_resp_rdy = 0;
    d.bank_req_rdy = 0;
    d.bank_resp_val = 0;
    for (int i = 0;i<4;i++)tick();
    d.rst = 0;
  }
  Req make_req(unsigned hart, unsigned bank) {
    Req q;
    q.tag = next_tag++;
    q.bank = bank;
    q.op = rng()&63;
    q.wstrb = rng()&15;
    q.addr = (rng()&0xfffffc0fu)|(bank<<4)|((q.tag&3)<<6);
    if (fast_turnover) q.op = std::array<unsigned, 6>{0, 1, 2, 3, 0x20, 0x3c}[q.tag%6];
    q.wdata = q.tag;
    q.sc = ((q.tag^bank^hart)&1);
    q.answer = mix(q.tag, q.addr, hart, bank, q.op);
    return q;
  }
  void drive(bool random_ready = true) {
    d.block_inject = inject_block;
    d.core_req_val = 0;
    d.core_req_op = 0;
    d.core_req_wstrb = 0;
    d.core_req_hart = 0;
    for (unsigned i = 0;i<4;i++) if (c[i].pending) {
      d.core_req_val|=1u<<i;
      d.core_req_op|=uint32_t(c[i].q.op)<<(6*i);
      d.core_req_wstrb|=uint32_t(c[i].q.wstrb)<<(4*i);
      d.core_req_hart|=i<<(2*i);
      d.core_req_addr[i] = c[i].q.addr;
      d.core_req_wdata[i] = c[i].q.wdata;
    }
    d.core_resp_rdy = random_ready?(rng()&15):15;
    d.bank_req_rdy = 0;
    d.bank_resp_val = 0;
    d.bank_resp_scfail = 0;
    for (unsigned i = 0;i<4;i++) {
      if ((b[i].s == Bank::IDLE) && (!random_ready || (rng()%100)<70)) d.bank_req_rdy|=1u<<i;
      if (b[i].s == Bank::RESP) {
        d.bank_resp_val|=1u<<i;
        if (b[i].q.sc)d.bank_resp_scfail|=1u<<i;
        d.bank_resp_rdata[i] = b[i].q.answer;
      }
    }
    unsigned rv = d.bank_resp_val, pop = 0;
    while (rv) {
      pop+=rv&1;
      rv>>=1;
    }
    if (pop>max_simul_resp)max_simul_resp = pop;
    d.eval();
    // A bank can reply and accept its next request together. Send the reply to the previous hart.
    if (fast_turnover) {
      for (unsigned i = 0;i<4;i++)
        if (((d.bank_resp_val & d.bank_resp_rdy)>>i & 1))
          d.bank_req_rdy |= 1u<<i;
      d.eval();
    }
  }
  void step(bool random_ready = true) {
    drive(random_ready);
    std::array<bool, 4> ci{}, br{}, bs{}, cr{};
    for (unsigned i = 0;i<4;i++) {
      ci[i] = c[i].pending && ((d.core_req_rdy>>i)&1);
      br[i] = ((d.bank_req_val>>i)&1) && ((d.bank_req_rdy>>i)&1);
      bs[i] = ((d.bank_resp_val>>i)&1) && ((d.bank_resp_rdy>>i)&1);
      cr[i] = ((d.core_resp_val>>i)&1) && ((d.core_resp_rdy>>i)&1);
    }
    // The simulated bank signals service on its first response cycle.
    for (unsigned i = 0;i<4;i++) {
      if (b[i].s == Bank::RESP && !serviced[i]) {
        serviced[i] = true;
        service_beats++;
        if (bs[i]) service_response++;
      }
      if (held[i] && (b[i].s != Bank::RESP || d.bank_resp_rdata[i] != held_data[i] ||
                      bool((d.bank_resp_scfail>>i)&1) != held_sc[i]))
        fail("blocked injection payload changed", i);
      held[i] = b[i].s == Bank::RESP && !bs[i];
      held_data[i] = d.bank_resp_rdata[i];
      held_sc[i] = (d.bank_resp_scfail>>i)&1;
      if (held[i]) held_once[i] = true;
      if (fast_turnover && held[i]) blocked_inject++;
      if (bs[i] && !serviced[i]) fail("response without service beat", i);
    }
    for (unsigned bank = 0;bank<4;bank++) if (br[bank]) {
      if (b[bank].s != Bank::IDLE && ((inject_block>>bank)&1)) {
        blocked_accepts[bank]++;
        fail("busy accept while response injection blocked", bank);
      }
      if (boundary_inflight[bank] && !bs[bank]) {
        fail("busy bank accepted a second request", bank);
      }
      if (b[bank].s != Bank::IDLE && !bs[bank])
        fail("bank accepted before old response handshake", bank);
      if (bs[bank]) {
        if (b[bank].hart == ((d.bank_req_hart>>(2*bank))&3))
          fail("test used the same hart for consecutive requests", bank);
        if (held_once[bank]) {
          held_turnovers[bank]++;
          if (b[bank].q.sc)held_sc_turnovers[bank]++;
        } else first_turnovers[bank]++;
        if (b[bank].q.sc) sc_turnovers[bank]++;
        turnovers++;
        hart_turnovers[bank]++;
      }
      unsigned hart = (d.bank_req_hart>>(2*bank))&3;
      uint32_t addr = d.bank_req_addr[bank], wd = d.bank_req_wdata[bank];
      unsigned op = (d.bank_req_op>>(6*bank))&63, st = (d.bank_req_wstrb>>(4*bank))&15;
      if (((addr>>4)&3) != bank) fail("request ejected at wrong bank", bank, addr);
      if (!c[hart].out) fail("bank request has no outstanding origin", bank, hart);
      Req q = c[hart].q;
      if (q.addr != addr || q.wdata != wd || q.op != op || q.wstrb != st || q.bank != bank)
        fail("bank received the wrong request", bank, wd);
      b[bank].q = q;
      b[bank].hart = hart;
      b[bank].delay = fast_turnover?0:fixed_latency?5:1+(rng()%17);
      banked++;
    }
    for (unsigned hart = 0;hart<4;hart++) if (cr[hart]) {
      if (!c[hart].out) fail("orphan or duplicate response", hart);
      uint32_t got = d.core_resp_rdata[hart];
      bool sc = (d.core_resp_scfail>>hart)&1;
      if (got != c[hart].q.answer || sc != c[hart].q.sc)
        fail("hart received the wrong data or SC result", hart, got);
      if (!completed.insert(c[hart].q.tag).second) fail("duplicate completed tag", hart,
                                                        c[hart].q.tag);
    }
    tick();
    for (unsigned i = 0;i<4;i++) {
      boundary_checks++;
      if (bs[i]) boundary_inflight[i] = false;
      if (br[i]) boundary_inflight[i] = true;
      if (ci[i]) {
        if (c[i].out)fail("core exceeded one outstanding", i);
        c[i].pending = false;
        c[i].out = true;
        issued++;
      }
      if (bs[i]) {
        b[i].s = Bank::IDLE;
        serviced[i] = false;
      }
      if (br[i]) {
        held_once[i] = false;
        b[i].s = fast_turnover?Bank::RESP:Bank::WAIT;
        if (fast_turnover) fast_responses++;
      }
      if (b[i].s == Bank::WAIT && !br[i]) {
        if (b[i].delay)b[i].delay--;
        if (!b[i].delay)b[i].s = Bank::RESP;
      }
      if (cr[i]) {
        c[i].out = false;
        received++;
      }
    }
  }
  bool empty() const {for (auto &x:c)if (x.pending || x.out) return false;
    for (auto &x:b)if (x.s != Bank::IDLE) return false;
    return true;
  }
  void drain(unsigned limit = 10000) {
    while (!empty() && limit--)step(false);
    if (!empty())fail("drain timeout/deadlock");
    if (issued != received || issued != banked || issued != service_beats)
      fail("request and reply counts differ", 0, uint32_t(issued-received));
  }
};

int main(int argc, char **argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  TB t;
  t.reset();
  // Send two, three, then four requests to the same bank.
  for (unsigned ways = 2;ways<=4;ways++) for (unsigned bank = 0;bank<4;bank++) {
    for (unsigned i = 0;i<ways;i++) {
      if (t.c[i].out || t.c[i].pending)
        t.fail("core still has a request pending at the start of the test", i);
      t.c[i].q = t.make_req(i, bank);
      t.c[i].pending = true;
    }
    t.drain();
  }
  // Have all four banks reply on the same cycle.
  t.fixed_latency = true;
  for (unsigned i = 0;i<4;i++) {
    t.c[i].q = t.make_req(i, i);
    t.c[i].pending = true;
  }
  t.drain();
  t.fixed_latency = false;
  if (t.max_simul_resp<4)t.fail("did not cover four simultaneous bank responses", 0, t.max_simul_resp);
  // Queue reads at one bank so it replies to one hart while accepting the next.
  t.fast_turnover = true;
  for (unsigned repeat = 0;repeat<16;repeat++) for (unsigned bank = 0;bank<4;bank++) {
    for (unsigned h = 0;h<4;h++) {
      t.c[h].q = t.make_req(h, bank);
      t.c[h].pending = true;
    }
    t.drain();
  }
  if (!t.turnovers || !t.fast_responses)t.fail("no bank accepted a request while returning a reply");
  for (unsigned bank = 0;bank<4;bank++)if
    (!t.hart_turnovers[bank])t.fail("per-bank hart turnover missing", bank);
  // Hold the response queue full. The bank must keep the same reply and hart until space opens.
  for (unsigned bank = 0;bank<4;bank++) {
    for (unsigned h = 0;h<4;h++) {
      t.c[h].q = t.make_req(h, bank);
      t.c[h].q.sc = true;
      t.c[h].pending = true;
    }
    t.inject_block = 1u<<bank;
    for (unsigned n = 0;n<20;n++)t.step(false);
    if (!t.boundary_inflight[bank] || !t.held[bank])t.fail("blocked injection not reached", bank);
    auto before = t.held_turnovers[bank];
    t.inject_block = 0;
    t.step(false);
    if (t.held_turnovers[bank] != before+1)t.fail("W replacement not accepted on release", bank);
    t.drain();
  }
  // Repeat with slow and fast banks while randomly stalling the ring and receivers.
  for (unsigned mode = 0;mode<2;mode++) {
    t.fast_turnover = mode != 0;
    for (unsigned k = 0;k<20000;k++) {
      for (unsigned i = 0;i<4;i++) if (!t.c[i].pending && !t.c[i].out && (t.rng()%100)<45) {
        t.c[i].q = t.make_req(i, t.rng()&3);
        t.c[i].pending = true;
      }
      t.step(true);
    }
    t.drain();
  }
  if (!t.blocked_inject ||
      !t.service_response)t.fail("test missed a stalled reply or its service pulse");
  for (unsigned bank = 0;bank<4;bank++) {
    if (!t.held_turnovers[bank] || !t.first_turnovers[bank] || !t.sc_turnovers[bank] ||
        !t.held_sc_turnovers[bank] || t.blocked_accepts[bank])
      t.fail("a bank never accepted the next request in state W", bank);
  }
  return 0;
}
