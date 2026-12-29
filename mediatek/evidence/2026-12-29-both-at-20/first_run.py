# mt-wifi-sdr evidence: both chains at 20 MS/s behind the 80 MHz filters (START 20). Receives only. sudo python3 -I first_run.py CAPTURE_DIR
# After every STOP the program's own report must be clean, else nothing more is started. A stall: 15 s for the program to give up by itself, then STOP
# with the file kept open, twice; only then may sdr-down.sh run (exit 3: it must not).
import fcntl, os, re, select, struct, subprocess, sys, time
W = lambda n, s: 1 << 30 | s << 16 | ord('S') << 8 | n
R = lambda n, s: 2 << 30 | s << 16 | ord('S') << 8 | n
START, STOP, GAIN, TUNE, CHAIN, LOWEST = W(1, 8), ord('S') << 8 | 2, W(4, 16), W(5, 8), W(6, 4), R(16, 4)
out = sys.argv[1]
fd = os.open('/dev/mt7921_sdr', os.O_RDONLY)
pol = select.poll(); pol.register(fd, select.POLLIN)
def ctl(n, b=0): return fcntl.ioctl(fd, n, b)
def log(): return [l for l in subprocess.run(['dmesg'], capture_output=True, text=True).stdout.splitlines() if 'sdr:' in l]
def stop_hard():
    print('STALL: waiting 15 s before STOP', flush=True)
    for _ in range(2):
        time.sleep(15)
        try:
            ctl(STOP); print('stopped after the stall:', log()[-1]); sys.exit(2)
        except OSError as e: print('STOP:', e, flush=True)
    print('the grant may still be held: do NOT run sdr-down.sh; keeping the file open for 60 s'); time.sleep(60); os._exit(3)
def take(secs, keep=0):
    n, t0, b = 0, time.monotonic(), bytearray()
    while time.monotonic() - t0 < secs:
        if not pol.poll(2000): stop_hard()
        d = os.read(fd, 1 << 20); n += len(d)
        if len(b) < keep: b += d
    return n / 4 / (time.monotonic() - t0) / 1e6, bytes(b)
def end(what, words, want, gapped=False):
    try: ctl(STOP)
    except OSError as e: print('STOP:', e); stop_hard()
    while pol.poll(0) and os.read(fd, 1 << 20): pass
    l = [x for x in log() if 'stream stopped' in x][-1]
    m = re.search(r'state (\d+)\): (\d+) packets, (\d+) device gaps, max backlog (\d+), max poll (\d+) us, DMA err (\S+); host (\d+) packets, (\d+) seq gaps, (\d+) B', l)
    st, _, gaps, back, poll, err, _, sg, drop = m.groups()
    ok = st == '1' and int(err, 16) == 0 and sg == '0' and drop == '0' and (gapped or gaps == '0') and abs(words - want) < 0.08 * want
    print(f'{"ok  " if ok else "FAIL"} {what}: {words:.1f} M words/s, state {st}, {gaps} gaps, backlog {back}, poll {poll} us, DMA err {err}, {sg} seq gaps, {drop} B dropped', flush=True)
    if not ok: print('stopping here: nothing more is started'); sys.exit(2)
def run(what, chain, rate, mhz, secs, want, name=None):
    ctl(CHAIN, struct.pack('<I', chain)); ctl(START, struct.pack('<II', rate, mhz)); take(0.1)
    w, b = take(secs, 80_000_000 if name else 0)
    if name: open(f'{out}/{name}', 'wb').write(b)
    end(what, w, want)
print('lowest rate:', struct.unpack('<I', ctl(LOWEST, bytes(4)))[0])
ctl(GAIN, struct.pack('<IIIi', 0, 0, 0, 0))
run('both at 40, 2442 (a known mode, the new module)', 2, 40, 2442, 2, 80)
for c, r in ((0, 20), (1, 20)):
    ctl(CHAIN, struct.pack('<I', c))
    try: ctl(START, struct.pack('<II', r, 2442)); print('FAIL: 20 with one chain was taken'); end('x', 0, 1)
    except OSError as e: print(f'ok   20 with chain {c} alone is refused: {e.strerror}')
run('both at 20, 2437, short', 2, 20, 2437, 0.5, 40)
run('both at 20, 2442', 2, 20, 2442, 5, 40, 'both20.u32')
ctl(START, struct.pack('<II', 20, 2442)); w = [take(0.5)[0]]
try: ctl(CHAIN, struct.pack('<I', 0)); print('FAIL: chain 0 was taken at 20')
except OSError as e: print(f'ok   one chain while it streams at 20 is refused: {e.strerror}')
for hz in (2437_000_000, 2442_000_000): ctl(TUNE, struct.pack('<Q', hz)); w.append(take(0.4)[0])
end('retuned in the band while it ran', sum(w) / len(w), 40)
ctl(START, struct.pack('<II', 20, 2442)); take(0.2)
for lpf in (4, 6, 3): ctl(GAIN, struct.pack('<IIIi', 1, 3, lpf, 0)); w = take(0.4)[0]
end('manual gain, twice while it ran', w, 40)
ctl(GAIN, struct.pack('<IIIi', 0, 0, 0, 0))
ctl(START, struct.pack('<II', 20, 2442)); take(0.2)
for hz in (5805_000_000, 2442_000_000): ctl(TUNE, struct.pack('<Q', hz)); w = take(0.4)[0]
end('to 5805 MHz and back', w, 40)
run('both at 40, 5805, as for a picture', 2, 40, 5805, 0.5, 80)
for k in range(5): run(f'again {k + 1}', 2, 20, 2442, 0.3, 40)
run('one at 80, 2442', 0, 80, 2442, 1, 80, 'one80.u32')
os.close(fd); print('all ok')
