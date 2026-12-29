import { Component, inject } from '@angular/core';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { LATER } from '../ui/menu';

@Component({
  selector: 'v-start-page',
  imports: [Icon],
  host: { class: 'start-page' },
  template: `
    <h1>Start with a file</h1>
    <p>Your data stay on this computer, in one file.</p>
    <button type="button" class="start-choice" (click)="work.area.set('files')">
      <b>Open a file</b><span>.vcol, from the folders that were named at the start</span><v-icon name="after" />
    </button>
    <button type="button" class="start-choice" (click)="work.area.set('new-file')"><b>New file</b><span>an empty database</span><v-icon name="after" /></button>
    <button type="button" class="start-choice" (click)="work.startWith.set('data'); work.area.set('new-file')">
      <b>Import</b><span>CSV, JSON, Excel, or a dump of another database</span><v-icon name="after" />
    </button>
    <button type="button" class="start-choice" disabled [title]="later"><b>Add a server</b><span>work with files on another computer</span><v-icon name="after" /></button>
  `,
})
export class StartPage {
  protected readonly work = inject(Workspace);
  protected readonly later = LATER;
}
