// mt_half_test BDF N... : the loader told to expect 8 KiB, given only N of it: what it reports, and whether user_tx_finish_download() ends it (transmitter off)
#include "card.cpp"

#include <csignal>
#include <sys/time.h>
int main(int argc, char **argv) {
  auto log = std::make_shared<Logger>();
  if (argc > 3 && !std::strcmp(argv[2], "load")) { // BDF load US: killed US microseconds after the boot ROM began to load the program (transmitter off)
    static long us;
    us = std::max(1l, std::atol(argv[3]));
    signal(SIGALRM, [](int) { raise(SIGKILL); });
    wsdr::PcieGuard::on_stage = [](uint32_t stage) {
      const itimerval in = {{0, 0}, {0, us}};
      if (stage == wsdr::PcieGuard::kLoading)
        setitimer(ITIMER_REAL, &in, nullptr);
    };
    auto c = wsdr::mt_vfio_open(log, argv[1], {false, false, true, 0});
    std::printf("it was up before the kill\n");
    pause();
    return 1;
  }
  if (argc > 2 && !std::strcmp(argv[2], "stop")) { // BDF stop HZ: suspended (or with "kill" as well: killed) with the transmitter on and nothing playing. WSDR_MT_TX=on: it TRANSMITS a bare carrier
    auto c = wsdr::mt_vfio_open(log, argv[1], wsdr::mt_tx_env());
    static bool die;
    die = argc > 4;
    static_cast<Usb *>(g_card)->guard.before_play = [] { raise(die ? SIGKILL : SIGSTOP); };
    const uint64_t hz = std::strtoull(argv[3], nullptr, 0);
    uint32_t rate = 3200000;
    const int rc = c->ctl(MT7921_SDR_TUNE, &hz) ?: c->ctl(MT7921_SDR_TX_START, &rate);
    std::printf("it went on: %d\n", rc);
    return 1;
  }
  auto c = wsdr::mt_vfio_open(log, argv[1], {false, false, true, 0});
  Usb *u = g_card;
  auto &bus = u->pci->bus;
  for (int k = 2; k < argc; k++) {
    const int arg = std::atoi(argv[k]); // -1: not even the length
    const uint32_t n = std::max(arg, 0);
    const auto q = tx_queue(u);
    auto *d = static_cast<mt76_desc *>(q.desc);
    bus.wr(0x54000208, bus.rr(0x54000208) | 4);
    std::printf("before %08x ", bus.rr(0x54000808));
    bus.wr(0x54000800, SDR_DPLAY_RING);
    std::printf("| address given %08x ", bus.rr(0x54000808));
    if (arg >= 0)
      bus.wr(0x54000804, 8192);
    const uint32_t a = bus.rr(0x54000808), b = bus.rr(0x54000808);
    usleep_range(200, 200);
    std::printf("| told %08x %08x, later %08x ", a, b, bus.rr(0x54000808));
    if (n) {
      d[q.head].buf0 = q.iova, d[q.head].buf1 = 0, d[q.head].info = 0, d[q.head].ctrl = n << 16 | 1u << 30;
      __sync_synchronize();
      bus.wr(q.regs + 8, (q.head + 1) % q.n);
      const uint32_t c0 = bus.rr(0x54000808);
      usleep_range(500, 500);
      std::printf("| sent %u: %08x, later %08x ", n, c0, bus.rr(0x54000808));
    }
    const auto q2 = tx_queue(u);
    const int r = user_tx_finish_download(&u->dev, &q2);
    std::printf("| finished %d, now %08x\n", r, bus.rr(0x54000808));
    std::fflush(stdout);
    if (r != (n ? 8192 - static_cast<int>(n) : 128) || bus.rr(0x54000808) != 0x25)
      return 1;
  }
  uint32_t rate = 3200000; // and it still transmits as it should
  const uint64_t hz = 5745000000;
  mt7921_sdr_tx_result t{};
  std::vector<uint32_t> iq(100000, 0x10001000);
  const int rc = c->ctl(MT7921_SDR_TUNE, &hz) ?: c->ctl(MT7921_SDR_TX_START, &rate);
  const long w = c->write(iq.data(), iq.size() * 4);
  c->ctl(MT7921_SDR_TX_STOP, &t);
  std::printf("then: rc %d, %ld bytes, end %u, %llu samples\n", rc, w, t.end, static_cast<unsigned long long>(t.samples));
  return t.end != 1;
}
