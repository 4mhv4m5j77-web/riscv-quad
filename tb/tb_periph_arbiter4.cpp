// Check per-hart request slots, grant order and response ownership.
#include <verilated.h>
#include "Vperiph_arbiter4.h"
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>

struct Payload {
  unsigned hart = 0, we = 0, addr = 0;
  uint32_t data = 0;
  unsigned strb = 0;
};
struct Test {
  Vperiph_arbiter4 d;
  std::array<bool, 4> full{}, outstanding{};
  std::array<Payload, 4> slots{};
  int busy = -1, locked = -1, last = 3;
  bool service = false;
  Payload flight{}, completed{};
  uint64_t edge = 0, captures = 0, grants = 0, responses = 0, services = 0;
  unsigned ready_toggles = 0, stable = 0, route = 0, boundary = 0, resets = 0, invalid = 0, rr = 0;
  unsigned full_reset = 0, busy_reset = 0, lock_reset = 0, service_reset = 0, route_diff = 0;
  void need(bool ok, const char *why) {
    if (!ok) throw std::runtime_error(std::string(why)+" edge="+std::to_string(edge));
  }
  CData &req_val(unsigned h) {
    switch (h) {
      case 0: return d.req0_val;
      case 1: return d.req1_val;
      case 2: return d.req2_val;
      case 3: return d.req3_val;
      default: throw std::runtime_error("bad port");
    }
  }
  CData &req_rdy(unsigned h) {
    switch (h) {
      case 0: return d.req0_rdy;
      case 1: return d.req1_rdy;
      case 2: return d.req2_rdy;
      case 3: return d.req3_rdy;
      default: throw std::runtime_error("bad port");
    }
  }
  CData &req_we(unsigned h) {
    switch (h) {
      case 0: return d.req0_we;
      case 1: return d.req1_we;
      case 2: return d.req2_we;
      case 3: return d.req3_we;
      default: throw std::runtime_error("bad port");
    }
  }
  SData &req_addr(unsigned h) {
    switch (h) {
      case 0: return d.req0_addr;
      case 1: return d.req1_addr;
      case 2: return d.req2_addr;
      case 3: return d.req3_addr;
      default: throw std::runtime_error("bad port");
    }
  }
  IData &req_wdata(unsigned h) {
    switch (h) {
      case 0: return d.req0_wdata;
      case 1: return d.req1_wdata;
      case 2: return d.req2_wdata;
      case 3: return d.req3_wdata;
      default: throw std::runtime_error("bad port");
    }
  }
  CData &req_wstrb(unsigned h) {
    switch (h) {
      case 0: return d.req0_wstrb;
      case 1: return d.req1_wstrb;
      case 2: return d.req2_wstrb;
      case 3: return d.req3_wstrb;
      default: throw std::runtime_error("bad port");
    }
  }
  CData &resp_val(unsigned h) {
    switch (h) {
      case 0: return d.resp0_val;
      case 1: return d.resp1_val;
      case 2: return d.resp2_val;
      case 3: return d.resp3_val;
      default: throw std::runtime_error("bad port");
    }
  }
  CData &resp_rdy(unsigned h) {
    switch (h) {
      case 0: return d.resp0_rdy;
      case 1: return d.resp1_rdy;
      case 2: return d.resp2_rdy;
      case 3: return d.resp3_rdy;
      default: throw std::runtime_error("bad port");
    }
  }
  IData &resp_rdata(unsigned h) {
    switch (h) {
      case 0: return d.resp0_rdata;
      case 1: return d.resp1_rdata;
      case 2: return d.resp2_rdata;
      case 3: return d.resp3_rdata;
      default: throw std::runtime_error("bad port");
    }
  }
  void tick() {
    d.clk = 1;
    d.eval();
    d.clk = 0;
    d.eval();
    ++edge;
  }
  Payload payload(unsigned h) {
    return {h, req_we(h), req_addr(h), req_wdata(h), req_wstrb(h)};
  }
  void offer(unsigned h, unsigned tag) {
    req_val(h) = 1;
    req_we(h) = tag&1;
    req_addr(h) = 0x100+4*tag;
    req_wdata(h) = 0xface0000+tag;
    req_wstrb(h) = req_we(h)?15:0;
    d.eval();
  }
  void clear() {
    for (unsigned h = 0;h<4;++h) {
      req_val(h) = 0;
      resp_rdy(h) = 1;
    }
    d.p_resp_val = 0;
    d.p_req_rdy = 1;
    d.eval();
  }
  void reset() {
    full_reset+=full[0] && full[1] && full[2] && full[3];
    busy_reset+=busy>=0;
    lock_reset+=locked>=0;
    service_reset+=service;
    clear();
    d.rst = 1;
    tick();
    d.rst = 0;
    d.eval();
    full = {};
    outstanding = {};
    busy = locked = -1;
    last = 3;
    service = false;
    ++resets;
    need(!d.p_req_val && !d.svc_val && !d.p_resp_rdy,"arbiter still active after reset");
    for (unsigned h = 0; h < 4; ++h)
      need(req_rdy(h) && !resp_val(h), "port did not start ready with no response");
  }
  int pick() {
    for (int i = 1;i<=4;++i) {
      int h = (last+i)%4;
      if (full[h]) return h;
    }
    return -1;
  }
  void check() {
    d.eval();
    for (unsigned h = 0; h < 4; ++h)
      need(bool(req_rdy(h)) == !full[h], "ready disagrees with whether the slot is empty");
    int g = locked>=0?locked:pick();
    bool presented = busy<0 && g>=0;
    need(bool(d.p_req_val) == presented,"unexpected peripheral request valid");
    if (presented) {
      const auto &p = slots[g];
      need(d.p_req_addr == p.addr && d.p_req_we == p.we && d.p_req_wdata == p.data && d.p_req_wstrb ==
           p.strb,"peripheral request differs from the chosen hart's request");
      if (!d.p_req_rdy) ++stable;
    }
    for (unsigned h = 0;h<4;++h) {
      need(bool(resp_val(h)) == (busy == int(h) && d.p_resp_val),"response valid went to the wrong hart");
      if (resp_val(h)) need(resp_rdata(h) == d.p_resp_rdata,"response data");
    }
    need(bool(d.p_resp_rdy) == (busy >= 0 && resp_rdy(busy)),
         "peripheral response ready differs from the waiting hart");
    need(bool(d.svc_val) == service,"one service beat per transaction");
    if (service) {
      need(d.svc_hart == completed.hart && d.svc_we == completed.we && d.svc_addr == completed.addr &&
           d.svc_data == completed.data,"service pulse differs from the completed transaction");
      ++services;
    }
    route_diff+=busy>=0 && d.p_resp_val && pick() != busy;
    bool done = busy>=0 && d.p_resp_val && resp_rdy(busy);
    // Each hart can have one request waiting for a response.
    for (unsigned h = 0;h<4;++h) if (req_val(h) && req_rdy(h)) {
      need(!outstanding[h] || (done && busy == int(h)),
           "test sent a second request before the first response");
      if (done && busy == int(h)) ++boundary;
    }
    service = done;
    if (done) {
      completed = flight;
      if (!completed.we) completed.data = d.p_resp_rdata;
      outstanding[busy] = false;
      ++responses;
      ++route;
      last = busy;
    }
    // A slot freed on this edge can accept a request on the next edge.
    for (unsigned h = 0;h<4;++h) {
      if (!full[h] && req_val(h)) {
        slots[h] = payload(h);
        full[h] = true;
        outstanding[h] = true;
        ++captures;
      }
      else if (!full[h] && !req_val(h)) ++invalid;
    }
    if (presented && d.p_req_rdy) {
      flight = slots[g];
      full[g] = false;
      busy = g;
      locked = -1;
      ++grants;
    }
    else if (presented) locked = g;
    if (done) busy = -1;
    tick();
  }
  void toggles() {
    // Change each input without ticking the clock. The ready outputs must stay fixed.
    for (unsigned h = 0;h<4;++h) {
      auto saved = payload(h);
      unsigned v = req_val(h);
      for (unsigned field = 0;field<6;++field) {
        if (field == 0) req_val(h)^=1;
        if (field == 1) req_we(h)^=1;
        if (field == 2) req_addr(h)^=0xfff;
        if (field == 3) req_wdata(h)^=0xffffffff;
        if (field == 4) req_wstrb(h)^=15;
        if (field == 5) d.p_req_rdy^=1;
        d.eval();
        for (unsigned q = 0;q<4;++q) need(bool(req_rdy(q)) == !full[q],"ready changed without a clock edge");
        ++ready_toggles;
      }
      req_val(h) = v;
      req_we(h) = saved.we;
      req_addr(h) = saved.addr;
      req_wdata(h) = saved.data;
      req_wstrb(h) = saved.strb;
    }
    d.eval();
  }
  void finish(unsigned read = 0x12345678) {
    d.p_resp_val = 1;
    d.p_resp_rdata = read;
    check();
    d.p_resp_val = 0;
    d.eval();
  }
  void suite() {
    reset();
    toggles();
    check();
    need(!d.p_req_val,"capture only on handshake");
    d.p_req_rdy = 0;
    for (unsigned h = 0;h<4;++h) offer(h, h+1);
    check();
    clear();
    d.p_req_rdy = 0;
    toggles();
    for (unsigned i = 0;i<3;++i) {
      for (unsigned h = 0;h<4;++h) req_wdata(h)^=0x55555555;
      check();
      need(!req_rdy(0),"slot retained until downstream fire");
    }
    d.p_req_rdy = 1;
    for (unsigned h = 0;h<4;++h) {
      need(d.p_req_addr == slots[h].addr,"registered RR order");
      ++rr;
      check();
      // Keep another request pending, so live pick differs from latched grant.
      resp_rdy(h) = 0;
      d.p_resp_val = 1;
      d.p_resp_rdata = 0x12345678;
      check();
      resp_rdy(h) = 1;
      finish();
    }
    check();
    need(captures == 4 && grants == 4 && responses == 4 && services == 4,
         "round-robin request and reply counts differ");
    // Lock hart 2, then introduce a higher-priority hart 0.
    reset();
    d.p_req_rdy = 0;
    offer(2, 7);
    check();
    clear();
    d.p_req_rdy = 0;
    check();
    offer(0, 8);
    check();
    clear();
    d.p_req_rdy = 0;
    check();
    d.p_req_rdy = 1;
    check();
    finish();
    check();
    finish();
    // Accept a new request on the edge that returns the previous response.
    reset();
    offer(1, 10);
    check();
    clear();
    check();
    offer(1, 11);
    d.p_resp_val = 1;
    d.p_resp_rdata = 99;
    check();
    clear();
    check();
    finish();
    check();
    // Reset with a grant stalled, a response pending, or a service pulse active.
    reset();
    for (unsigned h = 0;h<4;++h)offer(h, h+1);
    d.p_req_rdy = 0;
    check();
    clear();
    d.p_req_rdy = 0;
    check();
    reset();
    check();
    for (unsigned h = 0;h<4;++h)offer(h, h+1);
    check();
    clear();
    check();
    reset();
    check();
    offer(0, 4);
    check();
    clear();
    check();
    d.p_resp_val = 1;
    check();
    reset();
    check();
    need(ready_toggles && stable && route_diff && boundary && invalid && rr && full_reset && busy_reset
         && lock_reset && service_reset,"missing arbiter coverage");

  }
  void latency() {
    for (unsigned ready_edge: {0u, 3u}) {
      reset();
      offer(0, 2);
      int grant = -1, response = -1, first = -1;
      for (unsigned t = 0;t<8;++t) {
        d.p_req_rdy = t>=ready_edge;
        d.p_resp_val = grant>=0 && int(t) == grant+1;
        d.p_resp_rdata = 7;
        d.eval();
        if (d.p_req_val && first<0)first = t;
        if (d.p_req_val && d.p_req_rdy) {
          need(grant<0,"duplicate latency grant");
          grant = t;
        }
        if (resp_val(0) && resp_rdy(0))response = t;
        bool cap = req_val(0) && req_rdy(0);
        tick();
        if (cap)req_val(0) = 0;
      }
      need(first == 1,"one-cycle request presentation");
      need(grant == int(ready_edge?3:1) && response == grant+1,"core-visible response latency");
      std::cout<<"latency ready_from="<<ready_edge<<" first="<<first<<" grant="<<grant<<" response="
        <<response<<"\n";
    }
  }
};
int main(int argc, char **argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  try {
    Test t;
    t.suite();
    t.latency();
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
