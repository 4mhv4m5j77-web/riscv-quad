// Check the combinational Zba and Zbb results against independent bit operations.
#include "Vbext.h"
#include "bext_reference.h"
#include <iostream>
int main(int argc, char** argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  Vbext top;
  std::mt19937 rng(0xbba123);
  auto check = [&](unsigned f, uint32_t a, uint32_t b) {
    top.fn = f;
    top.in0 = a;
    top.in1 = b;
    top.lt = (int64_t(a)-(a>>31?0x100000000ll:0))<(int64_t(b)-(b>>31?0x100000000ll:0));
    top.ltu = a<b;
    top.eval();
    auto want = bref::eval(f, a, b);
    if (top.out != want) {
      std::cerr<<"FAIL bext fn="<<bref::names[f]<<" a="<<std::hex<<a<<" b="<<b<<" got="<<top.out
        <<" expected="<<want<<"\n";
      return false;
    }
    return true;
  };
  auto v = bref::directed();
  unsigned total = 0;
  for (unsigned f = 0;f<20;++f) {
    unsigned count = 0;
    for (auto a:v) for (auto b:v) {
      if (!check(f, a, b)) return 1;
      ++count;
    }
    for (unsigned s = 0;s<32;++s) for (auto a:v) for (auto hi:{0u, 0xffffffe0u}) {
      if (!check(f, a, s|hi)) return 1;
      ++count;
    }
    for (unsigned n = 0;n<4096;++n) {
      uint32_t a = rng(), b = rng();
      if (!check(f, a, b)) return 1;
      ++count;
    }
    std::cout<<"bit operation"<<bref::names[f]<<" vectors="<<count<<"\n";
    total+=count;
  }
  std::cout<<"PASS unit-bext functions=20 vectors="<<total<<" seed=12296483\n";
}
