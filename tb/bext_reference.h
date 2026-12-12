// Independent RV32 bit operations and legal instruction encodings.
#ifndef TB_BEXT_REFERENCE_H
#define TB_BEXT_REFERENCE_H
#include <cstdint>
#include <vector>
#include <random>
#include <stdexcept>
namespace bref {
constexpr const char *names[] = {"andn","orn","xnor","clz","ctz","cpop","max","maxu","min","minu",
    "sext.b","sext.h","zext.h","rol","ror","orc.b","rev8","sh1add","sh2add","sh3add","rori"};
inline uint32_t eval(unsigned fn, uint32_t a, uint32_t b) {
  uint32_t out = 0;
  switch (fn) {
    case 0: return a & (b ^ 0xffffffffu);
    case 1: return a | (b ^ 0xffffffffu);
    case 2: return (a & b) | (~a & ~b);
    case 3: for (int i = 31;i>=0 && !((a>>i)&1);--i) ++out;
    return out;
    case 4: for (unsigned i = 0;i<32 && !((a>>i)&1);++i) ++out;
    return out;
    case 5: for (unsigned i = 0;i<32;++i) out+=(a>>i)&1;
    return out;
    case 6: case 8: {
      int64_t sa = int64_t(a)-(a>>31 ? 0x100000000ll:0);
      int64_t sb = int64_t(b)-(b>>31 ? 0x100000000ll:0);
      return (fn == 6 ? sa>=sb : sa<=sb) ? a:b;
    }
    case 7: return a>=b?a:b;
    case 9: return a<=b?a:b;
    case 10: return (a&255) | ((a&128)?0xffffff00:0);
    case 11: return (a&65535) | ((a&32768)?0xffff0000:0);
    case 12: return a%65536;
    case 13: case 14: case 20:
      for (unsigned i = 0;i<32;++i) {
        unsigned target = fn == 13 ? (i+b)%32 : (i+32-b%32)%32;
        out|=((a>>i)&1)<<target;
      } return out;
    case 15: for (unsigned i = 0;i<4;++i) if ((a>>(8*i))%256) out|=255u<<(8*i);
    return out;
    case 16: for (unsigned i = 0;i<4;++i) out|=((a>>(8*i))%256)<<(8*(3-i));
    return out;
    case 17: case 18: case 19: return uint32_t(uint64_t(a)*(1u<<(fn-16))+b);
    default: throw std::runtime_error("bad reference function");
  }
}
inline uint32_t word(unsigned fn, unsigned rd = 3, unsigned rs1 = 1, unsigned rs2 = 2, unsigned amount = 0) {
  const unsigned f7[] = {32, 32, 32, 0, 0, 0, 5, 5, 5, 5, 0, 0, 4, 48, 48, 0, 0, 16, 16, 16, 0};
  const unsigned f3[] = {7, 6, 4, 1, 1, 1, 6, 7, 4, 5, 1, 1, 4, 1, 5, 5, 5, 2, 4, 6, 5};
  const unsigned imm[] = {0, 0, 0, 0x600, 0x601, 0x602, 0, 0, 0, 0, 0x604, 0x605, 0, 0, 0, 0x287, 0x698,
      0, 0, 0, 0x600};
  if (imm[fn]) return ((imm[fn]+(fn == 20?amount:0))<<20)|(rs1<<15)|(f3[fn]<<12)|(rd<<7)|0x13;
  return (f7[fn]<<25)|((fn == 12?0:rs2)<<20)|(rs1<<15)|(f3[fn]<<12)|(rd<<7)|0x33;
}
inline bool legal(uint32_t w) {
  unsigned op = w&127, f3 = (w>>12)&7, f7 = w>>25, imm = w>>20;
  if (op == 0x13) {
    if (f3 == 1) return imm<32 || imm == 0x600 || imm == 0x601 || imm == 0x602 || imm == 0x604 || imm ==
        0x605;
    if (f3 == 5) return imm<32 || (imm>=0x400 && imm<=0x41f) || (imm>=0x600 && imm<=0x61f) || imm ==
        0x287 || imm == 0x698;
    return true;
  }
  if (op != 0x33) return false;
  if (f7 == 0 || f7 == 1 || (f7 == 32 && (f3 == 0 || f3 == 5))) return true;
  for (unsigned f = 0;f<20;++f) if ((word(f)&0xfe00707f) == (w&0xfe00707f) && (word(f)&127) == 0x33)
    if (f != 12 || ((w>>20)&31) == 0) return true;
  return false;
}
inline std::vector<uint32_t> sweep() {
  std::vector<uint32_t> v;
  for (unsigned f7 = 0;f7<128;++f7) for (unsigned f3 = 0;f3<8;++f3)
    v.push_back((f7<<25)|((f7 == 4 && f3 == 4?0:2)<<20)|(1<<15)|(f3<<12)|(3<<7)|0x33);
  for (unsigned r = 1;r<32;++r) v.push_back((4<<25)|(r<<20)|(1<<15)|(4<<12)|(3<<7)|0x33);
  for (unsigned f3:{1, 5}) for (unsigned imm = 0;imm<4096;++imm) v.push_back((imm<<20)|(1<<15)|(f3
      <<12)|(3<<7)|0x13);
  return v;
}
inline std::vector<uint32_t> directed() {
  std::vector<uint32_t> v = {0, ~0u, 0x80000000, 0x7fffffff, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000,
      0xffff, 0x10000, 0x01008000, 0x800001ff, 0xaaaaaaaa, 0x55555555};
  for (unsigned i = 0;i<32;++i) {
    v.push_back(1u<<i);
    v.push_back(~(1u<<i));
    v.push_back(uint32_t((uint64_t(1)<<i)-1));
  }
  return v;
}
}
#endif
