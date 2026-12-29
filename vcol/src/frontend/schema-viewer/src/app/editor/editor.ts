import { Component, DestroyRef, ElementRef, afterNextRender, afterRenderEffect, computed, inject, input, output, signal, untracked, viewChild } from '@angular/core';
import { Carry, Part, carryOver, colour, spanOf } from '../data/code';
import type { CodeTab } from '../state/code-tab';
import type { Mark } from '../state/code';

/** The same as `--row` in editor.css. */
const ROW = 22;
const TOP = 10;

interface Drawn {
  readonly line: number;
  readonly parts: readonly Part[];
  readonly mark: Mark | undefined;
  readonly goes: string;
  readonly stop: boolean;
  readonly here: boolean;
  readonly aim: boolean;
  readonly wrong: string | null;
}

/**
 * Text with colours. The person writes into a text field of the browser, which keeps its own undo, its keys and the help for those who do not
 * see; its letters are clear, and the same lines with colours lie below it. Only the lines on the screen are drawn.
 */
@Component({
  selector: 'v-editor',
  host: { class: 'editor', '[class.goes]': 'goes() !== null', '[class.states]': 'states()' },
  template: `
    <div class="ed-margin" (wheel)="wheel($event)">
      <div #margin class="ed-lines">
        @for (d of drawn(); track d.line) {
          <div class="ed-side" [class.here]="d.here" [class.wrong]="d.wrong" [title]="d.wrong ?? ''">
            <button type="button" tabindex="-1" class="ed-stop" [class.on]="d.stop" [attr.aria-label]="'Breakpoint in line ' + d.line" [attr.aria-pressed]="d.stop" (click)="tab().toggle(d.line)"></button>
            @if (states()) {
              <span class="ed-state" [class]="d.mark ? 'mark-' + d.mark.look : ''">{{ d.mark?.word }}</span>
            }
            @if (goes()) {
              <span class="ed-goes">{{ d.goes }}</span>
            }
            <span class="ed-number">{{ d.line }}</span>
          </div>
        }
      </div>
    </div>
    <div class="ed-room">
      <div class="ed-paint" aria-hidden="true">
        <div #paint class="ed-lines code">
          @for (d of drawn(); track d.line) {
            <div class="ed-line" [class.here]="d.here" [class.aim]="d.aim" [class.wrong]="d.wrong">@for (p of d.parts; track $index) {<span [class]="p.look">{{ p.text }}</span>}</div>
          }
        </div>
      </div>
      <textarea
        #field
        class="ed-field code"
        wrap="off"
        spellcheck="false"
        autocomplete="off"
        autocapitalize="off"
        [attr.aria-label]="label()"
        [readOnly]="locked()"
        (input)="typed()"
        (scroll)="place()"
        (keydown)="key($event)"
        (keyup)="caret()"
        (pointerup)="caret()"
        (select)="caret()"
        (blur)="leaves = false"
      ></textarea>
    </div>
  `,
})
export class Editor {
  readonly tab = input.required<CodeTab>();
  readonly label = input.required<string>();
  readonly locked = input(false);
  /** The words beside the lines; without `states` there is no place for them. */
  readonly states = input(false);
  readonly marks = input<ReadonlyMap<number, Mark>>(new Map());
  readonly goes = input<ReadonlyMap<number, string> | null>(null);
  readonly here = input<number | null>(null);
  /** First line on the screen, from 0, and how many there are: for what stands beside the text. */
  readonly seen = output<readonly [top: number, height: number]>();

  private readonly field = viewChild.required<ElementRef<HTMLTextAreaElement>>('field');
  private readonly paint = viewChild.required<ElementRef<HTMLElement>>('paint');
  private readonly margin = viewChild.required<ElementRef<HTMLElement>>('margin');
  private readonly first = signal(0);
  private readonly many = signal(40);
  /** After Escape the next Tab leaves the field, so that nobody is caught in it. */
  protected leaves = false;
  private old: CodeTab | null = null;

