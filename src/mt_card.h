// SPDX-License-Identifier: GPL-2.0-only
// A MediaTek card as Receiver's worker sees it: the calls of mt7921_sdr_ioctl.h, whoever answers them.
//   mt_kernel_card  the PCIe cards: the kernel module's /dev/mt7921_sdr
//   mt_usb_card     the MT7921AU on USB: no module, src/mt7921u/ drives it from here
//   mt_vfio_open    the PCIe cards without the module, through vfio-pci: src/mt7921u/ too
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
  // To transmit, as poll() for POLLOUT and write(); -1 and errno: this one can't
  virtual int writable(int ms) = 0;
  virtual ssize_t write(const void *from, size_t bytes) = 0;
};

std::unique_ptr<MtCard> mt_kernel_card(int fd); // takes the fd over

// Which MT7921AU: bus and port as Receiver::open takes them, or the usbfs fd of one that is already open (Android). Throws OpenError.
// One at a time in a program. superspeed: on a USB 3 link.
std::unique_ptr<MtCard> mt_usb_card(const Logger_t &log, int bus, const std::string &port, int sys_fd, bool *superspeed);
bool mt_usb_present(); // one is plugged in; opens nothing

// A PCIe card bound to vfio-pci, driven from here without the kernel module: its PCI address, or "" if there is none; and open it.
std::string mt_vfio_card(uint16_t pid);
// Whether such a card may transmit: WSDR_MT_TX in the environment, words with commas between, in place of what tools/sdr-up.sh takes with the module.
//   on          (SDR_TX=1; the MT7921 needs no second word, but see power)
//   fast        (SDR_TX_FAST=1)
//   power=0..80 the most tx_start may ask for, 0.12 dB each (SDR_TX_MT7921_POWER). Without it 0 on the MT7921 and 80 on the MT7922
//   dry         all but the transmitter, also with on
// A word it doesn't know: OpenError, so that a slip never sends what was meant to be dry. Unlike with the module, what tx_null sets is gone with the program.
// A program that is stopped (Ctrl-Z, a debugger) in the few ms in which tx_start has switched the transmitter on and nothing plays yet is killed after 3 s
// (pcie_guard.h); at any other time the chip switches off by itself.
// While it transmits, don't fork() a big program (posix_spawn() is fine): the feeder's thread has to wait for it, and the transmission may break off.
struct MtTxEnv {
  bool on = false, fast = false, dry = false;
  int power = -1;
};
MtTxEnv mt_tx_env();
std::unique_ptr<MtCard> mt_vfio_open(const Logger_t &log, const std::string &bdf, const MtTxEnv &tx);

} // namespace wsdr
