import { Component, ElementRef, booleanAttribute, computed, effect, inject, input, output, resource, signal, untracked, viewChild } from '@angular/core';
import { hex } from './hex-model';
import type { HexState, Session } from './viewed';

interface Rows {
  readonly at: number;
  readonly n: number;
  readonly size: number;
  readonly hex: string;
  readonly text: string;
  readonly kinds: string;
  readonly new: readonly (readonly [number, number])[];
}
export interface Mark {
  readonly from: number;
  readonly to: number;
  readonly look: 'new' | 'lead' | 'in';
}
const ROW = 24;
const TALL = 8_000_000;

/** Bytes in rows. Only what is seen is asked for, so the size of the file does not matter. The bar at the side stands for the whole file; the wheel goes row by row. */
@Component({
  selector: 'v-bytes',
  host: { class: 'bytes', tabindex: '0', role: 'grid', '[attr.aria-label]': 'name()', '[class.fill]': '!rows()', '[style.height.px]': 'rows() ? 35 + 24 * rows() : null', '(keydown)': 'key($event)', '(wheel)': 'wheel($event)' },
  template: `
    <div class="bytes-head" aria-hidden="true">
      <span class="ad">Address</span>
      <span class="by">@for (c of cols(); track c) {<span [class.mid]="c && c % 8 === 0" [style]="'display: inline-block; width: 3ch'">{{ two(c) }}</span>}</span>
      <span class="tx" [style]="'color: inherit'">Letters</span>
    </div>
    <div #body class="bytes-body" [style]="'overflow: hidden'" (pointerdown)="down($event)" (pointermove)="drag($event)">
      @for (r of lines(); track r.at) {
        <div class="bytes-row" role="row">
          <span class="ad">{{ r.ad }}</span>
          <span class="by">@for (b of r.bytes; track b.at) {<span role="gridcell" [attr.data-at]="b.at" [class]="b.look">{{ b.hex }}</span>}@for (e of r.rest; track e) {<span [style]="'visibility: hidden'" [class.mid]="e && e % 8 === 0">00</span>}</span>
          <span class="tx">@for (b of r.bytes; track b.at) {<span [attr.data-at]="b.at" [class]="b.look">{{ b.text }}</span>}</span>
        </div>
      }
      @if (tall() > shown() * 24) {
        <div #bar aria-hidden="true" [style]="'position: absolute; inset: 0 0 0 auto; width: 16px; overflow-y: auto'" (scroll)="barred(bar)"><div [style]="'width: 1px'" [style.height.px]="tall()"></div></div>
      }
    </div>
  `,
})
export class Bytes {
  readonly name = input('Bytes');
  readonly of = input.required<Session<HexState>>();
  readonly per = input<number>(16);
  readonly letters = input('ascii');
  readonly at = input(0);
  readonly chosen = input<readonly [number, number] | null>(null);
  readonly marks = input<readonly Mark[]>([]);
  /** So many rows; 0: as many as there is room for. */
  readonly rows = input(0);
  readonly writes = input(false, { transform: booleanAttribute });
  readonly insert = input(false, { transform: booleanAttribute });
  readonly turn = input(0);
  /** The first row, for two tables that go together. */
  readonly start = input<number | null>(null);
  readonly moved = output<{ readonly at: number; readonly more: boolean }>();
  /** Two digits were typed: one byte. '': the byte is to go. */
  readonly typed = output<{ readonly at: number; readonly hex: string }>();
  readonly scrolled = output<number>();

  protected readonly top = signal(0);
  protected readonly shown = signal(11);
  private readonly half = signal('');
  private readonly body = viewChild.required<ElementRef<HTMLElement>>('body');
  private readonly bar = viewChild<ElementRef<HTMLElement>>('bar');
  private readonly size = computed(() => this.of().state()?.size ?? 0);
  private readonly all = computed(() => Math.max(1, Math.ceil((this.size() + (this.insert() ? 1 : 0)) / this.per())));
  protected readonly tall = computed(() => Math.min(TALL, this.all() * ROW));
  protected readonly cols = computed(() => Array.from({ length: this.per() }, (_, k) => k));
  protected readonly two = (n: number): string => hex(n);
  private own = false;

  private readonly read = resource({
    params: () => (this.of().state() ? { at: this.top() * this.per(), length: (this.shown() + 1) * this.per(), as: this.letters(), turn: this.turn(), s: this.of() } : undefined),
    loader: ({ params: p, abortSignal }) => p.s.ask<Rows>({ do: 'rows', at: p.at, length: p.length, as: p.as }, undefined, abortSignal),
  });
  private last: Rows | null = null;

