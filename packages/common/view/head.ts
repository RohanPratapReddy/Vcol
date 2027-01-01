import { Component, computed, inject, input } from '@angular/core';
import { Drops } from '../drop/drops';
import { Path, Seg } from '../ui/parts';
import { Viewed, WAYS, Way } from './viewed';

/** Where the file is, and the ways to look at it. */
@Component({
  selector: 'v-view-head',
  imports: [Path, Seg],
  host: { class: 'view-head' },
  template: `
    <v-path [of]="v().path" (went)="v().keeper.up?.($event)" />
    @if (older()) {
      <button type="button" class="link" [style]="'flex: none; margin-left: auto; padding: 0 10px'" title="Keep it as it is now, compare, go back" (click)="v().shell.older!(v().place)">Versions ..</button>
    }
    @if (v().ready()) {
      <v-seg name="How to look at it" [of]="ways()" [width]="68" [value]="v().way()" (valueChange)="v().way.set($event)" />
    }
  `,
})
export class ViewHead {
  private readonly drops = inject(Drops);
  readonly v = input.required<Viewed>();
  /** Only a file that lies there itself has versions, no copy of this window and nothing inside of another file. */
  protected readonly older = computed(() => !this.v().inside && !!this.v().shell.older && !this.drops.of(this.v().place) && this.v().place.folder < 1000);
  protected readonly ways = computed(() => this.v().ways().map((w) => [w, WAYS[w]] as readonly [Way, string]));
}
