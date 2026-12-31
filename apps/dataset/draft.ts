import { WritableSignal, computed, signal } from '@angular/core';
import type { Page } from '../../packages/common/frame/use';

/** Something that is worked on: what is there, what was before, what was saved. */
export class Draft<T> {
  page: Page | null = null;
  private readonly now: WritableSignal<T>;
  private readonly saved: WritableSignal<string>;
  private readonly past = signal<readonly (readonly [string, T])[]>([]);
  private readonly later = signal<readonly (readonly [string, T])[]>([]);
  constructor(first: T, fresh = false) {
    this.now = signal(first);
    this.saved = signal(fresh ? '' : JSON.stringify(first));
  }
  readonly text = computed(() => this.now());
  readonly dirty = computed(() => JSON.stringify(this.now()) !== this.saved());
  readonly undoes = computed(() => this.past().at(-1)?.[0] ?? '');
  readonly changes = computed(() => this.past().length);
  set(word: string, to: T): void {
    if (JSON.stringify(to) === JSON.stringify(this.now())) return;
    this.past.update((p) => [...p, [word, this.now()] as const].slice(-200));
    this.later.set([]);
    this.now.set(to);
    this.shows();
  }
  /** The last step was only a try: it goes without a trace. */
  back(): void {
    const s = this.past().at(-1);
    if (!s) return;
    this.past.update((p) => p.slice(0, -1));
    this.now.set(s[1]);
    this.shows();
  }
  undo(): void {
    const s = this.past().at(-1);
    if (!s) return;
    const was = this.now();
    this.back();
    this.later.update((l) => [...l, [s[0], was]]);
  }
  redo(): void {
    const s = this.later().at(-1);
    if (!s) return;
    this.later.update((l) => l.slice(0, -1));
    this.past.update((p) => [...p, [s[0], this.now()]]);
    this.now.set(s[1]);
    this.shows();
  }
  settled(to: T = this.now()): void {
    this.now.set(to);
    this.saved.set(JSON.stringify(to));
    this.past.set([]);
    this.later.set([]);
    this.shows();
  }
  protected shows(): void {
    this.page?.mark.set(this.dirty());
  }
}
