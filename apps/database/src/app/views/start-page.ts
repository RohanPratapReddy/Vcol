import { Component, inject } from '@angular/core';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { Desk } from '../state/desk';
import { Last } from '../state/last';
import { ComputerFiles } from './computer';
import { LastTime } from './last-time';

@Component({
  selector: 'v-start-page',
  imports: [ComputerFiles, Icon, LastTime],
  host: { class: 'start-page' },
  template: `
    @if (last.found().length) {
      @defer (on immediate) {
        <v-last-time />
      }
    }
    <h1>Start with a file</h1>
    <p>Your data stay on this computer, in one file.</p>
    <button type="button" class="start-choice" (click)="work.pick()">
      <b>Open a file</b><span>{{ desk.on ? '.vcol, from anywhere on this computer' : 'a .vcol file, or any other to look at' }}</span><v-icon name="after" />
    </button>
    <button type="button" class="start-choice" (click)="work.area.set('new-file')"><b>New file</b><span>an empty database</span><v-icon name="after" /></button>
    <button type="button" class="start-choice" (click)="work.startWith.set('data'); work.area.set('new-file')">
      <b>Import</b><span>CSV, JSON, Excel, or a dump of another database</span><v-icon name="after" />
    </button>
    <button type="button" class="start-choice" (click)="work.addServer()"><b>Add a server</b><span>work with files on another computer</span><v-icon name="after" /></button>
    <v-computer />
  `,
})
export class StartPage {
  protected readonly last = inject(Last);
  protected readonly desk = inject(Desk);
  protected readonly work = inject(Workspace);
}
