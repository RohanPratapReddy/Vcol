import { Component, input } from '@angular/core';
import { percent } from '../data';
import { Meter } from '../ui/parts';
import type { VersionsPlace } from './place';

/** How far keeping or going back is, and what stopped it: said in the place where the person clicked. */
@Component({
  selector: 'v-ver-going',
  imports: [Meter],
  template: `
    @if (f().going(); as g) {
      <div class="gap" role="status">
        <div class="line"><span>{{ g.total ? percent(round((100 * g.done) / g.total), 100) : 'Working ..' }}</span><button type="button" class="btn end" (click)="g.stop()">Stop</button></div>
        <v-meter [name]="g.word" [part]="g.done" [all]="g.total || 1" />
      </div>
    } @else if (f().wrong()) {
      <div class="note gap" role="alert"><b>It did not work</b><span>{{ f().wrong() }}</span></div>
    }
  `,
})
export class Going {
  readonly f = input.required<VersionsPlace>();
  protected readonly percent = percent;
  protected readonly round = Math.round;
}
