import { Component, computed, inject } from '@angular/core';
import { Code } from '../state/code';
import { History } from '../state/history';
import { Queries } from '../state/queries';
import { Jobs } from '../state/jobs';
import { Workspace } from '../state/workspace';
import { Connection } from '../wire/connection';

@Component({
  selector: 'v-status-bar',
  host: { class: 'status-bar', role: 'contentinfo' },
  template: `
    <span>{{ word() }}</span>
    @if (work.files.active()?.programs(); as p) {
      @if (!p.approved && !work.files.fixed(work.files.active()!)) {
        <button type="button" (click)="work.area.set('approval')">Programs not approved</button>
      }
    }
    @if (code.problems().length) {
      <span>Problems {{ code.problems().length }}</span>
    }
    @if (history.of(work.files.active())?.state; as h) {
      <button type="button" (click)="work.area.set('history')">History: {{ h.on ? 'on' : 'off' }}</button>
    }
    <span class="status-end" [attr.role]="code.runner.paused() ? null : 'status'">{{ said() }}</span>
    @if (jobs.words(); as w) {
      <button type="button" (click)="work.area.set('jobs')">{{ w }}</button>
    }
    @if (code.runner.paused()) {
      <button type="button" (click)="code.runner.more()">More time</button>
    }
  `,
})
export class StatusBar {
  protected readonly work = inject(Workspace);
  protected readonly code = inject(Code);
  protected readonly jobs = inject(Jobs);
  protected readonly history = inject(History);
  private readonly queries = inject(Queries);
  private readonly link = inject(Connection);
  protected readonly said = computed(() => (this.link.ready() ? (this.code.status() ?? this.queries.status()) : null) ?? this.work.status());
  protected readonly word = computed(() => ({ connecting: 'Connecting', ready: 'Connected', lost: 'Offline', refused: 'Offline' })[this.link.state()]);
}
