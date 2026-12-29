import { Component, inject, signal } from '@angular/core';
import { Workspace } from '../state/workspace';
import { Dialog } from '../ui/dialog';
import { Sql } from '../ui/sql';

/** Asks before something that cannot be taken back. */
@Component({
  selector: 'v-question',
  imports: [Dialog, Sql],
  template: `
    @if (work.asking(); as q) {
      <v-dialog [title]="q.title" (closed)="leave()">
        <p>{{ q.text }}</p>
        @if (q.sql) {
          <pre class="command"><v-sql [text]="q.sql" /></pre>
        }
        @if (problem(); as p) {
          <p class="bad-text" role="alert">{{ p }}</p>
        }
        <div class="dialog-foot">
          <button type="button" class="button" [disabled]="busy()" (click)="leave()">Cancel</button>
          @if (q.other; as o) {
            <button type="button" class="button" [disabled]="busy()" (click)="leave(); o.run()">{{ o.word }}</button>
          }
          <button type="button" class="button main" [disabled]="busy()" (click)="yes()">{{ q.yes }}</button>
        </div>
      </v-dialog>
    }
  `,
})
export class QuestionWindow {
  protected readonly work = inject(Workspace);
  protected readonly problem = signal<string | null>(null);
  protected readonly busy = signal(false);

  protected leave(): void {
    if (this.busy()) return;
    this.problem.set(null);
    this.work.asking.set(null);
  }

  protected async yes(): Promise<void> {
    const q = this.work.asking();
    if (!q || this.busy()) return;
    this.busy.set(true);
    const problem = await q.run();
    this.busy.set(false);
    if (problem) this.problem.set(problem);
    else this.leave();
  }
}
