// Check multiply results, operand-dependent latency and response backpressure.
#include <verilated.h>

#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>
#include <vector>

#include "Vmul_iter.h"
#include "m_semantics.h"

namespace {

struct Tester {
  Vmul_iter dut;
  mcore_tb::ModelMReference model;
  uint64_t cases = 0;
  uint64_t cycles = 0;
  uint64_t failures = 0, result_failures = 0, latency_failures = 0;
  uint64_t skip = 0, nibble = 0, sign = 0, holds = 0, back_to_back = 0;
  uint64_t weight=0, overskip=0, early=0;
  unsigned law(uint8_t fn, uint32_t b) {
    if (fn < 2 && (b >> 31)) b = 0u-b;
    unsigned n=2;
    while (b) {
      if (!(b & 255)) { b >>= 8; ++skip; }
      else { b >>= 4; ++nibble; }
      ++n;
    }
    return n;
  }

  void tick() {
    dut.clk = 1;
    dut.eval();
    dut.clk = 0;
    dut.eval();
    ++cycles;
  }

  void fail(const char *what, uint8_t fn, uint32_t a, uint32_t b,
            uint32_t got = 0, uint32_t expected = 0) {
    ++failures;
    std::cerr << "FAIL " << what << " fn=" << unsigned(fn) << " a=0x"
              << std::hex << std::setfill('0') << std::setw(8) << a << " b=0x"
              << std::setw(8) << b << " got=0x" << std::setw(8) << got
              << " expected=0x" << std::setw(8) << expected << std::dec << '\n';
  }

  void reset() {
    dut.clk = 0;
    dut.rst = 1;
    dut.req_val = 0;
    dut.resp_rdy = 0;
    dut.eval();
    tick();
    tick();
    dut.rst = 0;
    dut.eval();
  }

  void run(uint8_t fn, uint32_t a, uint32_t b) {
    if (cases) ++back_to_back;
    ++cases;
    const unsigned expected_latency=law(fn,b);
    uint32_t norm=(fn<2 && (b>>31))?0u-b:b;
    weight += a!=0 && ((norm>>1)&1)!=((norm>>2)&1);
    overskip += a!=0 && (norm&255)==0xf0;
    early += a!=0 && norm>0 && norm<16;
    sign += fn==2 && (a>>31) && b;
    const uint32_t expected = model.result(false, fn, a, b);
    dut.req_fn = fn;
    dut.req_a = a;
    dut.req_b = b;
    dut.req_val = 1;
    dut.resp_rdy = 0;
    dut.eval();
    if (!dut.req_rdy) fail("request not ready in IDLE", fn, a, b);
    if (dut.resp_val) fail("result asserted before request", fn, a, b);
    tick();
    dut.req_val = 0;
    dut.eval();
    if (dut.resp_val) fail("result asserted on acceptance edge", fn, a, b);

    // Count the clock that accepts the request as cycle zero.
    unsigned latency = 1;
    while (!dut.resp_val && latency <= 40) {
      if (dut.req_rdy) fail("req_rdy outside IDLE", fn,a,b);
      tick();
      ++latency;
    }
    if (!dut.resp_val) {
      fail("latency exceeded 40 cycles", fn, a, b, latency, 40);
      reset();
      return;
    }
    if (latency != expected_latency) {
      ++latency_failures;
      fail("cycle count differs from the number of multiplier digits",fn,a,b,latency,expected_latency);
    }
    if (dut.resp_result != expected) {
      ++result_failures;
      fail("result mismatch", fn, a, b, dut.resp_result, expected);
    }

    ++holds;
    const uint32_t held = dut.resp_result;
    for (unsigned hold = 0; hold < 3; ++hold) {
      if (!dut.resp_val || dut.req_rdy || dut.resp_result != held) {
        fail("response did not hold under backpressure", fn, a, b,
             dut.resp_result, held);
      }
      tick();
    }
    dut.resp_rdy = 1;
    tick();
    dut.resp_rdy = 0;
    dut.eval();
    if (dut.resp_val || !dut.req_rdy) {
      fail("unit did not return to IDLE after response", fn, a, b);
      reset();
    }
  }
};

}  // namespace

int main(int argc, char **argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  Tester tester;
  tester.reset();

  const std::vector<uint32_t> edges = {
      0u, 1u, 0xffffffffu, 0x7fffffffu, 0x80000000u, 0xffff8000u,
      0x6d5a56e9u,
  };
  for (uint32_t a : edges) {
    for (uint32_t b : edges) {
      for (uint8_t fn = 0; fn < 4; ++fn) tester.run(fn, a, b);
    }
  }

  for(unsigned pos=0;pos<8;++pos)
    for(uint32_t digit=0;digit<16;++digit)
      for(uint8_t fn=0;fn<4;++fn)
        for(uint32_t a: edges) tester.run(fn,a,digit<<(4*pos));
  for(uint32_t b: {0xf000000fu,0x0f000f00u,0x00f0000fu,0xf0u})
    for(uint32_t a: edges)
      for(uint8_t fn=0;fn<4;++fn) tester.run(fn,a,b);

  std::mt19937 rng(0x4d554c31u);
  for (unsigned pair = 0; pair < 1000; ++pair) {
    const uint32_t a = rng();
    const uint32_t b = rng();
    for (uint8_t fn = 0; fn < 4; ++fn) tester.run(fn, a, b);
  }

  std::cout << "multiply cases with skipped digits=" << tester.skip << " nibble=" << tester.nibble
            << " mulhsu_negative=" << tester.sign << " hold=" << tester.holds
            << " weight=" << tester.weight << " overskip=" << tester.overskip << " early=" << tester.early
            << " back_to_back=" << tester.back_to_back << " result_failures="
            << tester.result_failures << " latency_failures=" << tester.latency_failures << '\n';
  if (tester.failures != 0) {
    std::cerr << "mul_iter: " << tester.failures << " failures across "
              << tester.cases << " cases\n";
    return 1;
  }
  std::cout << "PASS mul_iter cases=" << tester.cases
            << " cycles=" << tester.cycles << '\n';
  return 0;
}
