'use strict';
/* index.js: the classes of the package, around the calls of jsport.c. No format, codec or table logic is here, only the shapes that people in JavaScript expect.
 *
 * Every call that works on a file is there twice: read() gives a promise and leaves the thread free, readSync() waits. Promises on one table, writer or database take turns by
 * themselves; a ..Sync call while one of them runs is refused with ErrorCode.Busy. */

const { isMainThread } = require('node:worker_threads');
const native = require('./build/Release/vcol.node');
const { Op, WriteMode, KeySync, ErrorCode, Capability, ChangeOp, CellType, OpenFlag, DbCall, LogCall, WorkCall } = native;

// Everything that was started is done before the program ends, also after process.exit(): node.exe itself tells a library nothing
if (isMainThread) process.on('exit', () => { try { native.work(WorkCall.End); } catch { /* nobody is left to tell */ } });

/** An error of the library. code: ErrorCode; kind: its name in C, such as "corrupt"; reply: the answer of a document command, which is there after an error too. */
class VcolError extends Error {
  constructor(message, code, kind, reply) {
    super(message);
    this.name = 'VcolError';
    this.code = code;
    this.kind = kind;
    if (reply != null) this.reply = reply;
  }
  /** Another program holds the lock: the same call may work later. */
  get busy() { return this.code === ErrorCode.Busy; }
  /** Another writer changed the same rows: begin again. */
  get conflict() { return this.code === ErrorCode.Conflict; }
}
native.setError(VcolError);
const bad = (message) => new VcolError(message, ErrorCode.Argument, 'argument');

const utf8 = new TextDecoder('utf-8', { ignoreBOM: true });
const encoder = new TextEncoder();
const dispose = Symbol.dispose ?? Symbol.for('nodejs.dispose');
const asyncDispose = Symbol.asyncDispose ?? Symbol.for('nodejs.asyncDispose');

/* ---- helpers for the two forms of a call */

/** Calls that must not run at the same time. */
class Turns {
  constructor() { this.last = Promise.resolve(); }
  next(f) {
    const p = this.last.then(f);
    this.last = p.then(() => {}, () => {});
    return p;
  }
}
/** Gives a class name() and nameSync(). raw: the call of jsport.c; args: what it gets; done: what becomes of the answer. `this.turns` puts promises in a row. */
function both(proto, name, raw, args = () => [], done = (x) => x) {
  const later = native[raw + 'Async'], now = native[raw];
  const hidden = (value) => ({ value, writable: true, configurable: true });
  Object.defineProperty(proto, name, hidden(async function (...a) {
    const list = args.apply(this, a);
    return done.call(this, await this.turns.next(() => later(this.handle, ...list)), ...a);
  }));
  Object.defineProperty(proto, name + 'Sync', hidden(function (...a) { return done.call(this, now(this.handle, ...args.apply(this, a)), ...a); }));
}
/** The same for a function that begins with a path. */
function pair(raw, args, done = (x) => x) {
  const later = native[raw + 'Async'], now = native[raw];
  return [async (...a) => done(await later(...args(...a)), ...a), (...a) => done(now(...args(...a)), ...a)];
}
const parsed = (text) => (text == null ? null : JSON.parse(text));
const rowList = (rows) => (rows instanceof BigUint64Array ? rows : BigUint64Array.from(rows, (r) => {
  if (r < 0) throw bad('row numbers begin at 0');
  return BigInt(r);
}));

/* ---- columns */

const UNITS = ['Y', 'M', 'W', 'D', 'h', 'm', 's', 'ms', 'us', 'ns'];                  // the numbers of vcol.h
const NONE = -(2n ** 63n);                                                            // a date that is not there
const ARRAYS = { i8: Int8Array, i16: Int16Array, i32: Int32Array, i64: BigInt64Array, u8: Uint8Array, u16: Uint16Array, u32: Uint32Array, u64: BigUint64Array, f32: Float32Array, f64: Float64Array, bool: Uint8Array };
const MEDIA = { image: 0xe1, video: 0xe2, audio: 0xe3, vector: 0xe4, matrix: 0xe5, tensor: 0xe6, vcol: 0xf3 };
const PIECES = new Set(['text', 'json', 'yaml', 'table', 'file', 'url', 'email', 'phone', 'struct', 'complex', 'fraction', 'bytes']);

function half(x) {                                                                    // a number of 16 bits
  const s = x & 0x8000 ? -1 : 1, e = (x >> 10) & 31, m = x & 1023;
  return e === 31 ? (m ? NaN : s * Infinity) : e ? s * 2 ** (e - 15) * (1 + m / 1024) : s * 2 ** -14 * (m / 1024);
}
function decimalText(v, places) {
  if (places <= 0) return String(v * 10n ** BigInt(-places));
  const s = String(v < 0n ? -v : v).padStart(places + 1, '0');
  return (v < 0n ? '-' : '') + s.slice(0, -places) + '.' + s.slice(-places);
}
function decimalNumber(v, places) {
  if (typeof v === 'bigint') return v;                                                // already without the point
  const m = /^([+-]?)(\d+)(?:\.(\d*))?$/.exec(String(v));
  const rest = m && (m[3] ?? '').replace(/0+$/, '');
  if (!m || rest.length > places) throw bad(`'${v}' is not a decimal number with ${places} places`);
  const n = BigInt(m[2] + rest.padEnd(places, '0'));
  return m[1] === '-' ? -n : n;
}
const isTyped = (v) => ArrayBuffer.isView(v) && !(v instanceof DataView);

