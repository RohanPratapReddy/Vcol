import { Component, ElementRef, afterNextRender, inject, input, output } from '@angular/core';
import { Icon } from './icon';
import type { IconName } from './icons';

export interface MenuItem {
  readonly label: string;
  /** At the right: a key, or what the name alone does not say. */
  readonly note?: string;
  readonly icon?: IconName;
  /** Only words above the entries that follow. */
  readonly head?: boolean;
  /** A line above it. */
  readonly line?: boolean;
  /** Something that cannot be undone. */
  readonly care?: boolean;
  /** Without it the entry is pale; `why` says the reason. */
  readonly run?: (() => unknown) | null;
  readonly why?: string;
}

/** A list of commands: below its button in an element of the class `anchor`, or at a point of the window. */
@Component({
  selector: 'v-menu',
  imports: [Icon],
  host: {
    class: 'menu',
    role: 'menu',
    '[class.at]': '!!at()',
    '[style.left.px]': 'at()?.x',
    '[style.top.px]': 'at()?.y',
    '(keydown)': 'key($event)',
    '(document:pointerdown)': 'outside($event)',
  },
  template: `
    @for (item of items(); track $index) {
      @if (item.line) {
        <div class="menu-line" role="separator"></div>
      }
      @if (item.head) {
        <div class="menu-head">{{ item.label }}</div>
      } @else {
      <button type="button" role="menuitem" tabindex="-1" [attr.aria-disabled]="!item.run" [title]="item.run ? '' : (item.why ?? '')" (click)="pick(item)">
        <span class="menu-sign">
          @if (item.icon) {
            <v-icon [name]="item.icon" />
          }
        </span>
        <span [class.amb]="item.care">{{ item.label }}</span>
        @if (item.note) {
          <span class="menu-note">{{ item.note }}</span>
        }
      </button>
      }
    }
  `,
})
export class Menu {
  readonly items = input.required<readonly MenuItem[]>();
  readonly at = input<{ readonly x: number; readonly y: number } | null>(null);
  readonly closed = output<void>();
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  private readonly before = document.activeElement as HTMLElement | null;

  constructor() {
    afterNextRender(() => {
      const box = this.host.getBoundingClientRect();
      if (box.right > innerWidth - 8) this.host.style.left = this.at() ? `${Math.max(8, innerWidth - box.width - 8)}px` : 'auto';
      if (box.right > innerWidth - 8 && !this.at()) this.host.style.right = '0';
      if (box.bottom > innerHeight - 8 && this.at()) this.host.style.top = `${Math.max(8, innerHeight - box.height - 8)}px`;
      this.entries()[0]?.focus();
    });
  }

  private entries(): HTMLElement[] {
    return [...this.host.querySelectorAll<HTMLElement>('[role=menuitem]')];
  }

  protected pick(item: MenuItem): void {
    if (!item.run) return;
    this.before?.focus();
    this.closed.emit();
    item.run();
  }

  protected outside(e: Event): void {
    const inside = this.at() ? this.host : (this.host.closest('.anchor') ?? this.host);
    if (!inside.contains(e.target as Node)) this.closed.emit();
  }

  protected key(e: KeyboardEvent): void {
    const all = this.entries();
    const now = all.indexOf(document.activeElement as HTMLElement);
    const go = (k: number): void => all[(k + all.length) % all.length]?.focus();
    if (e.key === 'ArrowDown') go(now + 1);
    else if (e.key === 'ArrowUp') go(now - 1);
    else if (e.key === 'Home') go(0);
    else if (e.key === 'End') go(all.length - 1);
    else if (e.key === 'Escape') {
      this.before?.focus();
      this.closed.emit();
    } else if (e.key === 'Tab') return this.closed.emit();
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
