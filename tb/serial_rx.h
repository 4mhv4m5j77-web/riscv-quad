// Decode 8N1 frames from the TX pin at the configured number of clocks per bit.
#pragma once
#include <cstdint>
#include <deque>
#include <stdexcept>
#include <string>

class SerialRx {
 public:
  void sample(bool tx, uint64_t cycle, unsigned clocks) {
    if (bit_ < 0) {
      if (tx) return;
      bit_ = 0;
      byte_ = 0;
      next_ = cycle + clocks / 2;
    } else if (cycle == next_) {
      if (bit_ == 0 && tx) throw std::runtime_error("UART start bit changed early");
      if (bit_ >= 1 && bit_ <= 8) byte_ |= unsigned(tx) << (bit_ - 1);
      if (bit_ == 9) {
        if (!tx) throw std::runtime_error("UART framing error");
        bytes.push_back(static_cast<char>(byte_));
        bit_ = -1;
      } else {
        ++bit_;
        next_ += clocks;
      }
    }
  }
  bool busy() const { return bit_ >= 0; }
  std::string bytes;

 private:
  int bit_ = -1;
  unsigned byte_ = 0;
  uint64_t next_ = 0;
};

// Predict status from accepted UART writes, FIFO capacity and clocks per frame.
class UartStatus {
 public:
  void sample(uint64_t cycle, unsigned clocks, bool fire, unsigned addr, unsigned strobe,
              bool received = false) {
    const bool idle = cycle >= idle_cycle_;
    const bool full = queued_ == 16;
    const bool start = idle && queued_;
    if (fire) {
      if (addr / 4 == 0 && strobe && !full) ++queued_;
      if (addr / 4 == 1 && !strobe)
        reads_.push_back((!received << 1) | unsigned(full) | ((idle && !queued_) << 2));
    }
    if (start) {
      --queued_;
      idle_cycle_ = cycle + 10 * clocks + 1;
    }
  }

  bool tx_empty() const { return !queued_; }
  bool empty() const { return reads_.empty(); }
  uint32_t read() {
    if (empty()) throw std::runtime_error("UART status returned without a bus request");
    const uint32_t result = reads_.front();
    reads_.pop_front();
    return result;
  }

 private:
  unsigned queued_ = 0;
  uint64_t idle_cycle_ = 0;
  std::deque<uint32_t> reads_;
};
