import { Component, DestroyRef, ElementRef, afterRenderEffect, computed, effect, inject, input, model, output, signal, viewChild } from '@angular/core';
import type { Column } from './model';
import { Row, Rows } from './rows';
import type { Edits } from './rows';
import { Cls, Look, Unfit, Val, bare, take } from './values';

export interface Area {
  readonly r0: number;
  readonly c0: number;
  readonly r1: number;
  readonly c1: number;
}
export interface GridCol extends Column {
  readonly look?: Look;
  /** Small, beside the name: the unit, or the table it comes from. */
  readonly note?: string;
  readonly tint?: string;
  readonly fixed?: boolean;
  readonly wide?: number;
}
export interface CellAt {
  readonly row: number;
  readonly col: number;
  readonly value: Val;
  readonly event: MouseEvent | KeyboardEvent;
}
const HIGH = 33;
const wideOf = (c: GridCol): number => c.wide ?? Math.max({ number: 100, logical: 90, date: 120, datetime: 160, text: 140, object: 220, list: 180, any: 140 }[c.type], 34 + (c.name.length + (c.note ? c.note.length + 1 : 0)) * 8);

/**
 * Rows and columns. Only what can be seen is in the page. Arrows, Tab, Page Up and Down, Home and End move; Shift widens; Enter or F2 edits, typing
 * writes over, Escape brings the old value back.
 */
