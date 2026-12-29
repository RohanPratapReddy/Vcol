import { Component, ElementRef, computed, inject, input, signal } from '@angular/core';
import { ProgramHead, ProgramInfo, ProgramKind, eventWords, sideWords } from '../data/code';
import { Code, qvcol } from '../state/code';
import type { CodeTab } from '../state/code-tab';
import type { OpenFile } from '../state/files';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { Menu, MenuItem } from '../ui/menu';

const TITLES: Readonly<Record<ProgramKind, string>> = { trigger: 'Triggers', function: 'Functions', procedure: 'Procedures', script: 'Scripts' };
type Setting = 'time' | 'events' | 'table' | 'each' | 'condition';

/** The first lines of a trigger as a sentence, whose words can be changed. */
@Component({
  selector: 'v-trigger-line',
  host: { class: 'trigger-line anchor', '(document:pointerdown)': 'outside($event)', '(keydown.escape)': 'open.set(null)' },
  template: `
    <button type="button" (click)="toggle('time')">{{ time() }}</button>&ngsp;<button type="button" (click)="toggle('events')">{{ events() }}</button>&ngsp;on&ngsp;
    <button type="button" class="table-name" (click)="toggle('table')">{{ head().table }}</button>, for each&ngsp;
    <button type="button" (click)="toggle('each')">{{ head().each ?? 'row' }}</button>,&ngsp;
    <button type="button" (click)="toggle('condition')">{{ head().condition ? 'with a condition' : 'always' }}</button>
    @if (open(); as o) {
      <div class="menu trigger-set" role="group" aria-label="Setting of the trigger">
        @switch (o) {
          @case ('time') {
            @for (x of times; track x.name) {
              <label><input type="radio" name="time" [checked]="time() === x.name" (change)="set({ time: x.name })" />{{ x.name }}<small>{{ x.note }}</small></label>
            }
          }
          @case ('events') {
            @for (x of kinds; track x) {
              <label><input type="checkbox" [checked]="has(x)" [disabled]="has(x) && (head().events?.length ?? 0) < 2" (change)="event(x)" />{{ x }}</label>
            }
            <label class="trigger-fields">Only for the fields<input #f class="field" type="text" placeholder="all" spellcheck="false" [value]="head().columns?.join(', ') ?? ''" [disabled]="!has('update')" (change)="fields(f.value)" /></label>
          }
          @case ('table') {
            @for (x of tables(); track x) {
              <label><input type="radio" name="table" [checked]="x === head().table" (change)="set({ table: x })" />{{ x }}</label>
            }
          }
          @case ('each') {
            <label><input type="radio" name="each" [checked]="head().each !== 'statement'" (change)="set({ each: 'row' })" />row</label>
            <label><input type="radio" name="each" [checked]="head().each === 'statement'" (change)="set({ each: 'statement' })" />statement</label>
          }
          @case ('condition') {
            <label class="trigger-fields">Only when<input #c class="field code" type="text" placeholder="always" spellcheck="false" [value]="head().condition ?? ''" (change)="set({ condition: c.value.trim() || null })" /></label>
          }
        }
      </div>
    }
  `,
})
export class TriggerLine {
  readonly tab = input.required<CodeTab>();
  readonly head = input.required<ProgramHead>();
  private readonly code = inject(Code);
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  protected readonly open = signal<Setting | null>(null);
  protected readonly times = [
    { name: 'before', note: 'can refuse' },
    { name: 'after', note: '' },
    { name: 'after commit', note: '' },
  ] as const;
  protected readonly kinds = ['insert', 'update', 'delete'] as const;
  protected readonly time = computed(() => (this.head().time ?? 'before').replaceAll('_', ' '));
  protected readonly events = computed(() => eventWords(this.head()));
  protected readonly tables = computed(() => (this.tab().file.contents().get(this.tab().database())?.tables ?? []).map((t) => t.name));

  protected has(x: string): boolean {
    return this.head().events?.includes(x) ?? false;
  }

  protected toggle(s: Setting): void {
    this.open.set(this.open() === s ? null : s);
  }

  protected set(o: Readonly<Record<string, unknown>>): void {
    void this.code.setting(this.tab(), o);
  }

