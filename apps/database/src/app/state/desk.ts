import { Injectable, inject, signal } from '@angular/core';
import { Brought, DESK, Data, dataOf, desk, onBegan, onNews } from '../wire/desk';
import { Connection, messageOf } from '../wire/connection';
import { Places } from './places';
import { Workspace } from './workspace';

/** What only the desktop program can do: windows of the system, files from everywhere, and its own end. In a browser nothing of it is used. */
@Injectable({ providedIn: 'root' })
export class Desk {
  readonly on = DESK;
  private readonly link = inject(Connection);
  private readonly work = inject(Workspace);
  private readonly places = inject(Places);
  /** This account has users of Vcol: nothing opens before their file does. */
  readonly locked = signal(false);
  /** Files are being held over the window. */
  readonly over = signal(false);
  /** The import page takes what is dropped, when it is shown. */
  take: ((name: string, files: readonly { readonly path: string; readonly data: Data }[], folder: boolean) => void) | null = null;
  /** Why the window may not close yet; null: it may. */
  why: () => string | null = () => null;
  private busy = false;

  start(): void {
    if (!DESK) return;
    onBegan((b) => {
      this.locked.set(b.locked);
      if (b.locked) return;
      this.link.arrival = { tab: false, files: b.brought.files };
      if (b.brought.folder !== null && !b.brought.files.length) this.work.area.set('files');
      if (b.brought.problem) this.work.note.set(b.brought.problem);
    });
    onNews((n) => {
      if (n.is === 'over') this.over.set(n.on && this.link.ready());
      else if (n.is === 'closing') this.closing();
      else void this.bring(n.what);
    });
    this.work.askForFiles = () => void this.files();
    this.places.askForFolder = (done) => void this.folder(done);
    // a menu with "Reload" and "Back", and their keys, are for pages in a browser
    document.addEventListener('contextmenu', (e) => {
      if (!(e.target as Element | null)?.closest?.('input, textarea, [contenteditable]')) e.preventDefault();
    });
    document.addEventListener('keydown', (e) => {
      if (e.key === 'F5' || e.key === 'BrowserBack' || ((e.ctrlKey || e.metaKey) && !e.altKey && ['r', 'p', 'g', 'j', 'u'].includes(e.key.toLowerCase())) || (e.altKey && ['ArrowLeft', 'ArrowRight'].includes(e.key))) e.preventDefault();
    });
  }

  async unlock(password: string): Promise<void> {
    await desk.unlock(password);
    this.link.start();
  }

  private async ask(what: () => Promise<Brought>, then: (b: Brought) => void | Promise<void>): Promise<void> {
    if (this.busy) return; // the window of the system is there already
    this.busy = true;
    try {
      await then(await what());
    } catch (e) {
      this.work.note.set(messageOf(e));
    } finally {
      this.busy = false;
    }
  }

  files(): Promise<void> {
    return this.ask(desk.files, (b) => this.bring(b));
  }

  folder(done: (place: string) => void): Promise<void> {
    return this.ask(desk.folder, async (b) => {
      this.link.folders.set(b.folders);
      if (b.problem) this.work.note.set(b.problem);
      if (b.folder === null) return;
      await this.places.look();
      done(`${b.folder}:`);
    });
  }

  private async bring(b: Brought): Promise<void> {
    if (this.link.covered() || !this.link.ready()) return;
    this.link.folders.set(b.folders);
    if (b.problem) this.work.note.set(b.problem);
    for (const f of b.files) {
      if (!(await this.work.openFile(f.folder, f.path))) continue;
      this.work.home();
      if (f.programs) this.work.side.set('programs');
    }
    if (b.loose.length) {
      const files = b.loose.map((l) => ({ path: l.path, data: dataOf(l) }));
      const first = files[0]!.path;
      const top = first.split('/')[0]!;
      if (this.take) this.take(top, files, first.includes('/'));
      else this.work.note.set(`${top} is no .vcol or .qvcol file. Tables from CSV, JSON, Excel or a dump come in through Import.`);
    } else if (b.folder !== null && !b.files.length) this.work.area.set('files');
  }

  private closing(): void {
    void desk.heard();
    const why = this.why();
    if (!why) return void desk.quit();
    this.work.asking.set({ title: 'Close Vcol?', text: why, yes: 'Close', run: async () => (await desk.quit(), null) });
  }
}