@Component({
  selector: 'd-grid',
  host: { class: 'grid' },
  template: `
    <div #body class="grid-body" role="grid" tabindex="0" [attr.aria-rowcount]="count() + 1" [attr.aria-colcount]="cols().length" [attr.aria-label]="name()" [attr.aria-activedescendant]="active()" (scroll)="moved()" (keydown)="key($event)" (copy)="copies($event)" (cut)="copies($event)" (paste)="pastes($event)">
      <div class="grid-head" role="row" [style.width.px]="wide()">
        <span class="grid-no"></span>
        @for (c of cols(); track c.name; let k = $index) {
          <div role="columnheader" class="grid-th" [class.right]="c.type === 'number'" [class.in]="hasCol(k)" [style.width.px]="widths()[k]" [style.background]="c.tint" (click)="wholeCol($event, k)" (contextmenu)="colMenu.emit({ col: k, event: $event }); $event.preventDefault()">
            <span class="cut">{{ c.name }}</span>
            @if (c.note) {
              <span class="mut">{{ c.note }}</span>
            }
            @if (menus()) {
              <button type="button" tabindex="-1" class="grid-more" [attr.aria-label]="'Menu of ' + c.name" (click)="colMenu.emit({ col: k, event: $event }); $event.stopPropagation()">▾</button>
            }
            <i class="grid-edge" (pointerdown)="drag($event, k)" (click)="$event.stopPropagation()"></i>
          </div>
        }
      </div>
      <div [style.height.px]="from() * high" [style.width.px]="wide()"></div>
      @for (r of seen(); track r.k) {
        <div class="grid-row" role="row" [attr.aria-rowindex]="r.k + 2" [style.width.px]="wide()" [class.new]="r.id < 0" [class.gone]="r.gone">
          <span class="grid-no" role="rowheader" (click)="wholeRow($event, r.k)">{{ r.id < 0 ? '+' : r.k + 1 }}</span>
          @for (c of r.cells; track $index; let k = $index) {
            <span role="gridcell" [id]="id + r.k + '-' + k" class="grid-td {{ c.look }}" [class.in]="inside(r.k, k)" [class.at]="r.k === at()[0] && k === at()[1]" [class.edited]="c.edited" [style.width.px]="widths()[k]" [style.background]="c.ground" (pointerdown)="down($event, r.k, k)" (pointerenter)="drags(r.k, k)" (dblclick)="begin(r.k, k)" (contextmenu)="context($event, r.k, k)">
              @if (c.bar !== null) {
                <i class="grid-bar" [style.width.%]="c.bar * 100"></i>
              }
              <span class="cut">{{ c.text }}</span>
              @if (c.word) {
                <b class="grid-word">{{ c.word }}</b>
              }
            </span>
          }
        </div>
      }
      <div [style.height.px]="(count() - from() - seen().length) * high"></div>
      @if (editing(); as e) {
        <div class="grid-edit" [style.left.px]="e.left" [style.top.px]="e.top" [style.min-width.px]="e.wide">
          @if (e.long) {
            <textarea #ed class="field" [attr.aria-label]="e.name" [value]="e.text" (input)="typed(ed.value)" (keydown)="edKey($event, ed.value)" (blur)="keep(ed.value)"></textarea>
          } @else {
            <input #ed class="field" [class.mono]="e.cls !== 'text'" [type]="e.cls === 'date' ? 'date' : 'text'" [attr.aria-label]="e.name" [attr.list]="e.of.length ? id + 'of' : null" [value]="e.text" (input)="typed(ed.value)" (keydown)="edKey($event, ed.value)" (blur)="keep(ed.value)" />
            <datalist [id]="id + 'of'">
              @for (o of e.of; track $index) {
                <option [value]="o[0]">{{ o[1] }}</option>
              }
            </datalist>
          }
          @if (e.wrong) {
            <span class="note small">{{ e.wrong }}</span>
          }
        </div>
      }
    </div>
  `,
})
export class Grid {
  private static no = 0;
  protected readonly id = `g${++Grid.no}-`;
  protected readonly high = HIGH;
  readonly name = input('');
  readonly rows = input.required<Rows>();
  readonly cols = input.required<readonly GridCol[]>();
  readonly edits = input<Edits | null>(null);
  readonly writes = input(false);
  readonly menus = input(true);
  /** For a column: what may be chosen, with a word beside each. */
  readonly offers = input<(column: string) => Promise<readonly (readonly [string, string])[]>>(() => Promise.resolve([]));
  readonly area = model<Area | null>(null);
  readonly colMenu = output<{ readonly col: number; readonly event: MouseEvent }>();
  readonly cellMenu = output<CellAt>();
  readonly pasted = output<{ readonly text: string; readonly row: number; readonly col: number }>();
  readonly keyed = output<KeyboardEvent>();
  readonly at = signal<readonly [number, number]>([0, 0]);
  private readonly body = viewChild.required<ElementRef<HTMLElement>>('body');
  private readonly ed = viewChild<ElementRef<HTMLInputElement | HTMLTextAreaElement>>('ed');
  private readonly top = signal(0);
  private readonly tall = signal(700);
  private readonly own = signal<Readonly<Record<string, number>>>({});
  private anchor: readonly [number, number] = [0, 0];
  private held = false;
  protected readonly editing = signal<{ readonly row: number; readonly col: number; readonly name: string; readonly cls: Cls; readonly text: string; readonly first: string; readonly long: boolean; readonly left: number; readonly top: number; readonly wide: number; readonly wrong: string; readonly of: readonly (readonly [string, string])[] } | null>(null);
  protected readonly widths = computed(() => this.cols().map((c) => this.own()[c.name] ?? wideOf(c)));
  protected readonly wide = computed(() => 46 + this.widths().reduce((a, b) => a + b, 0));
  readonly count = computed(() => this.rows().total() + (this.edits()?.added().length ?? 0));
  protected readonly from = computed(() => Math.max(0, Math.min(Math.floor(this.top() / HIGH) - 4, this.count() - 1)));
  /** First and last row that can be seen, from 1. */
  readonly span = computed<readonly [number, number]>(() => [Math.min(this.count(), Math.floor(this.top() / HIGH) + 1), Math.min(this.count(), Math.floor((this.top() + this.tall() - 34) / HIGH))]);
  protected readonly active = computed(() => `${this.id}${this.at()[0]}-${this.at()[1]}`);

