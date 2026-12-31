import { Component, ElementRef, booleanAttribute, computed, effect, inject, input, signal, untracked, viewChild } from '@angular/core';
import { copyText, plural } from '../data';
import { Shell } from '../frame/shell';
import { ask, askText } from '../ui/ask';
import { Icon } from '../ui/icon';
import { Pick, Seg } from '../ui/parts';
import { messageOf } from '../wire/connection';
import { MathOf } from './md-draw';
import { difference } from './source';
import { PaperState, Viewed } from './viewed';

export interface Run {
  readonly text?: string;
  readonly b?: boolean;
  readonly i?: boolean;
  readonly u?: boolean;
  readonly s?: boolean;
  readonly up?: boolean;
  readonly down?: boolean;
  readonly caps?: boolean;
  readonly small?: boolean;
  readonly font?: string;
  readonly size?: number;
  readonly colour?: string;
  readonly mark?: string;
  readonly link?: string;
  readonly ins?: boolean;
  readonly del?: boolean;
  readonly picture?: string | null;
  readonly w?: number;
  readonly h?: number;
  readonly alt?: string;
  readonly tex?: string;
  readonly note?: number | string;
  readonly break?: string;
  readonly box?: readonly Piece[];
  readonly other?: string;
}
export interface Piece {
  readonly block: number;
  readonly p?: readonly Run[];
  readonly table?: readonly { readonly cells: readonly { readonly span?: number; readonly down?: number; readonly fill?: string; readonly blocks: readonly Piece[] }[] }[];
  readonly style?: string;
  readonly level?: number;
  readonly align?: 'left' | 'center' | 'right' | 'both';
  readonly list?: string | null;
  readonly depth?: number;
  readonly left?: number;
  readonly right?: number;
  readonly first?: number;
  readonly before?: number;
  readonly after?: number;
  readonly line?: number;
  readonly fill?: string;
  readonly break?: boolean;
}
interface Tree {
  readonly page: { readonly w: number; readonly h: number; readonly top: number; readonly right: number; readonly bottom: number; readonly left: number };
  readonly blocks: readonly Piece[];
  readonly notes: readonly unknown[];
  readonly comments: readonly { readonly id: string; readonly author?: string; readonly date?: string; readonly blocks?: readonly Piece[] }[];
}
interface Answer extends PaperState {
  readonly gone: readonly number[];
  readonly blocks: readonly Piece[];
  readonly after: number;
  readonly now: readonly number[];
}
const long = (r: Run): number => (r.del ? 0 : r.text !== undefined ? r.text.length : r.box ? 0 : 1);
export const textOf = (b: Piece): string => (b.p ?? []).map((r) => (r.del ? '' : (r.text ?? (r.box ? '' : '\ufffc')))).join('');

export class PaperModel {
  readonly tree = signal<Tree | null>(null);
  readonly labels = signal<ReadonlyMap<number, string>>(new Map());
  readonly styles = signal<readonly { readonly id: string; readonly name: string; readonly kind: string }[]>([]);
  /** The cursor and what is chosen, in one paragraph. */
  readonly at = signal<{ readonly block: number; readonly from: number; readonly to: number } | null>(null);
  readonly changed = signal<ReadonlySet<number>>(new Set());
  readonly heads = computed(() => (this.tree()?.blocks ?? []).filter((b) => b.p && b.level !== undefined && b.level > 0).map((b) => ({ block: b.block, level: b.level!, text: textOf(b) })));
  /** How many pages it makes here, and its words: files of other programs do not always say it. */
  readonly pages = signal(0);
  readonly words = computed(() => {
    const of = (l: readonly Piece[]): number => l.reduce((n, b) => n + (b.p ? textOf(b).split(/[\s\ufffc]+/).filter(Boolean).length : 0) + (b.table?.reduce((m, r) => m + r.cells.reduce((k, c) => k + of(c.blocks), 0), 0) ?? 0), 0);
    return of(this.tree()?.blocks ?? []);
  });
  readonly block = computed(() => {
    const at = this.at()?.block;
    const look = (all: readonly Piece[]): Piece | null => {
      for (const b of all) {
        if (b.block === at) return b;
        const x = b.table?.flatMap((r) => r.cells.map((c) => look(c.blocks))).find((y) => y) ?? b.p?.map((r) => (r.box ? look(r.box) : null)).find((y) => y);
        if (x) return x;
      }
      return null;
    };
    return at === undefined ? null : look(this.tree()?.blocks ?? []);
  });
  /** The run at the cursor. */
  readonly run = computed(() => {
    const at = this.at();
    let n = 0;
    for (const r of this.block()?.p ?? []) {
      n += long(r);
      if (at && at.from < n) return r;
    }
    return this.block()?.p?.at(-1) ?? null;
  });
  private static readonly all = new WeakMap<Viewed, PaperModel>();
  static of(v: Viewed): PaperModel {
    let m = PaperModel.all.get(v);
    if (!m) PaperModel.all.set(v, (m = new PaperModel()));
    return m;
  }

