import { Injectable, inject, signal } from '@angular/core';
import { Connection, messageOf } from '../wire/connection';

/** Signing in where somebody has an account already. It happens in a window of its own; what comes back there goes to the service, never through this page. */
@Injectable({ providedIn: 'root' })
export class Provider {
  private readonly link = inject(Connection);
  /** The one that is waited for. */
  readonly waiting = signal<string | null>(null);
  readonly problem = signal<string | null>(null);
  private round = 0;

  stop(): void {
    this.round++;
    this.waiting.set(null);
  }

  /** Has to be called by a click: otherwise the browser opens no window. true: it is done. */
  async go(name: string, link = false): Promise<boolean> {
    const mine = ++this.round;
    const there = window.open('', '_blank');
    this.problem.set(null);
    if (!there) {
      this.problem.set('The browser has blocked the window. Allow windows for this page and try again.');
      return false;
    }
    this.waiting.set(name);
    try {
      const url = await this.link.provider(name, link);
      if (!/^https?:\/\//.test(url)) throw new Error(`${name} has no address to go to.`);
      there.opener = null;
      there.location.replace(url);
    } catch (e) {
      there.close();
      return this.over(mine, messageOf(e));
    }
    while (mine === this.round) {
      await new Promise((ok) => setTimeout(ok, 1000));
      if (mine !== this.round) break;
      try {
        if (await this.link.back()) {
          this.over(mine, null);
          return true;
        }
      } catch (e) {
        return this.over(mine, messageOf(e));
      }
    }
    return false;
  }

  private over(mine: number, problem: string | null): false {
    if (mine === this.round) {
      this.problem.set(problem);
      this.waiting.set(null);
    }
    return false;
  }
}
