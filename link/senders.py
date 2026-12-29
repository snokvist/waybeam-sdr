# SPDX-License-Identifier: GPL-2.0-only
"""What sends the I/Q. A sender has rate, exact (see formats.py) and stream(packets, khz): PACKETS gives (I/Q, seconds on the air) until it ends; khz: beside the channel, for the
card's tuning. stream() returns when PACKETS ends or the card stops by itself, the transmitter off either way: a dict with 'end' (1: all sent)."""
import errno, os, signal, struct, sys, time
TOOLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'mediatek', 'tools')          # (only a card needs it)
DEV, P, DRY = '/dev/mt7921_sdr', '/sys/module/mt7921e/parameters/', '/sys/kernel/debug/mt7921_sdr/tx_dry'
TUNE, TX_GAIN, TX_START, TX_STOP, TX_AHEAD, TX_LEAD, RES = 0x40085305, 0x40045309, 0x4004530a, 0x8018530b, 0x4004530c, 0x4004530f, '<Q4I'          # driver/mt7921_sdr_ioctl.h


class Card:
    """an MT7922 or MT7921 in SDR mode (mediatek/tools/sdr-up.sh with SDR_TX_FAST=1), or without the module on vfio-pci (WSDR_MT_TX=dry,fast or on,fast; src/mt_card.h).
    ON_AIR has to fit the way the driver was loaded, or WSDR_MT_TX: without its sdr_tx the driver can't transmit at all"""
    def __init__(s, mhz, gain, on_air, ahead=4096, lead=None):
        global sdr_tx
        if TOOLS not in sys.path: sys.path.append(TOOLS)
        import sdr_tx
        s.card = None; s.vfio = not os.path.exists(DEV)
        s._vfio(on_air) if s.vfio else s._module(on_air)
        s.mhz, s.gain, s.ahead = mhz, gain, ahead; s.rate, s.exact = (16e6 / 3, True) if s.slow else (7.53e6, False)          # (the MT7921 is clean where a sample lasts 24 cycles)
        s.lead = lead if lead is not None else 1536 if s.slow else 3072          # samples: a packet goes out this soon, over the silence that waits in the card. 0: behind it, 3 to 4 ms later

    def _vfio(s, on_air):
        words = [w.strip() for w in os.environ.get('WSDR_MT_TX', '').split(',')]
        if 'fast' not in words: raise RuntimeError(f'no {DEV}; for a card on vfio-pci set WSDR_MT_TX=' + ('on,fast' if on_air else 'dry,fast'))
        if ('on' in words and 'dry' not in words) != on_air: raise RuntimeError('WSDR_MT_TX ' + ('does not allow transmitting: on,fast' if on_air else 'allows transmitting: dry,fast for a dry run'))
        s.card = sdr_tx.Vfio(); s.slow = s.card.slow          # open between two streams too: opening it starts the card, and a change of frequency begins a new stream

    def _module(s, on_air):
        par = lambda n: open(P + n).read().strip()
        if par('sdr_tx_fast') != 'Y': raise RuntimeError('load the driver with SDR_TX_FAST=1')
        if (par('sdr_tx') == 'Y') != on_air: raise RuntimeError('the driver ' + ('may not transmit: SDR_TX=1' if on_air else 'may transmit: load it without SDR_TX for a dry run'))
        import glob; s.slow = any(open(d).read().strip() == '0x7961' for d in glob.glob('/sys/bus/pci/drivers/mt7921e/*/device'))
        with open(DRY, 'w') as f: f.write('N' if on_air else 'Y')

    def stream(s, packets, khz):
        c = s.card or (sdr_tx.Module(DEV) if not s.vfio else sdr_tx.Vfio()); r = {}; well = False          # closing it, by whatever way, switches the transmitter off
        try:
            for n, f, v in ((TUNE, '<Q', round(s.mhz * 1e6 + khz * 1e3)), (TX_GAIN, '<I', s.gain), (TX_AHEAD, '<I', s.ahead), (TX_LEAD, '<I', s.lead)):
                try: c.ctl(n, struct.pack(f, v))
                except OSError as e:
                    if n != TX_GAIN or e.errno not in (errno.EINVAL, errno.EPERM) or not 0 <= s.gain <= 80: raise
                    raise RuntimeError(f'strength {s.gain} refused ({e.strerror}): ' + (f'WSDR_MT_TX=...,power={s.gain}' if s.vfio else f'SDR_TX_MT7921_POWER={s.gain} for sdr-up.sh') + ' allows it, or --gain asks for less') from None
            c.ctl(TX_START, struct.pack('<I', s.fmt_rate))
            try:
                for iq, _ in packets:
                    p = memoryview(iq)
                    while p: p = p[c.write(p):]
            except BrokenPipeError: pass          # it ended by itself: TX_STOP tells why
            a = bytearray(struct.calcsize(RES))
            try: c.ctl(TX_STOP, a)
            except OSError as e: r['errno'] = e.errno
            r.update(zip(('samples', 'end', 'gaps', 'late', 'ring_low'), struct.unpack(RES, a))); well = 'errno' not in r
        finally:
            s.card = c if s.vfio and well else None
            if not s.card:
                if s.vfio: signal.setitimer(signal.ITIMER_REAL, 0)          # wblink.py's, for a sending that stands still: closing may take longer, and the reason is still to be told
                c.close()
        return r

    def close(s):
        """Without the module: waits until the card is as it was"""
        c, s.card = s.card, None
        if c: c.close()


class Clock:
    """no card: takes the packets as fast as the air would, and a little ahead as a card does (which adds 3 to 4 ms of its own that are not here)"""
    rate, exact, AHEAD = 7.53e6, False, .001

    def __init__(s): s.free = 0.

    def stream(s, packets, khz):
        n = 0
        for _, secs in packets:
            s.free = max(s.free, time.monotonic()) + secs; n += 1
            if (w := s.free - s.AHEAD - time.monotonic()) > 0: time.sleep(w)
        return dict(end=1, packets=n)