  /** What a change answers comes into the document in place of what is gone. */
  take(a: Answer): void {
    const gone = new Set(a.gone);
    this.tree.update((t) => {
      if (!t) return t;
      const at = t.blocks.findIndex((b) => gone.has(b.block));
      const left = t.blocks.filter((b) => !gone.has(b.block));
      const k = at >= 0 ? t.blocks.slice(0, at).filter((b) => !gone.has(b.block)).length : a.after ? left.findIndex((b) => b.block === a.after) + 1 : 0;
      return { ...t, blocks: [...left.slice(0, k), ...a.blocks, ...left.slice(k)] };
    });
    this.changed.update((c) => new Set([...[...c].filter((x) => !gone.has(x)), ...a.now]));
  }
  /** Everything that changes goes one after the other. */
  private queue: Promise<unknown> = Promise.resolve();
  busy = 0;
  change(v: Viewed, shell: Shell, f: () => ({ readonly do: string } & Readonly<Record<string, unknown>>) | null, then?: (a: Answer) => void): void {
    this.busy++;
    this.queue = this.queue.then(() =>
      shell.try(async () => {
        const q = f();
        if (!q) return;
        const a = await v.paper.do<Answer>(q);
        if (a.gone) this.take(a);
        then?.(a);
        if (q.do === 'para' || q.do === 'undo' || q.do === 'redo' || q.do === 'split' || q.do === 'drop') await this.number(v);
      }).finally(() => this.busy--),
    );
  }
  async number(v: Viewed): Promise<void> {
    this.labels.set(new Map(await v.paper.ask<readonly (readonly [number, string])[]>({ do: 'labels' })));
  }
  look(v: Viewed, shell: Shell, set: Readonly<Record<string, unknown>>): void {
    this.change(v, shell, () => {
      const at = this.at();
      if (!at) return null;
      const all = textOf(this.block() ?? { block: 0 }).length;
      return { do: 'look', block: at.block, at: at.to > at.from ? at.from : 0, n: at.to > at.from ? at.to - at.from : all, set };
    }, (a) => this.stay(a));
  }
  para(v: Viewed, shell: Shell, set: Readonly<Record<string, unknown>>): void {
    this.change(v, shell, () => (this.at() ? { do: 'para', block: this.at()!.block, set } : null), (a) => this.stay(a));
  }
  /** The cursor goes along into the paragraph that took the place of the old one. */
  readonly want = signal<{ readonly block: number; readonly from: number; readonly to: number } | null>(null);
  stay(a: Answer, from?: number): void {
    const at = this.at();
    const block = a.now[0];
    if (!at || block === undefined) return;
    const next = { block, from: from ?? at.from, to: from ?? at.to };
    this.at.set(next);
    this.want.set(next);
  }
}

