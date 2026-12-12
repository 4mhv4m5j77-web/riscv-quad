// A plain simulator for the chip: load an ELF file, run it, print what it sends to the serial port. With --keyboard, what you
// type goes to the serial port too, until you press Ctrl-]. Compiled with ONE_CORE, it simulates the one-core version
// (rtl/soc/soc_single.v) instead.
//
// It checks nothing. The tests in tb/ are what compare the chip with the reference model.
//
// The whole chip is simulated clock by clock from the Verilog in rtl/, with three shortcuts: the program is written
// straight into memory instead of arriving over the serial line; the memory behind the caches is a fast block of RAM, not
// the board's DDR3, so a cycle count from here is lower than the board's; and the serial port sends a bit every 16 clock
// cycles, not the board's 564, so what the chip prints comes out sooner. What you type still arrives no faster than on
// the board: one letter every 5,640 cycles, ten bits at 115200 baud and 65 MHz.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <poll.h>
#include <termios.h>
#include <unistd.h>

#ifdef ONE_CORE
#include "Vsoc_single.h"
#include "Vsoc_single___024root.h"
using Chip = Vsoc_single;
using Insides = Vsoc_single___024root;
#define BOOT_RAM soc_single__DOT__u_bootram__DOT__mem
#define DDR3 soc_single__DOT__g_ddrwin__DOT__u_ddrwin__DOT__mem
#else
#include "Vsoc_mcore.h"
#include "Vsoc_mcore___024root.h"
using Chip = Vsoc_mcore;
using Insides = Vsoc_mcore___024root;
#define BOOT_RAM soc_mcore__DOT__u_bootram__DOT__mem
#define DDR3 soc_mcore__DOT__g_ddrwin__DOT__u_ddrwin__DOT__mem
#endif
#include "verilated.h"

namespace {

constexpr uint32_t kBootBytes = 16 * 1024;
constexpr uint32_t kDdrBase = 0x40000000;
constexpr uint32_t kDdrBytes = SIM_DDR_LINES * 16;
constexpr uint64_t kLetterCycles = 5640;  // a typed letter on the board's serial line

[[noreturn]] void die(const std::string &why) {
  std::fprintf(stderr, "sim: %s\n", why.c_str());
  std::exit(2);
}

// Put one byte where the program expects it.
void store(Insides *chip, uint32_t addr, uint8_t value) {
  uint32_t *line;
  if (addr < kBootBytes) {
    line = chip->BOOT_RAM[addr / 16].data();
  } else if (addr >= kDdrBase && addr - kDdrBase < kDdrBytes) {
    line = chip->DDR3[(addr - kDdrBase) / 16].data();
  } else {
    die("the program does not fit in the simulated memory");
  }
  const unsigned word = addr / 4 % 4, shift = addr % 4 * 8;
  line[word] = (line[word] & ~(0xffu << shift)) | uint32_t(value) << shift;
}

void load_elf(Insides *chip, const char *path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) die(std::string("cannot open ") + path);
  const std::vector<uint8_t> f{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  auto get = [&](size_t at, unsigned bytes) {
    if (at + bytes > f.size()) die("the ELF file is cut short");
    uint32_t v = 0;
    for (unsigned i = 0; i < bytes; i++) v |= uint32_t(f[at + i]) << 8 * i;
    return v;
  };
  if (f.size() < 52 || std::memcmp(f.data(), "\x7f" "ELF\x01\x01", 6)) die("not a 32-bit little-endian ELF file");
  for (uint32_t i = 0; i < get(44, 2); i++) {
    const size_t ph = get(28, 4) + size_t(i) * get(42, 2);
    if (get(ph, 4) != 1) continue;  // PT_LOAD only
    const uint32_t offset = get(ph + 4, 4), addr = get(ph + 12, 4), filesz = get(ph + 16, 4), memsz = get(ph + 20, 4);
    for (uint32_t b = 0; b < memsz; b++) store(chip, addr + b, b < filesz ? get(offset + b, 1) : 0);
  }
  // The cores start at address 0. If the program starts elsewhere, put a jump there.
  if (const uint32_t entry = get(24, 4)) {
    const uint64_t jump = ((entry + 0x800) & 0xfffff000) | 0x2b7         // lui t0, the upper 20 bits
                        | uint64_t(entry << 20 | 0x28067) << 32;         // jalr x0, the lower 12 bits(t0)
    for (unsigned i = 0; i < 8; i++) store(chip, i, jump >> 8 * i);
  }
}

// The keyboard, a letter at a time: no echo, no line editing, no Ctrl-C. The program on the chip does those.
termios terminal;

void use_keyboard() {
  if (tcgetattr(0, &terminal)) return;  // not a terminal, so nothing to change
  std::atexit([] { tcsetattr(0, TCSANOW, &terminal); });
  termios raw = terminal;
  raw.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
  raw.c_iflag &= ~(ICRNL | IXON);
  tcsetattr(0, TCSANOW, &raw);
}

// The next letter, or -1 if none is waiting.
int typed() {
  pollfd keyboard{0, POLLIN, 0};
  unsigned char letter;
  return poll(&keyboard, 1, 0) > 0 && read(0, &letter, 1) == 1 ? letter : -1;
}

}  // namespace

