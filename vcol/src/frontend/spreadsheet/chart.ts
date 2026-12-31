import { Component, DestroyRef, ElementRef, computed, inject, input, output, signal } from '@angular/core';
import { ChartOf, Drawing, Drawn, columnOfBy, unitOf } from './model';
import { PlotAsk, inWords, linesOf, plot } from './plot';
import { Look, Val, numberText, place } from './values';

/** What stands under the pointer or the keys. */
export interface Hit {
  readonly x: Val;
  readonly series: Val | undefined;
  readonly value: number;
  readonly event: MouseEvent | KeyboardEvent;
}
/** All forms of charts. Arrow keys go from mark to mark, Enter goes in, a click chooses. */
@Component({
  selector: 'd-chart',
  host: { class: 'chart', '[style.height.px]': 'high()' },
  template: `
    @if (p().names.length) {
      <div class="chart-names">
        @for (n of p().names; track n.name) {
          <span><i [style.background]="n.colour" [class.hatch]="n.pattern > 0"></i>{{ n.name }}</span>
        }
      </div>
    }
    <svg [attr.viewBox]="'0 0 ' + p().wide + ' ' + p().high" [attr.width]="p().wide" [attr.height]="p().high" role="img" tabindex="0" [attr.aria-label]="words()" (pointermove)="over($event)" (pointerleave)="at.set(-1)" (click)="click($event)" (dblclick)="into($event)" (contextmenu)="right($event)" (keydown)="key($event)" (blur)="at.set(-1)">
      <defs><pattern [id]="id" width="6" height="6" patternUnits="userSpaceOnUse" patternTransform="rotate(45)"><rect width="2" height="6" fill="var(--surf)" /></pattern></defs>
      <path class="chart-grid" [attr.d]="p().grid" />
      @for (m of p().marks; track $index) {
        @if (m.at; as c) {
          <circle [attr.cx]="c[0]" [attr.cy]="c[1]" [attr.r]="c[2]" [attr.fill]="m.pale ? 'var(--cho)' : m.fill" [attr.stroke]="m.line ?? 'none'" [attr.stroke-width]="m.wide" [attr.fill-opacity]="m.soft" />
        } @else {
          <path [attr.d]="m.d" [attr.fill]="m.pale ? 'var(--cho)' : (m.fill ?? 'none')" [attr.stroke]="m.line ?? 'none'" [attr.stroke-width]="m.wide" [attr.stroke-dasharray]="m.dash || null" [attr.fill-opacity]="m.fill ? m.soft : null" [attr.stroke-opacity]="m.fill ? null : m.soft" stroke-linejoin="round" />
        }
      }
      <path class="chart-base" [attr.d]="p().base" />
      @if (rod(); as r) {
        <path class="chart-rod" [attr.d]="r" />
      }
      @if (ring(); as r) {
        <path class="chart-ring" [attr.d]="r" />
      }
      @for (w of p().words; track $index) {
        <text [attr.x]="w.x" [attr.y]="w.y" [attr.text-anchor]="w.to ?? 'start'" [attr.class]="w.look ?? ''">{{ w.text }}</text>
      }
    </svg>
    @if (tip(); as t) {
      <div class="chart-tip" [style.left.px]="t.x" [style.top.px]="t.y" role="status">
        <b>{{ t.head }}</b>
        @for (l of t.lines; track $index) {
          <div><i [style.background]="l[2]"></i><span>{{ l[0] }}</span><b>{{ l[1] }}</b></div>
        }
        @if (hint()) {
          <span class="small">{{ hint() }}</span>
        }
      </div>
    }
  `,
})
export class Chart {
  private static no = 0;
  protected readonly id = `hatch${++Chart.no}`;
  readonly of = input.required<Drawing>();
  readonly part = input<Drawing | null>(null);
  readonly chart = input.required<ChartOf>();
  readonly drawn = input<Drawn>({});
  readonly look = input<Look>({});
  readonly title = input('');
  readonly high = input(226);
  readonly hint = input('');
  readonly chosen = input<ReadonlySet<string>>(new Set());
  /** Where a value has its place in the palette, from 1; 0: the order counts. */
  readonly colours = input<(column: string, value: Val) => number>(() => 0);
  readonly picked = output<Hit>();
  readonly entered = output<Hit>();
  readonly menu = output<Hit>();
  readonly pointed = output<number>();
  /** The other way round needs no other question. */
  private readonly turn = (d: Drawing): Drawing => (d.x && this.drawn().turned ? { ...d, x: { ...d.x, values: [...d.x.values].reverse() }, ...(d.series ? { series: d.series.map((s) => ({ ...s, values: [...s.values].reverse() })) } : {}) } : d);
  private readonly data = computed(() => this.turn(this.of()));
  private readonly half = computed(() => (this.part() ? this.turn(this.part()!) : null));
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  private readonly wide = signal(600);
  protected readonly at = signal(-1);
  private readonly spot = signal<readonly [number, number]>([0, 0]);
  protected readonly words = computed(() => inWords(this.data(), this.title(), this.look(), unitOf(this.chart().x), this.chart().series ? columnOfBy(this.chart().series!) : undefined));
  protected readonly p = computed(() => {
    const c = this.chart();
    const column = c.kind === 'pie' && c.x ? columnOfBy(c.x) : c.series ? columnOfBy(c.series) : '';
    const seen = new Map<string, number>();
    const ask: PlotAsk = {
      of: this.data(), part: this.half(), chart: c, drawn: this.drawn(), look: this.look(), wide: this.wide(), high: this.high() - (this.needsNames() ? 24 : 0), chosen: this.chosen(),
      colour: (v, k) => {
        const fixed = column ? this.colours()(column, v) : 0;
        if (fixed) return fixed - 1;
        const key = JSON.stringify(v);
        if (!seen.has(key)) seen.set(key, k);
        return seen.get(key)!;
      },
    };
    return plot(ask);
  });
  private readonly needsNames = computed(() => {
    const [d, c, o] = [this.data(), this.chart(), this.drawn()];
    if (o.names === 'none' || c.kind === 'heatmap') return false;
    const many = (d.series?.length ?? 0) > 1 || (d.fields ?? []).includes('series');
    return many && ((c.kind !== 'line' && c.kind !== 'area') || o.names === 'list' || (d.series?.length ?? 0) > 8);
  });
  constructor() {
    const o = new ResizeObserver(([e]) => e && this.wide.set(Math.max(160, Math.floor(e.contentRect.width))));
    o.observe(this.host);
    inject(DestroyRef).onDestroy(() => o.disconnect());
  }
  /** Marks that stand for something, in the order of the axis. */
  private readonly stops = computed(() => this.p().marks.flatMap((m, k) => (m.said ? [k] : [])));
  private readonly along = computed(() => this.p().places.length > 0 && !this.p().lying && (this.data().series?.length ?? 0) > 0 && ['line', 'area'].includes(this.chart().kind));
  private from(e: MouseEvent): readonly [number, number] {
    const b = (e.currentTarget as Element).getBoundingClientRect();
    return [((e.clientX - b.left) * this.p().wide) / b.width, ((e.clientY - b.top) * this.p().high) / b.height];
  }
  private find(x: number, y: number): number {
    const p = this.p();
    if (this.along()) {
      const [x0, , x1] = p.box;
      if (x < x0 - 6 || x > x1 + 6) return -1;
      return p.places.reduce((a, q, k) => (Math.abs(q - x) < Math.abs(p.places[a]! - x) ? k : a), 0);
    }
    if (p.places.length && !this.data().boxes) {
      // the whole place of a bar can be hit, not only the bar
      const k = p.places.findIndex((q) => Math.abs(q - (p.lying ? y : x)) <= p.half);
      const mine = this.stops().filter((s) => p.marks[s]!.x === k);
      if (mine.length <= 1) return mine[0] ?? -1;
      const hit = mine.filter((s) => this.inside(s, x, y));
      return hit.at(-1) ?? mine[0]!;
    }
    let best = -1;
    let far = 14;
    for (const s of this.stops()) {
      const c = p.marks[s]!.at;
      if (!c) {
        if (this.inside(s, x, y)) best = s;
        continue;
      }
      const d = Math.hypot(c[0] - x, c[1] - y) - c[2];
      if (d < far) (far = d), (best = s);
    }
    return best;
  }
  private inside(mark: number, x: number, y: number): boolean {
    const path = this.host.querySelectorAll<SVGGeometryElement>('svg > path:not([class]), svg > circle')[mark];
    return !!path && path.isPointInFill(new DOMPoint(x, y));
  }
  protected over(e: PointerEvent): void {
    const [x, y] = this.from(e);
    this.spot.set([x, y]);
    this.at.set(this.find(x, y));
    if (this.along()) this.pointed.emit(this.at());
  }
  private hit(event: MouseEvent | KeyboardEvent): Hit | null {
    const k = this.at();
    if (k < 0) return null;
    const d = this.data();
    if (this.along()) {
      const all = linesOf(d, this.drawn());
      const y = this.spot()[1];
      const [, y0, , y1] = this.p().box;
      // the line nearest to the pointer
      const values = all.map((l) => l.values[k]!);
      const max = Math.max(...values.filter((v) => !Number.isNaN(v)));
      const n = all.length === 1 ? 0 : values.reduce((a, v, z) => (Math.abs(v / max - (y1 - y) / (y1 - y0)) < Math.abs(values[a]! / max - (y1 - y) / (y1 - y0)) ? z : a), 0);
      return { x: d.x!.values[k]!, series: this.chart().series ? all[n]!.name : undefined, value: values[n]!, event };
    }
    const m = this.p().marks[k]!;
    if (d.points) return { x: d.points[m.x]![0]!, series: undefined, value: Number(d.points[m.x]![1]), event };
    if (d.boxes) return { x: d.boxes[m.x]![0]!, series: undefined, value: Number(d.boxes[m.x]![3]), event };
    if (d.counts) return { x: d.edges![m.x]!, series: undefined, value: d.counts[m.x]!, event };
    const s = Math.max(0, m.s);
    return { x: d.x!.values[m.x]!, series: this.chart().series ? d.series![s]!.name : undefined, value: Number(d.series![s]!.values[m.x]), event };
  }
  protected click(e: MouseEvent): void {
    if (e.detail > 1) return;
    const h = this.hit(e);
    if (h) this.picked.emit(h);
  }
  protected into(e: MouseEvent): void {
    const h = this.hit(e);
    if (h) this.entered.emit(h);
  }
  protected right(e: MouseEvent): void {
    const h = this.hit(e);
    if (!h) return;
    e.preventDefault();
    e.stopPropagation();
    this.menu.emit(h);
  }
  protected key(e: KeyboardEvent): void {
    const all = this.along() ? this.p().places.map((_, k) => k) : this.stops();
    const now = all.indexOf(this.at());
    const way = { ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1 }[e.key];
    if (way && all.length) {
      const k = all[(now + way + all.length) % all.length]!;
      this.at.set(k);
      const m = this.along() ? null : this.p().marks[k]!;
      const b = m?.at ?? null;
      this.spot.set(b ? [b[0], b[1]] : this.p().lying ? [this.p().box[2] / 2, this.p().places[m!.x] ?? 0] : [this.p().places[m ? m.x : k] ?? 40, 40]);
      if (this.along()) this.pointed.emit(k);
    } else if (e.key === 'Enter' || e.key === ' ') {
      const h = this.hit(e);
      if (!h) return;
      if (e.key === 'Enter') this.entered.emit(h);
      else this.picked.emit(h);
    } else return;
    e.preventDefault();
    e.stopPropagation();
  }
  protected readonly rod = computed(() => {
    const k = this.at();
    if (k < 0 || !this.along()) return '';
    const p = this.p();
    return `M${Math.round(p.places[k]!) + 0.5},${p.box[1]}V${p.box[3]}`;
  });
  protected readonly ring = computed(() => {
    const m = this.at() < 0 || this.along() ? null : this.p().marks[this.at()];
    return m?.d ?? '';
  });
  protected readonly tip = computed(() => {
    const k = this.at();
    if (k < 0) return null;
    const p = this.p();
    const [x, y] = this.spot();
    const spot = { x: x > p.wide - 230 ? Math.max(0, x - 236) : x + 14, y: Math.max(0, y - 20) };
    if (!this.along()) {
      const [head, ...rest] = (p.marks[k]?.said ?? '').split(': ');
      return p.marks[k] ? { ...spot, head: head!, lines: rest.length ? [[rest.join(': '), '', 'transparent'] as const] : [] } : null;
    }
    const d = this.data();
    const xs = d.x!.values;
    const lines = linesOf(d, this.drawn());
    const part = this.part() ? linesOf(this.part()!, this.drawn()) : null;
    const look = this.drawn().shares ? { percent: true, places: 1 } : this.look();
    const say = (v: number | undefined): string => (v === undefined || Number.isNaN(v) ? 'nothing' : `${numberText(v, look)}${look.unit ? ` ${look.unit.trim()}` : ''}`);
    const many = !!this.chart().series || lines.length > 1;
    const c = this.chart().series ? columnOfBy(this.chart().series!) : '';
    const all = lines.map((l, n) => ({ n, v: l.values[k]!, name: many ? place(l.name) : '', colour: ['var(--s1)', 'var(--s4)', 'var(--s3)', 'var(--s2)'][((c && this.colours()(c, l.name)) || n + 1) - 1 & 3]!, part: part?.[n]?.values[k] }));
    if (many) all.sort((a, b) => (Number.isNaN(b.v) ? -Infinity : b.v) - (Number.isNaN(a.v) ? -Infinity : a.v));
    return { ...spot, head: place(xs[k]!, unitOf(this.chart().x), false), lines: all.flatMap((l) => [[l.name, say(l.v), l.colour] as const, ...(l.part === undefined ? [] : [['of that', say(l.part), l.colour] as const])]) };
  });
  /** The picture alone, as a file: colours written out, so that it looks the same everywhere. */
  svg(): string {
    const svg = this.host.querySelector('svg')!;
    const copy = svg.cloneNode(true) as SVGSVGElement;
    const from = [svg, ...svg.querySelectorAll('*')];
    [copy, ...copy.querySelectorAll('*')].forEach((e, k) => {
      const s = getComputedStyle(from[k]!);
      for (const a of ['fill', 'stroke', 'fill-opacity', 'stroke-opacity', 'stroke-width', 'font-family', 'font-size', 'font-weight']) e.setAttribute(a, s.getPropertyValue(a));
      e.removeAttribute('class');
    });
    copy.setAttribute('xmlns', 'http://www.w3.org/2000/svg');
    copy.removeAttribute('tabindex');
    return new XMLSerializer().serializeToString(copy);
  }
}
