// SPDX-License-Identifier: GPL-2.0-only
// The bulk-IN reader (site/wsdr_bulkin.js) against a made-up adapter, no browser: node web/reader_test.mjs [READER.mjs]
import { pathToFileURL } from 'node:url';
const { wsdrBulkIn } = await import(process.argv[2] ? pathToFileURL(process.argv[2]) : new URL("./site/wsdr_bulkin.js", import.meta.url));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const adapter = (what) => Object.defineProperty(globalThis, 'navigator', { configurable: true, value: { usb: { getDevices: async () => [{ opened: true,
  vendorId: 0x0bda, productId: 0xb812, clearHalt: async () => {}, claimInterface: async () => {}, releaseInterface: async () => {}, ...what }] } } });
async function scene(name, { shuffle, aborts, runs }) {
  const sab = new SharedArrayBuffer(1 << 20), HEAP32 = new Int32Array(sab), HEAPU8 = new Uint8Array(sab);
  const M = { HEAP32, HEAPU8 }, RING = 64, DEPTH = 32, BYTES = 16;
  let n = 0, posted = [], on = true;
  adapter({ releaseInterface: async () => { if (aborts) for (const p of posted.splice(0)) p.no(new Error('aborted')); },
    transferIn: () => new Promise((ok, no) => posted.push({ ok, no })) });
  (async () => { while (on) { // the chip: numbered packets, in the order of the reads
    const k = posted.splice(0, Math.min(posted.length, 4)).map((p) => { const d = new DataView(new ArrayBuffer(BYTES)); d.setInt32(0, n++, true); return () => p.ok({ status: 'ok', data: d }); });
    if (shuffle && k.length > 1 && n % 5 === 0) [k[0], k[1]] = [k[1], k[0]];
    for (const f of k) f();
    await sleep(0);
  } })();
  const logs = [], r = wsdrBulkIn(() => M, (x) => logs.push(x));
  let bad = 0, got = 0, errors = 0, noack = 0;
  for (let run = 0; run < runs; run++) {
    const base = 1024 + run * 65536, ctl = base, done = base + 64, len = done + 4 * RING, st = len + 4 * RING, buf = st + 4 * RING;
    r.wsdrBulkStart(ctl, done, len, st, buf, RING, DEPTH, BYTES);
    let last = -1;
    for (let i = 0; i < 2000; i++) {
      const s = (done >> 2) + i % RING; let w = 0;
      while (Atomics.load(HEAP32, s) === 0 && w++ < 300) await sleep(w > 50 ? 1 : 0);
      if (w >= 300) { errors++; break; }
      if (HEAP32[(st >> 2) + i % RING]) { errors++; break; }
      const v = HEAP32[(buf + (i % RING) * BYTES) >> 2];
      if (last >= 0 && v !== last + 1) bad++;
      last = v; got++;
      Atomics.store(HEAP32, s, 0); Atomics.notify(HEAP32, s);
    }
    r.wsdrBulkStop(ctl);
    let w = 0; while (Atomics.load(HEAP32, ctl >> 2) !== 1 && w++ < 2500) await sleep(1);
    if (w >= 2500) noack++;
  }
  on = false;
  const ok = !bad && !errors && !noack && got === 2000 * runs;
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}: ${got} packets, ${bad} out of order, ${errors} errors, ${noack} stops not acknowledged`);
  return ok;
}
// A read a stop left posted, from a run with slots of 64 bytes, completes in one with slots of 16: an error, and nothing past the slot
async function smaller() {
  const HEAP32 = new Int32Array(new SharedArrayBuffer(1 << 17)), HEAPU8 = new Uint8Array(HEAP32.buffer), posted = [];
  adapter({ transferIn: (_, n) => new Promise((ok) => posted.push(() => ok({ status: 'ok', data: new DataView(new Uint8Array(n).fill(7).buffer) }))) });
  const r = wsdrBulkIn(() => ({ HEAP32, HEAPU8 })), start = (b, bytes) => r.wsdrBulkStart(b, b + 64, b + 320, b + 576, b + 832, 64, 4, bytes);
  start(1024, 64); await sleep(20);
  r.wsdrBulkStop(1024); while (Atomics.load(HEAP32, 256) !== 1) await sleep(5);
  start(65536, 16); await sleep(20);
  posted[0](); await sleep(20);
  const flagged = HEAP32[(65536 + 64) >> 2] === 1 && HEAP32[(65536 + 576) >> 2] === 1, past = HEAPU8.subarray(65536 + 832, 65536 + 832 + 64 * 16 + 64).some((x) => x);
  console.log(`${flagged && !past ? 'ok  ' : 'FAIL'} a larger read carried over: ${flagged ? 'an error' : 'no error'}, ${past ? 'written past its slot' : 'nothing written'}`);
  return flagged && !past;
}
// The browser refuses 28 of the first 128 reads for memory, but only after all the others completed: they are handed on, and the run goes on with 100
async function refused() {
  const HEAP32 = new Int32Array(new SharedArrayBuffer(1 << 17)), HEAPU8 = new Uint8Array(HEAP32.buffer), no = []; let n = 0, got = 0, full = false;
  adapter({ transferIn: () => new Promise((ok, fail) => { const k = n++; if (k >= 100 && k < 128) no.push(fail); else if (!full) ok({ status: 'ok', data: new DataView(new ArrayBuffer(16)) }); }) });
  const r = wsdrBulkIn(() => ({ HEAP32, HEAPU8 })), b = 1024, done = (b + 64) >> 2, RING = 256;
  r.wsdrBulkStart(b, b + 64, b + 64 + 4 * RING, b + 64 + 8 * RING, b + 64 + 12 * RING, RING, 128, 16);
  const take = async (until) => { for (let w = 0; got < until && w < 50;) if (HEAP32[done + got % RING] === 1 && !HEAP32[((b + 64 + 8 * RING) >> 2) + got % RING]) { Atomics.store(HEAP32, done + got % RING, 0); Atomics.notify(HEAP32, done + got % RING); got++; w = 0; } else { await sleep(1); w++; } };
  await take(1000); const before = got; // (what is behind the refused ones waits)
  for (const f of no) f(new Error('no memory'));
  await take(1000); full = true;
  console.log(`${got === 1000 ? 'ok  ' : 'FAIL'} 28 of 128 first reads refused late: ${before} packets before, ${got} of 1000 in all`);
  return got === 1000;
}
// The first stop's abort takes longer than the stop waits for it; the later stops abort again
async function late() {
  const HEAP32 = new Int32Array(new SharedArrayBuffer(1 << 19)), HEAPU8 = new Uint8Array(HEAP32.buffer); let posted = [], ms = 1000; const left = [];
  adapter({ transferIn: () => new Promise((_, no) => posted.push(no)), releaseInterface: async () => { const p = posted; posted = []; setTimeout(() => p.forEach((no) => no(new Error('aborted'))), ms); ms = 0; } });
  const r = wsdrBulkIn(() => ({ HEAP32, HEAPU8 }));
  for (let run = 0; run < 3; run++) {
    const b = 1024 + run * 65536; r.wsdrBulkStart(b, b + 64, b + 320, b + 576, b + 832, 64, 32, 16); await sleep(20);
    r.wsdrBulkStop(b); while (Atomics.load(HEAP32, b >> 2) !== 1) await sleep(5);
    left.push(posted.length); await sleep(400);
  }
  const ok = left.every((n) => n === 0);
  console.log(`${ok ? 'ok  ' : 'FAIL'} the first abort takes 1 s: reads left posted after each stop ${left}`);
  return ok;
}
// A stop aborts all reads but the oldest: the next run carries that one over, and posts the others anew
async function partly() {
  const HEAP32 = new Int32Array(new SharedArrayBuffer(1 << 18)), HEAPU8 = new Uint8Array(HEAP32.buffer); let posted = [];
  adapter({ transferIn: () => new Promise((_, no) => posted.push(no)), releaseInterface: async () => { for (const no of posted.splice(1)) no(new Error('aborted')); } });
  const r = wsdrBulkIn(() => ({ HEAP32, HEAPU8 })), start = (b) => r.wsdrBulkStart(b, b + 64, b + 320, b + 576, b + 832, 64, 32, 16);
  start(1024); await sleep(20);
  r.wsdrBulkStop(1024); while (Atomics.load(HEAP32, 256) !== 1) await sleep(5);
  start(65536); await sleep(20);
  console.log(`${posted.length === 32 ? 'ok  ' : 'FAIL'} a stop aborts all reads but the oldest: ${posted.length} of 32 in flight in the next run`);
  return posted.length === 32;
}
let ok = true;
for (const shuffle of [false, true]) for (const aborts of [true, false])
  ok = await scene(`${shuffle ? 'settled out of order' : 'in order'}, ${aborts ? 'a stop aborts the reads' : 'a stop leaves the reads posted'}`, { shuffle, aborts, runs: 3 }) && ok;
for (const f of [smaller, refused, late, partly]) ok = await f() && ok;
process.exit(ok ? 0 : 1);
