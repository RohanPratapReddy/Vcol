import { Component, ElementRef, computed, inject, signal } from '@angular/core';
import { count, plural } from '../data/format';
import { OpenFile } from '../state/files';
import { Prefs } from '../state/prefs';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import type { IconName } from '../ui/icons';
import { VcolError, messageOf } from '../wire/connection';
import { ProgramsList } from './programs-list';

interface Line {
  readonly id: string;
  readonly level: number;
  readonly icon: IconName;
  readonly label: string;
  readonly title?: string;
  readonly note: string;
  /** null: nothing to unfold. */
  readonly open: boolean | null;
  readonly table: boolean;
  readonly chosen: boolean;
  readonly pick: () => void;
}

/** The left pane: files, databases, tables. */
@Component({
  selector: 'v-side-pane',
  imports: [Icon, ProgramsList],
  host: { class: 'side-pane', role: 'navigation', '[attr.aria-label]': "work.side() === 'programs' ? 'Programs' : 'Databases'" },
  template: `
    <div class="side-head">
      <button type="button" class="side-tab" [class.chosen]="work.side() === 'databases'" [attr.aria-pressed]="work.side() === 'databases'" (click)="work.side.set('databases')">Databases</button>
      <button type="button" class="side-tab" [class.chosen]="work.side() === 'programs'" [attr.aria-pressed]="work.side() === 'programs'" (click)="work.side.set('programs')">Programs</button>
      <button type="button" class="plain small" title="Hide (Ctrl+B)" aria-label="Hide the list" (click)="prefs.side.set(false)"><v-icon name="close" /></button>
    </div>
    @if (work.side() === 'programs') {
      <v-programs />
    } @else {
    <input #filter class="field side-filter" type="search" placeholder="Filter by name" aria-label="Filter by name" [value]="text()" (input)="text.set(filter.value)" />
    <div class="side-list">
      @if (work.files.open().length) {
        <div class="side-group">
          <span>This computer</span>
          <button type="button" class="plain small" title="Open a file" aria-label="Open a file" (click)="work.area.set('files')"><v-icon name="plus" /></button>
        </div>
        <div role="tree" aria-label="Files and tables" (keydown)="key($event)">
          @for (l of lines(); track l.id; let k = $index) {
            <div
              role="treeitem"
              class="side-line"
              [attr.aria-level]="l.level"
              [attr.aria-expanded]="l.open"
              [attr.aria-selected]="l.chosen"
              [class.chosen]="l.chosen"
              [class]="'level-' + l.level"
              [tabindex]="k === at() ? 0 : -1"
              [title]="l.title ?? l.label"
              (focus)="focused.set(l.id)"
              (click)="l.pick()"
            >
              <span class="side-fold">
                @if (l.open !== null) {
                  <v-icon [name]="l.open ? 'fold' : 'unfold'" />
                }
              </span>
              <v-icon [name]="l.icon" />
              <span class="side-label" [class.table-name]="l.table">{{ l.label }}</span>
              <span class="side-note">{{ l.note }}</span>
            </div>
          } @empty {
            <p class="side-none">Nothing has this name.</p>
          }
        </div>
      } @else {
        <p class="side-none">No file is open yet.</p>
      }
    </div>
    }
    <div class="side-foot">
      <span>{{ foot() }}</span>
      @if (approved()) {
        <span title="Its programs are approved on this computer"><v-icon name="check" /><span class="unseen">approved</span></span>
      }
    </div>
  `,
})
export class SidePane {
  protected readonly work = inject(Workspace);
  protected readonly prefs = inject(Prefs);
  protected readonly text = signal('');
  protected readonly focused = signal('');
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  /** What somebody has folded or unfolded; everything else follows the rule in `lines`. */
  private readonly folds = signal<ReadonlyMap<string, boolean>>(new Map());

