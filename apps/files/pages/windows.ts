import { Component, inject, input, signal } from '@angular/core';
import { Shell } from '../../../packages/common/frame/shell';
import { Choice } from '../../../packages/common/ui/parts';
import { Win } from '../../../packages/common/ui/win';
import type { ExplorerUse } from '../explorer';
import { outside } from '../model';

@Component({
  selector: 'x-new-folder',
  imports: [Win, Choice],
  template: `
    <v-win [title]="'New folder in ' + where()" [width]="540" (closed)="shell.shut()">
      <h3>Name</h3>
      <input #n class="field" [style]="'width: 100%; margin: 8px 0 20px'" autofocus aria-label="Name" (input)="name.set(n.value)" (keydown.enter)="go()" />
      <h3 [style]="'margin-bottom: 6px'">Who may use it</h3>
      <v-choice name="Who may use it" [of]="[[false, 'the same as the folder above', 'whoever may do something there, may do it here'], [true, 'only me', 'nobody else sees what is in it']]" [(value)]="mine" />
      <ng-container foot><button type="button" class="btn" (click)="shell.shut()">Cancel</button><button type="button" class="btn main" [disabled]="!name().trim()" (click)="go()">Make</button></ng-container>
    </v-win>
  `,
})
export class NewFolder {
  protected readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly name = signal('');
  protected readonly mine = signal(false);
  protected where(): string {
    return outside(this.u().folder()) || this.u().fs()!.name;
  }
  protected async go(): Promise<void> {
    const name = this.name().trim();
    if (!name) return;
    if (name.includes('/')) return this.shell.say('A name has no "/"');
    const f = this.u().folder();
    // "like": the service takes mode, rights, group and policy of the folder above
    const ok = await this.shell.try(() => this.u().fs()!.ask({ do: 'folder', path: `${f === '/' ? '' : f}/${name}`, like: this.mine() ? 'me' : 'above' }).then(() => true));
    if (ok) this.shell.shut(true);
  }
}
