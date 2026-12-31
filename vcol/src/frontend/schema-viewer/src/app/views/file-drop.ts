import { Component, inject, signal } from '@angular/core';
import { size, when } from '../data/format';
import { Desk } from '../state/desk';
import { Workspace } from '../state/workspace';
import { Dialog } from '../ui/dialog';
import { Connection, messageOf } from '../wire/connection';
import type { Entry } from '../wire/messages';

interface Found {
  readonly folder: number;
  readonly entry: Entry;
}
interface Asked {
  readonly name: string;
  readonly programs: boolean;
  readonly found: readonly Found[];
  /** Not all folders were looked through. */
  readonly cut: boolean;
}

/** So many folders are looked through, so deep. */
const MOST = 400;
const DEEP = 6;

/**
 * A file from the desktop that is dropped on the window. The browser tells its name, size and time, never where it lies, so the same file is
 * looked for in the folders of this app. Nothing of it is read or sent.
 */
@Component({
  selector: 'v-file-drop',
  imports: [Dialog],
  host: { '(window:dragenter)': 'over($event)', '(window:dragover)': 'over($event)', '(window:dragleave)': 'out($event)', '(window:drop)': 'drop($event)' },
  template: `
    @if (shown() || desk.over()) {
      <div class="file-drop" aria-hidden="true"><div><b>Drop it to open it</b><span>.vcol: tables and rows</span><span>.qvcol: programs and commands, with the .vcol beside it</span></div></div>
    }
    @if (busy(); as n) {
      <div class="file-drop"><div role="status"><b>Looking for {{ n }}</b><span>in {{ folders() }}</span></div></div>
    }
    @if (asked(); as a) {
      <v-dialog [title]="a.found.length ? 'Which ' + a.name + '?' : a.name + ' is not in these folders'" (closed)="next()">
        @if (a.found.length) {
          <p>There are several files that fit. The browser does not say where the dropped one lies.</p>
          @for (f of a.found; track $index) {
            <button type="button" class="link found-file" (click)="open(a, f)"><b>{{ placeOf(f) }}</b><span class="mid">{{ sizeOf(f.entry.size) }}, {{ timeOf(f.entry.mtime) }}</span></button>
          }
        } @else {
          <p>This app sees only the folders that it was started with: {{ folders() }}.{{ a.cut ? ' There are many folders in them, and not all were looked through.' : '' }}</p>
          <p>Start it for the file itself: <code>vcol app {{ a.name }}</code></p>
        }
        <div class="dialog-foot"><button type="button" class="button" (click)="next()">{{ a.found.length ? 'None of them' : 'Close' }}</button></div>
      </v-dialog>
    }
  `,
})
export class FileDrop {
  private readonly work = inject(Workspace);
  protected readonly desk = inject(Desk);
  private readonly link = inject(Connection);
  protected readonly shown = signal(false);
  protected readonly busy = signal<string | null>(null);
  protected readonly asked = signal<Asked | null>(null);
  private readonly waiting: Asked[] = [];
  protected readonly folders = (): string => this.link.folders().join(', ');
  protected readonly sizeOf = size;
  protected readonly timeOf = (ms: number): string => when(ms);
  protected readonly placeOf = (f: Found): string => `${this.link.folders()[f.folder] ?? ''}/${f.entry.path}`;

  /** The import takes files of its own. */
  private mine(e: DragEvent): boolean {
    return !!e.dataTransfer?.types.includes('Files') && !(e.target as Element | null)?.closest?.('v-import-page');
  }

  protected over(e: DragEvent): void {
    if (!e.dataTransfer?.types.includes('Files')) return;
    if (!this.mine(e)) {
      this.shown.set(false);
      return;
    }
    e.preventDefault(); // else the browser would leave this page and show the file
    const able = this.link.ready() && !this.link.covered();
    e.dataTransfer.dropEffect = able ? 'link' : 'none';
    this.shown.set(able);
  }

  protected out(e: DragEvent): void {
    if (!e.relatedTarget) this.shown.set(false); // out of the window
  }

  protected drop(e: DragEvent): void {
    if (!this.mine(e)) return;
    e.preventDefault();
    this.shown.set(false);
    if (!this.link.ready() || this.link.covered()) return;
    const files = [...(e.dataTransfer?.files ?? [])];
    const good = files.filter((f) => /\.q?vcolx?$/i.test(f.name));
    if (good.length < files.length) {
      const other = files.find((f) => !good.includes(f))!;
      this.work.note.set(`${other.name} is no .vcol or .qvcol file. Tables from CSV, JSON, Excel or a dump come in through Import.`);
    }
    if (good.length) void this.take(good);
  }

  private async take(files: readonly File[]): Promise<void> {
    if (this.busy()) return;
    try {
      this.busy.set(files[0]!.name);
      const { all, cut } = await this.look();
      for (const f of files) {
        const programs = /\.qvcol$/i.test(f.name);
        const name = programs ? f.name.replace(/\.qvcol$/i, '.vcol') : f.name;
        const named = all.filter((x) => x.entry.path.slice(x.entry.path.lastIndexOf('/') + 1) === name);
        // of a .qvcol only the file beside it is listed
        const sized = programs ? named : named.filter((x) => x.entry.size === f.size);
        const exact = programs ? [] : sized.filter((x) => Math.abs(x.entry.mtime - f.lastModified) < 2000);
        const found = exact.length ? exact : sized;
        const a: Asked = { name: f.name, programs, found, cut };
        if (found.length === 1) await this.show(a, found[0]!);
        else this.waiting.push(a);
      }
    } catch (e) {
      this.work.note.set(messageOf(e));
    } finally {
      this.busy.set(null);
      if (!this.asked()) this.next();
    }
  }

  private async look(): Promise<{ all: readonly Found[]; cut: boolean }> {
    const all: Found[] = [];
    let line = this.link.folders().map((_, folder) => ({ folder, path: '', deep: 0 }));
    let left = MOST;
    let cut = false;
    while (line.length) {
      if (line.length > left) cut = true;
      const now = line.slice(0, left);
      left -= now.length;
      const said = await Promise.all(now.map(async (d) => ({ d, entries: await this.link.list(d.folder, d.path).catch(() => []) })));
      line = [];
      for (const { d, entries } of said) {
        for (const entry of entries) {
          if (!entry.folder) all.push({ folder: d.folder, entry });
          else if (d.deep < DEEP) line.push({ folder: d.folder, path: entry.path, deep: d.deep + 1 });
          else cut = true;
        }
      }
      if (!left && line.length) return { all, cut: true };
    }
    return { all, cut };
  }

  protected next(): void {
    this.asked.set(this.waiting.shift() ?? null);
  }

  protected open(a: Asked, f: Found): void {
    void this.show(a, f);
    this.next();
  }

  private async show(a: Asked, f: Found): Promise<void> {
    if (!(await this.work.openFile(f.folder, f.entry.path))) return;
    this.work.home();
    if (a.programs) this.work.side.set('programs');
  }
}
