import { computed, signal } from '@angular/core';
import { count } from '../data';
import { HexState, Viewed, taste } from './viewed';

export type HexMode = 'look' | 'chosen' | 'find' | 'change' | 'value' | 'save';
export const LETTERS: readonly (readonly [string, string])[] = [['ascii', 'ASCII'], ['iso-8859-1', 'ISO 8859-1'], ['windows-1252', 'Windows-1252'], ['ebcdic-037', 'EBCDIC 037'], ['ebcdic-1047', 'EBCDIC 1047']];
export const hex = (n: number, wide = 2): string => n.toString(16).toUpperCase().padStart(wide, '0');
export const address = (n: number): string => `0x${hex(n, 8)}`;
export const spaced = (h: string): string => (h.replace(/\s/g, '').toUpperCase().match(/../g) ?? []).join(' ');
/** "0x30", "30h" or "48". */
export function place(s: string): number | null {
  const t = s.trim().toLowerCase();
  const n = /^0x[0-9a-f]+$/.test(t) ? parseInt(t.slice(2), 16) : /^[0-9a-f]+h$/.test(t) ? parseInt(t, 16) : /^\d+$/.test(t) ? Number(t) : NaN;
  return Number.isSafeInteger(n) ? n : null;
}

export interface Num {
  readonly name: string;
  readonly type: string;
  readonly n: number;
  readonly le: string | null;
  readonly be: string | null;
  readonly le_hex?: string;
  readonly be_hex?: string;
  readonly le_to?: readonly [number | null, number | null] | null;
  readonly be_to?: readonly [number | null, number | null] | null;
  readonly le_note?: string;
  readonly be_note?: string;
  readonly value?: string | null;
  readonly hex?: string;
  readonly value_to?: readonly [number | null, number | null] | null;
}
export interface Inspected {
  readonly at: number;
  readonly numbers: readonly Num[];
  readonly times: readonly { readonly name: string; readonly type: string; readonly n: number; readonly le: string | null; readonly be: string | null }[];
  readonly bits: string;
  readonly byte: string | number;
  readonly characters: readonly { readonly as: string; readonly n: number; readonly text: string | null; readonly code: string | null }[];
}
/** One change that was made here; `was` and `now` as hexadecimal digits. */
export interface Made {
  readonly at: number;
  readonly was: string;
  readonly now: string;
  readonly insert: boolean;
}

export class HexModel {
  readonly mode = signal<HexMode>('look');
  readonly per = signal<8 | 16 | 32>(taste().per);
  readonly letters = signal(taste().letters);
  readonly at = signal(0);
  /** Where a selection began; the cursor is its other end. */
  readonly from = signal<number | null>(null);
  readonly chosen = computed<readonly [number, number]>(() => {
    const f = this.from() ?? this.at();
    return f <= this.at() ? [f, this.at()] : [this.at(), f];
  });
  /** The place that is read: the beginning of what is chosen. */
  readonly at0 = computed(() => this.chosen()[0]);
  readonly length = computed(() => this.chosen()[1] - this.chosen()[0] + 1);
  /** The large end first. */
  readonly big = signal(true);
  /** The number that was clicked in the table. */
  readonly type = signal('u32');
  readonly seen = signal<Inspected | null>(null);
  readonly insert = signal(false);
  readonly made = signal<readonly Made[]>([]);
  readonly undone = signal<readonly Made[]>([]);
  readonly found = signal<readonly number[]>([]);
  readonly foundNow = signal(0);
  readonly foundWide = signal(1);
  readonly sums = signal<{ readonly at: number; readonly n: number; readonly done: number; readonly ready: boolean; readonly crc32: string; readonly adler32: string; readonly sha256: string } | null>(null);
  /** Counts up when the bytes are others than before. */
  readonly turn = signal(0);
  firstSize = -1;
  private readonly before: number[] = [];

  /** The number at the cursor that is chosen, in the order that is chosen. */
  readonly number = computed(() => {
    const n = this.seen()?.numbers.find((x) => x.type === this.type());
    if (!n) return null;
    const own = n.value !== undefined;
    return { type: n.type, n: n.n, own, value: own ? (n.value ?? null) : this.big() ? n.be : n.le, hex: own ? n.hex : this.big() ? n.be_hex : n.le_hex, to: own ? n.value_to : this.big() ? n.be_to : n.le_to };
  });

  go(at: number, wide = 1, keep = true): void {
    if (keep) this.before.push(this.at());
    this.at.set(Math.max(0, at) + wide - 1);
    this.from.set(wide > 1 ? Math.max(0, at) : null);
  }
  back(): void {
    const b = this.before.pop();
    if (b !== undefined) this.go(b, 1, false);
  }

  /** Changes bytes, and keeps what was there for the list and for "before saving". */
  async change(v: Viewed, at: number, now: string, n: number, insert: boolean): Promise<void> {
    const was = n ? (await v.hex.ask<{ hex: string }>({ do: 'rows', at, length: n })).hex.replace(/\s/g, '').toUpperCase().slice(0, 2 * n) : '';
    await v.hex.do<HexState>({ do: 'change', changes: [{ at, n, hex: now }], insert });
    this.made.update((m) => [...m, { at, was, now: now.toUpperCase(), insert: insert && was.length !== now.length }]);
    this.undone.set([]);
    this.turn.update((t) => t + 1);
  }
  async undo(v: Viewed, back = true): Promise<void> {
    const r = await v.hex.do<HexState & { at?: number; n?: number }>({ do: back ? 'undo' : 'redo' });
    const [out, into] = back ? [this.made, this.undone] : [this.undone, this.made];
    const last = out().at(-1);
    if (last) {
      out.update((m) => m.slice(0, -1));
      into.update((m) => [...m, last]);
    }
    this.turn.update((t) => t + 1);
    if (r.at !== undefined) this.go(r.at, Math.max(1, r.n ?? 1), false);
  }
  /** Bytes that are others than in the file, each once, with what stood there first. */
  readonly different = computed(() => {
    const by = new Map<number, { at: number; was: string; now: string }>();
    if (this.made().some((m) => m.insert)) return this.made().map((m) => ({ at: m.at, was: m.was, now: m.now }));
    for (const m of this.made())
      for (let k = 0; 2 * k < m.now.length; k++) {
        const at = m.at + k;
        by.set(at, { at, was: by.get(at)?.was ?? m.was.slice(2 * k, 2 * k + 2), now: m.now.slice(2 * k, 2 * k + 2) });
      }
    return [...by.values()].filter((x) => x.was !== x.now).sort((a, b) => a.at - b.at);
  });
  readonly said = computed(() => {
    const n = this.different().length;
    return n === 1 ? '1 byte' : `${count(n)} bytes`;
  });

  private static readonly all = new WeakMap<Viewed, HexModel>();
  static of(v: Viewed): HexModel {
    let m = HexModel.all.get(v);
    if (!m) HexModel.all.set(v, (m = new HexModel()));
    return m;
  }
}
