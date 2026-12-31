import { Component, computed, input, resource, signal } from '@angular/core';
import { count, plural } from '../../../packages/common/data';
import { ask, askText } from '../../../packages/common/ui/ask';
import { Icon } from '../../../packages/common/ui/icon';
import { At, reaches, rowsBehind, spanOf } from '../behind';
import { Draft } from '../draft';
import { Grid } from '../grid';
import { Block, By, ChartOf, ChoiceOf, Dataset, Far, Obj, PageOf, Ran, Step, columnOfBy, dimWord, measureWord, periodWord, unitOf } from '../model';
import { Rows } from '../rows';
import type { DatasetUse } from '../spreadsheet';
import { Val, place, shown } from '../values';
import { AddBlock } from './add-block';
import { BlockView } from './block';
import { ChartView } from './chart-view';
import { NewBlock } from './new-block';
import { Conflict } from './conflict';
import { Paper } from './paper';

/** Something that was clicked in one block, and that the others follow. */
export interface MarkOf {
  readonly block: number;
  readonly column: Far;
  readonly unit?: string;
  readonly value: Val;
}
export type BlockNew = Omit<Block, 'id'>;
const NEEDS: Readonly<Record<string, string>> = { number: 'Number', chart: 'Chart', sheet: 'Table', cross: 'Pivot table', input: 'Input', calculation: 'Calculation', whatif: 'What if', text: 'Text', picture: 'Picture', line: 'Line' };

