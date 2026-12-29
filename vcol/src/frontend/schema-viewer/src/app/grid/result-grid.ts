import { Component, ElementRef, effect, inject, input, signal, untracked } from '@angular/core';
import { Shown, show, whole } from '../data/format';
import type { Effect } from '../data/effects';
import type { GridColumn, Kind } from '../data/schema';
import type { JsonValue } from '../state/runner';
import { Cell, T, ValueType } from '../wire/messages';
import { GridView } from './grid-view';

/** What a result grid needs; a `RowSource` has it. */
export interface Rows {
  columns(): readonly GridColumn[];
  total(): number | null;
  drawn(): number;
  busy(): boolean;
  cell(row: number, column: number): Cell | undefined;
  typeAt(row: number, column: number): ValueType;
  want(first: number, count: number): void;
  /** What stood there before, when that is known and different. */
  was?(row: number, column: number): string | undefined;
}

/** Rows that would be changed, each with what would happen to it. */
export class TriedRows implements Rows {
  private readonly names: readonly GridColumn[];

  constructor(private readonly effect: Effect) {
    // both values of a cell shall be seen at once
    const first: GridColumn = { name: 'What', kind: 'text', type: '', key: false, width: 120 };
    this.names = [first, ...effect.columns];
    this.names = [
      first,
      ...effect.columns.map((c, k) => {
        const longest = effect.rows.reduce((n, _, row) => Math.max(n, show(this.cell(row, k + 1) ?? null, this.typeAt(row, k + 1), c).text.length + (this.was(row, k + 1)?.length ?? -7) + 7), 0);
        return { ...c, width: Math.min(420, Math.max(44 + 8 * (c.name.length + c.type.length + (c.key ? 5 : 0)), 32 + 8.5 * longest)) };
      }),
    ];
  }
  columns(): readonly GridColumn[] {
    return this.names;
  }
  total(): number {
    return this.effect.rows.length;
  }
  drawn(): number {
    return 0;
  }
  busy(): boolean {
    return false;
  }
  cell(row: number, column: number): Cell | undefined {
    const r = this.effect.rows[row];
    return r && (column ? cellOf(r.now[column - 1]) : r.what === 'same' ? 'as before' : r.what);
  }
  typeAt(row: number, column: number): ValueType {
    return column ? typeOfJson(this.effect.rows[row]?.now[column - 1]) : T.TEXT;
  }
  want(): void {
    // all of them are here
  }
  was(row: number, column: number): string | undefined {
    const r = this.effect.rows[row];
    const c = this.names[column];
    if (!r?.was || !column || !c) return undefined;
    const old = r.was[column - 1];
    if (JSON.stringify(old) === JSON.stringify(r.now[column - 1])) return undefined;
    return show(cellOf(old) ?? null, typeOfJson(old), c).text;
  }
}

const cellOf = (v: JsonValue | undefined): Cell | undefined => (v === undefined ? undefined : v !== null && typeof v === 'object' ? JSON.stringify(v) : v);
const typeOfJson = (v: JsonValue | undefined): ValueType => (v === null || v === undefined ? T.NONE : typeof v === 'object' ? T.JSON : typeof v === 'boolean' ? T.BOOL : typeof v === 'number' ? T.FLOAT : T.TEXT);

/** The rows that a run has sent along with its answer. */
export class SentRows implements Rows {
  private readonly names: readonly GridColumn[];

  constructor(
    names: readonly string[],
    private readonly rows: readonly (readonly JsonValue[])[],
  ) {
    this.names = names.map((name, k) => ({ name, key: false, ...kindAt(rows, k) }));
  }
  columns(): readonly GridColumn[] {
    return this.names;
  }
  total(): number {
    return this.rows.length;
  }
  drawn(): number {
    return 0;
  }
  busy(): boolean {
    return false;
  }
  cell(row: number, column: number): Cell | undefined {
    return cellOf(this.rows[row]?.[column]);
  }
  typeAt(row: number, column: number): ValueType {
    return typeOfJson(this.rows[row]?.[column]);
  }
  want(): void {
    // all of them are here
  }
}