/** Paragraphs and tables as they stand in the file. What is typed goes to the engine, and its answer is drawn. */
@Component({
  selector: 'v-pieces',
  imports: [MathOf],
  host: { '[style.display]': "'contents'" },
  template: `
    @for (b of of(); track b.block) {
      @if (b.table; as t) {
        <table [attr.data-block]="b.block" [class.p-new]="news().has(b.block)" [style.margin-top.px]="news().get(b.block) ?? 0">
          @for (r of t; track $index) {
            <tr>
              @for (c of r.cells; track $index) {
                <td [attr.colspan]="c.span ?? 1" [attr.rowspan]="c.down ?? 1" [style.background]="colour(c.fill)"><v-pieces [of]="c.blocks" [m]="m()" [writes]="writes()" [pictures]="pictures()" [news]="none" /></td>
              }
            </tr>
          }
        </table>
      } @else {
        <p
          [attr.data-block]="b.block" [attr.contenteditable]="writes() ? 'true' : null" [attr.role]="b.level ? 'heading' : null" [attr.aria-level]="b.level || null" [class.now]="m().changed().has(b.block)" [class.p-new]="news().has(b.block)"
          [style.text-align]="b.align === 'both' ? 'justify' : (b.align ?? 'left')" [style.margin-top.pt]="b.before ?? 0" [style.padding-top.px]="news().get(b.block) ?? 0" [style.margin-bottom.pt]="b.after ?? 0" [style.margin-left.pt]="b.left ?? 0" [style.margin-right.pt]="b.right ?? 0" [style.text-indent.pt]="b.first ?? 0"
          [style.line-height]="b.line ?? null" [style.background]="colour(b.fill)" [style.font-size.pt]="b.level ? [0, 16, 13, 12, 11, 11, 11, 11, 11, 11][b.level] : null" [style.font-weight]="b.level ? 700 : null"
        >@if (m().labels().get(b.block); as l) {<span class="label" contenteditable="false">{{ l }}</span>}@for (r of runs(b); track $index) {@if (r.r.text !== undefined) {@if (r.r.del) {<del contenteditable="false">{{ r.r.text }}</del>} @else {<span [attr.data-at]="r.at" [title]="r.r.link ?? ''" [style.font-weight]="r.r.b ? 700 : null" [style.font-style]="r.r.i ? 'italic' : null" [style.text-decoration]="r.r.u || r.r.link || r.r.ins ? 'underline' : r.r.s ? 'line-through' : null" [style.vertical-align]="r.r.up ? 'super' : r.r.down ? 'sub' : null" [style.font-variant]="r.r.small ? 'small-caps' : null" [style.text-transform]="r.r.caps ? 'uppercase' : null" [style.font-family]="r.r.font ?? null" [style.font-size.pt]="r.r.size ?? null" [style.color]="colour(r.r.colour)" [style.background]="r.r.mark ?? null">{{ r.r.text }}</span>}} @else if (r.r.picture !== undefined) {@if (pictures().get(r.r.picture ?? ''); as url) {<img contenteditable="false" [attr.data-at]="r.at" [src]="url" [alt]="r.r.alt ?? ''" [style.width.pt]="r.r.w" [style.height.pt]="r.r.h" />} @else {<span class="outer" contenteditable="false" [attr.data-at]="r.at">{{ r.r.alt || 'a picture that is not shown' }}</span>}} @else if (r.r.tex !== undefined) {<span contenteditable="false" [attr.data-at]="r.at" [vMath]="{ tex: r.r.tex }"></span>} @else if (r.r.note !== undefined) {<sup contenteditable="false" [attr.data-at]="r.at">{{ r.r.note }}</sup>} @else if (r.r.box) {<v-pieces [of]="r.r.box" [m]="m()" [writes]="writes()" [pictures]="pictures()" [news]="none" />} @else {<span contenteditable="false" [attr.data-at]="r.at" [title]="r.r.other ?? ''"></span>}}@if (!runs(b).length) {<br />}</p>
      }
    }
  `,
})
export class Pieces {
  readonly of = input.required<readonly Piece[]>();
  readonly m = input.required<PaperModel>();
  readonly writes = input(false, { transform: booleanAttribute });
  readonly pictures = input<ReadonlyMap<string, string>>(new Map());
  /** Paragraphs that begin a page, and how far down they go for it. */
  readonly news = input<ReadonlyMap<number, number>>(new Map());
  protected readonly none = new Map<number, number>();
  protected colour(c?: string): string | null {
    return c && /^[0-9a-fA-F]{6}$/.test(c) ? `#${c}` : null;
  }
  protected runs(b: Piece): readonly { readonly r: Run; readonly at: number }[] {
    let at = 0;
    return (b.p ?? []).map((r) => {
      const x = { r, at };
      at += long(r);
      return x;
    });
  }
}