/** A page that is open: its blocks, and what this reader has chosen. */
export class PageDraft extends Draft<PageOf> {
  readonly number = signal(0);
  readonly chosen = signal<Readonly<Record<string, Val>>>({});
  readonly marks = signal<readonly MarkOf[]>([]);
  /** Ways that were gone further in, with the choices of before. */
  readonly into = signal<readonly { readonly word: string; readonly chosen: Readonly<Record<string, Val>>; readonly blocks: ReadonlyMap<number, string> }[]>([]);
  readonly selected = signal(0);
  readonly adding = signal(false);
  /** A block in the editor; id 0: a new one. */
  readonly edits = signal<Block | null>(null);
  readonly moving = signal(false);
  readonly large = signal(0);
  readonly paper = signal(false);
  /** Values that get a colour for good when the page is saved. */
  private readonly fresh: (readonly [Far, readonly Val[]])[] = [];
  colour(far: Far, values: readonly Val[]): void {
    this.fresh.push([far, values]);
  }
  readonly behind = signal<{ readonly title: string; readonly table: string; readonly steps: readonly Step[]; readonly sum: string } | null>(null);
  readonly name: string;
  private base: string;
  constructor(
    readonly u: DatasetUse,
    readonly d: Dataset,
    o: Obj<'page'>,
  ) {
    super(o.text, !o.number);
    this.number.set(o.number);
    this.name = o.name;
    this.base = JSON.stringify(o.text);
    this.first();
  }
  readonly title = computed(() => this.text().title ?? this.name);
  readonly blocks = computed(() => this.text().rows.flat());
  readonly choices = computed(() => this.text().choices ?? []);
  readonly block = computed(() => this.blocks().find((b) => b.id === this.selected()) ?? null);
  /** The unit in which a chart is drawn now: going into March shows days. */
  unitFor(b: Block): string | undefined {
    return this.into().at(-1)?.blocks.get(b.id);
  }
  /** What the maker has set for the beginning. */
  first(): void {
    this.chosen.set(Object.fromEntries(this.choices().flatMap((c) => (c.start === undefined || c.start === null ? [] : [[c.id, c.start]]))));
    this.marks.set([]);
    this.into.set([]);
  }
  choose(id: number, v: Val): void {
    this.chosen.update((c) => {
      const { [id]: _, ...rest } = c;
      return v === null || (Array.isArray(v) && !v.length) ? rest : { ...rest, [id]: v };
    });
  }
  readonly limited = computed(() => this.choices().some((c) => JSON.stringify(this.chosen()[c.id] ?? null) !== JSON.stringify(c.start ?? null)) || this.marks().length > 0);
  wordOf(c: ChoiceOf): string {
    const v = this.chosen()[c.id];
    if (v === undefined) return 'all';
    if (Array.isArray(v)) return v.length > 3 ? `${v.length} chosen` : v.map((x) => place(x as Val)).join(', ');
    if (v && typeof v === 'object') {
      const p = v as { from?: Val; to?: Val };
      return c.kind === 'range' ? `${shown(p.from ?? null, 'number', this.d.look(...c.column))} to ${shown(p.to ?? null, 'number', this.d.look(...c.column))}` : periodWord(v);
    }
    return String(v);
  }
  titleOf(b: Block): string {
    if (b.title) return b.title;
    if (b.kind === 'number') return this.d.object('summary', b.summary ?? 0)?.text.title ?? 'Number';
    if (b.kind === 'sheet') return this.d.object('sheet', b.sheet ?? 0) ? this.d.title(this.d.object('sheet', b.sheet!)!) : 'Table';
    if (b.kind === 'input') return this.d.object('input', b.input ?? 0) ? this.d.title(this.d.object('input', b.input!)!) : 'Input';
    if (b.kind === 'chart' && b.chart) return chartTitle(this.d, b.chart);
    if (b.kind === 'cross') return `${(b.values ?? []).map((m) => measureWord(this.d, m)).join(' and ')} by ${[...(b.down ?? []), ...(b.across ?? [])].map(dimWord).join(' and ')}`;
    return NEEDS[b.kind] ?? b.kind;
  }
  /** What the engine is asked about a block. The page goes along as it stands here when it is not saved yet. */
  run<A>(b: Block, o: { readonly start?: number; readonly count?: number; readonly stop?: AbortSignal; readonly marks?: boolean } = {}): Promise<Ran<A>> {
    const unit = this.unitFor(b);
    let as = b;
    if (unit && b.chart?.x) as = { ...b, chart: { ...b.chart, x: { ...(typeof b.chart.x === 'string' ? { column: b.chart.x } : b.chart.x), unit } } };
    // members that only the drawing knows stay here
    const same = as === b && !this.dirty() && this.number() && this.blocks().includes(b);
    const text = same ? null : { ...this.text(), rows: this.blocks().some((x) => x.id === b.id) ? this.text().rows.map((r) => r.map((x) => (x.id === b.id ? as : x))) : [...this.text().rows, [as]] };
    const chosen = Object.fromEntries(Object.entries(this.chosen()).filter(([id]) => this.choices().some((c) => String(c.id) === id)));
    return this.d.ask<Ran<A>>({ do: 'run', ...(text ? { text } : { page: this.number() }), block: b.id, choices: chosen, inputs: this.d.tried(), ...(o.marks === false || !this.marks().length ? {} : { marks: this.marks() }), ...(o.start ? { start: o.start } : {}), ...(o.count ? { count: o.count } : {}) }, { stop: o.stop });
  }

