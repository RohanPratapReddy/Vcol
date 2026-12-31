import { Component, ElementRef, booleanAttribute, computed, effect, inject, input, resource, signal, untracked, viewChild } from '@angular/core';
import { later, plural, size } from '../data';
import { Shell } from '../frame/shell';
import { ask } from '../ui/ask';
import { Icon } from '../ui/icon';
import { Kv, Pick, Seg } from '../ui/parts';
import { CODE, VcolError, messageOf } from '../wire/connection';
import { PdfState, Viewed } from './viewed';

type Quad = readonly number[];
interface Span {
  readonly text: string;
  readonly x: number;
  readonly y: number;
  readonly w: number;
  readonly h: number;
  readonly angle?: number;
}
export interface Field {
  readonly id: string | number;
  readonly name: string;
  readonly kind: 'text' | 'check' | 'radio' | 'choice' | 'button' | 'sign';
  readonly value: string | boolean | null;
  readonly options?: readonly string[];
  readonly page: number;
  readonly x: number;
  readonly y: number;
  readonly w: number;
  readonly h: number;
  readonly readonly?: boolean;
  readonly lines?: boolean;
}
export interface Note {
  readonly id: string | number;
  readonly kind: string;
  readonly page: number;
  readonly x: number;
  readonly y: number;
  readonly w: number;
  readonly h: number;
  readonly text: string;
  readonly author?: string;
  readonly mine?: boolean;
}
interface Drawn {
  readonly page: number;
  readonly w: number;
  readonly h: number;
  readonly svg: string;
  readonly spans: readonly Span[];
  readonly links: readonly { readonly x: number; readonly y: number; readonly w: number; readonly h: number; readonly url?: string; readonly page?: number }[];
  readonly fields: readonly Field[];
  readonly missing: readonly string[];
}
interface Hit {
  readonly page: number;
  readonly quads: readonly Quad[];
}
export type Pen = 'highlight' | 'underline' | 'strike' | 'note' | 'write' | 'ink';
export const INKS = ['FFE58A', 'CFE3FF', 'CDEBC4', 'F6CFE0'] as const;

export class PdfModel {
  readonly sizes = signal<readonly (readonly [number, number])[]>([]);
  readonly page = signal(1);
  /** 0: as large as there is room for. */
  readonly zoom = signal(1);
  readonly pen = signal<Pen>('highlight');
  readonly ink = signal<string>(INKS[0]);
  readonly fields = signal<readonly Field[]>([]);
  readonly notes = signal<readonly Note[]>([]);
  readonly outline = signal<readonly { readonly title: string; readonly page: number; readonly depth: number }[]>([]);
  readonly hits = signal<readonly Hit[]>([]);
  readonly hit = signal(-1);
  readonly chosen = signal<string | number | null>(null);
  readonly field = signal<string | number | null>(null);
  readonly showFields = signal(true);
  readonly pages = signal(false);
  readonly missing = signal<readonly string[]>([]);
  /** Counts up when the pages are others than before. */
  readonly turn = signal(0);
  readonly want = signal(0);
  private readonly drawn = new Map<string, Promise<{ readonly url: string; readonly d: Drawn }>>();
  private static readonly all = new WeakMap<Viewed, PdfModel>();
  static of(v: Viewed): PdfModel {
    let m = PdfModel.all.get(v);
    if (!m) {
      PdfModel.all.set(v, (m = new PdfModel()));
      const own = m;
      v.ends.push(() => own.forget());
    }
    return m;
  }
  /** A page as a picture. As a picture nothing in it can run or fetch anything. */
  draw(v: Viewed, page: number): Promise<{ readonly url: string; readonly d: Drawn }> {
    const key = `${this.turn()}:${page}`;
    let p = this.drawn.get(key);
    if (!p) {
      p = v.pdf.ask<Drawn>({ do: 'page', page }).then((d) => ({ url: URL.createObjectURL(new Blob([d.svg], { type: 'image/svg+xml' })), d: { ...d, svg: '' } }));
      p.catch(() => this.drawn.delete(key));
      this.drawn.set(key, p);
      if (this.drawn.size > 60) this.drop([...this.drawn.keys()][0]!);
    }
    return p;
  }
  private drop(key: string): void {
    void this.drawn.get(key)?.then((x) => setTimeout(() => URL.revokeObjectURL(x.url), 2000), () => undefined);
    this.drawn.delete(key);
  }
  forget(): void {
    for (const k of [...this.drawn.keys()]) this.drop(k);
  }
  async begin(v: Viewed): Promise<void> {
    this.sizes.set(await v.pdf.ask({ do: 'sizes' }));
    this.outline.set(await v.pdf.ask({ do: 'outline' }));
    await this.again(v);
  }
  private async again(v: Viewed): Promise<void> {
    this.notes.set(await v.pdf.ask({ do: 'notes' }));
    this.fields.set(v.pdf.state()?.form ? await v.pdf.ask({ do: 'fields' }) : []);
  }
  async change(v: Viewed, q: { readonly do: string } & Readonly<Record<string, unknown>>): Promise<void> {
    await v.pdf.do<PdfState>(q);
    this.forget();
    this.turn.update((t) => t + 1);
    this.sizes.set(await v.pdf.ask({ do: 'sizes' }));
    await this.again(v);
  }
}