  protected readonly lines = computed<readonly Line[]>(() => {
    const wanted = this.text().trim().toLowerCase();
    const folds = this.folds();
    const now = this.work.area() === 'work' ? this.work.tab() : null;
    const out: Line[] = [];
    for (const f of this.work.files.open()) {
      const fold = `f ${f.key}`;
      const open = wanted !== '' || (folds.get(fold) ?? true);
      const inside: Line[] = [];
      for (const [k, d] of (f.databases() ?? []).entries()) {
        const id = `d ${f.key} ${d.name}`;
        const c = f.contents().get(d.name);
        const unfolded = (wanted !== '' && !!c) || (folds.get(id) ?? k === 0);
        const names = [
          ...(c?.tables ?? []).map((t) => ({ name: t.name, view: false, note: count(t.rows) })),
          ...(c?.views ?? []).map((name) => ({ name, view: true, note: 'view' })),
        ].filter((t) => !wanted || t.name.toLowerCase().includes(wanted));
        if (wanted && !names.length && !d.name.toLowerCase().includes(wanted)) continue;
        inside.push({
          id, level: 2, icon: 'database', label: d.name, open: unfolded, table: false, chosen: false,
          note: unfolded ? 'database' : plural(d.tables, 'table'),
          pick: () => this.foldDatabase(f, d.name, id, !unfolded),
        });
        if (!unfolded) continue;
        for (const t of names) {
          inside.push({
            id: `t ${f.key} ${d.name} ${t.name}`, level: 3, icon: 'table', label: t.name, note: t.note, open: null, table: true,
            chosen: now?.file === f && now.database === d.name && now.name === t.name,
            pick: () => this.work.openTable(f, d.name, t.name, t.view),
          });
        }
      }
      if (wanted && !inside.length && !f.name.toLowerCase().includes(wanted)) continue;
      out.push({
        id: fold, level: 1, icon: 'file', label: f.name, title: f.problem() ?? `${f.place}/${f.name}`, note: f.problem() ? 'error' : '',
        open, table: false, chosen: false,
        pick: () => {
          this.work.files.active.set(f);
          this.fold(fold, !open);
        },
      });
      if (open) out.push(...inside);
    }
    return out;
  });

  /** The one line that Tab reaches: the last one that had the focus, else the chosen one. */
  protected readonly at = computed(() => {
    const all = this.lines();
    const k = all.findIndex((l) => l.id === this.focused());
    return k >= 0 ? k : Math.max(0, all.findIndex((l) => l.chosen));
  });

  protected readonly foot = computed(() => {
    const f = this.work.files.active();
    if (!f) return 'nothing open';
    const p = f.programs();
    return f.name + (p?.revision ? `, revision ${count(p.revision)}` : '') + (p && !p.approved ? ', not approved' : '');
  });
  protected readonly approved = computed(() => {
    const p = this.work.files.active()?.programs();
    return !!p && p.approved && p.objects.length > 0;
  });

  private fold(id: string, open: boolean): void {
    this.folds.update((m) => new Map(m).set(id, open));
  }

  private foldDatabase(f: OpenFile, name: string, id: string, open: boolean): void {
    this.fold(id, open);
    if (!open || f.contents().has(name)) return;
    this.work.files.loadDatabase(f, name).catch((e: unknown) => {
      if (!(e instanceof VcolError && e.quiet)) this.work.note.set(messageOf(e));
    });
  }

  protected key(e: KeyboardEvent): void {
    const all = this.lines();
    const at = this.at();
    const line = all[at];
    if (!line) return;
    let to = at;
    switch (e.key) {
      case 'ArrowDown':
        to = at + 1;
        break;
      case 'ArrowUp':
        to = at - 1;
        break;
      case 'Home':
        to = 0;
        break;
      case 'End':
        to = all.length - 1;
        break;
      case 'ArrowRight':
        if (line.open === false) line.pick();
        else if (line.open) to = at + 1;
        break;
      case 'ArrowLeft':
        if (line.open) line.pick();
        else while (to > 0 && all[to]!.level >= line.level) to--;
        break;
      case 'Enter':
      case ' ':
        line.pick();
        break;
      default:
        return;
    }
    e.preventDefault();
    this.host.querySelectorAll<HTMLElement>('[role=treeitem]')[to]?.focus();
  }
}