  protected readonly seen = computed(() => {
    const rows = this.rows();
    rows.state();
    const cols = this.cols();
    const where = new Map(rows.columns().map((c, k) => [c.name, k]));
    const n = Math.min(this.count(), this.from() + Math.ceil(this.tall() / HIGH) + 9);
    return Array.from({ length: Math.max(0, n - this.from()) }, (_, i) => {
      const k = this.from() + i;
      const id = this.idOf(k);
      const row = id >= 0 ? rows.row(k) : null;
      const cells = cols.map((c) => {
        const e = this.edits()?.get(id, c.name);
        const v = e ? e.now : (row?.[where.get(c.name) ?? -1] ?? null);
        const p = id >= 0 ? rows.paint(k, c.name) : null;
        return { text: id >= 0 && !row && !e ? '..' : bare(v, c.type, c.look), edited: !!e, look: this.lookOf(c, v), bar: p?.kind === 'bar' ? Math.max(0, Math.min(1, p.part ?? 0)) : null, ...this.tone(p) };
      });
      return { k, id, gone: this.edits()?.gone().has(id) ?? false, cells };
    });
  });
  constructor() {
    const o = new ResizeObserver(() => this.moved());
    afterRenderEffect(() => o.observe(this.body().nativeElement));
    inject(DestroyRef).onDestroy(() => o.disconnect());
    effect(() => {
      const [r, c] = this.at();
      const n = this.count();
      if (r >= n && n) this.at.set([n - 1, c]);
    });
  }
  private lookOf(c: GridCol, v: Val): string {
    if (c.type === 'number') return typeof v === 'object' && v !== null ? 'right amb' : 'right num';
    return c.type === 'date' || c.type === 'datetime' ? 'num' : c.fixed || c.note?.startsWith('from ') ? 'teal' : c.type === 'text' ? 'grn' : '';
  }
  private tone(p: ReturnType<Rows['paint']>): { readonly ground: string | null; readonly word: string } {
    if (!p || p.kind === 'bar') return { ground: null, word: '' };
    if (p.kind === 'scale' && p.part !== undefined) return { ground: `color-mix(in oklab, var(${p.part < 0 ? '--s2' : '--s1'}) ${Math.round(8 + 42 * Math.min(1, Math.abs(p.part)))}%, var(--surf))`, word: '' };
    const tone = String(p.style?.['tone'] ?? '');
    return { ground: ['grnbg', 'ambbg', 'redbg', 'cho'].includes(tone) ? `var(--${tone})` : null, word: String(p.style?.['word'] ?? '') };
  }
  /** A new row has a number below zero, all others their place. */
  idOf(k: number): number {
    const n = this.rows().total();
    return k < n ? k : (this.edits()?.added()[k - n] ?? k);
  }
  value(k: number, col: number): Val {
    const c = this.cols()[col];
    if (!c) return null;
    const e = this.edits()?.get(this.idOf(k), c.name);
    if (e) return e.now;
    const at = this.rows().columns().findIndex((x) => x.name === c.name);
    return this.idOf(k) < 0 ? null : (this.rows().row(k)?.[at] ?? null);
  }

