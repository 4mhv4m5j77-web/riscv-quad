// Drive independent core and memory clocks and check DDR bridge transactions.
#include "Vddr3_bridge.h"
#include "Vddr3_bridge___024root.h"
#include <verilated.h>

#include <array>
#include <cstdint>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using Line = std::array<uint32_t, 4>;

Line pattern(uint32_t tag) {
  return {0x11110000u ^ tag, 0x22220000u ^ tag,
          0x33330000u ^ tag, 0x44440000u ^ tag};
}

class Tb {
 public:
  Tb() {
    d_.clk = 0; d_.ui_clk = 0; d_.rst = 1;
    d_.fifo_rst_c_n = 0; d_.fifo_rst_u_n = 0;
    d_.req_val = 0; d_.req_we = 0; d_.req_addr = 0;
    d_.resp_rdy = 0; d_.mp_ready = 0; d_.mp_rvalid = 0;
    d_.mp_rline[0] = d_.mp_rline[1] = d_.mp_rline[2] = d_.mp_rline[3] = 0;
    d_.eval();
  }

  void reset() {
    d_.rst = 1; d_.fifo_rst_c_n = 0; d_.fifo_rst_u_n = 0;
    for (int i = 0; i < 3; ++i) { core(); ui(); }
    d_.rst = 0; d_.fifo_rst_c_n = 1; d_.fifo_rst_u_n = 1;
    for (int i = 0; i < 4; ++i) { core(); ui(); }
    check(!d_.resp_val, "response survived reset");
  }

  void core() { d_.clk = 0; d_.eval(); d_.clk = 1; d_.eval(); }
  void ui() { d_.ui_clk = 0; d_.eval(); d_.ui_clk = 1; d_.eval(); }
  bool req_ready() const { return d_.req_rdy; }

  void set_req(bool we, uint32_t addr, const Line &line) {
    d_.req_val = 1; d_.req_we = we; d_.req_addr = addr >> 4;
    for (int i = 0; i < 4; ++i) d_.req_wline[i] = line[i];
    d_.eval();
  }
  void clear_req() { d_.req_val = 0; d_.eval(); }

  void accept_req(bool we, uint32_t addr, const Line &line) {
    set_req(we, addr, line);
    for (int i = 0; i < 20 && !d_.req_rdy; ++i) core();
    check(d_.req_rdy, "request did not become ready");
    check(!d_.resp_val, "response was combinational with request");
    core();
    d_.req_val = 0; d_.eval();
    if (we) check(d_.resp_val, "write response was not registered");
  }

  void consume_write_response(unsigned stall = 0) {
    for (unsigned i = 0; i < stall; ++i) {
      check(d_.resp_val && !d_.req_rdy, "write response did not hold under backpressure");
      core();
    }
    d_.resp_rdy = 1; core(); d_.resp_rdy = 0; d_.eval();
    check(!d_.resp_val, "write response did not clear after handshake");
  }

  void wait_mp(uint32_t addr, bool we, const Line &line) {
    for (int i = 0; i < 16 && !d_.mp_valid; ++i) ui();
    check(d_.mp_valid, "queued command did not reach UI side");
    check(bool(d_.mp_we) == we, "mp_we mismatch");
    check(d_.mp_line == ((addr >> 4) & 0xffffffu), "mp_line mismatch");
    check(d_.mp_wen == (we ? 0xffffu : 0u), "mp_wen polarity mismatch");
    for (int i = 0; i < 4; ++i)
      check(d_.mp_wline[i] == line[i], "mp_wline mismatch");
  }

  void split_accept_write(uint32_t addr, const Line &line,
                          unsigned cmd_stall, unsigned wdf_stall) {
    wait_mp(addr, true, line);
    bool cmd_seen = false, wdf_seen = false;
    for (unsigned epoch = 0; !(cmd_seen && wdf_seen); ++epoch) {
      check(epoch < 32, "split app acceptance timed out");
      const bool app_rdy = epoch >= cmd_stall;
      const bool app_wdf_rdy = epoch >= wdf_stall;
      if (app_rdy) cmd_seen = true;
      if (app_wdf_rdy) wdf_seen = true;
      d_.mp_ready = cmd_seen && wdf_seen;
      ui();
      if (!(cmd_seen && wdf_seen)) {
        check(d_.mp_valid, "command changed while app halves were stalled");
        check(d_.mp_line == ((addr >> 4) & 0xffffffu), "address changed under app stall");
      }
    }
    d_.mp_ready = 0; d_.eval();
  }

  void accept_read_cmd(uint32_t addr, const Line &request_line) {
    wait_mp(addr, false, request_line);
    d_.mp_ready = 1; ui(); d_.mp_ready = 0; d_.eval();
  }

  void return_read(const Line &line, unsigned ui_stall, unsigned core_stall) {
    for (unsigned i = 0; i < ui_stall; ++i) ui();
    for (int i = 0; i < 4; ++i) d_.mp_rline[i] = line[i];
    d_.mp_rvalid = 1;
    for (int i = 0; i < 16 && !d_.mp_rrdy; ++i) ui();
    check(d_.mp_rrdy, "response FIFO never became ready");
    ui(); d_.mp_rvalid = 0; d_.eval();
    for (int i = 0; i < 20 && !d_.resp_val; ++i) core();
    check(d_.resp_val, "read response did not cross to core");
    for (int i = 0; i < 4; ++i) check(d_.resp_rline[i] == line[i], "read data mismatch");
    for (unsigned i = 0; i < core_stall; ++i) {
      check(d_.resp_val && !d_.req_rdy, "read response did not hold under backpressure");
      for (int w = 0; w < 4; ++w) check(d_.resp_rline[w] == line[w], "read response changed");
      core();
    }
    d_.resp_rdy = 1; core(); d_.resp_rdy = 0; d_.eval();
  }