@Component({
  selector: 'v-paper',
  imports: [Pieces, Pick, Icon],
  host: { class: 'sheet', '(keydown)': 'key($event)' },
  template: `
    @if (problem()) {
      <p class="wait">{{ problem() }}</p>
    } @else {
      <div class="view-bar">
        @if (writes()) {
          <v-pick name="Style" [of]="styles()" [value]="m().block()?.style ?? ''" (valueChange)="m().para(v(), shell, { style: $event || null })" />
          @for (l of [['b', 'B', 'Bold'], ['i', 'I', 'Italic'], ['u', 'U', 'Underlined']]; track l[0]) {
            <button type="button" class="btn half" [style]="'width: 36px; min-width: 0; padding: 0'" [title]="l[2]" [attr.aria-label]="l[2]" [attr.aria-pressed]="on(l[0]!)" (mousedown)="$event.preventDefault()" (click)="flip(l[0]!)">{{ l[1] }}</button>
          }
          <button type="button" class="btn" [style]="'min-width: 0'" (click)="m().para(v(), shell, { list: m().block()?.list ? null : 'bullet' })">List</button>
          <button type="button" class="btn" [style]="'min-width: 0'" (click)="put('table')">Table</button>
          <button type="button" class="btn" [style]="'min-width: 0'" (click)="put('formula')">Formula</button>
          <button type="button" class="btn" [style]="'min-width: 0'" (click)="put('break')">New page</button>
          <span [style]="'flex: 1'"></span>
          <button type="button" class="btn" [disabled]="!v().paper.state()?.undo" (click)="undo(true)">Undo</button>
          <button type="button" class="btn" [disabled]="!v().paper.state()?.redo" (click)="undo(false)">Redo</button>
        } @else {
          <button type="button" class="sq" aria-label="Page before" (click)="turn(-1)"><v-icon name="prev" /></button>
          <span>Page</span><input #p class="field" [style]="'width: 52px'" aria-label="Page" [value]="page()" (keydown.enter)="to(+p.value)" />
          <span class="mut">of {{ starts().length }}</span>
          <button type="button" class="sq" aria-label="Next page" (click)="turn(1)"><v-icon name="next" /></button>
          <v-pick name="Size" [of]="zooms" [(value)]="zoom" />
          <span [style]="'flex: 1'"></span>
          <input #f class="field" [style]="'width: 240px'" placeholder="Find in the text" aria-label="Find in the text" (keydown.enter)="find(f.value)" />
          <button type="button" class="btn" (click)="find(f.value)">Find</button>
        }
      </div>
      <div class="view-main">
        <div #desk class="desk" [style]="'display: block'" (scroll)="scrolled()">
          <div class="sheets" [style.zoom]="zoom()">
            <div
              #sheet class="paper word" [style.width.pt]="m().tree()?.page?.w ?? 595" [style.min-height.pt]="m().tree()?.page?.h ?? 842" [style.padding]="pads()"
              (beforeinput)="before($event)" (compositionend)="composed()" (keyup)="caret()" (pointerup)="caret()" (paste)="pasted($event)"
            ><v-pieces [of]="m().tree()?.blocks ?? []" [m]="m()" [writes]="writes()" [pictures]="pictures()" [news]="news()" /></div>
          </div>
        </div>
      </div>
      <div class="foot">
        <span class="said">{{ writes() ? v().keeper.saves : (v().keeper.why() ?? v().paper.state()?.why ?? 'Nothing in it is run, nothing is fetched from elsewhere') }}</span>
        @if (writes()) {
          <button type="button" class="btn" [disabled]="!v().paper.state()?.changed" (click)="away()">Throw away</button>
          <button type="button" class="btn main" [disabled]="!v().paper.state()?.changed" (click)="v().save(v().paper)">Save</button>
        } @else {
          <button type="button" class="btn" (click)="v().openIn.set(true)">Open in ..</button>
          <button type="button" class="btn main" [disabled]="v().keeper.why() !== null" (click)="v().write(v().paper, 'docx')">Write</button>
        }
      </div>
    }
  `,
})
export class Paper {
  protected readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => PaperModel.of(this.v()));
  protected readonly writes = computed(() => this.v().change());
  protected readonly problem = signal('');
  protected readonly pictures = signal<ReadonlyMap<string, string>>(new Map());
  protected readonly news = signal<ReadonlyMap<number, number>>(new Map());
  protected readonly starts = signal<readonly number[]>([0]);
  protected readonly page = signal(1);
  protected readonly zoom = signal(1);
  protected readonly zooms = [0.5, 0.75, 1, 1.25, 1.5, 2].map((z) => [z, `${100 * z} %`] as const);
  private readonly sheet = viewChild<ElementRef<HTMLElement>>('sheet');
  private readonly desk = viewChild<ElementRef<HTMLElement>>('desk');
  protected readonly styles = computed(() => [['', 'Text'] as const, ...this.m().styles().filter((s) => /^para/.test(s.kind)).map((s) => [s.id, s.name] as const)]);
  protected readonly pads = computed(() => {
    const p = this.m().tree()?.page;
    return p ? `${p.top}pt ${p.right}pt ${p.bottom}pt ${p.left}pt` : '';
  });

  constructor() {
    effect(() => {
      const v = this.v();
      untracked(() => void this.load(v));
    });
    effect(() => {
      const v = this.v();
      const s = v.paper.state();
      if (s) v.tell(s.changed ? `${plural(this.m().changed().size || 1, 'paragraph')} changed, not saved` : `${v.name}: ${plural(this.starts().length, 'page')}, only looked at`);
    });
    // where a page would end, as far as the letters of this computer say it
    effect(() => {
      this.m().tree();
      this.pictures();
      requestAnimationFrame(() => this.measure());
    });
    effect(() => {
      const w = this.m().want();
      if (!w) return;
      requestAnimationFrame(() => {
        if (this.m().want() === w && !this.m().busy) this.setCaret(w);
      });
    });
  }
  private async load(v: Viewed): Promise<void> {
    try {
      await v.session('docx');
      const t = await v.paper.ask<Tree>({ do: 'tree' });
      this.m().tree.set(t);
      this.m().changed.set(new Set());
      await this.m().number(v);
      this.m().styles.set(await v.paper.ask({ do: 'styles' }));
      const parts = new Set<string>();
      const go = (all: readonly Piece[]): void => {
        for (const b of all) {
          for (const r of b.p ?? []) if (r.picture) parts.add(r.picture); else if (r.box) go(r.box);
          for (const r of b.table ?? []) for (const c of r.cells) go(c.blocks);
        }
      };
      go(t.blocks);
      for (const part of parts) {
        const p = await v.paper.ask<{ type: string; data: string | null }>({ do: 'picture', part }).catch(() => null);
        if (!p?.data || !/^image\/[\w.+-]+$/.test(p.type)) continue;
        const url = URL.createObjectURL(new Blob([Uint8Array.from(atob(p.data), (c) => c.charCodeAt(0))], { type: p.type }));
        v.ends.push(() => URL.revokeObjectURL(url));
        this.pictures.update((m) => new Map(m).set(part, url));
      }
    } catch (e) {
      this.problem.set(messageOf(e));
    }
  }
  private measure(): void {
    const sheet = this.sheet()?.nativeElement;
    const p = this.m().tree()?.page;
    if (!sheet || !p) return;
    const room = ((p.h - p.top - p.bottom) * 96) / 72;
    const news = new Map<number, number>();
    const starts = [0];
    let used = 0;
    let first = true;
    for (const e of sheet.querySelectorAll<HTMLElement>(':scope > v-pieces > [data-block]')) {
      const no = Number(e.dataset['block']);
      const tall = e.offsetHeight - (this.news().get(no) ?? 0) + 8;
      const forced = this.m().tree()!.blocks.find((b) => b.block === no)?.break;
      if (!first && (forced || (used + tall > room && used > 0))) {
        news.set(no, 40);
        starts.push(no);
        used = 0;
      }
      used += tall;
      first = false;
    }
    const same = news.size === this.news().size && [...news.keys()].every((k) => this.news().has(k));
    if (!same) this.news.set(news);
    this.starts.set(starts);
    this.m().pages.set(starts.length);
  }
  private element(block: number): HTMLElement | null {
    return this.sheet()?.nativeElement.querySelector(`[data-block="${block}"]`) ?? null;
  }
  protected scrolled(): void {
    const top = this.desk()!.nativeElement.getBoundingClientRect().top + 80;
    let k = 0;
    this.starts().forEach((b, i) => {
      if (i && (this.element(b)?.getBoundingClientRect().top ?? Infinity) <= top) k = i;
    });
    this.page.set(k + 1);
  }
  protected to(page: number): void {
    const b = this.starts()[page - 1];
    if (b === undefined) return;
    if (b) this.element(b)?.scrollIntoView();
    else this.desk()!.nativeElement.scrollTop = 0;
  }
  protected turn(way: number): void {
    this.to(this.page() + way);
  }
  private last = '';
  private hits: readonly { readonly block: number; readonly at: number; readonly n: number }[] = [];
  private hit = -1;
  protected async find(text: string): Promise<void> {
    if (!text) return;
    if (text !== this.last) {
      this.hits = (await this.shell.try(() => this.v().paper.ask<typeof this.hits>({ do: 'find', find: text }))) ?? [];
      this.last = text;
      this.hit = -1;
    }
    if (!this.hits.length) return this.shell.say('It is not in the text');
    this.hit = (this.hit + 1) % this.hits.length;
    const h = this.hits[this.hit]!;
    this.setCaret({ block: h.block, from: h.at, to: h.at + h.n });
    this.v().tell(`"${text}" ${this.hit + 1} of ${this.hits.length}`);
  }

  // ---- the cursor: places count as the engine does, a picture or a formula is one
  private spot(node: Node, offset: number): { block: number; at: number } | null {
    const e = node instanceof HTMLElement ? node : node.parentElement;
    const p = e?.closest<HTMLElement>('p[data-block]');
    if (!p) return null;
    const r = document.createRange();
    r.selectNodeContents(p);
    r.setEnd(node, offset);
    let at = 0;
    for (const s of p.querySelectorAll<HTMLElement>('[data-at]')) {
      if (!r.intersectsNode(s)) break;
      const start = Number(s.dataset['at']);
      if (s.isContentEditable && s.contains(node)) at = start + (node === s ? (offset ? (s.textContent?.length ?? 0) : 0) : offset);
      else at = start + (s.isContentEditable ? (s.textContent?.length ?? 0) : 1);
    }
    return { block: Number(p.dataset['block']), at };
  }
  protected caret(): void {
    const s = getSelection();
    if (!s?.rangeCount || this.m().busy) return;
    const r = s.getRangeAt(0);
    const a = this.spot(r.startContainer, r.startOffset);
    const b = this.spot(r.endContainer, r.endOffset);
    if (a && b) this.m().at.set({ block: a.block, from: a.at, to: a.block === b.block ? b.at : a.at });
  }
  private setCaret(w: { readonly block: number; readonly from: number; readonly to: number }): void {
    const p = this.element(w.block);
    if (!p) return;
    const find = (at: number): readonly [Node, number] => {
      let last: readonly [Node, number] = [p, 0];
      for (const s of p.querySelectorAll<HTMLElement>('[data-at]')) {
        const start = Number(s.dataset['at']);
        const text = s.isContentEditable || !this.writes() ? s.firstChild : null;
        const n = text?.textContent?.length ?? 1;
        if (at < start) break;
        if (text && at <= start + n) last = [text, at - start];
        else last = [s.parentNode!, [...s.parentNode!.childNodes].indexOf(s) + 1];
        if (at <= start + n) break;
      }
      return last;
    };
    const s = getSelection();
    s?.setBaseAndExtent(...(find(w.from) as [Node, number]), ...(find(w.to) as [Node, number]));
    p.scrollIntoView({ block: 'nearest' });
  }

  // ---- typing
  private write(text: string, gone?: readonly [number, number]): void {
    const m = this.m();
    m.change(this.v(), this.shell, () => {
      const at = m.at();
      if (!at) return null;
      const [from, to] = gone ?? [at.from, at.to];
      m.at.set({ block: at.block, from: from + text.length, to: from + text.length });
      return from === to && !text ? null : { do: 'change', block: at.block, at: from, n: to - from, text };
    }, (a) => m.stay(a));
  }
  protected before(ev: Event): void {
    const e = ev as InputEvent;
    if (e.isComposing || e.inputType === 'insertCompositionText') return;
    e.preventDefault();
    if (!this.m().busy) this.caret();
    const m = this.m();
    const range = e.getTargetRanges()[0];
    switch (e.inputType) {
      case 'insertText': case 'insertReplacementText': return this.write(e.data ?? e.dataTransfer?.getData('text/plain') ?? '');
      case 'insertLineBreak': return this.write('\n');
      case 'insertParagraph':
        return m.change(this.v(), this.shell, () => (m.at() ? { do: 'split', block: m.at()!.block, at: m.at()!.from } : null), (a) => {
          const next = { block: a.now[1] ?? a.now[0]!, from: 0, to: 0 };
          m.at.set(next);
          m.want.set(next);
        });
      case 'formatBold': return this.flip('b');
      case 'formatItalic': return this.flip('i');
      case 'formatUnderline': return this.flip('u');
      case 'historyUndo': return this.undo(true);
      case 'historyRedo': return this.undo(false);
    }
    if (!e.inputType.startsWith('delete') || e.inputType === 'deleteByDrag') return;
    const at = m.at();
    if (!at) return;
    if (at.to > at.from) return this.write('');
    const back = /Backward/.test(e.inputType);
    const a = range && this.spot(range.startContainer, range.startOffset);
    const b = range && this.spot(range.endContainer, range.endOffset);
    if (m.busy || !a || !b || a.block !== b.block) {
      // at the beginning of a paragraph it joins the one before; while something is on its way it goes letter by letter
      if (back && at.from > 0) return m.change(this.v(), this.shell, () => {
        const now = m.at()!;
        if (!now.from) return null;
        m.at.set({ block: now.block, from: now.from - 1, to: now.from - 1 });
        return { do: 'change', block: now.block, at: now.from - 1, n: 1, text: '' };
      }, (x) => m.stay(x));
      return this.join(back);
    }
    if (a.at === b.at) return this.join(back);
    this.write('', [a.at, b.at]);
  }
  private join(back: boolean): void {
    const m = this.m();
    const at = m.at()!;
    const p = this.element(at.block);
    const before = back ? (p?.previousElementSibling as HTMLElement | null) : p;
    if (!before?.matches('p[data-block]') || (!back && !p?.nextElementSibling?.matches('p[data-block]'))) return;
    const block = Number(before.dataset['block']);
    const here = back ? [...before.querySelectorAll<HTMLElement>('[data-at]')].reduce((_, s) => Number(s.dataset['at']) + (s.isContentEditable ? (s.textContent?.length ?? 0) : 1), 0) : at.from;
    m.change(this.v(), this.shell, () => ({ do: 'join', block }), (a) => m.stay(a, here));
  }
  /** Letters that are put together from several keys: the browser wrote them, so what is there now is compared. */
  protected composed(): void {
    const at = this.m().at();
    const p = at && this.element(at.block);
    const b = this.m().block();
    if (!p || !b) return;
    const now = [...p.querySelectorAll<HTMLElement>('[data-at]')].map((s) => (s.isContentEditable ? (s.textContent ?? '') : '\ufffc')).join('');
    const d = difference(textOf(b), now);
    if (d) this.write(d.text, [d.at, d.at + d.n]);
  }
  protected pasted(e: ClipboardEvent): void {
    e.preventDefault();
    this.caret();
    const text = e.clipboardData?.getData('text/plain').replace(/\r\n?/g, '\n').replace(/\n$/, '');
    if (text) this.write(text);
  }
  protected on(k: string): boolean {
    return !!(this.m().run() as Readonly<Record<string, unknown>> | null)?.[k];
  }
  protected flip(k: string): void {
    this.m().look(this.v(), this.shell, { [k]: !this.on(k) });
  }
  protected async put(kind: 'table' | 'formula' | 'break'): Promise<void> {
    const m = this.m();
    const at = m.at()?.block ?? m.tree()?.blocks.at(-1)?.block;
    if (at === undefined) return;
    let more: Readonly<Record<string, unknown>> = {};
    if (kind === 'table') {
      const s = await askText(this.shell, { title: 'New table', word: 'Rows x columns', value: '3 x 3', button: 'Put in' });
      const x = /^\s*(\d+)\s*[x×*, ]\s*(\d+)\s*$/.exec(s ?? '');
      if (!x) return;
      more = { rows: Number(x[1]), cols: Number(x[2]) };
    } else if (kind === 'formula') {
      const tex = await askText(this.shell, { title: 'New formula', word: 'As in a Markdown text', value: '\\frac{a}{b}', button: 'Put in' });
      if (!tex) return;
      more = { tex };
    }
    m.change(this.v(), this.shell, () => ({ do: 'add', block: at, where: 'after', kind, ...more }));
  }
  protected undo(back: boolean): void {
    this.m().change(this.v(), this.shell, () => ({ do: back ? 'undo' : 'redo' }), (a) => this.m().stay(a));
  }
  protected async away(): Promise<void> {
    if ((await ask(this.shell, 'Throw your changes away?', [`${this.v().name} is shown again as it is in the file.`], [['Go on writing'], ['Throw away', true]])) !== 1) return;
    await this.shell.try(() => this.v().throwAway(this.v().paper, 'docx'));
    this.v().change.set(false);
    await this.load(this.v());
  }
  protected key(e: KeyboardEvent): void {
    if (!(e.ctrlKey || e.metaKey) || !this.writes()) return;
    const k = e.key.toLowerCase();
    if (k === 'z' || k === 'y') this.undo(k === 'z' && !e.shiftKey);
    else if (k === 's') void this.v().save(this.v().paper);
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}

