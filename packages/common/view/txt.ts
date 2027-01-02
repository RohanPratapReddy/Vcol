import { Component, ElementRef, computed, effect, inject, input, signal, untracked, viewChild } from '@angular/core';
import { copyText, count, later, plural, size } from '../data';
import { Shell } from '../frame/shell';
import { askText } from '../ui/ask';
import { Kv, Tick } from '../ui/parts';
import { messageOf } from '../wire/connection';
import { newLines } from './md';
import { Hit, Source, types } from './source';
import { TextState, Viewed, taste } from './viewed';

/** Up to here the page holds the text itself; larger files are read line by line, as they are looked at. */
const WHOLE = 1 << 20;
const WINDOW = 400;
type Spot = readonly [number, number];
interface Found {
  readonly from: Spot | null;
  readonly to: Spot | null;
  readonly next: Spot | null;
}

export class TxtModel {
  readonly wraps = signal(taste().wraps);
  readonly numbers = signal(true);
  readonly signs = signal(taste().signs);
  readonly text = signal('');
  readonly first = signal(1);
  readonly whole = signal(true);
  readonly goto = signal(0);
  readonly find = signal('');
  readonly letters = signal(false);
  readonly words = signal<{ readonly words: number } | null>(null);
  was = '';
  private static readonly all = new WeakMap<Viewed, TxtModel>();
  static of(v: Viewed): TxtModel {
    let m = TxtModel.all.get(v);
    if (!m) TxtModel.all.set(v, (m = new TxtModel()));
    return m;
  }
}

