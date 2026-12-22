// node host/test.mjs [outdir]: renders demo phrases to WAV and page frames to PPM through the engine's own code
// (host/barbiecan.wasm), and checks what a computer can check: every word written, nothing stuck, no NaN-like runaways,
// the filter's resonance rings at max, levels in range. It proves nothing about the unit's timing.
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const outdir = process.argv[2] || path.join(here, "out");
fs.mkdirSync(outdir, { recursive: true });

export async function load() {
  const bytes = fs.readFileSync(path.join(here, "barbiecan.wasm"));
  const memory = new WebAssembly.Memory({ initial: 64 });
  const sp = new WebAssembly.Global({ value: "i32", mutable: true }, 64 * 65536 - 16);
  const table = new WebAssembly.Table({ initial: 4, element: "anyfunc" });
  const { instance } = await WebAssembly.instantiate(bytes, { env: { __linear_memory: memory, __stack_pointer: sp, __indirect_function_table: table } });
  return { e: instance.exports, memory };
}

const RATE = 88200, FR = 128;
const stepOf = (midi) => Math.round((440 * Math.pow(2, (midi - 69) / 12)) / RATE * 2 ** 32) >>> 0;

// A rough stand-in for the unit's amplitude envelope (linear attack, exponential decay/release), voice by voice.
function synth(m, notes, seconds, { a = 0.005, d = 0.4, s = 0.7, r = 0.3, vol = 0.6 } = {}) {
  const { e, memory } = m;
  const blocks = Math.ceil((seconds * RATE) / FR);
  const L = new Float32Array(blocks * FR), R = new Float32Array(blocks * FR);
  const voices = Array.from({ length: 6 }, () => ({ note: null, env: 0, stage: 0, fresh: true }));
  let peak = 0, stuck = 0;
  for (let b = 0; b < blocks; ++b) {
    const t = b * FR / RATE;
    for (const n of notes) {
      if (Math.abs(n.on - t) < FR / RATE / 2 + 1e-9 && n.on <= t + 1e-9 && !n.started) {
        n.started = true; n.v = n.voice ?? voices.findIndex((v) => v.stage === 0);
        if (n.v < 0) n.v = 0;
        const v = voices[n.v]; v.note = n; v.stage = 1; v.events = (v.fresh ? 4 : 0) | 1; v.fresh = false;
      }
      if (n.started && !n.ended && t >= n.off) { n.ended = true; const v = voices[n.v]; if (v.note === n) { v.stage = 3; v.events |= 2; } }
    }
    for (let i = 0; i < 6; ++i) {
      const v = voices[i];
      if (v.stage === 0) continue;
      const ptr = e.hb_render(i, stepOf(v.note.midi), v.note.vel ?? 100, v.events || 0) >> 2;
      v.events = 0;
      const o = new Int32Array(memory.buffer, ptr * 4, 256);
      for (let k = 0; k < FR; ++k) {
        if (v.stage === 1) { v.env += 1 / (a * RATE); if (v.env >= 1) { v.env = 1; v.stage = 2; } }
        else if (v.stage === 2) v.env = s + (v.env - s) * Math.exp(-1 / (d * RATE));
        else if (v.stage === 3) { v.env *= Math.exp(-1 / (r * RATE)); if (v.env < 1e-4) { v.stage = 0; v.env = 0; } }
        const g = v.env * vol * ((v.note.vel ?? 100) / 127);
        const l = o[2 * k] / 2 ** 31, rr = o[2 * k + 1] / 2 ** 31;
        if (!Number.isFinite(l) || !Number.isFinite(rr)) stuck++;
        peak = Math.max(peak, Math.abs(l), Math.abs(rr));
        L[b * FR + k] += l * g; R[b * FR + k] += rr * g;
      }
    }
  }
  return { L, R, peak, stuck };
}