/** One column of a batch: typed arrays, as they come from C. Values are made one by one when they are asked for. */
class Column {
  constructor(name, raw) {
    this.name = name;
    Object.assign(this, raw);
    if (raw.video) { this.video = new Column('video', raw.video); this.audio = new Column('audio', raw.audio); }
  }
  get length() { return this.rows; }
  isNull(row) {
    if (!(row >= 0 && row < this.rows)) throw new RangeError(`row ${row} of ${this.rows}`);
    return (this.valid !== null && this.valid !== undefined && !this.valid[row]) || (this.kind === 'datetime' && this.values[row] === NONE);
  }
  /** The bytes of a text, document or file, as they are kept; null for a null. */
  bytes(row) {
    if (this.isNull(row)) return null;
    if (this.kind === 'labels' || this.kind === 'enum') return this.data.subarray(this.offsets[this.values[row]], this.offsets[this.values[row] + 1]);
    if (!PIECES.has(this.kind)) throw new TypeError(`a column of kind ${this.kind} has no bytes`);
    return this.data.subarray(this.offsets[row], this.offsets[row + 1]);
  }
  /** The same as a text: a document as its JSON, in which no number loses a digit. */
  text(row) {
    const b = this.bytes(row);
    return b && utf8.decode(b);
  }
  /** A datetime as a Date, which knows no more than milliseconds. */
  date(row) {
    if (this.kind !== 'datetime') throw new TypeError(`a column of kind ${this.kind} has no dates`);
    if (this.isNull(row)) return null;
    const v = this.values[row], u = UNITS[this.unit];
    if (u === 'Y' || u === 'M') {
      const d = new Date(0);
      d.setUTCFullYear(u === 'Y' ? 1970 + Number(v) : 1970, u === 'Y' ? 0 : Number(v));
      return d;
    }
    if (u === 'us' || u === 'ns') { const by = u === 'us' ? 1000n : 1000000n; return new Date(Number((v - (((v % by) + by) % by)) / by)); }
    return new Date(Number(v) * { W: 604800000, D: 86400000, h: 3600000, m: 60000, s: 1000, ms: 1 }[u]);
  }
  /** One value. number, boolean, bigint (i64, u64 and datetime, in units of the column), string (text, label, char, decimal), Uint8Array (file), what JSON says, or
   *  {shape, values} for an array. */
  get(row) {
    if (this.isNull(row)) return null;
    switch (this.kind) {
      case 'number': return this.element === 'bool' ? this.values[row] !== 0 : this.element === 'f16' ? half(this.values[row]) : this.values[row];
      case 'datetime': return this.values[row];
      case 'decimal': return decimalText(this.values[row], this.places);
      case 'char': return String.fromCodePoint(this.values[row]);
      case 'array': {
        const n = this.dimensions, shape = this.shape ?? this.shapes.subarray(row * n, (row + 1) * n), at = this.#places();
        return { shape: Array.from(shape), values: this.values.subarray(at[row], at[row + 1]) };
      }
      case 'clips': return { video: this.video.get(row), audio: this.audio.get(row) };
      case 'file': case 'bytes': return this.bytes(row);
      case 'struct': case 'fraction': return loose(this.text(row));
      case 'complex': { const z = loose(this.text(row)); return typeof z.re === 'object' && z.re ? z : { re: z.re ?? NaN, im: z.im ?? NaN }; }
      case 'json': case 'table': return JSON.parse(this.text(row));
      default: return this.text(row);
    }
  }
  #at;
  #places() {                                                                         // where the array of every row begins
    if (this.#at) return this.#at;
    const n = this.dimensions, at = new Float64Array(this.rows + 1), same = this.shape && this.shape.reduce((a, b) => a * b, 1);
    for (let r = 0; r < this.rows; r++) {
      let m = same;
      if (!this.shape) { m = this.valid && !this.valid[r] ? 0 : 1; for (let d = 0; d < n; d++) m *= this.shapes[r * n + d]; }
      at[r + 1] = at[r] + m;
    }
    return (this.#at = at);
  }
  toArray() { return Array.from({ length: this.rows }, (_, r) => this.get(r)); }
  *[Symbol.iterator]() { for (let r = 0; r < this.rows; r++) yield this.get(r); }
}

/* JSON in which floats may be NaN and Infinity, which JSON.parse refuses: null, and a number that is too large */
function loose(text) {
  try { return JSON.parse(text); } catch { /* one of them is in it */ }
  return JSON.parse(text.replace(/"(?:[^"\\]|\\.)*"|-?Infinity|NaN/g, (m) => (m[0] === '"' ? m : m === 'NaN' ? 'null' : m[0] === '-' ? '-1e999' : '1e999')));
}
/* a value with parts as JSON: whole numbers above 2^53 as texts, which the library reads as numbers; bytes as base64 */
function partJson(value) {
  return JSON.stringify(value, function (k, v) {
    const x = this[k];
    if (typeof x === 'bigint' || (typeof x === 'number' && !Number.isFinite(x))) return String(x);
    if (ArrayBuffer.isView(x) && !(x instanceof Uint8Array)) return Array.from(x, (y) => (typeof y === 'bigint' ? String(y) : y));
    if (x instanceof Uint8Array) return Buffer.from(x.buffer, x.byteOffset, x.byteLength).toString('base64');
    return x instanceof Date ? x.toISOString().replace('Z', '') : v;
  });
}
/* values of any kind -> what js_column_in of jsport.c reads. The fields of objects when nobody says them: all names that are there, with the type of their first value */
function fieldsOf(name, values) {
  const seen = new Map();
  for (const v of values) if (v != null) for (const [k, x] of Object.entries(v)) { if (!seen.has(k)) seen.set(k, []); if (x != null) seen.get(k).push(x); }
  if (!seen.size) throw bad(`column '${name}': a struct without a value needs 'fields'`);
  return Array.from(seen, ([k, list]) => {
    const x = list[0], t = typeof x;
    if (x instanceof Uint8Array) return { name: k, type: 'bytes' };
    if (x instanceof Date) return { name: k, type: 'datetime', unit: 'ms' };
    if (x !== undefined && t === 'object') { if (Array.isArray(x)) return { name: k, type: 'json' }; return { name: k, type: 'struct', fields: fieldsOf(`${name}.${k}`, list) }; }
    return { name: k, type: t === 'number' ? 'f8' : t === 'bigint' ? 'i8' : t === 'boolean' ? 'bool' : 'text' };
  });
}
const FORMS = new Set(['struct', 'enum', 'complex', 'fraction', 'bytes']);
/** Kinds with parts, and bytes: {name, kind, form, data, offsets, valid}, or the numbers of complex values as they are. */
function formIn(name, kind, values, rest) {
  const { fields, called, names, numbers, withdrawn, size, of, shape, dims } = rest;
  if (kind === 'complex' && (values instanceof Float64Array || values instanceof Float32Array)) return { name, kind, values, valid: rest.valid };
  if (kind === 'enum' && !names) throw bad(`column '${name}': an enum needs its names`);
  const form = JSON.stringify({ fields: fields ?? (kind === 'struct' ? fieldsOf(name, values) : undefined), called, names, numbers, withdrawn, size, of, shape, dims });
  if (kind === 'bytes') return { name, kind, form, ...pieces(name, values) };
  const one = kind === 'complex' ? (x) => partJson(Array.isArray(x) ? { re: x[0], im: x[1] } : typeof x === 'number' ? { re: x, im: 0 } : x)
    : kind === 'fraction' ? (x) => JSON.stringify(Array.isArray(x) ? `${x[0]}/${x[1]}` : String(x)) : kind === 'enum' ? (x) => (typeof x === 'number' || typeof x === 'bigint' ? String(x) : JSON.stringify(x)) : partJson;
  return { name, kind, form, ...pieces(name, Array.from(values, (x) => (x == null ? null : rest.raw ? x : one(x)))) };
}
function pieces(name, list) {
  const n = list.length, parts = new Array(n), offsets = new Float64Array(n + 1);
  let valid = null, at = 0;
  for (let r = 0; r < n; r++) {
    const v = list[r];
    if (v == null) {
      valid ??= new Uint8Array(n).fill(1);
      valid[r] = 0;
    } else {
      const b = (parts[r] = typeof v === 'string' ? encoder.encode(v) : ArrayBuffer.isView(v) ? new Uint8Array(v.buffer, v.byteOffset, v.byteLength) : null);
      if (!b) throw bad(`column '${name}', value ${r}: a string or bytes are needed`);
      at += b.length;
    }
    offsets[r + 1] = at;
  }
  const data = new Uint8Array(at);
  for (let r = 0; r < n; r++) if (parts[r]) data.set(parts[r], offsets[r]);
  return { data, offsets, valid };
}
function numbers(Type, list, turn) {
  const values = new Type(list.length);
  let valid = null;
  for (let r = 0; r < list.length; r++) {
    if (list[r] == null) {
      valid ??= new Uint8Array(list.length).fill(1);
      valid[r] = 0;
    } else values[r] = turn(list[r]);
  }
  return { values, valid };
}
function wholeOf(element, name) {                                                     // a value that does not fit is an error, not another value
  const bits = Number(element.slice(1)), signed = element[0] === 'i';
  const low = signed ? -(2n ** BigInt(bits - 1)) : 0n, high = 2n ** BigInt(signed ? bits - 1 : bits) - 1n;
  return (v) => {
    const b = BigInt(v);
    if (b < low || b > high) throw bad(`column '${name}': ${v} does not fit ${element}`);
    return bits === 64 ? b : Number(b);
  };
}
function guess(name, list) {
  const v = list.find((x) => x != null);
  if (v === undefined || typeof v === 'string' || ArrayBuffer.isView(v)) return 'text';
  if (typeof v === 'number') return 'f64';                                            // 1 and 1.0 are one value here, so whole numbers need a kind, a bigint or a typed array
  if (typeof v === 'bigint') return 'i64';
  if (typeof v === 'boolean') return 'bool';
  if (v instanceof Date) return 'datetime';
  if (typeof v === 'object') return 'json';
  throw bad(`column '${name}': values of type ${typeof v} are not possible`);
}
function columnIn(name, v) {
  if (v instanceof Column) return { ...v, name, video: v.video && { ...v.video }, audio: v.audio && { ...v.audio } };
  if (isTyped(v)) return { name, kind: 'number', values: v };
  if (Array.isArray(v)) v = { kind: guess(name, v), values: v };
  if (!v || typeof v !== 'object' || !v.kind) throw bad(`column '${name}': an array, a typed array, a Column or {kind, values}`);
  const { kind, values, ...rest } = v;
  if (kind === 'clips') return { name, kind, ...rest };
  if (kind === 'number') return { name, kind, values, ...rest };
  if (kind === 'array') return { name, kind, values, ...rest, dtype: typeof rest.media === 'string' ? MEDIA[rest.media] : rest.dtype, shape: rest.shape && Uint32Array.from(rest.shape), shapes: rest.shapes && Uint32Array.from(rest.shapes) };
  if (rest.data && rest.offsets) return { name, kind, values, ...rest };              // flat already
  if (values == null || typeof values.length !== 'number') throw bad(`column '${name}': no values`);
  if (Object.hasOwn(ARRAYS, kind)) {
    if (values instanceof ARRAYS[kind]) return { name, kind: 'number', element: kind, values, valid: rest.valid };
    const turn = kind === 'bool' ? (x) => (x ? 1 : 0) : kind[0] === 'f' ? Number : wholeOf(kind, name);
    return { name, kind: 'number', element: kind, ...numbers(ARRAYS[kind], values, turn) };
  }
  if (kind === 'datetime') {
    const u = rest.unit ?? (values instanceof BigInt64Array ? 'us' : 'ms'), unit = typeof u === 'number' ? u : UNITS.indexOf(u);
    if (!(unit >= 0 && unit < UNITS.length)) throw bad(`column '${name}': unknown unit '${u}'`);
    if (values instanceof BigInt64Array) return { name, kind, values, valid: rest.valid, unit };
    const turn = (x) => {
      if (!(x instanceof Date)) return BigInt(x);
      if (Number.isNaN(x.getTime())) throw bad(`column '${name}': an invalid date`);
      const ms = BigInt(x.getTime());
      if (unit < 6) throw bad(`column '${name}': Date values need the unit s, ms, us or ns`);
      return unit === 6 ? (ms - (((ms % 1000n) + 1000n) % 1000n)) / 1000n : ms * 1000n ** BigInt(unit - 7);
    };
    return { name, kind, unit, ...numbers(BigInt64Array, values, turn) };
  }
  if (kind === 'decimal') {
    const places = rest.places ?? 2;
    return values instanceof BigInt64Array ? { name, kind, values, valid: rest.valid, places } : { name, kind, places, ...numbers(BigInt64Array, values, (x) => decimalNumber(x, places)) };
  }
  if (kind === 'char') return values instanceof Uint32Array ? { name, kind, values, valid: rest.valid } : { name, kind, ...numbers(Uint32Array, values, (x) => (typeof x === 'number' ? x : x.codePointAt(0))) };
  if (kind === 'labels') {
    if (!rest.levels) {                                                               // the labels in the order in which they come
      const seen = new Map();
      const c = numbers(Uint32Array, values, (x) => { if (!seen.has(x)) seen.set(x, seen.size); return seen.get(x); });
      const l = pieces(name, [...seen.keys()]);
      return { name, kind, ordered: false, ...c, data: l.data, offsets: l.offsets };
    }
    const place = new Map(rest.levels.map((x, k) => [x, k])), l = pieces(name, rest.levels);
    const c = values instanceof Uint32Array ? { values, valid: rest.valid } : numbers(Uint32Array, values, (x) => {
      const k = typeof x === 'number' ? x : place.get(x);
      if (k === undefined) throw bad(`column '${name}': '${x}' is not one of the levels`);
      return k;
    });
    return { name, kind, ordered: !!rest.ordered, ...c, data: l.data, offsets: l.offsets };
  }
  if (FORMS.has(kind)) return formIn(name, kind, values, rest);
  if (PIECES.has(kind)) {
    const list = kind === 'json' || kind === 'table' ? Array.from(values, (x) => (x == null || rest.raw ? x : JSON.stringify(x))) : values;
    if (rest.types && typeof rest.types !== 'string') rest.types = JSON.stringify(rest.types);
    return { name, kind, ...rest, dtype: MEDIA[rest.media] ?? rest.dtype, ...pieces(name, list) };
  }
  throw bad(`column '${name}': unknown kind '${kind}'`);
}
/* {name: values} or [Column] */
function columnsIn(columns) {
  if (columns == null) return null;
  return Array.isArray(columns) ? columns.map((c) => columnIn(c.name, c)) : Object.entries(columns).map(([name, v]) => columnIn(name, v));
}

/* ---- tests of a filter */

const OPS = { '=': Op.Eq, '==': Op.Eq, '!=': Op.Ne, '<>': Op.Ne, '<': Op.Lt, '<=': Op.Le, '>': Op.Gt, '>=': Op.Ge, between: Op.Between, null: Op.IsNull, 'not null': Op.IsNotNull, prefix: Op.Prefix };
function valueIn(v) {                                                                 // values of tests are texts for the library
  if (v == null || typeof v === 'string' || ArrayBuffer.isView(v)) return v;
  return v instanceof Date ? v.toISOString().replace('Z', '') : String(v);
}
function testsIn(table, where) {
  if (!where) return [];
  return where.map((t) => {
    const [column, op, value, value2] = Array.isArray(t) ? t : [t.column, t.op, t.value, t.value2];
    const code = typeof op === 'number' ? op : OPS[op];
    if (code === undefined) throw bad(`unknown test '${op}'`);
    return { column: table.columnIndex(column), op: code, value: valueIn(value), value2: valueIn(value2) };
  });
}

/* ---- tables */

const KEY = Symbol('made by the package');
/** An open .vcol file, or a table of a database file (tableAddress). */
class Table {
  constructor(key, handle, info, more) {
    if (key !== KEY) throw new TypeError('use Table.open');
    this.handle = handle;
    this.turns = new Turns();
    this.rows = info.rows;
    /** The version this handle shows, 0: the table as it is now. */
    this.version = info.version;
    this.schema = info.columns;
    for (const c of this.schema) if (c.form) c.form = JSON.parse(c.form);
    this.names = info.columns.map((c) => c.name);
    this.parts = new Map();                                                           // place.x, z.re: the numbers under which they are asked for
    Object.assign(this, more);
  }
  static async open(path, { version = 0 } = {}) { return Table.#of(await native.openAsync(path, version)); }
  static openSync(path, { version = 0 } = {}) { const h = native.open(path, version); return new Table(KEY, h, native.tableInfo(h)); }
  static async #of(h, more) { return new Table(KEY, h, await native.tableInfoAsync(h), more); }
  static #safe(path, o) { return [path, o.keys, o.file, o.minVersion, o.secret, o.parts, o.noNaN, o.sealKeys, o.sealPassword, o.sealSet, o.needSeal, o.minSeal, o.trustSealed]; }
  static #signed(r) {
    return { signedBy: r.key || null, sealedBy: r.sealed || null, signed: Object.fromEntries(r.signed.split('\n').filter((l) => l.includes('=')).map((l) => [l.slice(0, l.indexOf('=')), l.slice(l.indexOf('=') + 1)])) };
  }
  /** The program vcol of this version, which unpacks files from others that are not in the safe class for openSafe, in a process that can do nothing else. */
  static boxProgram(path = null) { native.boxProgram(path); }
  /** A file from anyone, written with {safe: true}: every byte and value is checked before the first one is used. */
  static async openSafe(path, options = {}) { const r = await native.openSafeAsync(...Table.#safe(path, options)); return Table.#of(r.handle, Table.#signed(r)); }
  static openSafeSync(path, options = {}) { const r = native.openSafe(...Table.#safe(path, options)); return new Table(KEY, r.handle, native.tableInfo(r.handle), Table.#signed(r)); }
  /** An encrypted file of our own; nothing decrypted goes to the disk. */
  static async openSealed(path, secret) { return Table.#of(await native.openSealedAsync(path, secret)); }
  static openSealedSync(path, secret) { const h = native.openSealed(path, secret); return new Table(KEY, h, native.tableInfo(h)); }

  get length() { return this.rows; }
  columnIndex(column) {
    let k = typeof column === 'number' ? column : this.names.indexOf(column);
    if (k < 0) {
      k = this.parts.get(column);
      if (k === undefined) this.parts.set(column, (k = native.tableColumn(this.handle, String(column))));
      return k;
    }
    if (!(Number.isInteger(k) && k >= 0 && k < this.names.length)) throw bad(`no column '${column}'`);
    return k;
  }
  columnList(columns) { return Uint32Array.from(columns ?? this.names.keys(), (c) => this.columnIndex(c)); }
  /** Closes the file as soon as no scan and no value reads from it. */
  close() { native.close(this.handle); }
  [dispose]() { this.close(); }

  async *batches(options) {
    const s = await this.scan(options);
    try { for (let b; (b = await s.next()); ) yield b; } finally { s.close(); }
  }
  *batchesSync(options) {
    const s = this.scanSync(options);
    try { for (let b; (b = s.nextSync()); ) yield b; } finally { s.close(); }
  }
}
/** Columns by name; one that is there twice counts once. */
const byName = (list) => Object.fromEntries(list.map((c) => [c.name, c]));
const named = (list, names, table) => byName(list.map((raw, k) => {
  const c = new Column(names[k], raw), form = table.schema[table.names.indexOf(names[k])]?.form;
  if (form) c.form = JSON.stringify(form);                                            // so that it can be written as it was
  return c;
}));
const namesOf = (t, columns) => Array.from(columns ?? t.names, (c) => (typeof c === 'number' ? t.names[c] : c));

both(Table.prototype, 'read', 'tableRead', function ({ columns, start = 0, count = this.rows - start, ranges, threads = 0 } = {}) {
  const list = ranges ?? [[start, count]];
  return [this.columnList(columns), rowList(list.flatMap((r) => (Array.isArray(r) ? r : [r.start, r.count]))), threads];
}, function (list, o = {}) { return named(list, namesOf(this, o.columns), this); });
both(Table.prototype, 'take', 'tableTake', function (rows, columns) { return [this.columnList(columns), rowList(rows)]; }, function (list, rows, columns) { return named(list, namesOf(this, columns), this); });
both(Table.prototype, 'find', 'tableFind', function (column, low, high = low) { return [this.columnIndex(column), valueIn(low), valueIn(high)]; });
both(Table.prototype, 'findMany', 'tableFindMany', function (column, keys) { return [this.columnIndex(column), columnIn('key', keys)]; }, (r) =>
  Array.from({ length: r.offsets.length - 1 }, (_, k) => r.rows.subarray(r.offsets[k], r.offsets[k + 1])));
both(Table.prototype, 'filter', 'tableFilter', function (where, { any = false } = {}) { return [testsIn(this, where), any]; });
both(Table.prototype, 'findInDocuments', 'tableDocFind', function (column, path, low, high = low) { return [this.columnIndex(column), path, valueIn(low), valueIn(high)]; });
both(Table.prototype, 'rowIds', 'tableRowIds', function (start = 0, count = this.rows - start) { return [start, count]; });
both(Table.prototype, 'field', 'tableField', function (column, row, path) { return [this.columnIndex(column), row, path]; }, (text) => (text == null ? undefined : JSON.parse(text)));
both(Table.prototype, 'fields', 'tableFields', function (column) { return [this.columnIndex(column)]; }, parsed);
both(Table.prototype, 'stats', 'tableStats');
both(Table.prototype, 'verify', 'tableVerify');
const dumpArgs = (lines) => function (path, { columns, rows, limit, rowId = false, escape = false } = {}) { return [path, lines, columns && namesOf(this, columns), rows && rowList(rows), limit, rowId, escape]; };
both(Table.prototype, 'toCsv', 'tableDump', dumpArgs(false));
both(Table.prototype, 'toJsonLines', 'tableDump', dumpArgs(true));
both(Table.prototype, 'scan', 'scanOpen', function ({ columns, start = 0, count = 0, batchRows = 0, batchBytes = 0, where, any = false, threads = 0 } = {}) {
  return [this.columnList(columns), start, count, batchRows, batchBytes, testsIn(this, where), any, threads];
}, function (handle, o = {}) { return new Scan(KEY, handle, this, namesOf(this, o.columns)); });
both(Table.prototype, 'openValue', 'valueOpen', function (column, row) { return [this.columnIndex(column), row]; }, function (r) { return r && new Value(KEY, r.handle, this, r.size); });

/** A table read in batches. */
class Scan {
  constructor(key, handle, table, names) {
    if (key !== KEY) throw new TypeError('use table.scan');
    this.handle = handle;
    this.turns = table.turns;
    this.table = table;
    this.names = names;
  }
  close() { native.close(this.handle); }
  [dispose]() { this.close(); }
  async *[Symbol.asyncIterator]() { try { for (let b; (b = await this.next()); ) yield b; } finally { this.close(); } }
  *[Symbol.iterator]() { try { for (let b; (b = this.nextSync()); ) yield b; } finally { this.close(); } }
}
both(Scan.prototype, 'next', 'scanNext', undefined, function (b) { return b && { columns: named(b.columns, this.names, this.table), rows: b.rows }; });
both(Scan.prototype, 'seek', 'scanSeek', (row) => [row]);

/** One text, document or file in pieces. It may be larger than memory. */
class Value {
  constructor(key, handle, table, size) {
    if (key !== KEY) throw new TypeError('use table.openValue');
    this.handle = handle;
    this.turns = table.turns;
    this.size = size;
  }
  close() { native.close(this.handle); }
  [dispose]() { this.close(); }
  async *[Symbol.asyncIterator]() { try { for (let b; (b = await this.read()).length; ) yield b; } finally { this.close(); } }
}
both(Value.prototype, 'read', 'valueRead', (most = 1 << 18) => [most]);
both(Value.prototype, 'seek', 'valueSeek', (at) => [at]);

/* ---- writers */

/** Writes rows in batches of any size. End it with finish or abort. */
class Writer {
  constructor(key, handle) {
    if (key !== KEY) throw new TypeError('use Writer.open');
    this.handle = handle;
    this.turns = new Turns();
  }
  static #args(path, { mode = WriteMode.New, key, batchRows = 0, batchBytes = 0, ...options } = {}) { return [path, mode, key, batchRows, batchBytes, options]; }
  static async open(path, options) { return new Writer(KEY, await native.writerOpenAsync(...Writer.#args(path, options))); }
  static openSync(path, options) { return new Writer(KEY, native.writerOpen(...Writer.#args(path, options))); }
  /** Drops the rows that are not written yet; a new table does not appear. Does nothing after finish. */
  abort() { native.close(this.handle); }
  [dispose]() { this.abort(); }
  /** One row whose value in `column` comes from an iterable or stream of bytes or strings. After an error only abort is left. */
  async writeFrom(columns, column, source, row) {
    const list = columnsIn(columns), k = list.findIndex((c) => c.name === column);
    if (k < 0) throw bad(`no column '${column}'`);
    return this.turns.next(async () => {
      await native.writerBeginAsync(this.handle, list, row === undefined ? null : rowList([row]));
      for await (const piece of source) await native.writerMoreAsync(this.handle, k, piece);
      await native.writerEndAsync(this.handle);
    });
  }
}
both(Writer.prototype, 'write', 'writerPush', (columns) => [columnsIn(columns), null]);
both(Writer.prototype, 'update', 'writerPush', (rows, columns) => [columnsIn(columns), rowList(rows)]);
both(Writer.prototype, 'delete', 'writerPush', (rows) => [null, rowList(rows)]);
both(Writer.prototype, 'flush', 'writerFlush');
both(Writer.prototype, 'finish', 'writerFinish');
Writer.prototype.writeScan = async function (scan) { return this.turns.next(() => scan.turns.next(() => native.writerScanAsync(this.handle, scan.handle))); };
Writer.prototype.writeScanSync = function (scan) { native.writerScan(this.handle, scan.handle); };

/* ---- functions on files */

const [write, writeSync] = pair('write', (path, columns, options) => [path, columnsIn(columns), options]);
const [append, appendSync] = pair('append', (path, columns, options) => [path, columnsIn(columns), options]);
const [appendColumns, appendColumnsSync] = pair('appendColumns', (path, columns, options) => [path, columnsIn(columns), options]);
const changesIn = (list) => list.map((c) => {
  if (c.append) return { op: ChangeOp.Append, columns: columnsIn(c.append) };
  if (c.upsert) return { op: ChangeOp.Upsert, key: c.key, columns: columnsIn(c.upsert) };
  if (c.update) return { op: ChangeOp.Update, rows: rowList(c.rows), columns: columnsIn(c.update) };
  if (c.delete) return { op: ChangeOp.Delete, rows: rowList(c.delete) };
  throw bad('a change is {append}, {upsert, key}, {update, rows} or {delete}');
});
const [apply, applySync] = pair('apply', (path, changes, options) => [path, changesIn(changes), options]);
const [upsert, upsertSync] = pair('apply', (path, key, columns, options) => [path, changesIn([{ upsert: columns, key }]), options]);
const [updateRows, updateRowsSync] = pair('apply', (path, rows, columns, options) => [path, changesIn([{ update: columns, rows }]), options]);
const [deleteRows, deleteRowsSync] = pair('apply', (path, rows, options) => [path, changesIn([{ delete: rows }]), options]);
const [dropColumns, dropColumnsSync] = pair('dropColumns', (path, names, options) => [path, names, options]);
const [compact, compactSync] = pair('compact', (path, options) => [path, options]);
const [versions, versionsSync] = pair('versions', (path) => [path], (list) => list.map((v) => ({ ...v, time: new Date(v.time), until: v.until ? new Date(v.until) : null })));
const [dropVersions, dropVersionsSync] = pair('versionsDrop', (path, before) => [path, before]);
const [packVersions, packVersionsSync] = pair('versionsPack', (path, deep = 0) => [path, deep]);
const [changesPending, changesPendingSync] = pair('changesPending', (path) => [path]);
const [diff, diffSync] = pair('diff', (path, from, to = 0, scope) => [path, from, to, scope], parsed);
const [restore, restoreSync] = pair('restore', (path, version, { scope, ...options } = {}) => [path, version, scope, options]);
const [scopes, scopesSync] = pair('scopes', (path) => [path], parsed);
const [fromCsv, fromCsvSync] = pair('importText', (source, path, options) => [source, path, false, options]);
const [fromJsonLines, fromJsonLinesSync] = pair('importText', (source, path, options) => [source, path, true, options]);
const [fecAdd, fecAddSync] = pair('fecAdd', (path, percent) => [path, percent]);
const [fecVerify, fecVerifySync] = pair('fecVerify', (path) => [path]);
const [fecRepair, fecRepairSync] = pair('fecRepair', (path, fix = true) => [path, fix ? 1 : 0]);
const [keygen, keygenSync] = pair('keygen', (privateKey, publicKey, password) => [privateKey, publicKey, password]);
const [sign, signSync] = pair('sign', (path, privateKey, { signature, password } = {}) => [path, privateKey, signature, password]);
const [checkSignature, checkSignatureSync] = pair('checkSignature', (path, publicKey, signature) => [path, publicKey, signature]);
const [signInside, signInsideSync] = pair('signInside', (path, privateKey, { password, file, time, version } = {}) => [path, privateKey, password, file, time, version]);
const [signRemove, signRemoveSync] = pair('signRemove', (path) => [path]);
const [seal, sealSync] = pair('seal', (path, out, secret) => [path, out, secret]);
const [unseal, unsealSync] = pair('unseal', (path, out, secret) => [path, out, secret]);

/* ---- database files: cells and answers in one piece of bytes (vdb_pack_result), read here */

/** A decimal or a date of SQL, as the text that is kept. */
class Decimal { constructor(text) { this.text = String(text); } toString() { return this.text; } toJSON() { return this.text; } }
class SqlDate { constructor(text) { this.text = String(text); } toString() { return this.text; } toJSON() { return this.text; } }
/** A document as a parameter of SQL. */
class Json { constructor(value) { this.value = value; } }

const whole = (b) => (b >= -9007199254740991n && b <= 9007199254740991n ? Number(b) : b);      // a bigint only where a number would lose digits
class Packer {
  constructor() { this.b = new Uint8Array(256); this.v = new DataView(this.b.buffer); this.n = 0; }
  room(n) {
    if (this.n + n <= this.b.length) return;
    const b = new Uint8Array(Math.max(this.b.length * 2, this.n + n));
    b.set(this.b); this.b = b; this.v = new DataView(b.buffer);
  }
  u8(x) { this.room(1); this.b[this.n++] = x; }
  u32(x) { this.room(4); this.v.setUint32(this.n, x, true); this.n += 4; }
  i64(x) { this.room(8); this.v.setBigInt64(this.n, x, true); this.n += 8; }
  f64(x) { this.room(8); this.v.setFloat64(this.n, x, true); this.n += 8; }
  bytes(x) { this.room(x.length); this.b.set(x, this.n); this.n += x.length; }
  done() { return this.b.subarray(0, this.n); }
}
function packCells(params) {
  if (!params || !params.length) return null;
  const p = new Packer();
  const piece = (type, x) => { const b = typeof x === 'string' ? encoder.encode(x) : x; p.u8(type); p.i64(BigInt(b.length)); p.bytes(b); };
  p.u32(params.length);
  for (const v of params) {
    if (v == null) p.u8(CellType.Null);
    else if (typeof v === 'boolean') { p.u8(CellType.Bool); p.u8(v ? 1 : 0); }
    else if (typeof v === 'number') { if (Number.isSafeInteger(v) && !Object.is(v, -0)) { p.u8(CellType.Int); p.i64(BigInt(v)); } else { p.u8(CellType.Float); p.f64(v); } }
    else if (typeof v === 'bigint') { if (BigInt.asIntN(64, v) === v) { p.u8(CellType.Int); p.i64(v); } else piece(CellType.Decimal, String(v)); }
    else if (typeof v === 'string') piece(CellType.Text, v);
    else if (ArrayBuffer.isView(v)) piece(CellType.Bytes, new Uint8Array(v.buffer, v.byteOffset, v.byteLength));
    else if (v instanceof Date) piece(CellType.Date, v.toISOString().replace('T', ' ').replace('Z', ''));
    else if (v instanceof Decimal) piece(CellType.Decimal, v.text);
    else if (v instanceof SqlDate) piece(CellType.Date, v.text);
    else if (v instanceof Json) piece(CellType.Json, JSON.stringify(v.value));
    else throw bad(`a parameter of type ${v.constructor?.name ?? typeof v} is not possible: for a document there is Json`);
  }
  return p.done();
}
class Unpacker {
  constructor(b) { this.b = b; this.v = new DataView(b.buffer, b.byteOffset, b.byteLength); this.n = 0; }
  u8() { return this.b[this.n++]; }
  u32() { const x = this.v.getUint32(this.n, true); this.n += 4; return x; }
  u64() { const x = Number(this.v.getBigUint64(this.n, true)); this.n += 8; return x; }
  i64() { const x = whole(this.v.getBigInt64(this.n, true)); this.n += 8; return x; }
  take(n) { const x = this.b.subarray(this.n, this.n + n); this.n += n; return x; }
  text(n) { return utf8.decode(this.take(n)); }
  cell() {
    const t = this.u8();
    switch (t) {
      case CellType.Null: return null;
      case CellType.Bool: return this.u8() !== 0;
      case CellType.Int: return this.i64();
      case CellType.Float: { const x = this.v.getFloat64(this.n, true); this.n += 8; return x; }
      case CellType.Bytes: return this.take(this.u64()).slice();
      case CellType.Decimal: return new Decimal(this.text(this.u64()));
      case CellType.Date: return new SqlDate(this.text(this.u64()));
      case CellType.Json: return JSON.parse(this.text(this.u64()));
      default: return this.text(this.u64());
    }
  }
}
/* one piece of an answer: its head and its rows as arrays */
function unpack(data) {
  const u = new Unpacker(data), n = u.u32();
  const r = { rowCount: u.u64(), changed: u.u64(), lastId: u.i64(), notice: u.text(u.u32()), columns: [], rows: [] };
  for (let k = 0; k < n; k++) r.columns.push(u.text(u.u32()));
  for (let left = u.u64(); left > 0; left--) { const row = new Array(n); for (let k = 0; k < n; k++) row[k] = u.cell(); r.rows.push(row); }
  return r;
}
const BATCH = 4096;

/** A file with many databases and tables. A transaction belongs to the Database, so give every one a Database of its own. */
class Database {
  constructor(key, handle) {
    if (key !== KEY) throw new TypeError('use Database.open');
    this.handle = handle;
    this.turns = new Turns();
  }
  static #args(path, { create, readOnly, noCompanion, normal, purgeNow, keepDays = 0, wait = 0, memory = 0 } = {}) {
    return [path, wait, (create ? OpenFlag.Create : 0) | (readOnly ? OpenFlag.ReadOnly : 0) | (noCompanion ? OpenFlag.NoCompanion : 0) | (normal ? OpenFlag.Normal : 0) | (purgeNow ? OpenFlag.PurgeNow : 0) | (Math.min(Math.max(Math.trunc(keepDays), 0), 3650000) << 8), memory];
  }
  static async open(path, options) {
    const d = new Database(KEY, await native.dbOpenAsync(...Database.#args(path, options)));
    try { if (options?.database) await d.use(options.database); } catch (e) { await d.close().catch(() => {}); throw e; }
    return d;
  }
  static openSync(path, options) {
    const d = new Database(KEY, native.dbOpen(...Database.#args(path, options)));
    try { if (options?.database) d.useSync(options.database); } catch (e) { try { d.closeSync(); } catch { /* the first error counts */ } throw e; }
    return d;
  }
  async [asyncDispose]() { if (!this.closed) await this.close(); }
  /** Ends the command that runs now, with an error. */
  stop() { native.dbStop(this.handle, true); }

  /* one command in its turn; `signal` ends it */
  #run(signal, f) {
    return this.turns.next(async () => {
      signal?.throwIfAborted();
      const p = f(), stop = () => this.stop();                                       // f has begun: a stop before it would be taken back
      signal?.addEventListener('abort', stop, { once: true });
      try { return await p; } catch (e) { signal?.throwIfAborted(); throw e; } finally { signal?.removeEventListener('abort', stop); }
    });
  }
  /** One SQL command. Values belong into params ($1, ? or :name), never into the text. */
  async exec(sql, params, { signal } = {}) {
    let r = null;
    for await (const b of this.#pieces(sql, params, signal)) if (r) { for (const row of b.rows) r.rows.push(row); } else r = b;
    return r;
  }
  execSync(sql, params) { return unpack(native.dbExec(this.handle, sql, packCells(params), 0).data); }
  /** The rows of a large answer, some thousand at a time in memory of JavaScript. */
  async *query(sql, params, { signal } = {}) { for await (const b of this.#pieces(sql, params, signal)) yield* b.rows; }
  async *#pieces(sql, params, signal) {
    const packed = packCells(params);
    const { data, more } = await this.#run(signal, () => native.dbExecAsync(this.handle, sql, packed, BATCH));
    try {
      yield unpack(data);
      for (let end = !more; !end; ) { const p = await native.rowsNextAsync(more, BATCH); end = p.end; yield unpack(p.data); }
    } finally { if (more) native.close(more); }
  }
  /** One document command: an object, or Extended JSON as a string. */
  async doc(command, { signal } = {}) {
    const text = typeof command === 'string' ? command : JSON.stringify(command);
    return parsed(await this.#run(signal, () => native.dbDocAsync(this.handle, text)));
  }
  docSync(command) { return parsed(native.dbDoc(this.handle, typeof command === 'string' ? command : JSON.stringify(command))); }
  /** Runs f in a transaction: commits when it is done, rolls back when it fails. */
  async transaction(f, { now = false } = {}) {
    await this.begin(now);
    let r;
    try { r = await f(this); } catch (e) { await this.rollback().catch(() => {}); throw e; }
    try { await this.commit(); } catch (e) { if (e.busy) await this.rollback().catch(() => {}); throw e; }      // busy leaves it open, every other error has ended it
    return r;
  }
  /** Takes the file for key commands, until that is closed. memory: for decoded values, 0: 256 MiB. */
  async keys({ sync = KeySync.Each, memory = 0 } = {}) { return new Keys(KEY, this, await this.turns.next(() => native.keysOpenAsync(this.handle, sync, memory))); }
}
both(Database.prototype, 'close', 'dbClose', undefined, function () { this.closed = true; });
const calls = {
  use: DbCall.Use, commit: DbCall.Commit, rollback: DbCall.Rollback, savepoint: DbCall.Savepoint, release: DbCall.Release, checkpoint: DbCall.Checkpoint, vacuum: DbCall.Vacuum,
  renameDatabase: DbCall.RenameDatabase, dropDatabase: DbCall.DropDatabase, rename: DbCall.Rename, drop: DbCall.Drop, fold: DbCall.Fold, toPlain: DbCall.ToPlain,
  approvePrograms: DbCall.ApprovePrograms, dropProgram: DbCall.DropProgram, login: DbCall.Login,
};
for (const [name, call] of Object.entries(calls)) both(Database.prototype, name, 'dbDo', (a, b) => [call, a, b], () => undefined);
both(Database.prototype, 'begin', 'dbDo', (now = false) => [now ? DbCall.BeginNow : DbCall.Begin], () => undefined);
both(Database.prototype, 'wal', 'dbDo', (on) => [on ? DbCall.WalOn : DbCall.WalOff], () => undefined);
both(Database.prototype, 'createDatabase', 'dbDo', (name, settings) => [DbCall.CreateDatabase, name, settings && JSON.stringify(settings)], () => undefined);
for (const [name, call] of Object.entries({ state: DbCall.State, databases: DbCall.Databases, tables: DbCall.Tables, rules: DbCall.Rules })) both(Database.prototype, name, 'dbDo', (a) => [call, a], (r) => parsed(r.json));
both(Database.prototype, 'logout', 'dbDo', () => [DbCall.Login], () => undefined);
both(Database.prototype, 'saveProgram', 'dbDo', (text, revision) => [DbCall.SaveProgram, text, revision === undefined ? undefined : String(revision)], () => undefined);
both(Database.prototype, 'programs', 'dbDo', (texts = false) => [DbCall.Programs, texts ? 'text' : undefined], (r) => parsed(r.json));
both(Database.prototype, 'checkProgram', 'dbDo', (text) => [DbCall.CheckProgram, text], (r) => parsed(r.json));
const asked = (x) => (typeof x === 'string' ? x : JSON.stringify(x));
const at = (revision) => (revision === undefined ? undefined : String(revision));
both(Database.prototype, 'lookAtProgram', 'dbDo', (text) => [DbCall.LookAtProgram, text], (r) => parsed(r.json));
both(Database.prototype, 'setProgram', 'dbDo', (text, settings) => [DbCall.SetProgram, text, asked(settings)], (r) => parsed(r.json).text);
both(Database.prototype, 'programChanges', 'dbDo', () => [DbCall.ProgramChanges], (r) => parsed(r.json));
both(Database.prototype, 'programUses', 'dbDo', (kind, name) => [DbCall.ProgramUses, kind, name], (r) => parsed(r.json).uses);
both(Database.prototype, 'alterProgram', 'dbDo', (spec, revision) => [DbCall.AlterProgram, asked(spec), at(revision)], () => undefined);
both(Database.prototype, 'importPrograms', 'dbDo', (text, revision) => [DbCall.ImportPrograms, text, at(revision)], () => undefined);
both(Database.prototype, 'changeRights', 'dbDo', (text, revision) => [DbCall.ChangeRights, text, at(revision)], () => undefined);
both(Database.prototype, 'beginTrial', 'dbDo', () => [DbCall.Trial, 'on'], () => undefined);
both(Database.prototype, 'endTrial', 'dbDo', () => [DbCall.Trial], (r) => parsed(r.json).not_done);
both(Database.prototype, 'step', 'dbDo', (ask) => [DbCall.Step, asked(ask)], (r) => parsed(r.json));
both(Database.prototype, 'sheet', 'dbDo', (ask) => [DbCall.Sheet, asked(ask)], (r) => parsed(r.json));
both(Database.prototype, 'texts', 'dbDo', (ask) => [DbCall.Text, asked(ask)], (r) => parsed(r.json));
both(Database.prototype, 'verify', 'dbDo', (table) => [DbCall.Verify, table], (r) => ({ bad: r.count, report: parsed(r.json) ?? [] }));

const convertArgs = (source, target, options) => [source, target, options && JSON.stringify(options)];
const [importDump, importDumpSync] = pair('dbImport', convertArgs, parsed);
const [exportDump, exportDumpSync] = pair('dbExport', convertArgs, parsed);
const [backup, backupSync] = pair('dbBackup', (path, target) => [path, target]);
const [isDatabase, isDatabaseSync] = pair('isDatabase', (path) => [path]);

/* ---- Keys */

/** An answer that begins with -, such as WRONGTYPE. */
class KeyError extends Error { constructor(message) { super(message); this.name = 'KeyError'; } }

/* one value of the protocol RESP, version 2 or 3 -> [value, the place behind it]. Errors inside of a list stay values */
function resp(b, at) {
  let end = at + 1;
  while (end + 1 < b.length && (b[end] !== 13 || b[end + 1] !== 10)) end++;
  if (end + 1 >= b.length) throw new VcolError('a bad answer', ErrorCode.Other, 'other');
  const line = utf8.decode(b.subarray(at + 1, end)), type = String.fromCharCode(b[at]);
  let next = end + 2, n;
  switch (type) {
    case '+': return [line, next];
    case '-': return [new KeyError(line), next];
    case '_': return [null, next];
    case '#': return [line === 't', next];
    case '(': return [BigInt(line), next];
    case ',': return [line === 'inf' ? Infinity : line === '-inf' ? -Infinity : Number(line), next];
    case ':': return [whole(BigInt(line)), next];
  }
  n = Number(line);
  switch (type) {
    case '$': case '=': case '!': {
      if (n < 0) return [null, next];
      if (!Number.isInteger(n) || next + n + 2 > b.length) break;
      const v = b.slice(next, next + n);
      return [type === '!' ? new KeyError(utf8.decode(v)) : v, next + n + 2];
    }
    case '*': case '~': case '>': {
      if (n < 0) return [null, next];
      const list = [];
      for (let v; n > 0; n--) { [v, next] = resp(b, next); list.push(v); }
      return [list, next];
    }
    case '%': case '|': {
      const m = new Map();
      for (let k, v; n > 0; n--) { [k, next] = resp(b, next); [v, next] = resp(b, next); m.set(k instanceof Uint8Array ? utf8.decode(k) : k, v); }
      return [m, next];
    }
  }
  throw new VcolError('a bad answer', ErrorCode.Other, 'other');
}
/* bytes -> strings, for `run` */
function readable(v) {
  if (v instanceof Uint8Array) return utf8.decode(v);
  if (Array.isArray(v)) return v.map(readable);
  return v instanceof Map ? new Map(Array.from(v, ([k, x]) => [k, readable(x)])) : v;
}

/** A Database that is used for key commands only, until close. */
class Keys {
  #db; #timer; #ticking = null;
  constructor(key, db, handle) {
    if (key !== KEY) throw new TypeError('use database.keys');
    this.#db = db;
    this.handle = handle;
    this.sessions = new Set();
    this.running = new Set();
    this.#timer = setInterval(() => {                                                // expired keys, changes that are due. An error comes again with the next flush
      if (!this.#ticking) this.#ticking = native.keysTickAsync(this.handle).catch(() => {}).finally(() => { this.#ticking = null; });
    }, 100);
    this.#timer.unref();
  }
  /** A session: SELECT, MULTI, WATCH and SUBSCRIBE belong to it. */
  connect() { if (this.closing) throw bad('the keys are closed'); return new KeySession(KEY, this, native.connOpen(this.handle)); }
  /** Writes what is not written yet. */
  flush() { return this.track(native.keysFlushAsync(this.handle)); }
  track(p) { this.running.add(p); const done = () => this.running.delete(p); p.then(done, done); return p; }
  /** Ends commands that wait, writes, closes all sessions and gives the Database back. If it cannot write, everything stays open. */
  async close() {
    if (this.closing) return this.closing;
    let written = false;
    this.closing = (async () => {
      native.dbStop(this.#db.handle, true);
      try { await Promise.allSettled([...this.running]); } finally { native.dbStop(this.#db.handle, false); }
      await native.keysFlushAsync(this.handle);
      written = true;
      clearInterval(this.#timer);
      await this.#ticking;
      for (const s of this.sessions) s.close();
      await native.keysCloseAsync(this.handle);
    })();
    try { await this.closing; } catch (e) { if (!written) this.closing = null; throw e; }
  }
  async [asyncDispose]() { await this.close(); }
}
/** One session. Its commands run one after another; one that waits, such as BLPOP, needs a thread of the pool of Node (UV_THREADPOOL_SIZE) meanwhile. */
class KeySession {
  constructor(key, keys, handle) {
    if (key !== KEY) throw new TypeError('use keys.connect');
    this.keys = keys;
    this.handle = handle;
    this.turns = new Turns();
    this.mail = [];
    keys.sessions.add(this);
  }
  /** One command. Words: strings, numbers, bigints or bytes. Values come as strings; an error answer is thrown as a KeyError. */
  async run(...words) { return readable(await this.runBytes(...words)); }
  /** The same with values as Uint8Array. */
  runBytes(...words) {
    const p = new Packer();
    for (const w of words) {
      if (!(typeof w === 'string' || typeof w === 'number' || typeof w === 'bigint' || ArrayBuffer.isView(w))) return Promise.reject(bad(`a word of type ${typeof w} is not possible`));
      const b = ArrayBuffer.isView(w) ? new Uint8Array(w.buffer, w.byteOffset, w.byteLength) : encoder.encode(String(w));
      p.u32(b.length); p.bytes(b);
    }
    const packed = p.done();
    return this.keys.track(this.turns.next(async () => {
      if (this.keys.closing) throw bad('the keys are closed');
      const a = await native.connRunAsync(this.handle, packed);
      if (!a.length) return null;                                                    // CLIENT REPLY OFF
      let [v, at] = resp(a, 0);
      for (let m; at < a.length; ) { [m, at] = resp(a, at); this.mail.push(m); }     // SUBSCRIBE a b: an answer for each
      if (v instanceof KeyError) throw v;
      return v;
    }));
  }
  /** The messages of channels that came in since. */
  messages() {
    return this.turns.next(async () => {
      const a = native.connMail(this.handle), list = this.mail;
      this.mail = [];
      for (let v, at = 0; at < a.length; ) { [v, at] = resp(a, at); list.push(v); }
      return list.map(readable);
    });
  }
  close() { native.close(this.handle); this.keys.sessions.delete(this); }
  [dispose]() { this.close(); }
}

/* ---- log and audit trail (tools/logs/logs.h). VCOL_LOG, VCOL_LOG_DIR and VCOL_AUDIT work without these calls */

let ending = false;
const atExit = () => {                                                                // what is left is written before the program ends
  if (ending) return;
  ending = true;
  process.on('exit', () => { try { native.log(LogCall.End); } catch (e) { process.stderr.write(`vcol: ${e.message}\n`); } });
};
const json = (o) => (o === undefined ? undefined : JSON.stringify(o, (k, v) => (typeof v === 'bigint' ? whole(v) : v)));
const options = (o = {}) => Object.fromEntries(Object.entries(o).filter(([, v]) => v !== undefined).map(([k, v]) => [k.replace(/[A-Z]/g, (c) => '_' + c.toLowerCase()), v]));
const logCall = (what, o) => native.logAsync(what, json(o));
const log = {
  async start({ limits, ...o } = {}) { atExit(); await logCall(LogCall.Start, { ...options(o), ...(limits && { limits: options(limits) }) }); },
  async stop() { await logCall(LogCall.Stop); },
  async flush(timeoutMs = 5000) { await logCall(LogCall.Flush, { timeout_ms: timeoutMs }); },
  /** Sets levels, "info,wal=trace", if there are any -> the level of every subsystem. */
  async levels(levels) { return parsed(await logCall(LogCall.Levels, levels ? { levels } : undefined)); },
  async limits(o) { await logCall(LogCall.Limits, options(o)); },
  async addOutput(o) { await logCall(LogCall.Output, options(o)); },
  async removeOutput(name) { await logCall(LogCall.Remove, { name }); },
  async metrics() { return parsed(await logCall(LogCall.Metrics)); },
  async metricsText() { return logCall(LogCall.Metrics, { text: true }); },
  /** Gives every record of the library to f, and starts the log if needed. */
  to(f, levels) {
    if (typeof f !== 'function') throw new TypeError('a function is needed');
    atExit();
    native.logTo((batch) => { for (const r of JSON.parse(batch)) f(r); }, levels);
  },
};
const audit = {
  /** Every change, signature, encryption and export of this process goes to a file from now on, on the disk before the call returns. */
  async start(path, o) { atExit(); await logCall(LogCall.AuditStart, { path, ...options(o) }); },
  async stop() { await logCall(LogCall.AuditStop); },
  async event({ action, resource, actor, outcome = 'ok', meta }) { await logCall(LogCall.AuditEvent, { action, resource, actor, outcome, meta }); },
  async sign() { return parsed(await logCall(LogCall.AuditSign)); },
  async verify(path, keys) { return parsed(await logCall(LogCall.AuditVerify, { path, keys })); },
};

/* ---- the workers of the library: whole tasks in its own threads. Options and results: workers/workport.h */

const box = 2 + Math.floor(Math.random() * 2 ** 50);                                  // every thread of Node has a module of its own: its results come to it alone
const works = new Map();
let working = false;
const workNext = async () => {                                                        // one call waits for all tasks; it keeps the program alive until the last one is done
  if (working) return;
  working = true;
  try {
    while (works.size) {
      const r = parsed(await native.workAsync(WorkCall.Next, json({ next: box })));
      const w = works.get(r.task);
      if (!w) continue;
      works.delete(r.task);
      if (r.ok) w.resolve(r.result); else w.reject(new VcolError(r.error, r.code, r.name));
    }
  } catch (e) {
    for (const w of works.values()) w.reject(e);
    works.clear();
  } finally { working = false; }
};
/** Starts a task: await work('append', { path: 'sales.vcol', rows: [{ id: 7 }] }). The promise also has .task, its number, and .cancel(): true when it had not begun, and will not. */
function work(op, o) {
  const { task } = parsed(native.work(WorkCall.Start, json({ ...options(o), op, next: box })));
  const p = new Promise((resolve, reject) => { works.set(task, { resolve, reject }); });
  p.task = task;
  p.cancel = () => {
    try { return works.has(task) && parsed(native.work(WorkCall.Cancel, json({ task }))).cancelled; }
    catch { return false; }                                                           // its result is on the way
  };
  workNext();
  return p;
}
/** What a frontend like a spreadsheet asks for: formulas, filters, sorting, groups, pivots, lookups and the data of charts, over a table of any size. The file is only read. { do: 'catalog' } names
 * all functions, steps, conditions and charts, and needs no path. Commands and answers: utils/blocks/blocks.h */
const blocks = (command, path) => work('blocks', { command, ...(path !== undefined && { path }) });
/** What people say about the data of a file: descriptions of its tables, summaries, inputs, sheets and pages, beside it in NAME.dvcol. what: 'list' (check), 'get' (number), 'uses' (number),
 * 'save' (revision, objects), 'drop' (revision, numbers, anyway) or 'rename' (revision; number or table and column; to). See utils/dataset/dataset.h */
const dataset = (what, path, o) => work('dataset', { path, command: { ...o, do: what } });
/** What lies in the Config.vcol of a folder (path: it, or a file in it). what: 'list', 'check', 'out' (name, to), 'take' (name), 'drop' (name) or 'tidy'. See utils/config/config.h */
const config = (what, path, o) => work('config', { path, command: { ...o, do: what } });
/** Which file it is, whatever it is called. what: 'show' or 'new' (one of two copies made by hand becomes a file of its own). See utils/identity/identity.h */
const identity = (what, path) => work('identity', { command: { do: what, path } });
/** What was done with a file and how that went. what: 'on', 'off', 'state', 'list' (limit, level, from, to), 'flush' or 'discard'. See utils/filelog/filelog.h */
const filelog = (what, path, o) => work('filelog', { command: { ...o, do: what, path } });
/** What people say about an archive, versions or a file system. what: 'list' (of, check), 'get' (number), 'save' (revision, objects) or 'drop' (revision, numbers). See utils/notes/notes.h */
const descriptions = (what, path, o) => work('descriptions', { command: { ...o, do: what, path } });
/** NAME.pkg.vcol, data and all that belongs to them as one file. what: 'pack' (what, to, part, logs ..), 'list', 'check', 'unpack' (path, to) or 'join'. See utils/package/package.h */
const pack = (what, o) => work('package', { command: { ...o, do: what } });
/** A Vcol file that lies in another one. what: 'info', 'verify', 'open' (a name that everything that reads takes in this process) or 'close'; path, place ('files.data[7]'). See utils/nested/nested.h */
const nested = (what, o) => work('nested', { command: { ...o, do: what } });
/** When waiting changes are saved, for a file (path) or as the default. what: 'show', 'on', 'off', 'set' or 'reset'; o: path, after_ms, every_ms. See utils/autosave/autosave.h */
const autosave = (what, o) => work('autosave', { command: { ...o, do: what } });
/** Files that are no tables, to look at and to change: Markdown, bytes, texts, Word, PDF. what: 'open' (path, place, kind, change) gives view, a number for 'ask' (view, ask) and 'close' (view, drop);
 * also 'kind' and 'list'. See utils/viewing/viewing.h and the headers in utils/viewers */
const view = (what, o) => work('view', { command: { ...o, do: what } });
/** Files in a .vcol, opened in other programs of this computer and brought back. what: 'apps', 'open', 'list', 'state', 'take' or 'close'. See utils/viewers/linker.h */
const link = (what, o) => work('link', { command: { ...o, do: what } });
/** Documents, tables and slides through a LibreOffice that the user has installed and switched on. what: 'state', 'on', 'off', 'kinds', 'convert' (path, out), 'view' or 'close'. See utils/viewers/external/libreoffice/libreoffice.h */
const office = (what, o) => work('office', { command: { ...o, do: what } });
/** Films and sounds through an ffmpeg of the user. See utils/viewers/external/ffmpeg/ffmpeg.h */
const ffmpeg = (what, o) => work('ffmpeg', { command: { ...o, do: what } });
/** Patterns in texts, files, archives, file systems, tables and their versions. See utils/viewers/regex/regex.h */
const search = (what, o) => work('search', { command: { ...o, do: what } });
/** Seals of files: who wrote it, unchanged since, and hidden or encrypted if wanted. what: 'keygen' (key, pub), 'seal' (path, key; to, level, out), 'info', 'check', 'unseal' (path, key), 'open' (path, key): a name that everything that reads takes, 'close' (seal) or 'forget'. See porting/tools/connect/connect.h */
const seals = (what, o) => work('seal', { command: { ...o, do: what } });
/** The encrypted file of users: 'place', 'init', 'list', 'add', 'set', 'remove', 'check' (user, password), 'rekey', 'providers', 'provider', 'remove_provider', 'protect', 'unprotect' (path) and 'unlock' (path); all but place with key. See porting/tools/connect/connect.h */
const users = (what, o) => work('users', { command: { ...o, do: what } });
/** Live copies of a database file: 'init' (path, node), 'status', 'wait', 'promote', 'leave', 'serve' (path, socket) and 'follow' (path, node, socket) until 'stop' (replica), 'list'. See porting/tools/connect/connect.h */
const replica = (what, o) => work('replica', { command: { ...o, do: what } });
/** A folder of files as one table with its states: 'list', 'read', 'add', 'remove', 'compact', 'vacuum'; 'files' below folders such as day=2026-12-30, and 'name' for such a folder. See porting/tools/connect/connect.h */
const folder = (what, o) => work('folder', { command: { ...o, do: what } });
/** The file system in a .vcol file as a folder of this computer: 'open' (path, at), 'close' (mount or at), 'list'. See porting/tools/connect/connect.h */
const mount = (what, o) => work('mount', { command: { ...o, do: what } });
/** A lock that runs out by itself: 'take' (path, ms), 'renew', 'check', 'drop' (lease). See porting/tools/connect/connect.h */
const lease = (what, o) => work('lease', { command: { ...o, do: what } });
/** Values from task to task, first in, first out: 'new' (size), 'send' (channel, value, ms), 'receive' (channel, ms), 'close', 'free'. See porting/tools/connect/connect.h */
const channel = (what, o) => work('channel', { command: { ...o, do: what } });
/** Files by their age: path, rules [{files, days, then: 'remove', 'move' (to), 'compact' or 'tell'}]; only with apply something is changed. Files of a dataset or of a set are never touched. See porting/tools/connect/connect.h */
const tidy = (path, rules, o) => work('tidy', { command: { ...o, path, rules } });
/** Parts of one tree or graph of a table, without reading its whole column: 'tree', 'children', 'subtree', 'values', 'graph', 'near', 'touching'; path, column, row, node. See porting/tools/connect/connect.h */
const nodes = (what, o) => work('nodes', { command: { ...o, do: what } });
/** A file on another computer, read there in place: 'open' (address, key, server, path) gives a name that everything that reads takes, until 'close' (far). See porting/tools/connect/connect.h */
const far = (what, o) => work('net', { ...o, do: what });
/** A state machine in a cell, what its definition says; nothing is run: 'next' (path, column, row, state; event, value or waited_ms) or 'doubts'. See porting/tools/connect/parts.h */
const machine = (what, o) => work('machine', { command: { ...o, do: what } });
/** Trees and graphs of other programs: 'in' (from, path), 'out' (path, to), 'of' (edges, nodes, path): a graph from tables, 'tree' (parents, path). Nothing in such a file is run. See porting/tools/connect/parts.h */
const graphs = (what, o) => work('graphs', { command: { ...o, do: what } });
/** About a table or a file: 'schema', 'personal', 'compare' (with), 'check' (schema), 'advice', 'note', 'set_note', 'undo', 'split' (to, rows), 'domain', 'phone', 'yaml', 'keygen' (key, pub), 'crash' (to), 'crash_off'. See porting/tools/connect/parts.h */
const about = (what, o) => work('about', { command: { ...o, do: what } });
/** The add-ons that the user has: 'list', 'table', 'test', 'off', 'remove' (name) or 'run' (name, operation, path). Only the program vcol takes one in or switches it on. See porting/tools/connect/parts.h */
const files = (what, o) => work('files', { command: { ...o, do: what } });
const addon = (what, o) => work('addon', { command: { ...o, do: what } });
/** Workbooks of Excel. what: 'sheets' (from), 'import' (from, path; sheet, table, database, every, noNames) or 'export' (path, to; tables, columns, count, database, cut, replace) */
const excel = (what, o) => work('excel', { ...o, do: what });
/** The tables of one plain file. what: 'list', 'add' (table; rows or from), 'drop' (table), 'rename' (table, to), 'pack' (files; append, replace) or 'unpack' (to; tables, replace).
 * tableAddress(path, 'main', table) is the path under which one of them is read and written like a file. See db/tables.h */
const tables = (what, path, o) => work('tables', { ...o, do: what, path });
/** What was done to a file, kept beside it in NAME.vcol.hist; a file has none until it is switched on. what: 'on' (most), 'off', 'state' or 'list' (table, kind, who, from, to, skip, limit), the newest
 * first. See utils/history/history.h */
const history = (what, path, o) => work('history', { ...o, do: what, path });
/** Tables cut into many files, by rows, by columns or both. path: the lookup file of the set, NAME.ptn.lku. what: 'write' (table; rows or from; split, columnSets), 'append', 'update' (start),
 * 'delete' (ids, or start and count), 'read' (columns, ids or start and count), 'export' (to), 'where', 'pack' (files: all their tables into one file of the set), 'list', 'create', 'limits', 'clean' or 'rebuild'. See utils/partitions/sets.h */
const partitions = (what, path, o) => work('partitions', { ...o, do: what, path });
/** How many threads and tasks there are, and how many may run now: that follows what others leave free. */
work.state = () => parsed(native.work(WorkCall.State));
/** The most that is taken, whatever is free. */
work.limits = (o) => { native.work(WorkCall.Limits, json(options(o))); };
/** Until everything that was started is done -> how many tasks are left when the time is over. */
work.drain = async (ms = -1) => parsed(await native.workAsync(WorkCall.Drain, json({ ms }))).left;

/* ---- a whole folder as one file, read and changed while it stays packed. Options and results: porting/tools/archive/archive.h */

const archiveArgs = (what, o, data) => [json({ ...options(o), ...(o?.items && { items: o.items.map(options) }), do: what }), data];
const archiveJson = (b) => (b?.length ? JSON.parse(utf8.decode(b)) : null);
const archiveNow = (what, o, data) => archiveJson(native.archive(...archiveArgs(what, o, data)));
const archiveLater = async (what, o, data) => archiveJson(await native.archiveAsync(...archiveArgs(what, o, data)));
class Archive {
  constructor(key, handle) {
    if (key !== KEY) throw new TypeError('use Archive.open');
    this.handle = handle;
    this.turns = new Turns();
  }
  /** Packs the folder dir into a new file -> what was done; its notes name files that could not be read. */
  static pack(dir, path, o) { return archiveLater('pack', { ...o, from: dir, path }); }
  static packSync(dir, path, o) { return archiveNow('pack', { ...o, from: dir, path }); }
  /** As small as a new one, in its place or into the file `to`. Nobody may have it open. */
  static async repack(path, to, o) { await archiveLater('repack', { ...o, path, to }); }
  static repackSync(path, to, o) { archiveNow('repack', { ...o, path, to }); }
  static isArchive(path) { return archiveLater('is', { path }); }
  static isArchiveSync(path) { return archiveNow('is', { path }); }
  static async open(path, o) { return new Archive(KEY, (await archiveLater('open', { ...o, path })).handle); }
  static openSync(path, o) { return new Archive(KEY, archiveNow('open', { ...o, path }).handle); }
  /** All changes of f are one: all or nothing. An error in f takes them back. ErrorCode.Conflict: somebody changed the same files: begin again. */
  async change(f) {
    await this.begin();
    try { const r = await f(this); await this.commit(); return r; } catch (e) { await this.rollback().catch(() => {}); throw e; }
  }
  async [asyncDispose]() { if (this.handle) await this.close(); }
  [dispose]() { if (this.handle) this.closeSync(); }
}
/* name: [options from the arguments, what becomes of the bytes, the bytes to put] */
const nothing = () => ({}), whole64 = (b) => b ?? new Uint8Array(0);
for (const [name, [args, done = archiveJson, data = () => undefined]] of Object.entries({
  list: [(name = '', o) => ({ ...o, name })],
  stat: [(name) => ({ name })],
  find: [(pattern, o) => ({ ...o, pattern })],
  grep: [(text, o) => ({ ...o, text })],
  read: [(name, o) => ({ ...o, name }), whole64],
  put: [(name, bytes, o) => ({ ...o, name }), archiveJson, (name, bytes) => { if (bytes == null) throw bad('put needs bytes or a text'); return bytes; }],
  putFrom: [(name, from, o) => ({ ...o, name, from })],
  putAll: [(items, o) => ({ ...o, items })],
  remove: [(names) => ({ names })],
  move: [(from, to) => ({ from, to })],
  unpack: [(dir, o) => ({ ...o, to: dir })],
  info: [nothing], test: [nothing], clean: [nothing], refresh: [nothing], begin: [nothing], commit: [nothing], rollback: [nothing],
})) {
  const what = name.startsWith('put') ? 'put' : name;
  const call = (self, a) => {
    if (!self.handle) throw bad('the archive is closed');
    return archiveArgs(what, { ...args(...a), handle: self.handle }, data(...a));
  };
  Archive.prototype[name] = async function (...a) { const c = call(this, a); return done(await this.turns.next(() => native.archiveAsync(...c))); };
  Archive.prototype[name + 'Sync'] = function (...a) { return done(native.archive(...call(this, a))); };
}
/** Removed bytes leave the file now at the latest. */
Archive.prototype.close = async function () { const handle = this.handle; if (!handle) return; this.handle = 0; await this.turns.next(() => archiveLater('close', { handle })); };
Archive.prototype.closeSync = function () { const handle = this.handle; if (!handle) return; this.handle = 0; archiveNow('close', { handle }); };

/* ---- versions and branches beside a file; what may be done with a file. Options and results: porting/tools/version/version.h */

const verArgs = (what, path, o) => json({ ...options(o), do: what, path });
/** The versions of a table, a database file or a set of partition files, as branches: sales.ver.lku and the folder sales.versions stand beside sales.vcol. A version is its number or a name:
 *  "dev" (the newest of a branch), a label, "dev~2" (two before), "" (the newest of the open branch); Table.open("sales.vcol@dev") reads one like a file. They have nothing to do with the
 *  versions inside one file (Table.versions). Nothing stays open between calls. */
class Versions {
  constructor(path) { this.path = path; }
  static async init(path, o) { const v = new Versions(path); await v.do('init', o); return v; }
  static initSync(path, o) { const v = new Versions(path); v.doSync('init', o); return v; }
  static async exist(path) { return new Versions(path).do('is'); }
  static existSync(path) { return new Versions(path).doSync('is'); }
  /** Any call of tools/version/version.h by its name. */
  async do(what, o) { return parsed(await native.familyAsync(verArgs(what, this.path, o))); }
  doSync(what, o) { return parsed(native.family(verArgs(what, this.path, o))); }
}
/* name: options from the arguments, or [name of the call, options, what is taken from the answer] */
for (const [name, what] of Object.entries({
  find: ['find', (version = '') => ({ version }), (r) => r.version],
  tables: (version = '') => ({ version }),
  address: ['address', (version = '', table, database) => ({ version, table, database }), (r) => r.address],
  file: (version = '') => ({ version }),
  export: (to, version = '', o) => ({ ...o, to, version }),
  work: ['work', (branch) => ({ branch }), (r) => r.path],
  commit: (note, o) => ({ ...o, note }),
  discard: (o) => ({ ...o }),
  branch: (name_, from) => ({ name: name_, from }),
  rename: (name_, to) => ({ name: name_, to }),
  delete: (name_, o) => ({ ...o, name: name_ }),
  protect: (name_) => ({ name: name_ }), unprotect: (name_) => ({ name: name_ }), close: (name_) => ({ name: name_ }), reopen: (name_) => ({ name: name_ }), switch: (name_) => ({ name: name_ }),
  reset: (name_, from, o) => ({ ...o, name: name_, from }),
  label: (name_, version = '') => ({ name: name_, version }), unlabel: (name_) => ({ name: name_ }),
  keep: (version, on = true) => ({ version, on }),
  limits: (o) => ({ ...o }),
  status: (branch) => ({ branch }),
  log: (version = '', o) => ({ ...o, version }),
  show: (version = '') => ({ version }),
  branches: () => ({}), labels: () => ({}),
  diff: (from, to, o) => ({ ...o, from, to }),
  who: (table, column, row, o) => ({ ...o, table, column, row }),
  merge: (version, into, o) => ({ ...o, version, into }),
  rebase: (into, onto, o) => ({ ...o, into, onto }),
  pick: (version, into, o) => ({ ...o, version, into }), revert: (version, into, o) => ({ ...o, version, into }), squash: (version, into, o) => ({ ...o, version, into }),
  conflicts: (branch) => ({ branch }),
  resolve: ['resolve', (o) => ({ ...o }), (r) => r.left],
  finish: (branch) => ({ branch }), stop: (branch) => ({ branch }),
  stash: (note, branch) => ({ note, branch }), stashes: ['stashes', () => ({}), (r) => r.details ?? []], unstash: (name_, branch) => ({ name: name_, branch }), unstashDrop: ['unstash_drop', (name_) => ({ name: name_ })],
  clean: (o) => ({ ...o }), complete: (version) => ({ version }), verify: (version) => ({ version }), rebuild: () => ({}),
  purge: (where, o) => ({ ...o, where }),
})) {
  const [call, args, done = (r) => r] = Array.isArray(what) ? what : [name, what];
  Versions.prototype[name] = async function (...a) { return done(await this.do(call, args(...a))); };
  Versions.prototype[name + 'Sync'] = function (...a) { return done(this.doSync(call, args(...a))); };
}
/** What may be done with a file. These bits keep programs from mistakes, not people from the file. */
const permissions = async (path) => parsed(await native.permsAsync(verArgs('get', path)));
const permissionsSync = (path) => parsed(native.perms(verArgs('get', path)));
/** o: {to, allow, deny, versionsInside, dropVersions, now, unsign}, or a text: to. */
const setPermissions = async (path, o) => parsed(await native.permsAsync(verArgs('set', path, typeof o === 'string' ? { to: o } : o)));
const setPermissionsSync = (path, o) => parsed(native.perms(verArgs('set', path, typeof o === 'string' ? { to: o } : o)));

const version = () => native.version();
const capabilities = () => native.capabilities();
/** The name of a format in Column.formats, such as "png". */
const formatName = (id) => native.formatName(id);
/** The path under which Table.open and all functions on files find a table of a database file. */
const tableAddress = (path, database, table) => native.tableAddress(path, database, table);

/* ---- folders and files inside one file. Options and results: porting/tools/fs/fs.h */
const { FileSystem } = require('./fs.js')({ native, json, options, Turns, bad, dispose, asyncDispose });

module.exports = {
  FileSystem,
  VcolError, KeyError, Op, WriteMode, KeySync, ErrorCode, Capability,
  Table, Column, Scan, Value, Writer, Database, Archive, Versions, Keys, KeySession, Decimal, SqlDate, Json,
  write, writeSync, append, appendSync, appendColumns, appendColumnsSync, apply, applySync, upsert, upsertSync, updateRows, updateRowsSync, deleteRows, deleteRowsSync,
  dropColumns, dropColumnsSync, compact, compactSync, versions, versionsSync, dropVersions, dropVersionsSync, packVersions, packVersionsSync, changesPending, changesPendingSync,
  diff, diffSync, restore, restoreSync, scopes, scopesSync, fromCsv, fromCsvSync, fromJsonLines, fromJsonLinesSync,
  fecAdd, fecAddSync, fecVerify, fecVerifySync, fecRepair, fecRepairSync, keygen, keygenSync, sign, signSync, checkSignature, checkSignatureSync,
  signInside, signInsideSync, signRemove, signRemoveSync, seal, sealSync, unseal, unsealSync,
  importDump, importDumpSync, exportDump, exportDumpSync, backup, backupSync, isDatabase, isDatabaseSync,
  log, audit, work, blocks, dataset, config, identity, filelog, descriptions, pack, nested, autosave, view, link, office, ffmpeg, search, seals, users, replica, folder, mount, lease, channel, tidy, nodes, far, machine, graphs, about, files, addon, excel, tables, history, partitions, permissions, permissionsSync, setPermissions, setPermissionsSync, version, capabilities, formatName, tableAddress,
};
