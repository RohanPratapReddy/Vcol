import { Component, computed, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { copyText, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import type { At } from '../behind';
import { Block, By, Dim, Got, Measure, ShowsOf, dimWord, measureLook, measureWord, unitOf } from '../model';
import { Look, Val, asNumber, numberText, place, shown } from '../values';
import type { PageDraft } from './page';

export interface CrossOf {
  readonly across: Got;
  readonly cells: Got;
  readonly down: Got;
  readonly all?: Got;
}
interface Line {
  readonly key: string;
  readonly names: readonly Val[];
  readonly deep: number;
  readonly more: boolean;
}
const keyOf = (v: readonly Val[]): string => JSON.stringify(v);
const byOf = (d: string | Dim): By => d as By;

/** Rows by columns. Every total is worked out from the rows, never from the cells that are shown. */
@Component({
  selector: 'd-cross',
  template: `
    @let look = b().cross ?? {};
    @if (levels.error()) {
      <div class="note">The totals of the groups cannot be worked out.</div>
    }
    <div [style]="'overflow: auto; max-height: 560px'">
      <table class="plain cross">
        <thead>
          <tr>
            <th [attr.rowspan]="values().length > 1 && heads().length ? 2 : 1">{{ corner() }}</th>
            @for (h of heads(); track h.key; let k = $index) {
              <th [attr.colspan]="values().length" [style]="'text-align: right'"><button type="button" (click)="sort(k)" (contextmenu)="headMenu($event, k)">{{ h.word }}{{ sorted()?.col === k ? (sorted()!.up ? ' ↑' : ' ↓') : '' }}</button></th>
            }
            @if (right()) {
              <th [attr.colspan]="values().length" [style]="'text-align: right'"><button type="button" (click)="sort(-1)">all</button></th>
            }
            @if (look.share) {
              <th [style]="'text-align: right'">share</th>
            }
          </tr>
          @if (values().length > 1 && heads().length) {
            <tr>
              @for (h of heads(); track h.key) {
                @for (m of values(); track $index) {
                  <th [style]="'text-align: right'">{{ word(m) }}</th>
                }
              }
              @if (right()) {
                @for (m of values(); track $index) {
                  <th [style]="'text-align: right'">{{ word(m) }}</th>
                }
              }
              @if (look.share) {
                <th></th>
              }
            </tr>
          }
        </thead>
        <tbody>
          @for (l of lines(); track l.key) {
            <tr [class.strong]="l.more">
              <td [style.padding-left.px]="10 + l.deep * 20">
                @if (l.more) {
                  <button type="button" [attr.aria-expanded]="open().has(l.key)" (click)="turn(l.key)" (keydown.arrowright)="set(l.key, true)" (keydown.arrowleft)="set(l.key, false)">{{ open().has(l.key) ? '▾' : '▸' }} {{ name(l) }}</button>
                } @else {
                  {{ name(l) }}
                }
              </td>
              @for (h of heads(); track h.key; let x = $index) {
                @for (m of values(); track $index; let k = $index) {
                  <td class="num" tabindex="-1" [style]="'text-align: right'" [style.background]="ground(l, h.key, k)" (click)="rows(l, x, k)" (contextmenu)="menu($event, l, x, k)">{{ show(l, h.key, k) }}</td>
                }
              }
              @if (right()) {
                @for (m of values(); track $index; let k = $index) {
                  <td class="num" [style]="'text-align: right'" (click)="rows(l, -1, k)">{{ show(l, '', k) }}</td>
                }
              }
              @if (look.share) {
                <td class="num" [style]="'text-align: right'">{{ percent(cell(l, '', 0) / cell(null, '', 0)) }}</td>
              }
            </tr>
          }
          @if (below()) {
            <tr class="strong">
              <td>all</td>
              @for (h of heads(); track h.key) {
                @for (m of values(); track $index; let k = $index) {
                  <td class="num" [style]="'text-align: right'">{{ show(null, h.key, k) }}</td>
                }
              }
              @if (right()) {
                @for (m of values(); track $index; let k = $index) {
                  <td class="num" [style]="'text-align: right'">{{ show(null, '', k) }}</td>
                }
              }
              @if (look.share) {
                <td class="num" [style]="'text-align: right'">{{ percent(1) }}</td>
              }
            </tr>
          }
        </tbody>
      </table>
    </div>
    @if (of().down.more) {
      <p class="small">The first {{ of().down.rows.length }} lines are shown.</p>
    }
  `,
})
export class CrossView {
  readonly v = input.required<PageDraft>();
  readonly b = input.required<Block>();
  readonly of = input.required<CrossOf>();
  private readonly shell = inject(Shell);
  protected readonly sorted = signal<{ readonly col: number; readonly up: boolean } | null>(null);
  private readonly down = computed(() => this.b().down ?? []);
  private readonly across = computed(() => this.b().across ?? []);
  protected readonly values = computed(() => this.b().values ?? []);
  protected readonly right = computed(() => this.across().length > 0 && this.b().cross?.right !== false);
  protected readonly below = computed(() => this.b().cross?.below !== false && !!this.of().all);
  protected readonly corner = computed(() => this.down().map(dimWord).join(', '));
  protected word(m: Measure): string {
    return measureWord(this.v().d, m);
  }
  protected readonly heads = computed(() => (this.across().length ? this.of().across.rows.map((r) => ({ key: keyOf(r.slice(0, this.across().length)), values: r.slice(0, this.across().length), word: r.slice(0, this.across().length).map((x, k) => place(x, unitOf(byOf(this.across()[k]!)))).join(', ') })) : this.values().length ? [{ key: '[]', values: [] as readonly Val[], word: '' }] : []));
  /** The lines of the groups above the last level: the same question with fewer columns, because a ratio cannot be added up. */
  protected readonly levels = resource({
    params: () => (this.down().length > 1 ? { b: this.b(), of: this.of() } : undefined),
    loader: ({ params: p, abortSignal }) => Promise.all(p.b.down!.slice(0, -1).map((_, k) => this.v().run<CrossOf>({ ...p.b, down: p.b.down!.slice(0, k + 1) }, { stop: abortSignal, count: 5000 }).then((r) => r.answer))),
  });
  /** All numbers, by line and column; '' stands for all. */
  private readonly map = computed(() => {
    const m = new Map<string, readonly Val[]>();
    const [na] = [this.across().length];
    const add = (o: CrossOf, nd: number): void => {
      for (const r of o.cells.rows) m.set(`${keyOf(r.slice(0, nd))}|${keyOf(r.slice(nd, nd + na))}`, r.slice(nd + na));
      for (const r of o.down.rows) m.set(`${keyOf(r.slice(0, nd))}|`, r.slice(nd));
      for (const r of o.across.rows) m.set(`|${keyOf(r.slice(0, na))}`, r.slice(na));
      if (o.all?.rows[0]) m.set('|', o.all.rows[0]);
    };
    add(this.of(), this.down().length);
    (this.levels.value() ?? []).forEach((o, k) => add(o, k + 1));
    return m;
  });
  private value(line: string, col: string, k: number): number {
    return asNumber(this.map().get(`${line}|${col}`)?.[k]);
  }
  protected cell(l: Line | null, col: string, k: number): number {
    return this.value(l?.key ?? '', col, k);
  }
  private readonly tree = computed<readonly Line[]>(() => {
    const n = this.down().length;
    const seen = new Map<string, Line>();
    for (const r of this.of().down.rows) for (let k = 1; k <= n; k++) {
      const names = r.slice(0, k);
      const key = keyOf(names);
      if (!seen.has(key)) seen.set(key, { key, names, deep: k - 1, more: k < n });
    }
    const s = this.sorted();
    if (!s) return [...seen.values()];
    const col = s.col < 0 ? '' : (this.heads()[s.col]?.key ?? '');
    const out: Line[] = [];
    const go = (above: string, deep: number): void => {
      const l = [...seen.values()].filter((x) => x.deep === deep && (deep === 0 || keyOf(x.names.slice(0, -1)) === above));
      l.sort((p, q) => (s.up ? 1 : -1) * ((this.value(p.key, col, 0) || 0) - (this.value(q.key, col, 0) || 0)));
      for (const x of l) (out.push(x), x.more && go(x.key, deep + 1));
    };
    go('', 0);
    return out;
  });
  protected readonly open = linkedSignal<ReadonlySet<string>>(() => (this.b().cross?.closed ? new Set() : new Set(this.of().down.rows.flatMap((r) => this.down().slice(1).map((_, k) => keyOf(r.slice(0, k + 1)))))));
  protected readonly lines = computed(() => this.tree().filter((l) => Array.from({ length: l.deep }, (_, k) => keyOf(l.names.slice(0, k + 1))).every((k) => this.open().has(k))));
  protected turn(key: string): void {
    this.set(key, !this.open().has(key));
  }
  protected set(key: string, on: boolean): void {
    this.open.update((s) => {
      const n = new Set(s);
      if (on) n.add(key);
      else n.delete(key);
      return n;
    });
  }
  protected name(l: Line): string {
    return place(l.names.at(-1) ?? null, unitOf(byOf(this.down()[l.deep]!)));
  }
  protected sort(col: number): void {
    const s = this.sorted();
    this.sorted.set(s?.col !== col ? { col, up: false } : !s.up ? { col, up: true } : null);
  }
  protected readonly percent = (n: number): string => numberText(n, { percent: true, places: 1 });
  private lookOf(k: number): Look {
    return measureLook(this.v().d, this.b().table ?? '', this.values()[k]);
  }
  /** The number, or what the value was told to show in its place. */
  protected show(l: Line | null, col: string, k: number): string {
    const n = this.cell(l, col, k);
    const look = { ...this.lookOf(k), unit: undefined } as Look;
    const c = this.b().cross;
    const as: ShowsOf['as'] = c?.shows?.[k]?.as ?? (c?.shown === 'row' ? 'row' : c?.shown === 'all' ? 'all' : 'value');
    if (Number.isNaN(n)) return '';
    if (as === 'value') return shown(n, 'number', look);
    if (as === 'all') return this.percent(n / this.cell(null, '', k));
    if (as === 'row') return this.percent(n / this.cell(l, '', k));
    if (as === 'column') return this.percent(n / this.cell(null, col, k));
    if (as === 'level') return this.percent(n / this.value(l && l.deep ? keyOf(l.names.slice(0, -1)) : '', col, k));
    // the rest compares lines beside each other; a total has none
    if (!l) return as === 'running' ? shown(n, 'number', look) : '';
    const beside = this.tree().filter((x) => x.deep === l.deep && keyOf(x.names.slice(0, -1)) === keyOf(l.names.slice(0, -1)));
    const at = beside.indexOf(l);
    const v = beside.map((x) => this.cell(x, col, k));
    if (as === 'running') return shown(v.slice(0, at + 1).reduce((p, q) => p + (q || 0), 0), 'number', look);
    if (as === 'moving') return shown(v.slice(Math.max(0, at - 2), at + 1).reduce((p, q) => p + (q || 0), 0) / Math.min(3, at + 1), 'number', look);
    if (as === 'place') return String(1 + v.filter((x) => x > n).length);
    const against = c?.shows?.[k]?.against ?? 'before';
    const unit = unitOf(byOf(this.down()[l.deep]!));
    const old = against === 'first' ? v[0]! : (v[at - (against === 'year' ? ({ month: 12, quarter: 4, week: 52 }[unit ?? ''] ?? 1) : 1)] ?? NaN);
    if (Number.isNaN(old) || (against === 'first' && at === 0)) return '';
    const by = as === 'change' ? n / old - 1 : n - old;
    return Number.isFinite(by) ? `${by > 0 ? '+ ' : by < 0 ? '- ' : ''}${as === 'change' ? this.percent(Math.abs(by)) : shown(Math.abs(by), 'number', look)}` : '';
  }
  private readonly span = computed(() => this.values().map((_, k) => {
    const all = this.lines().filter((l) => !l.more).flatMap((l) => this.heads().map((h) => this.cell(l, h.key, k))).filter((n) => !Number.isNaN(n));
    return [Math.min(...all), Math.max(...all)] as const;
  }));
  protected ground(l: Line, col: string, k: number): string | null {
    const c = this.b().cross?.colours;
    const n = this.cell(l, col, k);
    if (!c || c === 'none' || l.more || Number.isNaN(n)) return null;
    const [lo, hi] = this.span()[k]!;
    if (c === 'scale') return `color-mix(in oklab, var(--s1) ${Math.round(6 + 40 * (hi > lo ? (n - lo) / (hi - lo) : 0.5))}%, var(--surf))`;
    const w = Math.round((100 * Math.max(0, n)) / (hi || 1));
    return `linear-gradient(to right, color-mix(in oklab, var(--s1) 26%, var(--surf)) ${w}%, transparent ${w}%)`;
  }
  private at(l: Line, x: number): readonly At[] {
    return [...l.names.map((value, k) => ({ by: this.down()[k]! as By, value })), ...(x < 0 ? [] : this.heads()[x]!.values.map((value, k) => ({ by: this.across()[k]! as By, value })))];
  }
  protected rows(l: Line, x: number, k: number): void {
    if (!this.v().u.makes()) this.v().show(this.b(), this.at(l, x), this.show(l, x < 0 ? '' : this.heads()[x]!.key, k));
  }
  protected menu(e: MouseEvent, l: Line, x: number, k: number): void {
    const v = this.v();
    const text = this.show(l, this.heads()[x]!.key, k);
    const first = byOf(this.down()[0]!);
    this.shell.menu(e, [
      { label: 'Show the rows', icon: 'rowsv', run: () => v.show(this.b(), this.at(l, x), text) },
      { label: 'Where from?', icon: 'query', run: () => v.whereFrom(this.b(), this.at(l, x), text) },
      ...(l.more ? [{ label: 'Open or close it', note: 'Enter', icon: 'unfold' as const, line: true, run: () => this.turn(l.key) }] : [{ label: `Go into ${place(l.names[0]!, unitOf(first))}`, icon: 'unfold' as const, line: true, run: () => v.goInto(this.b(), first, l.names[0]!) }]),
      { label: `Sort by ${this.heads()[x]!.word || this.word(this.values()[k]!)}`, icon: 'sort', run: () => this.sort(x) },
      { label: 'Draw this as a chart', icon: 'chart', line: true, run: () => this.draw() },
      { label: 'Copy with names', note: 'Ctrl C', icon: 'copy', run: () => this.copy() },
      { label: 'Save as a sheet', icon: 'rowsv', run: () => void v.u.sheetFrom(this.b().table!, undefined, [...(this.b().steps ?? []), { do: 'pivot', rows: this.down(), columns: this.across(), values: this.values() }], v.titleOf(this.b())) },
    ]);
  }
  protected headMenu(e: MouseEvent, k: number): void {
    this.shell.menu(e, [{ label: 'Sort by this column, largest first', icon: 'sort', run: () => this.sorted.set({ col: k, up: false }) }, { label: 'Smallest first', run: () => this.sorted.set({ col: k, up: true }) }, { label: 'In the first order', icon: 'undo', run: () => this.sorted.set(null) }]);
  }
  private draw(): void {
    const b = this.b();
    void this.v().u.toPage({ kind: 'chart', width: 12, table: b.table!, ...(b.steps ? { steps: b.steps } : {}), chart: { kind: 'column', x: byOf(this.down()[0]!), y: this.values()[0]!, ...(this.across()[0] ? { series: byOf(this.across()[0]!) } : {}) } });
  }
  private copy(): void {
    const head = [this.corner(), ...this.heads().flatMap((h) => this.values().map((m) => `${h.word} ${this.values().length > 1 ? this.word(m) : ''}`.trim())), ...(this.right() ? this.values().map((m) => `all ${this.values().length > 1 ? this.word(m) : ''}`.trim()) : [])];
    const num = (n: number): string => (Number.isNaN(n) ? '' : String(n));
    const body = this.lines().map((l) => [l.names.map((x) => place(x)).join(', '), ...this.heads().flatMap((h) => this.values().map((_, k) => num(this.cell(l, h.key, k)))), ...(this.right() ? this.values().map((_, k) => num(this.cell(l, '', k))) : [])]);
    void copyText([head, ...body].map((r) => r.join('\t')).join('\n')).then(() => this.shell.say(`${plural(body.length, 'line')} copied`));
  }
}