@Component({
  selector: 'v-txt',
  imports: [Source],
  host: { class: 'sheet', '(keydown)': 'key($event)' },
  template: `
    @if (letters()) {
      <div class="view-main">
        <div class="note" [style]="'flex: none'">
          <b>{{ guessed() }}</b>
          <span>Which letters it was written with is not in the file. Choose the line that reads right.</span>
        </div>
        <div class="gap" [style]="'overflow: auto; flex: 1'">
          @for (t of tries(); track t.as) {
            <button type="button" class="box" [style]="'display: flex; align-items: center; gap: 20px; width: 100%; min-height: 62px; margin-bottom: 8px; padding: 8px 18px'" [class.now]="t.as === picked()" (click)="picked.set(t.as)">
              <span [style]="'width: 176px'"><b class="strong">{{ name(t.as) }}</b></span>
              <span class="cut" [style]="'flex: 1; font-size: 14px'">{{ t.text }}</span>
              <span [class]="t.wrong ? 'mut' : 'grn half'">{{ t.wrong ? t.wrong : 'fits' }}</span>
            </button>
          }
          <h2 [style]="'margin: 18px 0 10px'">When it is saved</h2>
          <label class="tick"><input type="radio" name="as" [checked]="!utf()" (change)="utf.set(false)" /><span>in {{ name(picked()) }}, as before</span></label>
          <label class="tick"><input type="radio" name="as" [checked]="utf()" (change)="utf.set(true)" /><span>in UTF-8 from now on</span></label>
        </div>
      </div>
      <div class="foot">
        <span class="said">Opened only to look</span>
        <button type="button" class="btn" (click)="v().way.set('hex')">As bytes</button>
        <button type="button" class="btn main" [disabled]="!picked()" (click)="readAs()">Read it so</button>
      </div>
    } @else {
      <div class="view-bar">
        <input #f class="field" [style.width.px]="writes() ? 200 : 240" placeholder="Find" aria-label="Find" [value]="m().find()" (input)="m().find.set(f.value); look()" (keydown.enter)="step(1)" />
        @if (writes()) {
          <input #r class="field" [style]="'width: 200px'" placeholder="Replace" aria-label="Replace with" [value]="put()" (input)="put.set(r.value)" />
          <button type="button" class="btn" [disabled]="!hits().length" (click)="replace(false)">This one</button>
          <button type="button" class="btn" [disabled]="!hits().length" (click)="replace(true)">All {{ hits().length || '' }}</button>
          <span class="mut">{{ foundWords() }}</span>
          <span [style]="'flex: 1'"></span>
          <button type="button" class="btn" [disabled]="!v().text.state()?.undo" (click)="undo(true)">Undo</button>
          <button type="button" class="btn" [disabled]="!v().text.state()?.redo" (click)="undo(false)">Redo</button>
        } @else {
          <span class="mut" [style]="'min-width: 46px'">{{ foundWords() }}</span>
          <button type="button" class="btn" [disabled]="!hits().length && !m().find()" (click)="step(-1)">Before</button>
          <button type="button" class="btn" [disabled]="!hits().length && !m().find()" (click)="step(1)">Next</button>
          <label class="tick" [style]="'min-height: 18px; margin-left: 12px'"><input type="checkbox" [checked]="m().letters()" (change)="m().letters.set(!m().letters()); look()" /><span>large and small letters differ</span></label>
        }
      </div>
      <div class="view-main">
        @if (problem()) {
          <p class="wait">{{ problem() }}</p>
        } @else if (m().whole()) {
          <v-source [name]="v().name" [sans]="true" [text]="m().text()" [writes]="writes()" [wraps]="m().wraps()" [numbers]="m().numbers()" [signs]="m().signs()" [hits]="hits()" [now]="at()" [changed]="changed()" (edited)="typed($event)" (undo)="undo($event)" (place)="spot.set($event)" />
        } @else {
          <div #box class="source sans" [style]="'overflow: auto'" tabindex="0" aria-label="Text" (scroll)="scrolled()">
            <div [style]="'position: relative'" [style.height.px]="tall()">
              <div class="source-lines" [style]="'position: absolute; left: 0; right: 0'" [style.top.px]="(m().first() - 1) * 24 * scale()">
                @for (l of rows(); track $index) {
                  <div class="source-line" [class.marked]="hits()[at()]?.line === m().first() + $index" [attr.data-no]="m().first() + $index" (dblclick)="oneLine(m().first() + $index, l)">{{ l }}</div>
                }
              </div>
            </div>
          </div>
        }
      </div>
      <div class="foot">
        <span class="said">{{ writes() ? v().keeper.saves + (m().whole() ? '' : '. Double click a line to change it') : (v().keeper.why() ?? lines()) }}</span>
        @if (writes()) {
          <button type="button" class="btn" [disabled]="!v().text.state()?.changed" (click)="away()">Throw my changes away</button>
          <button type="button" class="btn main" [disabled]="!v().text.state()?.changed" (click)="save()">Save</button>
        } @else {
          <button type="button" class="btn" (click)="copy()">Copy ..</button>
          <button type="button" class="btn main" [disabled]="v().keeper.why() !== null" (click)="v().write(v().text, 'text')">Write</button>
        }
      </div>
    }
  `,
})
export class Txt {
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => TxtModel.of(this.v()));
  protected readonly writes = computed(() => this.v().change());
  protected readonly problem = signal('');
  private readonly filled = signal(false);
  protected readonly put = signal('');
  protected readonly hits = signal<readonly Hit[]>([]);
  protected readonly at = signal(-1);
  protected readonly spot = signal<Spot>([1, 0]);
  protected readonly changed = computed(() => (this.writes() ? newLines(this.m().was, this.m().text()) : new Set<number>()));
  protected readonly rows = signal<readonly string[]>([]);
  private readonly box = viewChild<ElementRef<HTMLElement>>('box');
  private queue: Promise<unknown> = Promise.resolve();
  /** The letters have to be chosen first. */
  protected readonly letters = signal(false);
  protected readonly tries = signal<readonly { readonly as: string; readonly text: string; readonly wrong: string }[]>([]);
  protected readonly picked = signal('');
  protected readonly utf = signal(false);
  private as: string | null = null;
  protected readonly look = later(200, () => void this.search());
  private readonly fetch = later(60, () => void this.window());
  /** Browsers draw no element of more than about 30 million pixels. */
  protected readonly scale = computed(() => Math.min(1, 2e7 / ((this.v().text.state()?.lines ?? 1) * 24)));
  protected readonly tall = computed(() => (this.v().text.state()?.lines ?? 1) * 24 * this.scale());

  constructor() {
    effect(() => {
      this.v();
      untracked(() => void this.load());
    });
    effect(() => {
      const v = this.v();
      const s = v.text.state();
      if (this.letters()) v.tell('These letters are not UTF-8');
      else if (s?.changed) v.tell(`${plural(this.changed().size || 1, 'line')} changed, not saved`);
      else if (this.hits().length) v.tell(`"${this.m().find()}" ${this.at() + 1} of ${this.hits().length}, line ${this.hits()[this.at()]?.line ?? ''}`);
      else if (s) v.tell(`${v.name}: ${this.lines()}`);
    });
    effect(() => {
      const v = this.v();
      if (this.filled() && v.open()) untracked(() => v.change() || void v.writable(v.text, 'text'));
      else if (v.keeper.why() !== null && v.change() && !v.unsaved()) untracked(() => v.change.set(false));
    });
    effect(() => {
      const line = this.m().goto();
      if (line > 0) untracked(() => (this.m().goto.set(0), this.to(line)));
    });
  }

  protected lines(): string {
    const s = this.v().text.state();
    return s ? `${plural(s.lines, 'line')}${s.all ? '' : ' so far, the rest is being counted'}` : '';
  }
  protected foundWords(): string {
    const n = this.hits().length;
    if (!this.m().find()) return '';
    return n ? `${this.at() + 1} of ${count(n)}${this.writes() ? `, line ${this.hits()[this.at()]?.line ?? ''}` : ''}` : 'not there';
  }
  protected name(as: string): string {
    return as.replace(/^(utf|iso|windows|ebcdic|shift|euc)/i, (x) => (/windows|shift/i.test(x) ? x[0]!.toUpperCase() + x.slice(1) : x.toUpperCase()));
  }

  private async load(): Promise<void> {
    const v = this.v();
    try {
      await v.session('text');
      let s = v.text.state()!;
      // plain letters of ASCII are the same in UTF-8: nothing to ask
      if (!s.sure && !this.as && !/^(utf-8|us-ascii|ascii)$/i.test(s.as)) return await this.offer(s);
      for (let k = 0; !s.all && k < 4; k++) s = (await v.text.do<TextState>({ do: 'count' }), v.text.state()!);
      await this.fill();
      void this.counting();
    } catch (e) {
      this.problem.set(messageOf(e));
    }
  }
  /** Goes on counting the lines of a long file while it is looked at. */
  private async counting(): Promise<void> {
    const v = this.v();
    while (v.text.view && !v.text.state()?.all) {
      const r = await this.shell.try(() => v.text.ask<{ lines: number; all: boolean }>({ do: 'count' }));
      if (!r) return;
      v.text.state.update((s) => (s ? { ...s, ...r } : s));
    }
  }
  /** The whole text. Its end is the end of the last line, and how many there are is only known when all are counted. */
  private async all(): Promise<{ readonly text: string }> {
    const t = this.v().text;
    let c: { readonly lines: number; readonly all: boolean };
    do c = await t.ask<{ lines: number; all: boolean }>({ do: 'count' });
    while (!c.all);
    t.state.update((s) => (s ? { ...s, ...c } : s));
    const last = await t.ask<{ rows: readonly { text: string }[] }>({ do: 'lines', line: c.lines, count: 1, wide: WHOLE });
    return t.ask({ do: 'text', from: [1, 0], to: [c.lines, last.rows[0]?.text.length ?? 0] });
  }
  private async fill(): Promise<void> {
    const v = this.v();
    const m = this.m();
    const s = v.text.state()!;
    m.whole.set(s.size <= WHOLE);
    if (!m.whole()) return this.window().then(() => this.filled.set(true));
    const t = await this.all();
    m.was = t.text;
    m.text.set(t.text);
    this.filled.set(true);
    void v.text.ask<{ words: number }>({ do: 'measure' }).then((w) => m.words.set(w), () => undefined);
  }
  private async offer(s: TextState): Promise<void> {
    const v = this.v();
    const names = [...new Set([s.as, ...s.also, 'windows-1252', 'iso-8859-1', 'utf-8', 'shift-jis', 'ebcdic-037'])].slice(0, 8);
    await v.session('hex');
    const all = await v.hex.ask<readonly { as: string; text: string; wrong: number }[]>({ do: 'texts', at: 0, length: 96 });
    const by = new Map(all.map((x) => [x.as, x]));
    this.tries.set(names.flatMap((as) => {
      const x = by.get(as);
      return x ? [{ as, text: x.text, wrong: x.wrong ? plural(x.wrong, 'place') + ' do not fit' : '' }] : [];
    }));
    this.picked.set(s.as);
    this.letters.set(true);
  }
  protected guessed(): string {
    return 'This text is not written in UTF-8.';
  }
  protected async readAs(): Promise<void> {
    await this.shell.try(async () => {
      await this.v().text.do({ do: 'as', as: this.picked() });
      this.as = this.picked();
      this.letters.set(false);
      await this.fill();
    });
  }

  // ---- a file that is not held in the page
  protected scrolled(): void {
    this.fetch();
  }
  private async window(): Promise<void> {
    const m = this.m();
    const b = this.box()?.nativeElement;
    const all = this.v().text.state()?.lines ?? 1;
    const line = Math.max(1, Math.min(all, Math.floor((b?.scrollTop ?? 0) / (24 * this.scale())) + 1 - 40));
    const r = await this.shell.try(() => this.v().text.ask<{ line: number; rows: readonly { text: string; more?: boolean }[] }>({ do: 'lines', line, count: WINDOW }));
    if (!r) return;
    m.first.set(r.line);
    this.rows.set(r.rows.map((x) => x.text + (x.more ? ' ..' : '')));
  }
  private to(line: number): void {
    if (this.m().whole()) this.hits.set([{ line, from: 0, to: 0 }]), this.at.set(0);
    else if (this.box()) this.box()!.nativeElement.scrollTop = (line - 3) * 24 * this.scale();
  }
  protected async oneLine(line: number, text: string): Promise<void> {
    if (!this.writes()) return;
    const now = await askText(this.shell, { title: `Line ${count(line)}`, word: 'Text of this line', value: text, button: 'Take over' });
    if (now === undefined) return;
    await this.shell.try(() => this.v().text.do({ do: 'change', changes: [{ from: [line, 0], to: [line, text.length], text: now }] }));
    await this.window();
  }

  // ---- finding
  private async search(): Promise<void> {
    const find = this.m().find();
    this.at.set(-1);
    this.hits.set([]);
    if (!find) return;
    if (!this.m().whole()) return;
    const fold = (s: string): string => (this.m().letters() ? s : s.toLowerCase());
    const f = fold(find);
    const hits: Hit[] = [];
    fold(this.m().text()).split('\n').forEach((l, k) => {
      for (let at = l.indexOf(f); at >= 0 && hits.length < 10_000; at = l.indexOf(f, at + f.length)) hits.push({ line: k + 1, from: at, to: at + f.length });
    });
    this.hits.set(hits);
    this.at.set(hits.length ? 0 : -1);
  }
  protected async step(way: number): Promise<void> {
    const n = this.hits().length;
    if (this.m().whole()) return void (n && this.at.update((k) => (k + way + n) % n));
    // the engine looks through the file, piece by piece
    const h = this.hits()[0];
    let from: Spot | null = h ? [h.line, way > 0 ? h.to : h.from] : [this.m().first(), 0];
    while (from) {
      const start: Spot = from;
      const r: Found | undefined = await this.shell.try(() => this.v().text.ask<Found>({ do: 'find', find: this.m().find(), from: start, back: way < 0, case: this.m().letters() }));
      if (!r) return;
      if (r.from && r.to) {
        this.hits.set([{ line: r.from[0], from: r.from[1], to: r.to[1] }]);
        this.at.set(0);
        return this.to(r.from[0]);
      }
      from = r.next;
    }
    this.shell.say('Nothing more in this direction');
  }

  // ---- writing
  protected typed(c: { readonly at: number; readonly n: number; readonly text: string; readonly now: string }): void {
    const was = this.m().text();
    const place = (k: number): Spot => {
      const start = was.lastIndexOf('\n', k - 1) + 1;
      return [was.slice(0, start).split('\n').length, k - start];
    };
    const change = { from: place(c.at), to: place(c.at + c.n), text: c.text };
    this.m().text.set(c.now);
    this.queue = this.queue.then(() => this.shell.try(() => this.v().text.do({ do: 'change', changes: [change], typed: c.text.length === 1 })));
  }
  private async again(): Promise<void> {
    if (!this.m().whole()) return this.window();
    const t = await this.all();
    this.m().text.set(t.text);
    void this.search();
  }
  protected undo(back: boolean): void {
    this.queue = this.queue.then(() => this.shell.try(async () => {
      await this.v().text.do({ do: back ? 'undo' : 'redo' });
      await this.again();
    }));
  }
  protected replace(all: boolean): void {
    const h = this.hits()[this.at()];
    if (!h) return;
    const q = all ? { do: 'replace', find: this.m().find(), with: this.put(), case: this.m().letters() } : { do: 'change', changes: [{ from: [h.line, h.from], to: [h.line, h.to], text: this.put() }] };
    this.queue = this.queue.then(() => this.shell.try(async () => {
      await this.v().text.do(q);
      await this.again();
    }));
  }
  protected async save(): Promise<void> {
    await this.queue;
    if (await this.v().save(this.v().text, this.utf() ? { as: 'utf-8' } : {})) this.m().was = this.m().text();
  }
  protected async away(): Promise<void> {
    await this.shell.try(() => this.v().throwAway(this.v().text, 'text'));
    this.v().change.set(false);
    await this.load();
  }
  protected copy(): void {
    const v = this.v();
    this.shell.menu({ clientX: innerWidth - 560, clientY: innerHeight - 160 }, [
      { label: 'Copy the text', icon: 'copy', run: this.m().whole() ? () => copyText(this.m().text()).then(() => this.shell.say('Copied')) : null, why: 'It is too large' },
      { label: 'Take the file out ..', icon: 'unpack', run: v.keeper.takeOut ? () => v.keeper.takeOut!(v) : null },
    ]);
  }
  protected key(e: KeyboardEvent): void {
    if (!(e.ctrlKey || e.metaKey)) return void (this.filled() && !this.writes() && types(e) && this.v().onlyLooks(this.v().text, 'text'));
    if (e.key.toLowerCase() === 's' && this.writes()) void this.save();
    else if (e.key.toLowerCase() === 'g') void askText(this.shell, { title: 'Go to a line', word: 'Line', button: 'Go' }).then((l) => l && this.to(Number(l)));
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}

