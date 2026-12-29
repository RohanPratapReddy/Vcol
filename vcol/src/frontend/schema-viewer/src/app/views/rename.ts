import { Component, computed, inject, linkedSignal, signal } from '@angular/core';
import { renameTable } from '../data/ddl';
import { Workspace } from '../state/workspace';
import { Dialog } from '../ui/dialog';
import { messageOf } from '../wire/connection';

@Component({
  selector: 'v-rename',
  imports: [Dialog],
  template: `
    @if (work.renaming(); as t) {
      <v-dialog [title]="'Another name for ' + t.name" (closed)="work.renaming.set(null)">
        <form (submit)="$event.preventDefault(); run()">
          <label class="dialog-field">Name<input #n class="field" type="text" spellcheck="false" autocomplete="off" autofocus [value]="name()" (input)="name.set(n.value)" /></label>
          <p>Views and programs that use the old name do not find the table any more.</p>
          @if (problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="dialog-foot">
            <button type="button" class="button" (click)="work.renaming.set(null)">Cancel</button>
            <button type="submit" class="button main" [disabled]="!fits() || busy()">Rename</button>
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class RenameWindow {
  protected readonly work = inject(Workspace);
  protected readonly name = linkedSignal(() => this.work.renaming()?.name ?? '');
  protected readonly problem = linkedSignal<unknown, string | null>({ source: this.work.renaming, computation: () => null });
  protected readonly busy = signal(false);
  protected readonly fits = computed(() => !!this.name().trim() && this.name().trim() !== this.work.renaming()?.name);

  protected async run(): Promise<void> {
    const t = this.work.renaming();
    const to = this.name().trim();
    if (!t || !this.fits() || this.busy()) return;
    this.busy.set(true);
    try {
      await this.work.build(t, [renameTable(t.name, to)]);
      this.work.renaming.set(null);
      this.work.renamed(t, to);
    } catch (e) {
      this.problem.set(`Nothing was changed: ${messageOf(e)}`);
    } finally {
      this.busy.set(false);
    }
  }
}
