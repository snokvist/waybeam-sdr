// SPDX-License-Identifier: GPL-2.0-only
// The MT7921AU (0e8d:7961) as an MtCard, with no kernel module (and at the end of the file the PCIe cards, through vfio-pci): devourer's mt7921u starts the program of mediatek/firmware on it, the
// module's own sdr_mcu.c and sdr_rf.c do bring-up, tuning and gain (kernel/user.h), and what sdr_stream.c and sdr_rx.c do on PCIe is here.
#include "../mt_card.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <poll.h>
#include <random>
#include <sched.h>
#include <thread>
#include <type_traits>
#include <vector>

#include "mt7921u/mt7921u.h" // devourer's

#include "../session.h"
#ifdef WSDR_HAVE_MT_VFIO
#include "pcie_guard.h"
#include "pcie_link.h"
#endif

extern "C" {
#include "../../mediatek/driver/sdr_internal.h"
#include "kernel/sdr_fw.h"
#include "kernel/sdr_fw_usb.h"
#ifdef WSDR_HAVE_MT_VFIO
#include "kernel/sdr_fw_vfio.h"
#endif
#include "base.h"
#include "tx.h"
}

using clk = std::chrono::steady_clock;

namespace wsdr {
void raise_worker_priority(); // receiver.cpp
}

extern "C" struct mt7921_sdr_rx mt7921_sdr_rx_state;
struct mt7921_sdr_rx mt7921_sdr_rx_state;

namespace {

constexpr uint32_t kSlots = 4096; // payloads of 8 KiB in the ring: 0.2 s at 40 MS/s
constexpr int kTransfers = 48, kTransferBytes = 1 << 18; // 12 MiB, of the 16 that usbfs gives all of a host's adapters

struct Usb { // (or a PCIe card: pci)
  mt792x_dev dev{};
  libusb_context *ctx = nullptr;
  libusb_device_handle *h = nullptr;
  mt7921u_dev *d = nullptr;
#ifdef WSDR_HAVE_MT_VFIO
  std::unique_ptr<wsdr::PcieLink> pci;
  wsdr::PcieGuard guard;
  wsdr::MtTxEnv tx_env;
  uint32_t told = 0; // (m) events of this stream taken, as far as the chip knows
#endif
  uint32_t lead = 4; // bytes between an event's header and its samples: 4 zeros on USB (sdr_fw.S)
  Logger_t log;
  struct mt7921_sdr *s = nullptr; // sdr_mcu.c's own, once sdr_service_setup() has it
  int rom = 0;             // what mt7921u_rom_up() said
  uint32_t entry = 0;
  std::atomic<bool> gone{false};
  bool tx = false;         // sdr_tx.c has the loader's queue

