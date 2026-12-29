import { Component, computed, inject } from '@angular/core';
import { Workspace } from '../state/workspace';
import { Connection } from '../wire/connection';

@Component({
  selector: 'v-status-bar',
  host: { class: 'status-bar', role: 'contentinfo' },
  template: `
    <span>{{ word() }}</span>
    @if (work.files.active()?.programs(); as p) {
      @if (!p.approved) {
        <span>Programs not approved</span>
      }
    }
    <span class="status-end" role="status">{{ work.status() }}</span>
  `,
})
export class StatusBar {
  protected readonly work = inject(Workspace);
  private readonly link = inject(Connection);
  protected readonly word = computed(() => ({ connecting: 'Connecting', ready: 'Connected', lost: 'Offline', refused: 'Offline' })[this.link.state()]);
}
