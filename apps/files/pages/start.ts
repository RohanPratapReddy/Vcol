import { Component, computed, input } from '@angular/core';
import { moment, size } from '../../../packages/common/data';
import { Bring } from '../../../packages/common/drop/drop';
import { Icon } from '../../../packages/common/ui/icon';
import { RowOf, Rows } from '../../../packages/common/ui/parts';
import { nameOf } from '../../../packages/common/wire/link';
import type { ExplorerUse } from '../explorer';

@Component({
  selector: 'x-start',
  imports: [Bring, Icon, Rows],
  template: `
    <div class="center">
      <span class="ring"><v-icon name="drive" /></span>
      <h1>No file system is open</h1>
      <p>Folders, files and their rights in one file. Everybody sees what they may see.</p>
      <div class="line"><button type="button" class="btn main" (click)="u().choose()">Open a file system</button><button type="button" class="btn" (click)="u().make()">New file system</button></div>
      <v-bring />
      @if (rows().length) {
        <div class="wide"><h2 [style]="'margin-bottom: 8px'">Last changed</h2><v-rows [of]="rows()" [key]="170" /></div>
      }
    </div>
  `,
})
export class StartFs {
  readonly u = input.required<ExplorerUse>();
  protected readonly rows = computed<readonly RowOf[]>(() => this.u().known().slice(0, 6).map((k) => ({ icon: 'drive', name: nameOf(k.place.path), value: [this.u().titles().get(k.place), moment(k.mtime)].filter(Boolean).join(', '), note: size(k.size), go: true, run: () => this.u().openFile(k.place) })));
}