  protected moved(): void {
    const b = this.body().nativeElement;
    this.top.set(b.scrollTop);
    this.tall.set(b.clientHeight);
  }
  protected hasCol(k: number): boolean {
    const a = this.area();
    return a ? k >= a.c0 && k <= a.c1 : k === this.at()[1];
  }
  protected inside(r: number, c: number): boolean {
    const a = this.area();
    return !!a && r >= a.r0 && r <= a.r1 && c >= a.c0 && c <= a.c1;
  }
  private span2(r: number, c: number): void {
    const [a, b] = this.anchor;
    this.area.set({ r0: Math.min(a, r), c0: Math.min(b, c), r1: Math.max(a, r), c1: Math.max(b, c) });
  }
  go(r: number, c: number, wider = false): void {
    const n = this.count();
    if (!n) return;
    const [y, x] = [Math.max(0, Math.min(n - 1, r)), Math.max(0, Math.min(this.cols().length - 1, c))];
    this.at.set([y, x]);
    if (wider) this.span2(y, x);
    else {
      this.anchor = [y, x];
      this.area.set(null);
    }
    this.show(y, x);
  }
  private show(r: number, c: number): void {
    const b = this.body().nativeElement;
    const y = r * HIGH;
    if (y < b.scrollTop) b.scrollTop = y;
    else if (y + HIGH + 34 > b.scrollTop + b.clientHeight) b.scrollTop = y + HIGH + 34 - b.clientHeight;
    const x = 46 + this.widths().slice(0, c).reduce((p, q) => p + q, 0);
    if (x - 46 < b.scrollLeft) b.scrollLeft = x - 46;
    else if (x + this.widths()[c]! > b.scrollLeft + b.clientWidth) b.scrollLeft = x + this.widths()[c]! - b.clientWidth;
  }
  page(way: 1 | -1): void {
    const b = this.body().nativeElement;
    b.scrollTop += way * (Math.floor(b.clientHeight / HIGH) - 1) * HIGH;
  }
  protected down(e: PointerEvent, r: number, c: number): void {
    if (e.button !== 0) return;
    this.go(r, c, e.shiftKey);
    this.held = true;
    addEventListener('pointerup', () => (this.held = false), { once: true });
  }
  protected drags(r: number, c: number): void {
    if (!this.held) return;
    this.at.set([r, c]);
    this.span2(r, c);
  }
  protected wholeCol(e: MouseEvent, c: number): void {
    if (!e.shiftKey) this.anchor = [0, c];
    this.at.set([0, c]);
    this.area.set({ r0: 0, r1: Math.max(0, this.count() - 1), c0: Math.min(this.anchor[1], c), c1: Math.max(this.anchor[1], c) });
  }
  protected wholeRow(e: MouseEvent, r: number): void {
    if (!e.shiftKey) this.anchor = [r, 0];
    this.at.set([r, 0]);
    this.area.set({ r0: Math.min(this.anchor[0], r), r1: Math.max(this.anchor[0], r), c0: 0, c1: this.cols().length - 1 });
  }
  protected context(e: MouseEvent, r: number, c: number): void {
    e.preventDefault();
    if (!this.inside(r, c)) this.go(r, c);
    this.cellMenu.emit({ row: r, col: c, value: this.value(r, c), event: e });
  }
  protected drag(e: PointerEvent, k: number): void {
    e.preventDefault();
    e.stopPropagation();
    const start = e.clientX - this.widths()[k]!;
    const name = this.cols()[k]!.name;
    const move = (m: PointerEvent): void => this.own.update((o) => ({ ...o, [name]: Math.max(40, Math.min(900, m.clientX - start)) }));
    addEventListener('pointermove', move);
    addEventListener('pointerup', () => removeEventListener('pointermove', move), { once: true });
  }
  /** The chosen area, or the one cell. */
  chosen(): Area {
    const [r, c] = this.at();
    return this.area() ?? { r0: r, c0: c, r1: r, c1: c };
  }
  protected key(e: KeyboardEvent): void {
    if (this.editing()) return;
    const [r, c] = this.at();
    const page = Math.max(1, Math.floor(this.tall() / HIGH) - 2);
    const ctrl = e.ctrlKey || e.metaKey;
    const to: Readonly<Record<string, readonly [number, number]>> = {
      ArrowDown: [ctrl ? this.count() - 1 : r + 1, c], ArrowUp: [ctrl ? 0 : r - 1, c], ArrowLeft: [r, ctrl ? 0 : c - 1], ArrowRight: [r, ctrl ? this.cols().length - 1 : c + 1],
      PageDown: [r + page, c], PageUp: [r - page, c], Home: [ctrl ? 0 : r, 0], End: [ctrl ? this.count() - 1 : r, this.cols().length - 1],
    };
    const go = to[e.key];
    if (go && !e.altKey) this.go(go[0], go[1], e.shiftKey);
    else if (ctrl && e.key === 'a') this.area.set({ r0: 0, c0: 0, r1: Math.max(0, this.count() - 1), c1: this.cols().length - 1 });
    else if (e.key === 'Escape' && this.area()) this.area.set(null);
    else if (e.key === 'Enter' || e.key === 'F2') this.begin(r, c);
    else if (e.key === 'ContextMenu' || (e.shiftKey && e.key === 'F10')) this.cellMenu.emit({ row: r, col: c, value: this.value(r, c), event: e });
    else if (!ctrl && !e.altKey && e.key.length === 1 && this.writes() && e.key !== ' ') this.begin(r, c, e.key);
    else if (e.key === ' ' && this.writes() && this.cols()[c]?.type === 'logical') this.put(r, c, this.value(r, c) === true ? false : true);
    else return this.keyed.emit(e);
    e.preventDefault();
    e.stopPropagation();
  }