  // ---- reading
  mark(m: MarkOf, more: boolean): void {
    const same = (x: MarkOf): boolean => x.block === m.block && JSON.stringify([x.column, x.value]) === JSON.stringify([m.column, m.value]);
    this.marks.update((l) => (l.some(same) ? l.filter((x) => !same(x)) : more ? [...l.filter((x) => x.block === m.block), m] : [m]));
    this.u.status.set(this.marks().length ? `${this.marks().map((x) => place(x.value, x.unit)).join(', ')} chosen, the others show the part` : 'Nothing is chosen');
  }
  /** The table a column of a block comes from. */
  far(b: Block, column: string): Far {
    const own = this.d.table(b.table ?? '');
    if (own?.columns.some((c) => c.name === column)) return [own.name, column];
    const r = this.d.reached(b.table ?? '').find((x) => x.table.columns.some((c) => c.name === column));
    return [r?.table.name ?? b.table ?? '', column];
  }
  /** One level deeper: a year becomes months, a month days; other values become a choice. */
  goInto(b: Block, by: By, value: Val): void {
    const unit = unitOf(by);
    const column = columnOfBy(by);
    const next = { year: 'month', quarter: 'month', month: 'day', week: 'day' }[unit ?? ''];
    const far = this.far(b, column);
    const c = this.choices().find((x) => x.column[0] === far[0] && x.column[1] === column);
    if (!c) return this.show(b, [{ by, value }]);
    if (unit && !next) return this.show(b, [{ by, value }]);
    const was = this.chosen();
    const now: Val = unit ? { from: spanOf(String(value), unit)[0], to: spanOf(String(value), unit)[1] } : [value];
    this.into.update((l) => [...l, { word: place(value, unit), chosen: was, blocks: new Map([...(l.at(-1)?.blocks ?? []), ...(next ? this.blocks().filter((x) => x.kind === 'chart' && x.chart?.x && columnOfBy(x.chart.x) === column && unitOf(x.chart.x) === (unitOf(b.chart?.x) ?? unit)).map((x) => [x.id, next] as const) : [])]) }]);
    this.marks.set([]);
    this.choose(c.id, now);
    this.u.status.set(`Inside: ${place(value, unit)}`);
  }
  outTo(k: number): void {
    const s = this.into()[k];
    if (!s) return;
    this.chosen.set(s.chosen);
    this.into.update((l) => l.slice(0, k));
  }
  show(b: Block, at: readonly At[], sum = ''): void {
    const r = rowsBehind(this.d, b, this.choices(), this.chosen(), at);
    if (!r) return this.u.shell.say('Nothing stands behind this block');
    this.behind.set({ title: at.length ? at.map((a) => place(a.value, unitOf(a.by as By))).join(', ') : this.titleOf(b), ...r, sum });
  }
  /** Each part of the way from the page to the rows, in words. */
  async whereFrom(b: Block, at: readonly At[], value: string): Promise<void> {
    const r = rowsBehind(this.d, b, this.choices(), this.chosen(), at);
    if (!r) return;
    const s = this.d.object('summary', b.summary ?? (b.chart?.y && !Array.isArray(b.chart.y) && 'summary' in b.chart.y ? b.chart.y.summary : 0));
    const n = await this.u.shell.try(() => this.d.rowsOf(r.table, r.steps, { start: 0, count: 1, total: true }));
    const set = this.choices().filter((c) => this.chosen()[c.id] !== undefined).map((c) => `${c.title ?? c.column[1]}: ${this.wordOf(c)}`);
    const a = await ask(this.u.shell, `Where from? ${value}`, [
      `Choices on the page: ${set.join('; ') || 'none'}`,
      ...(at.length ? [`This part: ${at.map((x) => `${columnOfBy(x.by as By)} is ${place(x.value, unitOf(x.by as By))}`).join(', ')}`] : []),
      ...(s ? [`Summary "${this.d.title(s)}": ${s.text.formula.replace(/^=/, '')}${s.text.about ? `, ${s.text.about}` : ''}`] : []),
      ...r.steps.filter((x) => x.do === 'lookup').map((x) => `Through the link: ${r.table} > ${String(x['table'])}`),
      `Rows: ${count(n?.total ?? 0)} of ${count(this.d.table(r.table)?.rows ?? 0)} in ${r.table}`,
      `Data: ${this.d.name}`,
    ], [['Show as SQL'], ['Close'], ['Show the rows', true]]);
    if (a === 0) await this.u.sql(r.table, r.steps);
    if (a === 2) this.show(b, at, value);
  }

