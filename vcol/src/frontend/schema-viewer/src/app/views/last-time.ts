import { Component, computed, inject, linkedSignal } from '@angular/core';
import { plural } from '../data/format';
import { Last, LastFile } from '../state/last';

/** What was open the last time: all of it, a part, or nothing. */
@Component({
  selector: 'v-last-time',
  template: `
    @if (last.found().length) {
      <section class="last-time" aria-labelledby="last-title">
        <h1 id="last-title">Go on where you were</h1>
        <p class="mid">{{ words() }} open the last time. Queries that were not saved are not kept.</p>
        <ul>
          @for (f of last.found(); track $index) {
            <li>
              <label class="choice"><input type="checkbox" [checked]="!off().has(f)" [disabled]="last.busy()" (change)="turn(f)" /><b>{{ name(f) }}</b><span class="mid">{{ last.placeOf(f) }}</span></label>
              @if (f.tabs.length) {
                <p class="mid">{{ tabs(f) }}</p>
              }
            </li>
          }
        </ul>
        <div class="form-foot">
          <button type="button" class="button main" [disabled]="last.busy() || !chosen().length" (click)="last.open(chosen())">{{ off().size ? 'Open chosen' : 'Open all' }}</button>
          <button type="button" class="button" [disabled]="last.busy()" (click)="last.none()">None</button>
        </div>
      </section>
    }
  `,
})
export class LastTime {
  protected readonly last = inject(Last);
  protected readonly off = linkedSignal<readonly LastFile[], ReadonlySet<LastFile>>({ source: this.last.found, computation: () => new Set() });
  protected readonly chosen = computed(() => this.last.found().filter((f) => !this.off().has(f)));
  protected readonly words = computed(() => {
    const files = this.last.found();
    const tabs = files.reduce((n, f) => n + f.tabs.length, 0);
    return `${plural(files.length, 'file')}${tabs ? ` and ${plural(tabs, 'tab')}` : ''} ${files.length + tabs === 1 ? 'was' : 'were'}`;
  });
  protected readonly name = (f: LastFile): string => f.path.slice(f.path.lastIndexOf('/') + 1);
  protected readonly tabs = (f: LastFile): string => f.tabs.map((t) => t.name).join(', ');

  protected turn(f: LastFile): void {
    this.off.update((s) => {
      const next = new Set(s);
      if (!next.delete(f)) next.add(f);
      return next;
    });
  }
}