/** Letters of the page, unseen above its picture, so that they can be chosen and copied. */
function wide(text: string, tall: number): number {
  const c = (wide.pen ??= document.createElement('canvas').getContext('2d')!);
  c.font = `${tall}px sans-serif`;
  return c.measureText(text).width;
}
wide.pen = null as CanvasRenderingContext2D | null;

@Component({
  selector: 'v-leaf',
  host: { class: 'paper', '[style.width.px]': 'size()[0] * scale()', '[style.height.px]': 'size()[1] * scale()', '[attr.data-page]': 'page()', '(pointerdown)': 'down($event)', '(pointermove)': 'move($event)', '(pointerup)': 'up($event)' },
  template: `
    @if (at.value(); as p) {
      <img [src]="p.url" [alt]="'Page ' + page()" draggable="false" [style]="'display: block; width: 100%; height: 100%'" />
      @for (h of found(); track $index) {
        <div class="found" [style.left.px]="h[0]! * scale()" [style.top.px]="h[1]! * scale()" [style.width.px]="(h[2]! - h[0]!) * scale()" [style.height.px]="(h[5]! - h[1]!) * scale()"></div>
      }
      <div class="words">
        @for (s of p.d.spans; track $index) {
          <span [style.left.px]="s.x * scale()" [style.bottom.px]="(p.d.h - s.y) * scale()" [style.font]="s.h * scale() + 'px/1 sans-serif'" [style.transform]="fit(s)">{{ s.text }}</span>
        }
      </div>
      @for (l of p.d.links; track $index) {
        @if (l.page) {
          <button type="button" [attr.aria-label]="'To page ' + l.page" [style]="'position: absolute'" [style.left.px]="l.x * scale()" [style.top.px]="l.y * scale()" [style.width.px]="l.w * scale()" [style.height.px]="l.h * scale()" (click)="m().want.set(l.page)"></button>
        }
      }
      @if (m().showFields()) {
        @for (f of p.d.fields; track f.id) {
          @if (f.kind === 'check' || f.kind === 'radio') {
            <input class="on-page" [type]="f.kind === 'check' ? 'checkbox' : 'radio'" [attr.aria-label]="f.name" [disabled]="!writes() || !!f.readonly" [checked]="f.value === true || f.value === f.options?.[0]" [style.left.px]="f.x * scale()" [style.top.px]="f.y * scale()" [style.width.px]="f.w * scale()" [style.height.px]="f.h * scale()" (focus)="m().field.set(f.id)" (change)="fill(f, f.kind === 'check' ? $any($event.target).checked : (f.options?.[0] ?? true))" />
          } @else if (f.kind === 'choice') {
            <select class="on-page" [attr.aria-label]="f.name" [disabled]="!writes() || !!f.readonly" [style.left.px]="f.x * scale()" [style.top.px]="f.y * scale()" [style.width.px]="f.w * scale()" [style.height.px]="f.h * scale()" (focus)="m().field.set(f.id)" (change)="fill(f, $any($event.target).value)">
              @for (o of f.options ?? []; track o) {
                <option [value]="o" [selected]="o === f.value">{{ o }}</option>
              }
            </select>
          } @else if (f.kind === 'text') {
            <textarea class="on-page" [attr.aria-label]="f.name" [readOnly]="!writes() || !!f.readonly" [value]="f.value ?? ''" [style.left.px]="f.x * scale()" [style.top.px]="f.y * scale()" [style.width.px]="f.w * scale()" [style.height.px]="f.h * scale()" [style.font-size.px]="(f.lines ? 11 : min(12, f.h * 0.7)) * scale()" [style]="'resize: none; padding: 1px 4px'" (focus)="m().field.set(f.id)" (keydown.enter)="!f.lines && $event.preventDefault()" (change)="fill(f, $any($event.target).value)"></textarea>
          } @else if (f.kind === 'sign') {
            <div class="on-page" [style.left.px]="f.x * scale()" [style.top.px]="f.y * scale()" [style.width.px]="f.w * scale()" [style.height.px]="f.h * scale()" [style]="'padding: 4px 8px'">cannot be signed here</div>
          }
        }
      }
      @for (n of notes(); track n.id) {
        <button type="button" [title]="n.text" [attr.aria-label]="'Note: ' + n.text" [style]="'position: absolute'" [style.left.px]="n.x * scale()" [style.top.px]="n.y * scale()" [style.width.px]="max(16, n.w * scale())" [style.height.px]="max(16, n.h * scale())" [style.outline]="m().chosen() === n.id ? '2px solid var(--blu)' : null" (click)="m().chosen.set(n.id)"></button>
      }
      @if (line().length) {
        <svg [attr.viewBox]="'0 0 ' + size()[0] + ' ' + size()[1]" [style]="'position: absolute; inset: 0; pointer-events: none'"><polyline [attr.points]="line().join(' ')" fill="none" [attr.stroke]="'#' + m().ink()" stroke-width="2" /></svg>
      }
    } @else if (at.error()) {
      <p class="wait">{{ said(at.error()) }}</p>
    }
  `,
})
export class Leaf {
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  readonly page = input.required<number>();
  readonly scale = input(1);
  readonly writes = input(false, { transform: booleanAttribute });
  protected readonly m = computed(() => PdfModel.of(this.v()));
  readonly size = computed(() => this.m().sizes()[this.page() - 1] ?? [595, 842]);
  protected readonly at = resource({ params: () => ({ v: this.v(), page: this.page(), turn: this.m().turn() }), loader: ({ params: p }) => PdfModel.of(p.v).draw(p.v, p.page) });
  protected readonly found = computed(() => this.m().hits().filter((h) => h.page === this.page()).flatMap((h) => h.quads));
  protected readonly notes = computed(() => this.m().notes().filter((n) => n.page === this.page() && (n.kind === 'note' || n.mine)));
  protected readonly line = signal<readonly number[]>([]);
  protected readonly min = Math.min;
  protected readonly max = Math.max;
  protected readonly said = messageOf;
  protected fit(s: Span): string {
    const x = s.w > 0 ? (s.w * this.scale()) / Math.max(0.1, wide(s.text, s.h * this.scale())) : 1;
    return `${s.angle ? `rotate(${s.angle}deg) ` : ''}scaleX(${x})`;
  }
  protected fill(f: Field, value: string | boolean): void {
    void this.shell.try(() => this.m().change(this.v(), { do: 'fill', id: f.id, value }));
  }
  private spot(e: PointerEvent): readonly [number, number] {
    const b = (e.currentTarget as HTMLElement).getBoundingClientRect();
    return [Math.round((10 * (e.clientX - b.left)) / this.scale()) / 10, Math.round((10 * (e.clientY - b.top)) / this.scale()) / 10];
  }
  protected down(e: PointerEvent): void {
    if (!this.writes() || e.button || (e.target as HTMLElement).closest('button, input, select, textarea')) return;
    if (this.m().pen() !== 'ink') return;
    e.preventDefault();
    (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
    this.line.set([...this.spot(e)]);
  }
  protected move(e: PointerEvent): void {
    if (this.line().length) this.line.update((l) => [...l, ...this.spot(e)]);
  }
  protected async up(e: PointerEvent): Promise<void> {
    const m = this.m();
    if (!this.writes() || (e.target as HTMLElement).closest('button, input, select, textarea')) return;
    const pen = m.pen();
    const line = this.line();
    if (line.length) {
      this.line.set([]);
      if (line.length > 3) await this.shell.try(() => m.change(this.v(), { do: 'ink', page: this.page(), lines: [line], colour: m.ink(), width: 2 }));
      return;
    }
    if (pen === 'note' || pen === 'write') {
      const [x, y] = this.spot(e);
      const text = await this.v().pick({ title: pen === 'note' ? 'New note' : 'Write on the page', word: 'Text', button: 'Put it there' });
      if (!text) return;
      const q = pen === 'note' ? { do: 'note', page: this.page(), x, y, text, colour: m.ink() } : { do: 'write', page: this.page(), x, y, w: Math.max(40, this.size()[0] - x - 20), h: 40, text, size: 11, colour: '1F2328' };
      await this.shell.try(() => m.change(this.v(), q));
      return;
    }
    const s = getSelection();
    if (pen === 'ink' || !s || s.isCollapsed || !s.rangeCount) return;
    const box = (e.currentTarget as HTMLElement).getBoundingClientRect();
    const k = this.scale();
    const quads = [...s.getRangeAt(0).getClientRects()].filter((r) => r.width > 1 && r.height > 1 && r.right > box.left && r.left < box.right && r.bottom > box.top && r.top < box.bottom).map((r) => {
      const [x0, y0, x1, y1] = [(r.left - box.left) / k, (r.top - box.top) / k, (r.right - box.left) / k, (r.bottom - box.top) / k];
      return [x0, y0, x1, y0, x0, y1, x1, y1];
    });
    s.removeAllRanges();
    if (quads.length) await this.shell.try(() => m.change(this.v(), { do: 'mark', page: this.page(), quads, kind: pen, colour: m.ink() }));
  }
}

/** A page of a PDF, small. */
@Component({
  selector: 'v-small-leaf',
  template: `@if (at.value(); as p) {<img [src]="p.url" alt="" draggable="false" [style]="'display: block; width: 100%'" />}`,
})
export class SmallLeaf {
  readonly v = input.required<Viewed>();
  readonly page = input.required<number>();
  readonly shown = signal(false);
  protected readonly at = resource({ params: () => (this.shown() ? { v: this.v(), page: this.page(), turn: PdfModel.of(this.v()).turn() } : undefined), loader: ({ params: p }) => PdfModel.of(p.v).draw(p.v, p.page) });
  constructor() {
    const host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
    const see = new IntersectionObserver((all) => all.some((x) => x.isIntersecting) && this.shown.set(true), { rootMargin: '200px' });
    see.observe(host);
    effect((clean) => clean(() => see.disconnect()));
  }
}

@Component({
  selector: 'v-pdf',
  imports: [Leaf, SmallLeaf, Icon, Pick, Seg],
  host: { class: 'sheet', '(keydown)': 'key($event)' },
  template: `
    @if (locked()) {
      <div class="view-main">
        <div class="desk mid">
          <form class="question" [style]="'width: 420px'" (submit)="$event.preventDefault(); open(w.value)">
            <div class="line"><v-icon name="lock" /><h2 [style]="'margin: 0'">This file has a password</h2></div>
            <p class="mut gap">Without it nothing of it can be shown.</p>
            <input #w class="field gap" type="password" [style]="'width: 100%'" autocomplete="off" aria-label="Password" />
            <p class="small gap">{{ wrong() || 'Used only to open it now. It is not kept anywhere.' }}</p>
            <div class="line gap"><button type="submit" class="btn main">Open</button><button type="button" class="btn" (click)="v().way.set('hex')">Show the bytes</button></div>
          </form>
        </div>
      </div>
    } @else if (problem()) {
      <p class="wait">{{ problem() }}</p>
    } @else if (m().pages()) {
      <div class="view-bar">
        <h1>Pages of {{ v().name }}</h1><span class="mut">drag a page to another place</span>
      </div>
      <div class="view-bar">
        <button type="button" class="btn" (click)="turnPage(270)">Turn left</button>
        <button type="button" class="btn" (click)="turnPage(90)">Turn right</button>
        <button type="button" class="btn" (click)="change({ do: 'blank', page: m().page() })">Empty page behind</button>
        <button type="button" class="btn" (click)="moveTo()">Move to ..</button>
        <button type="button" class="btn" [disabled]="m().sizes().length < 2" (click)="change({ do: 'remove', page: m().page() })">Remove</button>
        <span [style]="'flex: 1'"></span>
        <button type="button" class="btn" [disabled]="!v().pdf.state()?.undo" (click)="change({ do: 'undo' })">Undo</button>
        <button type="button" class="btn" [disabled]="!v().pdf.state()?.redo" (click)="change({ do: 'redo' })">Redo</button>
      </div>
      <div class="view-main" [style]="'overflow: auto'">
        <div class="leaves">
          @for (s of m().sizes(); track $index) {
            <button type="button" draggable="true" [attr.aria-current]="m().page() === $index + 1" (click)="m().page.set($index + 1)" (dragstart)="dragged.set($index + 1)" (dragover)="$event.preventDefault()" (drop)="$event.preventDefault(); drop($index + 1)">
              <span class="leaf"><v-small-leaf [style]="'display: block'" [style.width.px]="s[0] > s[1] ? 212 : (212 * s[0]) / s[1]" [v]="v()" [page]="$index + 1" /></span>
              <span>{{ $index + 1 }}</span>
            </button>
          }
        </div>
      </div>
      <div class="foot">
        <span class="said">A removed page stays in the bytes of the file: others could still find it</span>
        <button type="button" class="btn" (click)="m().pages.set(false)">Back to the pages</button>
        <button type="button" class="btn" [disabled]="!v().pdf.state()?.changed" (click)="away()">Throw away</button>
        <button type="button" class="btn main" [disabled]="!v().pdf.state()?.changed" (click)="v().save(v().pdf)">Save ..</button>
      </div>
    } @else {
      <div class="view-bar">
        @if (v().change() && !m().fields().length) {
          <v-seg name="What to do on the page" [of]="pens" [width]="72" [value]="m().pen()" (valueChange)="m().pen.set($event)" />
          <span class="mut">Colour</span>
          @for (c of inks; track c) {
            <button type="button" class="colour" [style.background]="'#' + c" [attr.aria-label]="'Colour ' + ($index + 1)" [attr.aria-pressed]="m().ink() === c" (click)="m().ink.set(c)"></button>
          }
          <span [style]="'flex: 1'"></span>
          <button type="button" class="btn" (click)="m().pages.set(true)">Pages ..</button>
        } @else {
          <button type="button" class="sq" [attr.aria-label]="slides() ? 'Slide before' : 'Page before'" (click)="to(m().page() - 1)"><v-icon name="prev" /></button>
          <span>{{ slides() ? 'Slide' : 'Page' }}</span><input #p class="field" [style]="'width: 52px'" [attr.aria-label]="slides() ? 'Slide' : 'Page'" [value]="m().page()" (keydown.enter)="to(+p.value)" />
          <span class="mut">of {{ m().sizes().length }}</span>
          <button type="button" class="sq" [attr.aria-label]="slides() ? 'Next slide' : 'Next page'" (click)="to(m().page() + 1)"><v-icon name="next" /></button>
          <v-pick name="Size" [of]="zooms" [value]="m().zoom()" (valueChange)="m().zoom.set($event)" />
          @if (m().fields().length) {
            <label class="tick"><input type="checkbox" [checked]="m().showFields()" (change)="m().showFields.set(!m().showFields())" /><span>show where fields are</span></label>
          }
          <span [style]="'flex: 1'"></span>
          @if (slides()) {
            <button type="button" class="btn" (click)="whole()">Whole screen</button>
          } @else {
            <input #f class="field" [style]="'width: 240px'" placeholder="Find in all pages" aria-label="Find in all pages" (keydown.enter)="find(f.value)" />
            <button type="button" class="btn" (click)="find(f.value)">Find</button>
          }
        }
        @if (v().change()) {
          <button type="button" class="btn" [disabled]="!v().pdf.state()?.undo" (click)="change({ do: 'undo' })">Undo</button>
          <button type="button" class="btn" [disabled]="!v().pdf.state()?.redo" (click)="change({ do: 'redo' })">Redo</button>
        }
      </div>
      <div class="view-main">
        @if (slides()) {
          <div class="desk" [style]="'flex-direction: column; overflow: hidden'">
            <div #desk class="sheets" [style]="'display: grid; overflow: auto; place-items: center'">
              @if (ready()) {
                <v-leaf [v]="v()" [page]="m().page()" [scale]="scale()" />
              }
            </div>
            <div class="strip" [style]="'height: 104px; padding: 8px 16px; gap: 8px; overflow-x: auto'">
              @for (s of m().sizes(); track $index) {
                <button type="button" [style]="'flex: 0 0 130px'" [class.on]="m().page() === $index + 1" [attr.aria-label]="'Slide ' + ($index + 1)" (click)="m().page.set($index + 1)"><v-small-leaf [v]="v()" [page]="$index + 1" /></button>
              }
            </div>
          </div>
        } @else {
          <div class="desk">
            <div class="thumbs">
              @for (s of m().sizes(); track $index) {
                <button type="button" [attr.aria-current]="m().page() === $index + 1" [attr.aria-label]="'Page ' + ($index + 1)" (click)="to($index + 1)"><span class="leaf" [style.min-height.px]="(60 * s[1]) / s[0]"><v-small-leaf [v]="v()" [page]="$index + 1" /></span>{{ $index + 1 }}</button>
              }
            </div>
            <div #desk class="sheets" [style]="'overflow: auto'" (scroll)="scrolled()">
              @for (s of m().sizes(); track $index) {
                @if (near($index + 1)) {
                  <v-leaf [v]="v()" [page]="$index + 1" [scale]="scale()" [writes]="v().change()" />
                } @else {
                  <div class="paper" [attr.data-page]="$index + 1" [style.width.px]="s[0] * scale()" [style.height.px]="s[1] * scale()"></div>
                }
              }
            </div>
          </div>
        }
      </div>
      <div class="foot">
        <span class="said">{{ foot() }}</span>
        @if (copied()) {
          <button type="button" class="btn" (click)="v().saveAs.set(true)">Save as ..</button>
          <button type="button" class="btn main" (click)="v().openIn.set(true)">{{ slides() ? 'Open in ..' : 'Change it ..' }}</button>
        } @else if (v().change()) {
          <button type="button" class="btn" [disabled]="!v().pdf.state()?.changed" (click)="away()">Throw away</button>
          <button type="button" class="btn main" [disabled]="!v().pdf.state()?.changed" (click)="v().save(v().pdf)">{{ v().pdf.state()?.signed ? 'Save ..' : 'Save' }}</button>
        } @else {
          <button type="button" class="btn" (click)="v().openIn.set(true)">Open in ..</button>
          <button type="button" class="btn main" [disabled]="v().keeper.why() !== null || v().pdf.state()?.change === false" (click)="v().change.set(true)">Write</button>
        }
      </div>
    }
  `,
})
export class Pdf {
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  /** What another program made of the file, only to be looked at. */
  readonly copied = input('');
  readonly slides = input(false, { transform: booleanAttribute });
  protected readonly m = computed(() => PdfModel.of(this.v()));
  protected readonly locked = signal(false);
  protected readonly wrong = signal('');
  protected readonly problem = signal('');
  protected readonly ready = signal(false);
  protected readonly dragged = signal(0);
  protected readonly pens = [['highlight', 'Mark'], ['underline', 'Line'], ['strike', 'Strike'], ['note', 'Note'], ['write', 'Write'], ['ink', 'By hand']] as const;
  protected readonly inks = INKS;
  protected readonly zooms = [[0, 'fits'], ...[0.5, 0.75, 1, 1.25, 1.5, 2, 3].map((z) => [z, `${100 * z} %`] as const)] as readonly (readonly [number, string])[];
  private readonly desk = viewChild<ElementRef<HTMLElement>>('desk');
  private readonly room = signal<readonly [number, number]>([760, 520]);
  /** 96 pixels of a page are 72 points. */
  protected readonly scale = computed(() => {
    const [w, h] = this.m().sizes()[this.m().page() - 1] ?? [595, 842];
    const z = this.m().zoom();
    return z ? (z * 96) / 72 : Math.max(0.1, Math.min((this.room()[0] - 30) / w, this.slides() ? (this.room()[1] - 24) / h : Infinity));
  });

