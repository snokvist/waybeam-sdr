// SPDX-License-Identifier: GPL-2.0-only
// A second process that has a PCIe card open too (card.cpp, vfio-pci) and does nothing until the first one is dead, however it died. Then it
// stops the stream, restores the registers and resets the chip, as closing does. Without it the kernel resets a card that still streams, which
// then answers no more until a cold boot. (With the kernel module, the module does this.)
// While the transmitter is on and nothing plays yet, nothing on the chip would switch it off: a program that stays there (stopped, or hanging) is killed.
// It can't help if it is killed as well, or if the PC stops: then no transmission starts any more, and one that plays ends by itself.
#pragma once

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <functional>
#include <poll.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "mt7921/PcieBus.h"

extern "C" {
#include "../../mediatek/driver/sdr_internal.h"
#include "kernel/sdr_fw.h"
#include "tx.h"
}

namespace wsdr {

struct PcieGuard {
  // nothing done yet; the chip is being started or stopped; it runs our program; the boot ROM is loading that
  enum Stage : uint32_t { kOpened, kResetting, kProgram, kLoading };
  struct Shared {
    std::atomic<uint32_t> stage{kOpened};
    std::atomic<int> n{0}; // sdr_rf.c's undo log, each entry before the write it is for
    sdr_undo undo[SDR_UNDO_MAX];
    std::atomic<bool> ops{false}; // a command 1 was given whose old values may not be in the log yet
    uint32_t done{0};             // MB_DONE before it
    std::atomic<bool> fed{false};     // a transmit stream was started: the loader's queue is in use
    std::atomic<bool> sending{false}; // the transmitter may be on; to switch it off:
    uint32_t tx[USER_TX_BEFORE];
    std::atomic<int64_t> bare{0};     // ms (steady clock): since then it is on and nothing plays; 0: not so
  };
  Shared *s = nullptr;
  void (*before_play)() = nullptr;
  static inline void (*on_stage)(uint32_t) = nullptr; // (for a test)
  bool pending = false; // (in the guard: ops, and the chip did it)

  ~PcieGuard() {
    end();
    if (s)
      munmap(s, sizeof *s);
  }

  void stage(Stage v) {
    if (s)
      s->stage = v;
    if (on_stage)
      on_stage(v);
  }
  void follow(struct mt7921_sdr *sdr) { _sdr = sdr; }

  static int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
  static constexpr int64_t kBareMs = 3000; // (a start takes 20 ms, tried anew five times 0.1 s, and a command that fails 0.5 s)

  // Before a transmission. False: there is no guard any more
  bool feeding() {
    if (!s)
      return false;
    s->fed = true;
    return tell('f');
  }
  pid_t pid() const { return _pid; }
  void tx_left(const uint32_t *before) {
    if (!s)
      return;
    if (before && !s->sending) // (the same ones when it is tried again)
      std::copy(before, before + USER_TX_BEFORE, s->tx);
    s->sending = before != nullptr;
    s->bare = before ? now_ms() : 0;
  }

  // Before every register write of the program's
  void before_write(mt7921::PcieBus &bus, uint32_t addr, uint32_t val) {
    if (!s || !_sdr)
      return;
    for (int n = s->n; n < _sdr->nundo && n < SDR_UNDO_MAX; n++) {
      s->undo[n] = _sdr->undo[n];
      s->n = n + 1;
    }
    if (s->ops)
      s->ops = false; // sdr_mcu_ops() has noted them by now
    if (addr == SDR_MAILBOX + SDR_MB_CMD && val == SDR_CMD_DPLAY) {
      if (before_play) // (for a test)
        before_play();
      s->bare = 0; // from here on the chip switches it off when the ring is empty
    }
    if (addr == SDR_MAILBOX + SDR_MB_CMD && val == SDR_CMD_OPS) {
      s->done = bus.rr(SDR_MAILBOX + SDR_MB_DONE);
      s->ops = true;
    }
  }

  // In the guard, with the chip's program idle: the log, and what a command under way did
  int undo_of(mt7921::PcieBus &bus, sdr_undo *to) {
    int n = s->n;
    std::copy(s->undo, s->undo + n, to);
    const uint32_t mb = SDR_MAILBOX;
    pending = s->ops && bus.rr(mb + SDR_MB_DONE) == s->done + 1;
    for (int i = 0; pending && i < SDR_MAX_OPS && n < SDR_UNDO_MAX; i++) {
      const uint32_t op = mb + SDR_MB_OPS + 20 * i, addr = bus.rr(op);
      if (!addr)
        break;
      bool known = !(bus.rr(op + 4) | bus.rr(op + 8)) || addr == 0x83080014; // (only read; or RST_CTRL, a pulse that user_tx_off() does again)
      for (int k = 0; k < n && !known; k++)
        known = to[k].kind == SDR_UNDO_MCU && to[k].addr == addr;
      if (!known)
        to[n++] = {SDR_UNDO_MCU, 0, addr, bus.rr(op + 16)};
    }
    return n;
  }

  // What this process has open of vfio. PcieBus keeps its own to itself, so: before open() and after it
  static std::vector<int> vfio_fds() {
    std::vector<int> fds;
    if (DIR *d = opendir("/proc/self/fd")) {
      while (const dirent *e = readdir(d)) {
        char to[64];
        const ssize_t n = readlinkat(dirfd(d), e->d_name, to, sizeof to - 1);
        if (n > 0 && (to[n] = 0, !std::strncmp(to, "/dev/vfio/", 10) || !std::strcmp(to, "anon_inode:[vfio-device]")))
          fds.push_back(std::atoi(e->d_name));
      }
      closedir(d);
    }
    return fds;
  }

