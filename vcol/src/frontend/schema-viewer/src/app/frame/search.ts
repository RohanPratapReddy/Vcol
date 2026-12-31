import { Component, ElementRef, computed, inject, signal, viewChild } from '@angular/core';
import { Found, find } from '../data/find';
import { Code } from '../state/code';
import { Prefs } from '../state/prefs';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';

const MOST = 12;

/** Finds tables and views in all open files. */
@Component({
  selector: 'v-search',
  imports: [Icon],
  host: { class: 'search' },
  template: `
    <v-icon name="search" />
    <input
      #field
      type="search"
      role="combobox"
      placeholder="Find tables and programs"
      [title]="'Find tables and programs (' + prefs.key('find') + ')'"
      aria-label="Find tables and programs"
      aria-autocomplete="list"
      aria-controls="search-list"
      [attr.aria-expanded]="open()"
      [attr.aria-activedescendant]="open() && found().length ? 'found-' + at() : null"
      [value]="text()"
      (input)="type(field.value)"
      (focus)="begin()"
      (blur)="shown.set(false)"
      (keydown)="key($event)"
    />
    @if (open()) {
      <div class="menu search-list" id="search-list" role="listbox" aria-label="Found">
        @for (f of found(); track f; let k = $index) {
          <div
            role="option"
            class="search-found"
            [id]="'found-' + k"
            [attr.aria-selected]="k === at()"
            [class.chosen]="k === at()"
            (pointerdown)="$event.preventDefault()"
            (click)="pick(f)"
          >
            <v-icon [name]="f.program ? 'file' : 'table'" />
            <span [class]="f.program ? 'sql-program' : 'table-name'">{{ f.name }}</span>
            <span class="menu-note">{{ f.note }}</span>
          </div>
        } @empty {
          <p class="search-none">Nothing found</p>
        }
      </div>
    }
  `,
})
export class Search {
  private readonly work = inject(Workspace);
  protected readonly prefs = inject(Prefs);
  private readonly code = inject(Code);
  private readonly field = viewChild.required<ElementRef<HTMLInputElement>>('field');
  protected readonly text = signal('');
  protected readonly shown = signal(false);
  protected readonly at = signal(0);
  protected readonly open = computed(() => this.shown() && this.text().trim() !== '');

  protected readonly found = computed<readonly Found[]>(() => {
    const s = this.text().trim().toLowerCase();
    return s ? find(this.work.files.open(), [s], MOST) : [];
  });

  focus(): void {
    const f = this.field().nativeElement;
    f.focus();
    f.select();
  }

  protected begin(): void {
    this.shown.set(true);
    // databases that nobody has unfolded yet are looked through as well
    for (const f of this.work.files.open()) {
      for (const d of f.databases() ?? []) if (!f.contents().has(d.name)) this.work.files.loadDatabase(f, d.name).catch(() => undefined);
    }
  }

  protected type(s: string): void {
    this.text.set(s);
    this.at.set(0);
    this.shown.set(true);
  }

  protected pick(f: Found): void {
    this.text.set('');
    this.shown.set(false);
    this.field().nativeElement.blur();
    if (f.program) this.code.openProgram(f.file, f.program);
    else this.work.openTable(f.file, f.database, f.name, f.view);
  }

  protected key(e: KeyboardEvent): void {
    const n = this.found().length;
    if (e.key === 'Escape') {
      this.text.set('');
      this.shown.set(false);
    } else if (e.key === 'ArrowDown' && n) this.at.update((k) => (k + 1) % n);
    else if (e.key === 'ArrowUp' && n) this.at.update((k) => (k + n - 1) % n);
    else if (e.key === 'Enter') {
      const f = this.found()[this.at()];
      if (f) this.pick(f);
    } else return;
    e.preventDefault();
  }
}
