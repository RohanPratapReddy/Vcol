// host.mjs: the host for libraries in JavaScript and TypeScript (.dmp/design/addon-libraries.md). `vcol addon attach NAME --node DIR` lays it beside a copy of the library and
// functions.json, and registers the folder as an add-on; Vcol starts it behind its locks. It speaks the messages of addon-functions.md section 6, like vcol_addon.py.
// JavaScript says no types: they come from the words of the user, or from simple lines of a .d.ts or .ts file: export function f(a: number, b: string): number;
// Anything more complicated needs a word. Vcol never guesses.
import { readFileSync, existsSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const [HELLO, CALL, DESCRIPTION, IS, REFUSED, COLUMNS, FAILED] = [1, 8, 64, 65, 67, 73, 74];
const T = { number: 1, whole: 2, decimal: 3, text: 4, yesno: 5, date: 6, time: 7, bytes: 8, list: 9 };
const SIZE = { 1: 8, 2: 8, 6: 8, 7: 8, 3: 16, 5: 1 };
const KIND = { row: 1, all: 2, list: 3 };
const fns = [];
// the messages keep the standard output for themselves: what a library prints (console.log) goes to the standard error, which Vcol notes
const toVcol = process.stdout.write.bind(process.stdout);
process.stdout.write = process.stderr.write.bind(process.stderr);

function parseType(s) {
  s = String(s).trim();
  if (s.startsWith('list of ')) { const k = T[s.slice(8).trim()]; if (![1, 2, 5, 6, 7].includes(k)) throw new Error(`a list of ${s.slice(8)} is not possible yet`); return [9, k]; }
  if (s.startsWith('decimal')) return [3, Number(s.slice(7).replace(/[() ]/g, '') || 2)];
  if (!(s in T) || s === 'list') throw new Error(`'${s}' is no type`);
  return [T[s], 0];
}
const TS = { number: 'number', string: 'text', boolean: 'yesno', bigint: 'whole', Date: 'time', Uint8Array: 'bytes', 'number[]': 'list of number', Float64Array: 'list of number' };
function fromDts(text) {                                            // name -> {in: [[name, type, optional]], out}
  const out = new Map();
  const re = /export\s+(?:declare\s+)?function\s+([A-Za-z_]\w*)\s*\(([^()]*)\)\s*:\s*(?:Promise<\s*)?([\w\[\]]+)\s*>?\s*[;{]/g;      // in a .ts file the body follows
  for (const m of text.matchAll(re)) {
    const ins = []; let ok = true;
    for (const p of m[2].split(',').map((x) => x.trim()).filter(Boolean)) {
      const q = /^([A-Za-z_]\w*)(\?)?\s*:\s*([\w\[\]]+)(\s*=[^]*)?$/.exec(p);      // "= 0.2": may be left out, and the library says what counts then
      if (!q || !TS[q[3]]) { ok = false; break; }
      ins.push([q[1], TS[q[3]], q[2] || q[4] ? 'null' : null]);
    }
    if (ok && TS[m[3]]) out.set(m[1], { in: ins, out: TS[m[3]] });
  }
  return out;
}

// ---------------------------------------------------------------- bytes
const u8 = (v) => Buffer.from([v]);
const u16 = (v) => { const b = Buffer.alloc(2); b.writeUInt16LE(v); return b; };
const u32 = (v) => { const b = Buffer.alloc(4); b.writeUInt32LE(v); return b; };
const text = (s) => { const b = Buffer.from(String(s), 'utf8'); return Buffer.concat([u32(b.length), b]); };
function describe(cfg) {
  const out = [u32(2), text(cfg.addon), text(cfg.version || '1'), text(cfg.licence || ''), u32(0), u32(0), u32(0), text(''), u32(fns.length)];
  for (const f of fns) {
    out.push(text(f.name), u32(f.inputs.length));
    for (const i of f.inputs) out.push(text(i.name), u8(i.t[0]), u8(i.t[1]), u8(i.def !== null ? 1 : 0), text(i.def ?? ''), u8(i.rep ? 1 : 0), u8(0), text(''));
    out.push(u8(f.out[0]), u8(f.out[1]), u8(1), u8(f.kind), u8(f.same ? 1 : 0), text(f.about));
  }
  return Buffer.concat(out);
}
function send(kind, body) {
  let at = 0;
  do {
    const n = Math.min(body.length - at, 1 << 20), more = at + n < body.length;
    toVcol(Buffer.concat([u8(kind | (more ? 128 : 0)), Buffer.alloc(3), u32(n), body.subarray(at, at + n)]));
    at += n;
  } while (at < body.length);
  if (body.length === 0) toVcol(Buffer.concat([u8(kind), Buffer.alloc(3), u32(0)]));
}
// What JavaScript cannot hold exactly comes as Inexact, and the row that uses it is an error: never rounded in silence
class Inexact { constructor(why) { this.why = why; } }
const timeOf = (us) => (us % 1000n === 0n ? new Date(Number(us / 1000n)) : new Inexact('a time with microseconds: a Date of JavaScript has milliseconds'));
const decimalOf = (x, places) => { if (x > 2n ** 53n || x < -(2n ** 53n)) return new Inexact('a decimal with more digits than a number of JavaScript holds'); return Number(`${x}e-${places}`); };
const given = (v) => { if (v instanceof Inexact) throw new RangeError(v.why); return plain(v); };
function readColumns(b, count) {
  const cols = []; let at = 0;
  for (let c = 0; c < count; c++) {
    const kind = b[at], flags = b[at + 1], inner = b[at + 2], rows = b.readUInt32LE(at + 4); at += 8;
    let blank = null; if (flags & 1) { blank = b.subarray(at, at + ((rows + 7) >> 3)); at += (rows + 7) >> 3; }
    const v = []; const s = SIZE[kind];
    if (s) {
      for (let r = 0; r < rows; r++) {
        const p = at + s * r;
        v.push(kind === 1 ? b.readDoubleLE(p) : kind === 2 ? b.readBigInt64LE(p) : kind === 6 ? new Date(Number(b.readBigInt64LE(p)) * 86400000) : kind === 7 ? timeOf(b.readBigInt64LE(p)) : kind === 5 ? b[p] !== 0 : decimalOf(b.readBigUInt64LE(p) + (b.readBigInt64LE(p + 8) << 64n), inner));
      }
      at += s * rows;
    } else {
      const offs = []; for (let r = 0; r <= rows; r++) offs.push(b.readUInt32LE(at + 4 * r)); at += 4 * (rows + 1);
      const body = b.subarray(at, at + offs[rows]); at += offs[rows];
      for (let r = 0; r < rows; r++) {
        const piece = body.subarray(offs[r], offs[r + 1]);
        if (kind === 4) v.push(piece.toString('utf8'));
        else if (kind === 9) { const a = []; const w = SIZE[inner]; for (let k = 0; k + w <= piece.length; k += w) a.push(inner === 1 ? piece.readDoubleLE(k) : inner === 5 ? piece[k] !== 0 : plain(piece.readBigInt64LE(k))); v.push(a); }
        else v.push(new Uint8Array(piece));
      }
    }
    if (blank) for (let r = 0; r < rows; r++) if ((blank[r >> 3] >> (r & 7)) & 1) v[r] = null;
    cols.push(v);
  }
  return cols;
}
const said = (e) => (e instanceof Error ? `${e.name}: ${e.message}` : String(e)).slice(0, 200);
const need = (ok, v, what) => { if (!ok) throw new TypeError(`${v === null ? 'null' : typeof v} where ${what} was described`); };
function whole(v) { const x = typeof v === 'bigint' ? v : Number.isSafeInteger(v) ? BigInt(v) : null; if (x === null) throw new RangeError(`${String(v)} is no whole number that is exact`); if (x !== BigInt.asIntN(64, x)) throw new RangeError(`${x} is too large for a whole number of 64 bits`); return x; }
function tenths(v, places) {                                         // a decimal as a whole number of its last place. A text or bigint says what it means and must fit; a number is rounded to the places described
  if (typeof v === 'number') { if (!Number.isFinite(v) || Math.abs(v) >= 1e21) throw new RangeError(`${v} is no decimal`); v = v.toFixed(Math.min(places, 100)); }
  const m = /^([+-]?)(\d+)(?:\.(\d*))?$/.exec(typeof v === 'bigint' ? String(v) : typeof v === 'string' ? v : ''); if (!m) throw new TypeError('no decimal: a number, a bigint or a text like "12.50"');
  const f = (m[3] || '').replace(/0+$/, ''); if (f.length > places) throw new RangeError(`${v} has more than ${places} places`);
  const x = BigInt(m[2] + f.padEnd(places, '0')) * (m[1] === '-' ? -1n : 1n); if (x !== BigInt.asIntN(128, x)) throw new RangeError(`${v} is too large`); return x;
}
function encode([kind, inner], v) {                                  // one value as bytes; what does not fit its type is an error of its row
  if (kind === 4) { need(typeof v === 'string', v, 'a text'); return Buffer.from(v, 'utf8'); }
  if (kind === 8) { need(v instanceof Uint8Array || v instanceof ArrayBuffer, v, 'bytes (Uint8Array)'); return Buffer.from(v); }
  if (kind === 9) { need(Array.isArray(v) || ArrayBuffer.isView(v), v, 'a list'); return Buffer.concat(Array.from(v, (x) => encode([inner === 1 || inner === 5 ? inner : 2, 0], x))); }
  const b = Buffer.alloc(SIZE[kind]);
  if (kind === 1) { need(typeof v === 'number', v, 'a number'); b.writeDoubleLE(v); }
  else if (kind === 2) b.writeBigInt64LE(whole(v));
  else if (kind === 5) { need(typeof v === 'boolean', v, 'yes or no'); b[0] = v ? 1 : 0; }
  else if (kind === 3) { const x = tenths(v, inner); b.writeBigInt64LE(BigInt.asIntN(64, x)); b.writeBigInt64LE(BigInt.asIntN(64, x >> 64n), 8); }
  else {
    need(v instanceof Date && !Number.isNaN(v.getTime()), v, 'a date (Date)');
    if (kind === 6 && v.getTime() % 86400000 !== 0) throw new RangeError(`${v.toISOString()} has a time, and a date was described (midnight in UTC)`);
    b.writeBigInt64LE(kind === 6 ? BigInt(v.getTime() / 86400000) : BigInt(v.getTime()) * 1000n);
  }
  return b;
}
const packed = (t, v) => (v === null || v === undefined ? null : encode(t, v));
function writeColumn([kind, inner], vals) {                          // vals: what packed() gave
  const rows = vals.length, blank = Buffer.alloc((rows + 7) >> 3), none = Buffer.alloc(SIZE[kind] || 0); let any = false, at = 0; const offs = Buffer.alloc(SIZE[kind] ? 0 : 4 * (rows + 1));
  const body = vals.map((v, r) => { if (v === null) { blank[r >> 3] |= 1 << (r & 7); any = true; } const p = v ?? none; at += p.length; if (offs.length) offs.writeUInt32LE(at, 4 * (r + 1)); return p; });
  return Buffer.concat([u8(kind), u8(any ? 1 : 0), u8(inner), u8(0), u32(rows), any ? blank : Buffer.alloc(0), offs, ...body]);
}

// ---------------------------------------------------------------- finding
async function find(cfg) {
  const words = new Map((cfg.func || []).filter((w) => w && w.call).map((w) => [w.call, w]));
  const ready = [], word = [], never = [], seen = new Set();
  for (const m of cfg.modules || []) {
    const file = join(HERE, 'lib', m); let mod;
    try { mod = await import(pathToFileURL(file).href); } catch (e) { never.push({ call: m, why: `it cannot be loaded: ${String(e.message || e).slice(0, 160)}` }); continue; }
    const dts = [file.replace(/\.(m?[jt]s)$/, '.d.ts'), file.replace(/\.(m?js)$/, '.d.mts')].find((p) => existsSync(p));
    const types = file.endsWith('.ts') ? fromDts(readFileSync(file, 'utf8').replace(/^\s*\/\/.*$|\/\*[^]*?\*\//gm, '')) : dts ? fromDts(readFileSync(dts, 'utf8')) : new Map();
    for (const [n, f] of Object.entries(mod)) {
      if (typeof f !== 'function' || n.startsWith('_') || /^class\s/.test(Function.prototype.toString.call(f))) continue;
      const call = `${m}.${n}`; seen.add(call);
      const w = words.get(call), t = types.get(n);
      try {
        if (w) { if (w.on === false) continue; fns.push({ name: (w.name || n).toUpperCase(), call: f, inputs: (w.in || []).map((i) => ({ name: i.name, t: parseType(i.type), def: i.default === undefined || i.default === null ? null : typeof i.default === 'string' ? i.default : JSON.stringify(i.default), rep: !!i.repeated })), out: parseType(w.out), kind: KIND[w.kind || 'row'], same: !!w.same, about: '' }); ready.push({ call, name: (w.name || n).toUpperCase(), from: 'word' }); }
        else if (t && t.in.some(([, b]) => b.startsWith('list '))) word.push({ call, why: 'it takes a list: a word says whether that is a whole column ("kind": "all" or "list")' });
        else if (t) { fns.push({ name: n.toUpperCase(), call: f, inputs: t.in.map(([a, b, d]) => ({ name: a, t: parseType(b), def: d, rep: false })), out: parseType(t.out), kind: 1, same: false, about: '' }); ready.push({ call, name: n.toUpperCase(), from: 'types' }); }
        else word.push({ call, why: `JavaScript says no types: give them, or a .d.ts beside it (${f.length} inputs)` });
      } catch (e) { word.push({ call, why: `the word for it is wrong: ${e.message}` }); }
    }
  }
  for (const c of words.keys()) if (!seen.has(c)) never.push({ call: c, why: 'there is a word for it, and the library has no such function' });
  return { ready, word, not: never };
}

// ---------------------------------------------------------------- serving
async function* messages() {
  let buf = Buffer.alloc(0), body = [], kind = null;
  for await (const chunk of process.stdin) {
    buf = Buffer.concat([buf, chunk]);
    while (buf.length >= 8) {
      const n = buf.readUInt32LE(4); if (buf.length < 8 + n) break;
      const k = buf[0] & 127, more = buf[0] & 128; body.push(buf.subarray(8, 8 + n)); kind = k; buf = buf.subarray(8 + n);
      if (!more) { yield [kind, Buffer.concat(body)]; body = []; }
    }
  }
}
// whole numbers come as bigint; a function of JavaScript expects a number, which is exact up to 2^53. Beyond that it stays a bigint
const plain = (v) => (typeof v === 'bigint' && v >= -(2n ** 53n) && v <= 2n ** 53n ? Number(v) : v);
async function serve(cfg) {
  const about = describe(cfg); let pieces = null;
  for await (const [kind, b] of messages()) {
    if (kind === HELLO) { send(IS, about); continue; }
    if (kind !== CALL) { send(REFUSED, Buffer.concat([u8(1), text('this add-on has only functions')])); continue; }
    const index = b.readUInt32LE(0), rows = b.readUInt32LE(4), count = b.readUInt16LE(8), more = b[10];
    const f = fns[index]; let cols = readColumns(b.subarray(12), count);
    if (f.kind !== 1) { pieces = pieces ? pieces.map((p, k) => p.concat(cols[k])) : cols; if (more) continue; cols = pieces; pieces = null; }
    try {
      const failed = []; let out;
      if (f.kind === 1) {
        out = [];
        for (let r = 0; r < rows; r++) {
          try { out.push(packed(f.out, await f.call(...cols.map((c, k) => { const v = given(c[r]); return v === null && f.inputs[Math.min(k, f.inputs.length - 1)]?.def === 'null' ? undefined : v; })))); }      // left out: the default of the library counts
          catch (e) { out.push(null); failed.push([r, said(e)]); }
        }
      } else { const v = await f.call(...cols.map((c) => c.map(given))); out = (f.kind === 2 ? [v] : Array.from(v)).map((x) => packed(f.out, x)); }
      for (const [r, t] of failed) send(FAILED, Buffer.concat([u32(r), text(t)]));
      send(COLUMNS, Buffer.concat([u16(1), writeColumn(f.out, out)]));
    } catch (e) { send(FAILED, Buffer.concat([u32(0xffffffff), text(said(e))])); }
  }
}

const cfg = JSON.parse(readFileSync(join(HERE, 'functions.json'), 'utf8'));
const look = await find(cfg);
const word = process.argv[2];
if (word === 'look') toVcol(JSON.stringify(look));
else if (word === 'describe') { if (!fns.length) { process.stderr.write('no function is ready: vcol addon look\n'); process.exit(1); } send(DESCRIPTION, describe(cfg)); }
else if (word === 'check') process.exit(0);
else if (word === 'serve') await serve(cfg);
else { process.stderr.write('this is a host of Vcol for libraries in JavaScript\n'); process.exit(2); }
