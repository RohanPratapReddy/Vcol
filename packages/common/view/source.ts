import { Component, ElementRef, booleanAttribute, computed, effect, input, output, signal, untracked, viewChild } from '@angular/core';

export interface Hit {
  readonly line: number;
  readonly from: number;
  readonly to: number;
}
interface Part {
  readonly text: string;
  readonly look: string;
}

/** A letter that somebody wants to write into the text, not into a field beside it. */
export const types = (e: KeyboardEvent): boolean => !e.ctrlKey && !e.metaKey && !e.altKey && e.key.length === 1 && e.key !== ' ' && !/^(INPUT|TEXTAREA|SELECT|BUTTON)$/.test((e.target as Element).tagName);

/** What a letter of the old text became: one place, so many letters gone, and new ones. */
export function difference(was: string, now: string): { readonly at: number; readonly n: number; readonly text: string } | null {
  if (was === now) return null;
  const most = Math.min(was.length, now.length);
  let a = 0;
  while (a < most && was.charCodeAt(a) === now.charCodeAt(a)) a++;
  let b = 0;
  while (b < most - a && was.charCodeAt(was.length - 1 - b) === now.charCodeAt(now.length - 1 - b)) b++;
  const half = (s: string, k: number): boolean => k > 0 && k < s.length && s.charCodeAt(k) >= 0xdc00 && s.charCodeAt(k) < 0xe000;
  // never between the two halves of one character
  if (half(was, a) || half(now, a)) a--;
  if (half(was, was.length - b) || half(now, now.length - b)) b--;
  return { at: a, n: was.length - a - b, text: now.slice(a, now.length - b) };
}

