import { Component, computed, input, signal } from '@angular/core';
import { count, moment, plural, size } from '../../../packages/common/data';
import { ComputerPlaces } from '../../../packages/common/pc/places';
import { Icon } from '../../../packages/common/ui/icon';
import { Col, List } from '../../../packages/common/ui/list';
import { Seg } from '../../../packages/common/ui/parts';
import type { Sort } from '../../../packages/common/ver/family';
import { Known, SORTS, VersionUse } from '../version';

/** Everything on this computer that has versions. */
@Component({
  selector: 'v-overview',
  imports: [ComputerPlaces, List, Seg, Icon],
  template: `
    <div class="body">
      <div class="head"><h1>Versions</h1><span class="mut">of everything on this computer that has some</span></div>
      <div class="line" [style]="'justify-content: space-between; margin-bottom: 16px'"><v-seg name="Which" [of]="kinds()" [width]="106" [(value)]="sort" /><input #t class="field" [style]="'width: 200px'" type="search" placeholder="Find a name" [value]="text()" (input)="text.set(t.value)" /></div>
      <v-list [whole]="true" name="Everything with versions" [height]="46" [rows]="shown()" [cols]="cols" [icon]="icon" [(chosen)]="chosen" [none]="u().looking() ? 'Looking ..' : 'Nothing has versions yet.'" (opened)="u().show($event.place, $event.sort)" />
      <p class="small gap">Room: all versions together. What two versions have in common is kept once.</p>
      <v-computer-places [style]="'display: block; margin-top: 32px'" [use]="u()" />
      <h2 [style]="'margin: 36px 0 12px'">What a version is good for</h2>
      @for (g of good; track g[1]) {
        <div class="line" [style]="'min-height: 26px'"><v-icon [name]="g[0]" /><b [style]="'width: 94px'">{{ g[1] }}</b><span class="mut">{{ g[2] }}</span></div>
      }
    </div>
    <div class="foot"><span class="said">Any file can get versions, whatever program it is from</span><button type="button" class="btn" (click)="u().choose('Begin for a file')">Begin for a file ..</button>
      @if (one(); as k) {
        <button type="button" class="btn main" (click)="u().show(k.place, k.sort)">Open {{ k.name }}</button>
      }
    </div>
  `,
})
export class Overview {
  readonly u = input.required<VersionUse>();
  protected readonly sort = signal<Sort | ''>('');
  protected readonly text = signal('');
  protected readonly chosen = signal<ReadonlySet<Known>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? null);
  protected readonly kinds = computed(() => [['', `All ${this.u().known().length}`] as const, ...SORTS.map(([s, title]) => [s, `${title} ${this.u().known().filter((k) => k.sort === s).length}`] as const)]);
  protected readonly shown = computed(() => this.u().known().filter((k) => (!this.sort() || k.sort === this.sort()) && k.name.toLowerCase().includes(this.text().toLowerCase())));
  protected readonly icon = (k: Known) => SORTS.find((s) => s[0] === k.sort)![3];
  protected readonly cols: readonly Col<Known>[] = [
    { title: 'Name', text: (k) => k.name, order: (a, b) => a.name.localeCompare(b.name) },
    { title: 'What it is', width: 130, look: 'mut', text: (k) => SORTS.find((s) => s[0] === k.sort)![2] },
    { title: 'Newest version', grow: 2, text: (k) => k.note.split('\n')[0]! },
    { title: 'Kept on', width: 150, look: 'mut', text: (k) => moment(k.time), order: (a, b) => a.time - b.time },
    { title: 'Versions', width: 90, right: true, look: 'num', text: (k) => count(k.versions), order: (a, b) => a.versions - b.versions },
    { title: 'Since then', width: 150, look: (k) => (k.gone || k.damaged ? 'amb' : ''), text: (k) => (k.gone ? 'not there any more' : k.damaged ? 'damaged' : !k.changes ? 'nothing' : k.sort === 'file' ? 'changed' : plural(k.changes, k.sort === 'archive' || k.sort === 'fs' ? 'file' : 'change')) },
    { title: 'Room', width: 100, right: true, look: 'num', text: (k) => size(k.bytes), order: (a, b) => a.bytes - b.bytes },
  ];
  protected readonly good = [
    ['tab', 'Dataset', 'count again with the numbers of last month, and see what changed since'],
    ['db', 'Database', 'bring a table back that somebody emptied, see when a column came in'],
    ['box', 'Archive', 'get a file from an earlier packing, prove what was in it at the end of the year'],
    ['doc', 'Any file', 'keep a text, a picture or a table as it is now, compare later, and go back'],
    ['drive', 'File system', 'bring a folder back as it was, see who changed files and rights'],
  ] as const;
}
