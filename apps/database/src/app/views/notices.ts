import { Component, inject, signal } from '@angular/core';
import { Notices, titleOf } from '../state/notices';
import { Prefs } from '../state/prefs';
import { Connection } from '../wire/connection';

/** Jobs that are over, at the lower right; and once, why there is no window of its own. */
@Component({
  selector: 'v-notices',
  host: { class: 'notes', role: 'region', 'aria-label': 'Notices' },
  template: `
    @if (link.arrival.tab && !prefs.tab() && !seen()) {
      <section class="note" role="status">
        <b>Vcol runs in a normal tab</b>
        <p>Chrome, Edge and Chromium can show it in a window of its own, without the bars of the browser. None of them was found on this computer. Everything works here, too.</p>
        <div class="note-foot">
          <button type="button" class="link" (click)="prefs.tab.set(true)">Do not say it again</button>
          <button type="button" class="button" (click)="seen.set(true)">Close</button>
        </div>
      </section>
    }
    @for (j of notices.shown(); track j.id) {
      <section class="note" role="status">
        <b [class]="j.state() === 'failed' ? 'bad-text' : ''">{{ title(j) }}</b>
        <p>{{ j.said() }}</p>
        <div class="note-foot">
          <button type="button" class="button" [title]="notices.action(j).word" (click)="notices.open(j)">Open</button>
          <button type="button" class="button" (click)="notices.close(j)">Close</button>
        </div>
      </section>
    }
  `,
})
export class NoticesPane {
  protected readonly notices = inject(Notices);
  protected readonly prefs = inject(Prefs);
  protected readonly link = inject(Connection);
  protected readonly seen = signal(false);
  protected readonly title = titleOf;
}