  // ---- editing
  begin(r: number, c: number, typed?: string): void {
    const col = this.cols()[c];
    if (!this.writes() || !this.edits() || !col || col.fixed) return;
    const id = this.idOf(r);
    if (id >= 0 && !this.rows().row(r)) return;
    this.go(r, c);
    const v = this.value(r, c);
    const first = v === null ? '' : typeof v === 'object' ? JSON.stringify(v) : v === true ? 'yes' : v === false ? 'no' : String(v);
    const left = 46 + this.widths().slice(0, c).reduce((p, q) => p + q, 0);
    const long = col.type === 'text' && (first.length > 60 || first.includes('\n'));
    // a day is typed into its own field; a letter would be lost there
    this.editing.set({ row: r, col: c, name: col.name, cls: col.type, text: typed !== undefined && col.type !== 'date' ? typed : first, first, long, left, top: 34 + r * HIGH, wide: Math.max(this.widths()[c]!, long ? 320 : 0), wrong: '', of: [] });
    void this.offers()(col.name).then((of) => this.editing.update((e) => (e && e.row === r && e.col === c ? { ...e, of } : e))).catch(() => undefined);
    setTimeout(() => {
      const el = this.ed()?.nativeElement;
      el?.focus();
      if (typed === undefined && el instanceof HTMLInputElement && el.type === 'text') el.select();
    });
  }
  protected typed(text: string): void {
    this.editing.update((e) => e && { ...e, text, wrong: '' });
  }
  /** false: it does not fit, and the editor stays. */
  protected keep(text: string): boolean {
    const e = this.editing();
    if (!e) return true;
    if (text === e.first) return this.shut();
    try {
      const v = take(text, e.cls);
      this.shut();
      this.put(e.row, e.col, v);
      return true;
    } catch (x) {
      if (!(x instanceof Unfit)) throw x;
      this.editing.set({ ...e, text, wrong: x.message });
      return false;
    }
  }
  private shut(): boolean {
    this.editing.set(null);
    this.body().nativeElement.focus({ preventScroll: true });
    return true;
  }
  protected edKey(e: KeyboardEvent, text: string): void {
    e.stopPropagation();
    const long = this.editing()?.long;
    if (e.key === 'Escape') this.shut();
    else if (e.key === 'Tab' || (e.key === 'Enter' && (!long || e.ctrlKey))) {
      const [r, c] = this.at();
      if (this.keep(text)) this.go(...((e.key === 'Tab' ? [r, c + (e.shiftKey ? -1 : 1)] : [r + (e.shiftKey ? -1 : 1), c]) as [number, number]));
    } else if ((e.key === 'ArrowUp' || e.key === 'ArrowDown') && this.editing()?.cls === 'number' && Number.isFinite(Number(text)) && text.trim()) {
      // the last place goes up or down
      const places = (/\.(\d+)$/.exec(text)?.[1] ?? '').length;
      this.typed((Number(text) + (e.key === 'ArrowUp' ? 1 : -1) * 10 ** -places).toFixed(places));
    } else return;
    e.preventDefault();
  }
  put(r: number, c: number, now: Val): void {
    this.fill({ r0: r, c0: c, r1: r, c1: c }, () => now, this.cols()[c]!.name);
  }
  /** Writes into an area, as one step that can be undone at once. Rows must have been read. */
  fill(a: Area, what: (row: number, col: number) => Val | undefined, word: string): void {
    const ed = this.edits();
    if (!ed || !this.writes()) return;
    const read = new Map<number, Row>();
    const cells: { row: number; column: string; old: Val; now: Val }[] = [];
    for (let r = a.r0; r <= a.r1; r++) {
      const id = this.idOf(r);
      const row = id >= 0 ? this.rows().row(r) : [];
      if (!row) continue;
      if (id >= 0) read.set(id, row);
      for (let c = a.c0; c <= a.c1; c++) {
        const now = what(r, c);
        if (now !== undefined && !this.cols()[c]?.fixed) cells.push({ row: id, column: this.cols()[c]!.name, old: this.value(r, c), now });
      }
    }
    ed.put(word, cells, read);
  }
  protected copies(e: ClipboardEvent): void {
    if (this.editing()) return;
    const a = this.chosen();
    if (a.r1 - a.r0 > 5000) return this.keyed.emit(new KeyboardEvent('keydown', { key: 'c', ctrlKey: true }));
    const text: string[] = [];
    for (let r = a.r0; r <= a.r1; r++) text.push(Array.from({ length: a.c1 - a.c0 + 1 }, (_, k) => {
      const v = this.value(r, a.c0 + k);
      const t = v === null ? '' : typeof v === 'object' ? JSON.stringify(v) : String(v);
      return /[\t\n"]/.test(t) ? `"${t.replaceAll('"', '""')}"` : t;
    }).join('\t'));
    e.clipboardData?.setData('text/plain', text.join('\n'));
    e.preventDefault();
    if (e.type === 'cut') this.fill(a, () => null, 'cut cells');
  }
  protected pastes(e: ClipboardEvent): void {
    const text = e.clipboardData?.getData('text/plain');
    if (this.editing() || !text || !this.writes()) return;
    e.preventDefault();
    const a = this.chosen();
    this.pasted.emit({ text, row: a.r0, col: a.c0 });
  }
  focus(): void {
    this.body().nativeElement.focus({ preventScroll: true });
  }
}