  // ---- making
  private free(): number {
    return Math.max(0, ...this.blocks().map((b) => b.id), ...this.choices().map((c) => c.id)) + 1;
  }
  put(b: BlockNew | Block): void {
    const have = 'id' in b && this.blocks().some((x) => x.id === b.id);
    const one = { ...b, id: have ? (b as Block).id : this.free() } as Block;
    if (have) this.set('changed block', { ...this.text(), rows: this.text().rows.map((r) => r.map((x) => (x.id === one.id ? one : x))) });
    else {
      const rows = [...this.text().rows];
      const last = rows.at(-1);
      // it stands beside the last ones when there is room
      if (last && last.reduce((a, x) => a + x.width, 0) + one.width <= 12) rows[rows.length - 1] = [...last, one];
      else rows.push([one]);
      this.set('new block', { ...this.text(), rows });
    }
    this.selected.set(one.id);
    this.edits.set(null);
    this.adding.set(false);
  }
  change(id: number, o: Partial<Block>): void {
    this.set('changed block', { ...this.text(), rows: this.fit(this.text().rows.map((r) => r.map((x) => (x.id === id ? (JSON.parse(JSON.stringify({ ...x, ...o })) as Block) : x)))) });
  }
  /** No line is wider than the page: what does not fit goes to the next one. */
  private fit(rows: readonly (readonly Block[])[]): readonly (readonly Block[])[] {
    const out: Block[][] = [];
    for (const r of rows) {
      let now: Block[] = [];
      let wide = 0;
      for (const b of r) {
        if (wide + b.width > 12) {
          out.push(now);
          now = [];
          wide = 0;
        }
        now.push(b);
        wide += b.width;
      }
      if (now.length) out.push(now);
    }
    return out;
  }
  drop(id: number): void {
    const b = this.blocks().find((x) => x.id === id);
    if (!b) return;
    const name = this.titleOf(b);
    this.set('block taken away', { ...this.text(), rows: this.text().rows.map((r) => r.filter((x) => x.id !== id)).filter((r) => r.length) });
    this.selected.set(0);
    this.u.shell.say(`"${name}" was taken away`, 'Undo', () => this.undo());
  }
  copy(id: number): void {
    const b = this.blocks().find((x) => x.id === id);
    if (b) this.put({ ...b, id: -1, title: `${this.titleOf(b)} 2` } as Block);
  }
  /** One place left or right in its line, or a line up or down. */
  move(id: number, way: 'left' | 'right' | 'up' | 'down'): void {
    const rows = this.text().rows.map((r) => [...r]);
    const y = rows.findIndex((r) => r.some((b) => b.id === id));
    const x = rows[y]?.findIndex((b) => b.id === id) ?? -1;
    if (x < 0) return;
    const [b] = rows[y]!.splice(x, 1);
    if (way === 'left' || way === 'right') {
      const to = x + (way === 'left' ? -1 : 1);
      if (to < 0 || to > rows[y]!.length) {
        // over the edge: into the line before or after
        const other = rows[y + (to < 0 ? -1 : 1)];
        if (!other) return;
        if (to < 0) other.push(b!);
        else other.unshift(b!);
      } else rows[y]!.splice(to, 0, b!);
    } else {
      const to = y + (way === 'up' ? -1 : 1);
      if (rows[to]) rows[to].splice(Math.min(x, rows[to].length), 0, b!);
      else if (rows[y]!.length) rows.splice(way === 'up' ? 0 : rows.length, 0, [b!]);
      else return;
    }
    this.set('moved block', { ...this.text(), rows: this.fit(rows.filter((r) => r.length)) });
  }
  before(id: number, other: number): void {
    const b = this.blocks().find((x) => x.id === id);
    if (!b || id === other) return;
    const rows = this.text().rows.map((r) => r.filter((x) => x.id !== id)).map((r) => r.flatMap((x) => (x.id === other ? [b, x] : [x]))).filter((r) => r.length);
    this.set('moved block', { ...this.text(), rows: this.fit(rows) });
  }
  choice(c: ChoiceOf | Omit<ChoiceOf, 'id'>): void {
    const l = this.choices();
    const has = 'id' in c && l.some((x) => x.id === c.id);
    this.set(has ? 'changed choice' : 'new choice', { ...this.text(), choices: has ? l.map((x) => (x.id === (c as ChoiceOf).id ? (c as ChoiceOf) : x)) : [...l, { ...c, id: this.free() }] });
  }
  noChoice(id: number): void {
    this.choose(id, null);
    this.set('choice taken away', { ...this.text(), choices: this.choices().filter((c) => c.id !== id), rows: this.text().rows.map((r) => r.map((b) => (b.without?.includes(id) ? { ...b, without: b.without.filter((x) => x !== id) } : b))) });
  }
  reaches(b: Block, c: ChoiceOf): boolean {
    const t = rowsBehind(this.d, b, [], {})?.table;
    return !!t && reaches(this.d, t, c);
  }
  async sql(): Promise<void> {
    const b = this.block();
    const r = b ? rowsBehind(this.d, b, this.choices(), this.chosen()) : null;
    if (r) await this.u.sql(r.table, r.steps);
  }
  async rename(): Promise<void> {
    const t = await askText(this.u.shell, { title: 'Title of the page', value: this.title(), button: 'Take it' });
    if (t) this.set('title', { ...this.text(), title: t });
  }
  async save(): Promise<boolean> {
    if (!this.number() && !this.text().title) {
      const t = await askText(this.u.shell, { title: 'Save page', word: 'Name', value: this.name, button: 'Save page' });
      if (!t) return false;
      this.set('title', { ...this.text(), title: t });
    }
    const title = this.title();
    const n = await this.u.keep([{ number: this.number(), kind: 'page', name: this.number() ? this.name : title, text: this.text() }], `${title} is saved`);
    if (n) {
      this.number.set(n[0]!);
      this.base = JSON.stringify(this.text());
      this.settled();
      this.page?.title.set(title);
      for (const [far, values] of this.fresh.splice(0)) await this.d.keepColours(...far, values).catch(() => undefined);
      return true;
    }
    const theirs = this.d.object('page', this.number());
    if (!this.number() || !theirs || JSON.stringify(theirs.text) === this.base) return false;
    const what = await this.u.shell.window<'both' | 'mine' | 'theirs' | 'other'>(Conflict, { v: this, base: JSON.parse(this.base) as PageOf, theirs: theirs.text });
    if (!what) return false;
    if (what === 'other') return !!(await this.u.keep([{ number: 0, kind: 'page', name: `${title} 2`, text: { ...this.text(), title: `${title} 2` } }], `Yours is saved as ${title} 2`)) && this.takes(theirs.text);
    if (what === 'theirs') return this.takes(theirs.text);
    if (what === 'both') this.set('both changes', bothOf(JSON.parse(this.base) as PageOf, this.text(), theirs.text));
    this.base = JSON.stringify(theirs.text);
    return this.save();
  }
  private takes(text: PageOf): boolean {
    this.base = JSON.stringify(text);
    this.settled(text);
    return true;
  }
}
export function chartTitle(d: Dataset, c: ChartOf): string {
  const y = c.y === undefined ? '' : (Array.isArray(c.y) ? c.y : [c.y]).map((m) => ('do' in m || 'summary' in m || 'formula' in m ? measureWord(d, m) : m.column)).join(' and ');
  if (c.kind === 'histogram') return `How often each ${y || (c.x ? columnOfBy(c.x) : '')}`;
  if (c.kind === 'scatter' || c.kind === 'bubble') return `${c.x ? columnOfBy(c.x) : ''} and ${y}`;
  const t = `${y}${c.x ? ` by ${unitOf(c.x)?.replaceAll('_', ' ') ?? columnOfBy(c.x)}` : ''}${c.series ? ` for each ${columnOfBy(c.series)}` : ''}`;
  return t ? t[0]!.toUpperCase() + t.slice(1) : 'Chart';
}
/** Which blocks differ between two states of a page. */
export function changesOf(a: PageOf, b: PageOf): { readonly changed: readonly number[]; readonly fresh: readonly number[]; readonly gone: readonly number[] } {
  const [x, y] = [new Map(a.rows.flat().map((k) => [k.id, JSON.stringify(k)])), new Map(b.rows.flat().map((k) => [k.id, JSON.stringify(k)]))];
  return { changed: [...y].filter(([k, v]) => x.has(k) && x.get(k) !== v).map(([k]) => k), fresh: [...y.keys()].filter((k) => !x.has(k)), gone: [...x.keys()].filter((k) => !y.has(k)) };
}
function bothOf(base: PageOf, mine: PageOf, theirs: PageOf): PageOf {
  const c = changesOf(base, mine);
  const my = new Map(mine.rows.flat().map((b) => [b.id, b]));
  const taken = new Set(theirs.rows.flat().map((b) => b.id));
  let next = Math.max(0, ...taken, ...my.keys());
  const rows = theirs.rows.map((r) => r.filter((b) => !c.gone.includes(b.id)).map((b) => (c.changed.includes(b.id) ? my.get(b.id)! : b))).filter((r) => r.length);
  for (const id of c.fresh) rows.push([{ ...my.get(id)!, id: taken.has(id) ? ++next : id }]);
  return { ...theirs, ...(mine.title !== base.title ? { title: mine.title } : {}), rows };
}