  // sample events, from the transfers' thread to read()
  std::vector<libusb_transfer *> transfers;
  std::vector<std::vector<uint8_t>> buffers;
  std::atomic<int> posted{0};
  std::atomic<bool> closing{false};
  std::thread events;
  std::vector<uint8_t> part; // an event that goes on in the next transfer
  std::vector<uint8_t> ring;
  std::vector<uint32_t> brk;
  std::mutex m; // the ring, its counters and all of mt7921_sdr_rx_state but gain_word and stored
  std::condition_variable cv;
};
std::atomic<Usb *> g_card{nullptr}; // (sdr_mcu.c has one card)

uint32_t le32(const uint8_t *p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

int note(Usb *u, int rc) { // (unplugged: also seen by the transfers, which end)
  int cfg;
  if (rc == MT7921U_EIO && libusb_get_configuration(u->h, &cfg) == LIBUSB_ERROR_NO_DEVICE)
    u->gone = true;
  return rc;
}

// One event of the chip's: samples go into the ring, as in sdr_rx.c
void take(Usb *u, const uint8_t *f, size_t len) {
  struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
  if (len < SDR_EVT_HDR || f[28] != SDR_EVT_EID || f[32] != SDR_EVT_EXT_EID)
    return;
  const uint32_t seq = le32(f + SDR_EVT_SEQ), gaps = le32(f + SDR_EVT_GAPS), word = le32(f + SDR_EVT_GAIN);
  std::lock_guard<std::mutex> l(u->m);
  r->packets++;
  r->bad_len += len != SDR_EVT_HDR + 4 + SDR_EVT_PAYLOAD;
  r->bad_nonce += le32(f + SDR_EVT_NONCE) != r->nonce;
  r->seq_gaps += seq != r->next_seq;
  r->next_seq = seq + 1;
#ifdef WSDR_HAVE_MT_VFIO
  if (u->pci && r->next_seq - u->told >= 16) { // (poll_ring() writes 5 registers an event anyway)
    u->told = r->next_seq;
    u->pci->bus.wr(SDR_ROOM, (u->told + wsdr::PcieLink::kRoom) * 16);
  }
#endif
  r->dev_gaps = std::max(r->dev_gaps, gaps);
  if (word != r->gain_word) { // it lies behind this payload's start only if packets are missing before it
    const int32_t ahead = static_cast<int32_t>(le32(f + SDR_EVT_GAIN_AT) - seq * (SDR_EVT_PAYLOAD / 4));
    r->gain_until = r->stored + 4ull * static_cast<uint32_t>(std::max(ahead, 0));
    smp_store_release(&r->gain_word, word);
  }
  if (len < SDR_EVT_HDR + 4 + SDR_EVT_PAYLOAD || r->ring_head - r->ring_tail > r->ring_size - SDR_EVT_PAYLOAD) {
    r->ring_drops += SDR_EVT_PAYLOAD;
    return;
  }
  const uint32_t off = r->ring_head % r->ring_size;
  std::memcpy(&u->ring[off], f + SDR_EVT_HDR + u->lead, SDR_EVT_PAYLOAD);
  if (seq != r->ring_seq || gaps != r->ring_gaps)
    r->breaks++;
  r->ring_seq = seq + 1;
  r->ring_gaps = gaps;
  u->brk[off / SDR_EVT_PAYLOAD] = r->breaks;
  r->ring_head += SDR_EVT_PAYLOAD;
  WRITE_ONCE(r->stored, r->stored + SDR_EVT_PAYLOAD);
}

// The events in p: each its own length (RXD0 [15:0]) and 4 bytes, up to a multiple of 4. How many bytes were whole ones.
size_t split(Usb *u, const uint8_t *p, size_t n) {
  size_t at = 0;
  while (n - at >= 36) {
    const uint32_t rxd = le32(p + at);
    const size_t len = ((rxd & 0xffff) + 4 + 3) & ~size_t{3};
    if (rxd >> 27 != 7 || len < 36 || len > SDR_EVT_HDR + 4 + SDR_EVT_PAYLOAD)
      return n; // not an event: the rest of the transfer is lost, which seq shows
    if (n - at < len)
      break;
    take(u, p + at, len);
    at += len;
  }
  return at;
}

void LIBUSB_CALL arrived(libusb_transfer *t) {
  Usb *u = static_cast<Usb *>(t->user_data);
  if (t->actual_length > 0) {
    const uint8_t *p = t->buffer;
    size_t n = static_cast<size_t>(t->actual_length);
    if (!u->part.empty()) {
      u->part.insert(u->part.end(), p, p + n);
      const size_t used = split(u, u->part.data(), u->part.size());
      u->part.erase(u->part.begin(), u->part.begin() + static_cast<ptrdiff_t>(used));
    } else {
      const size_t used = split(u, p, n);
      u->part.assign(p + used, p + n);
    }
    u->cv.notify_all();
  }
  const bool ok = t->status == LIBUSB_TRANSFER_COMPLETED || t->status == LIBUSB_TRANSFER_TIMED_OUT || t->status == LIBUSB_TRANSFER_OVERFLOW;
  if (!u->closing && ok && libusb_submit_transfer(t) == 0)
    return;
  if (!u->closing) { // (a halted endpoint, too, takes the chip's reset: open it again)
    u->gone = true;
    u->cv.notify_all();
  }
  u->posted--;
}

bool transfers_start(Usb *u) {
  u->buffers.assign(kTransfers, std::vector<uint8_t>(kTransferBytes));
  for (auto &b : u->buffers) {
    libusb_transfer *t = libusb_alloc_transfer(0);
    if (!t)
      break;
    libusb_fill_bulk_transfer(t, u->h, mt7921u_ep_in(u->d), b.data(), kTransferBytes, arrived, u, 0);
    u->posted++;
    if (libusb_submit_transfer(t) != 0) { // (usbfs has no more memory: fewer do)
      u->posted--;
      libusb_free_transfer(t);
      break;
    }
    u->transfers.push_back(t);
  }
  if (u->transfers.size() < 8)
    return false;
  if (u->transfers.size() < kTransfers)
    u->log->warn("mt7921u: only {} of {} transfers fit into usbfs memory (usbcore.usbfs_memory_mb)", u->transfers.size(), kTransfers);
  u->events = std::thread([u] {
    wsdr::raise_worker_priority();
    while (!u->closing || u->posted > 0) {
      timeval tv{0, 100000};
      libusb_handle_events_timeout_completed(u->ctx, &tv, nullptr);
    }
  });
  return true;
}

void transfers_stop(Usb *u) {
  u->closing = true;
  // Until none is left: a callback that looked at closing just before may submit its transfer after the first round
  while (u->posted > 0) {
    for (libusb_transfer *t : u->transfers)
      libusb_cancel_transfer(t);
    if (u->events.joinable()) {
      msleep(1);
    } else {
      timeval tv{0, 100000};
      libusb_handle_events_timeout_completed(u->ctx, &tv, nullptr);
    }
  }
  if (u->events.joinable())
    u->events.join();
  for (libusb_transfer *t : u->transfers)
    libusb_free_transfer(t);
  u->transfers.clear();
}

// sdr_stream.c's sdr_stream_start() and sdr_stream_stop()
int stream_start(Usb *u, uint32_t rate, uint64_t hz) {
  struct mt7921_sdr *s = u->s;
  struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
  if (s->streaming)
    return -EBUSY;
  if (s->dead)
    return -EIO;
  int ret = !hz || hz != s->hz ? sdr_rf_tune(s, hz) : 0;
  if (!ret) // after the tune: a band's table resets the analog filter to 20 MHz
    ret = sdr_rf_rate(s, rate);
  if (ret)
    return ret;
  {
    std::lock_guard<std::mutex> l(u->m);
    r->next_seq = r->packets = r->bad_len = r->bad_nonce = r->seq_gaps = r->dev_gaps = r->gain_word = 0;
    r->ring_seq = ~0u;
    r->ring_tail = r->ring_head;
    r->ring_drops = r->stored = 0;
#ifdef WSDR_HAVE_MT_VFIO
    if (u->pci) { // (stream_stop() has left the ring empty)
      u->told = 0;
      u->pci->bus.wr(SDR_ROOM, wsdr::PcieLink::kRoom * 16);
    }
#endif
  }
  s->gain_at = {};
  if (s->tx_end) { // the RST_CTRL pulse after a transmission wakes the MAC receiver: up to 0.24 s of wrong level (sdr_stream.c)
    const int64_t wait = 300 - (std::chrono::duration_cast<std::chrono::nanoseconds>(clk::now().time_since_epoch()).count() - s->tx_end) / 1000000;
    if (wait > 0)
      msleep(static_cast<unsigned>(wait));
  }
  mt76_wr(s->dev, SDR_STOPREG, 0);
  mt76_wr(s->dev, SDR_MAILBOX + SDR_MB_LIMIT, 0);
  mt76_wr(s->dev, SDR_MAILBOX + SDR_MB_GUARD, 30000 / (rate * (s->chain == 2 ? 2 : 1))); // us: about half the chip's ring
  s->done0 = mt76_rr(s->dev, SDR_MAILBOX + SDR_MB_DONE);
  s->streaming = true;
  mt76_wr(s->dev, SDR_MAILBOX + SDR_MB_CMD, SDR_CMD_STREAM);
  return u->gone ? -ENODEV : 0;
}

int stream_stop(Usb *u) {
  struct mt7921_sdr *s = u->s;
  struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
  if (!s->streaming)
    return 0;
  mt76_wr(s->dev, SDR_STOPREG, SDR_STOPMAGIC);
  const auto end = clk::now() + std::chrono::seconds(3);
  const auto quiet = [&] { // before each look at a PCIe card's memory
#ifdef WSDR_HAVE_MT_VFIO
    static_assert(std::is_same_v<clk, std::chrono::steady_clock>); // (now_us() is the same clock)
    if (u->pci && !u->pci->settle(std::chrono::duration_cast<std::chrono::microseconds>(end.time_since_epoch()).count())) {
      if (!u->gone)
        user_log('E', "sdr: stream did not stop: events still come\n");
      return false;
    }
#endif
    return true;
  };
  if (!quiet())
    return u->gone ? -ENODEV : -EIO;
  for (bool late; late = clk::now() > end, mt76_rr(s->dev, SDR_MAILBOX + SDR_MB_CANARY) != SDR_CANARY || mt76_rr(s->dev, SDR_MAILBOX + SDR_MB_DONE) != s->done0 + 1;) {
    if (u->gone)
      return -ENODEV;
    if (late) {
      user_log('E', "sdr: stream did not stop: grant may still be held\n");
      return -EIO;
    }
    msleep(2);
    if (!quiet())
      return u->gone ? -ENODEV : -EIO;
  }
  mt76_wr(s->dev, SDR_STOPREG, 0);
  uint32_t res[8];
  for (int i = 0; i < 8; i++)
    res[i] = mt76_rr(s->dev, SDR_MAILBOX + SDR_MB_RESULT + 4 * static_cast<uint32_t>(i));
  const uint32_t steps = mt76_rr(s->dev, SDR_MAILBOX + SDR_MB_STEPS); // (not under u->m: over USB a read waits for events, and take() locks it)
  // what it sent last is still on its way: none of it may come into the next stream
  std::unique_lock<std::mutex> l(u->m);
  u->cv.wait_for(l, std::chrono::milliseconds(100), [&] { return r->next_seq == res[0] || u->gone; });
  s->streaming = false;
#ifdef WSDR_HAVE_MT_VFIO
  if (u->pci)
    u->pci->bus.wr(SDR_ROOM, 0); // (it is the base of a ring)
#endif
  user_log('I', "sdr: stream stopped (state %u): %u packets, %u device gaps, max backlog %u, max poll %u us, DMA err %#x; host %u packets, %u seq gaps, %llu B dropped; %u timer steps\n",
           res[4], res[0], res[1], res[2], res[3], res[5], r->packets, r->seq_gaps, static_cast<unsigned long long>(r->ring_drops), steps);
  return 0;
}

// ---- what a PCIe card has from the Wi-Fi driver that ran before SDR mode, and a USB one, just plugged in, has not ----
constexpr uint32_t kBridge = 0x7c004000; // the A-die's, as sdr_bridge() in sdr_rf.c
uint32_t adie(Usb *u, uint8_t port, uint32_t reg, const uint32_t *set) {
  const uint32_t cmd = kBridge + (port == 5 ? 0x50 : 0x10), busy = port == 5 ? BIT(5) : BIT(1);
  mt76_poll(&u->dev, kBridge, busy, 0, 1000);
  mt76_wr(&u->dev, cmd, (mt76_rr(&u->dev, cmd) & 0xffff0000) | static_cast<uint32_t>(port) << 13 | reg | (set ? 0 : 0x1000));
  mt76_wr(&u->dev, cmd + 4, set ? *set : 0);
  mt76_poll(&u->dev, kBridge, busy, 0, 1000);
  return set ? 0 : mt76_rr(&u->dev, cmd + 8);
}
void top(Usb *u, uint32_t reg, uint32_t clear, uint32_t set) {
  const uint32_t v = (adie(u, 5, reg, nullptr) & ~clear) | set;
  adie(u, 5, reg, &v);
}
void mmio(Usb *u, uint32_t addr, uint32_t clear, uint32_t set) { mt76_wr(&u->dev, addr, (mt76_rr(&u->dev, addr) & ~clear) | set); }

// The A-die's references, then the digital side's clocks over to them. Order and waits are BirriaSDR's (mt7921_rf.c, configure_clocks(), MIT,
// Copyright (c) 2026 Luigi C.); the values are also what the Wi-Fi firmware leaves on this adapter.
int clocks_on(Usb *u) {
  static const uint32_t refs[][2] = {{0x044, 0x462e0154}, {0x048, 0x062e0154}, {0x344, 0x009fe088}, {0x374, 0x009fe088}, {0x034, 0xc0088de0}, {0xbb0, 0x43271421}};
  for (const auto &r : refs)
    top(u, r[0], ~0u, r[1]);
  for (const uint32_t on : {0u, 0x100u, 0u}) {
    top(u, 0xb04, 0x100, on);
    usleep_range(20, 40);
  }
  top(u, 0xbb8, ~0u, 0xcacccccc);
  top(u, 0xb08, ~0u, 0x800);
  static const uint32_t dividers[][2] = {{0x33c, 0x61}, {0x320, 0x62}, {0x36c, 0x61}, {0x350, 0x62}};
  for (const auto &r : dividers)
    top(u, r[0], 0xfff, r[1]);

  mmio(u, 0x70000148, 0, 0x10);
  if (!mt76_poll(&u->dev, 0x70000148, 0x80, 0x80, 100000))
    return -ETIMEDOUT;
  mmio(u, 0x70000100, 0x3f0, 0);
  mmio(u, 0x70000108, 0, 0x20);
  mmio(u, 0x70000108, 0x03000000, 0x01000000);
  mmio(u, 0x70000148, 0, 1);
  mmio(u, 0x70003000, 0, 8);
  mmio(u, 0x70000148, 0x10, 0);
  const bool standby = mt76_rr(&u->dev, 0x70011094) & 4;
  if (standby)
    top(u, 0xb00, 0, 0x10000);
  usleep_range(20, 40);
  mmio(u, 0x70003014, 0, 0x8000);
  for (const uint32_t bit : {0x8000u, 0x800u, 8u})
    mmio(u, 0x70005000, 0, bit);
  const uint32_t strap = mt76_rr(&u->dev, 0x7001000c);
  mmio(u, 0x7000500c, 0xe000, strap & BIT(13) ? 0x6000 : 0x4000);
  mmio(u, 0x7000500c, 0xe, strap & BIT(14) ? 6 : 4);
  mmio(u, 0x70005008, 0xe00, strap & BIT(10) ? 0x600 : 0x400);

  top(u, 0xb04, 0xf000, 0x7000);
  top(u, 0xaa0, 0x30000000, 0x20000000);
  usleep_range(20, 40);
  top(u, 0xb04, 0xf000, 0);
  top(u, 0xaa0, 0x80000000, 0);
  top(u, 0x308, 0x3ff, 9);
  top(u, 0x42c, 0x3ff, 9);
  top(u, 0x300, 0x03ff0000, 0x00080000);
  top(u, 0x424, 0x03ff0000, 0x00080000);
  top(u, 0x00c, 0x30000000, 0);
  mmio(u, 0x70004100, 8, 0);
  mmio(u, 0x70004110, 8, 0);
  top(u, 0x00c, 0xc0000000, 0);
  if (standby) { // left on, it mutes the receiver
    top(u, 0xb00, 0x10000, 0);
    usleep_range(20, 40);
    if (adie(u, 5, 0xb00, nullptr) & 0x10000)
      return -EIO;
  }
  return u->gone ? -ENODEV : 0;
}

// With the program running: only then do ports 0 and 1 take writes (ROM: PHY power-on)
int base_on(Usb *u) {
  if (adie(u, 5, 0x02c, nullptr) != 0x79728a10) // another die: sdr_bringup() says so and stops
    return 0;
  if (const int ret = clocks_on(u))
    return ret;
  for (const uint32_t chain : {0x83080000u, 0x83090000u}) { // PHY clock gates, as sdr_capture_ops sets them later
    mmio(u, chain + 4, 0, 0x3840);
    mmio(u, chain + 8, 0, 0x3840);
  }
  int other = 0;
  for (const auto &b : kBase) {
    adie(u, b.port, b.addr, &b.val);
    const uint32_t is = adie(u, b.port, b.addr, nullptr);
    other += is != b.val;
  }
  user_log('I', "sdr: base state: %zu registers, %d read back another value\n", ARRAY_SIZE(kBase), other);
  return u->gone ? -ENODEV : 0;
}

#ifdef WSDR_HAVE_MT_VFIO
user_tx_queue tx_queue(Usb *u) {
  const auto r = u->pci->bus.firmware_ring();
  return {r.regs, r.desc, r.n, r.head, r.buf, r.buf_iova, r.buf_len};
}
#endif

struct UsbCard : wsdr::MtCard {
  std::unique_ptr<Usb> u;

  ~UsbCard() override {
    if (u->s) {
      stream_stop(u.get()); // first: the loader's queue may not be touched while it runs (one of the two at most does)
      user_tx_close(u->s, !u->s->streaming && !u->gone);
      u->s->dead = u->s->streaming; // it didn't stop: no commands then, its memory isn't read; only the A-die's registers go back, as in the guard
      u->s->streaming = false;
      carrier_off();
      if (!u->gone)
        sdr_undo_restore(u->s);
      u->s->up = false;
      u->s = nullptr;
    }
#ifdef WSDR_HAVE_MT_VFIO
    u->guard.stage(wsdr::PcieGuard::kResetting);
    u->pci.reset(); // its thread first; DMA off and the chip reset, the program is gone
    u->guard.end(); // it had the card open too
#endif
    if (u->d) {
      if (!u->gone)
        mt7921u_reset(u->d); // the program is gone, and nothing sends any more
      transfers_stop(u.get());
      if (mt7921u_release(u->d)) // libusb still has a transfer of its: neither may go
        u->h = nullptr, u->ctx = nullptr;
    }
    if (u->h)
      libusb_close(u->h);
    if (u->ctx)
      libusb_exit(u->ctx);
    g_card = nullptr;
  }

  // The transmitter wasn't switched off: a command had failed, and none was sent after it. Once more, for the undo log has no RST_CTRL pulse
  void carrier_off() {
#ifdef WSDR_HAVE_MT_VFIO
    if (!u->guard.s || !u->guard.s->sending || user_tx_busy() || u->gone)
      return;
    const bool dead = u->s->dead;
    int rc = -EIO;
    for (int tries = 0; rc && tries < 3; tries++) {
      u->s->dead = false; // (a command that fails sets it again, and the rest is refused)
      u->guard.tx_left(u->guard.s->tx); // (or the guard takes this for a program that hangs)
      rc = user_tx_off(u->s, u->guard.s->tx);
    }
    rc ? user_log('E', "sdr: tx: the transmitter may still be on (%d)\n", rc) : user_log('W', "sdr: tx: switched off after all\n");
    u->s->dead = dead;
#endif
  }

  int fail(int ret) const {
    if (ret >= 0)
      return 0;
    errno = u->gone ? ENODEV : -ret;
    return -1;
  }

  // sdr_stream.c's sdr_fioctl(); a single burst (MT7921_SDR_TX) isn't here
  int ctl(unsigned long cmd, const void *arg) override {
    struct mt7921_sdr *s = u->s;
    struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
    void *out = const_cast<void *>(arg);
    if (u->gone && cmd != MT7921_SDR_TX_STOP) // (that one ends by itself in 2 s, and the card may be there after all)
      return fail(-ENODEV);
    switch (cmd) {
    case MT7921_SDR_TX_START:
#ifdef WSDR_HAVE_MT_VFIO
      if (u->pci && !u->guard.feeding()) {
        user_log('E', "sdr: tx: the guard process is gone: nothing sent (open the card again)\n");
        return fail(-EIO);
      }
#endif
      [[fallthrough]];
    case MT7921_SDR_TX_STOP:
    case MT7921_SDR_TX_GAIN:
    case MT7921_SDR_TX_NULL:
    case MT7921_SDR_TX_AHEAD:
    case MT7921_SDR_TX_LEAD:
    {
      const int ret = u->tx ? user_tx_ctl(s, cmd, out) : -ENOTTY;
      if (ret < 0 || cmd == MT7921_SDR_TX_STOP)
        carrier_off();
      return fail(ret);
    }
    }
    const bool radio = cmd == MT7921_SDR_START || cmd == MT7921_SDR_TUNE || cmd == MT7921_SDR_GAIN || cmd == MT7921_SDR_CHAIN;
    struct Lock { // as in the module: against a TX_START under way in another thread
      struct mutex *m;
      explicit Lock(struct mutex *l) : m(l) {
        if (m)
          mutex_lock(m);
      }
      ~Lock() {
        if (m)
          mutex_unlock(m);
      }
    } lock(radio || cmd == MT7921_SDR_STOP ? &s->lock : nullptr);
    if (radio && user_tx_busy())
      return fail(-EBUSY);
    const auto again = [&](int ret, bool was) { return fail(was && !ret ? stream_start(u.get(), s->rate, s->hz) : ret); };
    switch (cmd) {
    case MT7921_SDR_START: {
      const auto *st = static_cast<const mt7921_sdr_start *>(arg);
      return fail(stream_start(u.get(), st->rate_msps, st->freq_mhz * 1000000ull));
    }
    case MT7921_SDR_STOP:
      return fail(stream_stop(u.get()));
    case MT7921_SDR_TUNE: {
      const uint64_t hz = *static_cast<const uint64_t *>(arg);
      const int b = sdr_rf_band_of(s, hz);
      const bool was = s->streaming && b >= 0 && (b != s->band || !s->hz); // (a band change writes PHY words: not while it streams)
      int ret = was ? stream_stop(u.get()) : 0;
      if (!ret)
        ret = sdr_rf_tune(s, hz);
      return again(ret, was);
    }
    case MT7921_SDR_GAIN: {
      const auto *g = static_cast<const mt7921_sdr_gain *>(arg);
      if (g->manual && (g->lna > (s->chip->mt7961 ? 5 : 4) || g->lpf > 9 || g->digital < -32 || g->digital > 31))
        return fail(-EINVAL);
      const bool was = s->streaming;
      if (was && g->manual && s->gain_forced && sdr_rf_gain_live(s, g) == 0)
        return fail(0);
      int ret = was ? stream_stop(u.get()) : 0;
      if (!ret)
        ret = sdr_rf_gain(s, g);
      return again(ret, was);
    }
    case MT7921_SDR_CHAIN: {
      const uint32_t chain = *static_cast<const uint32_t *>(arg);
      const bool was = s->streaming;
      if (chain > 2 || (was && s->rate == (chain == 2 ? 320 : 20)))
        return fail(-EINVAL);
      const int ret = was ? stream_stop(u.get()) : 0;
      if (!ret)
        s->chain = chain;
      return again(ret, was);
    }
    case MT7921_SDR_INFO: {
      mt7921_sdr_info i{};
      std::lock_guard<std::mutex> l(u->m);
      i.packets = r->packets;
      i.bytes = static_cast<uint64_t>(r->packets) * SDR_EVT_PAYLOAD;
      i.drops = r->ring_drops;
      i.seq_gaps = r->seq_gaps;
      i.dev_gaps = r->dev_gaps;
      i.bad_len = r->bad_len;
      i.streaming = s->streaming;
      i.rate_msps = s->rate;
      i.freq_mhz = static_cast<uint32_t>((s->hz + 500000) / 1000000);
      i.chain = s->chain;
      std::memcpy(out, &i, sizeof i);
      return 0;
    }
    case MT7921_SDR_GAIN_AT:
      std::memcpy(out, &s->gain_at, sizeof s->gain_at);
      return 0;
    case MT7921_SDR_LOWEST: {
      const uint32_t slowest = s->chip->mt7961 ? 40 : 20;
      std::memcpy(out, &slowest, sizeof slowest);
      return 0;
    }
    case MT7921_SDR_BREAKS:
      std::memcpy(out, &r->read_brk, 4);
      return 0;
    }
    return fail(-ENOTTY);
  }

  int wait(int ms, short *revents) override {
    struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
    std::unique_lock<std::mutex> l(u->m);
    u->cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return r->ring_head != r->ring_tail || !u->s->streaming || u->gone; });
    *revents = static_cast<short>((r->ring_head != r->ring_tail || !u->s->streaming ? POLLIN : 0) | (u->gone ? POLLHUP : 0));
    return *revents != 0;
  }

