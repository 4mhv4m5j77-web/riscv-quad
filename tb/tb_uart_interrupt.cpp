// Drive serial frames through the adapter. Hold each response while offering another request.
#include "Vuart_adapter_tb_top.h"
#include "serial_rx.h"
#include <stdexcept>
#include <cstdio>

struct Bench {
  Vuart_adapter_tb_top d;
  unsigned cycle = 0;
  SerialRx serial;
  void check(bool ok, const char *what) {
    if (!ok) throw std::runtime_error(what);
  }
  void tick() {
    d.clk = 0;
    d.eval();
    d.clk = 1;
    d.eval();
    if (!d.rst) serial.sample(d.tx, cycle, 8);
    ++cycle;
  }
  void reset() {
    serial = {};
    d.rst = 1;
    d.rx = 1;
    d.req_val = d.resp_rdy = 0;
    tick();
    d.rst = 0;
    tick();
    check(!d.irq && !d.resp_val && d.req_rdy, "reset");
  }
  unsigned bus(unsigned addr, unsigned lanes = 0, unsigned data = 0, bool write = false) {
    d.req_val = 1;
    d.req_addr = addr;
    d.req_wstrb = lanes;
    d.req_we = write || lanes != 0;
    d.req_wdata = data;
    for (unsigned i = 0; i < 8 && !d.req_rdy; ++i) tick();
    check(d.req_rdy, "request timeout");
    tick();
    d.req_addr = 8;
    d.req_we = d.req_wstrb = 1;
    d.req_wdata = ~data;
    for (unsigned i = 0; i < 8 && !d.resp_val; ++i) tick();
    unsigned result = d.resp_rdata;
    for (unsigned i = 0; i < 3; ++i) {
      check(d.resp_val && !d.req_rdy && d.resp_rdata == result, "stalled response");
      tick();
    }
    d.req_val = 0;
    d.resp_rdy = 1;
    tick();
    d.resp_rdy = 0;
    return result;
  }
  void send(unsigned byte) {
    unsigned frame = 512 | (byte << 1);
    for (unsigned bit = 0; bit < 10; ++bit) {
      d.rx = (frame >> bit) & 1;
      for (unsigned i = 0; i < 8; ++i) tick();
    }
  }
  void run() {
    reset();
    for (unsigned addr = 0; addr < 16; ++addr) {
      const unsigned idle[] = {0, 6, 0, 2};
      for (unsigned lanes = 0; lanes < 16; ++lanes) {
        reset();
        unsigned data = 0x81 + lanes;
        check(bus(addr) == idle[addr / 4], "UART offset after reset");
        bus(addr, lanes, data, true);
        for (unsigned i = 0; i < 90; ++i) tick();
        unsigned ie = addr / 4 == 2 && (lanes & 1) ? data & 3 : 0;
        check(bus(8) == ie && bus(4) == 6 && bus(12) == 2, "UART register after write");
        std::string bytes = addr / 4 == 0 && lanes ? std::string(1, char(data)) : "";
        check(serial.bytes == bytes, "UART transmit byte or register alias");
      }
    }
    for (unsigned ie = 0; ie < 4; ++ie) {
      for (unsigned lanes = 1; lanes < 16; ++lanes) {
        bus(8, 1, ie ^ 3);
        bus(8, lanes, 0xfffffffc | ie);
        unsigned enabled = lanes & 1 ? ie : ie ^ 3;
        check(bus(8) == enabled && d.irq == !!(enabled & 2), "interrupt enables");
      }
      bus(12, 15, 1);
      check(bus(12) == 2 && bus(4) == 6, "idle transmitter");
      send(0x39);
      send(0x82);
      check(bus(12) == 3 && d.irq == !!ie, "receive and transmit pending");
      bus(0, 1, 0x55);
      bus(0, 1, 0xaa);
      check(bus(12) == 1 && d.irq == !!(ie & 1), "second byte queued");
      check(bus(0) == 0x39 && bus(0) == 0x82 && bus(0) == 0, "received bytes");
      check(bus(12) == 0 && !d.irq, "both sources clear");
      while (bus(12) == 0 && cycle < 100000) {}
      check(bus(12) == 2 && !(bus(4) & 4) && d.irq == !!(ie & 2), "last byte in shifter");
      reset();
    }
  }
};

int main() {
  Verilated::threadContextp()->threads(1);
  Bench bench;
  try { bench.run(); }
  catch (const std::exception &e) {
    std::fprintf(stderr, "FAIL UART cycle %u: %s\n", bench.cycle, e.what());
    return 1;
  }
}
