import { Component, computed, inject, input, linkedSignal, resource, signal, viewChild } from '@angular/core';
import { copyText, count } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { VcolError } from '../../../packages/common/wire/connection';
import type { At } from '../behind';
import { Chart, Hit } from '../chart';
import { Block, By, Column, Drawing, Got, Measure, columnOfBy, dimWord, listOf, measureLook, unitOf } from '../model';
import { inWords } from '../plot';
import { Look, Val, asNumber, numberText, place, shown } from '../values';
import { CrossView } from './cross';
import type { PageDraft } from './page';

interface NumberOf {
  readonly value: Val;
  readonly compare?: Val;
  readonly change?: number | null;
  readonly why?: string;
  readonly line?: Drawing;
}
interface Table2 {
  readonly rows: readonly (readonly Val[])[];
  readonly columns: readonly { readonly name: string; readonly look: Look; readonly cls: Column['type'] }[];
}
/** Texts with # and ##, - and **: a small part of Markdown, always drawn as text. */
function parse(text: string, value: (name: string) => string): readonly { readonly kind: 'h1' | 'h2' | 'li' | 'p'; readonly parts: readonly (readonly [string, boolean])[] }[] {
  return text.split('\n').map((l) => {
    const kind = l.startsWith('## ') ? 'h2' : l.startsWith('# ') ? 'h1' : l.startsWith('- ') ? 'li' : 'p';
    const t = (kind === 'p' ? l : l.replace(/^(#+|-) /, '')).replace(/\{([^}]+)\}/g, (_, n: string) => value(n.trim()));
    return { kind, parts: t.split('**').map((x, k) => [x, k % 2 === 1] as const).filter(([x]) => x) } as const;
  });
}

/** One block of a page. It always says why there is nothing to see, and what helps. */
@Component({
  selector: 'd-block',
  imports: [Chart, CrossView, Icon],
  template: `
    @let x = b();
    @if (x.kind === 'line') {
      <hr [style]="'width: 100%; border: 0; border-top: 1px solid var(--line)'" />
    } @else {
      @if (x.kind !== 'number' && x.kind !== 'text') {
        <h2>{{ heading() }}
          @if (x.kind === 'chart' || x.kind === 'cross' || x.kind === 'sheet') {
            <button type="button" class="sq end" aria-label="What can be done with it" (click)="more($event)"><v-icon name="more" /></button>
          }
        </h2>
      }
      @if (ran.error(); as e) {
        @let f = failed(e);
        <div class="note"><b>{{ f.title }}</b><span>{{ f.why }}</span></div>
        <div class="line gap">
          @if (v().u.makes()) {
            <button type="button" class="link" (click)="v().edits.set(x)">Change it</button><button type="button" class="link" (click)="v().drop(x.id)">Take the block out</button>
          }
          <button type="button" class="link" (click)="ran.reload()">Try again</button>
        </div>
      } @else if (!ran.hasValue()) {
        <div class="wait">still counting .. <button type="button" class="link" (click)="stopped.set(true)">Stop</button></div>
      } @else {
        @let r = ran.value()!;
        @switch (x.kind) {
          @case ('number') {
            @let n = number();
            <button type="button" class="mut" (click)="v().whereFrom(x, [], say(n.value))">{{ heading() }}</button>
            <div><span class="big">{{ bare(n.now) }}</span>&ngsp;<span class="mut">{{ look().unit }}</span></div>
            <p class="mut">{{ n.below }}</p>
            @if (n.line; as l) {
              <d-chart [of]="l" [chart]="{ kind: 'line', x: { column: x.date ?? '', unit: x.line } }" [drawn]="{ names: 'none', ends: false }" [look]="look()" [high]="90" />
            }
          }
          @case ('chart') {
            @if (empty()) {
              <div class="note plain"><b>No rows{{ why() }}</b></div>
              @for (c of set(); track c.id) {
                <button type="button" class="link" (click)="v().choose(c.id, null)">Take {{ v().wordOf(c) }} away</button><br />
              }
            } @else if (table()) {
              <table class="plain">
                <thead><tr>@for (c of asTable().columns; track $index) {<th [style.text-align]="$index ? 'right' : null">{{ c.name }}</th>}</tr></thead>
                <tbody>@for (l of asTable().rows; track $index) {<tr>@for (c of asTable().columns; track $index; let k = $index) {<td [class.num]="k" [style.text-align]="k ? 'right' : null">{{ cell(l[k], c) }}</td>}</tr>}</tbody>
              </table>
            } @else {
              <d-chart #chart [of]="$any(r.answer)" [part]="$any(r.part ?? null)" [chart]="chartOf()" [drawn]="x.drawn ?? {}" [look]="look()" [title]="heading()" [chosen]="chosen()" [colours]="colours" [hint]="v().u.makes() ? '' : 'Enter: go into it'" (picked)="mark($event)" (entered)="into($event)" (menu)="menu($event)" />
              @if (x.drawn?.note) {
                <p class="small">{{ x.drawn!.note }}</p>
              }
              @if ($any(r.answer).all > ($any(r.answer).points?.length ?? 0) && $any(r.answer).points) {
                <p class="small">{{ count($any(r.answer).points.length) }} of {{ count($any(r.answer).all) }} points, taken evenly</p>
              }
            }
          }
          @case ('sheet') {
            <table class="plain">
              <thead><tr>@for (c of rows().columns; track $index) {<th [style.text-align]="c.cls === 'number' ? 'right' : null">{{ c.name }}</th>}</tr></thead>
              <tbody>@for (l of rows().rows; track $index) {<tr>@for (c of rows().columns; track $index; let k = $index) {<td class="cut" [class.num]="c.cls === 'number'" [style.text-align]="c.cls === 'number' ? 'right' : null">{{ cell(l[k], c) }}</td>}</tr>}</tbody>
            </table>
            @if (!rows().rows.length) {
              <p class="mut gap">No rows{{ why() }}</p>
            }
          }
          @case ('cross') { <d-cross [v]="v()" [b]="x" [of]="$any(r.answer)" /> }
          @case ('calculation') {
            <dl class="kv wide">
              @for (l of $any(r.answer).lines; track l.name; let k = $index) {
                <dt>{{ x.lines?.[k]?.title ?? l.name }}</dt><dd [class]="l.error ? 'amb' : 'num'" [title]="l.error ?? ''">{{ l.error || cell(l.value, { look: x.lines?.[k]?.look ?? {} }) }}</dd>
              }
            </dl>
          }
          @case ('input') {
            @if (inputOf(); as i) {
              <div class="line">
                @if (i.text.values; as l) {
                  <select class="field" [attr.aria-label]="heading()" (change)="put(l[$any($event.target).selectedIndex]!)">
                    @for (o of l; track $index) {
                      <option [selected]="o === now()">{{ cell(o, { look: i.text.look ?? {} }) }}</option>
                    }
                  </select>
                } @else if (typeof_(i.text.value) === 'number' && i.text.min !== undefined && i.text.max !== undefined) {
                  <span class="mut">{{ cell(i.text.min, { look: i.text.look ?? {} }) }}</span><input #s type="range" [style]="'flex: 1'" [attr.aria-label]="heading()" [min]="i.text.min" [max]="i.text.max" [step]="i.text.step ?? 'any'" [value]="now()" (change)="put(+s.value)" /><span class="mut">{{ cell(i.text.max, { look: i.text.look ?? {} }) }}</span>
                } @else {
                  <input #s class="field" [type]="typeof_(i.text.value) === 'number' ? 'number' : 'text'" [step]="i.text.step ?? 'any'" [attr.aria-label]="heading()" [value]="now()" (change)="put(typeof_(i.text.value) === 'number' ? +s.value : s.value)" />
                }
                <b class="num">{{ cell(now(), { look: i.text.look ?? {} }) }}</b>
              </div>
              <p class="small">only for you
                @if (now() !== i.text.value) {
                  <button type="button" class="link" (click)="back(i.name)">back to {{ cell(i.text.value, { look: i.text.look ?? {} }) }}</button>
                }
              </p>
            }
          }
          @case ('text') {
            @for (l of words(); track $index) {
              @switch (l.kind) {
                @case ('h1') { <h1>@for (p of l.parts; track $index) {{{ p[0] }}}</h1> }
                @case ('h2') { <h2>@for (p of l.parts; track $index) {{{ p[0] }}}</h2> }
                @default { <p [style]="'min-height: 18px; line-height: 20px'">{{ l.kind === 'li' ? '•  ' : '' }}@for (p of l.parts; track $index) {<span [class.strong]="p[1]">{{ p[0] }}</span>}</p> }
              }
            }
          }
          @case ('whatif') {
            <table class="plain">
              @for (l of results().rows; track $index; let y = $index) {
                <tr>@for (c of l; track $index; let k = $index) {@if (y && k) {<td class="num" [style]="'text-align: right'">{{ c }}</td>} @else {<th [style.text-align]="k ? 'right' : null">{{ c }}</th>}}</tr>
              }
            </table>
          }
          @case ('picture') {
            @if (picture.value(); as p) {
              <img [src]="p" [alt]="heading()" [style]="'max-width: 100%'" />
            } @else {
              <p class="mut">No picture stands in this row.</p>
            }
          }
        }
        @for (n of r.not_reached ?? []; track $index) {
          <p class="small">not changed by {{ choiceName(n.choice) }}: {{ n.why }}</p>
        }
      }
    }
  `,
})
export class BlockView {
  readonly v = input.required<PageDraft>();
  readonly b = input.required<Block>();
  private readonly shell = inject(Shell);
  private readonly drawing = viewChild<Chart>('chart');
  protected readonly count = count;
  protected readonly typeof_ = (x: unknown): string => typeof x;
  protected readonly stopped = signal(false);
  protected readonly table = signal(false);
  protected readonly heading = computed(() => {
    const [v, b] = [this.v(), this.b()];
    const m = v.marks().filter((x) => x.block !== b.id);
    const part = b.kind === 'number' && m.length && b.marks !== 'stay' ? `, ${m.map((x) => place(x.value, x.unit)).join(', ')}` : '';
    const unit = b.kind === 'chart' && this.look().unit ? `, in ${this.look().unit!.trim()}` : '';
    return `${v.titleOf(b)}${unit}${part}`;
  });
  protected readonly look = computed<Look>(() => {
    const [d, b] = [this.v().d, this.b()];
    if (b.kind === 'number') return d.object('summary', b.summary ?? 0)?.text.look ?? {};
    const y = listOf(b.chart?.y)[0];
    if (!y) return {};
    if (!('do' in y || 'summary' in y || 'formula' in y)) return d.look(b.table ?? '', y.column ?? '');
    return { ...measureLook(d, b.table ?? '', y), ...(b.drawn?.look ?? {}) };
  });
  /** Everything the numbers depend on; the same question is not asked twice. */
  protected readonly ran = resource({
    params: () => {
      const v = this.v();
      if (this.stopped()) return undefined;
      return JSON.stringify([this.b().kind === 'line' ? 0 : { ...this.b(), title: 0, width: 0, drawn: 0, about: 0 }, v.chosen(), v.marks(), v.d.tried(), v.d.state(), v.d.revision(), v.choices(), v.unitFor(this.b()) ?? '']);
    },
    loader: async ({ abortSignal }) => {
      const b = this.b();
      if (b.kind === 'line') return { revision: 0, answer: {} as unknown };
      return this.v().run<unknown>(b, { stop: abortSignal });
    },
  });
  protected failed(e: Error): { readonly title: string; readonly why: string } {
    const cause = (e.cause ?? e) as Error;
    const why = cause.message;
    if (cause instanceof VcolError && /memory/i.test(why)) return { title: 'Too much for the memory', why: `${why}\nFilter first, or group by fewer columns.` };
    if (/may not|right|permission/i.test(why)) return { title: 'No right to a table', why: `${why}\nIts numbers appear nowhere on this page. The owner of the file can give you the right.` };
    if (/no (block|step|chart)\b/i.test(why)) return { title: 'A step that this program does not know', why: `This page was made with a newer Vcol. ${why}. The block is not shown, because its numbers could be wrong.` };
    if (/column|table|summary|sheet|input/i.test(why)) return { title: 'Something it needs is gone', why: `${why}\nThe rest of the page works.` };
    return { title: 'It cannot be worked out', why };
  }
  protected say(v: Val | undefined): string {
    return shown(v ?? null, 'number', this.look());
  }
  protected bare(v: Val | undefined): string {
    return shown(v ?? null, 'number', { ...this.look(), unit: undefined } as Look);
  }
  protected cell(v: Val | undefined, c: { readonly look: Look; readonly cls?: Column['type'] }): string {
    return shown(v, c.cls ?? (typeof v === 'number' ? 'number' : undefined), c.look);
  }
  protected choiceName(id: string): string {
    const c = this.v().choices().find((x) => String(x.id) === id);
    return c ? (c.title ?? c.column[1]) : id;
  }
  protected readonly set = computed(() => this.v().choices().filter((c) => this.v().chosen()[c.id] !== undefined && !this.b().without?.includes(c.id)));
  protected readonly why = computed(() => (this.set().length ? ` for ${this.set().map((c) => `${c.title ?? c.column[1]} = ${this.v().wordOf(c)}`).join(' and ')}.` : '.'));

  // ---- a number
  protected readonly number = computed(() => {
    const r = this.ran.value();
    const a = r?.answer as NumberOf;
    const p = r?.part as NumberOf | undefined;
    const x = this.look().percent || /\//.test(this.v().d.object('summary', this.b().summary ?? 0)?.text.formula ?? '');
    let below = this.v().d.object('summary', this.b().summary ?? 0)?.text.about ?? '';
    if (p) {
      const part = asNumber(p.value) / asNumber(a.value);
      // a share of a ratio says nothing
      below = x || !Number.isFinite(part) ? `all: ${this.say(a.value)}` : `of ${this.bare(a.value)}, that is ${numberText(part, { percent: true, places: 1 })}`;
    } else if (typeof a.change === 'number') {
      const by = asNumber(a.value) - asNumber(a.compare);
      below = `${by >= 0 ? '+' : ''}${this.bare(by)} against ${this.b().compare === 'before' ? 'the time before' : 'the others'}, ${a.change >= 0 ? '+' : ''}${numberText(a.change, { percent: true, places: 1 })}`;
    } else if (a.why) below = a.why;
    return { value: a.value, now: p ? p.value : a.value, below, line: a.line };
  });

  // ---- a chart
  protected readonly chartOf = computed(() => {
    const [b, unit] = [this.b(), this.v().unitFor(this.b())];
    return unit && b.chart?.x ? { ...b.chart, x: { ...(typeof b.chart.x === 'string' ? { column: b.chart.x } : b.chart.x), unit } } : b.chart!;
  });
  protected readonly empty = computed(() => {
    const d = this.ran.value()?.answer as Drawing;
    return this.b().kind === 'chart' && !(d.x?.values.length || d.points?.length || d.counts?.length || d.boxes?.length || d.value !== undefined);
  });
  protected readonly colours = (column: string, value: Val): number => this.v().d.colour(...this.v().far(this.b(), column), value);
  protected readonly chosen = computed(() => new Set(this.v().marks().filter((m) => m.block === this.b().id).map((m) => JSON.stringify(m.value))));
  private axis(h: Hit): { readonly by: By; readonly value: Val } | null {
    const c = this.chartOf();
    // on lines the name of the line is what one means; on bars their place
    if (h.series !== undefined && c.series && ['line', 'area', 'radar', 'stacked'].includes(c.kind)) return { by: c.series, value: h.series };
    return c.x ? { by: c.kind === 'histogram' ? { column: columnOfBy(listOf(c.y)[0] as By), step: (this.ran.value()?.answer as Drawing).step } : c.x, value: h.x } : null;
  }
  protected mark(h: Hit): void {
    const c = this.chartOf();
    const a = this.axis(h);
    if (!a || this.v().u.makes() || c.kind === 'scatter' || c.kind === 'bubble') return;
    this.v().mark({ block: this.b().id, column: this.v().far(this.b(), columnOfBy(a.by)), ...(unitOf(a.by) ? { unit: unitOf(a.by)! } : {}), value: a.value }, h.event.ctrlKey || h.event.metaKey);
  }
  private at(h: Hit): readonly At[] {
    const c = this.chartOf();
    return [...(c.x ? [{ by: this.axis({ ...h, series: undefined })!.by, value: h.x }] : []), ...(c.series && h.series !== undefined ? [{ by: c.series, value: h.series }] : [])];
  }
  protected into(h: Hit): void {
    const c = this.chartOf();
    if (c.x && !this.v().u.makes()) this.v().goInto(this.b(), c.x, h.x);
  }
  protected menu(h: Hit): void {
    const at = this.at(h);
    const word = at.map((a) => place(a.value, unitOf(a.by as By))).join(', ');
    this.shell.menu(h.event instanceof MouseEvent ? h.event : { clientX: 300, clientY: 300 }, [
      { label: 'Show the rows', icon: 'rowsv', run: () => this.v().show(this.b(), at, this.say(h.value)) },
      { label: 'Where from?', icon: 'query', run: () => this.v().whereFrom(this.b(), at, this.say(h.value)) },
      { label: `Go into ${word}`, note: 'Enter', icon: 'unfold', line: true, run: () => this.into(h) },
      { label: `Copy ${this.say(h.value)}`, icon: 'copy', run: () => void copyText(String(h.value)) },
    ]);
  }
  protected readonly asTable = computed<Table2>(() => {
    const d = this.ran.value()?.answer as Drawing;
    const [l, u] = [this.look(), unitOf(this.chartOf().x)];
    const x = this.chartOf().x ? dimWord(this.chartOf().x!) : '';
    if (d.series) return { columns: [{ name: x, look: {}, cls: 'text' }, ...d.series.map((s) => ({ name: place(s.name), look: l, cls: 'number' as const }))], rows: (d.x?.values ?? []).map((v, k) => [place(v, u), ...d.series!.map((s) => s.values[k] ?? null)]) };
    if (d.counts) return { columns: [{ name: d.name ?? '', look: {}, cls: 'text' }, { name: 'rows', look: {}, cls: 'number' }], rows: d.counts.map((n, k) => [`${numberText(d.edges![k]!)} to ${numberText(d.edges![k + 1]!)}`, n]) };
    const [names, rows] = d.boxes ? [['', 'smallest', 'quarter', 'median', 'three quarters', 'largest', 'mean', 'rows'], d.boxes] : [d.names ?? [], (d.points ?? []).slice(0, 500)];
    return { columns: names.map((name) => ({ name, look: {}, cls: 'any' as const })), rows };
  });
  protected more(e: MouseEvent): void {
    const [v, b] = [this.v(), this.b()];
    const chart = b.kind === 'chart';
    const text = (): string => {
      const t = chart ? this.asTable() : this.rows();
      return [t.columns.map((c) => c.name), ...t.rows.map((r) => r.map((x) => (x === null ? '' : String(x))))].map((r) => r.join('\t')).join('\n');
    };
    this.shell.menu(e, [
      ...(chart ? [{ label: this.table() ? 'Show as a chart' : 'Show as a table', icon: 'grid' as const, run: () => this.table.update((t) => !t) }, { label: 'Look at it large', icon: 'search' as const, run: () => v.large.set(b.id) }] : []),
      { label: 'Show the rows', icon: 'rowsv', run: () => v.show(b, []) },
      { label: 'Where from?', icon: 'query', run: () => v.whereFrom(b, [], this.heading()) },
      ...(b.kind === 'cross' ? [] : [{ label: 'Copy the numbers', icon: 'copy' as const, line: true, run: () => void copyText(text()).then(() => this.shell.say('Copied')) }]),
      ...(chart ? [{ label: 'Copy as words', icon: 'text' as const, run: () => void copyText(inWords(this.ran.value()?.answer as Drawing, this.heading(), this.look(), unitOf(this.chartOf().x))) }, { label: 'Save as picture', icon: 'pic' as const, run: () => this.savePicture() }] : []),
      ...(v.u.makes() ? [{ label: 'Change', note: 'Enter', icon: 'edit' as const, line: true, run: () => v.edits.set(b) }, { label: 'Take it away', note: 'Del', icon: 'trash' as const, run: () => v.drop(b.id) }] : []),
    ]);
  }
  private savePicture(): void {
    const s = this.drawing()?.svg();
    if (s) saveText(s, `${this.heading().replace(/[^\p{L}\p{N} ]/gu, '')}.svg`, 'image/svg+xml');
  }

  // ---- the others
  protected readonly rows = computed<Table2>(() => {
    const g = (this.ran.value()?.part ?? this.ran.value()?.answer) as Got | undefined;
    const s = this.v().d.object('sheet', this.b().sheet ?? 0);
    return { rows: g?.rows ?? [], columns: (g?.columns ?? []).map((c) => ({ name: c.name, cls: c.type, look: s?.text.look?.[c.name] ?? this.v().d.look(s?.text.table ?? '', c.name) })) };
  });
  protected readonly inputOf = computed(() => this.v().d.object('input', this.b().input ?? 0));
  protected readonly now = linkedSignal<Val>(() => this.v().d.parameters()[this.inputOf()?.name ?? ''] ?? null);
  protected put(v: Val): void {
    const i = this.inputOf()!;
    if (typeof v === 'number' && !Number.isFinite(v)) return;
    this.v().d.tried.update((t) => ({ ...t, [i.name]: v }));
  }
  protected back(name: string): void {
    this.v().d.tried.update(({ [name]: _, ...rest }) => rest);
  }
  protected readonly words = computed(() => {
    const vals = (this.ran.value()?.answer as { values?: Readonly<Record<string, Val>> } | undefined)?.values ?? {};
    const d = this.v().d;
    return parse(this.b().text ?? '', (n) => {
      const o = [...d.summaries(), ...d.inputs()].find((x) => x.name.toLowerCase() === n.toLowerCase());
      return vals[n] === undefined ? `{${n}}` : shown(vals[n], undefined, o?.text.look ?? {});
    });
  });
  /** Head and first column stand in the same table as the results. */
  protected readonly results = computed(() => {
    const b = this.b();
    const got = this.ran.value()?.answer as { rows: { values: readonly Val[] }; columns?: { values: readonly Val[] }; cells: readonly (readonly Val[] | Val)[] };
    const a = { rows: got.rows.values, columns: got.columns?.values, cells: got.cells };
    const d = this.v().d;
    const lookIn = (k?: number): Look => d.object('input', k ?? 0)?.text.look ?? {};
    const out = measureLook(d, b.table ?? '', typeof b.of === 'number' ? { summary: b.of } : (b.of as Measure | undefined));
    const name = (k?: number): string => (d.object('input', k ?? 0) ? d.title(d.object('input', k!)!) : '');
    const line = (c: readonly Val[] | Val): readonly Val[] => (Array.isArray(c) ? (c as readonly Val[]) : [c as Val]);
    return { rows: [[name(b.rows?.input), ...(a.columns?.length ? a.columns.map((c) => `${name(b.columns?.input)} ${shown(c, undefined, lookIn(b.columns?.input))}`) : [this.v().titleOf(b)])], ...a.rows.map((r, k) => [shown(r, undefined, lookIn(b.rows?.input)), ...line(a.cells[k] ?? null).map((c) => shown(c, 'number', out))])] };
  });
  protected readonly picture = resource({
    params: () => (this.b().kind === 'picture' ? (this.ran.value()?.answer as Got | undefined) : undefined),
    loader: ({ params: g }) => {
      const c = g.rows[0]?.[0];
      if (typeof c !== 'string' || !c) return Promise.resolve('');
      const bytes = c.startsWith('\\x') ? Uint8Array.from(c.slice(2).match(/../g) ?? [], (h) => parseInt(h, 16)) : Uint8Array.from(atob(c), (x) => x.charCodeAt(0));
      return Promise.resolve(URL.createObjectURL(new Blob([bytes])));
    },
  });
}
/** Given to the person as a download: the browser asks where it should go. */
export function saveText(text: string, name: string, type: string): void {
  const url = URL.createObjectURL(new Blob([text], { type }));
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  a.click();
  setTimeout(() => URL.revokeObjectURL(url), 10000);
}