  constructor() {
    effect(() => {
      const v = this.v();
      untracked(() => void this.open());
      if (this.slides()) untracked(() => PdfModel.of(v).zoom.set(0));
    });
    effect((clean) => {
      const d = this.desk()?.nativeElement;
      if (!d) return;
      const see = new ResizeObserver(() => this.room.set([d.clientWidth, d.clientHeight]));
      see.observe(d);
      clean(() => see.disconnect());
    });
    effect(() => {
      const v = this.v();
      const m = this.m();
      const s = v.pdf.state();
      const word = this.slides() ? 'slide' : 'page';
      if (this.locked()) v.status.set(`${v.name} needs a password`);
      else if (s) v.status.set(s.changed ? (m.fields().length ? `${m.fields().filter((f) => f.value).length} of ${m.fields().length} fields filled` : `${plural(m.notes().filter((n) => n.mine).length, 'mark')}, not saved`) : this.slides() ? `${v.name}: ${word} ${m.page()} of ${m.sizes().length}` : `${v.name}: ${plural(m.sizes().length, word)}, only looked at`);
    });
    effect(() => {
      const w = this.m().want();
      if (w) untracked(() => (this.m().want.set(0), this.to(w)));
    });
  }
  protected async open(password?: string): Promise<void> {
    const v = this.v();
    try {
      if (this.copied()) {
        if (!v.pdf.view) await v.pdf.open({ copy: this.copied(), kind: 'pdf' });
      } else await v.session('pdf', password);
      this.locked.set(false);
      await this.m().begin(v);
      this.ready.set(true);
    } catch (e) {
      if (e instanceof VcolError && e.code === CODE.PERM && !this.copied()) {
        this.locked.set(true);
        this.wrong.set(password ? 'That is not the password.' : '');
      } else this.problem.set(messageOf(e));
    }
  }
  protected foot(): string {
    const v = this.v();
    if (this.copied()) return this.slides() ? 'Drawn by the LibreOffice on this computer' : 'The file itself is not touched';
    if (v.change()) return v.pdf.state()?.signed ? 'It is signed. Saving asks once more' : v.keeper.saves;
    return v.keeper.why() ?? v.pdf.state()?.why ?? 'Scripts in the file are never run, nothing is fetched';
  }
  protected near(page: number): boolean {
    return Math.abs(page - this.m().page()) <= 3;
  }
  private quiet = false;
  protected to(page: number): void {
    const n = this.m().sizes().length;
    if (!Number.isInteger(page) || page < 1 || page > n) return;
    this.m().page.set(page);
    if (this.slides()) return;
    this.quiet = true;
    requestAnimationFrame(() => {
      this.desk()?.nativeElement.querySelector(`[data-page="${page}"]`)?.scrollIntoView({ block: 'start' });
      setTimeout(() => (this.quiet = false), 120);
    });
  }
  protected readonly scrolled = later(40, () => {
    const d = this.desk()?.nativeElement;
    if (!d || this.quiet) return;
    const mid = d.getBoundingClientRect().top + d.clientHeight / 3;
    for (const p of d.querySelectorAll<HTMLElement>('[data-page]')) if (p.getBoundingClientRect().bottom > mid) return this.m().page.set(Number(p.dataset['page']));
  });
  private last = '';
  protected async find(text: string): Promise<void> {
    const m = this.m();
    if (!text) return void (m.hits.set([]), (this.last = ''));
    if (text !== this.last) {
      m.hits.set((await this.shell.try(() => this.v().pdf.ask<readonly Hit[]>({ do: 'find', find: text }))) ?? []);
      m.hit.set(-1);
      this.last = text;
    }
    const n = m.hits().length;
    if (!n) return this.shell.say('It is on no page');
    m.hit.set((m.hit() + 1) % n);
    this.to(m.hits()[m.hit()]!.page);
    this.v().status.set(`"${text}" ${m.hit() + 1} of ${n}`);
  }
  protected change(q: { readonly do: string } & Readonly<Record<string, unknown>>): void {
    void this.shell.try(() => this.m().change(this.v(), q));
  }
  protected turnPage(by: number): void {
    this.change({ do: 'turn', page: this.m().page(), by });
  }
  protected async moveTo(): Promise<void> {
    const to = Number(await this.v().pick({ title: `Move page ${this.m().page()}`, word: 'To place', button: 'Move' }));
    if (to >= 1 && to <= this.m().sizes().length) this.moved(this.m().page(), to);
  }
  protected drop(to: number): void {
    if (this.dragged() && this.dragged() !== to) this.moved(this.dragged(), to);
    this.dragged.set(0);
  }
  private moved(page: number, to: number): void {
    this.change({ do: 'move', page, to });
    this.m().page.set(to);
  }
  protected async away(): Promise<void> {
    if ((await ask(this.shell, 'Throw your changes away?', [`${this.v().name} is shown again as it is in the file.`], [['Go on writing'], ['Throw away', true]])) !== 1) return;
    await this.shell.try(() => this.v().throwAway(this.v().pdf, 'pdf'));
    this.m().forget();
    this.m().turn.update((t) => t + 1);
    this.v().change.set(false);
    await this.open();
  }
  protected whole(): void {
    void this.desk()?.nativeElement.requestFullscreen().catch(() => undefined);
  }
  protected key(e: KeyboardEvent): void {
    if ((e.target as HTMLElement).closest('input, textarea, select')) return;
    if (e.key === 'PageDown' || (this.slides() && e.key === 'ArrowRight')) this.to(this.m().page() + 1);
    else if (e.key === 'PageUp' || (this.slides() && e.key === 'ArrowLeft')) this.to(this.m().page() - 1);
    else if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's' && this.v().change()) void this.v().save(this.v().pdf);
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}

@Component({
  selector: 'v-pdf-side',
  imports: [Kv],
  template: `
    @if (v().change() && m().fields().length) {
      <section class="part">
        <h3>Fields</h3>
        @for (f of m().fields(); track f.id) {
          <button type="button" class="left-row" [attr.aria-current]="m().field() === f.id" (click)="m().field.set(f.id); m().want.set(f.page)"><span class="mut cut" [style]="'flex: 1'">{{ f.name }}</span><span class="half cut" [style]="'max-width: 150px'">{{ f.kind === 'sign' ? 'not here' : f.value === true ? 'yes' : f.value || 'empty' }}</span></button>
        }
      </section>
      @if (chosenField(); as f) {
        <section class="part"><h3>{{ f.name }}</h3><p class="small">{{ about(f) }}</p></section>
      }
      <section class="part"><h3>Signing</h3><p class="small">A signature needs a certificate. Vcol only shows that one is there, it makes none.</p></section>
    } @else if (v().change()) {
      <section class="part">
        <h3>Marks and notes</h3>
        @for (n of m().notes(); track n.id) {
          <button type="button" class="box" [style]="'display: block; width: 100%; margin-bottom: 6px; padding: 6px 10px; text-align: left'" [class.now]="m().chosen() === n.id" (click)="m().chosen.set(n.id); m().want.set(n.page)">
            <span [style]="'display: flex; justify-content: space-between'"><span class="half">{{ names[n.kind] ?? n.kind }}</span><span class="mut">page {{ n.page }}</span></span>
            <span class="small cut" [style]="'display: block'">{{ n.text }}</span>
          </button>
        } @empty {
          <p class="small">None yet. Choose words on the page to mark them.</p>
        }
      </section>
      @if (note(); as n) {
        <section class="part">
          <h3>Text</h3>
          <textarea #t class="field" [style]="'width: 100%; min-height: 76px'" aria-label="Text of the note" [value]="n.text" [readOnly]="!n.mine" (change)="edit(n, t.value)"></textarea>
          <button type="button" class="btn" [disabled]="!n.mine" (click)="drop(n)">Remove it</button>
        </section>
      }
      <section class="part"><h3>How it is kept</h3><p class="small">The marks go behind the old bytes, as the format wants it. Every PDF program shows them. The page itself is not changed.</p></section>
    } @else {
      @if (m().outline().length) {
        <section class="part">
          <h3>Contents</h3>
          <div class="outline">
            @for (o of m().outline(); track $index) {
              <button type="button" [style]="'display: flex; justify-content: space-between'" [style.padding-left.px]="8 + 14 * o.depth" (click)="m().want.set(o.page)"><span class="cut">{{ o.title }}</span><span class="mut">{{ o.page }}</span></button>
            }
          </div>
        </section>
      }
      @if (v().pdf.state(); as s) {
        <section class="part"><v-kv [of]="[['Pages', '' + s.pages], ['Size', size(v().bytes)], ['Version', s.version], ['Author', s.author || '-'], ['Signed', s.signed ? 'yes' : 'no'], ['Form', s.form ? 'yes' : 'no']]" /></section>
        @if (s.signed) {
          <section class="part"><h3>It is signed</h3><p class="small">You can look at it as you like. After a change the signature covers only the older state.</p></section>
        }
        @if (s.repaired) {
          <section class="part"><h3>It was damaged</h3><p class="small">Its table of contents was broken and was made anew, only for looking at it.</p></section>
        }
      } @else {
        <section class="part"><h3>With a password</h3><p class="small">It can be read then. Whether it can also be changed, the file says after it is open.</p></section>
      }
      <section class="part"><h3>Not shown</h3><p class="small">What cannot be drawn is an empty frame on the page.</p></section>
    }
  `,
})
export class PdfSide {
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => PdfModel.of(this.v()));
  protected readonly size = size;
  protected readonly names: Readonly<Record<string, string>> = { highlight: 'Marked', underline: 'Underlined', strike: 'Struck out', note: 'Note', ink: 'Drawn by hand', write: 'Written' };
  protected readonly note = computed(() => this.m().notes().find((n) => n.id === this.m().chosen()) ?? null);
  protected readonly chosenField = computed(() => this.m().fields().find((f) => f.id === this.m().field()) ?? null);
  protected about(f: Field): string {
    return f.readonly ? 'The file does not let it be changed.' : f.kind === 'text' ? `A text field, ${f.lines ? 'several lines' : 'one line'}. The file does not say how a date or a number has to look.` : f.kind === 'choice' ? 'One of the values in the list.' : f.kind === 'sign' ? 'A place for a signature.' : 'Yes or no, or one of several.';
  }
  protected edit(n: Note, text: string): void {
    void this.shell.try(() => this.m().change(this.v(), { do: 'edit', id: n.id, text }));
  }
  protected drop(n: Note): void {
    void this.shell.try(() => this.m().change(this.v(), { do: 'drop', id: n.id }));
  }
}
