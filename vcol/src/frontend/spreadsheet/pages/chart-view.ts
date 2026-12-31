import { Component, computed, inject, input, linkedSignal, resource, signal, viewChild } from '@angular/core';
import { copyText, count } from '../../common/data';
import { Shell } from '../../common/frame/shell';
import { askText } from '../../common/ui/ask';
import { Seg, Tick } from '../../common/ui/parts';
import { At, rowsBehind, spanOf } from '../behind';
import { Chart, Hit } from '../chart';
import { Block, Drawing, Measure, Step, columnOfBy, listOf, measureLook, unitOf } from '../model';
import { inWords, meanOf } from '../plot';
import { Val, asNumber, numberText, place, shown } from '../values';
import { saveText } from './block';
import type { PageDraft } from './page';

/** One chart, large: look closer at a part of it, measure it, read its numbers. */
@Component({
  selector: 'd-chart-view',
  imports: [Chart, Seg, Tick],
  host: { '(keydown)': 'key($event)' },
  template: `
    <div class="view-main" [style]="'display: flex; flex: 1; min-height: 0'">
      <div class="body" [style]="'flex: 1'">
        <div class="head"><h1>{{ v().titleOf(b()) }}{{ look().unit ? ', in ' + look().unit : '' }}</h1><span class="mut">one chart, large</span><button type="button" class="link end" (click)="v().large.set(0)">Back to the page</button></div>
        <div class="line"><button type="button" class="btn" [disabled]="!all()" (click)="zoom(0.5)">Look closer</button><button type="button" class="btn" (click)="note()">Write a note</button><button type="button" class="btn" (click)="picture()">Save as picture</button></div>
        @if (part(); as d) {
          <d-chart #chart class="gap" [of]="d" [chart]="chartOf()" [drawn]="b().drawn ?? {}" [look]="look()" [title]="v().titleOf(b())" [high]="360" [colours]="colours" hint="Enter: the rows" (entered)="rows($event)" (picked)="at.set(index($event.x))" (pointed)="at.set($event)" />
        } @else if (ran.error()) {
          <div class="note">{{ ran.error()!.message }}</div>
        } @else {
          <p class="wait">still counting ..</p>
        }
        @if (all(); as a) {
          <h3 class="gap mut">{{ closer() ? 'Where this part lies' : 'All of it' }}</h3>
          <div class="anchor">
            <d-chart [of]="a" [chart]="chartOf()" [drawn]="{ names: 'none', ends: false }" [look]="look()" [high]="90" [colours]="colours" />
            <input #f type="range" [style]="'width: 100%'" aria-label="The part begins at" min="0" [max]="size() - 1" [value]="frame()[0]" (input)="set(+f.value, frame()[1])" />
            <input #t type="range" [style]="'width: 100%'" aria-label="The part ends at" min="0" [max]="size() - 1" [value]="frame()[1]" (input)="set(frame()[0], +t.value)" />
          </div>
          <p class="small">Move the ends. Arrow keys: one place. Plus and minus: closer and wider. 0: all.</p>
        }
        <h2 class="gap">What the chart says, in words</h2>
        <p>{{ words() }}</p>
        <p class="small">These words are read aloud to people who do not see the chart. They are made from the numbers.</p>
      </div>
      <aside class="right" [style]="'width: 300px; overflow: auto; border-left: 1px solid var(--line)'">
        <section class="part"><v-seg name="At the right" [width]="90" [of]="[['part', 'The part'], ['numbers', 'Numbers']]" [(value)]="tab" /></section>
        @if (tab() === 'part') {
          @if (stats(); as s) {
            <section class="part"><h3>{{ s.title }}</h3>
              <dl class="kv wide"><dt>{{ units() }}</dt><dd class="num">{{ count(s.n) }}</dd>
                @if (sum.value() !== undefined) {
                  <dt>together</dt><dd class="num">{{ say(sum.value()!) }}</dd>
                }
                <dt>mean</dt><dd class="num">{{ say(s.mean) }}</dd><dt>largest</dt><dd class="num">{{ say(s.most) }}</dd><dt>smallest</dt><dd class="num">{{ say(s.least) }}</dd></dl>
            </section>
            @if (s.against) {
              <section class="part"><h3>Against the {{ s.n }} before</h3><p class="num"><b>{{ percent(s.mean / s.against - 1) }}</b></p><p class="mut">mean {{ say(s.against) }}</p></section>
            }
          }
          <section class="part"><h3>With this part</h3>
            @if (from(); as c) {
              <button type="button" class="link" (click)="onPage()">Only this on the whole page</button><br />
            }
            <button type="button" class="link" (click)="rows(null)">Show its rows</button><br />
            <button type="button" class="link" (click)="sheet()">Save as a sheet</button><br />
            <button type="button" class="link" (click)="copy()">Copy the numbers</button>
          </section>
          @if (dated()) {
            <section class="part"><h3>Shown by</h3><v-seg name="Shown by" [width]="66" [of]="[['day', 'day'], ['week', 'week'], ['month', 'month']]" [value]="unit()" (valueChange)="unit.set($event)" /></section>
          }
        } @else {
          <section class="part" [style]="'padding: 8px 0'">
            <table class="plain">
              <thead><tr><th></th>@for (s of part()?.series ?? []; track $index) {<th [style]="'text-align: right'">{{ name(s.name) }}</th>}</tr></thead>
              <tbody>@for (x of part()?.x?.values ?? []; track $index; let k = $index) {<tr [style.background]="k === at() ? 'var(--cho)' : null"><td>{{ name(x, true) }}</td>@for (s of part()!.series ?? []; track $index) {<td class="num" [style]="'text-align: right'">{{ short(s.values[k]) }}</td>}</tr>}</tbody>
            </table>
            <p class="small part">The line you point at is marked in both. Arrow up and down go through it.</p>
          </section>
          @if ((all()?.series?.length ?? 0) > 1) {
            <section class="part"><h3>Leave a line out</h3>
              @for (s of all()!.series!; track $index) {
                <v-tick [value]="!out().has(name(s.name))" (valueChange)="leave(name(s.name), $event)">{{ name(s.name) }}</v-tick>
              }
              <p class="small">The others keep their colours.</p>
            </section>
          }
        }
      </aside>
    </div>
    <div class="foot"><span class="said">{{ closer() ? count(part()?.x?.values?.length ?? 0) + ' of ' + count(size()) + ' ' + units() : count(size()) + ' ' + units() }}</span><button type="button" class="btn" [disabled]="!closer()" (click)="frame.set([0, size() - 1])">All</button><button type="button" class="btn main" (click)="rows(null)">Show the rows</button></div>
  `,
})
export class ChartView {
  readonly v = input.required<PageDraft>();
  readonly b = input.required<Block>();
  private readonly shell = inject(Shell);
  private readonly drawing = viewChild<Chart>('chart');
  protected readonly count = count;
  protected readonly tab = signal<'part' | 'numbers'>('part');
  protected readonly at = signal(-1);
  protected readonly out = signal<ReadonlySet<string>>(new Set());
  protected readonly dated = computed(() => !!unitOf(this.b().chart?.x));
  protected readonly unit = linkedSignal(() => this.v().unitFor(this.b()) ?? unitOf(this.b().chart?.x) ?? '');
  protected readonly units = computed(() => (this.dated() ? `${this.unit().replaceAll('_', ' ')}s` : 'places'));
  protected readonly chartOf = computed(() => {
    const c = this.b().chart!;
    return this.dated() && c.x ? { ...c, x: { ...(typeof c.x === 'string' ? { column: c.x } : c.x), unit: this.unit() } } : c;
  });
  protected readonly look = computed(() => {
    const y = listOf(this.chartOf().y)[0];
    return y && ('do' in y || 'summary' in y || 'formula' in y) ? measureLook(this.v().d, this.b().table ?? '', y as Measure) : this.v().d.look(this.b().table ?? '', y && 'column' in y ? (y.column ?? '') : '');
  });
  protected readonly ran = resource({
    params: () => ({ b: { ...this.b(), chart: this.chartOf() }, c: this.v().chosen(), t: this.v().d.tried() }),
    loader: ({ params: p, abortSignal }) => this.v().run<Drawing>(p.b, { stop: abortSignal, marks: false }).then((r) => r.answer),
  });
  protected readonly all = computed<Drawing | null>(() => {
    const d = this.ran.hasValue() ? this.ran.value() : null;
    return d?.x && d.series ? { ...d, series: d.series.filter((s) => d.series!.length === 1 || !this.out().has(place(s.name)) || this.tab() === 'numbers') } : null;
  });
  protected readonly size = computed(() => this.all()?.x?.values.length ?? 0);
  protected readonly frame = linkedSignal<readonly [number, number]>(() => [0, Math.max(0, this.size() - 1)]);
  protected readonly closer = computed(() => this.frame()[0] > 0 || this.frame()[1] < this.size() - 1);
  protected readonly part = computed<Drawing | null>(() => {
    const d = this.all();
    if (!d) return this.ran.hasValue() ? this.ran.value()! : null;
    const [a, z] = this.frame();
    return { ...d, x: { ...d.x!, values: d.x!.values.slice(a, z + 1) }, series: d.series!.filter((s) => !this.out().has(place(s.name))).map((s) => ({ ...s, values: s.values.slice(a, z + 1) })) };
  });
  protected readonly colours = (column: string, value: Val): number => this.v().d.colour(...this.v().far(this.b(), column), value);
  protected set(a: number, z: number): void {
    const n = this.size() - 1;
    const [x, y] = a <= z ? [a, z] : [z, a];
    this.frame.set([Math.max(0, x), Math.min(n, y)]);
  }
  protected zoom(by: number): void {
    const [a, z] = this.frame();
    const mid = this.at() >= 0 ? a + this.at() : (a + z) / 2;
    const half = Math.max(1, ((z - a) * by) / 2);
    this.set(Math.round(mid - half), Math.round(mid + half));
  }
  protected index(x: Val): number {
    return this.part()?.x?.values.findIndex((k) => k === x) ?? -1;
  }
  protected name(x: Val, axis = false): string {
    return place(x, axis ? this.unit() || undefined : undefined);
  }
  protected say(n: Val): string {
    return shown(n, 'number', this.look());
  }
  protected short(n: Val | undefined): string {
    return shown(n, 'number', { ...this.look(), unit: '' });
  }
  protected percent(n: number): string {
    return `${n > 0 ? '+ ' : n < 0 ? '- ' : ''}${numberText(Math.abs(n), { percent: true, places: 1 })}`;
  }
  protected readonly stats = computed(() => {
    const p = this.part();
    if (!p?.x?.values.length || p.series?.length !== 1) return null;
    const v = p.series[0]!.values.map(asNumber).filter((n) => !Number.isNaN(n));
    if (!v.length) return null;
    const [a] = this.frame();
    const n = p.x.values.length;
    const old = a >= n ? this.all()!.series![0]!.values.slice(a - n, a).map(asNumber).filter((x) => !Number.isNaN(x)) : [];
    return { title: `${this.name(p.x.values[0]!, true)} to ${this.name(p.x.values.at(-1)!, true)}`, n, mean: meanOf(v), most: Math.max(...v), least: Math.min(...v), against: old.length ? meanOf(old) : 0 };
  });
  /** The rows of the part, as steps. */
  private readonly behind = computed<{ readonly table: string; readonly steps: readonly Step[] } | null>(() => {
    const [v, b, x] = [this.v(), this.b(), this.chartOf().x];
    const r = rowsBehind(v.d, b, v.choices(), v.chosen());
    const p = this.part()?.x?.values;
    if (!r || !x || !p?.length || !this.closer()) return r;
    const column = columnOfBy(x);
    const where = this.dated() ? { column, is: 'between', from: p[0]!, to: spanOf(String(p.at(-1)), this.unit())[1] } : { column, is: 'in', values: p };
    const need = r.steps.some((s) => s.do === 'lookup' && (s['take'] as string[]).includes(column)) ? [] : v.d.fetch(r.table, [column]);
    return { table: r.table, steps: [...need, ...r.steps, { do: 'filter', where }] };
  });
  /** Asked anew: a sum of ratios would be wrong. */
  protected readonly sum = resource({
    params: () => {
      const y = listOf(this.chartOf().y)[0];
      const r = this.behind();
      return r && y && ('summary' in y || 'formula' in y || 'do' in y) ? { ...r, y: y as Measure } : undefined;
    },
    loader: ({ params: p, abortSignal }) => this.v().d.rowsOf(p.table, [...p.steps, { do: 'group', by: [], values: [{ ...p.y, name: 'together' }] }], { count: 1, stop: abortSignal }).then((g) => g.rows[0]?.[0] ?? null),
  });
  protected readonly from = computed(() => (this.dated() && this.closer() ? this.v().choices().find((c) => c.column[1] === columnOfBy(this.chartOf().x!) && c.kind === 'period') : undefined));
  protected onPage(): void {
    const p = this.part()!.x!.values;
    this.v().choose(this.from()!.id, { from: String(p[0]), to: spanOf(String(p.at(-1)), this.unit())[1] });
    this.v().large.set(0);
  }
  protected rows(h: Hit | null): void {
    const c = this.chartOf();
    if (h && c.x) {
      const at: At[] = [{ by: c.x, value: h.x }, ...(c.series && h.series !== undefined ? [{ by: c.series, value: h.series }] : [])];
      this.v().show(this.b(), at, this.say(h.value));
    } else {
      const r = this.behind();
      if (r) this.v().behind.set({ title: this.stats()?.title ?? this.v().titleOf(this.b()), ...r, sum: '' });
    }
    this.v().large.set(0);
  }
  protected sheet(): void {
    const r = this.behind();
    if (r) this.v().u.sheetFrom(r.table, undefined, r.steps, `${this.v().titleOf(this.b())}, a part`);
  }
  protected copy(): void {
    const p = this.part();
    if (!p?.x || !p.series) return;
    void copyText([['', ...p.series.map((s) => place(s.name))], ...p.x.values.map((x, k) => [this.name(x, true), ...p.series!.map((s) => String(s.values[k] ?? ''))])].map((r) => r.join('\t')).join('\n')).then(() => this.shell.say('Copied'));
  }
  protected picture(): void {
    const s = this.drawing()?.svg();
    if (s) saveText(s, `${this.v().titleOf(this.b()).replace(/[^\p{L}\p{N} ]/gu, '')}.svg`, 'image/svg+xml');
  }
  protected async note(): Promise<void> {
    if (!this.v().u.makes()) return this.shell.say('"Make" at the top right lets you write into the page');
    const x = this.part()?.x?.values[Math.max(0, this.at())];
    if (x === undefined) return;
    const text = await askText(this.shell, { title: `A note at ${this.name(x, true)}`, note: 'Point at another place first to write there.', button: 'Write it' });
    if (text) this.v().change(this.b().id, { drawn: { ...(this.b().drawn ?? {}), said: [...(this.b().drawn?.said ?? []), { at: x, text }] } });
  }
  protected leave(name: string, on: boolean): void {
    this.out.update((s) => {
      const n = new Set(s);
      if (on) n.delete(name);
      else if (n.size + 1 < (this.ran.value()?.series?.length ?? 0)) n.add(name);
      return n;
    });
  }
  protected readonly words = computed(() => (this.part() ? inWords(this.part()!, this.v().titleOf(this.b()), this.look(), this.unit() || undefined, this.chartOf().series ? columnOfBy(this.chartOf().series!) : undefined) : ''));
  protected key(e: KeyboardEvent): void {
    if (e.target instanceof HTMLInputElement || e.target instanceof HTMLSelectElement) return;
    const [a, z] = this.frame();
    if (e.key === '+') this.zoom(0.5);
    else if (e.key === '-') this.zoom(2);
    else if (e.key === '0') this.frame.set([0, this.size() - 1]);
    else if (e.key === 'ArrowLeft' && e.shiftKey && a > 0) this.set(a - 1, z - 1);
    else if (e.key === 'ArrowRight' && e.shiftKey && z < this.size() - 1) this.set(a + 1, z + 1);
    else if (e.key === 'ArrowUp' || e.key === 'ArrowDown') this.at.update((k) => Math.max(0, Math.min(z - a, k + (e.key === 'ArrowUp' ? -1 : 1))));
    else if (e.key === 'Escape') this.v().large.set(0);
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
