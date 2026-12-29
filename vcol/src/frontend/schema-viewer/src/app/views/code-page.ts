import { Component, computed, inject, input } from '@angular/core';
import { diff } from '../data/code';
import { plural } from '../data/format';
import { Editor } from '../editor/editor';
import { Code, qvcol } from '../state/code';
import type { CodeTab, Row } from '../state/code-tab';
import { Workspace } from '../state/workspace';
import { Bottom } from '../ui/bottom';
import { DetailsPane } from './details-pane';
import { DiffText } from './diff-text';
import { ResultsPane } from './results-pane';

/** A program, or the commands of the file. */
@Component({
  selector: 'v-code-page',
  imports: [Bottom, DetailsPane, DiffText, Editor, ResultsPane],
  host: { class: 'code-page' },
  template: `
    <div class="code-side">
      @if (tab().file.programs()?.approved === false) {
        <div class="notice" role="alert">
          <p>The programs of {{ file() }} are not approved on this computer. Nothing of them runs, and nothing can be saved here.</p>
          <button type="button" class="button" (click)="work.files.active.set(tab().file); work.area.set('approval')">Look at them</button>
        </div>
      }
      @if (tab().problem(); as p) {
        <div class="notice" role="alert"><p>{{ p }}</p><button type="button" class="button" (click)="tab().problem.set(null)">Close</button></div>
      }
      @if (tab().theirs(); as th) {
        <div class="conflict" role="alert">
          <p><b>{{ th.text === null ? 'It was deleted' : 'It was changed' }} by somebody else while you were writing.</b> Nothing was saved. Lines with − are only theirs, lines with + only yours.</p>
          <div class="conflict-text"><v-diff [lines]="against()" /></div>
          <div class="form-foot">
            <button type="button" class="button main" (click)="code.save(tab(), true)">Save mine</button>
            <button type="button" class="button" (click)="code.take(tab())">{{ th.text === null && !commands() ? 'Close mine' : 'Take theirs' }}</button>
            <button type="button" class="button" (click)="tab().theirs.set(null)">Go on writing</button>
          </div>
        </div>
      }
      @if (commands()) {
        <div class="code-names"><span class="name-state">State</span><span class="name-goes">Goes to</span><h2>Commands of {{ file() }}</h2></div>
      }
      <v-editor [tab]="tab()" [label]="label()" [states]="true" [marks]="marks()" [goes]="goes()" [here]="here()" [locked]="tab().keeping()" />
      @if (paused(); as p) {
        <p class="code-note" role="status">{{ p }}</p>
      }
      @if (commands() && done().length) {
        <div class="code-done">
          <p>Done commands stay in the file. The next run skips them. If you change a done command, it counts as new and waits again.</p>
          <div>
            <button type="button" class="button" [disabled]="code.busy() || code.closed() !== null" (click)="code.removeDone(tab())">Remove done</button>
            <span class="mid">{{ code.doneWords(tab()) }}</span>
            @if (again(); as r) {
              <button type="button" class="link" [disabled]="code.busy() || code.closed() !== null" (click)="code.runAgain(tab(), r)">Run command {{ r.number }} again</button>
            }
          </div>
        </div>
      }
      @if (commands() && tab().canTakeBack()) {
        <div class="code-done taken" role="status"><div><span>{{ taken() }}</span><button type="button" class="button" [disabled]="code.busy() || code.closed() !== null" (click)="code.takeBack(tab())">Take back</button></div></div>
      }
      @if (work.resultsOpen()) {
        <v-bottom name="the results"><v-results /></v-bottom>
      }
    </div>
    @if (work.detailsOpen()) {
      <v-details />
    }
  `,
})
export class CodePage {
  readonly tab = input.required<CodeTab>();
  protected readonly work = inject(Workspace);
  protected readonly code = inject(Code);
  protected readonly commands = computed(() => this.tab().kind === 'commands');
  protected readonly file = computed(() => qvcol(this.tab().file));
  protected readonly label = computed(() => (this.commands() ? `Commands of ${this.file()}` : `Text of ${this.tab().name()}`));
  protected readonly marks = computed(() => this.code.marks(this.tab()));
  protected readonly here = computed(() => this.code.here(this.tab()));
  protected readonly done = computed(() => this.tab().rows().filter((r) => r.state === 'done'));
  protected readonly taken = computed(() => `${plural(this.tab().removed()?.done.length ?? 0, 'done command')} removed. Until the text is changed or closed they can be put back, and still count as done.`);
  /** The done command where the cursor stands. */
  protected readonly again = computed<Row | null>(() => this.tab().marked().find((r) => r.state === 'done') ?? null);
  protected readonly goes = computed<ReadonlyMap<number, string> | null>(() => {
    if (!this.commands()) return null;
    const names = { vcol: this.tab().file.name, qvcol: this.file(), looks: 'only looks' };
    return new Map(this.tab().shown().map((r) => [r.line, names[r.goes]] as const));
  });
  protected readonly against = computed(() => diff(this.tab().theirs()?.text ?? '', this.tab().text()));

  protected readonly paused = computed(() => {
    const line = this.here();
    const s = this.code.runner.paused();
    if (line === null || !s) return null;
    const why = { breakpoint: ' at a breakpoint', step: '', pause: '', time: '', stopped: '', error: '', end: '' }[s.reason ?? 'step'];
    return `Paused before line ${line}${why}. Run next takes one step.`;
  });
}
