// Drive bus accesses through the adapter into a UART and count data transfers.
#include <verilated.h>

#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "Vuart_adapter_tb_top.h"
#include "Vuart_adapter_tb_top___024root.h"

namespace {

constexpr unsigned kTimeoutCycles = 100;

class Tester {
 public:
  Tester() {
    top_.clk = 0;
    top_.rst = 0;
    top_.req_val = 0;
    top_.req_we = 0;
    top_.req_addr = 0;
    top_.req_wdata = 0;
    top_.req_wstrb = 0;
    top_.resp_rdy = 0;
    top_.rx = 1;
    top_.eval();
  }

  void reset() {
    monitor_ = false;
    top_.req_val = 0;
    top_.resp_rdy = 0;
    top_.rx = 1;
    top_.rst = 1;
    for (unsigned i = 0; i < 3; ++i) raw_tick();
    top_.rst = 0;
    top_.eval();
    active_ = false;
    sel_cycles_ = 0;
    accepted_ = 0;
    completed_ = 0;
    response_latencies_.clear();
    monitor_ = true;
  }

  void preload_rx(uint8_t first, uint8_t second) {
    // Put two bytes in the FIFO so we can count how many each bus read removes.
    auto *r = top_.rootp;
    r->uart_adapter_tb_top__DOT__u_uart__DOT__rxf[0] = first;
    r->uart_adapter_tb_top__DOT__u_uart__DOT__rxf[1] = second;
    r->uart_adapter_tb_top__DOT__u_uart__DOT__rxf_rd = 0;
    r->uart_adapter_tb_top__DOT__u_uart__DOT__rxf_wr = 2;
    top_.eval();
  }

  void hold_tx_shifter_busy() {
    // Keep the transmitter busy until all 17 writes finish.
    auto *r = top_.rootp;
    r->uart_adapter_tb_top__DOT__u_uart__DOT__tx_bits = 10;
    r->uart_adapter_tb_top__DOT__u_uart__DOT__tx_divcnt = 0;
    top_.eval();
  }

  uint8_t rx_read_pointer() const {
    return top_.rootp->uart_adapter_tb_top__DOT__u_uart__DOT__rxf_rd;
  }

  uint8_t tx_write_pointer() const {
    return top_.rootp->uart_adapter_tb_top__DOT__u_uart__DOT__txf_wr;
  }

  uint8_t tx_read_pointer() const {
    return top_.rootp->uart_adapter_tb_top__DOT__u_uart__DOT__txf_rd;
  }

  uint8_t tx_fifo_byte(unsigned index) const {
    return top_.rootp->uart_adapter_tb_top__DOT__u_uart__DOT__txf[index & 15u];
  }

  unsigned tx_fifo_count() const {
    return (tx_write_pointer() - tx_read_pointer()) & 0x1fu;
  }

  void begin_request(bool write, uint32_t data = 0, uint8_t strobe = 0, uint8_t addr = 0) {
    for (unsigned wait = 0; !top_.req_rdy && wait < kTimeoutCycles; ++wait) tick();
    if (!top_.req_rdy) {
      fail("request-ready timeout");
      return;
    }
    const unsigned before = accepted_;
    top_.req_we = write;
    top_.req_addr = addr;
    top_.req_wdata = data;
    top_.req_wstrb = strobe;
    top_.req_val = 1;
    tick();
    top_.req_val = 0;
    if (accepted_ != before + 1u) fail("request was not accepted at req_rdy");
  }

  uint32_t finish_read_with_stall(unsigned stall_cycles) {
    for (unsigned wait = 0; !top_.resp_val && wait < kTimeoutCycles; ++wait) tick();
    if (!top_.resp_val) {
      fail("read-response timeout");
      return 0;
    }
    const uint32_t data = top_.resp_rdata;
    for (unsigned i = 0; i < stall_cycles; ++i) {
      tick();
      if (!top_.resp_val || top_.resp_rdata != data)
        fail("read response changed while resp_rdy was stalled");
    }
    top_.resp_rdy = 1;
    tick();
    top_.resp_rdy = 0;
    return data;
  }

  void finish_write() {
    top_.resp_rdy = 1;
    const unsigned target = completed_ + 1u;
    for (unsigned wait = 0; completed_ != target && wait < kTimeoutCycles; ++wait)
      tick();
    top_.resp_rdy = 0;
    if (completed_ != target) fail("write-response timeout");
  }

  void tick() {
    top_.clk = 0;
    top_.eval();
    if (monitor_) monitor_cycle();
    raw_tick();
    ++cycle_;
  }

  void expect(bool condition, const std::string &message) {
    if (!condition) fail(message);
  }

  unsigned accepted() const { return accepted_; }
  unsigned completed() const { return completed_; }
  const std::vector<unsigned> &response_latencies() const {
    return response_latencies_;
  }
  bool ok() const { return errors_.empty(); }

  void report_errors() const {
    for (const auto &error : errors_) std::cerr << "FAIL " << error << '\n';
  }

 private:
  void raw_tick() {
    top_.clk = 1;
    top_.eval();
    top_.clk = 0;
    top_.eval();
  }

