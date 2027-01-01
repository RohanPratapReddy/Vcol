import { Component, computed, input } from '@angular/core';
import { moment, size } from '../../../packages/common/data';
import { Bring } from '../../../packages/common/drop/drop';
import { Icon } from '../../../packages/common/ui/icon';
import { RowOf, Rows } from '../../../packages/common/ui/parts';
import { nameOf } from '../../../packages/common/wire/link';
import type { ArchiveUse } from '../archive';

@Component({
  selector: 'a-start',
  imports: [Bring, Icon, Rows],
  template: `
    <div class="center">
      <span class="ring"><v-icon name="pack" /></span>
      <h1>No archive is open</h1>
      <p>A folder becomes one small file. You can look into it, search it and change it without unpacking it.</p>
      <div class="line"><button type="button" class="btn main" (click)="u().choose()">Open an archive</button><button type="button" class="btn" (click)="u().pack()">Pack a folder</button></div>
      <v-bring />
      @if (rows().length) {
        <div class="wide"><h2 [style]="'margin-bottom: 8px'">Last changed</h2><v-rows [of]="rows()" [key]="170" /></div>
      }
    </div>
  `,
})
export class Start {
  readonly u = input.required<ArchiveUse>();
  protected readonly rows = computed<readonly RowOf[]>(() => this.u().known().slice(0, 6).map((k) => ({ icon: 'pack', name: nameOf(k.place.path), value: [this.u().titles().get(k.place), moment(k.mtime)].filter(Boolean).join(', '), note: size(k.size), go: true, run: () => this.u().openFile(k.place) })));
}
