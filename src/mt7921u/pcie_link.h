// SPDX-License-Identifier: GPL-2.0-only
// A PCIe MT7922 or MT7921 under card.cpp, through devourer's src/mt7921 (vfio-pci) instead of the kernel module: registers, the boot ROM, and
// the thread that empties the card's event ring.
#pragma once

#include <algorithm>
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
  // The chip's program sends only what there is room for (sdr_fw.S, ROOM). One entry always stays empty, and one event less, so that take() may tell
  // of an event whose last entry isn't given back yet.
  static constexpr uint32_t kRoom = (kEvents - 1) / 5 - 1;
  std::unique_ptr<mt7921::PcieBus> own;
  mt7921::PcieBus &bus;
  mt7921::Chip chip{bus};
  const unsigned id; // before the first start the chip may be asleep, so by its PCI id
  std::atomic<bool> closing{false}, lost{false};
  std::atomic<int64_t> came{0}, empty{0}; // us: when the thread had the last event, and when it last began a look that found none
  std::thread thread;
  static int64_t now_us() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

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

  // After a stop: until the ring is empty and nothing has come for `quiet` us. Only then is the chip's memory read: that with events under way, or before a
  // full ring, may be what an MT7922 had in common both times it died (devourer's docs/mt7921.md, "Open"). Without the thread (the guard) it empties the ring itself.
  // By the entries, not only by whole events: of one that takes 5 the first may be there and the rest still under way.
  bool settle(int64_t until, int64_t quiet = 1000) {
    const uint32_t taken = 0x7c024508; // the event ring's CPU index
    uint32_t entry = bus.rr(taken);
    int64_t end = until;
    for (int64_t last = now_us();;) { // when something was last taken
      const int64_t look = now_us();  // before the look: this may be held up after it
      const auto moved = [&] {
        const uint32_t e = bus.rr(taken);
        return e != entry ? entry = e, true : false;
      };
      if (thread.joinable()) {
        const int64_t none = empty; // first: what comes after it doesn't count as quiet
        if (moved())
          last = now_us();
        else if (none - std::max(came.load(), last) >= quiet)
          return true;
      } else if (bus.poll_events([](const uint8_t *, size_t) {}) || moved()) {
        last = now_us();
      } else if (look - last >= quiet) {
        return true;
      }
      if (look > until && end == until)
        end = look + 20000; // the program may have been suspended meanwhile, and the ring long be quiet: one more try
      if (look > end || closing || lost)
        return false;
      std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
  }

  // event: each one; streaming: whether to look often; after: some came (false), or the card is gone (true)
  void receive(std::function<void(const uint8_t *, size_t)> event, std::function<bool()> streaming, std::function<void(bool)> after) {
    thread = std::thread([this, event, streaming, after] {
      raise_worker_priority();
      prctl(PR_SET_TIMERSLACK, 1000UL); // (50 us otherwise, at normal priority)
      auto look = std::chrono::steady_clock::now();
      while (!closing) {
        const int64_t began = now_us();
        if (bus.poll_events(event)) {
          came = now_us();
          after(false);
          continue;
        }
        empty = began;
        const auto now = std::chrono::steady_clock::now();
        if (now - look > std::chrono::seconds(1)) { // a card that is gone reads all ones
          look = now;
          int ones = 0; // (several times: one read may fail)
          while (ones < 5 && bus.rr(0x7c024208) == ~0u) {
            ones++;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
          }
          if (ones == 5) {
            after(true); // first: who sees `lost` asks why
            lost = true;
            return;
          }
        }
        std::this_thread::sleep_for(std::chrono::microseconds(streaming() ? 100 : 1000));
      }
    });
  }
};

} // namespace wsdr
