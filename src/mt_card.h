// SPDX-License-Identifier: GPL-2.0-only
// A MediaTek card as Receiver's worker sees it: the calls of mt7921_sdr_ioctl.h, whoever answers them.
//   mt_kernel_card  the PCIe cards: the kernel module's /dev/mt7921_sdr
//   mt_usb_card     the MT7921AU on USB: no module, src/mt7921u/ drives it from here
#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <sys/types.h>

#include "logger.h"

namespace wsdr {

struct MtCard {
  virtual ~MtCard() = default;
  // As ioctl(), poll() (POLLIN) and read() on the module's node: -1 and errno. One thread at a time.
  virtual int ctl(unsigned long cmd, const void *arg = nullptr) = 0;
  virtual int wait(int ms, short *revents) = 0;
  virtual ssize_t read(void *to, size_t bytes) = 0;
  virtual int fd() const { return -1; } // to transmit; -1: this one can't
};

std::unique_ptr<MtCard> mt_kernel_card(int fd); // takes the fd over

// Which MT7921AU: bus and port as Receiver::open takes them, or the usbfs fd of one that is already open (Android). Throws OpenError.
// One at a time in a program. superspeed: on a USB 3 link.
std::unique_ptr<MtCard> mt_usb_card(const Logger_t &log, int bus, const std::string &port, int sys_fd, bool *superspeed);
bool mt_usb_present(); // one is plugged in; opens nothing

// A PCIe card bound to vfio-pci, driven from here without the kernel module (receive only): its PCI address, or "" if there is none; and open it.
std::string mt_vfio_card(uint16_t pid);
std::unique_ptr<MtCard> mt_vfio_open(const Logger_t &log, const std::string &bdf);

} // namespace wsdr
