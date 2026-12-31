import { NgComponentOutlet } from '@angular/common';
import { ChangeDetectorRef, Component, Injector, Input, afterNextRender, inject, input } from '@angular/core';
import type { Page } from './use';

/** One open page. A page behind another one rests: it is not drawn, and what it says about itself waits until it is in front again. */
@Component({
  selector: 'v-page-box',
  imports: [NgComponentOutlet],
  template: `<ng-container *ngComponentOutlet="page().view; inputs: $any(page().inputs); injector: page().use.injector" />`,
})
export class PageBox {
  private readonly draws = inject(ChangeDetectorRef);
  private readonly injector = inject(Injector);
  private front = true;
  readonly page = input.required<Page>();
  @Input({ required: true }) set shown(yes: boolean) {
    if (yes === this.front) return;
    this.front = yes;
    if (yes) {
      this.draws.reattach();
      this.draws.markForCheck();
    } else {
      // once more, so that it learns that it is behind now
      afterNextRender(() => void (this.front || this.draws.detach()), { injector: this.injector });
    }
  }
}
