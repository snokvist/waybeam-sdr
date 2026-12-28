// SPDX-License-Identifier: GPL-2.0-only
// A PCIe MT7922 or MT7921 under card.cpp, through devourer's src/mt7921 (vfio-pci) instead of the kernel module: registers, the boot ROM, and
// the thread that empties the card's event ring.
#pragma once

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <memory>
#include <string>
#include <sys/prctl.h>
#include <thread>
#include <unistd.h>

#include "mt7921/Chip.h"
#include "mt7921/Mt7921PciIds.h"
#include "mt7921/PcieBus.h"

#include "logger.h"

namespace wsdr {
void raise_worker_priority(); // receiver.cpp

struct PcieLink {
  // An event of 8 KiB takes 5 entries: 2048 hold 3.3 MB, 10 ms at 320 MB/s. (The kernel module: 512, looked at every 0.1 ms.)
  static constexpr uint32_t kEvents = 2048;
  std::unique_ptr<mt7921::PcieBus> own;
  mt7921::PcieBus &bus;
  mt7921::Chip chip{bus};
  const unsigned id; // before the first start the chip may be asleep, so by its PCI id
  std::atomic<bool> closing{false};
  std::thread thread;

  PcieLink(const std::string &bdf, const Logger_t &log) : PcieLink(std::make_unique<mt7921::PcieBus>(bdf, kEvents), bdf, log) {}
  PcieLink(std::unique_ptr<mt7921::PcieBus> b, const std::string &bdf, const Logger_t &log) : own(std::move(b)), bus(*own), id(mt7921::pci_chip_at(bdf) == mt7921::PciChip::Mt7922 ? 0x7922 : 0x7961) {
    mt7921::set_log([log](char level, const char *text) {
      level == 'E' ? log->error("{}", text) : level == 'W' ? log->warn("{}", text) : log->info("{}", text);
    });
  }
  ~PcieLink() {
    finish();
    mt7921::set_log(nullptr);
  }
  void finish() {
    closing = true;
    if (thread.joinable())
      thread.join();
    bus.stop();
  }

  // Another program has it, or the guard of a dead one is still putting it in order: waits for that
  static void wait_free(const std::string &bdf, std::chrono::milliseconds most) {
    char to[256];
    const ssize_t n = readlink(("/sys/bus/pci/devices/" + bdf + "/iommu_group").c_str(), to, sizeof to - 1);
    if (n <= 0)
      return; // (open() says so)
    to[n] = 0;
    const std::string group = "/dev/vfio/" + std::string(std::strrchr(to, '/') ? std::strrchr(to, '/') + 1 : to);
    for (const auto end = std::chrono::steady_clock::now() + most;; std::this_thread::sleep_for(std::chrono::milliseconds(50))) {
      const int fd = ::open(group.c_str(), O_RDWR | O_CLOEXEC);
      const int e = errno;
      if (fd >= 0)
        close(fd);
      if (fd >= 0 || e != EBUSY || std::chrono::steady_clock::now() > end)
        return;
    }
  }

  bool rom_up() { return bus.start() && chip.identify() && chip.chip_id() == id && chip.rom_ready(); }

  // event: each one; streaming: whether to look often; after: some came (false), or the card is gone (true)
  void receive(std::function<void(const uint8_t *, size_t)> event, std::function<bool()> streaming, std::function<void(bool)> after) {
    thread = std::thread([this, event, streaming, after] {
      raise_worker_priority();
      prctl(PR_SET_TIMERSLACK, 1000UL); // (50 us otherwise, at normal priority)
      auto look = std::chrono::steady_clock::now();
      while (!closing) {
        if (bus.poll_events(event)) {
          after(false);
          continue;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - look > std::chrono::seconds(1)) { // a card that is gone reads all ones
          look = now;
          int ones = 0; // (several times: one read may fail)
          while (ones < 5 && bus.rr(0x7c024208) == ~0u) {
            ones++;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
          }
          if (ones == 5) {
            after(true);
            return;
          }
        }
        std::this_thread::sleep_for(std::chrono::microseconds(streaming() ? 100 : 1000));
      }
    });
  }
};

} // namespace wsdr
