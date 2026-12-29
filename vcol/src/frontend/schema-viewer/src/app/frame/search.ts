import { Component, ElementRef, computed, inject, signal, viewChild } from '@angular/core';
import type { ProgramInfo } from '../data/code';
import { count } from '../data/format';
import { Code } from '../state/code';
import { OpenFile } from '../state/files';
import { Prefs } from '../state/prefs';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';

interface Found {
  readonly file: OpenFile;
  readonly database: string;
  readonly name: string;
  readonly view: boolean;
  readonly program?: ProgramInfo;
  readonly note: string;
}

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
    if (!s) return [];
    const files = this.work.files.open();
    const out: (Found & { rank: number })[] = [];
    for (const file of files) {
      for (const p of file.programs()?.objects ?? []) {
        const k = p.name.toLowerCase().indexOf(s);
        if (k >= 0) out.push({ file, database: p.database, name: p.name, view: false, program: p, note: files.length > 1 ? `${file.name}, ${p.kind}` : p.kind, rank: k ? 1 : 0 });
      }
      for (const [database, c] of file.contents()) {
        const where = files.length > 1 ? `${file.name}, ${database}` : database;
        const add = (name: string, view: boolean, note: string): void => {
          const k = name.toLowerCase().indexOf(s);
          if (k >= 0) out.push({ file, database, name, view, note, rank: k ? 1 : 0 });
        };
        for (const t of c.tables) add(t.name, false, `${where}, ${count(t.rows)}`);
        for (const v of c.views) add(v, true, `${where}, view`);
      }
    }
    return out.sort((a, b) => a.rank - b.rank || a.name.localeCompare(b.name)).slice(0, MOST);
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
