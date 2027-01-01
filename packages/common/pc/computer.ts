import { Injectable, effect, inject, untracked } from '@angular/core';
import { ending, kindOf, size } from '../data';
import { Shell } from '../frame/shell';
import { LeftGroup, LeftRow, Page, Use } from '../frame/use';
import { ask } from '../ui/ask';
import { iconOf } from '../ui/icon-of';
import type { IconName } from '../ui/icons';
import { DESK, desk } from '../wire/desk';
import { Link, Place, nameOf } from '../wire/link';
import { At, Drives, Spot, Thing } from './drives';

export const PAGE = 'pc';
/** The numbers of the drives and places lie between these: 900 holds dropped files. */
const DROPPED = 900;
export const LAST = 999;
const SIGNS: Readonly<Record<Spot['kind'], IconName>> = { place: 'folder', disk: 'drive', usb: 'drive', network: 'server', cd: 'drive', linux: 'term', folder: 'folder' };
const PLACES: Readonly<Record<string, IconName>> = { home: 'home', pictures: 'pic', music: 'sound', videos: 'film', documents: 'doc', downloads: 'import', desktop: 'tab' };
export const spotIcon = (s: Spot): IconName => PLACES[s.as] ?? SIGNS[s.kind];
export const thingIcon = (t: Thing): IconName => (t.kind === 'folder' ? 'folder' : t.kind === 'link' ? 'link' : t.kind === 'other' ? 'lock' : iconOf(t.name));
/** What fits into a few letters beside a name. */
export const roomOf = (s: Spot): string => (s.state === 'asking' ? 'asking ..' : s.state === 'silent' ? 'no answer' : s.free && s.kind !== 'place' ? size(s.free) : '');
export const isTable = (name: string): boolean => kindOf(name) === 'table' || ['xlsx', 'xlsm', 'json'].includes(ending(name));
export const isDump = (name: string): boolean => kindOf(name) === 'database' || ending(name) === 'sql';

/** Drives and folders of this computer, the same in every app. */
@Injectable({ providedIn: 'root' })
export class Computer extends Drives {
  private readonly shell: Shell;
  private readonly link: Link;
  constructor() {
    const link = inject(Link);
    super({
      ask: (at, ask, stop) => link.computer(at, ask, stop),
      folders: () => link.folders(),
      list: (folder, path) => link.list(folder, path, 'every'),
    });
    this.shell = inject(Shell);
    this.link = link;
    effect(() => {
      link.folders();
      if (link.ready()) untracked(() => void this.shell.try(() => this.look()));
    });
    link.mayWrite ??= () => this.question();
    link.drives = { looks: (at) => this.looks(at), ask: (at) => this.allowed(at) };
    effect(() => link.spots.set(new Map(this.spots().map((s) => [s.no, s.name]))));
  }

  may(change: boolean): void {
    void this.shell.try(() => this.turn(change));
  }
  private looks(at: Place): boolean {
    return at.folder > DROPPED && at.folder <= LAST && this.knows('may') && !this.change();
  }
  /** Whether a file on a drive may be written. The person says it once for the window, not for every file. */
  private async allowed(at: Place): Promise<boolean> {
    return !this.looks(at) || this.question();
  }
  private asking: Promise<boolean> | null = null;
  /** Several that want to write at once are asked for together. */
  private question(): Promise<boolean> {
    return (this.asking ??= this.put().finally(() => (this.asking = null)));
  }
  private async put(): Promise<boolean> {
    const k = await ask(this.shell, 'Change files on this computer?', ['So far this window only looks at them.', 'After this, what you save here counts at once, in the files themselves. You can switch back under This computer.'], [['Cancel'], ['Change', true]]);
    if (k === 1) await this.turn(true);
    return this.change();
  }

  /** The page with the folders, one for each use. */
  show(use: Use, at: At | null = null): void {
    void this.shell.try(async () => {
      const { ComputerPage, Where } = await import('./computer-page');
      const there = this.shell.pages().find((p) => p.use === use && p.key === PAGE);
      if (there) {
        (there.inputs['at'] as InstanceType<typeof Where>).go(at);
        return this.shell.go(there);
      }
      this.shell.open(new Page(use, PAGE, 'This computer', ComputerPage, { use, at: new Where(at) }));
    });
  }
  /** A drive that gave no answer is asked again. */
  visit(use: Use, s: Spot): void {
    if (s.state === 'silent') void this.shell.try(() => this.look(true));
    else this.show(use, { folder: s.no, path: '' });
  }
  /** Opens a file where its kind belongs: first in the app that one is in. */
  async open(use: Use, at: Place): Promise<void> {
    const ok = await this.shell.try(async () => {
      if (await use.openFile(at)) return true;
      const j = this.shell.joined();
      if (j) return j.open(at);
      // one that is cut off or damaged is shown with what is wrong with it
      if (kindOf(at.path) === 'vcol' && (await this.link.use<{ what: string }>('places', at, { do: 'what' }).catch(() => null))?.what !== 'other') {
        this.shell.say(`${nameOf(at.path)} is a file of Vcol, but none for this app. The hub opens all of them`);
        return true;
      }
      return false;
    });
    if (ok === false) await this.shell.other?.(at);
  }
  /** A folder that is not in the list yet, by the window of the system. */
  async another(use: Use, link: Link): Promise<void> {
    const b = await this.shell.try(() => desk.folder());
    if (!b) return;
    link.folders.set(b.folders);
    if (b.problem) this.shell.say(b.problem);
    if (b.folder !== null) this.show(use, { folder: b.folder, path: '' });
  }
  group(use: Use, link: Link): LeftGroup {
    // the hub lists the folders of the person under Places
    const hub = !!this.shell.joined() && use === this.shell.uses()[0];
    const rows = this.spots().filter((s) => !hub || s.kind !== 'folder').map((s): LeftRow => ({
      key: `${PAGE}:${s.no}`, icon: spotIcon(s), name: s.name, right: roomOf(s), look: s.state === 'here' ? undefined : 'mut',
      run: () => this.visit(use, s),
    }));
    return { title: 'This computer', rows, ...(DESK && !this.whole() ? { add: { word: 'Add a folder ..', run: () => void this.another(use, link) } } : {}) };
  }
}