  protected event(x: string): void {
    const now = this.head().events ?? [];
    const events = this.kinds.filter((k) => (k === x ? !now.includes(k) : now.includes(k)));
    this.set({ events, ...(events.includes('update') ? {} : { columns: [] }) });
  }

  protected fields(s: string): void {
    this.set({ columns: s.split(',').map((x) => x.trim()).filter(Boolean) });
  }

  protected outside(e: Event): void {
    if (this.open() && !this.host.contains(e.target as Node)) this.open.set(null);
  }
}

/** The programs of the file that is chosen above. */
@Component({
  selector: 'v-programs',
  imports: [Icon, Menu, TriggerLine],
  host: { class: 'programs', '(keydown)': 'key($event)' },
  template: `
    <input #filter class="field side-filter" type="search" placeholder="Filter by name or table" aria-label="Filter by name or table" [value]="text()" (input)="text.set(filter.value)" />
    <div class="side-list">
      @if (work.files.active(); as f) {
        <button type="button" class="program" [class.chosen]="work.code()?.kind === 'commands' && work.code()?.file === f" (click)="code.openCommands(f)"><span class="side-label">Commands</span><span class="side-note">{{ qvcol(f) }}</span></button>
        @for (g of groups(); track g.kind) {
          <div class="side-group">
            <button type="button" class="program-fold" [attr.aria-expanded]="!shut().has(g.kind)" (click)="fold(g.kind)"><v-icon [name]="shut().has(g.kind) ? 'unfold' : 'fold'" />{{ titles[g.kind] }}</button>
            @if (g.kind === 'trigger' && g.programs.length > 1) {
              <button type="button" class="plain small" title="Select several" aria-label="Select several triggers" [attr.aria-pressed]="ticking()" [disabled]="f.programs()?.approved === false" (click)="tickingOn(!ticking())"><v-icon name="ticked" /></button>
            }
            <button type="button" class="plain small" [title]="'New ' + g.kind" [attr.aria-label]="'New ' + g.kind" [disabled]="f.programs()?.approved === false" (click)="code.newProgram(f, g.kind)"><v-icon name="plus" /></button>
          </div>
          @if (!shut().has(g.kind)) {
            @if (g.kind === 'trigger' && ticking()) {
              <div class="tick-bar" role="group" aria-label="The triggers that are ticked">
                <label><input type="checkbox" [checked]="picked().length === g.programs.length" [indeterminate]="picked().length > 0 && picked().length < g.programs.length" (change)="tickAll(g.programs)" />{{ picked().length ? picked().length + ' of ' + g.programs.length : 'All' }}</label>
                <button type="button" class="link" [disabled]="working() || !offOnes().length" (click)="turn(f, false)">Switch on</button>
                <button type="button" class="link" [disabled]="working() || offOnes().length === picked().length" (click)="turn(f, true)">Switch off</button>
                <button type="button" class="link" [disabled]="working() || !picked().length" (click)="code.removeMany(f, picked(), done)">Delete</button>
              </div>
            }
            @for (p of g.programs; track p.database + p.name) {
              <div class="program-place anchor" [class.chosen]="chosen() === p">
                @if (ticking() && p.kind === 'trigger') {
                  <input type="checkbox" class="tick" [attr.aria-label]="p.name" [checked]="ticks().has(idOf(p))" (change)="tick(p)" />
                }
                <button type="button" class="program" [title]="p.name + ', ' + p.database" (click)="code.openProgram(f, p)"><span class="side-label" [class.sql-program]="chosen() === p">{{ p.name }}</span>
                  @if (chosen() !== p) {
                    <span class="side-note">{{ side(p) }}</span>
                  }
                </button>
                @if (chosen() === p) {
                  <button type="button" class="plain small" title="More" [attr.aria-label]="'More for ' + p.name" aria-haspopup="menu" [attr.aria-expanded]="more()" (click)="more.set(!more())"><v-icon name="more" /></button>
                  @if (more()) {
                    <v-menu [items]="items(p)" (closed)="more.set(false)" />
                  }
                }
              </div>
              @if (chosen() === p && p.kind === 'trigger' && work.code()?.head(); as h) {
                <v-trigger-line [tab]="work.code()!" [head]="h" />
              }
            } @empty {
              @if (text().trim() === '') {
                <p class="side-none">none</p>
              }
            }
          }
        }
      } @else {
        <p class="side-none">No file is open yet.</p>
      }
    </div>
  `,
})
export class ProgramsList {
  protected readonly work = inject(Workspace);
  protected readonly code = inject(Code);
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  protected readonly titles = TITLES;
  protected readonly side = sideWords;
  protected readonly qvcol = qvcol;
  protected readonly text = signal('');
  protected readonly more = signal(false);
  protected readonly shut = signal<ReadonlySet<ProgramKind>>(new Set());

