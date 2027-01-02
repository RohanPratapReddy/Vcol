import { Component, computed, inject, input, signal } from '@angular/core';
import { count, plural } from '../data';
import { Shell } from '../frame/shell';
import { Choice, Tick } from '../ui/parts';
import { Win } from '../ui/win';
import type { Copied, Rule, There } from './copy';

const WAYS: readonly (readonly [There, string, string])[] = [
  ['leave', 'Leave them', 'What is there stays, and those files are not copied.'],
  ['both', 'Keep both', 'The copies get a number in their names.'],
  ['newer', 'Only when newer', 'Replaced only where yours was changed later.'],
  ['replace', 'Replace them', 'What is there now is gone after this.'],
];
const BOX = 'max-height: 190px; overflow: auto';

/** How it is copied. A rule for all files, said before anything is looked at; it never speaks of a single file. */
@Component({
  selector: 'v-rule',
  imports: [Win, Choice, Tick],
  template: `
    <v-win [title]="'Copy ' + what() + ' to ' + called() + '?'" [width]="600" (closed)="shell.shut()">
      <h3 [style]="'margin: 0 0 10px'">Files whose name is there already</h3>
      <v-choice name="Files whose name is there already" [of]="ways" [(value)]="way" />
      <p class="small gap">Folders with the same name are joined.</p>
      <div class="gap"><v-tick [(value)]="compare" note="Takes about as long again.">read every copy again and compare it</v-tick></div>
      @if (drive()) {
        <v-tick [(value)]="leave" note="They are not fetched from there.">leave out files that lie only in a cloud</v-tick>
      }
      <ng-container foot>
        <button type="button" class="btn" (click)="shell.shut()">Cancel</button>
        <button type="button" class="btn main" autofocus (click)="go()">Copy</button>
      </ng-container>
    </v-win>
  `,
})
export class RuleWindow {
  protected readonly shell = inject(Shell);
  readonly what = input.required<string>();
  readonly called = input.required<string>();
  /** It comes from a drive, not out of a file of Vcol. */
  readonly drive = input(true);
  protected readonly ways = WAYS;
  protected readonly way = signal<There>('leave');
  protected readonly compare = signal(true);
  protected readonly leave = signal(false);
  protected go(): void {
    this.shell.shut({ there: this.way(), compare: this.compare(), ...(this.leave() ? { cloud: 'leave' as const } : {}) } satisfies Rule);
  }
}

/** How it went: what was not copied, what was left, and what the copies do not have. */
@Component({
  selector: 'v-copied',
  imports: [Win],
  template: `
    <v-win [title]="not() ? plural(not(), 'thing') + (not() === 1 ? ' was not copied' : ' were not copied') : r().files ? 'Copied' : 'No file was copied'" [width]="640" (closed)="shell.shut()">
      <p>{{ good() }}</p>
      @if (not()) {
        <div class="gap" [style]="box">
          @for (n of r().notes; track $index) {
            <p class="lines"><b>{{ n.path }}</b><span class="mut" [style]="'margin-left: 10px'">{{ n.error }}</span></p>
          }
          @if (r().notes_more; as m) {
            <p class="small">and {{ count(m) }} more</p>
          }
        </div>
      }
      @if (r().left_names?.length) {
        <h3 [style]="'margin: 20px 0 8px'">Left as they were</h3>
        <div [style]="box">
          @for (n of r().left_names; track $index) {
            <p class="lines">{{ n }}</p>
          }
          @if (r().left_more; as m) {
            <p class="small">and {{ count(m) }} more</p>
          }
        </div>
      }
      @if (lost().length) {
        <h3 [style]="'margin: 20px 0 8px'">Not the same in the copy</h3>
        @for (l of lost(); track l) {
          <p class="small">{{ l }}</p>
        }
      }
      <ng-container foot><button type="button" class="btn main" (click)="shell.shut()">Close</button></ng-container>
    </v-win>
  `,
})
export class CopiedWindow {
  protected readonly shell = inject(Shell);
  readonly r = input.required<Copied>();
  readonly lost = input.required<readonly string[]>();
  readonly good = input.required<string>();
  protected readonly not = computed(() => this.r().notes.length + (this.r().notes_more ?? 0));
  protected readonly box = BOX;
  protected readonly count = count;
  protected readonly plural = plural;
}
