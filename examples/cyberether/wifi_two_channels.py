# SPDX-License-Identifier: GPL-2.0-only
# CyberEther Python block (wifi-two-channels.yml): two neighbouring Wi-Fi channels decoded from one 40 MS/s capture. Receive only.
# The 40 MHz are split into two halves of 20 MS/s, each with a decoder of its own (wifi_decoder.py, CyberEther's), in a thread, a stretch at
# a time: decoding is slower than the signal, and the display must not wait for it. Networks repeat their beacon every 0.1 s, so all turn up.
import os, sys, threading, time, traceback, types
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
STRETCH = 24          # updates a stretch: 24 x 65536 samples = 39 ms
sys.setswitchinterval(0.0005)

def _channel(f):
    m = f / 1e6
    return round((m - 5000) / 5) if m > 5000 else 14 if m > 2480 else round((m - 2407) / 5)

class Half:
    def __init__(self, sign):
        self.sign = sign                      # -1: the lower half, +1: the upper
        m = types.ModuleType("wifi_half%+d" % sign)
        exec(compile(open(os.path.join(HERE, "wifi_decoder.py")).read(), "wifi_decoder.py", "exec"), m.__dict__)
        m._wifi_channel = _channel
        m.print = lambda *a, **k: None
        self.m, self.env, self.out, self.busy = m, {}, np.zeros(2400, np.complex64), 0.0
        n = np.arange(-31, 32); h = np.sinc(n * 0.46) * np.kaiser(63, 6.0); self.h = (h / h.sum()).astype(np.float32)
    def run(self, x, f):
        fc = f + self.sign * 10e6
        turn = np.array([1, -1j, -1, 1j] if self.sign > 0 else [1, 1j, -1, -1j], np.complex64)   # 10 MHz at 40 MS/s: a quarter turn a sample
        n = len(x) // 4 * 4
        y = (x[:n].reshape(-1, 4) * turn).reshape(-1)
        L = 1 << int(np.ceil(np.log2(n + 63)))
        y = np.fft.ifft(np.fft.fft(y, L) * np.fft.fft(self.h, L))[31:31 + n:2].astype(np.complex64)
        p = np.convolve(np.abs(y) ** 2, np.ones(80, np.float32) / 80, "same")[::40]
        self.busy += 0.2 * (100 * np.mean(p > 4 * np.percentile(p, 5)) - self.busy)
        m = self.m
        m._tail = np.empty(0, np.complex64); m._handled = []; m._seen = []; m._cursor += 1_000_000            # a stretch of its own
        if fc > 5e9: m._dsss_packets = lambda *a: []                                                # (no 802.11b up there)
        for i in range(0, len(y) - 65535, 65536):
            m.compute(types.SimpleNamespace(inputs=[y[i:i + 65536]], input_attrs=[{"sampleRate": 20e6, "frequency": fc}], outputs=[self.out], env=self.env, metrics={}))

halves = [Half(-1), Half(+1)]
parts, worker, state = [], None, {"n": 0, "ms": 0.0, "err": "", "t": 0.0, "f": 0.0}

WIN = np.blackman(1024).astype(np.float32); WIN /= WIN.sum()
def surface(ctx):
    """The row for the 3D view: the strongest of 16 short spectra (26 us each), so that bursts stand out. 0 to 1 is -68 to -23 dBFS."""
    x = np.asarray(ctx.inputs[0]).reshape(-1)[:65536]
    if x.size < 4096: return
    x = x[:x.size // 4096 * 4096].reshape(-1, 4, 1024)[:, 0]
    p = np.abs(np.fft.fftshift(np.fft.fft(x * WIN, axis=1), axes=1)).max(0)
    p = np.maximum(p[0::2], p[1::2])
    ctx.outputs[1][0] = np.clip((20 * np.log10(p + 1e-9) + 68) / 45, 0, 1)
    for k in ("frequency", "sampleRate"):
        if k in ctx.input_attrs[0]: ctx.output_attrs[1][k] = ctx.input_attrs[0][k]

def work(x, f):
    t = time.perf_counter()
    try:
        for h in halves: h.run(x, f)
        state["n"] += 1
    except Exception:
        state["err"] = traceback.format_exc()
    state["ms"] = 1e3 * (time.perf_counter() - t)
    time.sleep(0.05)                          # (a breath for the display)

def compute(ctx):
    global worker
    a = ctx.input_attrs[0]; f = float(a.get("frequency", 0)); fs = float(a.get("sampleRate", 0))
    ctx.outputs[0][...] = np.concatenate([h.out[1200:] for h in halves])
    surface(ctx)
    if state["err"]:
        print(state["err"]); state["err"] = ""
    if abs(fs - 40e6) > 1:
        ctx.env["two"] = {"line": "Set the SDR's Sample Rate to 40 MHz"}
        return
    if f != state["f"]:
        state["f"] = f; parts.clear()
        for h in halves: h.busy = 0.0
    if worker is None or not worker.is_alive():
        parts.append(np.array(ctx.inputs[0], np.complex64).reshape(-1))
        if len(parts) >= STRETCH:
            worker = threading.Thread(target=work, args=(np.concatenate(parts), f), daemon=True); parts.clear(); worker.start()
    now = time.monotonic()
    if now - state["t"] > 0.5:
        state["t"] = now
        aps = sorted((dict(ap) for h in halves for ap in list(h.m._networks.values())), key=lambda p: -p["framesSeen"])
        for p in aps: p["age"] = time.time() - p["lastSeenUnix"]
        ctx.env["two"] = {
            "line": "%d networks heard" % len(aps), "aps": aps or [{"ssid": "(listening)", "bssid": "", "tunedChannel": 0, "phy": "", "framesSeen": 0, "age": 0.0}],
            "ch": [{"n": _channel(f + h.sign * 10e6), "mhz": (f + h.sign * 10e6) / 1e6, "busy": float(h.busy), "frames": int(h.m._diag.get("validFcsFrames", 0))} for h in halves],
            "ms": float(state["ms"]), "stretches": state["n"]}
