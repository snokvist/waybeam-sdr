// SPDX-License-Identifier: GPL-2.0-only
// The guard (pcie_guard.h) against a made-up card in shared memory: a program that tunes, sets gains and streams is killed with SIGKILL at a
// random moment, and the card must then be as it was: every register back, the stream ended, the chip reset, no DMA. Every other round transmits:
// then the carrier must be gone as well, and nothing half sent to the chip's loader.
//   mt_guard_test [ROUNDS [SEED]]
#include "card.cpp"

#include <cstdio>
#include <sys/mman.h>

namespace {
constexpr uint32_t kRing = 20480, kLoader = 0x54000800, kTone = 0x8308fc00, kRst = 0x83080014, kDac = SDR_MAILBOX + SDR_MB_DAC;
constexpr uint32_t kMb = SDR_MAILBOX, kWfdma = 0x7c024000, kEventRing = kWfdma + 0x500;
struct Chip { // all of it in memory that outlives the program
  std::atomic<uint32_t> bar[0x140000 / 4];
  std::atomic<uint32_t> adie[8][0x1000];
  std::atomic<uint32_t> phy[4096][3]; // address, value, value at first: what only the chip's own processor reaches
  std::atomic<uint32_t> ram[kRing];   // the ring that a transmission is played from
  std::atomic<uint64_t> loader;       // bytes it still expects << 32 | the queue's entry it is at
  std::atomic<uint64_t> play;         // pieces of 128 words played << 32 | the sum of their words
  std::atomic<uint32_t> deaf, guard;  // the chip's program hangs; the guard's pid, for a test
  std::atomic<uint32_t> addressed;    // the loader has an address, but no length yet
  std::atomic<int64_t> play0;         // when that began, us
  std::atomic<uint32_t> carrier, pulse, carriers, rearmed, plays, wrong_end; // the transmitter; in all; the loader told anew too early
  std::atomic<uint32_t> loops, streaming, drained, resets, bad, late;
  std::atomic<uint32_t> booted;
  std::atomic<int64_t> held_since;     // us
  std::atomic<uint32_t> cut, asked;    // resets shorter than 50 ms; ownership asked for during one
  std::atomic<uint32_t> again;         // the guard started it once more
  std::atomic<uint32_t> stage;         // PcieGuard's, at the kill
  std::atomic<uint32_t> cut_off;       // it was held in reset then
  std::atomic<uint32_t> dirty, rushed; // something was done to it since its last reset; resets while its boot ROM started
  std::atomic<int64_t> released;       // when it last came out of reset, us
  std::atomic<int64_t> idle;           // how long that was ago when the guard was done
  std::atomic<uint32_t> rom, unused;   // the boot ROM has the chip; the loader wasn't told of anything since the reset, and must not be by the host
  std::atomic<int64_t> told;           // when the ROM saw the command it is at, us
  std::atomic<uint32_t> blind;         // reads and writes while it was held in reset: they can hang the PC
  std::atomic<uint32_t> peeked;        // the mailbox read while a stream had events in the ring or under way
  std::atomic<int64_t> emptied;        // when the host gave an entry back last, us: a stream isn't over before 0.7 ms after that
  std::atomic<uint32_t> linger;        // the program stays in its streams for a while, so that the kill falls there
  std::atomic<uint32_t> cmd, step, done; // the command the chip is at, how far, and MB_DONE after it: it goes on when the program is dead
};
Chip *g_chip;
bool in_guard = false;
constexpr uint32_t kReset = 0x18000140, kMisc = 0x7c0600f0;
constexpr int64_t kRomStarts = 1100; // us
constexpr uint32_t kEntry = 0x00915000;
int64_t now_us() { return std::chrono::duration_cast<std::chrono::microseconds>(clk::now().time_since_epoch()).count(); }

// as an MT7921 is found (sdr_tx.c wants exactly that)
const uint32_t kIdle[][2] = {{0x820e3000, 0xf0007100}, {0x8300c000, 0xc0c80806}, {0x8301c000, 0xc0c80806}, {0x830ad4d0, 0x01010101}, {0x830ad4d8, 0x01010101}, {0x8300c508, 0}, {0x8301c508, 0},
                             {0x8308fc08, 0}, {0x8308fc0c, 0}, {kTone, 0}, {0x8300d008, 0x1d10}, {0x8301d008, 0x1d10}, {0x83080004, 0x3840}, {0x83080008, 0x3840}, {0x83090004, 0x3840},
                             {0x83090008, 0x3840}, {0x8308fc20, 0}, {0x8309fc20, 0}, {kRst, 0}, {0x81026004, 10u << 2}};

struct Sim : mt7921::PcieBus {
  int cfg;
  bool stuck_ring = false;
  bool flow = false;                           // fault_test.cpp's streams send real events, and end by themselves:
  std::atomic<bool> stubborn{false};           // or don't: they don't look at STOP
  virtual bool own_stream() { return false; }
  virtual bool under_way() { return true; }   // while one runs: is it wrong to read the mailbox now?
  explicit Sim(uint32_t events = 64) : PcieBus("0000:00:00.0", events) {
    cfg = memfd_create("cfg", 0);
    const uint8_t zero[256] = {};
    if (write(cfg, zero, 256) != 256 || !rings(cfg, 0))
      std::abort();
  }
  static std::atomic<uint32_t> &at(uint32_t a) {
    uint32_t off;
    if (a == 0x18000140)
      off = 0x130000;
    else if (a >= kWfdma && a < kWfdma + 0x1000)
      off = 0x120000 + (a - kWfdma);
    else if (!map_fixed(a, off))
      off = 0x131000, g_chip->bad++;
    return g_chip->bar[off / 4];
  }
  static std::atomic<uint32_t> &phy(uint32_t a) {
    for (uint32_t i = (a >> 2) % 4096;; i = (i + 1) % 4096) {
      uint32_t was = g_chip->phy[i][0];
      if (was == a)
        return g_chip->phy[i][1];
      if (!was) {
        uint32_t v = a * 2654435761u;
        for (const auto &k : kIdle)
          if (k[0] == a)
            v = k[1];
        g_chip->phy[i][1] = g_chip->phy[i][2] = v;
        g_chip->phy[i][0] = a;
        return g_chip->phy[i][1];
      }
    }
  }
  static void in_reset(uint32_t a) { g_chip->blind += !(at(kReset) & 1) && a != kReset && a != 0x7c060010; }
  // The chip goes on while the program looks only at its own memory, as it does when it waits for the boot ROM's answer
  std::recursive_mutex mx;
  void ticks() {
    std::thread([this] {
      for (;; std::this_thread::sleep_for(std::chrono::microseconds(100))) {
        std::lock_guard<std::recursive_mutex> l(mx);
        work();
      }
    }).detach();
  }
  uint32_t rr(uint32_t a) override {
    std::lock_guard<std::recursive_mutex> l(mx);
    in_reset(a);
    work();
    if (a >= kMb && a < kMb + 0x400) {
      if (g_chip->streaming) {
        g_chip->peeked += under_way();
        return 0x5555aaaa; // stale: the grant is held
      }
      if (a == kMb + SDR_MB_LOOPS)
        return g_chip->loops += !g_chip->cmd && !g_chip->deaf; // only while it waits for a command
    }
    if (a == 0x7c060010)
      return at(a) & 4;
    if (a == kLoader + 8) {
      const uint32_t left = g_chip->loader >> 32;
      return g_chip->addressed || g_chip->unused ? 0x04 : left && left == at(kLoader + 4) ? 0x04 : left ? left << 8 | 0x20 : 0x25;
    }
    if (a == _fwdl.regs + 12)
      return static_cast<uint32_t>(g_chip->loader);
    if (a == kMisc)
      return now_us() - g_chip->released < kRomStarts ? 3 : 0; // its power bits
    return at(a);
  }
  // every entry of the event ring holds a part of a packet that nobody has read
  void fill_ring() {
    // As many as fit, one less than there are: after a whole lap the index would be where it was
    const uint32_t first = (at(kEventRing + 8) + 1) % _rx_event.n;
    for (uint32_t i = 0; i < _rx_event.n - 1; i++)
      _rx_event.desc[(first + i) % _rx_event.n].ctrl = 1u << 31 | 2048u << 16;
    at(kEventRing + 12) = at(kEventRing + 8).load();
    g_chip->drained = 0;
  }
  void try_stop() { // between two packets, once the ring has room again
    if (!flow && g_chip->streaming && at(SDR_STOPREG) == SDR_STOPMAGIC && g_chip->drained > _rx_event.n / 2 && now_us() - g_chip->emptied > 700) {
      at(kMb + SDR_MB_DONE) = g_chip->done.load();
      g_chip->streaming = 0;
    }
  }
  void phy_set(uint32_t addr, uint32_t v) {
    phy(addr) = v;
    if (addr == kTone && v & 1u << 30 && !g_chip->carrier)
      g_chip->carrier = 1, g_chip->pulse = 0, g_chip->carriers++;
    if (addr == kRst && v == 0x38048)
      g_chip->pulse = !(phy(kTone) & 1u << 30);
    if (addr == kRst && !v && g_chip->pulse)
      g_chip->carrier = 0;
    if (!in_guard && (addr == kRst || addr == kTone || addr == 0x8308fc20)) // more kills fall here
      std::this_thread::sleep_for(std::chrono::microseconds(700));
  }
  // The boot ROM: takes a command some time after it was sent, and answers
  void rom() {
    const uint32_t at_cmd = at(_cmd.regs + 12);
    if (!g_chip->rom || at_cmd == at(_cmd.regs + 8) || !(at(kWfdma + 0x208) & 1))
      return;
    if (!g_chip->told)
      g_chip->told = now_us();
    if (now_us() - g_chip->told < 1500)
      return;
    const uint8_t *m = _cmd.buf + size_t{at_cmd} * _cmd.buf_size;
    if (m[36] == 1) { // where to, and how much
      at(kLoader) = le32(m + 64), at(kLoader + 4) = le32(m + 68);
      g_chip->loader = static_cast<uint64_t>(le32(m + 68)) << 32 | static_cast<uint32_t>(g_chip->loader);
      g_chip->unused = 0;
      const uint32_t e = at(kEventRing + 12);
      uint8_t *r = _rx_event.buf + size_t{e} * _rx_event.buf_size;
      std::memset(r, 0, 48);
      r[0] = 48, r[3] = 7 << 3; // (an event)
      r[29] = m[39];
      _rx_event.desc[e].ctrl = 3u << 30 | 48u << 16;
      at(kEventRing + 12) = (e + 1) % _rx_event.n;
    } else if (m[36] == 2) {
      g_chip->rom = 0; // the program has it
    }
    g_chip->told = 0;
    at(_cmd.regs + 12) = (at_cmd + 1) % _cmd.n;
  }
  bool send_firmware(const uint8_t *buf, size_t n) override {
    if (!in_guard) // more kills fall here
      std::this_thread::sleep_for(std::chrono::microseconds(1300));
    return PcieBus::send_firmware(buf, n);
  }
  void load() { // the loader takes the queue's entries
    for (int i = 0; i < 4096 && at(0x54000208) & 4 && at(kWfdma + 0x208) & 1; i++) { // (both ends of the DMA are on)
      const uint64_t was = g_chip->loader;
      const uint32_t left = was >> 32, idx = static_cast<uint32_t>(was);
      if (idx == at(_fwdl.regs + 8))
        return;
      const auto &d = _fwdl.desc[idx];
      const uint32_t ctrl = d.ctrl, n0 = ctrl >> 16 & 0x3fff, n1 = ctrl & 0x3fff;
      if (n0 + n1 > left || !n0 || (n1 && !(ctrl & 1u << 14))) {
        g_chip->bad++;
        return;
      }
      uint32_t to = (at(kLoader) - SDR_DPLAY_RING + at(kLoader + 4) - left) / 4;
      const bool rom = at(kLoader) == kEntry; // the program itself, not the ring
      uint32_t at_byte = at(kLoader + 4) - left;
      const auto part = [&](uint32_t iova, uint32_t n) {
        if (rom) { // it has to be the image that asks for room (SDR_ROOM); the guard only fills up what is missing
          for (uint32_t k = 0; k < n; k++, at_byte++)
            g_chip->bad += !in_guard && at_byte < sizeof sdr_fw_mt7961_vfio && _fwdl.buf[iova - _fwdl.buf_iova + k] != sdr_fw_mt7961_vfio[at_byte];
          return;
        }
        for (uint32_t k = 0; k < n; k += 4, to++)
          to < kRing ? void(g_chip->ram[to] = le32(_fwdl.buf + (iova - _fwdl.buf_iova) + k)) : void(g_chip->bad++);
      };
      part(d.buf0, n0), part(d.buf1, n1);
      g_chip->loader = static_cast<uint64_t>(left - n0 - n1) << 32 | (idx + 1) % _fwdl.n;
    }
  }
  void played() { // by the clock, 128 words at a time: later ones may still be changed (TX_LEAD); the tag and the report every 4096
    const int64_t piece_ns = int64_t{at(kDac + 16)} * 125 / 32;
    while ((now_us() - g_chip->play0) * 1000 >= static_cast<int64_t>(g_chip->play >> 32) * piece_ns) {
      const uint64_t was = g_chip->play;
      const uint32_t n = (was >> 32) * 128, lap = n / kRing, from = n % kRing;
      if (n % 4096 == 0) {
        if ((g_chip->ram[from + 4095] >> 14 & 1) != (lap & 1)) { // the ring is empty: off, then the host's list
          at(kDac + 32) = n;
          at(kDac + 40) = 4;
          at(kDac + 76) = static_cast<uint32_t>(was);
          phy_set(kTone, 0), phy_set(0x8308fc20, 0), phy_set(0x8309fc20, 0);
          g_chip->step = 0;
          g_chip->cmd = SDR_CMD_OPS;
          return;
        }
        at(kDac + 48) = n;
      }
      uint32_t sum = static_cast<uint32_t>(was);
      for (uint32_t i = 0; i < 128; i++)
        sum += g_chip->ram[from + i] & ~0x4000u;
      g_chip->play = static_cast<uint64_t>(n / 128 + 1) << 32 | sum;
    }
  }
  // The chip's own work. Each step can be done again: a kill may fall into the middle of one
  void work() {
    rom();
    if (g_chip->deaf) // its program hangs: only the loader still works
      return load();
    if (g_chip->cmd == SDR_CMD_DPLAY)
      played();
    load();
    if (g_chip->cmd == SDR_CMD_OPS) {
      for (uint32_t k; (k = g_chip->step) < 2 * SDR_MAX_OPS; g_chip->step = k + 1) {
        const uint32_t op = kMb + SDR_MB_OPS + 20 * (k / 2), addr = at(op);
        if (!addr)
          break;
        auto &p = phy(addr);
        if (k % 2)
          phy_set(addr, (at(op + 16) & ~at(op + 4)) | at(op + 8)), at(op + 12) = p.load();
        else
          at(op + 16) = p.load();
      }
      at(kMb + SDR_MB_DONE) = g_chip->done.load();
      g_chip->cmd = 0;
    }
    if (g_chip->cmd == SDR_CMD_STREAM && own_stream()) {
      g_chip->cmd = 0;
    } else if (g_chip->cmd == SDR_CMD_STREAM) {
      fill_ring();
      at(0x54000208) = 0; // it takes this direction for itself
      g_chip->streaming = 1;
      g_chip->cmd = 0;
    }
    try_stop();
  }
  void wr(uint32_t a, uint32_t v) override {
    std::lock_guard<std::recursive_mutex> l(mx);
    in_reset(a);
    work();
    write_reg(a, v);
    work();
  }
  void write_reg(uint32_t a, uint32_t v) {
    if (a != 0x7c060010 && a != kReset && (a < kWfdma || a >= kWfdma + 0x1000)) {
      g_chip->late += in_guard && g_chip->resets && !g_chip->again; // the program is gone by now
      g_chip->dirty = 1;
    }
    if (a >= kMb && a < kMb + 0x400 && g_chip->streaming)
      return;
    if (a == 0x7c060010) { // ownership: at once
      g_chip->asked += !(at(kReset) & 1);
      at(a) = v & 1 ? 4 : 0;
      return;
    }
    if (a == 0x18000140) {
      const bool was = at(a) & 1;
      if (was && !(v & 1)) {
        g_chip->rushed += now_us() - g_chip->released < kRomStarts;
        g_chip->bad += g_chip->cmd == SDR_CMD_DPLAY || g_chip->carrier || g_chip->loader >> 32 || static_cast<uint32_t>(g_chip->loader) != at(_fwdl.regs + 8);
        g_chip->resets += in_guard && !g_chip->streaming, g_chip->bad += g_chip->streaming && !stubborn;
        g_chip->dirty = 0;
        g_chip->held_since = now_us();
      } else if (!was && (v & 1)) {
        g_chip->released = now_us();
        g_chip->rom = g_chip->unused = 1, g_chip->told = 0;
        at(0x54000208) = 4;
        g_chip->cut += now_us() - g_chip->held_since < 50000;
      }
      at(a) = v & 1 ? 0x11 : 0;
      return;
    }
    if (a == kMb + SDR_MB_CMD) { // (the program on the chip takes it at once)
      g_chip->bad += g_chip->cmd != 0; // it is at another one
      g_chip->step = 0;
      g_chip->done = at(kMb + SDR_MB_DONE) + 1;
      g_chip->play = 0;
      g_chip->play0 = now_us();
      g_chip->plays += v == SDR_CMD_DPLAY;
      g_chip->cmd = v;
      return;
    }
    if (a == kLoader || a == kLoader + 4)
      g_chip->bad += g_chip->unused; // it would take 32 bytes and hang
    if (a == kLoader) {
      const uint32_t left = g_chip->loader >> 32;
      g_chip->rearmed += left && left != at(kLoader + 4);
      g_chip->addressed = 1;
      if (!in_guard) // more kills fall here, and before its first data
        std::this_thread::sleep_for(std::chrono::microseconds(rand() % 8 ? 0 : 300));
    }
    if (a == kLoader + 4) {
      at(a) = v;
      g_chip->addressed = 0;
      g_chip->loader = static_cast<uint64_t>(v) << 32 | static_cast<uint32_t>(g_chip->loader);
      return;
    }
    if (a == _fwdl.regs + 12) // the queue is made anew
      g_chip->loader = v;
    at(a) = v;
    if (a == kEventRing + 8)
      g_chip->drained++, g_chip->emptied = now_us();
    for (const uint32_t c : {0x7c004010u, 0x7c004050u})
      if (a == c + 4) { // the A-die bridge
        const uint32_t cmd = at(c), port = cmd >> 13 & 7, reg = cmd & 0xfff;
        if (cmd & 0x1000) // (its transmit bit)
          at(c + 8) = g_chip->adie[port][reg] | (reg == 0x1a4 && g_chip->carrier ? 0x20 : 0);
        else
          g_chip->adie[port][reg] = v;
      }
  }
  bool master() {
    uint16_t v = 0;
    return pread(cfg, &v, 2, 4) == 2 && v & 4;
  }
  void master_on() {
    const uint16_t v = 6;
    if (pwrite(cfg, &v, 2, 4) != 2)
      std::abort();
  }
};

// It transmits: packets of any length, short waits, ended in both ways, with a receive stream in between
[[noreturn]] void sender(Usb *u, struct mt7921_sdr *s, unsigned seed) {
  static const struct sdr_chip chip = {"sim", 0x7961, true, kRing, 1024, 10, 4, 3950000, 5850000, 0, nullptr, 0, {}, 0};
  std::mt19937 rnd(seed);
  s->chip = &chip;
  s->hz = 5805000000;
  s->band = 1;
  const user_tx_opts o{true, seed % 2 != 0, false, 80};
  const user_tx_queue q = tx_queue(u);
  if (user_tx_setup(s, &o, &q) != 0)
    _exit(10);
  std::vector<uint32_t> iq(20000);
  for (auto &w : iq)
    w = rnd();
  for (int k = 0;; k++) {
    uint32_t rate = rnd() % 2 ? 3200000 : 3900000, lead = rnd() % 2 ? 1536 : 0;
    if (k % 2) { // the loader's direction is off after it
      s->done0 = mt76_rr(s->dev, kMb + SDR_MB_DONE);
      mt76_wr(s->dev, kMb + SDR_MB_CMD, SDR_CMD_STREAM);
      for (int i = 0; i < 50; i++)
        u->pci->bus.poll_events([](const uint8_t *, size_t) {});
      s->streaming = true;
      stream_stop(u);
    }
    u->guard.feeding();
    user_tx_ctl(s, MT7921_SDR_TX_LEAD, &lead);
    if (user_tx_ctl(s, MT7921_SDR_TX_START, &rate) != 0)
      _exit(11);
    for (int n = rnd() % 6; n-- > 0;) {
      user_tx_write(s, iq.data(), 4 * (1 + rnd() % iq.size()));
      usleep_range(rnd() % 3000, 0);
    }
    if (k % 3 == 2) {
      user_tx_close(s, true);
      continue;
    }
    mt7921_sdr_tx_result t{};
    if (user_tx_ctl(s, MT7921_SDR_TX_STOP, &t) != 0)
      _exit(12);
    g_chip->wrong_end += t.end != 1; // (4: this PC was too busy)
  }
}

// The program: from the boot on, until it is killed
[[noreturn]] void program(Sim *sim, int say, bool boot, bool load, bool closing, unsigned send) {
  auto own = std::make_unique<Usb>();
  Usb *u = own.get();
  g_card = u;
  u->log = std::make_shared<Logger>();
  u->log->set_level(Logger::Level::Warn);
  u->lead = 0;
  u->pci = std::make_unique<wsdr::PcieLink>(std::unique_ptr<mt7921::PcieBus>(sim), "none", u->log);
  if (!u->guard.start({sim->cfg}, [u] {
        in_guard = true;
        g_chip->stage = u->guard.s->stage.load();
        g_chip->cut_off = !(Sim::at(kReset) & 1);
        wsdr::clean_up(u, [](struct mt792x_dev *) {
          g_chip->again = 1;
          return static_cast<Usb *>(g_card)->pci->bus.start() ? 0 : -EIO;
        });
        g_chip->idle = now_us() - g_chip->released;
      }))
    _exit(9);
  if (write(say, "g", 1) != 1)
    _exit(9);
  static struct mt7921_sdr sdr;
  sdr.dev = &u->dev;
  sdr.quiet = true;
  u->s = &sdr;
  mutex_init(&sdr.lock);
  u->guard.stage(wsdr::PcieGuard::kResetting);
  const auto ready = [&] { // the program runs and waits for a command
    sim->wr(0x7c060010, 2);
    sim->master_on();
    Sim::at(kWfdma + 0x208) = 5;
    g_chip->rom = g_chip->unused = 0;
    Sim::at(kEventRing + 8) = 63;
    for (int i = 0; i < 64; i++)
      mt76_wr(sdr.dev, kMb + 4 * i, 0);
    Sim::at(kMb + SDR_MB_DONE) = 0;
    u->guard.stage(wsdr::PcieGuard::kProgram);
    Sim::at(kMb + SDR_MB_CANARY) = SDR_CANARY;
    Sim::at(kMb + SDR_MB_STATE) = 1;
    Sim::at(kMb + SDR_MB_MAGIC) = SDR_BOOT_MAGIC;
    g_chip->booted = 1;
  };
  if ((boot || load || closing) && !sim->start()) // as it is: 50 ms in reset
    _exit(7);
  if (load) { // as mt7921e_sdr_boot() does it
    sim->ticks();
    static const uint8_t image[4] = {}; // (not used: the card gets its own)
    mt76_connac_mcu_init_download(nullptr, kEntry, 0, 0);
    if (mt76_mcu_send_firmware(nullptr, 0, image, sizeof image) || mt76_mcu_send_msg(nullptr, 0, nullptr, 0, false))
      _exit(13);
  }
  ready();
  if (send)
    sender(u, &sdr, send);
  for (uint32_t k = 0;; k++) {
    u32 ops[SDR_MAX_OPS][3];
    const int n = 1 + k % (SDR_MAX_OPS - 1);
    for (int i = 0; i < n; i++)
      ops[i][0] = 0x83000000 + 4 * ((k * 7 + i) % 300), ops[i][1] = 0xffff, ops[i][2] = k & 0xffff;
    sdr_mcu_ops(&sdr, ops, n);
    for (int i = 0; i < 12; i++) {
      sdr_rf_wr(&sdr, i & 1, 0x100 + 4 * ((k + i * 5) % 90), k * 31 + i);
      sdr_phy_upd(&sdr, 0x83010000 + 4 * ((k + i) % 60), 0xff, k & 0xff);
    }
    if (sdr.err)
      _exit(8);
    if (closing && k == 3) { // as the program ends
      {
        UsbCard c;
        c.u = std::move(own);
      }
      for (;;)
        pause();
    }
    if (k % 3 == 0) {
      mt76_wr(sdr.dev, SDR_STOPREG, 0);
      sdr.done0 = mt76_rr(sdr.dev, kMb + SDR_MB_DONE);
      mt76_wr(sdr.dev, kMb + SDR_MB_CMD, SDR_CMD_STREAM);
      if (g_chip->linger)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      for (int i = 0; i < 50; i++) // it reads: one entry given back at a time
        sim->poll_events([](const uint8_t *, size_t) {});
      sdr.streaming = true;
      stream_stop(u);
      if (sdr.streaming)
        sdr.streaming = false;
    }
  }
}
} // namespace