  protected readonly lines = computed(() => {
    const got = this.read.hasValue() ? (this.last = this.read.value()) : this.last;
    if (!got) return [];
    const per = this.per();
    const h = got.hex.replace(/\s/g, '').toUpperCase();
    const signs = [...got.text];
    const [a, b] = this.chosen() ?? [this.at(), this.at()];
    const marks: readonly Mark[] = [...got.new.map(([at, n]) => ({ from: at, to: at + n - 1, look: 'new' as const })), ...this.marks()];
    const wide = Math.max(8, hex(Math.max(0, this.size() - 1)).length);
    const out = [];
    for (let k = 0; k < Math.min(got.n, this.shown() * per); k += per) {
      const at = got.at + k;
      const n = Math.min(per, got.n - k);
      out.push({
        at,
        ad: hex(at, wide),
        rest: Array.from({ length: per - n }, (_, i) => n + i),
        bytes: Array.from({ length: n }, (_, i) => {
          const p = at + i;
          let look = i && i % 8 === 0 ? 'mid ' : '';
          for (const m of marks) if (p >= m.from && p <= m.to) look += m.look + ' ';
          if (b > a && p >= a && p <= b) look += 'in ';
          if (p === this.at()) look += 'cur';
          return { at: p, hex: p === this.at() && this.half() ? this.half() + '_' : h.slice(2 * (k + i), 2 * (k + i) + 2), text: signs[k + i] ?? '.', look };
        }),
      });
    }
    return out;
  });

  constructor() {
    const host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
    effect((clean) => {
      const n = this.rows();
      if (n) return this.shown.set(n);
      const see = new ResizeObserver(() => this.shown.set(Math.max(1, Math.floor((host.clientHeight - 33) / ROW))));
      see.observe(host);
      clean(() => see.disconnect());
    });
    // the cursor stays in sight
    effect(() => {
      const row = Math.floor(this.at() / this.per());
      const n = this.shown();
      untracked(() => {
        this.half.set('');
        if (row < this.top()) this.to(row);
        else if (row >= this.top() + n) this.to(row - n + 1);
      });
    });
    effect(() => {
      const s = this.start();
      if (s !== null) untracked(() => s !== this.top() && this.to(s, false));
    });
  }

  private to(row: number, say = true): void {
    const t = Math.max(0, Math.min(this.all() - 1, row));
    if (t === this.top()) return;
    this.top.set(t);
    const b = this.bar()?.nativeElement;
    if (b) {
      this.own = true;
      b.scrollTop = (t / Math.max(1, this.all() - this.shown())) * (this.tall() - b.clientHeight);
    }
    if (say) this.scrolled.emit(t);
  }
  protected barred(b: HTMLElement): void {
    if (this.own) return void (this.own = false);
    const t = Math.round((b.scrollTop / Math.max(1, this.tall() - b.clientHeight)) * Math.max(0, this.all() - this.shown()));
    if (t === this.top()) return;
    this.top.set(t);
    this.scrolled.emit(t);
  }
  protected wheel(e: WheelEvent): void {
    if (e.ctrlKey || !e.deltaY) return;
    e.preventDefault();
    const rows = e.deltaMode === 1 ? e.deltaY : e.deltaY / ROW;
    this.to(Math.min(Math.max(0, this.all() - this.shown()), this.top() + (Math.trunc(rows) || Math.sign(rows))));
  }
  private under(e: PointerEvent): number | null {
    const at = (document.elementFromPoint(e.clientX, e.clientY) as HTMLElement | null)?.dataset['at'];
    return at === undefined || !this.body().nativeElement.contains(e.target as Node) ? null : Number(at);
  }
  protected down(e: PointerEvent): void {
    const at = e.button === 0 ? this.under(e) : null;
    if (at !== null) this.moved.emit({ at, more: e.shiftKey });
  }
  protected drag(e: PointerEvent): void {
    if (!(e.buttons & 1)) return;
    const at = this.under(e);
    if (at !== null && at !== this.at()) {
      getSelection()?.removeAllRanges();
      this.moved.emit({ at, more: true });
    }
  }
  protected key(e: KeyboardEvent): void {
    const per = this.per();
    const at = this.at();
    const end = Math.max(0, this.size() - (this.insert() ? 0 : 1));
    const ctrl = e.ctrlKey || e.metaKey;
    const page = Math.max(1, this.shown() - 1) * per;
    const row = at - (at % per);
    const to: Readonly<Record<string, number>> = { ArrowLeft: at - 1, ArrowRight: at + 1, ArrowUp: at - per, ArrowDown: at + per, PageUp: at - page, PageDown: at + page, Home: ctrl ? 0 : row, End: ctrl ? end : row + per - 1 };
    const t = to[e.key];
    if (t !== undefined && !e.altKey) this.moved.emit({ at: Math.max(0, Math.min(end, t)), more: e.shiftKey });
    else if (this.writes() && !ctrl && !e.altKey && /^[0-9a-fA-F]$/.test(e.key)) {
      const d = this.half() + e.key.toUpperCase();
      if (d.length < 2) this.half.set(d);
      else {
        this.half.set('');
        this.typed.emit({ at, hex: d });
      }
    } else if (this.writes() && this.half() && (e.key === 'Escape' || e.key === 'Backspace')) this.half.set('');
    else if (this.writes() && this.insert() && e.key === 'Delete' && at < this.size()) this.typed.emit({ at, hex: '' });
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
