import { Injectable, Injector, effect, inject, signal, untracked } from '@angular/core';
import { At, Drives } from '../../../../../packages/common/pc/drives';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { Workspace } from './workspace';

/** Drives and folders of this computer, as in the other apps, and where somebody is in them. */
@Injectable({ providedIn: 'root' })
export class Computer extends Drives {
  /** null: the list of the drives. */
  readonly at = signal<At | null>(null);

  private readonly injector: Injector;

  constructor() {
    const injector = inject(Injector);
    const link = inject(Connection);
    const work = inject(Workspace);
    super({ ask: (at, ask, stop) => link.computer(at, ask, stop), folders: () => link.folders(), list: (folder, path) => link.list(folder, path, 'every') });
    effect(() => {
      link.folders();
      if (!link.ready() || link.covered()) return;
      untracked(() => void this.look().catch((e: unknown) => e instanceof VcolError && e.quiet ? undefined : work.note.set(messageOf(e))));
    });
    this.injector = injector;
    link.mayWrite = () => this.ask(work);
    effect(() => link.spots.set(new Map(this.spots().map((s) => [s.no, s.name]))));
  }

  private asked: Promise<boolean> | null = null;
  /** Something wants to write on a drive that is only looked at so far. */
  private ask(work: Workspace): Promise<boolean> {
    return (this.asked ??= new Promise<boolean>((done) => {
      const before = work.asking();
      const q = {
        title: 'Change files on this computer?',
        text: 'So far this window only looks at them. After this, what you save or make here counts at once, in the files themselves. You can switch back under This computer.',
        yes: 'Change',
        run: async (): Promise<null> => (await this.turn(true), null),
      };
      work.asking.set(q);
      const e = effect(
        () => {
          if (work.asking() === q) return;
          e.destroy();
          untracked(() => before && !work.asking() && work.asking.set(before));
          done(this.change());
        },
        { injector: this.injector },
      );
    }).finally(() => (this.asked = null)));
  }
}