int main(int argc, char **argv) {
  uint64_t limit = 1000000000;
  bool keyboard = false;
  const char *elf = nullptr;
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--max-cycles") && i + 1 < argc) limit = std::strtoull(argv[++i], nullptr, 0);
    else if (!std::strcmp(argv[i], "--keyboard")) keyboard = true, limit = UINT64_MAX;
    else if (argv[i][0] != '-' && !elf) elf = argv[i];
    else elf = nullptr, i = argc;
  }
  if (!elf) die("usage: sim [--keyboard] [--max-cycles N] program.elf");

  Chip top;
  top.clk = 0;
  top.rst = 1;
  top.uart_rx = 1;
  top.eval();
  load_elf(top.rootp, elf);
  if (keyboard) use_keyboard();

  // The serial line, read as a terminal would: wait for a start bit, then sample eight bits in their middles.
  int bit = -1, wait = 0, letter = 0;
  unsigned sending = 0;  // the rest of a typed letter: start bit, eight bits, stop bit, and a 1 above them
  uint64_t next_key = 0;  // when to look for the next letter
  bool exited = false;
  uint64_t exit_cycle = 0, stop = limit;
  for (uint64_t cycle = 0; cycle < stop; cycle++) {
    top.rst = cycle < 8;
    top.clk = 1;
    top.eval();
    top.clk = 0;
    top.eval();

    if (bit < 0 && !top.uart_tx) bit = 0, wait = SIM_UART_DIV + SIM_UART_DIV / 2, letter = 0;
    if (bit >= 0 && --wait == 0) {
      wait = SIM_UART_DIV;
      if (bit < 8) {
        letter |= top.uart_tx << bit++;
      } else {
        std::putchar(letter);
        std::fflush(stdout);
        bit = -1;
      }
    }

    if (keyboard && cycle % SIM_UART_DIV == 0) {
      if (sending > 1) sending >>= 1;
      if (sending <= 1 && cycle >= next_key) {
        const int key = typed();
        if (key == ']' - '@') break;  // Ctrl-]
        if (key >= 0) sending = 0x600 | key << 1;
        next_key = cycle + (key >= 0 ? kLetterCycles : 1024);
      }
      top.uart_rx = !sending || sending & 1;
    }

    // A program ends by writing the SIM_EXIT register. Run on until the serial port has sent its last letters.
    if (top.sim_exit_val && !exited) {
      exited = true;
      exit_cycle = cycle;
      stop = cycle + 20 * 10 * SIM_UART_DIV;
    }
  }
  if (!exited && keyboard) return 0;
  if (!exited) die("the program was still running after " + std::to_string(limit) + " clock cycles");
  std::fprintf(stderr, "sim: %llu clock cycles\n", static_cast<unsigned long long>(exit_cycle));
  return static_cast<int>(top.sim_exit_code);
}
