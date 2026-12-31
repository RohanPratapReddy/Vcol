import { Component, ElementRef, afterNextRender, computed, inject, input, output, signal, viewChild } from '@angular/core';
import type { Title } from '../frame/top-bar';
import { find } from '../data/find';
import { Code } from '../state/code';
import { ACTIONS } from '../state/keys';
import { Prefs, SIZES } from '../state/prefs';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import type { IconName } from '../ui/icons';

interface Thing {
  readonly name: string;
  /** Behind the name: where it is, or its menu. */
  readonly where: string;
  /** At the right: the shortcut. */
  readonly key: string;
  readonly icon: IconName;
  readonly look: string;
  readonly run: () => void;
}
interface Group {
  readonly name: string;
  readonly from: number;
  readonly things: readonly Thing[];
}

/** One search over tables, programs, commands and settings. */
@Component({
  selector: 'v-everything',
  imports: [Icon],
  template: `
    <dialog #box class="everything" aria-label="Search everything" (cancel)="$event.preventDefault(); closed.emit()" (click)="$event.target === box && closed.emit()" (keydown)="key($event)">
      <div class="everything-head">
        <v-icon name="search" />
        <input #field type="text" role="combobox" aria-expanded="true" aria-controls="everything-list" aria-autocomplete="list" aria-label="Tables, programs, commands, settings" placeholder="Tables, programs, commands, settings" autocomplete="off" spellcheck="false" [attr.aria-activedescendant]="count() ? 'thing-' + at() : null" [value]="text()" (input)="text.set(field.value); at.set(0)" />
      </div>
      <div class="everything-list" id="everything-list" role="listbox" aria-label="Found">
        @for (g of groups(); track g.name) {
          <div role="group" [attr.aria-label]="g.name">
            <h2 aria-hidden="true">{{ g.name }}</h2>
            @for (t of g.things; track $index) {
              <div role="option" class="search-found" [id]="'thing-' + (g.from + $index)" [attr.aria-selected]="g.from + $index === at()" [class.chosen]="g.from + $index === at()" (click)="pick(t)">
                <v-icon [name]="t.icon" /><span [class]="t.look">{{ t.name }}</span><span class="mid">{{ t.where }}</span>
                @if (t.key) {
                  <kbd>{{ t.key }}</kbd>
                }
              </div>
            }
          </div>
        } @empty {
          <p class="search-none">Nothing found</p>
        }
      </div>
    </dialog>
  `,
})
export class Everything {
  readonly titles = input.required<readonly Title[]>();
  readonly closed = output<void>();
  private readonly work = inject(Workspace);
  private readonly code = inject(Code);
  private readonly prefs = inject(Prefs);
  private readonly box = viewChild.required<ElementRef<HTMLDialogElement>>('box');
  protected readonly text = signal('');
  protected readonly at = signal(0);

  constructor() {
    afterNextRender(() => {
      this.box().nativeElement.showModal();
      // databases that nobody has unfolded yet are looked through as well
      for (const f of this.work.files.open()) for (const d of f.databases() ?? []) if (!f.contents().has(d.name)) this.work.files.loadDatabase(f, d.name).catch(() => undefined);
    });
  }

  /** What the menus can do now; what stands in two of them is there once. */
  private readonly commands = computed(() => {
    const seen = new Set<string>();
    const keys = new Set(ACTIONS.map((a) => this.prefs.key(a.id)));
    const all = this.titles().flatMap((t) =>
      t.items.flatMap((i): (Thing & { settings: boolean })[] => {
        const name = i.label === 'Show' ? t.name : i.label;
        if (!i.run || seen.has(name)) return [];
        seen.add(name);
        const key = i.note && keys.has(i.note) ? i.note : '';
        return [{ name, where: i.label === 'Show' ? 'page' : t.name, key, icon: i.icon ?? (t.name === 'Settings' ? 'edit' : 'query'), look: '', run: i.run, settings: t.name === 'Settings' }];
      }),
    );
    return { commands: all.filter((x) => !x.settings), settings: [...all.filter((x) => x.settings), ...this.settings()] };
  });

  private settings(): Thing[] {
    const p = this.prefs;
    const thing = (name: string, where: string, run: () => void): Thing => ({ name, where, key: '', icon: 'edit', look: '', run });
    const turn = (name: string, s: { (): boolean; set: (v: boolean) => void }): Thing => thing(name, s() ? 'on: turn it off' : 'off: turn it on', () => s.set(!s()));
    const words = { small: 'small', normal: 'normal', large: 'large', largest: 'very large' };
    return [
      ...SIZES.map((z) => thing(`Text size: ${words[z]}`, p.size() === z ? 'now' : '', () => p.size.set(z))),
      ...SIZES.map((z) => thing(`Code size: ${words[z]}`, p.code() === z ? 'now' : '', () => p.code.set(z))),
      thing('Colours: standard', p.colours() === 'standard' ? 'now' : '', () => p.colours.set('standard')),
      thing('Colours: colour-blind', p.colours() === 'blind' ? 'now' : '', () => p.colours.set('blind')),
      turn('Open the results when something runs', p.panels),
      turn('Always show scroll bars', p.bars),
    ];
  }

  protected readonly groups = computed<readonly Group[]>(() => {
    const words = this.text().trim().toLowerCase().split(/\s+/).filter(Boolean);
    const objects = find(this.work.files.open(), words, 100);
    const table = objects.filter((o) => !o.program).map((o): Thing => ({ name: o.name, where: o.note, key: '', icon: 'table', look: 'table-name', run: () => this.work.openTable(o.file, o.database, o.name, o.view) }));
    const program = objects.flatMap((o): Thing[] => (o.program ? [{ name: o.name, where: o.note, key: '', icon: 'file', look: 'sql-program', run: () => void this.code.openProgram(o.file, o.program!) }] : []));
    const fits = (all: readonly Thing[]): Thing[] =>
      all
        .filter((t) => words.every((w) => `${t.name} ${t.where}`.toLowerCase().includes(w)))
        .map((t) => ({ t, rank: words.length && t.name.toLowerCase().startsWith(words[0]!) ? 0 : 1 }))
        .sort((a, b) => a.rank - b.rank)
        .map((x) => x.t);
    const { commands, settings } = this.commands();
    const most = words.length ? 8 : 5;
    let from = 0;
    return [{ name: 'Tables', things: table }, { name: 'Programs', things: program }, { name: 'Commands', things: fits(commands) }, { name: 'Settings', things: fits(settings) }].flatMap((g) => {
      const things = g.things.slice(0, most);
      const here = { name: g.name, from, things };
      from += things.length;
      return things.length ? [here] : [];
    });
  });
  protected readonly count = computed(() => this.groups().reduce((n, g) => n + g.things.length, 0));

  protected pick(t: Thing): void {
    this.closed.emit();
    // after the window has gone: what it does may want the focus
    setTimeout(() => t.run());
  }

  protected key(e: KeyboardEvent): void {
    e.stopPropagation();
    const n = this.count();
    if (e.key === 'ArrowDown' && n) this.at.update((k) => (k + 1) % n);
    else if (e.key === 'ArrowUp' && n) this.at.update((k) => (k + n - 1) % n);
    else if (e.key === 'Enter') {
      const t = this.groups().flatMap((g) => g.things)[this.at()];
      if (t) this.pick(t);
    } else return;
    e.preventDefault();
    setTimeout(() => document.getElementById(`thing-${this.at()}`)?.scrollIntoView({ block: 'nearest' }));
  }
}
