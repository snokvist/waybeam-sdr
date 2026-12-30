# SPDX-License-Identifier: GPL-2.0-only
# CyberEther Python block (elrs-80ms.yml): the ExpressLRS radios in the whole 2.4 GHz band, from one 80 MS/s capture. Receive only.
# libelrs_view.so (elrs_view.cpp, built with the Soapy module) does the work, in a thread of its own.
# Outputs: 0 the hop map's next row (80 channels, 0 to 1), 1 the sticks as points (two boxes, Mode 2).
import ctypes, json, os, time
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
LIB = os.environ.get("ELRS_VIEW_LIB") or os.path.join(HERE, "../../build-soapy/libelrs_view.so")
TRAIL, EDGE = 200, 40                # points of the sticks' trail, and of each box's side

lib = ctypes.CDLL(LIB)
lib.ev_new.restype = ctypes.c_void_p
lib.ev_free.argtypes = [ctypes.c_void_p]
lib.ev_gap.argtypes = [ctypes.c_void_p, ctypes.c_uint64]
lib.ev_feed.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_double, ctypes.c_double]
lib.ev_row.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
lib.ev_json.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
lib.ev_json.restype = ctypes.c_size_t
view = lib.ev_new()

NAMES = {-1: "-", 0: "no", 1: "YES"}
text = ctypes.create_string_buffer(65536)
row = np.zeros(80, np.float32)
state = {"t": 0.0, "lost": 0}

def cleanup():                       # CyberEther calls it when the block is reloaded or removed
    global view
    if view:
        lib.ev_free(view)
    view = None

def box(x):
    s = np.linspace(-0.45, 0.45, EDGE, dtype=np.float32)
    e = np.full(EDGE, 0.45, np.float32)
    return np.concatenate([s + 1j * e, s - 1j * e, e + 1j * s, -e + 1j * s]) + x

boxes = np.concatenate([box(-0.5), box(0.5)]).astype(np.complex64)      # 320 points
trail = np.zeros(2 * TRAIL, np.complex64) + np.repeat(np.array([-0.5, 0.5]), TRAIL)

def point(x, y, middle):
    return middle + 0.45 * ((x - 511.5) / 511.5 + 1j * (y - 511.5) / 511.5)

def compute(ctx):
    global trail
    a = ctx.input_attrs[0]
    fs, hz = float(a.get("sampleRate", 0)), float(a.get("frequency", 0))
    x = np.ascontiguousarray(ctx.inputs[0], np.complex64)
    lost = int(a.get("radioLostSamples", 0)) + int(a.get("bufferLostSamples", 0))    # (CyberEther's counts since the stream began)
    if lost > state["lost"]:
        lib.ev_gap(view, lost - state["lost"])
    state["lost"] = lost
    lib.ev_feed(view, x.ctypes.data, x.size, fs, hz)
    seen = np.zeros(80, np.float32) if x.size > 65536 else row
    for _ in range(max(1, x.size // 65536)):                             # (one row each time, however large the update)
        if lib.ev_row(view, row.ctypes.data):                            # (none yet: the last one again)
            seen = np.maximum(seen, row) if x.size > 65536 else row
    ctx.outputs[0][0] = seen
    ctx.output_attrs[0]["frequency"] = np.float32(2439.9e6)              # the middle of 80 channels of 1 MHz from 2400.4 MHz on
    ctx.output_attrs[0]["sampleRate"] = np.float32(80e6)
    now = time.monotonic()
    if now - state["t"] > 0.05:                                          # the sticks and the table, 20 times a second
        state["t"] = now
        if lib.ev_json(view, text, len(text)):
            show(ctx, json.loads(text.value), fs)
    ctx.outputs[1][:boxes.size] = boxes
    ctx.outputs[1][boxes.size:] = trail

def show(ctx, j, fs):
    links = sorted(j["links"], key=lambda l: (l["age"] > 2, -l["heard"]))
    if links and links[0]["sticks"][0] >= 0 and links[0]["age"] < 2:
        roll, pitch, throttle, yaw = links[0]["sticks"]
        trail[:TRAIL - 1], trail[TRAIL:-1] = trail[1:TRAIL].copy(), trail[TRAIL + 1:].copy()
        trail[TRAIL - 1], trail[-1] = point(yaw, throttle, -0.5), point(roll, pitch, 0.5)
    on = [l for l in links if l["age"] < 2]
    if j["channels"] == 0:
        line = "Tune the SDR to 2440 MHz at 80 MS/s"
    elif on:
        line = "%d ExpressLRS radio%s on the air" % (len(on), "" if len(on) == 1 else "s")
    elif j["unread"]:
        line = "An ExpressLRS radio at an F or D rate: seen, but these packets are not LoRa and can't be read"
    else:
        line = "No ExpressLRS radio heard: switch one on"
    # (all of it as text: with two radios CyberEther 2.1.0 once showed a number's placeholder, ${..:.0f}, in the second row)
    table = [{"id": l["id"], "rate": "%d Hz" % l["rate"], "heard": "%.0f %%" % l["heard"], "db": "%.0f dB" % l["db"], "packets": l["packets"],
              "answers": "yes" if l["answers"] else "no", "arm": NAMES[l["arm"]], "age": l["age"],
              "sticks": " ".join("%d%%" % round(s / 10.23) for s in l["sticks"]) if l["sticks"][0] >= 0 else "-"} for l in links]
    none = {"id": "(listening)", "rate": "", "heard": "", "db": "", "packets": 0, "answers": "", "arm": "", "age": 0.0, "sticks": ""}
    ctx.env["elrs"] = {"line": line, "links": table or [none], "channels": j["channels"], "busy": 100.0 * j["busy"],
                       "left_out": 100.0 * j["dropped"] / max(j["fed"], 1), "on": len(on)}