function wav(file, L, R, rate = RATE) {
  // decimate 88.2k -> 44.1k with a short low-pass for listening
  const n = L.length >> 1, buf = Buffer.alloc(44 + n * 4);
  buf.write("RIFF", 0); buf.writeUInt32LE(36 + n * 4, 4); buf.write("WAVEfmt ", 8); buf.writeUInt32LE(16, 16);
  buf.writeUInt16LE(1, 20); buf.writeUInt16LE(2, 22); buf.writeUInt32LE(rate / 2, 24); buf.writeUInt32LE(rate * 2, 28);
  buf.writeUInt16LE(4, 32); buf.writeUInt16LE(16, 34); buf.write("data", 36); buf.writeUInt32LE(n * 4, 40);
  let peak = 0;
  for (let i = 0; i < L.length; ++i) peak = Math.max(peak, Math.abs(L[i]), Math.abs(R[i]));
  const norm = peak > 0.89 ? 0.89 / peak : 1;
  for (let i = 0; i < n; ++i) {
    const j = 2 * i, l = (L[j] * 0.5 + (L[j - 1] || 0) * 0.25 + (L[j + 1] || 0) * 0.25) * norm;
    const r = (R[j] * 0.5 + (R[j - 1] || 0) * 0.25 + (R[j + 1] || 0) * 0.25) * norm;
    buf.writeInt16LE(Math.max(-32768, Math.min(32767, Math.round(l * 32767))), 44 + i * 4);
    buf.writeInt16LE(Math.max(-32768, Math.min(32767, Math.round(r * 32767))), 46 + i * 4);
  }
  fs.writeFileSync(file, buf);
  return peak;
}

function ppm(file, m) {
  const fb = new Uint16Array(m.memory.buffer, m.e.hb_fb(), 480 * 224);
  const img = Buffer.alloc(480 * 224 * 3);
  for (let i = 0; i < fb.length; ++i) {
    const p = fb[i];
    img[3 * i] = ((p >> 11) & 31) * 255 / 31; img[3 * i + 1] = ((p >> 5) & 63) * 255 / 63; img[3 * i + 2] = (p & 31) * 255 / 31;
  }
  fs.writeFileSync(file, Buffer.concat([Buffer.from("P6 480 224 255\n"), img]));
}

function set(m, p = {}, more = {}) {
  const P = { osc: 0, sub: 1, freq: 2, hpf: 3, pwm: 4, noise: 5, res: 6, env: 7 };
  const M = { shape: 0, chorus: 1, kybd: 2, fold: 3, phase: 4, cmos: 5, pan: 6, range: 7, vintage: 8, drops: 9, snags: 10, dice: 11 };
  for (const [k, v] of Object.entries({ ...p, ...more })) {
    if (k in P) m.e.hb_set_param(P[k], v); else if (k in M) m.e.hb_set_more(M[k], v); else throw new Error("no value " + k);
  }
}

const chord = (on, off, notes, vel = 100) => notes.map((midi) => ({ midi, on, off, vel }));

