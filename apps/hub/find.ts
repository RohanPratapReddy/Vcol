import { Component, ElementRef, computed, effect, inject, linkedSignal, resource, signal, untracked, viewChild } from '@angular/core';
import { plural } from '../../packages/common/data';
import { Shell } from '../../packages/common/frame/shell';
import type { Found } from '../../packages/common/frame/use';
import { Icon } from '../../packages/common/ui/icon';
import { iconOf } from '../../packages/common/ui/icon-of';
import type { IconName } from '../../packages/common/ui/icons';
import { Seg } from '../../packages/common/ui/parts';
import { Place, nameOf } from '../../packages/common/wire/link';
import { quoted } from './database/use';
import { Joint, USES } from './joint';
import { UseId, same } from './state';

/** What the service found inside the files (`places find`). `where`: words for people; `inside`: its way in the file. */
interface Hit {
  readonly use: UseId;
  readonly at: Place;
  readonly name: string;
  readonly note: string;
  readonly inside?: string;
  readonly table?: string;
}
/** Files of all other kinds are a part of their own. */
type Part = UseId | 'plain';
interface Group {
  readonly use: Part;
  readonly word: string;
  readonly icon: IconName;
  readonly all: number;
  readonly hits: readonly (Found & { readonly note?: string })[];
}

/** One search over everything: names at once, what is inside the files a moment later. */
@Component({
  selector: 'h-find',
  imports: [Icon, Seg],
  host: { '(document:keydown.escape)': 'close()' },
  template: `
    <div class="shade" (pointerdown)="close()"></div>
    <div class="find" role="dialog" aria-modal="true" aria-label="Find anything">
      <div class="find-box"><v-icon name="search" /><input #box type="text" aria-label="Find anything, in all files" autocomplete="off" role="combobox" aria-controls="find-list" aria-expanded="true" [attr.aria-activedescendant]="flat().length ? 'find-' + at() : null" [value]="text()" (input)="text.set(box.value)" (keydown)="key($event)" /></div>
      <v-seg name="Which use" [of]="parts()" [(value)]="part" [width]="106" />
      <div class="find-list" id="find-list" role="listbox">
        @for (g of shown(); track g.use) {
          <h3>{{ g.word }}</h3>
          @for (h of g.hits; track $index) {
            @let n = flat().indexOf(h);
            <button type="button" class="find-row" role="option" [id]="'find-' + n" [class.at]="n === at()" [attr.aria-selected]="n === at()" (click)="take(h)"><v-icon [name]="h.icon" /><b class="cut">{{ h.name }}</b><span class="mut cut">{{ h.note }}</span><span class="small cut">{{ h.where }}</span></button>
          }
          @if (g.all > g.hits.length) {
            <button type="button" class="link" (click)="part.set(g.use)">All {{ g.all }} ..</button>
          }
        } @empty {
          <div class="wait">{{ !text().trim() ? 'Names of files, tables, pages, people, and what stands inside them.' : inside.isLoading() ? 'Looking ..' : 'Nothing with these words.' }}</div>
        }
      </div>
      <div class="line mut"><span>Arrows choose, Enter opens it in its place, Tab goes to the next use</span><span class="end">{{ inside.isLoading() ? 'Still looking inside the files ..' : 'Files you may not read are not searched' }}</span></div>
    </div>
  `,
})
export class FindWindow {
  private readonly shell = inject(Shell);
  private readonly j = inject(Joint);
  protected readonly text = signal('');
  protected readonly part = signal<Part | 'all'>('all');
  private readonly box = viewChild.required<ElementRef<HTMLInputElement>>('box');
  protected readonly inside = resource({
    params: () => this.text().trim(),
    loader: async ({ params: text, abortSignal: stop }): Promise<{ hits: readonly Hit[]; all: Partial<Record<UseId, number>> }> => {
      if (text.length < 2) return { hits: [], all: {} };
      await new Promise((ok) => setTimeout(ok, 250));
      if (stop.aborted) return { hits: [], all: {} };
      return this.j.hub.ask({ do: 'find', text, most: 40 }, undefined, stop);
    },
  });
  private readonly groups = computed<readonly Group[]>(() => {
    const t = this.text().trim().toLowerCase();
    if (!t) return [];
    const j = this.j;
    const got = this.inside.hasValue() ? this.inside.value() : null;
    const plain = j.hub.files().filter((f) => (f.what === 'import' || f.what === 'other') && nameOf(f.path).toLowerCase().includes(t)).map((f) => ({ icon: iconOf(f.path), name: nameOf(f.path), note: 'the file', where: j.hub.placeWords(f), run: () => void j.open(f) }));
    const others: Group = { use: 'plain', word: 'Other files', icon: 'doc', all: plain.length, hits: plain };
    const uses = USES.map(([use, word, icon]): Group => {
      const names: (Found & { note?: string })[] = use === 'terminal' || use === 'versions' ? [] : j.hub.vcol().filter((f) => j.own(f) === use && f.path.toLowerCase().includes(t)).map((f) => ({ icon, name: nameOf(f.path), note: 'the file', where: j.hub.placeWords(f), run: () => void j.openIn(use, f) }));
      const hits = (got?.hits ?? []).filter((h) => h.use === use).map((h) => ({ icon, name: h.name, note: h.note, where: nameOf(h.at.path), run: () => void this.go(h) }));
      const own = use === 'terminal' ? this.commands(t) : [];
      const all = [...names, ...hits, ...own];
      return { use, word: use === 'terminal' ? 'Terminal and commands' : word, icon, all: names.length + own.length + Math.max(hits.length, got?.all[use] ?? 0), hits: all };
    });
    return [others, ...uses].filter((g) => g.hits.length);
  });
  protected readonly parts = computed(() => [['all', `All ${this.groups().reduce((a, g) => a + g.all, 0)}`] as const, ...([...USES.filter((u) => u[0] !== 'terminal'), ['plain', 'Others']] as const).map(([id, word]) => [id, `${word} ${this.groups().find((g) => g.use === id)?.all ?? 0}`] as const)] as readonly (readonly [Part | 'all', string])[]);
  protected readonly shown = computed(() => {
    const p = this.part();
    return p === 'all' ? this.groups().map((g) => ({ ...g, hits: g.hits.slice(0, 4) })) : this.groups().filter((g) => g.use === p);
  });
  protected readonly flat = computed(() => this.shown().flatMap((g) => g.hits));
  protected readonly at = linkedSignal({ source: () => `${this.text()}\n${this.part()}`, computation: () => 0 });

