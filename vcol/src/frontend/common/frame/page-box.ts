import { NgComponentOutlet } from '@angular/common';
import { ChangeDetectorRef, Component, Injector, Input, afterNextRender, computed, inject, input } from '@angular/core';
import { Page } from './use';

/** One open page. A page behind another one rests: it is not drawn, and what it says about itself waits until it is in front again. */
@Component({
  selector: 'v-page-box',
  imports: [NgComponentOutlet],
  template: `<ng-container *ngComponentOutlet="page().view; inputs: $any(page().inputs); injector: around()" />`,
})
export class PageBox {
  private readonly draws = inject(ChangeDetectorRef);
  private readonly injector = inject(Injector);
  private front = true;
  readonly page = input.required<Page>();
  /** What is drawn in it can ask for its Page. */
  protected readonly around = computed(() => Injector.create({ providers: [{ provide: Page, useValue: this.page() }], parent: this.page().use.injector }));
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
