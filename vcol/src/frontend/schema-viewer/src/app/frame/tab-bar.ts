import { Component, inject } from '@angular/core';
import { TableTab, Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';

@Component({
  selector: 'v-tab-bar',
  imports: [Icon],
  host: { class: 'tab-bar' },
  template: `
    <div class="tab-list" role="tablist" aria-label="Open tables" (keydown)="key($event)">
      @for (t of work.tabs(); track t.id) {
        <div class="tab" role="presentation" [class.chosen]="t === work.tab()" (auxclick)="$event.button === 1 && work.closeTab(t)">
          <button
            type="button"
            role="tab"
            class="table-name"
            [id]="'tab-' + $index"
            [attr.aria-selected]="t === work.tab()"
            [tabindex]="t === work.tab() ? 0 : -1"
            [title]="t.file.name + ', ' + t.database + ', ' + t.name"
            (click)="work.show(t)"
          >
            {{ t.name }}
          </button>
          <button type="button" class="plain small" [attr.aria-label]="'Close ' + t.name" title="Close" (click)="work.closeTab(t)"><v-icon name="close" /></button>
        </div>
      }
    </div>
  `,
})
export class TabBar {
  protected readonly work = inject(Workspace);

  protected key(e: KeyboardEvent): void {
    const all = this.work.tabs();
    const now = this.work.tab();
    if (!now || !all.length) return;
    const at = all.indexOf(now);
    let next: TableTab | undefined;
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
