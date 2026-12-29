/**
 * The bytes of Protocol Buffers, written and read by hand: no generated code, no copies of what is read.
 * Whole numbers stay numbers as long as they are exact, and become BigInt only beyond 2^53.
 */

const encoder = new TextEncoder();
const decoder = new TextDecoder('utf-8', { fatal: false, ignoreBOM: true });
const HIGH = 0x1_0000_0000;

export class PbWriter {
  private buf = new Uint8Array(128);
  private n = 0;

  private room(more: number): void {
    if (this.n + more <= this.buf.length) return;
    const next = new Uint8Array(Math.max(this.buf.length * 2, this.n + more));
    next.set(this.buf.subarray(0, this.n));
    this.buf = next;
  }

  private varint(v: number | bigint): void {
    this.room(10);
    if (typeof v === 'bigint') {
      if (v > 0x1f_ffff_ffff_ffffn) {
        while (v > 127n) {
          this.buf[this.n++] = Number(v & 127n) | 128;
          v >>= 7n;
        }
      }
      v = Number(v);
    }
    while (v > 127) {
      this.buf[this.n++] = (v % 128) | 128;
      v = Math.floor(v / 128);
    }
    this.buf[this.n++] = v;
  }

  uint(field: number, v: number | bigint): this {
    this.varint(field << 3);
    this.varint(v);
    return this;
  }

  bool(field: number, v: boolean): this {
    return this.uint(field, v ? 1 : 0);
  }

  sint(field: number, v: bigint): this {
    return this.uint(field, BigInt.asUintN(64, (v << 1n) ^ (v >> 63n)));
  }

  double(field: number, v: number): this {
    this.varint((field << 3) | 1);
    this.room(8);
    new DataView(this.buf.buffer).setFloat64(this.n, v, true);
    this.n += 8;
    return this;
  }

  bytes(field: number, v: Uint8Array): this {
    this.varint((field << 3) | 2);
    this.varint(v.length);
    this.room(v.length);
    this.buf.set(v, this.n);
    this.n += v.length;
    return this;
  }

  text(field: number, v: string): this {
    return this.bytes(field, encoder.encode(v));
  }

  message(field: number, v: PbWriter): this {
    return this.bytes(field, v.done());
  }

  done(): Uint8Array<ArrayBuffer> {
    return this.buf.subarray(0, this.n);
  }
}

/** Steps through the fields of one message. After `next()`: `field`, `wire`, and the value through one of the getters. */
export class PbReader {
  field = 0;
  wire = 0;
  private p: number;
  private lo = 0;
  private hi = 0;
  private from = 0;
  private to = 0;
  private readonly view: DataView;

  constructor(
    private readonly b: Uint8Array,
    start = 0,
    private readonly end = b.length,
  ) {
    this.p = start;
    this.view = new DataView(b.buffer, b.byteOffset, b.byteLength);
  }

  get more(): boolean {
    return this.p < this.end;
  }

  next(): boolean {
    if (this.p >= this.end) return false;
    this.varint();
    this.field = this.lo >>> 3;
    this.wire = this.lo & 7;
    switch (this.wire) {
      case 0:
        this.varint();
        break;
      case 1:
        this.from = this.skip(8);
        break;
      case 2: {
        this.varint();
        if (this.hi) throw new RangeError('a broken message');
        this.from = this.skip(this.lo);
        this.to = this.p;
        break;
      }
      case 5:
        this.skip(4);
        break;
      default:
        throw new RangeError('a broken message');
    }
    return true;
  }

  private skip(n: number): number {
    const at = this.p;
    if (n > this.end - at) throw new RangeError('a broken message');
    this.p = at + n;
    return at;
  }

  private varint(): void {
    const b = this.b;
    let lo = 0;
    let hi = 0;
    for (let shift = 0; shift < 70; shift += 7) {
      if (this.p >= this.end) break;
      const x = b[this.p++]!;
      if (shift < 28) lo |= (x & 127) << shift;
      else if (shift === 28) {
        lo |= (x & 15) << 28;
        hi = (x & 127) >> 4;
      } else if (shift < 63) hi |= (x & 127) << (shift - 32);
      else hi |= (x & 1) << 31;
      if (x < 128) {
        this.lo = lo >>> 0;
        this.hi = hi >>> 0;
        return;
      }
    }
    throw new RangeError('a broken message');
  }

  /** The next number of a packed list. */
  packed(): this {
    this.varint();
    return this;
  }

  get number(): number {
    return this.hi * HIGH + this.lo;
  }

  get bool(): boolean {
    return (this.lo | this.hi) !== 0;
  }

  get signed(): number | bigint {
    const lo = ((this.lo >>> 1) | (this.hi << 31)) >>> 0;
    const hi = this.hi >>> 1;
    const negative = this.lo & 1;
    if (hi < 0x1f_ffff) {
      const v = hi * HIGH + lo;
      return negative ? -v - 1 : v;
    }
    const v = (BigInt(hi) << 32n) | BigInt(lo);
    return negative ? ~v : v;
  }

  get double(): number {
    return this.view.getFloat64(this.from, true);
  }

  get bytes(): Uint8Array {
    return this.b.subarray(this.from, this.to);
  }

  get text(): string {
    const n = this.to - this.from;
    if (n > 32) return decoder.decode(this.bytes);
    // short plain texts are most of what a table holds: without the decoder they are several times faster
    let s = '';
    for (let k = this.from; k < this.to; k++) {
      const x = this.b[k]!;
      if (x > 127) return decoder.decode(this.bytes);
      s += String.fromCharCode(x);
    }
    return s;
  }

  get message(): PbReader {
    return new PbReader(this.b, this.from, this.to);
  }

  /** All numbers of a packed list of doubles. */
  doubles(to: number[]): void {
    for (let k = this.from; k + 8 <= this.to; k += 8) to.push(this.view.getFloat64(k, true));
  }
}