  // (another thread may wait and write while this one has TX_STOP under way, as with the module)
  int writable(int ms) override { return fail_or(u->tx ? user_tx_wait(u->s, ms) : -ENOTTY); }
  ssize_t write(const void *from, size_t bytes) override { return fail_or(u->tx ? user_tx_write(u->s, from, bytes) : -EINVAL); }
  ssize_t fail_or(ssize_t n) const { return n >= 0 ? n : fail(static_cast<int>(n)); }

  ssize_t read(void *to, size_t bytes) override {
    struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
    uint32_t tail, n, b;
    {
      std::unique_lock<std::mutex> l(u->m);
      u->cv.wait(l, [&] { return r->ring_head != r->ring_tail || !u->s->streaming || u->gone; });
      if (u->gone)
        return fail(-ENODEV);
      tail = r->ring_tail;
      n = static_cast<uint32_t>(std::min<size_t>(r->ring_head - tail, bytes & ~size_t{3}));
      if (!n)
        return 0;
      b = u->brk[tail % r->ring_size / SDR_EVT_PAYLOAD];
      for (uint32_t k = SDR_EVT_PAYLOAD - tail % SDR_EVT_PAYLOAD; k < n; k += SDR_EVT_PAYLOAD)
        if (u->brk[(tail + k) % r->ring_size / SDR_EVT_PAYLOAD] != b)
          n = k; // never across a break
    }
    const uint32_t off = tail % r->ring_size, first = std::min(n, r->ring_size - off); // (what lies between tail and head stays as it is)
    std::memcpy(to, &u->ring[off], first);
    std::memcpy(static_cast<uint8_t *>(to) + first, u->ring.data(), n - first);
    std::lock_guard<std::mutex> l(u->m);
    r->read_brk = b;
    r->ring_tail = tail + n;
    return n;
  }
};

} // namespace

