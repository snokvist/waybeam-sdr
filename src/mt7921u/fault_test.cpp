// SPDX-License-Identifier: GPL-2.0-only
// Things that go wrong while it transmits, without a kill, on guard_test.cpp's made-up card: the carrier must go, and the next transmission must work.
//   mt_fault_test        one line a case; exit 0: all as they should
#define main guard_main
#include "guard_test.cpp"
#undef main

namespace {
uint32_t g_instream = 0; // writes to the loader and its direction during a receive stream
std::atomic<uint32_t> g_ordered{0}; // commands while it streams
struct Faulty : Sim {
  Faulty() : Sim(wsdr::PcieLink::kEvents) {}
  // A stream as the chip's program sends it: events of 5 entries, only as far as SDR_ROOM says, one gap for each time there is none; after STOP one more, late
  std::atomic<bool> quit{false};               // the test is over
  std::atomic<int64_t> stop_at{0}, last_at{0};    // STOP written; the last event sent, us
  // By the clock, not by where the chip's thread is: a busy PC may hold that one up
  bool under_way() override { return !flow || !stop_at || now_us() - std::max(stop_at.load(), last_at.load()) < 900; }
  std::thread chip;
  std::atomic<uint32_t> sent{0}, overfull{0}, most{0}; // events; tries without room in the ring; entries in it at most
  uint32_t used() { return (at(kEventRing + 12) + _rx_event.n - at(kEventRing + 8) - 1) % _rx_event.n; }
  uint32_t last() const { return _rx_event.n - 1; }
  std::atomic<bool> in_two{false}, again{false}; // after STOP: the late event comes in two parts; it is quiet for 2 ms, and then goes on for 3
  void send(uint32_t seq, uint32_t gaps, bool apart = false) {
    static uint8_t ev[SDR_EVT_HDR + 4 + SDR_EVT_PAYLOAD];
    const auto put = [](uint32_t o, uint32_t v) { std::memcpy(ev + o, &v, 4); };
    put(0, 0x38000000 | sizeof ev), put(SDR_EVT_GAPS, gaps), put(28, SDR_EVT_EID), put(32, SDR_EVT_EXT_EID), put(SDR_EVT_SEQ, seq), put(SDR_EVT_NONCE, mt7921_sdr_rx_state.nonce);
    for (uint32_t o = 0, n; o < sizeof ev; o += n) {
      const uint32_t e = at(kEventRing + 12);
      n = std::min<uint32_t>(sizeof ev - o, _rx_event.buf_size);
      std::memcpy(_rx_event.buf + size_t{e} * _rx_event.buf_size, ev + o, n);
      std::atomic_thread_fence(std::memory_order_seq_cst);
      _rx_event.desc[e].ctrl = 1u << 31 | (o + n == sizeof ev ? 1u << 30 : 0) | n << 16;
      at(kEventRing + 12) = (e + 1) % _rx_event.n;
      last_at = now_us();
      if (apart && !o)
        std::this_thread::sleep_for(std::chrono::microseconds(700));
    }
  }
  bool own_stream() override {
    if (!flow)
      return false;
    if (chip.joinable())
      chip.join();
    sent = 0, stop_at = 0, last_at = 0, g_chip->streaming = 1;
    chip = std::thread([this] {
      uint32_t gaps = 0;
      int64_t dry = 0; // since when there is no room, us
      for (bool stop = false; !stop;) {
        if (quit || !(at(kReset) & 1)) { // a reset ends it wherever it is
          g_chip->streaming = 0;
          return;
        }
        stop = at(SDR_STOPREG) == SDR_STOPMAGIC && !stubborn;
        if (stop && again) {
          std::this_thread::sleep_for(std::chrono::microseconds(2000));
          for (const int64_t end = now_us() + 3000; now_us() < end; std::this_thread::sleep_for(std::chrono::microseconds(100)))
            if (static_cast<int32_t>(at(SDR_ROOM) - sent * 16) > 0 && used() + 5 < _rx_event.n)
              send(sent, gaps), sent++;
          break;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(stop ? 600 : 20));
        if (stop && now_us() - stop_at > 900) // too late for one more
          break;
        if (static_cast<int32_t>(at(SDR_ROOM) - sent * 16) > 0) {
          gaps += dry && now_us() - dry > 1500;
          dry = 0;
          if (used() + 5 > _rx_event.n - 1) {
            overfull++;
            continue;
          }
          last_at = now_us();
          send(sent, gaps, stop && in_two);
          sent++;
          most = std::max(most.load(), used());
        } else if (!dry) {
          dry = now_us();
        }
      }
      at(kMb + SDR_MB_RESULT) = sent.load();
      at(kMb + SDR_MB_DONE) = g_chip->done.load();
      g_chip->streaming = 0;
    });
    return true;
  }
  ~Faulty() override {
    quit = true;
    if (chip.joinable())
      chip.join();
  }
  std::atomic<int> held{0};       // 1: the thread is held up for 0.6 s between a command's look at MB_DONE and the next
  std::atomic<int64_t> blind{0};  // until then (us) no command seems to be done; -1: from the next one on for 0.7 s, once the carrier is on
  int64_t blind_us = 800000;
  std::atomic<bool> lose{false};  // the next transfer: the loader waits for 64 bytes more than it gets
  bool asked = false, sleep = false;
  uint32_t rr(uint32_t a) override {
    const uint32_t v = Sim::rr(a);
    if (a == kMb + SDR_MB_DONE && g_chip->carrier && g_chip->cmd != SDR_CMD_DPLAY && asked) {
      if (blind == -1)
        blind = now_us() + blind_us;
      if (held == 1) {
        held = 2, asked = false, sleep = true;
        return v - 1;
      }
    }
    if (sleep && a == kMb + SDR_MB_CANARY) {
      sleep = false;
      std::this_thread::sleep_for(std::chrono::milliseconds(600));
    }
    return a == kMb + SDR_MB_DONE && now_us() < blind ? 0x7777 : v;
  }
  int pieces = -1; // of a download, that still go out
  bool send_firmware(const uint8_t *buf, size_t n) override { return pieces && (pieces--, Sim::send_firmware(buf, n)); }
  void wr(uint32_t a, uint32_t v) override {
    asked |= a == kMb + SDR_MB_CMD;
    g_ordered += g_chip->streaming && a == kMb + SDR_MB_CMD;
    if (a == SDR_STOPREG && v == SDR_STOPMAGIC)
      stop_at = now_us();
    g_instream += g_chip->streaming && (a == 0x54000208 || a == kLoader || a == kLoader + 4 || a == _fwdl.regs + 8);
    Sim::wr(a, v + (a == kLoader + 4 && lose.exchange(false) ? 64 : 0));
  }
};
Faulty *g_sim;

std::unique_ptr<UsbCard> make(bool mt7922 = false) {
  static const struct sdr_chip chips[] = {{"sim", 0x7961, true, kRing, 1024, 10, 4, 3950000, 5850000, 0, nullptr, 0, {}, 0}, {"sim", 0x7922, false, kRing, 1024, 10, 4, 3950000, 5850000, 0, nullptr, 0, {}, 0}};
  std::memset(static_cast<void *>(g_chip), 0, sizeof *g_chip);
  Sim::at(kReset) = 0x11;
  auto c = std::make_unique<UsbCard>();
  c->u = std::make_unique<Usb>();
  Usb *u = c->u.get();
  g_card = u;
  u->log = std::make_shared<Logger>();
  u->log->set_level(Logger::Level::Silent);
  u->lead = 0;
  g_sim = new Faulty;
  u->pci = std::make_unique<wsdr::PcieLink>(std::unique_ptr<mt7921::PcieBus>(g_sim), "none", u->log);
  if (!u->guard.start({g_sim->cfg}, [u] { in_guard = true, wsdr::clean_up(u, [](struct mt792x_dev *) { return 0; }); }))
    std::abort();
  static struct mt7921_sdr sdr;
  sdr = {};
  sdr.dev = &u->dev, sdr.quiet = true, sdr.chip = &chips[mt7922], sdr.hz = 5805000000, sdr.band = 1;
  u->s = &sdr;
  mutex_init(&sdr.lock);
  u->guard.stage(wsdr::PcieGuard::kResetting);
  if (!g_sim->start())
    std::abort();
  g_chip->rom = g_chip->unused = 0; // (the program is loaded)
  Sim::at(kEventRing + 8) = g_sim->last();
  for (int i = 0; i < 64; i++)
    mt76_wr(sdr.dev, kMb + 4 * i, 0);
  Sim::at(kMb + SDR_MB_CANARY) = SDR_CANARY, Sim::at(kMb + SDR_MB_STATE) = 1, Sim::at(kMb + SDR_MB_MAGIC) = SDR_BOOT_MAGIC;
  u->guard.stage(wsdr::PcieGuard::kProgram);
  const user_tx_opts o{true, false, false, 80};
  const user_tx_queue q = tx_queue(u);
  if (user_tx_setup(&sdr, &o, &q) != 0)
    std::abort();
  u->tx = sdr.up = true;
  mt7921_sdr_rx_state.ring_size = 1 << 20;
  u->ring.resize(1 << 20);
  u->brk.assign(4096, 0);
  u->pci->receive([u](const uint8_t *p, size_t n) { take(u, p, n); }, [] { return true; }, [u](bool) { u->cv.notify_all(); });
  return c;
}
int g_wrong = 0;
void check(const char *what, bool ok) {
  std::printf("  %s %s\n", ok ? "ok   " : "WRONG", what);
  g_wrong += !ok;
}
uint32_t g_rate = 3200000;
bool sends(UsbCard &c) { // a whole transmission
  mt7921_sdr_tx_result t{};
  std::vector<uint32_t> iq(20000, 0x10001000);
  return c.ctl(MT7921_SDR_TX_START, &g_rate) == 0 && c.write(iq.data(), iq.size() * 4) == static_cast<ssize_t>(iq.size() * 4) && c.ctl(MT7921_SDR_TX_STOP, &t) == 0 && t.end == 1 &&
         t.samples == iq.size() && !g_chip->carrier;
}
void close(std::unique_ptr<UsbCard> &c) {
  const uint32_t bad = g_chip->bad;
  c.reset();
  check("closed: no carrier, nothing half sent, no reset before that", !g_chip->carrier && !(g_chip->loader >> 32) && g_chip->bad == bad);
}
} // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  g_chip = static_cast<Chip *>(mmap(nullptr, sizeof(Chip), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  mt7921_sdr_tx_result t{};
  std::vector<uint32_t> iq(20000, 0x10001000);
  {
    std::puts("the program can't be loaded: its second piece doesn't go out");
    auto c = make();
    c->u->pci->closing = true, c->u->pci->thread.join(); // (it reads the ROM's answers itself)
    static const uint8_t image[4] = {}; // (not used: the card gets its own)
    c->u->guard.stage(wsdr::PcieGuard::kResetting);
    check("the chip starts", g_sim->start());
    mt76_connac_mcu_init_download(nullptr, kEntry, 0, 0);
    g_sim->pieces = 1;
    check("the load fails", mt76_mcu_send_firmware(nullptr, 0, image, sizeof image) != 0);
    check("and the loader waits for nothing", !(g_chip->loader >> 32) && !g_chip->unused);
    g_sim->pieces = -1;
    c->u->s = nullptr;
    close(c);
  }
  {
    std::puts("held up for 0.6 s while a command of TX_START is done");
    auto c = make();
    g_sim->held = 1;
    check("the start goes on, and ends well", sends(*c) && g_sim->held == 2);
    close(c);
  }
  {
    std::puts("a command of TX_START isn't done within its time, and the next ones are");
    auto c = make();
    g_sim->blind = -1;
    check("the start fails", c->ctl(MT7921_SDR_TX_START, &g_rate) != 0);
    check("and the carrier is off at once", !g_chip->carrier);
    close(c);
  }
  {
    std::puts("the same, until it is closed");
    auto c = make();
    g_sim->blind = -1, g_sim->blind_us = 60000000;
    check("the start fails", c->ctl(MT7921_SDR_TX_START, &g_rate) != 0 && g_chip->carrier);
    g_sim->blind = 0;
    close(c);
  }
  {
    std::puts("a transfer breaks off");
    auto c = make();
    check("it starts", c->ctl(MT7921_SDR_TX_START, &g_rate) == 0 && c->write(iq.data(), iq.size() * 4) > 0);
    g_sim->lose = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    c->ctl(MT7921_SDR_TX_STOP, &t);
    check("it ends by itself (2), without a carrier", t.end == 2 && !g_chip->carrier);
    check("and the next one works", sends(*c));
    mt7921_sdr_start st{40, 5805};
    check("then it receives", c->ctl(MT7921_SDR_START, &st) == 0 && g_chip->streaming);
    close(c);
    check("the loader was left alone while it received", g_instream == 0);
    check("the mailbox was read only once the ring was empty", g_chip->peeked == 0);
  }
  for (const bool can : {true, false}) {
    std::puts(can ? "both chains at 20 MS/s: an MT7922" : "... and not an MT7921");
    auto c = make(can);
    const auto refused = [&](unsigned long cmd, const void *arg) { return c->ctl(cmd, arg) != 0 && errno == EINVAL; };
    uint32_t slowest = 0;
    check("it says how slow it can", c->ctl(MT7921_SDR_LOWEST, &slowest) == 0 && slowest == (can ? 20 : 40));
    mt7921_sdr_start st{20, 5805};
    uint32_t chain = 0;
    check("not with one chain", c->ctl(MT7921_SDR_CHAIN, &chain) == 0 && refused(MT7921_SDR_START, &st) && !g_chip->streaming);
    chain = 2;
    check(can ? "with both" : "nor with both", c->ctl(MT7921_SDR_CHAIN, &chain) == 0 && (can ? c->ctl(MT7921_SDR_START, &st) == 0 && g_chip->streaming : refused(MT7921_SDR_START, &st)));
    if (can) {
      chain = 1;
      check("not to one chain while it runs", refused(MT7921_SDR_CHAIN, &chain) && g_chip->streaming);
      check("it stops", c->ctl(MT7921_SDR_STOP, nullptr) == 0 && !g_chip->streaming);
      st.rate_msps = 320, chain = 2;
      uint32_t one = 0;
      check("and not to both while one runs at 320", c->ctl(MT7921_SDR_CHAIN, &one) == 0 && c->ctl(MT7921_SDR_START, &st) == 0 && refused(MT7921_SDR_CHAIN, &chain) && g_chip->streaming);
      check("it stops", c->ctl(MT7921_SDR_STOP, nullptr) == 0 && !g_chip->streaming);
    }
    close(c);
  }
  {
    std::puts("it receives, and nobody reads for a while");
    auto c = make();
    g_sim->flow = true;
    const auto &r = mt7921_sdr_rx_state;
    mt7921_sdr_start st{40, 5805};
    for (const int hold : {0, 150, 0}) {
      check("a stream starts", c->ctl(MT7921_SDR_START, &st) == 0);
      std::this_thread::sleep_for(std::chrono::milliseconds(80));
      uint32_t stood = 0;
      if (hold) {
        std::lock_guard<std::mutex> l(c->u->m); // take() waits for it
        std::this_thread::sleep_for(std::chrono::milliseconds(hold));
        const uint32_t n = g_sim->sent;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        stood = n && n == g_sim->sent;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      check("it stops", c->ctl(MT7921_SDR_STOP, nullptr) == 0 && !g_chip->streaming);
      check("every event came, in order", r.packets == g_sim->sent && r.packets > wsdr::PcieLink::kRoom && !r.seq_gaps && !r.bad_len && !r.bad_nonce);
      check(hold ? "the chip waited meanwhile, for one gap" : "without a gap", stood == (hold > 0) && r.dev_gaps == (hold > 0));
      check("the ring was never full", !g_sim->overfull && g_sim->most <= wsdr::PcieLink::kRoom * 5);
      check("the mailbox was read only once nothing came any more", g_chip->peeked == 0);
      check("and TX1's base is 0 again", !Sim::at(SDR_ROOM));
      bool still = false; // the program was suspended during the stop: the time is over, and the ring long quiet
      for (int tries = 0; !still && tries < 3; tries++)
        still = c->u->pci->settle(wsdr::PcieLink::now_us() - 1);
      check("a late look finds it quiet", still);
    }
    close(c);
  }
  // Each up to 3 times: on a busy PC a thread may be held up between the end of the silence and the look
  const auto clean = [&](const char *what, auto prepare, auto stop) {
    bool good = false;
    for (int tries = 0; !good && tries < 3; tries++) {
      auto c = make();
      g_sim->flow = true;
      prepare(*c);
      mt7921_sdr_start st{40, 5805};
      check("a stream starts", c->ctl(MT7921_SDR_START, &st) == 0);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      check("it stops", stop(*c));
      good = g_chip->peeked == 0;
      close(c);
    }
    check(what, good);
  };
  const auto by_ioctl = [](UsbCard &c) { return c.ctl(MT7921_SDR_STOP, nullptr) == 0 && !g_chip->streaming; };
  std::puts("the last event comes in two parts, 0.7 ms apart");
  clean("the mailbox was read after the second", [](UsbCard &) { g_sim->in_two = true; }, by_ioctl);
  std::puts("the same, without the thread, as in the guard");
  clean("the mailbox was read after the second", [](UsbCard &) { g_sim->in_two = true; }, [](UsbCard &c) {
    auto &p = *c.u->pci;
    p.closing = true, p.thread.join(), p.closing = false;
    p.bus.wr(SDR_STOPREG, SDR_STOPMAGIC);
    const bool quiet = p.settle(wsdr::PcieLink::now_us() + 3000000);
    p.bus.rr(kMb + SDR_MB_CANARY);
    for (int i = 0; g_chip->streaming && i < 1000; i++)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    c.u->s->streaming = false;
    return quiet && !g_chip->streaming;
  });
  std::puts("it is quiet for 2 ms, and then goes on");
  clean("the mailbox was read only while it was quiet", [](UsbCard &) { g_sim->again = true; }, by_ioctl);
  {
    std::puts("it receives, and doesn't stop");
    // On a busy PC the made-up chip may be held up itself, and is quiet for 1 ms: then once more
    bool unread = false;
    for (int tries = 0; !unread && tries < 3; tries++) {
      auto c = make();
      g_sim->flow = true;
      mt7921_sdr_start st{40, 5805};
      check("a stream starts", c->ctl(MT7921_SDR_START, &st) == 0);
      c->u->s->undo[0] = {}, c->u->s->undo[0].kind = SDR_UNDO_MCU, c->u->s->nundo = 1; // something only the chip's program could put back
      g_sim->stubborn = true;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      const uint32_t before = g_ordered;
      close(c); // 3 s
      check("no command after that", g_ordered == before);
      unread = g_chip->peeked == 0;
    }
    check("no look at the mailbox", unread);
  }
  {
    std::puts("the card seems to be gone");
    auto c = make();
    c->ctl(MT7921_SDR_TX_START, &g_rate), c->write(iq.data(), iq.size() * 4);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    c->u->gone = true;
    c->ctl(MT7921_SDR_TX_STOP, &t);
    check("TX_STOP still ends it", !g_chip->carrier && t.end); // (1; on a busy PC it may have run dry before)
    c->u->gone = false;
    close(c);
  }
  const auto gone_in = [](auto what, int ms) {
    for (; ms > 0 && !what(); ms -= 10)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return ms > 0;
  };
  const auto child = [&](bool adie) { // it transmits again and again
    std::fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
      auto c = make();
      g_chip->guard = static_cast<uint32_t>(c->u->guard.pid());
      for (int k = 0; adie && k < 20; k++)
        sdr_rf_wr(c->u->s, k & 1, static_cast<u16>(0x100 + 4 * k), 0x1234);
      for (;;)
        if (c->ctl(MT7921_SDR_TX_START, &g_rate) != 0 || c->write(iq.data(), iq.size() * 4) < 0 || c->ctl(MT7921_SDR_TX_STOP, &t) != 0)
          _exit(3);
    }
    return pid;
  };
  prctl(PR_SET_CHILD_SUBREAPER, 1);
  {
    std::puts("stopped with the transmitter on and nothing playing");
    const pid_t pid = child(false);
    const auto is_bare = [] { return Sim::phy(kTone) & 1u << 30 && g_chip->cmd != SDR_CMD_DPLAY; };
    while (!(g_chip->plays && is_bare())) {
    }
    kill(pid, SIGSTOP);
    waitpid(pid, nullptr, WUNTRACED);
    const bool bare = is_bare();
    if (!bare) {
      std::puts("        (missed the moment: not tested)"), g_wrong++;
    } else {
      check("the carrier goes within 5 s", gone_in([] { return !g_chip->carrier; }, 5000));
      int st = 0;
      waitpid(pid, &st, 0);
      check("the program was ended", WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
    }
    kill(pid, bare ? 0 : SIGKILL);
    while (waitpid(-1, nullptr, 0) > 0) {
    }
    check("the chip was reset, nothing left", Sim::at(kReset) == 0x11 && !g_chip->carrier && !(g_chip->loader >> 32) && !g_chip->bad);
  }
  {
    std::puts("stopped while it plays, and on again");
    const pid_t pid = child(false);
    while (g_chip->plays < 3 || g_chip->cmd != SDR_CMD_DPLAY) {
    }
    kill(pid, SIGSTOP);
    std::this_thread::sleep_for(std::chrono::milliseconds(4500));
    check("it is not ended", waitpid(pid, nullptr, WNOHANG) == 0);
    kill(pid, SIGKILL);
    while (waitpid(-1, nullptr, 0) > 0) {
    }
    check("no carrier", !g_chip->carrier && !(g_chip->loader >> 32));
  }
  {
    std::puts("the guard is gone");
    auto c = make();
    kill(c->u->guard.pid(), SIGKILL);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check("nothing is sent", c->ctl(MT7921_SDR_TX_START, &g_rate) != 0 && !g_chip->carriers);
    close(c); // (and this program goes on: no SIGPIPE)
  }
  {
    std::puts("killed, and the chip's program doesn't answer, with a transfer half sent");
    const pid_t pid = child(true);
    while (g_chip->plays < 3 || g_chip->cmd != SDR_CMD_DPLAY) {
    }
    kill(static_cast<pid_t>(g_chip->guard), SIGSTOP);
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    g_chip->deaf = 1;
    Sim::at(kLoader) = SDR_DPLAY_RING, Sim::at(kLoader + 4) = 8192;
    g_chip->loader = 6144ull << 32 | Sim::at(0x7c024408);
    kill(static_cast<pid_t>(g_chip->guard), SIGCONT);
    while (waitpid(-1, nullptr, 0) > 0) {
    }
    int left = 0;
    for (int k = 0; k < 20; k++)
      left += g_chip->adie[k & 1][0x100 + 4 * k] == 0x1234;
    check("the transfer was ended", !(g_chip->loader >> 32));
    check("the A-die is as it was", left == 0);
    check("the chip was reset", Sim::at(kReset) == 0x11);
  }
  std::printf("%d wrong\n", g_wrong);
  return g_wrong != 0;
}
