import { Component, ElementRef, DestroyRef, inject } from '@angular/core';
import { Moving } from '../state/moving';

const WORDS = { left: 'Left', right: 'Right', top: 'Above', bottom: 'Below' } as const;

/** The places where a pane can be dropped, while it is being moved. */
@Component({
  selector: 'v-drop-places',
  host: { class: 'drop-places', 'aria-hidden': 'true' },
  template: `
    @for (e of moving.edges(); track e) {
      <div class="drop-place" [class]="'at-' + e" [class.over]="moving.edge() === e"><span>{{ words[e] }}</span></div>
    }
    <div class="moved-pane" [class.before]="moving.at()[0] > 700" [style.left.px]="moving.at()[0]" [style.top.px]="moving.at()[1]">
      <b>{{ moving.now()?.name }}</b><span>{{ moving.edge() ? words[moving.edge()!] : 'Escape: leave it where it is' }}</span>
    </div>
  `,
})
export class DropPlaces {
  protected readonly moving = inject(Moving);
  protected readonly words = WORDS;

  constructor() {
    const here = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
    this.moving.place = here;
    inject(DestroyRef).onDestroy(() => {
      if (this.moving.place === here) this.moving.place = null;
    });
  }
}
