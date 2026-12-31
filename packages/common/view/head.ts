import { Component, computed, input } from '@angular/core';
import { Path, Seg } from '../ui/parts';
import { Viewed, WAYS, Way } from './viewed';

/** Where the file is, and the ways to look at it. */
@Component({
  selector: 'v-view-head',
  imports: [Path, Seg],
  host: { class: 'view-head' },
  template: `
    <v-path [of]="v().path" (went)="v().keeper.up?.($event)" />
    @if (v().ready()) {
      <v-seg name="How to look at it" [of]="ways()" [width]="68" [value]="v().way()" (valueChange)="v().way.set($event)" />
    }
  `,
})
export class ViewHead {
  readonly v = input.required<Viewed>();
  protected readonly ways = computed(() => this.v().ways().map((w) => [w, WAYS[w]] as readonly [Way, string]));
}