  /** What is open where each line begins. */
  private readonly carried = computed(() => {
    const lines = this.tab().lines();
    const was = this.before;
    let same = 0;
    while (same < lines.length && lines[same] === was.lines[same]) same++;
    let tail = 0;
    while (tail < lines.length - same && tail < was.lines.length - same && lines[lines.length - 1 - tail] === was.lines[was.lines.length - 1 - tail]) tail++;
    const out: Carry[] = was.carried.slice(0, same + 1);
    for (let k = same; k < lines.length; k++) {
      const more = was.lines.length - lines.length;
      // behind the change nothing is different any more, once it begins the same way
      if (k >= lines.length - tail && out[k] === was.carried[k + more]) {
        for (let j = k + 1; j <= lines.length; j++) out.push(was.carried[j + more]!);
        break;
      }
      out.push(carryOver(lines[k]!, out[k]!));
    }
    this.before = { lines, carried: out };
    return out;
  });
  private before: { readonly lines: readonly string[]; readonly carried: readonly Carry[] } = { lines: [], carried: [0] };

  private readonly wrong = computed(() => {
    const t = this.tab();
    const out = new Map<number, string>();
    for (const m of t.missing()) out.set(m.line, `There is no ${m.kind} ${m.name} in this file`);
    for (const e of t.errors()) out.set(e.line, e.message);
    return out;
  });

  protected readonly drawn = computed<readonly Drawn[]>(() => {
    const t = this.tab();
    const lines = t.lines();
    const carried = this.carried();
    const from = Math.max(0, this.first() - 4);
    const to = Math.min(lines.length, this.first() + this.many() + 4);
    const out: Drawn[] = [];
    for (let k = from; k < to; k++) {
      const text = lines[k]!;
      const long = text.length > 5000 ? text.slice(0, 5000) : text; // one line can be a whole picture as text
      const c = colour(long, carried[k]!, t.kinds().get(text), t.names());
      out.push({
        line: k + 1,
        parts: long === text ? c.parts : [...c.parts, { text: text.slice(5000), look: '' }],
        mark: this.marks().get(k + 1),
        goes: this.goes()?.get(k + 1) ?? '',
        stop: t.breaks().has(k + 1),
        here: this.here() === k + 1,
        aim: t.aim().has(k + 1),
        wrong: this.wrong().get(k + 1) ?? null,
      });
    }
    return out;
  });

  constructor() {
    afterRenderEffect(() => {
      const t = this.tab();
      const text = t.text();
      const el = this.field().nativeElement;
      const other = t !== this.old;
      if (other) {
        this.leave();
        this.old = t;
        el.value = text;
        const [a, b] = untracked(t.caret);
        el.setSelectionRange(a, b);
        el.scrollTo(t.scroll[0], t.scroll[1]);
      } else if (el.value !== text) this.change(el, text);
      untracked(() => this.place());
    });
    afterRenderEffect(() => {
      const line = this.tab().jump();
      if (line === null) return;
      this.show(line);
      untracked(() => this.tab().jump.set(null));
    });
    const size = new ResizeObserver(() => this.place());
    afterNextRender(() => size.observe(this.field().nativeElement));
    inject(DestroyRef).onDestroy(() => {
      size.disconnect();
      this.leave();
    });
  }

  private leave(): void {
    const el = this.field().nativeElement;
    if (this.old) this.old.scroll = [el.scrollLeft, el.scrollTop];
  }

  focus(): void {
    this.field().nativeElement.focus();
  }

  /** Text that did not come from the keys: only the different part is replaced, and the browser can undo it. */
  private change(el: HTMLTextAreaElement, text: string): void {
    const was = el.value;
    let a = 0;
    while (a < was.length && a < text.length && was[a] === text[a]) a++;
    let z = 0;
    while (z < was.length - a && z < text.length - a && was[was.length - 1 - z] === text[text.length - 1 - z]) z++;
    const part = text.slice(a, text.length - z);
    const before = document.activeElement as HTMLElement | null;
    const [left, top] = [el.scrollLeft, el.scrollTop];
    el.focus({ preventScroll: true });
    el.setSelectionRange(a, was.length - z);
    this.quiet = true;
    // the only way to change a field so that its undo knows of it
    const done = !el.readOnly && document.execCommand(part ? 'insertText' : 'delete', false, part);
    this.quiet = false;
    if (!done || el.value !== text) el.value = text;
    el.scrollTo(left, top);
    if (before && before !== el) before.focus({ preventScroll: true });
    this.caret();
  }
  private quiet = false;

