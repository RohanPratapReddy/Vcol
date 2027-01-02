import { Component, DestroyRef, ElementRef, afterNextRender, inject, input, output } from '@angular/core';

/** A window over the page. The browser keeps the focus in it. Buttons stand in an element with the attribute `foot`. */
@Component({
  selector: 'v-win',
  template: `
    <dialog class="win" [style.width.px]="width()" [attr.aria-label]="title()" (cancel)="$event.preventDefault(); closed.emit()" (keydown)="$event.stopPropagation()">
      <div class="win-in">
        <h2>{{ title() }}</h2>
        <div class="win-body"><ng-content /></div>
        <div class="win-foot"><ng-content select="[foot]" /></div>
      </div>
    </dialog>
  `,
})
export class Win {
  readonly title = input.required<string>();
  readonly width = input(620);
  readonly closed = output<void>();
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  constructor() {
    afterNextRender(() => {
      const d = this.host.querySelector('dialog')!;
      d.showModal();
      d.querySelector<HTMLElement>('[autofocus]')?.focus();
    });
    // afterwards the keys go on where they were before
    const was = document.activeElement;
    inject(DestroyRef).onDestroy(() => queueMicrotask(() => {
      if (was instanceof HTMLElement && was.isConnected && (!document.activeElement || document.activeElement === document.body)) was.focus();
    }));
  }
}