@Component({
  selector: 'd-page',
  imports: [BlockView, AddBlock, NewBlock, Icon, Grid, ChartView, Paper],
  host: { '(keydown)': 'key($event)' },
  template: `
    @if (v().paper()) {
      <d-paper [v]="v()" />
    } @else if (v().edits(); as e) {
      <d-new-block [v]="v()" [first]="e" />
    } @else if (v().adding()) {
      <d-add-block [v]="v()" />
    } @else if (big(); as b) {
      <d-chart-view [v]="v()" [b]="b" />
    } @else {
      <div class="body" #body>
        <div class="line"><h1>{{ v().title() }}</h1><span class="mut">{{ v().text().about }}</span>
          <span class="end">
            @if (u().makes()) {
              <button type="button" class="link" (click)="v().rename()">Rename</button>
            } @else {
              <button type="button" class="link" (click)="v().paper.set(true)">Print</button>
            }
          </span>
        </div>
        @if (v().choices().length || v().marks().length) {
          <div class="picks">
            <v-icon name="filter" />
            @for (c of v().choices(); track c.id) {
              @if (isSet(c)) {
                <span class="set">{{ c.title ?? c.column[1] }}: {{ v().wordOf(c) }}<button type="button" [attr.aria-label]="'Take ' + (c.title ?? c.column[1]) + ' back'" (click)="v().choose(c.id, c.start ?? null)"><v-icon name="cross" /></button></span>
              } @else {
                <span><span class="mut">{{ c.title ?? c.column[1] }}:</span>&ngsp;<b>{{ v().wordOf(c) }}</b></span>
              }
            }
            @for (m of v().marks(); track $index) {
              <span class="set">{{ m.column[1] }}: {{ say(m) }}<button type="button" aria-label="End it" (click)="v().mark(m, true)"><v-icon name="cross" /></button></span>
            }
            @if (v().limited()) {
              <button type="button" class="link" (click)="v().first()">Clear all</button>
            }
          </div>
        }
        @if (v().into().length) {
          <nav class="path gap" aria-label="Where this is">
            <button type="button" (click)="v().outTo(0)">All</button>
            @for (s of v().into(); track $index; let k = $index; let last = $last) {
              <v-icon name="unfold" /><button type="button" [attr.aria-current]="last ? 'page' : null" (click)="!last && v().outTo(k + 1)">{{ s.word }}</button>
            }
          </nav>
        }
        @if (!v().blocks().length) {
          <div class="center">
            <h2>This page is empty</h2><p>Numbers, charts, tables and text stand here as blocks.</p>
            @if (u().makes()) {
              <button type="button" class="btn main" (click)="v().adding.set(true)">Add a block</button>
              <div class="wide">
                <h3>Or begin with</h3>
                @for (p of others(); track p.number) {
                  <button type="button" class="stepline" (click)="v().set('copy', p.text)"><v-icon name="page" /><span class="cut">A copy of {{ u().d()!.title(p) }}</span></button>
                }
                @for (s of u().d()!.sheets(); track s.number) {
                  <button type="button" class="stepline" (click)="v().put({ kind: 'sheet', sheet: s.number, width: 12, count: 10 })"><v-icon name="rowsv" /><span class="cut">The sheet {{ u().d()!.title(s) }}</span></button>
                }
              </div>
            } @else {
              <p>"Make" at the top right lets you fill it.</p>
            }
          </div>
        }
        <div class="blocks">
          @for (b of v().blocks(); track b.id) {
            <div class="dblock" [class.lined]="b.kind !== 'number' && b.kind !== 'line' && b.kind !== 'text'" [class.make]="u().makes()" [class.now]="u().makes() && v().selected() === b.id" [style.grid-column]="'span ' + b.width" [attr.tabindex]="u().makes() ? 0 : null" [draggable]="u().makes()" (click)="u().makes() && v().selected.set(b.id)" (dragstart)="held = b.id" (dragover)="u().makes() && $event.preventDefault()" (drop)="v().before(held, b.id)" (focus)="u().makes() && v().selected.set(b.id)">
              <d-block [v]="v()" [b]="b" />
            </div>
          }
        </div>
        @if (v().marks().length) {
          <p class="small gap">Pale is the whole, blue is {{ v().marks().map(say).join(', ') }}. Ctrl and a click add another, Escape ends it.</p>
        } @else if (v().into().length) {
          <p class="small gap">Double click or Enter goes further in, Backspace goes back.</p>
        } @else if (v().blocks().length && !u().makes()) {
          <p class="small gap">Click a bar or a point to see its part in all others. A double click goes into it.</p>
        }
      </div>
      @if (v().behind(); as b) {
        <div class="part line"><b>{{ b.title }}</b><span class="mut">{{ rows.value() ? plural(rows.value()!.total(), 'row') : '' }}{{ b.sum ? ', ' + b.sum : '' }}</span><button type="button" class="link end" (click)="v().behind.set(null)">Close</button></div>
        @if (rows.value(); as r) {
          <div [style]="'display: flex; flex: none; height: 270px'"><d-grid name="Rows behind the number" [menus]="false" [rows]="r" [cols]="cols()" /></div>
        }
        <div class="foot"><span class="said">Every number leads to its rows</span><button type="button" class="btn" (click)="sheet()">Save as sheet</button></div>
      }
      @if (u().makes() && v().dirty()) {
        <div class="foot"><span class="said">{{ v().title() }}: {{ v().changes() ? plural(v().changes(), 'change') + ', ' : '' }}not saved yet</span><button type="button" class="btn" (click)="v().undo()">Undo</button><button type="button" class="btn main" (click)="v().save()">Save page</button></div>
      }
    }
  `,
})
export class PageView {
  readonly u = input.required<DatasetUse>();
  readonly v = input.required<PageDraft>();
  protected readonly plural = plural;
  protected held = 0;
  protected readonly big = computed(() => this.v().blocks().find((b) => b.id === this.v().large()) ?? null);
  protected readonly others = computed(() => this.u().d()!.pages().filter((p) => p.number !== this.v().number()).slice(0, 6));
  protected readonly say = (m: MarkOf): string => place(m.value, m.unit);
  protected isSet(c: ChoiceOf): boolean {
    return JSON.stringify(this.v().chosen()[c.id] ?? null) !== JSON.stringify(c.start ?? null);
  }
  protected readonly rows = resource({
    params: () => this.v().behind() ?? undefined,
    loader: async ({ params: b }) => {
      const r = new Rows(this.u().d()!);
      await r.set(b.table, b.steps);
      return r;
    },
  });
  protected readonly cols = computed(() => {
    const t = this.v().behind()?.table ?? '';
    return (this.rows.value()?.columns() ?? []).map((c) => ({ ...c, look: this.u().d()!.look(t, c.name), note: this.u().d()!.look(t, c.name).unit ?? '' }));
  });
  protected sheet(): void {
    const b = this.v().behind()!;
    this.u().sheetFrom(b.table, undefined, b.steps, b.title);
  }
  protected key(e: KeyboardEvent): void {
    const v = this.v();
    if (e.target instanceof HTMLInputElement || e.target instanceof HTMLSelectElement || e.target instanceof HTMLTextAreaElement) return;
    const id = v.selected();
    const make = this.u().makes() && id > 0 && !v.edits() && !v.adding();
    const way = ({ ArrowLeft: 'left', ArrowRight: 'right', ArrowUp: 'up', ArrowDown: 'down' } as const)[e.key];
    if (e.key === 'Escape' && v.marks().length) v.marks.set([]);
    else if (e.key === 'Escape' && v.behind()) v.behind.set(null);
    else if (e.key === 'Backspace' && v.into().length && !this.u().makes()) v.outTo(v.into().length - 1);
    else if (make && way && e.altKey) v.move(id, way);
    else if (make && way && e.shiftKey && (way === 'left' || way === 'right')) {
      const w = [3, 4, 6, 8, 12];
      const k = w.indexOf(v.block()!.width) + (way === 'left' ? -1 : 1);
      if (w[k]) v.change(id, { width: w[k] });
    } else if (make && e.key === 'Delete') v.drop(id);
    else if (make && e.key === 'Enter') v.edits.set(v.block());
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
