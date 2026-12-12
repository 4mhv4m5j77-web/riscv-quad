// Press the Arty reset button and read the loader's first line from the TX pin.
#include "Vsoc_top_mcore.h"
#include "../serial_rx.h"
#include <iostream>

int main() {
    Vsoc_top_mcore board;
    SerialRx serial;
    const std::string banner = "riscv-quad uart-loader v2\n";
    const unsigned clocks = 65000000 / 115200;
    board.uart_txd_in = 1;
    for (unsigned cycle = 0; cycle < 100000 + banner.size() * 10 * clocks; ++cycle) {
        board.ck_rst = cycle == 0 || cycle >= 64;
        board.CLK100MHZ = 0;
        board.eval();
        board.CLK100MHZ = 1;
        board.eval();
        if (!board.ck_rst && !board.uart_rxd_out) {
            std::cerr << "FAIL UART transmitted while reset was pressed\n";
            return 1;
        }
        serial.sample(board.uart_rxd_out, cycle, clocks);
        if (serial.bytes.size() == banner.size()) break;
    }
    if (serial.bytes == banner) return 0;
    std::cerr << "FAIL expected loader start message after reset, received '" << serial.bytes << "'\n";
    return 1;
}