  constructor() {
    effect(() => this.box().nativeElement.focus());
    effect(() => {
      const n = this.flat().length;
      untracked(() => this.at() >= n && this.at.set(Math.max(0, n - 1)));
    });
    effect(() => {
      this.at();
      setTimeout(() => document.getElementById(`find-${this.at()}`)?.scrollIntoView({ block: 'nearest' }));
    });
  }
  private commands(t: string): (Found & { note?: string })[] {
    const j = this.j;
    const word = this.text().trim();
    const at = j.hub.went().find((w) => w.at && (w.use === 'database' || w.use === 'dataset'))?.at;
    const said = word.replace(/(["\\$`])/g, '\\$1');
    return [
      ...(at ? [{ icon: 'term' as const, name: `vcol grep "${said}" ${j.hub.arg(at)}`, note: 'look for it in every row', where: 'a command', run: () => void j.typeAt(`vcol grep "${said}" ${j.hub.arg(at)}`, at) }] : []),
      ...j.term.find(t).map((f) => ({ ...f, note: f.where, where: 'a command' })),
    ];
  }
  /** Opens it where it belongs, as near to the place as the use can go. */
  private async go(h: Hit): Promise<void> {
    const j = this.j;
    if (!(await j.openIn(h.use, h.at))) return;
    const text = this.text().trim();
    if (h.use === 'archive' && h.inside) j.archive.go(j.folderOf({ folder: 0, path: h.inside }).path);
    else if (h.use === 'explorer' && h.inside) j.explorer.go(j.folderOf({ folder: 0, path: h.inside }).path);
    else if (h.use === 'dataset' && h.table && same(j.dataset.place(), h.at)) j.dataset.table(h.table);
    else if (h.use === 'database' && h.table) {
      const f = j.database.work.files.active();
      const d = f?.databases()?.find((x) => f.table(x.name, h.table!));
      if (f && d) j.database.work.openTable(f, d.name, h.table, false);
      else if (f) void j.database.queries.open(f, `select * from ${quoted(h.table)} limit 100`);
      this.shell.say(`${h.name}: "${text}" stands in ${h.table}`);
    }
  }
  protected take(h: Found): void {
    this.close();
    h.run();
  }
  protected close(): void {
    this.j.finding.set(false);
  }
  protected key(e: KeyboardEvent): void {
    const n = this.flat().length;
    if (e.key === 'ArrowDown') this.at.set(n ? (this.at() + 1) % n : 0);
    else if (e.key === 'ArrowUp') this.at.set(n ? (this.at() - 1 + n) % n : 0);
    else if (e.key === 'Enter') {
      const h = this.flat()[this.at()];
      if (h) this.take(h);
    } else if (e.key === 'Tab') {
      const p = this.parts().map((x) => x[0]);
      this.part.set(p[(p.indexOf(this.part()) + (e.shiftKey ? -1 : 1) + p.length) % p.length]!);
    } else return;
    e.preventDefault();
    e.stopPropagation();
  }
  protected readonly plural = plural;
}
