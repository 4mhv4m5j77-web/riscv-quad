// Check fresh and stale instruction fetches across a branch redirect.
#include "Vcore_cache_tb.h"
#include "verilated.h"
#include <fstream>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <cstdint>
static void need(bool ok, const char* why) {
  if (!ok) throw std::runtime_error(why);
}
int main(int argc, char**argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  try {
    need(argc>=2,"missing assembled image");
    std::ifstream in(argv[1], std::ios::binary);
    std::vector<unsigned char> image((std::istreambuf_iterator<char>(in)), {});
    need(image.size()>=76,"short assembled image");
    auto word = [&](unsigned a) {
      uint32_t v = 0;
      for (unsigned j = 0;j<4;++j)if (a+j<image.size())v|=uint32_t(image[a+j])<<(8*j);
      return v;
    };
    for (bool stale:{false, true}) {
      Vcore_cache_tb d;
      auto tick = [&]() {
        d.clk = 1;
        d.eval();
        d.clk = 0;
        d.eval();
      };
      d.rst = 1;
      d.clk = 0;
      d.block_req = 0;
      d.block_resp = 0;
      d.mqr = 1;
      d.mrv = 0;
      d.drv = 0;
      for (unsigned i = 0;i<4;++i)tick();
      d.rst = 0;
      bool mem = false, data = false, armed = false, redirected = false, stale_accepted = false;
      unsigned delay = 0, after_stale = 0, commits = 0, w_redirect = 0, w_target = 0, locks = 0, drops = 0;
      uint32_t line = 0;
      const unsigned pcs[] = {0, 4, 8, 64, 68};
      for (unsigned cyc = 0;cyc<1000;++cyc) {
        d.mrv = mem;
        for (unsigned j = 0;j<4;++j)d.mdata[j] = word(line*16+4*j);
        d.drv = data && delay == 0;
        d.eval();
        // Release the stalled request when the core redirects.
        if (stale && d.redirect) {
          d.block_req = 0;
          d.eval();
        }
        bool iq = d.iqv && d.iqr, ir = d.irv && d.irr, mq = d.mqv && d.mqr, mr = d.mrv && d.mrr;
        bool dq = d.dqv, dr = d.drv && d.drr;
        if (d.iqv && !d.iqr)++locks;
        need(d.scratch == 0,"wrong-path CSR side effect");
        if (dq) {
          need(d.dop == 0 && d.da == 0x40000000,"wrong-path memory side effect");
          need(!data,"duplicate data accept");
        }
        if (d.cv) {
          need(commits<5 && d.pc == pcs[commits],"wrong-path or missing commit");
          need(d.inst == word(d.pc),"retired instruction differs from the program");
          if (d.pc == 64)need(d.cw && d.rd == 28 && d.wd == 123,"target did not execute");
          if (d.pc == 68)need(d.cw && d.rd == 29 && d.wd == 124,"target result lost");
          ++commits;
        }
        if (ir && d.resp_wrong)++drops;
        if (d.redirect)redirected = true;
        if (!stale && d.redirect && ir && iq && d.cache_state == 10) {
          need(d.resp_wrong && !d.accept_wrong && d.ia == 64,
               "redirect did not drop the old reply and accept the target at address 64");
          ++w_redirect;
        }
        if (stale && iq && d.accept_wrong) {
          need(d.locked && d.ia == 12,"stale offer changed");
          stale_accepted = true;
        }
        if (redirected && iq && d.ia == 64 && d.cache_state == 10) ++w_target;
        uint32_t accepted_addr = d.ia;
        bool wrong = d.accept_wrong;
        bool arm = ir && d.fpc == 8;
        tick();
        if (iq) {
          need(d.fpend && d.fpc == accepted_addr,"new fetch was lost when the old reply arrived");
          need(bool(d.fdrop) == wrong, wrong
               ?"stale fetch was not marked for discard":"new branch target was marked for discard");
        }
        if (mr)mem = false;
        if (mq) {
          need(!d.mqwe,"I-cache wrote memory");
          mem = true;
          line = d.ma;
        }
        if (dr)data = false;
        if (dq) {
          data = true;
          delay = 20;
        }
        if (data && delay)--delay;
        // Stall the next fetch before accepting the response that brings in the branch.
        if (arm) {
          armed = true;
          if (!stale)d.block_resp = 1;
        }
        if (stale && !armed && d.irv && d.fpc == 8) {
          d.block_req = 1;
        }
        if (!stale && redirected)d.block_resp = 0;
        if (stale && stale_accepted) {
          d.block_resp = (after_stale++<3);
        }
        if (commits == 5) {
          need(drops>0,"response drop case missing");
          if (stale)need(locks == 22 && stale_accepted && w_target == 1,"stale redirect timing mismatch");
          else need(!locks && w_redirect == 1 && w_target == 1,
                    "test missed a redirect during a cache reply in state W");

          break;
        }
        need(cyc != 999,"redirect timeout");
      }
    }
    return 0;
  } catch (const std::exception &e) {
    std::cerr<<"FAIL core-cache: "<<e.what()<<"\n";
    return 1;
  }
}
