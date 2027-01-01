import { Component, computed, inject, signal } from '@angular/core';
import { Icon } from '../ui/icon';
import { Computer, PAGE } from '../pc/computer';
import { Link } from '../wire/link';
import { Shell } from './shell';
import type { LeftRow } from './use';

@Component({
  selector: 'v-left',
  imports: [Icon],
  host: { class: 'left', role: 'complementary', 'aria-label': 'List' },
  template: `
    @if (shell.use(); as u) {
      <div class="left-tabs" role="tablist">
        @for (p of u.panes(); track $index) {
          <button type="button" role="tab" [attr.aria-selected]="$index === u.pane()" (click)="u.pane.set($index)">{{ p }}</button>
        }
        <button type="button" class="sq" aria-label="Hide the list" (click)="shell.turn('left')"><v-icon name="hide-programs-list" /></button>
      </div>
      <input #f class="left-filter" type="search" placeholder="Filter by name" aria-label="Filter by name" [value]="filter()" (input)="filter.set(f.value)" />
      <div class="left-list" role="tree" (keydown)="key($event)">
        @for (g of groups(); track g.title + $index) {
          @if (g.title) {
            <h3>
              {{ g.title }}
              @if (g.add; as a) {
                <button type="button" class="sq" [attr.aria-label]="a.word" [title]="a.word" (click)="a.run()"><v-icon name="add" /></button>
              }
            </h3>
          }
          @for (r of g.rows; track r.key) {
            <div class="left-row" role="treeitem" tabindex="0" [class.chosen]="r.key === chosen()" [attr.aria-selected]="r.key === chosen()" [attr.aria-expanded]="r.open ?? null" [attr.aria-level]="(r.deep ?? 0) + 1" [style.padding-left.px]="4 + 16 * (r.deep ?? 0)" (click)="r.run()" (contextmenu)="menu($event, r)">
              <span class="fold">
                @if (r.open !== undefined) {
                  <button type="button" class="fold" tabindex="-1" [attr.aria-label]="r.open ? 'Fold' : 'Unfold'" (click)="$event.stopPropagation(); r.turn?.()"><v-icon [name]="r.open ? 'fold' : 'unfold'" /></button>
                }
              </span>
              <v-icon [name]="r.icon" [class]="r.look ?? ''" />
              <span class="cut {{ r.look ?? '' }}" [title]="r.name">{{ r.name }}</span>
              @if (r.right) {
                <span class="small">{{ r.right }}</span>
              }
            </div>
          }
        }
      </div>
      <div class="left-foot"><span class="cut">{{ u.foot() }}</span></div>
    }
  `,
})
export class Left {
  protected readonly shell = inject(Shell);
  private readonly pc = inject(Computer);
  private readonly link = inject(Link);
  protected readonly filter = signal('');
  /** Which row is the one that is shown: also one of this computer, of which the uses know nothing. */
  protected readonly chosen = computed(() => {
    const p = this.shell.now();
    if (p?.key !== PAGE) return this.shell.use()?.chosen() ?? '';
    const at = (p.inputs['at'] as { now(): { folder: number } | null }).now();
    return at ? `${PAGE}:${at.folder}` : '';
  });
  protected readonly groups = computed(() => {
    const u = this.shell.use();
    const own = u?.left() ?? [];
    // before a file is open one begins here; afterwards what is in the file comes first
    const pc = u?.computer && this.pc.looked() && !(this.shell.joined() && u === this.shell.uses()[0] && !this.pc.whole()) ? [this.pc.group(u, this.link)] : [];
    const all = u?.place() ? [...own, ...pc] : [...pc, ...own];
    const t = this.filter().trim().toLowerCase();
    return t ? all.map((g) => ({ ...g, rows: g.rows.filter((r) => r.name.toLowerCase().includes(t)) })) : all;
  });

  protected menu(e: MouseEvent, r: LeftRow): void {
    if (r.menu) this.shell.menu(e, r.menu());
    else e.preventDefault();
  }
  protected key(e: KeyboardEvent): void {
    const el = (e.target as HTMLElement).closest<HTMLElement>('.left-row');
    if (!el) return;
    const all = [...(e.currentTarget as HTMLElement).querySelectorAll<HTMLElement>('.left-row')];
    const at = all.indexOf(el);
    const open = el.getAttribute('aria-expanded');
    if (e.key === 'ArrowDown') all[at + 1]?.focus();
    else if (e.key === 'ArrowUp') all[at - 1]?.focus();
    else if (e.key === 'Enter' || e.key === ' ') el.click();
    else if ((e.key === 'ArrowRight' && open === 'false') || (e.key === 'ArrowLeft' && open === 'true')) el.querySelector<HTMLElement>('button.fold')?.click();
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