  void monitor_cycle() {
    if (top_.irq) fail("IRQ asserted with interrupts disabled");
    const bool req_fire = top_.req_val && top_.req_rdy;
    if (req_fire) {
      if (active_) fail("accepted a second request while one was outstanding");
      active_ = true;
      active_write_ = top_.req_we;
      sel_cycles_ = 0;
      accept_cycle_ = cycle_;
      response_seen_ = false;
      ++accepted_;
    }

    if (top_.monitor_sel) {
      if (!active_) fail("sel asserted without an accepted request");
      ++sel_cycles_;
    }

    if (top_.resp_val && !response_seen_) {
      response_seen_ = true;
      response_latencies_.push_back(static_cast<unsigned>(cycle_ - accept_cycle_));
      if (active_write_ && sel_cycles_ == 0)
        fail("write response appeared before its sel cycle");
    }

    if (top_.resp_val && top_.resp_rdy) {
      if (!active_) fail("response completed without an accepted request");
      if (sel_cycles_ != 1u) {
        std::ostringstream msg;
        msg << "accepted request observed " << sel_cycles_
            << " sel cycles (expected exactly one)";
        fail(msg.str());
      }
      active_ = false;
      ++completed_;
    }
  }

  void fail(const std::string &message) {
    errors_.push_back("cycle " + std::to_string(cycle_) + ": " + message);
  }

  Vuart_adapter_tb_top top_;
  bool monitor_ = false;
  bool active_ = false;
  bool active_write_ = false;
  bool response_seen_ = false;
  unsigned sel_cycles_ = 0;
  uint64_t cycle_ = 0;
  uint64_t accept_cycle_ = 0;
  unsigned accepted_ = 0;
  unsigned completed_ = 0;
  std::vector<unsigned> response_latencies_;
  std::vector<std::string> errors_;
};

void no_irq_test(Tester *tester) {
  tester->reset();
  tester->preload_rx(0xA5, 0x3C);  // Both sources would be pending with IRQ enabled.
  for (unsigned addr : {8, 12}) {
    tester->begin_request(false, 0, 0, addr);
    tester->expect(tester->finish_read_with_stall(0) == 0, "IE or IP nonzero before write");
    tester->begin_request(true, 0xffffffff, 15, addr);
    tester->finish_write();
    tester->begin_request(false, 0, 0, addr);
    tester->expect(tester->finish_read_with_stall(0) == 0, "IE or IP changed on write");
  }
  tester->expect(tester->rx_read_pointer() == 0 && tester->tx_write_pointer() == 0,
                 "IE or IP access touched a FIFO");
}

void rx_one_pop_test(Tester *tester) {
  tester->reset();
  tester->preload_rx(0xA5, 0x3C);

  tester->begin_request(false);
  const uint32_t first = tester->finish_read_with_stall(12);
  tester->expect(first == 0xA5u, "first DATA read did not return first RX byte");
  tester->expect(tester->rx_read_pointer() == 1u,
                 "RX double-pop while first response was stalled");

  tester->begin_request(false);
  const uint32_t second = tester->finish_read_with_stall(0);
  tester->expect(second == 0x3Cu, "second DATA read did not return second RX byte");
  tester->expect(tester->rx_read_pointer() == 2u,
                 "two DATA reads did not pop exactly two RX bytes");
}

void tx_full_drop_test(Tester *tester) {
  tester->reset();
  tester->hold_tx_shifter_busy();

  for (unsigned byte = 1; byte <= 16; ++byte) {
    tester->begin_request(true, 0xC0u + byte, 0x1u);
    tester->finish_write();
  }
  tester->expect(tester->tx_fifo_count() == 16u,
                 "first 16 writes did not fill TX FIFO");
  const uint8_t full_write_pointer = tester->tx_write_pointer();
  const uint8_t last_fifo_byte = tester->tx_fifo_byte(15);

  tester->begin_request(true, 0xD1u, 0x1u);
  tester->finish_write();
  tester->expect(tester->accepted() == 17u && tester->completed() == 17u,
                 "not all 17 TX writes completed");
  tester->expect(tester->tx_fifo_count() == 16u,
                 "full TX FIFO count changed on dropped byte 17");
  tester->expect(tester->tx_write_pointer() == full_write_pointer &&
                     tester->tx_fifo_byte(15) == last_fifo_byte,
                 "byte 17 was not silently dropped at TX-full");

  const auto &latencies = tester->response_latencies();
  tester->expect(latencies.size() == 17u, "missing TX write response latency sample");
  if (!latencies.empty()) {
    for (unsigned latency : latencies)
      tester->expect(latency == latencies.front(),
                     "TX-full introduced bus backpressure/response delay");
  }
}

}  // namespace

int main(int argc, char **argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  Tester tester;
  no_irq_test(&tester);
  rx_one_pop_test(&tester);
  tx_full_drop_test(&tester);
  if (!tester.ok()) {
    tester.report_errors();
    return 1;
  }
  std::cout << "PASS UART adapter reads and writes\n";
  return 0;
}
