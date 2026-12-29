import { Component, effect, inject } from '@angular/core';
import { Job, JobAction, Jobs } from '../state/jobs';

/** Long work: what runs, what waits, and what became of the rest. */
@Component({
  selector: 'v-jobs-page',
  host: { class: 'form-page jobs-page' },
  template: `
    <div class="jobs-head">
      <h1>Jobs</h1>
      <p class="mid">They go on while you work. This tab has to stay open.</p>
      <button type="button" class="button" [disabled]="!jobs.finished().length" (click)="jobs.clear()">Clear finished</button>
    </div>
    @for (j of jobs.going(); track j.id) {
      <section class="job" [attr.aria-label]="j.plan.name">
        <div class="job-words">
          <b>{{ j.plan.name }}</b>
          <span>{{ j.detail() }}</span>
          <span class="job-bar">
            @if (j.percent() !== null) {
              <progress max="100" [value]="j.percent()" [attr.aria-label]="j.plan.name"></progress><span>{{ j.percent() }} %</span>
            } @else if (j.state() === 'running') {
              <progress [attr.aria-label]="j.plan.name"></progress><span></span>
            } @else {
              <progress max="100" value="0" [attr.aria-label]="j.plan.name"></progress><span>waiting</span>
            }
          </span>
        </div>
        <button type="button" class="button" [disabled]="j.stopping()" (click)="j.halt()">{{ j.state() === 'waiting' ? 'Take out' : 'Stop' }}</button>
      </section>
    } @empty {
      <p>Nothing is running.</p>
    }
    @if (jobs.finished().length) {
      <h2>Finished</h2>
      <ul class="job-list">
        @for (j of jobs.finished(); track j.id) {
          <li>
            <span [class]="looks[j.state()]">{{ words[j.state()] }}</span>
            <b>{{ j.plan.name }}</b>
            <span class="job-said">{{ j.said() }}</span>
            @if (action(j); as a) {
              <button type="button" class="link" (click)="a.run()">{{ a.word }}</button>
            }
          </li>
        }
      </ul>
    }
    <p class="mid">Stopping never leaves half a job behind: either all rows are in the table, or none.</p>
  `,
})
export class JobsPage {
  protected readonly jobs = inject(Jobs);
  protected readonly words = { waiting: '', running: '', done: 'Done', stopped: 'Stopped', failed: 'Failed' } as const;
  protected readonly looks = { waiting: '', running: '', done: 'good-text', stopped: 'warn-text', failed: 'bad-text' } as const;
  constructor() {
    effect(() => {
      for (const j of this.jobs.finished()) j.seen.set(true);
    });
  }

  protected readonly action = (j: Job): JobAction | null => (j.file.no() ? (j.plan.after?.(j) ?? null) : null);
}
