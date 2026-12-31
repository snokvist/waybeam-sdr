#!/usr/bin/env python3
"""port.py: the 8812BU's link sleep bits (0xFF08 bits 3 and 4) and a reset of its USB port, from beside a running receiver.
   port.py [--dev /dev/bus/usb/BBB/DDD] read | reset | set | hold SECONDS   (hold: sets the bits every 5 ms)"""
import ctypes, fcntl, glob, os, sys, time
CONTROL, RESET = 0xC0185500, 0x5514
class Ctrl(ctypes.Structure):
    _fields_ = [("rt", ctypes.c_uint8), ("rq", ctypes.c_uint8), ("val", ctypes.c_uint16), ("idx", ctypes.c_uint16),
                ("len", ctypes.c_uint16), ("timeout", ctypes.c_uint32), ("data", ctypes.c_void_p)]
def node():
    for d in glob.glob("/sys/bus/usb/devices/*/idProduct"):
        d = os.path.dirname(d); g = lambda n: open(f"{d}/{n}").read().strip()
        if g("idVendor") + g("idProduct") == "0bdab812": return f"/dev/bus/usb/{int(g('busnum')):03d}/{int(g('devnum')):03d}"
    sys.exit("no 0bda:b812")
def xfer(fd, rt, a, v=0):
    b = ctypes.create_string_buffer(bytes([v]), 1)
    fcntl.ioctl(fd, CONTROL, Ctrl(rt, 5, a, 0, 1, 500, ctypes.cast(b, ctypes.c_void_p))); return b.raw[0]
a = sys.argv[1:]; dev = (a.pop(0), a.pop(0))[1] if a[0] == "--dev" else node()
fd = os.open(dev, os.O_RDWR); rd = lambda: xfer(fd, 0xC0, 0xFF08); st = lambda: xfer(fd, 0x40, 0xFF08, rd() | 0x18)
if a[0] == "reset": fcntl.ioctl(fd, RESET); print("reset", time.time())
elif a[0] == "set": st(); print(f"{rd():#04x}")
elif a[0] == "hold":
    e = time.time() + float(a[1])
    while time.time() < e:
        try: st()
        except OSError: pass
        time.sleep(.005)
else: print(f"{rd():#04x}")