@Component({
  selector: 'v-paper-side',
  imports: [Seg],
  template: `
    @if (v().change()) {
      <section class="part">
        <h3>Letters</h3>
        <label class="line"><span class="mut" [style]="'width: 88px'">Font</span><input #f class="field" [style]="'flex: 1; min-width: 0'" placeholder="as in the style" [value]="m().run()?.font ?? ''" (change)="look({ font: f.value.trim() || null })" /></label>
        <label class="line"><span class="mut" [style]="'width: 88px'">Size</span><input #s class="field" [style]="'width: 76px'" inputmode="decimal" [value]="m().run()?.size ?? ''" (change)="look({ size: +s.value || null })" /></label>
        <label class="line"><span class="mut" [style]="'width: 88px'">Colour</span><input #c class="field mono" [style]="'flex: 1; min-width: 0'" placeholder="as in the style" [value]="m().run()?.colour ?? ''" (change)="look({ colour: c.value.replace('#', '').toUpperCase() || null })" /></label>
      </section>
      <section class="part">
        <h3>Paragraph</h3>
        <v-seg name="Where the lines begin" [of]="sides" [width]="60" [value]="m().block()?.align ?? 'left'" (valueChange)="para({ align: $event })" />
        <label class="line gap"><span class="mut" [style]="'width: 88px'">Before</span><input #b class="field" [style]="'width: 76px'" inputmode="decimal" [value]="m().block()?.before ?? 0" (change)="para({ before: +b.value })" /><span class="mut">pt</span></label>
        <label class="line"><span class="mut" [style]="'width: 88px'">Behind</span><input #a class="field" [style]="'width: 76px'" inputmode="decimal" [value]="m().block()?.after ?? 0" (change)="para({ after: +a.value })" /><span class="mut">pt</span></label>
      </section>
      <section class="part"><h3>What saving does</h3><p class="small">Only this paragraph is written anew. All the rest goes into the file byte for byte, also what Vcol does not know.</p></section>
      <section class="part"><h3>Large changes</h3><p class="small">Columns, headers and page frames cannot be changed here. "Open in .." takes the file to a program you have.</p></section>
    } @else {
      <section class="part">
        <h3>Headings</h3>
        <div class="outline">
          @for (h of m().heads(); track h.block) {
            <button type="button" [style.padding-left.px]="8 + 14 * (h.level - 1)" [class.half]="h.level === 1" (click)="show(h.block)">{{ h.text }}</button>
          } @empty {
            <span class="small">None in this text.</span>
          }
        </div>
      </section>
      @if (m().tree()?.comments?.length) {
        <section class="part">
          <h3>Comments</h3>
          @for (c of m().tree()!.comments; track $index) {
            <div [style]="'display: flex; justify-content: space-between; gap: 12px'"><span class="half">{{ c.author }}</span><span class="mut cut">{{ (c.date ?? '').slice(0, 10) }}</span></div>
            <p class="lines" [style]="'margin-bottom: 8px'">{{ words(c.blocks) }}</p>
          }
        </section>
      }
      @if (v().paper.state(); as s) {
        <section class="part">
          <dl class="kv"><dt>Pages</dt><dd>{{ m().pages() || s.pages || '-' }}</dd><dt>Words</dt><dd>{{ s.words || m().words() || '-' }}</dd><dt>Author</dt><dd>{{ s.author || '-' }}</dd><dt>Signed</dt><dd>{{ s.signed ? 'yes' : 'no' }}</dd><dt>Macros</dt><dd [class.amb]="s.macros">{{ s.macros ? 'yes, not run' : 'none' }}</dd></dl>
        </section>
        <section class="part"><h3>Macros</h3><p class="small">If a file has macros, this is said here. They are never run.</p></section>
      }
    }
  `,
})
export class PaperSide {
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => PaperModel.of(this.v()));
  protected readonly sides = [['left', 'Left'], ['center', 'Middle'], ['right', 'Right'], ['both', 'Both']] as const;
  protected look(set: Readonly<Record<string, unknown>>): void {
    this.m().look(this.v(), this.shell, set);
  }
  protected para(set: Readonly<Record<string, unknown>>): void {
    this.m().para(this.v(), this.shell, set);
  }
  protected words(all?: readonly Piece[]): string {
    return (all ?? []).map(textOf).join('\n');
  }
  protected show(block: number): void {
    document.querySelector(`.word [data-block="${block}"]`)?.scrollIntoView({ behavior: 'smooth' });
  }
}

/** Only the words of a document, or of all pages of a PDF. */
@Component({
  selector: 'v-only-words',
  host: { class: 'sheet' },
  template: `
    <div class="view-main"><div class="doc" [style]="'white-space: pre-wrap'">{{ text() }}</div></div>
    <div class="foot"><span class="said">Only the words, without their looks</span><button type="button" class="btn main" (click)="copy()">Copy</button></div>
  `,
})
export class OnlyWords {
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly text = signal('Reading ..');
  constructor() {
    effect(() => {
      const v = this.v();
      const pdf = v.kind() === 'pdf';
      untracked(() => void v.session(pdf ? 'pdf' : 'docx').then(() => (pdf ? v.pdf : v.paper).ask<{ text: string }>({ do: 'text' })).then((t) => this.text.set(t.text), (e: unknown) => this.text.set(messageOf(e))));
    });
  }
  protected copy(): void {
    void copyText(this.text()).then(() => this.shell.say('Copied'));
  }
}
