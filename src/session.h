// SPDX-License-Identifier: GPL-2.0-only
// Device session: open + claim the adapter, bring it up with devourer (power, firmware, MAC/BB/RF
// tables, calibration, channel), then hand out raw register access for the SDR work.
// Teardown order is devourer's DeviceSession contract: radio -> interface -> handle -> context.
#pragma once

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>

#include "DeviceSession.h"
#include "IRadio.h"
#include "logger.h"
#include "rtlreg.h"

namespace wsdr {

constexpr uint16_t kRealtekVid = 0x0bda;
constexpr uint16_t kPid8812bu = 0xb812;
constexpr uint16_t kPid8812cu = 0xc812;
constexpr uint16_t kPid8812eu = 0xa81a; // RTL8812EU (RTL8822E): runs the 8822C code unchanged (notes/cu-custom-code.md)
// The Jaguar3 adapters (8822C, 8822E): the 8822C LA dialect, loader, streamer and gain map throughout.
inline bool jaguar3_pid(uint16_t pid) { return pid == kPid8812cu || pid == kPid8812eu; }
// MediaTek MT7922 (PCI 14c3:0616) in SDR mode under the kernel module in mediatek/: not USB. Receiver::open opens
// its /dev/mt7921_sdr instead (receiver_mt7922.cpp); this id stands for it where the API takes a pid.
constexpr uint16_t kPidMt7922 = 0x0616;
constexpr uint16_t kPidMt7921 = 0x7961; // MT7921 (PCI 14c3:7961): the same module and device node (mt_chip.h)
inline bool mt_pid(uint16_t pid) { return pid == kPidMt7922 || pid == kPidMt7921; }
constexpr uint16_t kPidAic8800 = 0x0082; // AIC8800D80 (SDIO c8a1:0082): a Radxa Zero 3W's own Wi-Fi under the driver in aic8800/ (receiver_aic8800.cpp)
constexpr const char *kMt7922Dev = "/dev/mt7921_sdr";

// OEM-branded dongles: a supported Realtek chip under the brand's own USB id. Everything past the USB
// descriptor (the --pid dispatch, Soapy's "pid", the studio) sees the Realtek pid they stand for.
// A new entry also needs its udev line in tools/70-wsdr.rules, and in wsdr-studio's README and
// web/src/util.ts UDEV_RULES (a studio test checks that copy against the rules file).
struct UsbAlias {
  uint16_t vid, pid, rtl_pid;
};
inline constexpr UsbAlias kUsbAliases[] = {
    {0x2357, 0x0138, kPid8812bu}, // TP-Link Archer T3U Plus
    {0x2357, 0x0115, kPid8812bu}, // TP-Link Archer T4U v3 (tested in gilankpam/kepyur)
    {0x2357, 0x012d, kPid8812bu}, // TP-Link Archer T3U (the same chip; not yet tested)
    {0x2357, 0x0116, kPid8812bu}, // TP-Link Archer T5U Plus (Linux's rtw88_8822bu takes this id; not yet tested)
    {0x0411, 0x03d0, kPid8812bu}, // Buffalo WI-U3-866DHP (as the T5U Plus; tried in gilankpam/kepyur, by fpvDROID's word)
    {0x0b05, 0x19aa, kPid8812bu}, // ASUS USB-AC58 (as the T5U Plus)
    {0x13b1, 0x0045, kPid8812bu}, // Linksys WUSB6300 V2 (by FPV-PitScope, which takes it; not yet tested. The V1, 13b1:003f, is an RTL8812AU)
};

// The Realtek pid a USB descriptor stands for: its own pid under 0bda, an alias's, else 0.
inline uint16_t realtek_pid(uint16_t dvid, uint16_t dpid) {
  if (dvid == kRealtekVid)
    return dpid;
  for (const UsbAlias &a : kUsbAliases)
    if (a.vid == dvid && a.pid == dpid)
      return a.rtl_pid;
  return 0;
}

// Does a USB descriptor (dvid, dpid) match the requested id (vid, pid)? A 0bda request also matches an alias.
inline bool usb_id_matches(uint16_t vid, uint16_t pid, uint16_t dvid, uint16_t dpid) {
  return vid == kRealtekVid ? pid != 0 && realtek_pid(dvid, dpid) == pid : dvid == vid && dpid == pid;
}

struct OpenOpts {
  uint16_t vid = kRealtekVid;
  uint16_t pid = 0;   // required
  int bus = -1;       // optional: only the adapter on this USB bus ...
  std::string port;   // ... and port path ("1", "1.2"); empty = any
  int channel = 36;   // primary 20 MHz channel
  int bw = 20;        // 20 / 40 / 80; 5 / 10 (8822B narrowband: also divides the LA clock, StreamCfg::clk_shift)
  int offset = 1;     // devourer ChannelOffset at 40/80 MHz (where the centre sits from the primary; 1: above)
  bool reset = true;  // libusb_reset_device before claim (devourer default)
  bool thermal_track = true; // devourer's ~2 s RF thermal tick; off for timing-critical probes
  bool link_awake = false; // 8822B on USB 3: the link's sleep refused from before the bring-up on, and after the session too,
                      // until a reset of the port or a replug (Session::allow_link_sleep). For a computer whose port or hub loses the idle adapter; a phone
                      // pays for it from its battery for as long as the adapter is plugged in.
  int sys_fd = -1;    // >= 0: an already-open usbfs fd (Android UsbDeviceConnection.getFileDescriptor()),
                      // wrapped with libusb_wrap_sys_device instead of scanning the bus (bus/port unused; the
                      // device must still match vid/pid; no USB reset, whatever `reset` says). The caller keeps the
                      // fd open for the session's lifetime.
};

// Session::open failures the caller can act on (e.g. "install the udev rule" for Permission).
struct OpenError : std::runtime_error {
  enum Kind { NotFound, Permission, Busy, Other } kind;
  OpenError(Kind k, const std::string &what) : std::runtime_error(what), kind(k) {}
};

class Session {
public:
  explicit Session(Logger_t logger);
  ~Session();
  // Open, claim, CreateRadio, InitWrite(channel). Throws OpenError (not found / permission / busy) or
  // std::runtime_error (bring-up failure).
  void open(const OpenOpts &o);
  IRadio *radio() const { return _s.device(); }
  libusb_device_handle *handle() const { return _s.handle(); }
  libusb_context *context() const { return _s.context(); }
  Reg &reg() { return *_reg; }
  bool superspeed() const { return _ss; }
  std::string chip() const { return _chip; }
  bool thermal_track() const { return _thermal; } // as opened (OpenOpts::thermal_track)
  // The adapter's permanent MAC from its efuse ("aa:bb:cc:dd:ee:ff"), read once at open: an identity that
  // stays with the dongle whatever port or host it is plugged into. Empty if devourer could not read it.
  std::string mac() const { return _mac; }
  // Retune via devourer (full SetMonitorChannel path). channel: the primary; offset as OpenOpts::offset.
  void tune(int channel, int bw = 20, int offset = 1);
  // Retune for a sweep step: devourer's FastRetune when the width and the primary's offset stay as last
  // tuned (it then rewrites only the hop's registers; on a band change it falls back to the full channel
  // set itself), else tune(). MEASURED on the 8822B (evidence/fast-retune/ on branch fast-retune-probe,
  // PR #37): 0.31 ms instead of 5.7 ms, floors within 0.12 dB of a full tune, 1000 steps without a fault.
  // Only between stream runs. devourer's FastRetune leaves the gain right (evidence/fastretune-igi/: the
  // 3.8 dB once seen came from a live-hop replica, not from FastRetune); the level settles within about
  // 2 ms of a hop. The 8822C/E path is not measured: Receiver uses this on the 8822B only.
  void hop(int channel, int bw, int offset);
  // USB 3 link sleep (U1 / U2) on a SuperSpeed 8822B: refused by open(), allowed again by the destructor (unless
  // OpenOpts::link_awake). A reset of the USB port allows it too, so the Receiver refuses it again after a fault.
  // Nothing on other chips or at USB 2. Only between stream runs; throws UsbError.
  void allow_link_sleep(bool allow);
  // Whether the USB port was reset since the sleep was last refused: a reset sets the bits that refusing it clears, also on
  // hosts that never ask for the sleep. allow_link_sleep() of either kind wipes that out: ask first, or use
  // refuse_link_sleep(). False where nothing is known: other chips, USB 2, after ignore_port_resets(). One register
  // read; only between stream runs; throws UsbError.
  bool port_reset();
  // After a fault or a tune: refuse the sleep again. Returns port_reset() as it was; if true the next hop() is a full tune.
  bool refuse_link_sleep();
  // The bits come back here without a reset (fpvDROID saw it on a Galaxy S24 Ultra with an Archer T4U v3, 27 ms after they
  // were cleared): port_reset() is false from now on, until the next open(). refuse_link_sleep() clears them as before.
  void ignore_port_resets();

private:
  Logger_t _log;
  devourer::DeviceSession _s;
  std::unique_ptr<Reg> _reg;
  bool _ss = false;
  bool _link_awake = false; // as opened (OpenOpts::link_awake)
  bool _resets_told = false; // 0xFF08 tells of port resets (port_reset())
  std::string _chip;
  std::string _mac;
  int _bw = -1, _offset = -1; // as last tuned (-1: unknown, after a tune that failed part-way)
  bool _j3 = false; // 8822C / 8822E: no narrowband widths (Stream8822c keeps the full LA clock)
  bool _thermal = true;
};

} // namespace wsdr
