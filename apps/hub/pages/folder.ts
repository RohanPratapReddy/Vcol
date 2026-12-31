import { Component, computed, inject, input, resource, signal } from '@angular/core';
import { byName, count, plural, said, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import type { IconName } from '../../../packages/common/ui/icons';
import { Col, List } from '../../../packages/common/ui/list';
import { Seg } from '../../../packages/common/ui/parts';
import { Place, nameOf } from '../../../packages/common/wire/link';
import { FAR } from '../../database/src/app/state/servers';
import type { HomeUse } from '../home';
import { Known, SIGN, UseId, WORD, What, changedWords, inIt } from '../state';

const ORDER: readonly What[] = ['database', 'dataset', 'archive', 'fs', 'settings', 'import', 'other'];
type Part = 'all' | 'database' | 'dataset' | 'archive' | 'fs' | 'others';
const partOf = (f: Known): Part => (f.what === 'settings' || f.what === 'import' || f.what === 'other' ? 'others' : f.what);

/** Files of every kind in one folder. */
@Component({
  selector: 'h-folder',
  imports: [List, Seg],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body" [style]="'display: flex; flex-direction: column'">
      <div class="head"><h1>{{ title() }}</h1><span class="mut">{{ plural(all().length, 'file') }}, sorted by what they are</span></div>
      <v-seg name="Which files" [of]="parts()" [(value)]="part" [width]="102" />
      <v-list class="gap" [style]="'flex: 1'" name="Files" [cols]="cols" [rows]="rows()" [icon]="icon" [height]="40" [many]="true" [none]="u().hub.looked() ? 'There is nothing of this kind here.' : 'Looking ..'" (menu)="menu($event)" (chosenChange)="u().picked.set([...$event])" (opened)="u().joint.open($event)" />
      <p class="small gap">What a file is, is seen from its bytes, not from its name.</p>
    </div>
    <div class="foot">
      <span class="said">{{ n() ? plural(n(), 'file') + ' chosen' : 'Nothing is chosen' }}</span>
      <button type="button" class="btn" [disabled]="!n()" (click)="keep()">Keep now ..</button>
      <button type="button" class="btn" [disabled]="n() !== 1" (click)="go($event)">Go on with it in ..</button>
      <button type="button" class="btn main" [disabled]="n() !== 1" (click)="u().joint.open(u().picked()[0]!)">Open</button>
    </div>
  `,
})
export class FolderPage {
  private readonly shell = inject(Shell);
  readonly u = input.required<HomeUse>();
  readonly at = input.required<Place>();
  protected readonly plural = plural;
  protected readonly part = signal<Part>('all');
  protected readonly n = computed(() => this.u().picked().length);
  protected readonly title = computed(() => (this.at().path ? nameOf(this.at().path) : this.u().server(this.at().folder)));
  protected readonly all = computed(() => [...this.u().hub.below(this.at())].sort((a, b) => ORDER.indexOf(a.what) - ORDER.indexOf(b.what) || byName({ name: a.path }, { name: b.path })));
  protected readonly parts = computed(() => {
    const n = (p: Part): number => this.all().filter((f) => partOf(f) === p).length;
    return ([['all', `All ${this.all().length}`], ['database', `Database ${n('database')}`], ['dataset', `Dataset ${n('dataset')}`], ['archive', `Archive ${n('archive')}`], ['fs', `Files ${n('fs')}`], ['others', `Others ${n('others')}`]] as const).map((x) => [x[0] as Part, x[1]] as const);
  });
  protected readonly rows = computed(() => (this.part() === 'all' ? this.all() : this.all().filter((f) => partOf(f) === this.part())));
  protected readonly icon = (f: Known): IconName => SIGN[f.what];
  protected readonly cols: readonly Col<Known>[] = [
    { title: 'Name', text: (f) => f.path.slice(this.at().path ? this.at().path.length + 1 : 0), grow: 1.2, order: (a, b) => byName({ name: a.path }, { name: b.path }) },
    { title: 'What it is', text: (f) => WORD[f.what] || 'a file', width: 130, look: 'mut' },
    { title: 'In it', text: inIt, grow: 1.4 },
    { title: 'Size', text: (f) => size(f.size), width: 100, right: true, look: 'num mono', order: (a, b) => a.size - b.size },
    { title: 'Versions', text: (f) => (f.versions ? count(f.versions) : ''), width: 90, right: true, look: 'num mono', order: (a, b) => a.versions - b.versions },
    { title: 'Changed', text: (f) => said(f.mtime), width: 130, look: 'mut', order: (a, b) => a.mtime - b.mtime },
  ];
  protected menu(m: { readonly event: MouseEvent; readonly row: Known }): void {
    const l = this.u().picked().includes(m.row) ? this.u().picked() : [m.row];
    this.shell.menu(m.event, l.length === 1 ? [{ label: 'Open', note: 'Enter', icon: SIGN[l[0]!.what], run: () => this.u().joint.open(l[0]!) }, ...(l[0]!.folder < FAR ? [...(l[0]!.what === 'other' || l[0]!.what === 'import' ? [{ label: 'Open as text', icon: 'text' as const, run: () => this.u().view(l[0]!, 'text') }] : []), { label: 'Open as bytes', icon: 'hex' as const, run: () => this.u().view(l[0]!, 'hex') }] : []), { label: 'All about this file ..', icon: 'doc' as const, run: () => this.u().about(l[0]!) }, ...this.u().waysOf(l[0]!).map((x, k) => (k ? x : { ...x, line: true }))] : [{ label: 'Keep them together ..', icon: 'keepit' as const, run: () => this.u().together(l) }, { label: 'Put them into an archive ..', icon: 'box' as const, run: () => void this.u().joint.intoArchive(l) }]);
  }
  protected keep(): void {
    const l = this.u().picked();
    if (l.length === 1) void this.u().keep(l[0]!);
    else this.u().together(l);
  }
  protected go(e: MouseEvent): void {
    this.shell.menu(e, this.u().waysOf(this.u().picked()[0]!));
  }
}

/** The chosen file: what it can be opened as, and where else it lies. */
@Component({
  selector: 'h-folder-side',
  imports: [Icon],
  template: `
    @if (u().picked().length > 1) {
      <section class="part"><h3>{{ u().picked().length }} files</h3><p>{{ total() }}</p><button type="button" class="link" (click)="u().together(u().picked())">Keep them together ..</button><button type="button" class="link" (click)="u().joint.intoArchive(u().picked())">Put them into an archive ..</button></section>
    } @else if (f(); as x) {
      <section class="part"><h3>Open it as</h3>
        @for (w of ways(); track w.word; let first = $first) {
          <button type="button" class="big-choice" [style]="'width: 100%; margin-bottom: 8px; padding: 7px 14px'" (click)="w.run()"><v-icon [name]="w.icon" class="ink" /><b>{{ w.word }}</b><span></span><span class="small" [style]="'grid-column: 2 / -1'">{{ w.note }}</span></button>
        }
      </section>
      @if (also.value()?.length) {
        <section class="part"><h3>It is also in</h3>
          @for (a of also.value(); track $index) {
            <div class="line"><v-icon [name]="sign[a.what]" /><span class="cut">{{ name(a.path) }}, {{ a.where }}</span></div>
          }
        </section>
      }
      <section class="part"><button type="button" class="link" (click)="u().about(x)">All about this file ..</button></section>
    }
  `,
})
export class FolderSide {
  readonly u = input.required<HomeUse>();
  protected readonly name = nameOf;
  protected readonly sign = SIGN;
  protected readonly f = computed(() => this.u().picked()[0] ?? null);
  protected readonly total = computed(() => size(this.u().picked().reduce((a, f) => a + f.size, 0)));
  protected readonly also = resource({ params: () => this.f() ?? undefined, loader: ({ params: f }) => this.u().hub.ask<readonly (Place & { readonly what: What; readonly where: string })[]>({ do: 'also' }, f).catch(() => []) });
  protected readonly ways = computed(() => {
    const f = this.f()!;
    const j = this.u().joint;
    const own = j.own(f);
    const notes: Readonly<Record<string, string>> = { database: 'tables, queries, programs', dataset: 'rows, sheets, charts', archive: 'its files, without unpacking', explorer: 'folders, people, rights' };
    const icons = { database: 'db', dataset: 'chart', archive: 'box', explorer: 'drive', versions: 'clock', terminal: 'term' } as const;
    const words = { database: 'Database', dataset: 'Dataset', archive: 'Archive', explorer: 'Files', versions: 'Versions', terminal: 'Terminal' } as const;
    const open = (id: UseId) => ({ icon: icons[id], word: words[id], note: notes[id] ?? '', run: () => void j.openIn(id, f) });
    return [
      ...(own ? [open(own)] : []),
      ...(own === 'database' ? [open('dataset')] : []),
      ...(f.what === 'other' ? [] : [{ ...open('versions'), note: f.versions ? `${count(f.versions)} kept${f.changed ? `, ${changedWords(f)} since` : ''}` : 'none is kept yet' }]),
      { ...open('terminal'), note: `vcol cat ${this.u().hub.arg(f)}`, run: () => void j.typeAt(`vcol cat ${this.u().hub.arg(f)}`, f) },
    ];
  });
}
