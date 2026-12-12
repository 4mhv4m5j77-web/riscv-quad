// Each accepted read keeps its old value while the bus offers the next transaction.
#include "interrupt_devices.h"
#ifdef MSIP
#include "Vmsip.h"
using Device = Vmsip;
constexpr unsigned base = 0x300, bit = 3;
#else
#include "Vmtimer.h"
using Device = Vmtimer;
constexpr unsigned base = 0x200, bit = 7;
#endif
#include <cstdio>
#include <stdexcept>

struct Bench {
  Device d;
  mcore::InterruptDevices ref;
  bool pending = false, reading = false;
  unsigned response = 0, cycle = 0;

  void check() {
    if (d.resp_val != pending || d.req_rdy == pending ||
        (pending && reading && d.resp_rdata != response))
      throw std::runtime_error("response or ready");
    for (unsigned h = 0; h < 4; ++h)
      if (((d.irq >> h) ^ (ref.levels(h) >> bit)) & 1) throw std::runtime_error("interrupt level");
  }
  void tick() {
    d.clk = 0;
    d.eval();
    if (cycle) check();
    bool accept = d.req_val && !pending;
    if (d.rst) {
      pending = false;
      ref = {};
    } else {
      if (d.resp_rdy) pending = false;
      if (accept) {
        pending = true;
        reading = !d.req_we;
        response = ref.read(base + d.req_addr);
      }
      ref.tick(base + d.req_addr, d.req_wdata, accept && d.req_we ? d.req_wstrb : 0);
    }
    d.clk = 1;
    d.eval();
    ++cycle;
    check();
  }
  void request(unsigned addr, unsigned lanes = 0, unsigned data = 0, bool write = false) {
    d.req_val = 1;
    d.req_addr = addr;
    d.req_we = write || lanes != 0;
    d.req_wstrb = lanes;
    d.req_wdata = data;
    d.resp_rdy = 0;
    if (pending) {
      tick();
      tick();
      d.resp_rdy = 1;
      tick();
    }
    tick();
  }
  void run() {
    d.rst = 1;
    tick();
    d.rst = 0;
    for (unsigned addr = 0; addr < 256; ++addr) {
      request(addr);
      for (unsigned mask = 0; mask < 16; ++mask) {
        request(addr, mask, (0x94f357b1u * (addr + mask)) ^ (mask >> 1), true);
        request(addr);
      }
    }
    // Alarm 2 equals the first clock after the low half wraps.
    request(16, 15, 0);
    request(20, 15, 1);
    request(0x84, 15, 0);
    request(0x80, 15, 0xfffffffc);
    for (unsigned n = 0; n < 8; ++n) request(0x84);
    request(0, 15, 1);
    request(0);
    d.rst = 1;
    tick();
    d.rst = 0;
    for (unsigned addr = 0; addr < 256; addr += 4) request(addr);
  }
};

int main() {
  Verilated::threadContextp()->threads(1);
  Bench bench;
  try { bench.run(); }
  catch (const std::exception &e) {
    std::fprintf(stderr, "FAIL cycle %u offset %02x: %s\n", bench.cycle, bench.d.req_addr, e.what());
    return 1;
  }
}