// ---- kernel/user.h ----
extern "C" {

unsigned long user_jiffies(void) {
  return static_cast<unsigned long>(std::chrono::duration_cast<std::chrono::milliseconds>(clk::now().time_since_epoch()).count());
}
void msleep(unsigned int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
void usleep_range(unsigned long lo, unsigned long) { std::this_thread::sleep_for(std::chrono::microseconds(lo)); }
void get_random_bytes(void *p, size_t n) {
  std::random_device rd;
  for (size_t i = 0; i < n; i++)
    static_cast<uint8_t *>(p)[i] = static_cast<uint8_t>(rd());
}

void user_log(char level, const char *fmt, ...) {
  char line[320];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  line[std::strcspn(line, "\n")] = 0;
  Usb *u = g_card;
  if (!u || !u->log)
    return;
  if (level == 'E')
    u->log->error("mt7921u: {}", line);
  else if (level == 'W')
    u->log->warn("mt7921u: {}", line);
  else
    u->log->info("mt7921u: {}", line);
}

u32 mt76_rr(struct mt792x_dev *, u32 addr) {
  Usb *u = g_card;
  uint32_t v = ~0u;
#ifdef WSDR_HAVE_MT_VFIO
  if (u->pci)
    return u->pci->bus.rr(addr);
#endif
  if (u->gone || note(u, mt7921u_rr(u->d, addr, &v)))
    return ~0u;
  return v;
}
void mt76_wr(struct mt792x_dev *, u32 addr, u32 val) {
  Usb *u = g_card;
#ifdef WSDR_HAVE_MT_VFIO
  if (u->pci) {
    u->guard.before_write(u->pci->bus, addr, val);
    u->pci->bus.wr(addr, val);
    return;
  }
#endif
  if (!u->gone)
    note(u, mt7921u_wr(u->d, addr, val));
}
bool mt76_poll(struct mt792x_dev *dev, u32 addr, u32 mask, u32 val, int us) {
  const auto end = clk::now() + std::chrono::microseconds(us);
  for (;;) {
    const bool last = clk::now() >= end;
    if ((mt76_rr(dev, addr) & mask) == val)
      return true;
    if (last || static_cast<Usb *>(g_card)->gone)
      return false;
  }
}

int mt76_connac_mcu_restart(struct mt76_dev *) {
  Usb *u = g_card;
#ifdef WSDR_HAVE_MT_VFIO
  if (u->pci) {
    u->guard.stage(wsdr::PcieGuard::kResetting);
    return u->rom = u->pci->rom_up() ? 0 : MT7921U_EPROTO;
  }
#endif
  return u->rom = note(u, mt7921u_rom_up(u->d)); // the ROM patch check too
}
int mt76_connac_mcu_patch_sem_ctrl(struct mt76_dev *, bool get) {
  Usb *u = g_card;
  return u->rom ? -EIO : get ? PATCH_NOT_DL_SEM_SUCCESS : PATCH_REL_SEM_SUCCESS;
}
int mt76_connac_mcu_init_download(struct mt76_dev *, u32 addr, u32, u32) {
  static_cast<Usb *>(g_card)->entry = addr;
  return 0;
}
int mt76_mcu_send_firmware(struct mt76_dev *, int, const void *data, int len) {
  Usb *u = g_card;
#ifdef WSDR_HAVE_MT_VFIO
  if (u->pci) {
    u->guard.stage(wsdr::PcieGuard::kLoading);
    (void)data, (void)len; // (sdr_mcu.c has the module's image, whose streams don't look at SDR_ROOM)
    const bool mt7922 = u->pci->id == 0x7922;
    if (u->pci->chip.load_program(u->entry, mt7922 ? sdr_fw_mt7922_vfio : sdr_fw_mt7961_vfio, mt7922 ? sizeof sdr_fw_mt7922_vfio : sizeof sdr_fw_mt7961_vfio))
      return 0;
    u->pci->bus.finish_load(SDR_DPLAY_RING); // (what the loader still waits for would outlive the reset)
    return -EIO;
  }
#endif
  (void)data, (void)len; // (sdr_mcu.c has the module's image)
  const int rc = note(u, mt7921u_load(u->d, u->entry, sdr_fw_mt7961_usb, sizeof sdr_fw_mt7961_usb));
  return rc ? (user_log('E', "sdr: download: %s\n", mt7921u_strerror(rc)), -EIO) : 0;
}
int mt76_mcu_send_msg(struct mt76_dev *, int, const void *, int, bool) {
  Usb *u = g_card;
#ifdef WSDR_HAVE_MT_VFIO
  if (u->pci) {
    u->guard.stage(wsdr::PcieGuard::kProgram);
    return u->pci->chip.start_program(u->entry) ? 0 : -EIO;
  }
#endif
  if (note(u, mt7921u_start(u->d, u->entry)))
    return -EIO;
  // Between the program's start and sdr_bringup(), which mt7921e_sdr_boot() goes on to once it has seen the same word
  if (!mt76_poll(&u->dev, SDR_MAILBOX + SDR_MB_MAGIC, ~0u, SDR_BOOT_MAGIC, 3000000))
    return 0; // (it says so)
  return base_on(u);
}

void user_tx_left(const u32 *before) {
#ifdef WSDR_HAVE_MT_VFIO
  static_cast<Usb *>(g_card)->guard.tx_left(before);
#endif
  (void)before;
}
void user_tx_thread(void) {
  wsdr::raise_worker_priority();
  static std::atomic<bool> said{false};
  const int p = sched_getscheduler(0);
  if (p != SCHED_FIFO && p != SCHED_RR && !said.exchange(true))
    user_log('W', "sdr: tx: no real-time priority (CAP_SYS_NICE or rtprio): on a busy PC a transmission may break off\n");
}

void user_lock(struct mutex *m) {
#ifdef WSDR_HAVE_MT_VFIO
  static_cast<Usb *>(g_card)->guard.follow(reinterpret_cast<struct mt7921_sdr *>(reinterpret_cast<char *>(m) - offsetof(struct mt7921_sdr, lock)));
#endif
  (void)m;
}

unsigned int user_chip(void) {
#ifdef WSDR_HAVE_MT_VFIO
  if (static_cast<Usb *>(g_card)->pci)
    return static_cast<Usb *>(g_card)->pci->id;
#endif
  return 0x7961;
}

// The end of bring-up
int sdr_service_setup(struct mt7921_sdr *s) {
  Usb *u = g_card;
  struct mt7921_sdr_rx *r = &mt7921_sdr_rx_state;
  u->ring.resize(size_t{kSlots} * SDR_EVT_PAYLOAD);
  u->brk.assign(kSlots, 0);
  r->ring = u->ring.data();
  r->ring_size = kSlots * SDR_EVT_PAYLOAD;
  r->ring_head = r->ring_tail = 0;
#ifdef WSDR_HAVE_MT_VFIO
  if (u->pci) {
    u->pci->receive([u](const uint8_t *p, size_t n) { take(u, p, n); }, [s] { return READ_ONCE(s->streaming); },
                    [u](bool gone) {
                      if (gone)
                        u->gone = true;
                      u->cv.notify_all();
                    });
    const user_tx_opts o{u->tx_env.on, u->tx_env.fast, u->tx_env.dry, static_cast<unsigned>(u->tx_env.power >= 0 ? u->tx_env.power : s->chip->mt7961 ? 0 : 80)};
    const user_tx_queue q = tx_queue(u);
    if (const int ret = user_tx_setup(s, &o, &q))
      return ret;
    u->tx = true;
    u->s = s;
    s->up = true;
    return 0;
  }
#endif
  // Several events a transfer: mt792xu_dma_init's RX aggregation (limit 32, timeout 100, at most 30 packets)
  mt76_wr(s->dev, 0x74000018, (mt76_rr(s->dev, 0x74000018) & ~0xffffu) | 1u << 21 | 32u << 8 | 100);
  mt76_wr(s->dev, 0x7400000c, (mt76_rr(s->dev, 0x7400000c) & ~0xffu) | 30);
  if (!transfers_start(u))
    return -ENOMEM;
  u->s = s;
  s->up = true;
  return u->gone ? -ENODEV : 0;
}

} // extern "C"

namespace wsdr {

namespace {
bool here(libusb_device *dev) {
  libusb_device_descriptor dd;
  return libusb_get_device_descriptor(dev, &dd) == 0 && dd.idVendor == MT7921U_VID && dd.idProduct == MT7921U_PID;
}
std::string port_of(libusb_device *dev) {
  uint8_t p[8];
  std::string s;
  const int n = libusb_get_port_numbers(dev, p, sizeof p);
  for (int k = 0; k < n; k++)
    s += (k ? "." : "") + std::to_string(p[k]);
  return s;
}
} // namespace

bool mt_usb_present() {
  libusb_context *ctx = nullptr;
  if (libusb_init(&ctx) != 0)
    return false;
  libusb_device **list = nullptr;
  const ssize_t n = libusb_get_device_list(ctx, &list);
  bool found = false;
  for (ssize_t i = 0; i < n; i++)
    found |= here(list[i]);
  if (list)
    libusb_free_device_list(list, 1);
  libusb_exit(ctx);
  return found;
}

std::unique_ptr<MtCard> mt_usb_card(const Logger_t &log, int bus, const std::string &port, int sys_fd, bool *superspeed) {
  auto own = std::make_unique<Usb>();
  Usb *u = own.get(), *none = nullptr;
  u->log = log;
  if (!g_card.compare_exchange_strong(none, u))
    throw OpenError(OpenError::Busy, "this program already uses an MT7921AU (one at a time)");
  auto c = std::make_unique<UsbCard>(); // (it gives g_card back)
  c->u = std::move(own);
  if (sys_fd >= 0)
    libusb_set_option(nullptr, LIBUSB_OPTION_NO_DEVICE_DISCOVERY);
  if (libusb_init(&u->ctx) != 0)
    throw std::runtime_error("libusb_init failed");
  if (sys_fd >= 0) {
    if (libusb_wrap_sys_device(u->ctx, static_cast<intptr_t>(sys_fd), &u->h) != 0)
      throw OpenError(OpenError::NotFound, "MT7921AU: the USB file descriptor can't be used");
  } else {
    libusb_device **list = nullptr;
    const ssize_t n = libusb_get_device_list(u->ctx, &list);
    int rc = LIBUSB_ERROR_NOT_FOUND;
    for (ssize_t i = 0; i < n && !u->h; i++)
      if (here(list[i]) && (bus < 0 || libusb_get_bus_number(list[i]) == bus) && (port.empty() || port_of(list[i]) == port))
        rc = libusb_open(list[i], &u->h);
    if (list)
      libusb_free_device_list(list, 1);
    if (rc == LIBUSB_ERROR_ACCESS)
      throw OpenError(OpenError::Permission, "MT7921AU: no permission to open it (tools/70-wsdr.rules)");
    if (rc != 0)
      throw OpenError(rc == LIBUSB_ERROR_NOT_FOUND ? OpenError::NotFound : OpenError::Busy, std::string("MT7921AU: ") + libusb_error_name(rc));
  }
  *superspeed = libusb_get_device_speed(libusb_get_device(u->h)) >= LIBUSB_SPEED_SUPER;
  if (const int rc = mt7921u_adopt(u->ctx, u->h, &u->d)) // (it takes the kernel's driver off, for as long)
    throw OpenError(rc == MT7921U_EBUSY || rc == MT7921U_EIO ? OpenError::Busy : OpenError::NotFound, std::string("MT7921AU: ") + mt7921u_strerror(rc));
  if (const int rc = mt7921e_sdr_boot(&u->dev)) {
    if (u->rom == MT7921U_EPATCHED)
      throw OpenError(OpenError::Busy, std::string("MT7921AU: ") + mt7921u_strerror(u->rom));
    throw std::runtime_error(std::string("MT7921AU: start-up failed: ") + (u->rom ? mt7921u_strerror(u->rom) : std::strerror(-rc)));
  }
  return c;
}

} // namespace wsdr

#ifdef WSDR_HAVE_MT_VFIO
namespace wsdr {

std::string mt_vfio_card(uint16_t pid) {
  const auto want = pid == kPidMt7921 ? mt7921::PciChip::Mt7921 : mt7921::PciChip::Mt7922;
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator("/sys/bus/pci/drivers/vfio-pci", ec)) {
    const std::string bdf = e.path().filename();
    if (bdf.find(':') != std::string::npos && mt7921::pci_chip_at(bdf) == want)
      return bdf;
  }
  return {};
}

namespace {
// In the guard, once the program that used the card is dead: what ~UsbCard() does
void clean_up(Usb *u, int (*boot)(struct mt792x_dev *) = mt7921e_sdr_boot) {
  auto &bus = u->pci->bus;
  const auto t0 = clk::now();
  // (the dead program's threads may have held locks of the old one)
  const auto level = u->log->level();
  u->log = std::make_shared<Logger>();
  u->log->set_level(level);
  mt7921::set_log([u](char level, const char *text) { level == 'E' ? u->log->error("{}", text) : u->log->info("{}", text); });
  const uint32_t stage = u->guard.s->stage;
  bool stopped = false;
  int restored = 0;
  const bool answers = (stage == PcieGuard::kProgram || stage == PcieGuard::kLoading) && bus.take_over_events(); // else nothing of it may be read
  if (stage == PcieGuard::kLoading && answers) { // the loader waits for the rest even through a reset
    const int rest = bus.finish_load(SDR_DPLAY_RING);
    rest < 0 ? u->log->error("mt7921 guard: killed while the program was loaded, and the loader can't be freed") : u->log->info("mt7921 guard: killed while the program was loaded, {} bytes were missing", rest);
  }
  if (stage == PcieGuard::kProgram && !answers)
    u->log->error("mt7921 guard: the chip is in a reset that nobody began; its registers stay as they are");
  if (stage == PcieGuard::kProgram && answers) {
    const uint32_t mb = SDR_MAILBOX;
    const auto idle = [&] { // the program waits for a command: only then does it count MB_LOOPS up
      if (bus.rr(mb + SDR_MB_CANARY) != SDR_CANARY || bus.rr(mb + SDR_MB_MAGIC) != SDR_BOOT_MAGIC || bus.rr(mb + SDR_MB_CMD))
        return false;
      const uint32_t n = bus.rr(mb + SDR_MB_LOOPS);
      usleep_range(20, 20);
      return bus.rr(mb + SDR_MB_LOOPS) != n && bus.rr(mb + SDR_MB_CANARY) == SDR_CANARY && !bus.rr(mb + SDR_MB_CMD);
    };
    bus.wr(SDR_STOPREG, SDR_STOPMAGIC);
    // It looks at STOPREG only between two packets, or without room once its own ring is full (1.5 ms at most). First what is still on its way, then its memory
    for (const int64_t end = PcieLink::now_us() + 4000000; !(stopped = u->pci->settle(end, 2000) && idle()) && PcieLink::now_us() < end;)
      ;
    static struct mt7921_sdr left;
    left.dev = &u->dev;
    int off = 0, rest = 0;
    const bool sending = u->guard.s->sending; // (user_tx_off() clears it)
    if (stopped) {
      bus.wr(SDR_ROOM, 0); // (if it still sent: 0 can mean room)
      bus.wr(SDR_STOPREG, 0);
      left.nundo = u->guard.undo_of(bus, left.undo); // first: it reads the mailbox as the dead program left it
      if (sending) // the chip's program does it by itself once it has played; not if it was still to begin
        off = user_tx_off(&left, u->guard.s->tx);
    } else {
      left.nundo = u->guard.s->n;
      std::copy(u->guard.s->undo, u->guard.s->undo + left.nundo, left.undo);
      left.dead = true; // no commands: only the A-die's registers go back, which outlive the reset and need no program
      u->log->error("mt7921 guard: the card's program doesn't answer; what only it can write stays as it is until the reset");
    }
    if (u->guard.s->fed) {
      const user_tx_queue q = tx_queue(u);
      rest = user_tx_finish_download(&u->dev, &q);
      rest < 0 ? u->log->error("mt7921 guard: transmit: a transfer can't be ended ({})", rest) : u->log->info("mt7921 guard: transmit: {} bytes of a transfer were missing", rest);
    }
    if (stopped && sending)
      off ? u->log->error("mt7921 guard: the transmitter may still be on ({})", off) : u->log->info("mt7921 guard: the transmitter is off");
    restored = left.nundo;
    sdr_undo_restore(&left);
  }
  const bool halted = stage == PcieGuard::kOpened || bus.halt();
  // Killed while the chip was started, loaded or stopped: start it once more, undisturbed, and close it as always. An MT7922 whose start was only cut off
  // did not come back (this process still has everything as it was before the first start)
  if ((stage == PcieGuard::kResetting || stage == PcieGuard::kLoading) && halted) {
    const int rc = boot(&u->dev);
    if (u->s) {
      sdr_undo_restore(u->s);
      u->s->up = false;
      u->s = nullptr;
    }
    u->log->info("mt7921 guard: started the chip once more to close it as always ({})", rc);
    u->pci->finish();
  }
  u->log->info("mt7921 guard: the program using the card is gone (stage {}, command under way {}); stopped {}, {} registers restored, reset {}, {} ms", stage,
               u->guard.pending, stopped, restored, halted,
               std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - t0).count());
}
} // namespace

