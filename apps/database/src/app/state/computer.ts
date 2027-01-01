import { Injectable, effect, inject, signal, untracked } from '@angular/core';
import { At, Drives } from '../../../../../packages/common/pc/drives';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { Workspace } from './workspace';

/** Drives and folders of this computer, as in the other apps, and where somebody is in them. */
@Injectable({ providedIn: 'root' })
export class Computer extends Drives {
  /** null: the list of the drives. */
  readonly at = signal<At | null>(null);

  constructor() {
    const link = inject(Connection);
    const work = inject(Workspace);
    super({ ask: (at, ask, stop) => link.computer(at, ask, stop), folders: () => link.folders(), list: (folder, path) => link.list(folder, path, 'every') });
    effect(() => {
      link.folders();
      if (!link.ready() || link.covered()) return;
      untracked(() => void this.look().catch((e: unknown) => e instanceof VcolError && e.quiet ? undefined : work.note.set(messageOf(e))));
    });
    effect(() => link.spots.set(new Map(this.spots().map((s) => [s.no, s.name]))));
  }
}