function kindAt(rows: readonly (readonly JsonValue[])[], k: number): { kind: Kind; type: string } {
  const v = rows.find((r) => r[k] !== null)?.[k];
  if (typeof v === 'number') return { kind: 'number', type: '' };
  if (typeof v === 'boolean') return { kind: 'bool', type: '' };
  return typeof v === 'object' ? { kind: 'json', type: '' } : { kind: 'text', type: '' };
}

/** So long a value that has just changed is marked. */
const FRESH = 3000;
let numbers = 0;

/** Rows to look at and to copy; nothing in them can be changed. */
@Component({
  selector: 'v-result-grid',
  template: '',
  host: { class: 'grid', 'aria-readonly': 'true', '[attr.aria-label]': 'label()', '[attr.aria-busy]': 'rows().busy()' },
})
export class ResultGrid {
  readonly rows = input.required<Rows>();
  readonly label = input('Result');
  /** Marks what is different from the answer before. */
  readonly live = input(false);
  readonly range = signal<readonly [number, number]>([0, 0], { equal: (a, b) => a[0] === b[0] && a[1] === b[1] });
  readonly said = signal('');
  private readonly chosen = signal<{ row: number; column: number } | null>(null);
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  private view: GridView | null = null;
  private seen = new Map<string, { text: string; was: string; until: number }>();
  private timer = 0;

  constructor() {
    effect((over) => {
      const r = this.rows();
      this.seen = new Map();
      const view = new GridView(
        this.host,
        {
          cell: (row, column) => {
            const c = r.columns()[column];
            const v = c && r.cell(row, column);
            if (!c || v === undefined) return undefined;
            const s = show(v, r.typeAt(row, column), c);
            const was = r.was?.(row, column);
            return was === undefined ? this.fresh(`${row} ${column}`, s) : { text: `${s.text}  was ${was}`, look: `${s.look} fresh` };
          },
          mark: () => null,
          begin: () => null,
          take: () => null,
          undo: () => undefined,
          action: () => null,
          typing: () => undefined,
          say: () => undefined,
          seen: (first, n) => {
            this.range.set([first, first + n]);
            r.want(first, n);
          },
          choose: (row, column) => this.chosen.set({ row, column }),
          open: () => undefined,
          copy: (row, column) => {
            const v = r.cell(row, column);
            if (v !== undefined) void navigator.clipboard.writeText(whole(v, r.typeAt(row, column))).catch(() => undefined);
          },
        },
        `result-${++numbers}`,
      );
      this.view = view;
      untracked(() => this.chosen.set(null));
      over(() => {
        clearTimeout(this.timer);
        view.end();
        this.view = null;
      });
    });
    effect(() => this.view?.setColumns(this.rows().columns()));
    effect(() => {
      const r = this.rows();
      r.drawn();
      this.view?.setRows(r.total() ?? 0);
      this.view?.soon();
      if (r.total() === null) untracked(() => r.want(0, 1));
    });
    effect(() => {
      this.rows();
      this.view?.setChosen(this.chosen());
    });
  }

  private fresh(key: string, s: Shown): Shown {
    if (!untracked(this.live)) {
      if (this.seen.size) this.seen.clear();
      return s;
    }
    const now = Date.now();
    const was = this.seen.get(key);
    if (!was || was.text !== s.text) {
      this.seen.set(key, { text: s.text, was: was?.text ?? '', until: was ? now + FRESH : 0 });
      if (was) {
        clearTimeout(this.timer);
        this.timer = window.setTimeout(() => this.view?.soon(), FRESH + 20);
      }
    }
    const at = this.seen.get(key)!;
    return at.until > now ? { text: `${s.text}  was ${at.was}`, look: `${s.look} fresh` } : s;
  }
}