std::unique_ptr<MtCard> mt_vfio_open(const Logger_t &log, const std::string &bdf, const MtTxEnv &tx) {
  auto own = std::make_unique<Usb>();
  Usb *u = own.get(), *none = nullptr;
  u->log = log;
  u->tx_env = tx;
  u->lead = 0;
  if (!g_card.compare_exchange_strong(none, u))
    throw OpenError(OpenError::Busy, "this program already uses a MediaTek card without the kernel module (one at a time)");
  auto c = std::make_unique<UsbCard>(); // (it gives g_card back)
  c->u = std::move(own);
  u->pci = std::make_unique<PcieLink>(bdf, log);
  PcieLink::wait_free(bdf, std::chrono::seconds(8));
  for (int fd; (fd = ::open("/dev/null", O_RDWR)) >= 0;) // the card's files must not become stdin, stdout or stderr: the guard has its own there
    if (fd > 2) {
      ::close(fd);
      break;
    }
  const auto before = PcieGuard::vfio_fds();
  if (!u->pci->bus.open())
    throw OpenError(OpenError::Busy, bdf + ": can't be opened through vfio-pci (the log says why)");
  auto fds = PcieGuard::vfio_fds();
  fds.erase(std::remove_if(fds.begin(), fds.end(), [&](int fd) { return std::count(before.begin(), before.end(), fd) > 0; }), fds.end());
  if (fds.size() != 3) // the container, the group, the device
    throw std::runtime_error(bdf + ": can't tell which open files are the card's (/proc, /dev/vfio)");
  if (!u->guard.start(fds, [u] { clean_up(u); }))
    throw std::runtime_error(bdf + ": the guard process didn't start"); // (not without it: a card whose program dies would hang)
  if (const int rc = mt7921e_sdr_boot(&u->dev))
    throw std::runtime_error(bdf + ": start-up failed: " + (u->rom ? "the boot ROM isn't ready" : std::strerror(-rc)));
  return c;
}

} // namespace wsdr
#endif