  protected readonly groups = computed(() => {
    const f = this.work.files.active();
    const wanted = this.text().trim().toLowerCase();
    return f ? this.code.groups(f).map((g) => ({ ...g, programs: g.programs.filter((p) => !wanted || p.name.toLowerCase().includes(wanted) || !!p.table?.toLowerCase().includes(wanted)) })) : [];
  });

  protected readonly chosen = computed<ProgramInfo | null>(() => {
    const t = this.work.area() === 'work' ? this.work.code() : null;
    return t?.kind === 'program' ? this.code.find(t) : null;
  });

  protected readonly ticking = signal(false);
  protected readonly working = signal(false);
  protected readonly ticks = signal<ReadonlySet<string>>(new Set());
  protected readonly idOf = (p: ProgramInfo): string => `${p.database} ${p.name}`;
  /** Those that are ticked and still in the list: a filter takes the others out. */
  protected readonly picked = computed(() => (this.ticking() ? (this.groups().find((g) => g.kind === 'trigger')?.programs ?? []).filter((p) => this.ticks().has(this.idOf(p))) : []));
  protected readonly offOnes = computed(() => this.picked().filter((p) => p.off));
  protected readonly done = (): void => this.tickingOn(false);

  protected tickingOn(on: boolean): void {
    this.ticks.set(new Set());
    this.ticking.set(on);
  }

  protected tick(p: ProgramInfo): void {
    this.ticks.update((s) => {
      const next = new Set(s);
      if (!next.delete(this.idOf(p))) next.add(this.idOf(p));
      return next;
    });
  }

  protected tickAll(all: readonly ProgramInfo[]): void {
    this.ticks.set(this.picked().length === all.length ? new Set() : new Set(all.map(this.idOf)));
  }

  protected async turn(f: OpenFile, off: boolean): Promise<void> {
    this.working.set(true);
    await this.code.switchMany(f, this.picked(), off);
    this.working.set(false);
  }

  protected fold(k: ProgramKind): void {
    this.shut.update((s) => {
      const next = new Set(s);
      if (!next.delete(k)) next.add(k);
      return next;
    });
  }

  protected items(p: ProgramInfo): readonly MenuItem[] {
    const f = this.work.files.active()!;
    const may = f.programs()?.approved !== false;
    const item = (label: string, run: () => void, more: Partial<MenuItem> = {}): MenuItem => ({ label, ...more, ...(may ? { run } : {}) });
    return [
      item('Rename', () => this.code.renaming.set({ file: f, program: p }), { note: 'F2' }),
      item('Duplicate', () => this.code.duplicate(f, p)),
      ...(p.kind === 'trigger' ? [item(p.off ? 'Switch on' : 'Switch off', () => void this.code.switchOff(f, p))] : []),
      item('Delete', () => void this.code.remove(f, p), { line: true, note: 'Del' }),
    ];
  }

  protected key(e: KeyboardEvent): void {
    const at = e.target as HTMLElement;
    if (!at.classList.contains('program')) return;
    const all = [...this.host.querySelectorAll<HTMLElement>('.program')];
    const k = all.indexOf(at);
    const f = this.work.files.active();
    const p = this.chosen();
    if (e.key === 'ArrowDown') all[k + 1]?.focus();
    else if (e.key === 'ArrowUp') all[k - 1]?.focus();
    else if (e.key === 'F2' && f && p && f.programs()?.approved) this.code.renaming.set({ file: f, program: p });
    else if (e.key === 'Delete' && f && p && f.programs()?.approved) void this.code.remove(f, p);
    else return;
    e.preventDefault();
  }
}
