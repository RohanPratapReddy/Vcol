import { Component, inject } from '@angular/core';
import { percent } from '../data';
import { Meter } from '../ui/parts';
import { Copying } from './copy';

/** How far copying is, with a way to stop it: on the page where somebody began it, not only among the jobs. */
@Component({
  selector: 'v-copy-going',
  imports: [Meter],
  template: `
    @if (copying.busy(); as b) {
      <p class="small" [style]="'margin: 10px 0'" role="status">{{ b }} .. This can take a moment and cannot be stopped.</p>
    }
    @for (g of copying.now(); track $index) {
      <div [style]="'flex: none; margin: 10px 0'" role="status">
        <div class="line" [style]="'margin: 0 0 6px'"><span class="cut" [style]="'flex: 1'">{{ g.word }}</span><span>{{ g.total ? percent(round((100 * g.done) / g.total), 100) : 'Looking what there is ..' }}</span><button type="button" class="btn" (click)="g.stop()">Stop</button></div>
        <v-meter [name]="g.word" [part]="g.done" [all]="g.total || 1" />
      </div>
    }
  `,
})
export class CopyGoing {
  protected readonly copying = inject(Copying);
  protected readonly percent = percent;
  protected readonly round = Math.round;
}
