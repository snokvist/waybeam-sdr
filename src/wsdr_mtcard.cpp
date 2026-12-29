// SPDX-License-Identifier: GPL-2.0-only
// wsdr_mtcard — a MediaTek PCIe card on vfio-pci for another program: mediatek/tools/sdr_tx.py and tx_null.py start it where there is no /dev/mt7921_sdr.
// It opens the card (which one: argv[1], its pid; none: the first there is) and answers on its standard input, a socket, until the other end closes it:
//   request  u32 what, u32 bytes, the bytes      what: 0 write() of samples, else an ioctl number of mt7921_sdr_ioctl.h with its argument
//   answer   s32 result (-1: failed), s32 errno, u32 bytes, the bytes      (the argument as the call left it, if it reads)
// The first answer comes unasked: the card is open, {"pid", "fast"}, or why it isn't. WSDR_MT_TX says what it may send (mt_card.h).
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <pthread.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "mt_card.h"
#include "mt_chip.h"

namespace {
bool get(void *to, size_t n) {
  for (auto *p = static_cast<char *>(to); n;) {
    const ssize_t k = ::recv(0, p, n, 0);
    if (k == 0 || (k < 0 && errno != EINTR))
      return false;
    if (k > 0)
      p += k, n -= static_cast<size_t>(k);
  }
  return true;
}

bool answer(long ret, int err, const void *data, size_t n) {
  struct {
    int32_t ret, err;
    uint32_t n;
  } h{static_cast<int32_t>(ret), ret < 0 ? err : 0, static_cast<uint32_t>(n)};
  std::vector<char> b(sizeof h + n);
  std::memcpy(b.data(), &h, sizeof h);
  if (n)
    std::memcpy(b.data() + sizeof h, data, n);
  for (size_t at = 0; at < b.size();) {
    const ssize_t k = ::send(0, b.data() + at, b.size() - at, MSG_NOSIGNAL);
    if (k < 0 && errno != EINTR)
      return false;
    if (k > 0)
      at += static_cast<size_t>(k);
  }
  return true;
}
bool answer(long ret, int err, const std::string &s) { return answer(ret, err, s.data(), s.size()); }
} // namespace

int main(int argc, char **argv) {
  ::signal(SIGINT, SIG_IGN); // Ctrl-C reaches the whole group: the other program decides, and closes
  struct sigaction sa{};
  sa.sa_handler = [](int) {};
  ::sigaction(SIGUSR1, &sa, nullptr);
  int type = 0;
  socklen_t tl = sizeof type;
  if (::getsockopt(0, SOL_SOCKET, SO_TYPE, &type, &tl) != 0)
    return std::fprintf(stderr, "wsdr_mtcard is started by mediatek/tools/sdr_tx.py, not by hand\n"), 2;
  std::unique_ptr<wsdr::MtCard> card;
  try {
    const auto tx = wsdr::mt_tx_env();
    if (!tx.on && !tx.dry)
      return answer(-1, EPERM, "transmitting is not allowed (WSDR_MT_TX=on in the environment; src/mt_card.h has the rest)"), 1;
    uint16_t pid = argc > 1 ? static_cast<uint16_t>(std::strtoul(argv[1], nullptr, 0)) : 0;
    std::string bdf;
    for (const uint16_t p : {wsdr::kPidMt7922, wsdr::kPidMt7921})
      if (bdf.empty() && (!pid || pid == p) && !(bdf = wsdr::mt_vfio_card(p)).empty())
        pid = p;
    if (bdf.empty())
      return answer(-1, ENODEV, "no card on vfio-pci, and no /dev/mt7921_sdr"), 1;
    card = wsdr::mt_vfio_open(std::make_shared<Logger>(), bdf, tx);
    char hello[80];
    std::snprintf(hello, sizeof hello, "{\"pid\": %d, \"fast\": %s}", pid, tx.fast ? "true" : "false");
    if (!answer(0, 0, hello))
      return 1;
  } catch (const std::exception &e) {
    answer(-1, EIO, e.what());
    return 1;
  }
  // The other end is gone: a call that still waits (up to 5 s at 50 kS/s) ends with a signal, and the card is closed, which cuts a stream off
  std::atomic<bool> done{false};
  const pthread_t self = ::pthread_self();
  std::thread watch([&] {
    pollfd p{0, POLLRDHUP, 0};
    while (!done && !(::poll(&p, 1, 100) > 0 && (p.revents & (POLLRDHUP | POLLHUP | POLLERR))))
      ;
    for (; !done; ::usleep(10000))
      ::pthread_kill(self, SIGUSR1);
  });
  std::vector<char> b;
  for (uint32_t h[2]; get(h, sizeof h) && h[1] <= (1u << 19);) {
    b.resize(h[1]);
    if (!get(b.data(), b.size()))
      break;
    if (h[0] == 0) {
      const ssize_t n = card->write(b.data(), b.size());
      if (!answer(n, errno, nullptr, 0))
        break;
      continue;
    }
    const bool fits = _IOC_TYPE(h[0]) == 'S' && _IOC_SIZE(h[0]) == b.size();
    if (!fits)
      errno = EINVAL;
    const int ret = fits ? card->ctl(h[0], b.data()) : -1;
    const int err = errno;
    if (!answer(ret, err, b.data(), fits && (_IOC_DIR(h[0]) & _IOC_READ) ? b.size() : 0))
      break;
  }
  done = true;
  watch.join();
  card.reset();
  return 0;
}