int main(int argc, char **argv) {
  const int rounds = argc > 1 ? std::atoi(argv[1]) : 300;
  std::mt19937 rnd(argc > 2 ? std::strtoul(argv[2], nullptr, 0) : 1);
  g_chip = static_cast<Chip *>(mmap(nullptr, sizeof(Chip), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  int failed = 0, streaming = 0, early = 0, in_reset = 0, touched = 0, carriers = 0, unplayed = 0, loads = 0, loads_cut = 0, closes = 0, halves = 0, plays = 0, ends = 0;
  prctl(PR_SET_CHILD_SUBREAPER, 1); // the guard's exit is seen here
  for (int r = 0; r < rounds; r++) {
    std::memset(static_cast<void *>(g_chip), 0, sizeof *g_chip);
    for (int p = 0; p < 8; p++)
      for (int i = 0; i < 0x1000; i++)
        g_chip->adie[p][i] = rnd() & (i == 0x1a4 ? ~0x20u : ~0u);
    static uint32_t before[8][0x1000];
    std::memcpy(before, static_cast<void *>(g_chip->adie), sizeof before);
    Sim *sim = new Sim;
    int say[2];
    if (pipe(say) != 0)
      return 2;
    const bool send = r % 2, boot = !send && r % 3 == 0, load = !send && r % 3 == 1, closing = r % 12 == 2, stream = r % 12 == 8; // killed during the chip's start, while it is loaded (every sixth each), while it is closed, while it receives
    const unsigned seed = send ? rnd() | 1u << 31 : 0;
    Sim::at(kReset) = 0x11;
    g_chip->linger = stream;
    const pid_t pid = fork();
    if (pid == 0) {
      close(say[0]);
      program(sim, say[1], boot, load, closing, seed);
    }
    close(say[1]);
    char c;
    if (read(say[0], &c, 1) != 1)
      return printf("no guard\n"), 1;
    close(say[0]);
    std::this_thread::sleep_for(std::chrono::microseconds(send ? rnd() % (r % 4 == 1 ? 9000 : 60000) : boot ? rnd() % 64000 : load ? (r % 12 == 4 ? 0 : 51000 + rnd() % 9000) : closing ? 50000 + rnd() % 70000 : r % 5 ? rnd() % 3000 : rnd() % 60));
    if (r % 12 == 4) { // while the loader waits for the rest
      for (int i = 0; !(g_chip->loader >> 32) && i < 20000; i++)
        std::this_thread::sleep_for(std::chrono::microseconds(20));
      std::this_thread::sleep_for(std::chrono::microseconds(rnd() % 1500));
    }
    for (int i = 0; stream && !g_chip->streaming && i < 20000; i++)
      std::this_thread::sleep_for(std::chrono::microseconds(20));
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    const uint32_t s = g_chip->streaming, b = g_chip->booted, held = !(Sim::at(kReset) & 1);
    const uint32_t on = g_chip->carrier, playing = g_chip->cmd == SDR_CMD_DPLAY, half = g_chip->loader >> 32 != 0;
    loads += load, loads_cut += load && half, closes += closing;
    streaming += s, early += !b, in_reset += held;
    carriers += on, unplayed += on && !playing, halves += half, plays += g_chip->plays, ends += g_chip->wrong_end;
    int st = 0;
    while (waitpid(-1, &st, 0) > 0) { // the guard
    }
    int wrong = 0;
    for (int p = 0; p < 8; p++)
      for (int i = 0; i < 0x1000; i++)
        wrong += g_chip->adie[p][i] != before[p][i];
    for (auto &p : g_chip->phy)
      touched += p[0] != 0, wrong += p[0] && p[1] != p[2];
    const uint32_t loader = g_chip->addressed || g_chip->loader >> 32 || static_cast<uint32_t>(g_chip->loader) != Sim::at(0x7c024408);
    if (loader || g_chip->rearmed || g_chip->carrier)
      printf("round %d: the loader: %s, told anew too early %u; carrier %u (at the kill %u, playing %u, half sent %u)\n", r, loader ? "not done" : "done", g_chip->rearmed.load(), g_chip->carrier.load(), on, playing, half);
    const bool cut_off = g_chip->cut_off || g_chip->stage == wsdr::PcieGuard::kResetting || g_chip->stage == wsdr::PcieGuard::kLoading;
    if (cut_off != g_chip->again)
      printf("round %d: killed at stage %u, started once more: %u\n", r, g_chip->stage.load(), g_chip->again.load());
    if (cut_off != g_chip->again || st || wrong || loader || g_chip->rearmed || g_chip->carrier || g_chip->streaming || g_chip->bad || g_chip->peeked || g_chip->blind || g_chip->late || g_chip->dirty || g_chip->rushed || g_chip->cut || g_chip->asked || Sim::at(kReset) != 0x11 ||
        (held && g_chip->idle < kRomStarts) || sim->master()) {
      failed++;
      printf("round %d: guard %#x, %d registers wrong, streaming %u (at the kill %u), bad %u, late %u, resets %u, bus master %d, touched in reset %u, booted %u, in reset %u, used since %u, rushed %u, cut short %u, asked in reset %u, idle %lld us, read while streaming %u\n", r, st, wrong,
             g_chip->streaming.load(), s, g_chip->bad.load(), g_chip->late.load(), g_chip->resets.load(), sim->master(), g_chip->blind.load(), b, held, g_chip->dirty.load(),
             g_chip->rushed.load(), g_chip->cut.load(), g_chip->asked.load(), static_cast<long long>(g_chip->idle), g_chip->peeked.load());
    }
    delete sim; // 16 MB of rings with it
  }
  printf("%d rounds: %d failed; killed %d while streaming, %d before the program ran, %d of them in reset; %d registers changed in all\n", rounds, failed, streaming, early, in_reset, touched);
  printf("killed %d while the program was loaded, %d of them with something missing; %d while it was closed\n", loads, loads_cut, closes);
  printf("killed %d with the carrier on, %d of them not playing yet or no more, %d with a transfer half sent; %d transmissions, %d ended too early\n", carriers, unplayed, halves, plays, ends);
  return failed != 0;
}
