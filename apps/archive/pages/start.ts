import { Component, computed, input } from '@angular/core';
import { moment, size } from '../../../packages/common/data';
import { Bring } from '../../../packages/common/drop/drop';
import { ComputerPlaces } from '../../../packages/common/pc/places';
import { RowOf, Rows } from '../../../packages/common/ui/parts';
import { nameOf } from '../../../packages/common/wire/link';
import type { ArchiveUse } from '../archive';

@Component({
  selector: 'a-start',
  imports: [Bring, ComputerPlaces, Rows],
  template: `
    <div class="body">
      <div class="head"><h1>Archives</h1><span class="end" [style]="'margin-left: auto'"><button type="button" class="btn" (click)="u().pack()">Pack a folder</button><button type="button" class="btn main" (click)="u().choose()">Open an archive</button></span></div>
      <p class="mut" [style]="'margin: -8px 0 24px'">A folder becomes one small file. You can look into it, search it and change it without unpacking it.</p>
      @if (rows().length) {
        <section class="block"><h2>Last changed</h2><v-rows [of]="rows()" [key]="190" /></section>
      }
      <v-computer-places [use]="u()" />
      <v-bring />
    </div>
  `,
})
export class Start {
  readonly u = input.required<ArchiveUse>();
  protected readonly rows = computed<readonly RowOf[]>(() => this.u().known().slice(0, 6).map((k) => ({ icon: 'pack', name: nameOf(k.place.path), value: [this.u().titles().get(k.place), moment(k.mtime)].filter(Boolean).join(', '), note: size(k.size), go: true, run: () => this.u().openFile(k.place) })));
}
