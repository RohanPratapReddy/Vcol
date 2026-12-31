import { Component, ElementRef, afterNextRender, computed, effect, inject, input, signal, untracked, viewChild } from '@angular/core';
import { DestroyRef } from '@angular/core';
import { Session, Sessions } from './sessions';
import { keyOf } from './screen';

const HIGH = 20;
/** The terminal as a part of the page. */
@Component({
  selector: 'h-terminal',
  host: { class: 'term', '[style]': "'flex: 1; min-height: 0'" },
  template: `
    @let s = this.s();
    <div #box class="term-box" (pointerup)="focus($event)" (wheel)="wheel($event)">
      <textarea #keys class="term-keys" autocomplete="off" autocapitalize="off" spellcheck="false" [attr.aria-label]="'Terminal ' + s.title" (keydown)="key($event)" (input)="typed()" (compositionstart)="mixing = true" (compositionend)="mixing = false; typed()" (paste)="paste($event)"></textarea>
      @for (r of s.screen.rows(); track $index) {
        <div class="term-row">@for (c of r; track $index) {<span [class.cur]="c.cursor" [class.u]="c.under" [class.wide]="c.wide" [class.one]="c.one" [class.line-sign]="c.line" [style.width.ch]="c.line ? c.long : null" [style.color]="c.ink" [style.background]="c.line ?? c.ground" [style.font-weight]="c.bold ? 700 : null" [style.opacity]="c.pale ? 0.75 : null">{{ c.text }}</span>}</div>
      }
      <span #probe class="term-probe" aria-hidden="true">0000000000</span>
    </div>
    @if (s.over(); as t) {
      <div class="box pad pale line term-over"><span>{{ t }}</span><button type="button" class="btn main" (click)="again()">Begin again</button></div>
    }
  `,
})
export class TerminalView {
  private readonly all = inject(Sessions);
  readonly s = input.required<Session>();
  private readonly box = viewChild.required<ElementRef<HTMLElement>>('box');
  private readonly field = viewChild.required<ElementRef<HTMLTextAreaElement>>('keys');
  private readonly probe = viewChild.required<ElementRef<HTMLElement>>('probe');
  private readonly room = signal<readonly [number, number]>([0, 0]);
  protected mixing = false;
  private readonly letter = computed(() => (this.room(), (this.probe().nativeElement.getBoundingClientRect().width || 78) / 10));

  constructor() {
    const watch = new ResizeObserver(([e]) => e && this.room.set([e.contentRect.width, e.contentRect.height]));
    afterNextRender(() => {
      watch.observe(this.box().nativeElement);
      this.field().nativeElement.focus({ preventScroll: true });
    });
    inject(DestroyRef).onDestroy(() => watch.disconnect());
    effect(() => {
      const [w, h] = this.room();
      const s = this.s();
      // a page that is hidden has no size; what is drawn there stays as it is
      if (w > 60 && h > 60) untracked(() => s.size(Math.max(20, Math.floor(w / this.letter())), Math.max(6, Math.floor(h / HIGH))));
    });
  }
  protected focus(e: PointerEvent): void {
    // a text that is marked stays marked
    if (getSelection()?.toString()) return;
    this.field().nativeElement.focus({ preventScroll: true });
    if (this.s().screen.mouse && !e.button) this.mouse(0, e);
  }
  private mouse(what: number, e: MouseEvent): void {
    const b = this.box().nativeElement.getBoundingClientRect();
    const x = Math.max(1, Math.floor((e.clientX - b.left - 12) / this.letter()) + 1);
    const y = Math.max(1, Math.floor((e.clientY - b.top - 6) / HIGH) + 1);
    this.s().keys(`\x1b[<${what};${x};${y}M`);
  }
  protected wheel(e: WheelEvent): void {
    if (!e.deltaY || !this.s().screen.mouse) return;
    e.preventDefault();
    this.mouse(e.deltaY > 0 ? 65 : 64, e);
  }
  protected key(e: KeyboardEvent): void {
    if (this.mixing || e.isComposing) return;
    // these stay with the window
    if (e.altKey && e.key.toLowerCase() === 'k') return;
    if ((e.metaKey || (e.ctrlKey && e.shiftKey)) && ['c', 'v'].includes(e.key.toLowerCase())) return;
    if (e.altKey && e.key === 'ArrowUp') {
      e.preventDefault();
      e.stopPropagation();
      document.querySelector<HTMLElement>('main .page-in:not([hidden]) [tabindex="0"]')?.focus();
      return;
    }
    const t = keyOf(e);
    // all other keys are of the terminal, not of the page around it
    e.stopPropagation();
    if (t === null) return;
    e.preventDefault();
    this.s().keys(t);
  }
  protected typed(): void {
    const f = this.field().nativeElement;
    if (this.mixing || !f.value) return;
    this.s().keys(f.value);
    f.value = '';
  }
  protected paste(e: ClipboardEvent): void {
    e.preventDefault();
    this.s().paste(e.clipboardData?.getData('text/plain') ?? '');
  }
  protected again(): void {
    const s = this.s();
    this.all.close(s);
    this.all.open(s.at);
  }
}
