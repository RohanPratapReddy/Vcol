import { Component, ElementRef, afterNextRender, inject, input, output } from '@angular/core';
import { Icon } from './icon';
import type { IconName } from './icons';

export interface MenuItem {
  readonly label: string;
  /** Short, at the right: a shortcut, or what a name alone does not say. */
  readonly note?: string;
  readonly icon?: IconName;
  /** A line above it. */
  readonly line?: boolean;
  /** What it does; without it the entry is pale. */
  readonly run?: () => void;
}

export const LATER = 'Not built yet';

/** A list of commands below its button. It stands in an element of the class `anchor`, together with that button. */
@Component({
  selector: 'v-menu',
  imports: [Icon],
  host: {
    class: 'menu',
    role: 'menu',
    '(keydown)': 'key($event)',
    '(document:pointerdown)': 'outside($event)',
  },
  template: `
    @for (item of items(); track $index) {
      @if (item.line) {
        <div class="menu-line" role="separator"></div>
      }
      <button type="button" role="menuitem" tabindex="-1" [attr.aria-disabled]="!item.run" [title]="item.run ? '' : later" (click)="pick(item)">
        <span class="menu-sign">
          @if (item.icon) {
            <v-icon [name]="item.icon" />
          }
        </span>
        <span>{{ item.label }}</span>
        @if (item.note) {
          <span class="menu-note">{{ item.note }}</span>
        }
      </button>
    }
  `,
})
export class Menu {
  readonly items = input.required<readonly MenuItem[]>();
  readonly closed = output<void>();
  protected readonly later = LATER;
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  private readonly before = document.activeElement as HTMLElement | null;

  constructor() {
    afterNextRender(() => this.entries()[0]?.focus());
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
    if (!this.host.closest('.anchor')?.contains(e.target as Node)) this.closed.emit();
  }

  protected key(e: KeyboardEvent): void {
    const all = this.entries();
    const at = all.indexOf(document.activeElement as HTMLElement);
    const go = (k: number): void => all[(k + all.length) % all.length]?.focus();
    switch (e.key) {
      case 'ArrowDown':
        go(at + 1);
        break;
      case 'ArrowUp':
        go(at - 1);
        break;
      case 'Home':
        go(0);
        break;
      case 'End':
        go(all.length - 1);
        break;
      case 'Escape':
        this.before?.focus();
        this.closed.emit();
        break;
      case 'Tab':
        this.closed.emit();
        return;
      default:
        return;
    }
    e.preventDefault();
    e.stopPropagation();
  }
}
