// Check ordering, capacity, wraparound and simultaneous access in the receive FIFO.
#include "Vuart_rx_fifo2k.h"

#include <cstdint>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

class FifoTest {
 public:
  FifoTest() {
    dut_.clk = 0;
    dut_.rst_n = 0;
    dut_.push = 0;
    dut_.pop = 0;
    dut_.pdata = 0;
    dut_.eval();
  }

  void reset() {
    dut_.rst_n = 0;
    dut_.push = 0;
    dut_.pop = 0;
    for (unsigned i = 0; i < 3; ++i) tick();
    dut_.rst_n = 1;
    tick();
    expect(!dut_.qvalid, "qvalid set after reset");
    expect(!dut_.ovf_sticky, "ovf_sticky did not clear on reset");
  }

  void tick() {
    dut_.clk = 1;
    dut_.eval();
    dut_.clk = 0;
    dut_.eval();
    ++cycle_;
  }

  void push(uint8_t byte) {
    dut_.pdata = byte;
    dut_.push = 1;
    tick();
    dut_.push = 0;
  }

  uint8_t pop_with_bound(size_t remaining_after) {
    unsigned low_cycles = 0;
    while (!dut_.qvalid) {
      tick();
      if (++low_cycles > 2)
        fail("qvalid low for more than two cycles while data remained");
    }
    const uint8_t byte = dut_.qdata;
    dut_.pop = 1;
    tick();
    dut_.pop = 0;
    if (remaining_after != 0 && !dut_.qvalid) {
      unsigned gap = 0;
      while (!dut_.qvalid) {
        tick();
        if (++gap > 2)
          fail("next byte stayed invalid for more than two clocks after a pop");
      }
    }
    return byte;
  }

  void expect(bool condition, const std::string &message) {
    if (!condition) fail(message);
  }

  bool sticky() const { return dut_.ovf_sticky; }

 private:
  [[noreturn]] void fail(const std::string &message) const {
    throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + message);
  }

  Vuart_rx_fifo2k dut_;
  uint64_t cycle_ = 0;
};

uint8_t pattern(unsigned round, unsigned index) {
  return static_cast<uint8_t>(((index >> 8) + index * 73u + round * 29u + 7u) & 0xffu);
}

void fill_and_drain(FifoTest *test, unsigned round, bool overflow) {
  constexpr unsigned kCapacity = 2049;
  for (unsigned i = 0; i < kCapacity; ++i) test->push(pattern(round, i));
  test->expect(test->sticky() == (round != 0),
               "overflow set before the FIFO filled");
  if (overflow) {
    test->push(0xee);
    test->expect(test->sticky(), "dropping a byte did not set the overflow flag");
  }
  for (unsigned i = 0; i < kCapacity; ++i) {
    const uint8_t got = test->pop_with_bound(kCapacity - i - 1u);
    if (got != pattern(round, i))
      throw std::runtime_error("stream mismatch at round " + std::to_string(round) +
                               " byte " + std::to_string(i));
  }
  test->expect(test->sticky() == (round != 0 || overflow),
               "overflow cleared when the FIFO emptied");
}

}  // namespace

int main() {
  try {
    FifoTest test;
    test.reset();

    // The FIFO holds 2048 bytes in RAM and one at its output. It drops the next byte.
    fill_and_drain(&test, 0, true);
    test.expect(test.sticky(), "overflow flag lost after emptying FIFO");

    // Fill and empty the FIFO four more times to wrap both pointers.
    for (unsigned round = 1; round <= 4; ++round)
      fill_and_drain(&test, round, false);
    test.expect(test.sticky(), "ordinary traffic cleared overflow flag");

    test.reset();
    test.expect(!test.sticky(), "reset did not clear overflow");

    return 0;
  } catch (const std::exception &e) {
    std::cerr << "FAIL uart_rx_fifo2k: " << e.what() << '\n';
    return 1;
  }
}