async function main() {
  const report = [];
  const run = async (name, p, more, notes, secs, env) => {
    const m = await load();
    set(m, p, more);
    const { L, R, peak, stuck } = synth(m, notes, secs, env);
    const mixPeak = wav(path.join(outdir, name + ".wav"), L, R);
    let rms = 0; for (let i = 0; i < L.length; ++i) rms += L[i] * L[i]; rms = Math.sqrt(rms / L.length);
    report.push(`${name}: engine peak ${peak.toFixed(3)} (1.0 = full scale), mix peak ${mixPeak.toFixed(2)}, rms ${rms.toFixed(3)}, bad words ${stuck}`);
    return { m, L, R, peak };
  };
  const ENV_PAD = { a: 0.4, d: 1.2, s: 0.8, r: 1.2 }, ENV_PLUCK = { a: 0.002, d: 0.35, s: 0.4, r: 0.2 };
  // 1: a pad with chorus II, pulse and saw both, a little vintage
  const pad = [...chord(0.0, 2.6, [57, 60, 64, 67]), ...chord(2.8, 5.4, [53, 57, 60, 65])];
  await run("01_frobisher_pad", { osc: 50, pwm: 40, freq: 45, res: 25, env: 20, sub: 30 }, { chorus: 2, shape: 2, vintage: 30 }, pad, 6.5, ENV_PAD);
  // 2: brass, saw, hold shape
  const brass = [...chord(0.0, 0.9, [60, 64, 67]), ...chord(1.0, 1.9, [62, 65, 69]), ...chord(2.0, 3.6, [64, 67, 71])];
  await run("02_cromwell_brass", { osc: 100, pwm: 0, freq: 30, res: 15, env: 60, sub: 20 }, { chorus: 1, shape: 3, vintage: 20 }, brass, 4.6, { a: 0.03, d: 0.4, s: 0.75, r: 0.35 });
  // 3: bass line, pulse 16', pluck shape, a little fold and cmos
  const bassNotes = [36, 36, 48, 36, 39, 36, 43, 41].map((mi, i) => ({ midi: mi, on: i * 0.25, off: i * 0.25 + 0.18, vel: 110, voice: 0 }));
  await run("03_lake_bass", { osc: 0, pwm: 20, freq: 25, res: 45, env: 55, sub: 70 }, { fold: 20, cmos: 30, range: 0, shape: 0, chorus: 0, kybd: 70 }, bassNotes, 2.4, { a: 0.002, d: 0.3, s: 0.5, r: 0.12 });
  // 4: cmos at 0, 30, 60 and 100 on a chord with chorus I (left and right break up each their own way)
  for (const c of [0, 30, 60, 100]) {
    await run(`04_cmos_${c}`, { osc: 70, pwm: 30, freq: 55, res: 20, env: 30, sub: 20 }, { chorus: 1, cmos: c, shape: 1, vintage: 0 },
      [...chord(0.0, 1.6, [48, 55, 60, 63]), ...chord(1.8, 3.2, [46, 53, 58, 62])], 3.6, { a: 0.01, d: 0.6, s: 0.7, r: 0.3 });
  }
  // 5: resonance at 100 with a closed filter: must ring by itself
  await run("05_self_oscillation", { freq: 50, res: 100, env: 0, sub: 0, noise: 0 }, { chorus: 0, vintage: 0 }, [{ midi: 60, on: 0, off: 1.5, vel: 100 }], 2, { a: 0.002, d: 1, s: 1, r: 0.2 });
  // 6: a filter sweep by hand on one held note (the knob moved block by block)
  {
    const m = await load(); set(m, { osc: 100, freq: 0, res: 70, env: 0 }, { chorus: 1 });
    const secs = 4, blocks = Math.ceil(secs * RATE / FR), L = new Float32Array(blocks * FR), R = new Float32Array(blocks * FR);
    for (let b = 0; b < blocks; ++b) {
      m.e.hb_set_param(2, Math.round(100 * Math.sin(Math.PI * b / blocks)));
      const ptr = m.e.hb_render(0, stepOf(45), 100, b === 0 ? 5 : 0) >> 2;
      const o = new Int32Array(m.memory.buffer, ptr * 4, 256);
      for (let k = 0; k < FR; ++k) { L[b * FR + k] = o[2 * k] / 2 ** 31 * 0.6; R[b * FR + k] = o[2 * k + 1] / 2 ** 31 * 0.6; }
    }
    wav(path.join(outdir, "06_sweep.wav"), L, R);
    report.push("06_sweep: written");
  }
  // 7: fold and 9: phase at 0, 33/40, 66/70 and 100 on the same plucked phrase
  const phrase = [48, 55, 60, 63, 67, 60, 55, 51].map((mi, i) => ({ midi: mi, on: i * 0.3, off: i * 0.3 + 0.22, vel: 100 }));
  for (const f of [0, 40, 70, 100]) {
    const notes = phrase.map((n) => ({ ...n, started: false, ended: false }));
    await run(`07_fold_${f}`, { osc: 60, freq: 70, res: 20, env: 30, sub: 0 }, { fold: f, shape: 0, chorus: 1, vintage: 0 }, notes, 2.8, ENV_PLUCK);
  }
  for (const f of [0, 33, 66, 100]) {
    const notes = phrase.map((n) => ({ ...n, started: false, ended: false }));
    await run(`09_phase_${f}`, { osc: 100, freq: 70, res: 20, env: 30, sub: 0 }, { phase: f, shape: 0, chorus: 1, vintage: 0 }, notes, 2.8, ENV_PLUCK);
  }
  // 8: osc from the pulse (0) to the saw (100), one note each
  {
    const notes = [0, 25, 50, 75, 100].map((o, i) => ({ midi: 57, on: i * 0.6, off: i * 0.6 + 0.5, o }));
    const m = await load(); set(m, { freq: 65, res: 10, env: 0, sub: 0, pwm: 0 }, { chorus: 0, vintage: 0 });
    const secs = 3.1, blocks = Math.ceil(secs * RATE / FR), L = new Float32Array(blocks * FR), R = new Float32Array(blocks * FR);
    for (let b = 0; b < blocks; ++b) {
      const t = b * FR / RATE, n = notes.find((q) => t >= q.on && t < q.off);
      if (!n) continue;
      m.e.hb_set_param(0, n.o);
      const ptr = m.e.hb_render(0, stepOf(57), 100, Math.abs(t - n.on) < 0.002 ? 5 : 0) >> 2;
      const o = new Int32Array(m.memory.buffer, ptr * 4, 256);
      for (let k = 0; k < FR; ++k) { L[b * FR + k] = o[2 * k] / 2 ** 31 * 0.6; R[b * FR + k] = o[2 * k + 1] / 2 ** 31 * 0.6; }
    }
    wav(path.join(outdir, "08_osc_0-25-50-75-100.wav"), L, R);
    report.push("08_osc: written");
  }
  // 10: snags and drops at 0, 50 and 100 (vintage too) on a held chord, 8 s: counted
  for (const v of [0, 50, 100]) {
    const r = await run(`10_barbi_${v}`, { osc: 70, pwm: 30, freq: 60, res: 20, env: 20, sub: 20 }, { chorus: 1, shape: 2, vintage: v, snags: v, drops: v },
      chord(0.0, 7.6, [52, 59, 64, 67, 71]), 8.2, { a: 0.05, d: 1, s: 0.9, r: 0.5 });
    report.push(`   snags and drops ${v}: ${r.m.e.hb_snags()} snags and ${r.m.e.hb_drops()} drops, 8 s`);
  }
  // 13: snags alone at 50 and 100 on a held chord, 8 s
  for (const v of [50, 100]) {
    await run(`13_snags_${v}`, { osc: 70, pwm: 30, freq: 60, res: 20, env: 20, sub: 20 }, { chorus: 1, shape: 2, vintage: 20, snags: v, drops: 0 },
      chord(0.0, 7.6, [52, 59, 64, 67, 71]), 8.2, { a: 0.05, d: 1, s: 0.9, r: 0.5 });
  }
  // 14: the four ways to break it, before and after: one phrase each, the filter fairly open
  if (process.env.AB) {
    const riff = [36, 36, 43, 48, 46, 36, 41, 39].map((mi, i) => ({ midi: mi, on: i * 0.25, off: i * 0.25 + 0.2, vel: 110 }));
    const pluckE = { a: 0.002, d: 0.3, s: 0.6, r: 0.15 };
    const one = async (name, p, more) => run(`ab_${name}`, { osc: 100, sub: 30, freq: 50, res: 30, env: 50, ...p }, { shape: 0, chorus: 0, vintage: 0, ...more },
      riff.map((n) => ({ ...n, started: false, ended: false })), 2.2, pluckE);
    for (const f of [0, 50, 100]) await one(`fold_${f}`, {}, { fold: f });
    for (const f of [0, 50, 75, 100]) await one(`phase_${f}`, {}, { phase: f });
    for (const f of [0, 30, 60, 100]) await one(`cmos_${f}`, {}, { cmos: f, chorus: 1 });
    for (const f of [0, 60, 90]) await one(`res_${f}`, { res: f }, {});
  }
  // 11: each note its own place: one note at a time, the left and right levels
  {
    const m = await load(); set(m, { osc: 100, freq: 60, res: 10, env: 0 }, { chorus: 0, vintage: 0, cmos: 0 });
    const places = [];
    for (let i = 0; i < 6; ++i) {
      let l = 0, r = 0;
      for (let b = 0; b < 40; ++b) {
        const ptr = m.e.hb_render(0, stepOf(57), 100, b === 0 ? (i === 0 ? 5 : 1) : 0) >> 2;
        const o = new Int32Array(m.memory.buffer, ptr * 4, 256);
        for (let k = 0; k < FR; ++k) { l += Math.abs(o[2 * k]); r += Math.abs(o[2 * k + 1]); }
      }
      m.e.hb_render(0, stepOf(57), 100, 2);
      places.push((r / (l + r)).toFixed(2));
    }
    report.push(`11_pan: six notes in a row, right / (left + right): ${places.join(" ")} (0.5 the middle)`);
  }

  // 12: dice, the envelope times: each of six notes alone on a held saw, the ms to half its level and, after the key,
  // the ms until it is down to a tenth (the unit's own envelope not applied: only the engine's part)
  for (const bv of [0, 100]) {
    const m = await load(); set(m, { osc: 100, freq: 100, res: 0, env: 0 }, { chorus: 0, dice: bv, cmos: 0 });
    const atk = [], rel = [];
    for (let i = 0; i < 6; ++i) {
      const lv = [];
      for (let b = 0; b < 1500; ++b) {
        const ev = b === 0 ? 5 : b === 100 ? 2 : 0;
        const ptr = m.e.hb_render(i, stepOf(57), 100, ev) >> 2;
        const o = new Int32Array(m.memory.buffer, ptr * 4, 256);
        let pk = 0; for (let k = 0; k < 256; ++k) pk = Math.max(pk, Math.abs(o[k]));
        lv.push(pk);
      }
      const top = Math.max(...lv.slice(60, 100));
      atk.push(Math.round(lv.findIndex((x) => x >= top / 2) * 1.451));
      const r = lv.slice(100).findIndex((x) => x < top / 10);
      rel.push(r < 0 ? ">2000" : Math.round(r * 1.451));
    }
    report.push(`12_dice ${bv}: ms to half level ${atk.join(" ")}; ms after the key to a tenth ${rel.join(" ")}`);
  }

  // the page: brut, force, shift, help, extremes, an animation
  {
    const play = (m, notes, blocks = 30) => {
      notes.forEach((n, i) => m.e.hb_render(i, stepOf(n), 100, 5));
      for (let b = 0; b < blocks; ++b) notes.forEach((n, i) => m.e.hb_render(i, stepOf(n), 100, 0));
    };
    let m = await load();
    m.e.hb_frame(5000, 1); ppm(path.join(outdir, "page_brut_start.ppm"), m);
    set(m, { osc: 45, pwm: 30, freq: 62, hpf: 10, sub: 60, env: 30, res: 35 }, { chorus: 1, vintage: 40, pan: 60 });
    play(m, [48, 55, 60]);
    m.e.hb_frame(6000, 1); ppm(path.join(outdir, "page_brut.ppm"), m);
    m.e.hb_frame(6100, 2, 1); ppm(path.join(outdir, "page_brut_shift.ppm"), m);   // shift held: pwm noise res env
    // the force page: the blue knob's click; a turn of the grey knob sets cmos (a more value)
    m.e.hb_input(1, 54, 0, 0); m.e.hb_input(3, 54, 0, 0);
    set(m, {}, { fold: 45, phase: 60 });
    const cm0 = m.e.hb_get_more(5);
    m.e.hb_input(4, 2, 40 * 1024, 0);
    play(m, [48, 55, 60], 10);
    m.e.hb_frame(6500, 3); ppm(path.join(outdir, "page_force.ppm"), m);
    report.push(`force page: a turn of the grey knob by 40 moved cmos ${cm0} -> ${m.e.hb_get_more(5)} (expected ${cm0 + 40})`);
    const res0 = m.e.hb_get_param(6);
    const took = m.e.hb_input(4, 2, 3 * 1024, 1);
    report.push(`force page with shift: the turn goes to the unit (input returned ${took}, expected 0)`);
    m.e.hb_input(1, 54, 0, 0); m.e.hb_input(3, 54, 0, 0);       // on to barbi
    set(m, {}, { vintage: 60, drops: 20, dice: 50 });
    const sn0 = m.e.hb_get_more(10);
    m.e.hb_input(4, 2, 45 * 1024, 0);
    play(m, [48, 55, 60], 10);
    m.e.hb_frame(6700, 4); ppm(path.join(outdir, "page_barbi.ppm"), m);
    report.push(`barbi page: a turn of the grey knob by 45 moved snags ${sn0} -> ${m.e.hb_get_more(10)} (expected ${sn0 + 45})`);
    m.e.hb_input(1, 54, 0, 0); m.e.hb_input(3, 54, 0, 0);       // back to brut (three pages)
    const ch0 = m.e.hb_get_more(1);
    m.e.hb_input(1, 57, 0, 0); m.e.hb_input(3, 57, 0, 0);       // a click of the red knob: chorus walks on
    m.e.hb_input(1, 0, 0, 0); m.e.hb_frame(9100, 5); ppm(path.join(outdir, "page_help.ppm"), m);   // the help key
    report.push(`red click walked chorus ${ch0} -> ${m.e.hb_get_more(1)} (expected ${(ch0 + 1) % 4})`);
    m.e.hb_input(1, 0, 0, 0);
    // extremes: everything at the top and at the bottom
    set(m, { osc: 100, pwm: 100, freq: 100, hpf: 100, sub: 100, noise: 100, res: 100, env: 100 }, { chorus: 3, fold: 100, phase: 100, cmos: 100, pan: 100, vintage: 100, drops: 100, snags: 100, dice: 100, range: 2 });
    play(m, [48, 60, 72, 84, 55, 67]);
    m.e.hb_frame(9500, 6); ppm(path.join(outdir, "page_extreme.ppm"), m);
    set(m, { osc: 0, pwm: 0, freq: 0, hpf: 0, sub: 0, noise: 0, res: 0, env: -100 }, { chorus: 0, fold: 0, phase: 0, cmos: 0, vintage: 0, range: 0 });
    m.e.hb_frame(9600, 7); ppm(path.join(outdir, "page_low.ppm"), m);
    // an animation: 4 s at 25 frames a second with values sweeping, on the force page
    const anim = path.join(outdir, "anim"); fs.mkdirSync(anim, { recursive: true });
    const m2 = await load();
    m2.e.hb_input(1, 54, 0, 0); m2.e.hb_input(3, 54, 0, 0);
    for (let f = 0; f < 100; ++f) {
      const ph = f / 100;
      set(m2, { osc: Math.round(50 + 50 * Math.sin(ph * 6.28)), freq: Math.round(50 + 45 * Math.sin(ph * 6.28)), res: 40, env: 70, sub: Math.round(100 * (1 - ph)) },
        { chorus: f < 33 ? 0 : f < 66 ? 1 : 3, fold: f > 50 ? 60 : 0, phase: Math.round(100 * ph), cmos: Math.round(100 * ph), vintage: 90, snags: 70, drops: 70, pan: 70 });
      for (let b = 0; b < 27; ++b) for (let i = 0; i < 3; ++i) m2.e.hb_render(i, stepOf(57 + 5 * i), 100, (b === 0 && f % 25 === 0) ? 5 : (b === 0 && f % 25 === 15 ? 2 : 0));
      m2.e.hb_frame(f * 40, f); ppm(path.join(anim, String(f).padStart(3, "0") + ".ppm"), m2);
    }
    report.push("page frames written");
  }
  console.log(report.join("\n"));
}

if (import.meta.url === `file://${process.argv[1]}`) main();
