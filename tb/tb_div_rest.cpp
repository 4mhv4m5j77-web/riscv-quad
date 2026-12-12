// Check division results and response handshakes for all four integer divide operations.
#include <verilated.h>

#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>
#include <utility>
#include <vector>

#include "Vdiv_rest.h"
#include "m_semantics.h"

namespace {

struct Tester {
  Vdiv_rest dut;
  mcore_tb::ModelMReference model;
  uint64_t cases = 0;
  uint64_t cycles = 0;
  uint64_t failures = 0;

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
    ++cases;
    const uint32_t expected = model.result(true, fn, a, b);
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
    if (dut.resp_val) {
      fail("result asserted on acceptance edge", fn, a, b);
    }

    unsigned latency = 0;
    while (!dut.resp_val && latency <= 33) {
      tick();
      ++latency;
    }
    if (!dut.resp_val) {
      fail("response never arrived", fn, a, b, latency, 32);
      reset();
      return;
    }
    // All operands must use the same 32 iterations, including division by zero.
    if (latency != 32) {
      fail("divide did not take fixed 32 iterations", fn, a, b, latency, 32);
    }
    if (dut.resp_result != expected) {
      fail("result mismatch", fn, a, b, dut.resp_result, expected);
    }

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

  const uint32_t dividends[] = {0u, 1u, 0xffffffffu, 0x7fffffffu,
                                0x80000000u, 0xffff8000u};
  for (uint32_t a : dividends) {
    for (uint8_t fn = 0; fn < 4; ++fn) tester.run(fn, a, 0);
  }
  for (uint8_t fn = 0; fn < 4; ++fn) {
    tester.run(fn, 0x80000000u, 0xffffffffu);
  }

  const std::vector<std::pair<uint32_t, uint32_t>> magnitudes = {
      {1u, 1u}, {7u, 3u}, {0x7fffffffu, 31u}, {0x12345678u, 0x1357u},
  };
  for (const auto &pair : magnitudes) {
    for (unsigned a_neg = 0; a_neg < 2; ++a_neg) {
      for (unsigned b_neg = 0; b_neg < 2; ++b_neg) {
        const uint32_t a = a_neg ? (0u - pair.first) : pair.first;
        const uint32_t b = b_neg ? (0u - pair.second) : pair.second;
        for (uint8_t fn = 0; fn < 4; ++fn) tester.run(fn, a, b);
      }
    }
  }

  std::mt19937 rng(0x44495631u);
  for (unsigned pair = 0; pair < 1000; ++pair) {
    const uint32_t a = rng();
    const uint32_t b = rng();
    for (uint8_t fn = 0; fn < 4; ++fn) tester.run(fn, a, b);
  }

  if (tester.failures != 0) {
    std::cerr << "div_rest: " << tester.failures << " failures across "
              << tester.cases << " cases\n";
    return 1;
  }
  std::cout << "PASS div_rest cases=" << tester.cases
            << " cycles=" << tester.cycles << '\n';
  return 0;
}