function marked(line: string): Part[] {
  if (/^#{1,6}\s/.test(line)) return [{ text: line, look: 'pur strong' }];
  if (/^\s*\|/.test(line)) return [{ text: line, look: 'teal' }];
  if (/^\s*(\$\$|\\)/.test(line)) return [{ text: line, look: 'numink' }];
  if (/^\s*>/.test(line)) return [{ text: line, look: 'mut' }];
  const task = /^(\s*[-*+] \[[ xX]\])(.*)$/.exec(line);
  return task ? [{ text: task[1]!, look: 'amb' }, { text: task[2]!, look: '' }] : [{ text: line, look: '' }];
}

/**
 * Lines with their numbers, to read or to write. What is typed goes through a field of the browser that lies over the drawn lines, so marks,
 * spelling, copying and foreign keyboards work as everywhere.
 */
@Component({
  selector: 'v-source',
  host: { class: 'source', '[class.sans]': 'sans()', '[class.wraps]': 'wraps()', '[class.writes]': 'writes()', '[class.no-numbers]': '!numbers()', '[class.signs]': 'signs()' },
  template: `
    <div #box class="source-box" tabindex="-1">
      <div class="source-in">
        <div class="source-lines" [attr.aria-hidden]="writes() || null">
          @for (l of drawn(); track $index) {
            <div class="source-line {{ l.look }}" [attr.data-no]="l.no"><span class="source-text">@for (p of l.parts; track $index) {<span [class]="p.look">{{ p.text }}</span>}</span></div>
          }
        </div>
        @if (writes()) {
          <textarea #area spellcheck="false" autocomplete="off" [attr.aria-label]="name()" [wrap]="wraps() ? 'soft' : 'off'" [value]="text()" (input)="typed(area)" (keydown)="key($event, area)" (select)="moved(area)" (keyup)="moved(area)" (pointerup)="moved(area)"></textarea>
        }
      </div>
    </div>
  `,
})
export class Source {
  readonly name = input('Text');
  readonly text = input.required<string>();
  /** Number of the first line. */
  readonly first = input(1);
  /** Own numbers, '' for a line that is not there. */
  readonly nos = input<readonly (string | number)[] | null>(null);
  readonly writes = input(false, { transform: booleanAttribute });
  readonly sans = input(false, { transform: booleanAttribute });
  readonly wraps = input(true);
  readonly numbers = input(true);
  readonly signs = input(false, { transform: booleanAttribute });
  readonly markdown = input(false, { transform: booleanAttribute });
  readonly hits = input<readonly Hit[]>([]);
  readonly now = input(-1);
  readonly changed = input<ReadonlySet<number>>(new Set<number>());
  readonly marks = input<ReadonlySet<number>>(new Set<number>());
  /** Not called `change`: the field inside sends an event of that name, too, when it is left. */
  readonly edited = output<{ readonly at: number; readonly n: number; readonly text: string; readonly now: string }>();
  readonly undo = output<boolean>();
  /** [line, column] of the cursor, both as they are shown. */
  readonly place = output<readonly [number, number]>();
  private readonly box = viewChild.required<ElementRef<HTMLElement>>('box');
  private readonly area = viewChild<ElementRef<HTMLTextAreaElement>>('area');
  private last = '';

  protected readonly drawn = computed(() => {
    const by = new Map<number, Hit[]>();
    this.hits().forEach((h) => by.set(h.line, [...(by.get(h.line) ?? []), h]));
    const now = this.hits()[this.now()];
    const nos = this.nos();
    return this.text().split('\n').map((line, k) => {
      const no = k + this.first();
      const look = `${this.changed().has(no) ? 'changed ' : ''}${this.marks().has(no) ? 'marked' : ''}`;
      const found = by.get(no);
      let parts: Part[];
      if (found) {
        parts = [];
        let at = 0;
        for (const h of found) {
          if (h.from > at) parts.push({ text: line.slice(at, h.from), look: '' });
          parts.push({ text: line.slice(h.from, h.to), look: h === now ? 'hit now' : 'hit' });
          at = h.to;
        }
        parts.push({ text: line.slice(at), look: '' });
      } else if (this.signs()) parts = line.split(/([ \t]+)/).map((t) => (/^[ \t]/.test(t) ? { text: t, look: t.includes('\t') ? 'sign-tab' : 'sign-space' } : { text: t, look: '' }));
      else parts = this.markdown() ? marked(line) : [{ text: line, look: '' }];
      return { no: nos ? nos[k] : no, look, parts };
    });
  });

  constructor() {
    effect(() => {
      this.last = this.text();
    });
    effect(() => {
      const h = this.hits()[this.now()];
      if (h) untracked(() => this.show(h.line));
    });
  }

  show(line: number): void {
    requestAnimationFrame(() => this.box().nativeElement.querySelectorAll('.source-line')[line - this.first()]?.scrollIntoView({ block: 'center' }));
  }
  /** Marks letters in the field, after undo. */
  select(at: number, n: number): void {
    requestAnimationFrame(() => {
      const a = this.area()?.nativeElement;
      if (!a) return;
      a.focus();
      a.setSelectionRange(at, at + n);
    });
  }
  /** Puts something at the cursor, or around what is chosen. */
  put(before: string, after = '', line = false): void {
    const a = this.area()?.nativeElement;
    if (!a) return;
    a.focus();
    let from = a.selectionStart;
    const to = a.selectionEnd;
    if (line) from = a.value.lastIndexOf('\n', from - 1) + 1;
    a.setRangeText(before + a.value.slice(from, to) + after, from, to, 'end');
    if (!line && from === to) a.setSelectionRange(from + before.length, from + before.length);
    this.typed(a);
  }
  protected typed(a: HTMLTextAreaElement): void {
    const d = difference(this.last, a.value);
    if (!d) return;
    this.last = a.value;
    this.edited.emit({ ...d, now: a.value });
    this.moved(a);
  }
  protected moved(a: HTMLTextAreaElement): void {
    const before = a.value.slice(0, a.selectionStart);
    const start = before.lastIndexOf('\n') + 1;
    let line = this.first();
    for (let k = before.indexOf('\n'); k >= 0; k = before.indexOf('\n', k + 1)) line++;
    this.place.emit([line, before.length - start]);
  }
  protected key(e: KeyboardEvent, a: HTMLTextAreaElement): void {
    const ctrl = e.ctrlKey || e.metaKey;
    const k = e.key.toLowerCase();
    // the browser's own list of changes knows nothing of those that came from elsewhere
    if (ctrl && (k === 'z' || k === 'y')) this.undo.emit(k === 'z' && !e.shiftKey);
    else if (e.key === 'Tab' && !ctrl && !e.shiftKey && !e.altKey) {
      a.setRangeText('\t', a.selectionStart, a.selectionEnd, 'end');
      this.typed(a);
    } else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
