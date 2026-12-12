// Receive framed bytes through the UART into the 2 KiB FIFO.
#include "Vuart.h"
#include "Vuart___024root.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr unsigned kDiv = 8;
constexpr unsigned kCapacity = 2049;

class UartTest {
 public:
  UartTest() {
    dut_.clk = 0;
    dut_.rst_n = 0;
    dut_.sel = 0;
    dut_.wstrb = 0;
    dut_.addr = 0;
    dut_.wdata = 0;
    dut_.rx = 1;
    dut_.eval();
  }

  void reset() {
    dut_.rst_n = 0;
    dut_.rx = 1;
    dut_.sel = 0;
    for (unsigned i = 0; i < 4; ++i) tick();
    dut_.rst_n = 1;
    for (unsigned i = 0; i < 4; ++i) tick();
  }

  void tick() {
    dut_.clk = 1;
    dut_.eval();
    dut_.clk = 0;
    dut_.eval();
    ++cycle_;
  }

  void line_bit(bool value) {
    dut_.rx = value;
    for (unsigned i = 0; i < kDiv; ++i) tick();
  }

  void send_byte(uint8_t byte, bool stop = true) {
    line_bit(false);
    for (unsigned bit = 0; bit < 8; ++bit) line_bit((byte >> bit) & 1u);
    line_bit(stop);
  }

  uint32_t read_reg(uint8_t addr) {
    dut_.addr = addr;
    dut_.wstrb = 0;
    dut_.sel = 1;
    tick();
    if (!dut_.ready) fail("bus read did not complete in one wait state");
    const uint32_t value = dut_.rdata;
    dut_.sel = 0;
    tick();
    return value;
  }

  uint32_t stat() { return read_reg(4); }

  uint8_t pop_when_valid() {
    unsigned waits = 0;
    while (stat() & 2u) {
      if (++waits > 2u) fail("FIFO still reported empty after two polls");
    }
    return static_cast<uint8_t>(read_reg(0));
  }

  void inject_completed_byte(uint8_t byte) {
    // Finish a byte on the clock after a FIFO pop, while RAM is fetching the next byte.
    auto *r = dut_.rootp;
    r->uart__DOT__rx_shift = byte;
    r->uart__DOT__rx_bits = 10;
    r->uart__DOT__rx_divcnt = kDiv - 1;
    r->uart__DOT__rx_s = 1;
    tick();
  }

  void expect(bool condition, const std::string &message) {
    if (!condition) fail(message);
  }

 private:
  [[noreturn]] void fail(const std::string &message) const {
    throw std::runtime_error("cycle " + std::to_string(cycle_) + ": " + message);
  }

  Vuart dut_;
  uint64_t cycle_ = 0;
};

uint8_t pattern(unsigned index) {
  return static_cast<uint8_t>(((index >> 8) + index * 41u + 0x5du) & 0xffu);
}

}  // namespace

int main() {
  try {
    UartTest test;
    test.reset();
    test.expect((test.stat() & 0xau) == 0x2u,
                "reset STAT did not report empty with overflow clear");

    test.send_byte(0x5a, false);
    test.line_bit(true);
    test.expect((test.stat() & 2u) != 0, "received a byte with a low stop bit");

    for (unsigned i = 0; i < kCapacity; ++i) test.send_byte(pattern(i));
    test.expect((test.stat() & 0xau) == 0u,
                "full FIFO reported empty or overflow");
    test.send_byte(0xee);
    test.expect((test.stat() & 0x8u) != 0u, "overflow bit stayed clear after an extra byte");

    // The new byte should appear after every byte already in the FIFO.
    const uint8_t first = test.pop_when_valid();
    test.expect(first == pattern(0), "first full-FIFO byte corrupted");
    test.inject_completed_byte(0xc7);

    for (unsigned i = 1; i < kCapacity; ++i) {
      const uint8_t got = test.pop_when_valid();
      if (got != pattern(i))
        throw std::runtime_error("full-FIFO stream mismatch at byte " +
                                 std::to_string(i));
    }
    test.expect(test.pop_when_valid() == 0xc7,
                "byte received during FIFO refill was missing or out of order");
    test.expect((test.stat() & 0xau) == 0xau,
                "overflow cleared when the FIFO emptied");

    test.reset();
    test.expect((test.stat() & 0xau) == 0x2u,
                "FIFO did not report empty with overflow clear after reset");

    return 0;
  } catch (const std::exception &e) {
    std::cerr << "FAIL uart RX_2K integration: " << e.what() << '\n';
    return 1;
  }
}
