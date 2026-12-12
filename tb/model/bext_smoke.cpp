// Check modeled bit-operation results and illegal encodings under the sanitizer.
#include "../../model/hart.h"
#include "../bext_reference.h"
#include <iostream>
#include <stdexcept>
using namespace mcore;
static void require(bool ok, const char* why) {
  if (!ok) throw std::runtime_error(why);
}
int main() {
  try {
    DirectMem mem;
    Hart h;
    auto run = [&](unsigned fn, uint32_t a, uint32_t b, unsigned rd = 3, unsigned r1 = 1, unsigned r2 = 2) {
      h.reset(0x40);
      h.set_x(r1, a);
      if (r2 != r1) h.set_x(r2, b);
      uint32_t w = bref::word(fn, rd, r1, r2, b%32);
      mem.poke32(0x40, w);
      uint32_t aa = h.x(r1), bb = fn == 20?b%32:h.x(r2);
      auto s = h.step(mem);
      require(s.retired && !s.trapped && h.pc() == 0x44,"B did not retire");
      require(h.x(rd) == (rd?bref::eval(fn, aa, bb):0),"bit instruction produced the wrong value");
      require(h.minstret() == 1 && h.csr(0x301) == 0x40001101,
              "bit instruction changed minstret or misa unexpectedly");
    };
    auto v = bref::directed();
    std::mt19937 rng(0x1ba1bb);
    for (unsigned f = 0;f<21;++f) {
      unsigned count = 0;
      for (auto a:v) for (auto b:v) {
        run(f, a, b);
        ++count;
      }
      for (unsigned s = 0;s<32;++s) for (auto a:v) for (auto high:{0u, 0xffffffe0u}) {
        run(f, a, s|high);
        ++count;
      }
      for (unsigned n = 0;n<4096;++n) {
        uint32_t a = rng(), b = rng();
        run(f, a, b);
        ++count;
      }
      for (auto a:v) for (auto regs:{0u, 1u, 3u}) {
        run(f, a, a, regs, regs, regs);
        ++count;
      }
      std::cout<<"model bit operation "<<bref::names[f]<<" vectors="<<count<<"\n";
    }
    unsigned legal = 0, illegal = 0;
    auto words = bref::sweep();
    for (auto w:{0x6980d19bu, 0x6000d1bbu, 0x0000100fu, 0x6b80d193u, 0x6200d193u}) words.push_back(w);
    for (auto w:words) {
      h.reset(0x40);
      h.set_csr(0x305, 0x100);
      h.set_x(1, 0x8001807f);
      h.set_x(2, 31);
      h.set_x(3, 0x13579bdf);
      mem.poke32(0x40, w);
      auto s = h.step(mem);
      if (bref::legal(w)) {
        require(s.retired && !s.trapped,"legal decode rejected");
        ++legal;
      }
      else {
        require(s.trapped && !s.retired && s.rd == -1 && s.cause == TrapCause::IllegalInst && h.csr(0x342)
                == 2 && h.csr(0x341) == 0x40 && h.csr(0x343) == 0 && h.pc() == 0x100 && h.x(3) == 0x13579bdf
                && h.minstret() == 0,"illegal trap state");
        ++illegal;
      }
    }
    std::cout << "decode words=" << words.size() << " legal=" << legal << " illegal=" << illegal << '\n';
  } catch (const std::exception& e) {
    std::cerr<<"FAIL model-b "<<e.what()<<"\n";
    return 1;
  }
}
