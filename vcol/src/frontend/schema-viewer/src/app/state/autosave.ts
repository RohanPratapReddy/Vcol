import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { AutosaveTimes, Connection, messageOf } from '../wire/connection';
import type { OpenFile } from './files';
import { TableTab, Workspace } from './workspace';

/** ms as words: 5 s, 2 min, never. */
export const timeWords = (ms: number): string => (!ms ? 'never' : ms % 3_600_000 === 0 ? `${ms / 3_600_000} h` : ms % 60_000 === 0 ? `${ms / 60_000} min` : `${ms / 1000} s`);

/**
 * Changed rows that wait for "Save" are saved by themselves, by the times that lie with the file (the command `vcol autosave`, utils/autosave).
 *
 * Only where somebody has switched it on for the file: a saved change cannot be taken back with "Undo" any more, so nobody shall be surprised by it.
 * It is one transaction for each table, as with "Save", and has nothing to do with a transaction that a script has opened. A file that keeps a version with every save
 * is left to the person, or it would get a version every few seconds.
 */
@Injectable({ providedIn: 'root' })
export class Autosave {
  private readonly link = inject(Connection);
  private readonly work = inject(Workspace);
  private readonly known = signal<ReadonlyMap<string, AutosaveTimes | null>>(new Map());

  /** Of the file that is shown. undefined: not asked yet; null: not to be had, because the file is on another computer. */
  readonly times = computed(() => {
    const f = this.work.files.active();
    return f && this.known().get(f.key);
  });
  readonly on = computed(() => !!this.times()?.own && !!this.times()?.on);

  constructor() {
    effect(() => {
      const f = this.work.files.active();
      if (f && this.work.files.up(f) && !f.locked()) untracked(() => void this.look(f));
    });
    setInterval(() => this.tick(), 250);
    // other times, or switched on, by another program or page
    setInterval(() => {
      for (const f of new Set(this.waiting().map((t) => t.file))) if (this.work.files.up(f)) void this.look(f);
    }, 10_000);
  }

  private waiting(): TableTab[] {
    return this.work.tabs().filter((t): t is TableTab => t instanceof TableTab && !t.gone() && t.edits.count() > 0);
  }

  private put(f: OpenFile, t: AutosaveTimes | null): void {
    this.known.update((m) => new Map(m).set(f.key, t));
  }

  private async look(f: OpenFile): Promise<void> {
    try {
      this.put(f, await this.link.autosave(f.no()));
    } catch {
      if (!this.known().get(f.key)) this.put(f, null);
    }
  }

  private tick(): void {
    for (const t of this.work.tabs()) {
      if (!(t instanceof TableTab) || t.gone()) continue;
      const s = this.known().get(t.file.key);
      if (!s?.own || !s.on || this.versions(t.file) || this.busy(t)) continue;
      t.edits.saveWhen(s.after_ms, s.every_ms, async () => {
        await this.look(t.file); // another program or page may have switched it off
        const now = this.known().get(t.file.key);
        return !!now?.own && now.on && !this.versions(t.file) && !this.busy(t);
      });
    }
  }

  private versions(f: OpenFile): boolean {
    return (f.programs()?.objects as readonly { kind: string; name: string; text?: string }[] | undefined)?.find((o) => o.kind === 'setting' && o.name === 'versions keep')?.text === 'on';
  }

  /** Somebody is still at it: a field is open, or the chosen row is a new one that may get more values. */
  private busy(t: TableTab): boolean {
    if (this.work.tab() !== t) return false;
    const at = t.chosen();
    if (at && t.edits.isNew(at.row)) return true;
    const a = document.activeElement;
    return (a instanceof HTMLInputElement || a instanceof HTMLTextAreaElement) && !!a.closest('.grid, .value-pane');
  }

  /** After a question, as all settings of a file. */
  change(f: OpenFile, o: { on?: boolean; after?: number; every?: number }): void {
    const was = this.known().get(f.key);
    if (!was) return;
    const after = o.after ?? was.after_ms;
    const every = o.every ?? was.every_ms;
    const off = o.on === false || (!after && !every);
    this.work.asking.set({
      title: off ? `Stop saving by itself in ${f.name}?` : `Save by itself in ${f.name}?`,
      text: off
        ? 'Changed rows wait for "Save" again, for everybody who uses this file.'
        : `Changed rows are saved ${[after && `${timeWords(after)} after the last change`, every && `at the latest every ${timeWords(every)}`].filter((x) => x).join(', ')}, for everybody who uses this file. What is saved cannot be taken back with "Undo".`,
      yes: 'Save',
      run: async () => {
        try {
          this.put(f, await this.link.autosave(f.no(), off ? { do: 'off' } : { do: 'on', after_ms: after, every_ms: every }));
          return null;
        } catch (e) {
          return `Nothing was changed: ${messageOf(e)}`;
        }
      },
    });
  }
}
