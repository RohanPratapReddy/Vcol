import { Component, computed, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { count } from '../../common/data';
import { Shell } from '../../common/frame/shell';
import { askText } from '../../common/ui/ask';
import { Icon } from '../../common/ui/icon';
import { Choice, Pick, Rows, Seg, Tick } from '../../common/ui/parts';
import { Block, ChoiceOf, Drawn, Far, columnOfBy, unitOf } from '../model';
import { patternOf, colourOf } from '../plot';
import { Val, asNumber, place } from '../values';
import { Win } from '../../common/ui/win';
import type { PageDraft } from './page';

const TIMES: readonly (readonly [string, string])[] = [['', 'All'], ['today', 'Today'], ['last_days:7', 'Last 7 days'], ['last_days:30', 'Last 30 days'], ['this_month', 'This month'], ['last_month', 'Last month'], ['this_quarter', 'This quarter'], ['this_year', 'This year'], ['last_year', 'Last year'], ['from', 'From .. to ..']];

/** One choice of a page, for the one who reads. */
@Component({
  selector: 'd-choice',
  imports: [Tick, Pick, Icon],
  template: `
    @let c = of();
    <div class="line"><h3>{{ c.title ?? c.column[1] }}</h3>
      <span class="mut end">{{ note() }}</span>
      @if (v().u.makes()) {
        <button type="button" class="sq" aria-label="Change this choice" (click)="edit()"><v-icon name="edit" /></button>
      }
    </div>
    @switch (c.kind) {
      @case ('period') {
        <v-pick class="gap" [name]="c.title ?? c.column[1]" [of]="times" [value]="time()" (valueChange)="setTime($event)" />
        <div class="line gap"><input #a class="field" type="date" aria-label="From" [value]="ends()[0]" (change)="setEnds(a.value, b.value)" /><span class="mut">to</span><input #b class="field" type="date" aria-label="To" [value]="ends()[1]" (change)="setEnds(a.value, b.value)" /></div>
        @if (time().startsWith('last_days')) {
          <p class="small">"{{ v().wordOf(c) }}" moves on with the date, "From .. to" stays.</p>
        }
      }
      @case ('range') {
        @if (span.value(); as s) {
          <svg viewBox="0 0 268 68" width="100%" height="68" aria-hidden="true">
            @for (h of bars(); track $index) {
              <rect [attr.x]="h.x" [attr.y]="66 - h.h" [attr.width]="h.w" [attr.height]="h.h" rx="2" [attr.fill]="h.on ? 'var(--s1)' : 'var(--cho)'" />
            }
          </svg>
          <input #lo type="range" [style]="'width: 100%'" aria-label="From" [min]="s.least" [max]="s.most" [step]="s.step" [value]="range()[0]" (change)="setRange(+lo.value, range()[1])" />
          <input #hi type="range" [style]="'width: 100%'" aria-label="To" [min]="s.least" [max]="s.most" [step]="s.step" [value]="range()[1]" (change)="setRange(range()[0], +hi.value)" />
          <div class="line"><input #x class="field mono" type="number" step="any" aria-label="From, as a number" [value]="range()[0]" (change)="setRange(+x.value, range()[1])" /><span class="mut">to</span><input #y class="field mono" type="number" step="any" aria-label="To, as a number" [value]="range()[1]" (change)="setRange(range()[0], +y.value)" /></div>
          <button type="button" class="link gap" (click)="v().choose(c.id, null)">All</button>
          <p class="small">Arrow keys move a handle by {{ s.step }}.</p>
        }
      }
      @case ('search') {
        <input #q class="field gap" [style]="'width: 100%'" type="search" [attr.aria-label]="c.title ?? c.column[1]" [value]="text()" (change)="v().choose(c.id, q.value.trim() || null)" /><p class="small">finds parts of words, capitals do not count</p>
      }
      @case ('buttons') {
        <div class="line gap" [style]="'flex-wrap: wrap'">
          <button type="button" class="btn" [class.main]="!list().length" (click)="v().choose(c.id, null)">all</button>
          @for (x of values.value()?.values ?? []; track $index) {
            <button type="button" class="btn" [class.main]="has(x[0])" (click)="press($event, x[0])">{{ say(x[0]) }}</button>
          }
        </div>
        @if (!c.single) {
          <p class="small">Ctrl and a click: several</p>
        }
      }
      @default {
        @if (search() || (values.value()?.values?.length ?? 0) >= 8) {
          <input #q class="field gap" [style]="'width: 100%'" type="search" placeholder="Find" aria-label="Find a value" [value]="search()" (input)="search.set(q.value)" />
        }
        <div class="gap" [style]="'max-height: 300px; overflow: auto'">
          @for (x of values.value()?.values ?? []; track $index) {
            <div class="line"><v-tick [value]="has(x[0]) || !list().length" (valueChange)="turn(x[0], $event)">{{ say(x[0]) }}</v-tick><span class="mut end">{{ count(x[1]) }}</span></div>
          }
        </div>
        @if (values.value()?.more) {
          <p class="small">More values are there: type a part of one.</p>
        }
        <div class="line gap"><button type="button" class="link" (click)="v().choose(c.id, null)">All</button><button type="button" class="link" [disabled]="!list().length" (click)="round()">Turn round</button></div>
      }
    }
  `,
})
export class ChoiceView {
  readonly v = input.required<PageDraft>();
  readonly of = input.required<ChoiceOf>();
  private readonly shell = inject(Shell);
  protected readonly count = count;
  protected readonly times = TIMES;
  protected readonly search = signal('');
  private readonly value = computed<Val>(() => this.v().chosen()[this.of().id] ?? null);
  protected readonly list = computed<readonly Val[]>(() => (Array.isArray(this.value()) ? (this.value() as readonly Val[]) : this.value() !== null && typeof this.value() !== 'object' ? [this.value()] : []));
  protected readonly text = computed(() => (typeof this.value() === 'string' ? (this.value() as string) : ''));
  /** Numbers: all rows of the page, whatever else is chosen, so that a value never disappears under the hand. */
  protected readonly values = resource({
    params: () => (['list', 'buttons'].includes(this.of().kind) ? { c: this.of().column, q: this.search(), s: this.v().d.state() } : undefined),
    loader: async ({ params: p, abortSignal }) => {
      const d = this.v().d;
      const from = d.links().find((l) => l.text.to[0] === p.c[0] && this.v().blocks().some((b) => this.tableOf(b) === l.text.from[0]));
      const table = from?.text.from[0] ?? p.c[0];
      return d.values(table, p.c[1], from ? d.fetch(table, [p.c[1]]) : [], p.q, 200, abortSignal);
    },
  });
  private tableOf(b: Block): string {
    const d = this.v().d;
    return b.table ?? d.object('summary', b.summary ?? 0)?.text.table ?? d.object('sheet', b.sheet ?? 0)?.text.table ?? '';
  }
  protected readonly note = computed(() => {
    const n = this.values.value()?.values.length ?? 0;
    return ['list', 'buttons'].includes(this.of().kind) && n ? (this.list().length ? `${this.list().length} of ${n}` : `all ${n}`) : '';
  });
  protected say(x: Val): string {
    return x === null ? '(empty)' : place(x);
  }
  protected has(x: Val): boolean {
    return this.list().includes(x);
  }
  protected turn(x: Val, on: boolean): void {
    const c = this.of();
    if (c.single) return this.v().choose(c.id, on || !this.list().length ? [x] : null);
    const all = (this.values.value()?.values ?? []).map(([k]) => k);
    // "all" has every tick; taking one away leaves the others
    const now = this.list().length ? this.list() : all;
    const next = on ? [...now, x] : now.filter((k) => k !== x);
    this.v().choose(c.id, next.length === all.length && !this.search() && !this.values.value()?.more ? null : next);
  }
  protected press(e: MouseEvent, x: Val): void {
    const l = this.list();
    this.v().choose(this.of().id, (e.ctrlKey || e.metaKey) && !this.of().single ? (l.includes(x) ? l.filter((k) => k !== x) : [...l, x]) : l.length === 1 && l[0] === x ? null : [x]);
  }
  protected round(): void {
    this.v().choose(this.of().id, (this.values.value()?.values ?? []).map(([k]) => k).filter((k) => !this.has(k)));
  }
  // time
  private readonly own = signal(false);
  protected readonly time = computed(() => {
    const p = this.value() as { value?: string; count?: number; from?: string } | null;
    if (!p) return this.own() ? 'from' : '';
    return p.value ? `${p.value}${p.count ? `:${p.count}` : ''}` : 'from';
  });
  protected readonly ends = computed<readonly [string, string]>(() => {
    const p = this.value() as { from?: string; to?: string } | null;
    return [p?.from ?? '', p?.to ?? ''];
  });
  protected setTime(t: string): void {
    this.own.set(t === 'from');
    if (t === 'from') return;
    const [value, n] = t.split(':');
    this.v().choose(this.of().id, t ? { value: value!, ...(n ? { count: Number(n) } : {}) } : null);
  }
  protected setEnds(from: string, to: string): void {
    if (from && to && from > to) [from, to] = [to, from];
    this.v().choose(this.of().id, from || to ? { ...(from ? { from } : {}), ...(to ? { to } : {}) } : null);
  }
  // numbers
  protected readonly span = resource({
    params: () => (this.of().kind === 'range' ? { c: this.of().column, s: this.v().d.state() } : undefined),
    loader: async ({ params: { c }, abortSignal }) => {
      const d = this.v().d;
      const h = await d.chart(c[0], [], { kind: 'histogram', y: [{ column: c[1] }], count: 20 }, abortSignal);
      const g = await d.rowsOf(c[0], [{ do: 'group', by: [], values: [{ column: c[1], do: 'min', name: 'a' }, { column: c[1], do: 'max', name: 'b' }] }], { count: 1, stop: abortSignal });
      const [least, most] = [asNumber(g.rows[0]?.[0]), asNumber(g.rows[0]?.[1])];
      const wide = most - least;
      const step = wide > 0 ? 10 ** Math.floor(Math.log10(wide / 50)) : 1;
      return { least, most, step: Math.max(step, 1e-6), edges: h.edges ?? [], counts: h.counts ?? [] };
    },
  });
  protected readonly range = computed<readonly [number, number]>(() => {
    const p = this.value() as { from?: number; to?: number } | null;
    return [p?.from ?? this.span.value()?.least ?? 0, p?.to ?? this.span.value()?.most ?? 0];
  });
  protected readonly bars = computed(() => {
    const s = this.span.value();
    if (!s?.counts.length) return [];
    const [most, w] = [Math.max(...s.counts), 268 / s.counts.length];
    return s.counts.map((n, k) => ({ x: k * w, w: Math.max(1, w - 2), h: (64 * n) / most, on: s.edges[k + 1]! > this.range()[0] && s.edges[k]! <= this.range()[1] }));
  });
  protected setRange(a: number, b: number): void {
    const s = this.span.value()!;
    if (!Number.isFinite(a) || !Number.isFinite(b)) return;
    const [from, to] = a <= b ? [a, b] : [b, a];
    this.v().choose(this.of().id, from <= s.least && to >= s.most ? null : { from, to });
  }
  protected edit(): void {
    void this.shell.window(ChoiceEditor, { v: this.v(), first: this.of() });
  }
}

/** The pane on the right of a page: its choices. */
@Component({
  selector: 'd-choices',
  imports: [ChoiceView, Rows],
  template: `
    @for (c of v().choices(); track c.id) {
      <section class="part"><d-choice [v]="v()" [of]="c" /></section>
    } @empty {
      <section class="part"><p class="mut">This page has no choices.{{ v().u.makes() ? '' : ' "Make" at the top right lets you add one.' }}</p></section>
    }
    @if (sets().length) {
      <section class="part"><h3>Sets of inputs</h3>
        @for (s of sets(); track s.name) {
          <button type="button" class="link" (click)="v().d.tried.set(s.values)">{{ s.name }}</button>
        }
        <button type="button" class="link" (click)="v().d.tried.set({})">now</button>
      </section>
    }
    @if (v().u.makes()) {
      <section class="part"><v-rows [key]="200" [of]="[{ icon: 'add', name: 'Add a choice', go: true, run: add }]" /></section>
    } @else if (v().choices().length) {
      <section class="part"><span class="mut">for this page</span> <button type="button" class="btn" [disabled]="!v().limited()" (click)="v().first()">Clear all</button></section>
    }
  `,
})
export class ChoicesSide {
  readonly v = input.required<PageDraft>();
  private readonly shell = inject(Shell);
  protected readonly sets = computed(() => this.v().d.self()?.text.sets ?? []);
  protected readonly add = (): void => void this.shell.window(ChoiceEditor, { v: this.v(), first: null });
}

@Component({
  selector: 'd-choice-editor',
  imports: [Win, Pick, Choice, Seg, Tick],
  template: `
    <v-win [title]="first() ? 'Choice: ' + (first()!.title ?? first()!.column[1]) : 'New choice'" [width]="620" (closed)="shell.shut()">
      <h3>Column</h3><v-pick name="Column" [of]="columns()" [value]="key()" (valueChange)="key.set($event)" />
      <h3 class="gap">Kind</h3><v-choice name="Kind" [of]="kinds()" [value]="kind()" (valueChange)="picked.set($event)" />
      <h3 class="gap">Title</h3><input #t class="field" aria-label="Title" [value]="title()" (input)="title.set(t.value)" />
      @if (kind() === 'list' || kind() === 'buttons') {
        <h3 class="gap">Reader may take</h3><v-seg name="Reader may take" [of]="[[true, 'one'], [false, 'several']]" [(value)]="single" />
      }
      <h3 class="gap">Counts for</h3><v-seg name="Counts for" [width]="100" [of]="[['one', 'this page'], ['all', 'all pages']]" [(value)]="pages" />
      <div class="gap"><v-tick [value]="begin()" (valueChange)="begin.set($event)" note="what is chosen now is what everybody sees first">Begin with what is chosen now</v-tick></div>
      <h3 class="gap">Reaches</h3>
      @for (b of v().blocks(); track b.id) {
        @if (b.kind !== 'line' && b.kind !== 'text' && b.kind !== 'input') {
          <v-tick [value]="reach(b) && !without().has(b.id)" [off]="!reach(b)" [note]="reach(b) ? '' : 'no link leads to it'" (valueChange)="turn(b.id, $event)">{{ v().titleOf(b) }}</v-tick>
        }
      }
      <ng-container foot>
        @if (first()) {
          <button type="button" class="btn" (click)="drop()">Delete</button>
        }
        <button type="button" class="btn" (click)="shell.shut()">Cancel</button><button type="button" class="btn main" [disabled]="!key()" (click)="done()">Done</button>
      </ng-container>
    </v-win>
  `,
})
export class ChoiceEditor {
  readonly v = input.required<PageDraft>();
  readonly first = input.required<ChoiceOf | null>();
  protected readonly shell = inject(Shell);
  /** Columns of all tables that some block reads. */
  protected readonly columns = computed(() => {
    const d = this.v().d;
    return d.tables().flatMap((t) => t.columns.map((c) => [`${t.name}.${c.name}`, `${c.name}, from ${t.name}`] as const));
  });
  protected readonly key = linkedSignal(() => this.first()?.column.join('.') ?? this.columns()[0]?.[0] ?? '');
  private readonly far = computed<Far>(() => {
    const [t, ...c] = this.key().split('.');
    return [t!, c.join('.')];
  });
  private readonly cls = computed(() => this.v().d.table(this.far()[0])?.columns.find((c) => c.name === this.far()[1])?.type ?? 'text');
  protected readonly picked = linkedSignal<ChoiceOf['kind'] | ''>(() => this.first()?.kind ?? '');
  protected readonly kinds = computed(() => {
    const c = this.cls();
    const all: [ChoiceOf['kind'], string, string][] = [['list', 'List', 'many values, with search'], ['buttons', 'Buttons', 'up to about 7 values, all in sight']];
    if (c === 'date' || c === 'datetime') return [['period', 'Period', 'last 30 days, or from .. to ..'], ...all] as typeof all;
    if (c === 'number') return [['range', 'Range', 'from a number to a number'], ...all] as typeof all;
    return [...all, ['search', 'Search', 'words in a text']] as typeof all;
  });
  protected readonly kind = computed(() => (this.kinds().some(([k]) => k === this.picked()) ? (this.picked() as ChoiceOf['kind']) : this.kinds()[0]![0]));
  protected readonly title = linkedSignal(() => this.first()?.title ?? '');
  protected readonly single = linkedSignal(() => !!this.first()?.single);
  protected readonly pages = linkedSignal<'one' | 'all'>(() => this.first()?.pages ?? 'one');
  protected readonly begin = linkedSignal(() => this.first()?.start !== undefined);
  protected readonly without = linkedSignal<ReadonlySet<number>>(() => new Set(this.v().blocks().filter((b) => this.first() && b.without?.includes(this.first()!.id)).map((b) => b.id)));
  protected reach(b: Block): boolean {
    return this.v().reaches(b, { id: 0, kind: this.kind(), column: this.far() });
  }
  protected turn(id: number, on: boolean): void {
    this.without.update((s) => {
      const n = new Set(s);
      if (on) n.delete(id);
      else n.add(id);
      return n;
    });
  }
  protected drop(): void {
    this.v().noChoice(this.first()!.id);
    this.shell.shut();
  }
  protected done(): void {
    const v = this.v();
    const old = this.first();
    const now = old ? v.chosen()[old.id] : undefined;
    const c = { ...(old ? { id: old.id } : {}), kind: this.kind(), column: this.far(), ...(this.title().trim() ? { title: this.title().trim() } : {}), ...(this.single() ? { single: true } : {}), ...(this.pages() === 'all' ? { pages: 'all' as const } : {}), ...(this.begin() && now !== undefined && old?.kind === this.kind() ? { start: now } : {}) };
    v.choice(c);
    const id = old?.id ?? v.choices().at(-1)!.id;
    for (const b of v.blocks()) {
      const has = !!b.without?.includes(id);
      if (has !== this.without().has(b.id)) v.change(b.id, { without: has ? b.without!.filter((x) => x !== id) : [...(b.without ?? []), id] });
    }
    if (old && old.kind !== this.kind()) v.choose(id, null);
    this.shell.shut();
  }
}

const W = [[3, '3'], [4, '4'], [6, '6'], [8, '8'], [12, '12']] as const;
/** Settings of the chosen block while a page is made: what, how it looks, which lines help. */
@Component({
  selector: 'd-block-side',
  imports: [Seg, Pick, Tick, Rows],
  template: `
    @if (v().block(); as b) {
      @if (b.kind === 'chart') {
        <section class="part"><v-seg name="Settings" [width]="70" [of]="[['chart', 'Chart'], ['look', 'Look'], ['lines', 'Lines']]" [(value)]="tab" /></section>
      }
      @if (b.kind !== 'chart' || tab() === 'chart') {
        <section class="part"><v-rows [key]="90" [of]="rows()" /></section>
        <section class="part"><h3>Width</h3><v-seg name="Width" [width]="44" [of]="widths" [value]="b.width" (valueChange)="v().change(b.id, { width: $event })" /></section>
        @if (b.kind !== 'line' && b.kind !== 'text') {
          <section class="part"><h3>When a mark is chosen elsewhere</h3><v-pick name="When a mark is chosen elsewhere" [of]="[['part', 'show the part'], ['filter', 'show only that'], ['stay', 'stay as it is']]" [value]="b.marks ?? 'part'" (valueChange)="v().change(b.id, { marks: $any($event) })" /></section>
        }
        @if (v().choices().length && b.kind !== 'line') {
          <section class="part"><h3>Follows the choices</h3>
            @for (c of v().choices(); track c.id) {
              <v-tick [value]="v().reaches(b, c) && !b.without?.includes(c.id)" [off]="!v().reaches(b, c)" (valueChange)="follow(b, c.id, $event)">{{ c.title ?? c.column[1] }}</v-tick>
            }
          </section>
        }
        @if (b.kind === 'cross') {
          <section class="part"><h3>Shown as</h3><v-seg name="Shown as" [width]="70" [of]="[['numbers', 'numbers'], ['row', '% of row'], ['all', '% of all']]" [value]="b.cross?.shown ?? 'numbers'" (valueChange)="cross(b, { shown: $any($event) })" /></section>
          <section class="part"><h3>Totals</h3><v-tick [value]="b.cross?.right !== false" (valueChange)="cross(b, { right: $event })">at the right</v-tick><v-tick [value]="b.cross?.below !== false" (valueChange)="cross(b, { below: $event })">below</v-tick><v-tick [value]="!!b.cross?.share" (valueChange)="cross(b, { share: $event })">share of all</v-tick></section>
          <section class="part"><h3>Colours</h3><v-seg name="Colours" [width]="60" [of]="[['none', 'none'], ['scale', 'scale'], ['bar', 'bar']]" [value]="b.cross?.colours ?? 'none'" (valueChange)="cross(b, { colours: $any($event) })" /></section>
          <section class="part"><v-tick [value]="!!b.cross?.closed" (valueChange)="cross(b, { closed: $event })">Closed at first</v-tick>
            <h3 class="gap">Each value shows</h3>
            @for (m of b.values ?? []; track $index; let k = $index) {
              <v-pick [name]="'Value ' + (k + 1) + ' shows'" [of]="shows" [value]="b.cross?.shows?.[k]?.as ?? 'value'" (valueChange)="showAs(b, k, $event)" />
            }
          </section>
        }
        <section class="part"><h3>Place on the page</h3>
          <div class="line"><button type="button" class="btn" (click)="v().move(b.id, 'left')">Left</button><button type="button" class="btn" (click)="v().move(b.id, 'right')">Right</button></div>
          <div class="line"><button type="button" class="btn" (click)="v().move(b.id, 'up')">Up</button><button type="button" class="btn" (click)="v().move(b.id, 'down')">Down</button></div>
          <h3 class="gap">Or before</h3><v-pick name="Before" [of]="others(b)" [value]="0" (valueChange)="$event && v().before(b.id, $event)" />
          <p class="small">Or choose the block, then Alt and arrows.</p>
        </section>
        <section class="part"><button type="button" class="btn" (click)="v().copy(b.id)">Copy</button><button type="button" class="btn" (click)="v().drop(b.id)">Delete</button></section>
      } @else if (tab() === 'look') {
        @let o = b.drawn ?? {};
        <section class="part"><h3>Title</h3><input #t class="field" aria-label="Title" placeholder="made from the rows" [value]="b.title ?? ''" (change)="v().change(b.id, { title: t.value.trim() || undefined })" /></section>
        <section class="part"><h3>Names of the lines</h3><v-seg name="Names of the lines" [width]="70" [of]="[['end', 'at the end'], ['list', 'as a list'], ['none', 'none']]" [value]="o.names ?? 'end'" (valueChange)="draw(b, { names: $event })" /></section>
        @if (series(b); as l) {
          <section class="part"><h3>Colours</h3>
            @for (x of l; track x.name) {
              <div class="line"><i [style]="'width: 12px; height: 12px; border-radius: 3px'" [style.background]="x.colour"></i>{{ x.name }}{{ x.pattern ? ', with a pattern' : '' }}</div>
            }
            <p class="small">The same value has the same colour everywhere.</p>
          </section>
        }
        <section class="part"><h3>Axis at the left</h3>
          <v-tick [value]="o.zero !== false" (valueChange)="draw(b, { zero: $event })" [note]="o.zero === false ? 'the axis does not begin at 0: small changes look large' : ''">begins at 0</v-tick>
          <v-tick [value]="o.grid !== false" (valueChange)="draw(b, { grid: $event })">grid</v-tick><v-tick [value]="!!o.thousands" (valueChange)="draw(b, { thousands: $event })">in thousands</v-tick>
          <div class="line"><span>from</span><input #a class="field" type="number" step="any" aria-label="Axis from" [value]="o.from ?? ''" (change)="draw(b, { from: num(a.value) })" /><span>to</span><input #z class="field" type="number" step="any" aria-label="Axis to" placeholder="by itself" [value]="o.to ?? ''" (change)="draw(b, { to: num(z.value) })" /></div>
        </section>
        <section class="part"><h3>Note below</h3><input #n class="field" aria-label="Note" [value]="o.note ?? ''" (change)="draw(b, { note: n.value.trim() || undefined })" /></section>
        <section class="part"><button type="button" class="link" (click)="same(b)">Use this look for all charts of the page</button><button type="button" class="link" (click)="v().change(b.id, { drawn: undefined })">Back to the first look</button></section>
      } @else {
        @let o = b.drawn ?? {};
        <section class="part"><h3>Lines</h3>
          <v-tick [value]="!!o.mean" (valueChange)="draw(b, { mean: $event })" note="of all that is shown">Mean</v-tick>
          <v-tick [value]="o.goal !== undefined" (valueChange)="draw(b, { goal: $event ? 0 : undefined })">Goal</v-tick>
          @if (o.goal !== undefined) {
            <input #g class="field" type="number" step="any" aria-label="Goal" [value]="o.goal" (change)="draw(b, { goal: num(g.value) ?? 0 })" />
          }
          <v-tick [value]="!!o.trend" (valueChange)="draw(b, { trend: $event })" note="a straight line">Trend</v-tick>
          <v-tick [value]="!!o.band" (valueChange)="draw(b, { band: $event ? [0, 1] : undefined })">Band</v-tick>
          @if (o.band; as z) {
            <div class="line"><input #l class="field" type="number" step="any" aria-label="Band from" [value]="z[0]" (change)="draw(b, { band: [num(l.value) ?? 0, z[1]] })" /><span>to</span><input #h class="field" type="number" step="any" aria-label="Band to" [value]="z[1]" (change)="draw(b, { band: [z[0], num(h.value) ?? 0] })" /></div>
          }
          <v-tick [value]="!!o.moving" (valueChange)="draw(b, { moving: $event ? 3 : undefined })" note="of the last 3">Moving mean</v-tick>
          <v-tick [value]="!!o.median" (valueChange)="draw(b, { median: $event })">Median</v-tick>
          <v-tick [value]="!!o.year" (valueChange)="draw(b, { year: $event })" note="needs more than 12 months">Same months a year ago</v-tick>
          @if (b.chart?.series) {
            <p class="small">These lines are drawn when the chart has one line or one row of columns.</p>
          }
        </section>
        <section class="part"><h3>Words in the chart</h3>
          @for (w of o.said ?? []; track $index; let k = $index) {
            <div class="line"><span class="cut">{{ w.text }}, {{ at(b, w.at) }}</span><button type="button" class="link end" (click)="draw(b, { said: gone(o.said!, k) })">Take out</button></div>
          }
          <button type="button" class="link" (click)="word(b)">Add a word</button>
        </section>
        <section class="part"><h3>Look ahead</h3><v-tick [value]="!!o.ahead" (valueChange)="draw(b, { ahead: $event ? 3 : undefined })" note="Carries the straight line on. It is marked as a guess, never mixed with the numbers.">draw the next ones, pale</v-tick></section>
      }
    }
  `,
})
export class BlockSide {
  readonly v = input.required<PageDraft>();
  private readonly shell = inject(Shell);
  protected readonly widths = W;
  protected readonly tab = signal<'chart' | 'look' | 'lines'>('chart');
  protected readonly shows = [['value', 'the number itself'], ['all', '% of all'], ['row', '% of the row'], ['column', '% of the column'], ['level', '% of the level above'], ['difference', 'difference to the one before'], ['change', 'change in %'], ['running', 'added up'], ['moving', 'moving mean'], ['place', 'place, largest first']] as const;
  protected readonly rows = computed(() => {
    const v = this.v();
    const b = v.block()!;
    const go = (): void => v.edits.set(b);
    const c = b.chart;
    return [
      { name: 'Title', value: v.titleOf(b), run: () => void askText(this.shell, { title: 'Title', value: b.title ?? '', note: 'Empty: made from the settings.', button: 'Take it' }).then((t) => t !== undefined && v.change(b.id, { title: t.trim() || undefined })) },
      ...(c ? [{ name: 'Drawn as', value: c.kind, run: go }, { name: 'Along', value: c.x ? columnOfBy(c.x) + (unitOf(c.x) ? `, ${unitOf(c.x)!.replaceAll('_', ' ')}` : '') : 'nothing', run: go }, { name: 'Colours for', value: c.series ? columnOfBy(c.series) : 'nothing', run: go }] : []),
      ...(b.kind === 'line' ? [] : [{ name: 'Settings', value: 'all of them', go: true, run: go }]),
    ];
  });
  protected num(t: string): number | undefined {
    return t.trim() === '' || !Number.isFinite(Number(t)) ? undefined : Number(t);
  }
  protected draw(b: Block, o: Partial<Record<keyof Drawn, unknown>>): void {
    this.v().change(b.id, { drawn: { ...(b.drawn ?? {}), ...o } as Drawn });
  }
  protected cross(b: Block, o: Partial<NonNullable<Block['cross']>>): void {
    this.v().change(b.id, { cross: { ...(b.cross ?? {}), ...o } });
  }
  protected showAs(b: Block, k: number, as: NonNullable<NonNullable<Block['cross']>['shows']>[number]['as']): void {
    this.cross(b, { shows: (b.values ?? []).map((_, i) => (i === k ? { name: '', as } : (b.cross?.shows?.[i] ?? { name: '', as: 'value' as const }))) });
  }
  protected follow(b: Block, id: number, on: boolean): void {
    this.v().change(b.id, { without: on ? (b.without ?? []).filter((x) => x !== id) : [...(b.without ?? []), id] });
  }
  protected others(b: Block): readonly (readonly [number, string])[] {
    return [[0, 'choose a block'], ...this.v().blocks().filter((x) => x.id !== b.id).map((x) => [x.id, this.v().titleOf(x)] as const)];
  }
  protected series(b: Block): readonly { readonly name: string; readonly colour: string; readonly pattern: number }[] | null {
    if (!b.chart?.series) return null;
    const key = this.v().far(b, columnOfBy(b.chart.series)).join('.');
    const own = this.v().d.self()?.text.colours?.[key];
    return own ? Object.entries(own).map(([name, k]) => ({ name, colour: colourOf(k - 1), pattern: patternOf(k - 1) })) : null;
  }
  protected same(b: Block): void {
    const { said: _, goal: _g, band: _b, note: _n, ...look } = b.drawn ?? {};
    for (const x of this.v().blocks()) if (x.kind === 'chart' && x.id !== b.id) this.v().change(x.id, { drawn: { ...(x.drawn ?? {}), ...look } });
    this.shell.say('All charts of the page look so now', 'Undo', () => this.v().undo());
  }
  protected at(b: Block, x: Val): string {
    return place(x, unitOf(b.chart?.x));
  }
  protected gone<T>(l: readonly T[], k: number): readonly T[] {
    return l.filter((_, i) => i !== k);
  }
  protected async word(b: Block): Promise<void> {
    const r = await this.shell.try(() => this.v().run<{ x?: { values: readonly Val[] } }>(b));
    const xs = r?.answer.x?.values ?? [];
    const where = await askText(this.shell, { title: 'A word in the chart', word: 'At', value: xs.length ? this.at(b, xs[0]!) : '', note: `One of the places along the chart, such as ${xs.slice(0, 3).map((x) => this.at(b, x)).join(', ')}.`, button: 'Next' });
    if (!where) return;
    const x = xs.find((k) => this.at(b, k).toLowerCase() === where.trim().toLowerCase());
    if (x === undefined) return this.shell.say(`${where} is not along this chart`);
    const text = await askText(this.shell, { title: `At ${where}`, word: 'Word', button: 'Add it' });
    if (text) this.draw(b, { said: [...(b.drawn?.said ?? []), { at: x, text }] });
  }
}