  void stage_backpressured_read(const Line &line) {
    for (int i = 0; i < 4; ++i) d_.mp_rline[i] = line[i];
    d_.mp_rvalid = 1;
    for (int i = 0; i < 16 && !d_.mp_rrdy; ++i) ui();
    check(d_.mp_rrdy, "response FIFO never became ready");
    ui(); d_.mp_rvalid = 0; d_.eval();
    for (int i = 0; i < 20 && !d_.resp_val; ++i) core();
    check(d_.resp_val, "read response did not reach backpressured core port");
    check(!d_.req_rdy, "bridge accepted another request while its response was stalled");
  }

  void fifo_inhibit_probe() {
    const Line x = pattern(0xf00u);
    d_.fifo_rst_c_n = 0; d_.rst = 0; set_req(true, 0x4000f000u, x);
    for (int i = 0; i < 4; ++i) {
      check(!d_.req_rdy, "bridge accepted a command during FIFO reset");
      core();
      check(!d_.resp_val, "clearing-FIFO request produced a response");
    }
    d_.req_val = 0; d_.fifo_rst_c_n = 1; d_.eval();
  }

  void warm_reset() {
    d_.req_val = 0; d_.resp_rdy = 0; d_.mp_ready = 0; d_.mp_rvalid = 0;
    // Either clock domain losing calibration resets both sides of the FIFO.
    d_.fifo_rst_c_n = 0; d_.fifo_rst_u_n = 0;
    d_.eval();
    check(!d_.req_rdy, "request ready remained high during warm FIFO reset");
    core(); ui();
    d_.fifo_rst_c_n = 0; d_.fifo_rst_u_n = 0; d_.eval();
    for (int i = 0; i < 2; ++i) { core(); ui(); }
    d_.fifo_rst_c_n = 1; d_.fifo_rst_u_n = 1;
    for (int i = 0; i < 4; ++i) { core(); ui(); }
    check(!d_.resp_val && !d_.mp_valid, "warm reset left stale bridge state");
  }

  static void check(bool ok, const std::string &why) {
    if (!ok) throw std::runtime_error(why);
  }

 private:
  Vddr3_bridge d_;
};

}  // namespace

int main(int argc, char **argv) {
  try {
    Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
    Tb t;
    t.reset();
    t.fifo_inhibit_probe();

    // Fill the four command slots without advancing the memory clock. The fifth write must wait.
    std::deque<std::pair<uint32_t, Line>> queued;
    for (unsigned i = 0; i < 4; ++i) {
      const uint32_t a = 0x40001000u + i * 0x1000u;  // intervening I$/D$-like lines
      const Line l = pattern(i);
      t.accept_req(true, a, l); t.consume_write_response(i == 0 ? 3 : 0);
      queued.push_back({a, l});
    }
    t.set_req(true, 0x40006000u, pattern(6));
    for (int i = 0; i < 3; ++i) {
      Tb::check(!t.req_ready(), "full command FIFO accepted a fifth entry");
      t.core();
    }
    t.clear_req();

    unsigned split = 0;
    while (!queued.empty()) {
      const auto item = queued.front(); queued.pop_front();
      t.split_accept_write(item.first, item.second,
                           split & 1u ? 5u : 1u, split & 1u ? 1u : 5u);
      ++split;
      for (int i = 0; i < 3; ++i) t.core();
    }

    // Read the first line after several other writes to check that commands stayed in order.
    const uint32_t same = 0x40008000u;
    const Line same_data = pattern(0x88u);
    t.accept_req(true, same, same_data); t.consume_write_response();
    t.split_accept_write(same, same_data, 3, 0);
    const uint32_t intervening = 0x40009000u;
    const Line intervening_data = pattern(0x99u);
    t.accept_req(true, intervening, intervening_data); t.consume_write_response();
    t.split_accept_write(intervening, intervening_data, 0, 4);
    const Line read_payload{};
    t.accept_req(false, same, read_payload);
    t.set_req(true, 0x4000a000u, pattern(0xaau));
    for (int i = 0; i < 4; ++i) {
      Tb::check(!t.req_ready(), "read-pending bridge accepted a second request");
      t.core();
    }
    t.clear_req();
    t.accept_read_cmd(same, read_payload);
    t.return_read(same_data, 4, 7);

    // Reset with a write queued, a read pending, and a read response waiting.
    t.accept_req(true, 0x4000b000u, pattern(0xbbu));
    t.consume_write_response();                    // posted write still queued
    t.warm_reset();

    t.accept_req(false, 0x4000c000u, read_payload); // read pending
    t.warm_reset();

    t.accept_req(false, 0x4000d000u, read_payload);
    t.accept_read_cmd(0x4000d000u, read_payload);
    t.stage_backpressured_read(pattern(0xddu));     // response backpressured
    t.warm_reset();


    return 0;
  } catch (const std::exception &e) {
    std::cerr << "FAIL unit-ddr-bridge: " << e.what() << '\n';
    return 1;
  }
}