  private show(line: number): void {
    const el = this.field().nativeElement;
    const at = (line - 1) * ROW;
    if (at < el.scrollTop + ROW || at > el.scrollTop + el.clientHeight - 3 * ROW) el.scrollTop = Math.max(0, at - el.clientHeight / 3);
    const t = this.tab();
    const from = t.starts()[line - 1] ?? 0;
    el.setSelectionRange(from, from);
    this.caret();
    this.place();
  }

  protected typed(): void {
    if (this.quiet) return;
    this.tab().write(this.field().nativeElement.value);
    this.caret();
  }

  protected caret(): void {
    const el = this.field().nativeElement;
    const now = [el.selectionStart, el.selectionEnd] as const;
    const was = this.tab().caret();
    if (was[0] !== now[0] || was[1] !== now[1]) this.tab().caret.set(now);
  }

  protected place(): void {
    const el = this.field().nativeElement;
    const first = Math.max(0, Math.floor((el.scrollTop - TOP) / ROW));
    this.first.set(first);
    this.many.set(Math.ceil(el.clientHeight / ROW) + 1);
    const top = (Math.max(0, first - 4)) * ROW + TOP - el.scrollTop;
    this.paint().nativeElement.style.transform = `translate(${-el.scrollLeft}px, ${top}px)`;
    this.margin().nativeElement.style.transform = `translateY(${top}px)`;
    this.seen.emit([el.scrollTop - TOP, el.clientHeight]);
  }

  protected wheel(e: WheelEvent): void {
    this.field().nativeElement.scrollTop += e.deltaMode ? e.deltaY * ROW : e.deltaY;
  }

  private insert(text: string): void {
    document.execCommand('insertText', false, text);
  }

  protected key(e: KeyboardEvent): void {
    const el = this.field().nativeElement;
    if (e.key === 'Escape') {
      this.leaves = true;
      return;
    }
    if (e.isComposing || el.readOnly || e.ctrlKey || e.metaKey || e.altKey) return;
    if (e.key === 'Tab') {
      if (this.leaves) return;
      e.preventDefault();
      this.indent(el, e.shiftKey);
    } else if (e.key === 'Enter' && !e.shiftKey) {
      const before = el.value.slice(el.value.lastIndexOf('\n', el.selectionStart - 1) + 1, el.selectionStart);
      const deep = /^[ \t]*/.exec(before)![0] + (/\b(BEGIN|THEN|ELSE|LOOP|DO)\s*$/i.test(before) ? '  ' : '');
      if (!deep) return;
      e.preventDefault();
      this.insert(`\n${deep}`);
    } else if (e.key !== 'Shift') this.leaves = false;
  }

  /** Tab moves the marked lines; without a mark it puts blanks up to the next even place. */
  private indent(el: HTMLTextAreaElement, back: boolean): void {
    const [a, b] = [el.selectionStart, el.selectionEnd];
    const from = el.value.lastIndexOf('\n', a - 1) + 1;
    if (a === b && !back) {
      this.insert(' '.repeat(2 - ((a - from) % 2)));
      return;
    }
    const last = b > a && el.value[b - 1] === '\n' ? b - 1 : b;
    const end = el.value.indexOf('\n', last);
    const to = end < 0 ? el.value.length : end;
    const was = el.value.slice(from, to);
    const now = was.split('\n').map((l) => (back ? l.replace(/^ {1,2}|^\t/, '') : l ? `  ${l}` : l)).join('\n');
    if (now === was) return;
    el.setSelectionRange(from, to);
    this.insert(now);
    if (a === b) el.setSelectionRange(Math.max(from, a - (was.length - now.length)), Math.max(from, a - (was.length - now.length)));
    else el.setSelectionRange(from, from + now.length);
    this.caret();
  }

  /** Marks a place of the text. */
  mark(p: { readonly line: number; readonly column: number; readonly length: number }): void {
    const t = this.tab();
    const [a, b] = spanOf(t.text(), t.starts(), p);
    this.show(p.line);
    this.field().nativeElement.setSelectionRange(a, b);
    this.focus();
    this.caret();
  }
}
