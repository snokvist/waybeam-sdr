// SPDX-License-Identifier: GPL-2.0-only
// The guard (pcie_guard.h) against a made-up card in shared memory: a program that tunes, sets gains and streams is killed with SIGKILL at a
// random moment, and the card must then be as it was: every register back, the stream ended, the chip reset, no DMA.
//   mt_guard_test [ROUNDS [SEED]]
#include "card.cpp"

#include <cstdio>
#include <sys/mman.h>

namespace {
constexpr uint32_t kMb = SDR_MAILBOX, kWfdma = 0x7c024000, kEventRing = kWfdma + 0x500;
struct Chip { // all of it in memory that outlives the program
  std::atomic<uint32_t> bar[0x140000 / 4];
  std::atomic<uint32_t> adie[8][0x1000];
  std::atomic<uint32_t> phy[4096][2]; // address, value: what only the chip's own processor reaches
  std::atomic<uint32_t> loops, streaming, drained, resets, bad, late;
  std::atomic<uint32_t> booted;
  std::atomic<int64_t> held_since;     // us
  std::atomic<uint32_t> cut, asked;    // resets shorter than 50 ms; ownership asked for during one
  std::atomic<uint32_t> again;         // the guard started it once more
  std::atomic<uint32_t> dirty, rushed; // something was done to it since its last reset; resets while its boot ROM started
  std::atomic<int64_t> released;       // when it last came out of reset, us
  std::atomic<int64_t> idle;           // how long that was ago when the guard was done
  std::atomic<uint32_t> cmd, step, done; // the command the chip is at, how far, and MB_DONE after it: it goes on when the program is dead
};
Chip *g_chip;
bool in_guard = false;
constexpr uint32_t kReset = 0x18000140, kMisc = 0x7c0600f0;
constexpr int64_t kRomStarts = 1100; // us
int64_t now_us() { return std::chrono::duration_cast<std::chrono::microseconds>(clk::now().time_since_epoch()).count(); }

struct Sim : mt7921::PcieBus {
  int cfg;
  bool stuck_ring = false;
  Sim() : PcieBus("0000:00:00.0", 64) {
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
        g_chip->phy[i][1] = a * 2654435761u;
        g_chip->phy[i][0] = a;
        return g_chip->phy[i][1];
      }
    }
  }
  uint32_t rr(uint32_t a) override {
    work();
    if (a >= kMb && a < kMb + 0x400) {
      if (g_chip->streaming)
        return 0x5555aaaa; // stale: the grant is held
      if (a == kMb + SDR_MB_LOOPS)
        return ++g_chip->loops;
    }
    if (a == 0x7c060010)
      return at(a) & 4;
    if (a == kMisc)
      return now_us() - g_chip->released < kRomStarts ? 3 : 0; // its power bits
    return at(a);
  }
  // every entry of the event ring holds a part of a packet that nobody has read
  void fill_ring() {
    for (uint32_t i = 0; i < _rx_event.n; i++)
      _rx_event.desc[i].ctrl = 1u << 31 | 2048u << 16;
    at(kEventRing + 12) = at(kEventRing + 8).load();
    g_chip->drained = 0;
  }
  void try_stop() { // between two packets, once the ring has room again
    if (g_chip->streaming && at(SDR_STOPREG) == SDR_STOPMAGIC && g_chip->drained > _rx_event.n / 2) {
      at(kMb + SDR_MB_DONE) = g_chip->done.load();
      g_chip->streaming = 0;
    }
  }
  // The chip's own work. Each step can be done again: a kill may fall into the middle of one
  void work() {
    if (g_chip->cmd == SDR_CMD_OPS) {
      for (uint32_t k; (k = g_chip->step) < 2 * SDR_MAX_OPS; g_chip->step = k + 1) {
        const uint32_t op = kMb + SDR_MB_OPS + 20 * (k / 2), addr = at(op);
        if (!addr)
          break;
        auto &p = phy(addr);
        if (k % 2)
          p = (at(op + 16) & ~at(op + 4)) | at(op + 8), at(op + 12) = p.load();
        else
          at(op + 16) = p.load();
      }
      at(kMb + SDR_MB_DONE) = g_chip->done.load();
      g_chip->cmd = 0;
    }
    if (g_chip->cmd == SDR_CMD_STREAM) {
      fill_ring();
      g_chip->streaming = 1;
      g_chip->cmd = 0;
    }
    try_stop();
  }
  void wr(uint32_t a, uint32_t v) override {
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
        g_chip->resets += in_guard && !g_chip->streaming, g_chip->bad += g_chip->streaming;
        g_chip->dirty = 0;
        g_chip->held_since = now_us();
      } else if (!was && (v & 1)) {
        g_chip->released = now_us();
        g_chip->cut += now_us() - g_chip->held_since < 50000;
      }
      at(a) = v & 1 ? 0x11 : 0;
      return;
    }
    if (a == kMb + SDR_MB_CMD) { // (the program on the chip takes it at once)
      g_chip->step = 0;
      g_chip->done = at(kMb + SDR_MB_DONE) + 1;
      g_chip->cmd = v;
      return;
    }
    at(a) = v;
    if (a == kEventRing + 8)
      g_chip->drained++;
    for (const uint32_t c : {0x7c004010u, 0x7c004050u})
      if (a == c + 4) { // the A-die bridge
        const uint32_t cmd = at(c), port = cmd >> 13 & 7, reg = cmd & 0xfff;
        if (cmd & 0x1000)
          at(c + 8) = g_chip->adie[port][reg].load();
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

// The program: from the boot on, until it is killed
[[noreturn]] void program(Sim *sim, int say, bool boot) {
  auto own = std::make_unique<Usb>();
  Usb *u = own.get();
  g_card = u;
  u->log = std::make_shared<Logger>();
  u->log->set_level(Logger::Level::Warn);
  u->lead = 0;
  u->pci = std::make_unique<wsdr::PcieLink>(std::unique_ptr<mt7921::PcieBus>(sim), "none", u->log);
  if (!u->guard.start(*sim, [u] {
        in_guard = true;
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
  if (boot && !sim->start()) // as it is: 50 ms in reset
    _exit(7);
  sim->wr(0x7c060010, 2);
  sim->master_on();
  Sim::at(kEventRing + 8) = 63;
  for (int i = 0; i < 64; i++)
    mt76_wr(sdr.dev, kMb + 4 * i, 0);
  Sim::at(kMb + SDR_MB_DONE) = 0;
  u->guard.stage(wsdr::PcieGuard::kProgram);
  Sim::at(kMb + SDR_MB_CANARY) = SDR_CANARY;
  Sim::at(kMb + SDR_MB_STATE) = 1;
  Sim::at(kMb + SDR_MB_MAGIC) = SDR_BOOT_MAGIC;
  g_chip->booted = 1;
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
    if (k % 3 == 0) {
      mt76_wr(sdr.dev, SDR_STOPREG, 0);
      sdr.done0 = mt76_rr(sdr.dev, kMb + SDR_MB_DONE);
      mt76_wr(sdr.dev, kMb + SDR_MB_CMD, SDR_CMD_STREAM);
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
  int failed = 0, streaming = 0, early = 0, in_reset = 0, touched = 0;
  prctl(PR_SET_CHILD_SUBREAPER, 1); // the guard's exit is seen here
  for (int r = 0; r < rounds; r++) {
    std::memset(static_cast<void *>(g_chip), 0, sizeof *g_chip);
    for (int p = 0; p < 8; p++)
      for (int i = 0; i < 0x1000; i++)
        g_chip->adie[p][i] = rnd();
    static uint32_t before[8][0x1000];
    std::memcpy(before, static_cast<void *>(g_chip->adie), sizeof before);
    Sim *sim = new Sim;
    int say[2];
    if (pipe(say) != 0)
      return 2;
    const bool boot = r % 3 == 0; // killed during the chip's start: every third
    Sim::at(kReset) = 0x11;
    const pid_t pid = fork();
    if (pid == 0) {
      close(say[0]);
      program(sim, say[1], boot);
    }
    close(say[1]);
    char c;
    if (read(say[0], &c, 1) != 1)
      return printf("no guard\n"), 1;
    close(say[0]);
    std::this_thread::sleep_for(std::chrono::microseconds(boot ? rnd() % 64000 : r % 5 ? rnd() % 3000 : rnd() % 60));
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    const uint32_t s = g_chip->streaming, b = g_chip->booted, held = !(Sim::at(kReset) & 1);
    streaming += s, early += !b, in_reset += held;
    int st = 0;
    while (waitpid(-1, &st, 0) > 0) { // the guard
    }
    int wrong = 0;
    for (int p = 0; p < 8; p++)
      for (int i = 0; i < 0x1000; i++)
        wrong += g_chip->adie[p][i] != before[p][i];
    for (auto &p : g_chip->phy)
      touched += p[0] != 0, wrong += p[0] && p[1] != p[0] * 2654435761u;
    if (st || wrong || g_chip->streaming || g_chip->bad || g_chip->late || g_chip->dirty || g_chip->rushed || g_chip->cut || g_chip->asked || Sim::at(kReset) != 0x11 ||
        (held && g_chip->idle < kRomStarts) || sim->master()) {
      failed++;
      printf("round %d: guard %#x, %d registers wrong, streaming %u (at the kill %u), bad %u, late %u, resets %u, bus master %d, booted %u, in reset %u, used since %u, rushed %u, cut short %u, asked in reset %u, idle %lld us\n", r, st, wrong,
             g_chip->streaming.load(), s, g_chip->bad.load(), g_chip->late.load(), g_chip->resets.load(), sim->master(), b, held, g_chip->dirty.load(),
             g_chip->rushed.load(), g_chip->cut.load(), g_chip->asked.load(), static_cast<long long>(g_chip->idle));
    }
    delete sim; // 16 MB of rings with it
  }
  printf("%d rounds: %d failed; killed %d while streaming, %d before the program ran, %d of them in reset; %d registers changed in all\n", rounds, failed, streaming, early, in_reset, touched);
  return failed != 0;
}