@Component({
  selector: 'v-txt-side',
  imports: [Kv, Tick],
  template: `
    <section class="part"><h3>As it is written</h3><v-kv [of]="facts()" /></section>
    <section class="part">
      <h3>Shown</h3>
      <v-tick [(value)]="m().wraps">break long lines</v-tick>
      <v-tick [(value)]="m().numbers">numbers of the lines</v-tick>
      <v-tick [(value)]="m().signs">spaces and tabs</v-tick>
    </section>
    <section class="part">
      <h3>Go to</h3>
      <input #l class="field" [style]="'width: 120px'" inputmode="numeric" placeholder="line" aria-label="Go to a line" (keydown.enter)="m().goto.set(+l.value)" />
    </section>
    <section class="part"><p class="small">Long files are read piece by piece. A file of many gigabytes opens as fast as a small one.</p></section>
  `,
})
export class TxtSide {
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => TxtModel.of(this.v()));
  protected readonly facts = computed(() => {
    const s = this.v().text.state();
    if (!s) return [];
    const w = this.m().words();
    return [['Letters', s.as.toUpperCase()], ['Line ends', s.ends.toUpperCase()], ['Last line ends', this.m().text().endsWith('\n') ? 'yes' : 'no'], ['Lines', count(s.lines)], ...(w ? [['Words', count(w.words)] as const] : []), ['Size', size(s.size)]] as const;
  });
}
