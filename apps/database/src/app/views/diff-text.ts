import { Component, computed, input, signal } from '@angular/core';
import { Carry, DiffLine, Part, colour } from '../data/code';

/** Unchanged lines beside a change that stay visible, and how many it takes before the rest is folded. */
const NEAR = 3;
const LONG = 14;

type Shown = { readonly line: DiffLine; readonly parts: readonly Part[]; readonly fold?: undefined } | { readonly fold: number; readonly at: number };

/** Two states of a text, one line below the other, with both line numbers. */
@Component({
  selector: 'v-diff',
  host: { class: 'diff' },
  template: `
    @for (s of shown(); track $index) {
      @if (s.fold !== undefined) {
        <button type="button" class="diff-fold" (click)="open(s.at)">{{ s.fold }} more lines, no change</button>
      } @else {
        <div class="diff-line" [class.added]="s.line.sign === '+'" [class.gone]="s.line.sign === '-'">
          <span class="diff-no">{{ s.line.was }}</span><span class="diff-no">{{ s.line.now }}</span><span class="diff-sign">{{ s.line.sign === '-' ? '−' : s.line.sign }}</span><span class="diff-text">@for (p of s.parts; track $index) {<span [class]="p.look">{{ p.text }}</span>}</span>
        </div>
      }
    }
  `,
})
export class DiffText {
  readonly lines = input.required<readonly DiffLine[]>();
  private readonly opened = signal<ReadonlySet<number>>(new Set());

  protected readonly shown = computed<readonly Shown[]>(() => {
    const all = this.lines();
    const out: Shown[] = [];
    let was: Carry = 0;
    let now: Carry = 0;
    // each side has its own open comments and texts
    const parts = all.map((l) => {
      const c = colour(l.text, l.sign === '-' ? was : now);
      if (l.sign !== '+') was = l.sign === ' ' ? colour(l.text, was).carry : c.carry;
      if (l.sign !== '-') now = c.carry;
      return c.parts;
    });
    const some = all.some((l) => l.sign !== ' ');
    for (let k = 0; k < all.length; ) {
      let end = k;
      while (end < all.length && all[end]!.sign === ' ') end++;
      const from = k === 0 ? 0 : k + NEAR;
      const to = end === all.length ? end : end - NEAR;
      const fold = some && end - k > LONG && to - from > 3 && !this.opened().has(k) ? [from, to] : null;
      for (let j = k; j < Math.max(end, k + 1); j++) {
        if (fold && j === fold[0]) {
          out.push({ fold: fold[1]! - fold[0]!, at: k });
          j = fold[1]! - 1;
        } else out.push({ line: all[j]!, parts: parts[j]! });
      }
      k = Math.max(end, k + 1);
    }
    return out;
  });

  protected open(at: number): void {
    this.opened.update((s) => new Set(s).add(at));
  }
}
