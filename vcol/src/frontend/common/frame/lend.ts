import { DestroyRef, Directive, TemplateRef, inject, input, untracked } from '@angular/core';
import type { Lent } from './use';
import { Shell } from './shell';

/**
 * `<ng-template vSide="Block">`: a page shows a part of itself in the right pane of the window, in place of what its use says. Several make
 * tabs; one without a title keeps the pane away.
 */
@Directive({ selector: 'ng-template[vSide]' })
export class LendSide {
  readonly vSide = input.required<string>();
  constructor() {
    const shell = inject(Shell);
    const page = untracked(shell.now);
    if (!page) return;
    const l: Lent = { title: this.vSide, template: inject<TemplateRef<unknown>>(TemplateRef) };
    // the pane is drawn before the page: it changes once this drawing is over
    let gone = false;
    queueMicrotask(() => gone || page.lent.update((a) => [...a, l]));
    if (!untracked(shell.narrow)) queueMicrotask(() => gone || shell.right.set(true));
    inject(DestroyRef).onDestroy(() => {
      gone = true;
      queueMicrotask(() => page.lent.update((a) => a.filter((x) => x !== l)));
    });
  }
}
