import { Directive, inject, input } from '@angular/core';
import { Shell } from '../../../../packages/common/frame/shell';
import { Page } from '../../../../packages/common/frame/use';
import type { GitUse } from '../git';
import type { Code } from '../model';

/** What every page of the code has. */
@Directive()
export abstract class GitPage {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  protected readonly shell = inject(Shell);
  readonly u = input.required<GitUse>();
  readonly c = input.required<Code>();
  protected shut(): void {
    void this.shell.close(this.thisPage, true);
  }
}
/** The right pane of a page. What both share is kept by the page. */
@Directive()
export abstract class GitSide {
  protected readonly shell = inject(Shell);
  readonly u = input.required<GitUse>();
  readonly c = input.required<Code>();
  readonly page = input.required<Page>();
}
const shared = new WeakMap<Page, Map<string, unknown>>();
/** Something that a page and its right pane both have. */
export function both<T>(p: Page, name: string, make: () => T): T {
  let m = shared.get(p);
  if (!m) shared.set(p, (m = new Map()));
  if (!m.has(name)) m.set(name, make());
  return m.get(name) as T;
}
