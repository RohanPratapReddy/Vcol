import { Component, inject } from '@angular/core';
import { Tab, TableTab, Workspace } from '../state/workspace';
import { Moving } from '../state/moving';
import { Icon } from '../ui/icon';

@Component({
  selector: 'v-tab-bar',
  imports: [Icon],
  host: { class: 'tab-bar' },
  template: `
    <div class="tab-list" (keydown)="key($event)">
      <span class="unseen" role="tablist" aria-label="Open tabs" [attr.aria-owns]="owns()"></span>
      @for (t of work.tabs(); track t.id) {
        <div class="tab" [class.chosen]="t === work.now()" (auxclick)="$event.button === 1 && work.closeTab(t)" (pointerdown)="grab($event, t)">
          <button
            type="button"
            role="tab"
            [class]="look(t)"
            [id]="'tab-' + $index"
            [attr.aria-selected]="t === work.now()"
            [tabindex]="t === work.now() ? 0 : -1"
            [title]="where(t)"
            (click)="work.show(t)"
          >
            {{ name(t) }}@if (dirty(t)) {<span class="tab-dirty" title="not saved">●</span>}
          </button>
          <button type="button" class="plain small" [attr.aria-label]="'Close ' + name(t)" title="Close" (click)="work.closeTab(t)"><v-icon name="close" /></button>
        </div>
      }
    </div>
  `,
})
export class TabBar {
  protected readonly work = inject(Workspace);
  private readonly moving = inject(Moving);

  /** A table can be drawn beside or below the one that is shown. */
  protected grab(e: PointerEvent, t: Tab): void {
    if (t instanceof TableTab && !t.gone() && e.pointerType !== 'touch') this.moving.start(e, { what: 'table', name: t.name, tab: t });
  }

  /** The close buttons lie between the tabs, and a list of tabs may hold nothing but tabs. */
  protected readonly owns = (): string => this.work.tabs().map((_, k) => `tab-${k}`).join(' ');
  protected readonly name = (t: Tab): string => (t instanceof TableTab ? t.name : t.name());
  protected readonly look = (t: Tab): string => (t instanceof TableTab ? 'table-name' : t.kind === 'program' ? 'sql-program' : '');
  protected readonly dirty = (t: Tab): boolean => !(t instanceof TableTab) && t.dirty();
  protected readonly where = (t: Tab): string => `${t.file.name}, ${t instanceof TableTab ? t.database : t.database()}, ${this.name(t)}`;

  protected key(e: KeyboardEvent): void {
    const all = this.work.tabs();
    const now = this.work.now();
    if (!now || !all.length) return;
    const at = all.indexOf(now);
    let next: Tab | undefined;
    if (e.key === 'ArrowRight') next = all[(at + 1) % all.length];
    else if (e.key === 'ArrowLeft') next = all[(at + all.length - 1) % all.length];
    else if (e.key === 'Delete') this.work.closeTab(now);
    else return;
    e.preventDefault();
    if (!next) return;
    this.work.show(next);
    document.getElementById(`tab-${all.indexOf(next)}`)?.focus();
  }
}