  // After bus.open(), before anything is done to the chip. fds: what that opened. clean_up: run in the guard, once this process is dead.
  bool start(const std::vector<int> &fds, const std::function<void()> &clean_up) {
    void *p = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    int life[2], ready[2];
    if (p == MAP_FAILED)
      return false;
    s = new (p) Shared;
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, life) != 0) // (a pipe would end this program with SIGPIPE if the guard is gone)
      return false;
    if (pipe2(ready, O_CLOEXEC) != 0) {
      close(life[0]), close(life[1]);
      return false;
    }
    const pid_t us = getpid();
    _pid = fork();
    if (_pid == 0) {
      watch(us, life[0], ready[1], fds, clean_up);
      _exit(0);
    }
    close(life[0]), close(ready[1]);
    _life = life[1];
    char c = 0;
    ssize_t n = -1;
    while (_pid > 0 && (n = read(ready[0], &c, 1)) < 0 && errno == EINTR) {
    }
    close(ready[0]);
    if (n == 1)
      return true;
    end();
    return false;
  }

  // This process has closed the card itself: let the guard go, and wait until it has
  void end() {
    if (_life >= 0) {
      tell('q');
      close(_life);
      _life = -1;
    }
    if (_pid > 0)
      while (waitpid(_pid, nullptr, 0) < 0 && errno == EINTR) {
      }
    _pid = -1;
  }

private:
  bool tell(char c) const {
    ssize_t n;
    while ((n = send(_life, &c, 1, MSG_NOSIGNAL | MSG_DONTWAIT)) < 0 && errno == EINTR) {
    }
    return n == 1 || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)); // (full: it is there, but was stopped)
  }

  static void keep_only(std::vector<int> keep) {
    std::sort(keep.begin(), keep.end());
    unsigned from = 3; // (0 to 2 are done by the caller)
    for (const int fd : keep) {
      if (fd < 3)
        continue;
      if (static_cast<unsigned>(fd) > from)
        syscall(SYS_close_range, from, fd - 1, 0);
      from = fd + 1;
    }
    syscall(SYS_close_range, from, ~0u, 0);
  }

  void watch(pid_t us, int life, int ready, std::vector<int> keep, const std::function<void()> &clean_up) {
    // Not for Ctrl-C, a closed terminal or a service manager's first signal: those are what it is here for
    struct sigaction ign {};
    ign.sa_handler = SIG_IGN;
    for (const int sig : {SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGPIPE, SIGUSR1, SIGUSR2, SIGALRM, SIGTSTP, SIGTTOU, SIGTTIN})
      sigaction(sig, &ign, nullptr);
    struct sigaction dfl {};
    dfl.sa_handler = SIG_DFL; // (the program's own handlers would run in here)
    for (const int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGCHLD})
      sigaction(sig, &dfl, nullptr);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
    setsid();
    prctl(PR_SET_NAME, "mt-card-guard"); // (not found by who looks for the program to end it)
    prctl(PR_SET_PDEATHSIG, 0);
    const int alive = static_cast<int>(syscall(SYS_pidfd_open, us, 0));
    if (alive < 0 && errno != ESRCH)
      return; // (Linux before 5.3) not ready
    const int null = open("/dev/null", O_RDWR);
    dup2(null, 0), dup2(null, 1); // stderr stays, for the log
    keep.push_back(life), keep.push_back(ready), keep.push_back(alive);
    keep_only(keep);
    if (chdir("/") != 0) {
    }
    const char ok = 1;
    if (write(ready, &ok, 1) == 1)
      close(ready);
    pollfd p[2] = {{alive, POLLIN, 0}, {life, POLLIN, 0}};
    bool ended = false;
    for (bool sends = false; alive >= 0 && getppid() == us;) {
      const int n = poll(p, 2, sends ? 500 : -1);
      if (n < 0)
        continue;
      char c = 0;
      if (n && p[1].revents && read(life, &c, 1) == 1) {
        if (c == 'q')
          return; // closed as it should be
        sends = true;
        if (!p[0].revents)
          continue;
      }
      if (n && (p[0].revents || p[1].revents))
        break; // dead, or it became another program (exec)
      const int64_t since = s->bare;
      if (since && now_ms() - since > kBareMs) { // it may go on at any moment, so not beside it
        syscall(SYS_pidfd_send_signal, alive, SIGKILL, nullptr, 0);
        while (poll(p, 1, -1) < 0 && errno == EINTR) {
        }
        ended = true;
        break;
      }
    }
    // What it has to say comes last: a terminal that takes nothing (Ctrl-S) must not hold it up
    const int say = dup(2), kept = memfd_create("log", MFD_CLOEXEC);
    if (say >= 0 && kept >= 0)
      dup2(kept, 2);
    if (ended)
      dprintf(2, "mt7921 guard: the program was stopped, or hung, with the transmitter on and nothing playing: I ended it\n");
    clean_up();
    char text[4096];
    lseek(kept, 0, SEEK_SET);
    pollfd out = {say, POLLOUT, 0};
    for (ssize_t n; say >= 0 && kept >= 0 && (n = read(kept, text, sizeof text)) > 0;)
      if (poll(&out, 1, 1000) != 1 || write(say, text, static_cast<size_t>(n)) != n)
        break;
  }

  struct mt7921_sdr *_sdr = nullptr;
  pid_t _pid = -1;
  int _life = -1;
};

} // namespace wsdr
