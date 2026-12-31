import { Component, computed, effect, inject, input, signal } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { plural, said } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { chooseFile } from '../../../packages/common/ui/files';
import { Col, List } from '../../../packages/common/ui/list';
import { Choice, RowOf, Rows, Tick } from '../../../packages/common/ui/parts';
import type { Place } from '../../../packages/common/wire/link';
import type { ExplorerUse } from '../explorer';
import type { Mounted } from '../model';

/** Every program can open the files then. */
@Component({
  selector: 'x-connect',
  imports: [Rows, Choice, Tick],
  template: `
    <div class="body">
      <div class="head"><h1>Use {{ u().fs()!.name }} as a folder</h1><span class="mut">every program can then open its files</span></div>
      <v-rows [of]="rows()" [key]="220" />
      <h2 [style]="'margin: 28px 0 10px'">How</h2>
      <v-tick [(value)]="read">only for reading</v-tick>
      <v-tick [(value)]="noexec">programs in it cannot be started from this folder</v-tick>
      <v-tick [(value)]="others" note="They may then do everything that this user may do.">other people of this computer may use it, too</v-tick>
      <h2 [style]="'margin: 28px 0 10px'">When is something safe on the disk?</h2>
      <v-choice name="When is something safe" [of]="[[false, 'After a moment, or when the program asks for it', 'fast, as on any disk'], [true, 'At once, with every write', 'slower, nothing is lost when the power goes']]" [(value)]="sync" />
    </div>
    <div class="foot"><span class="said">Ends when you take it off, or when the computer stops</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!to() || busy()" (click)="go()">Connect</button></div>
  `,
})
export class Connect {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly to = signal<Place | null>(null);
  protected readonly read = signal(false);
  protected readonly noexec = signal(true);
  protected readonly others = signal(false);
  protected readonly sync = signal(false);
  protected readonly busy = signal(false);
  protected readonly rows = computed<readonly RowOf[]>(() => [
    { icon: 'folder', name: 'Folder on this computer', value: this.to() ? [this.shell.folderName(this.to()!.folder), ...this.to()!.path.split('/').filter(Boolean)].join(' / ') : 'choose an empty one ..', now: true, run: () => this.choose() },
    { icon: 'person', name: 'As the user', value: this.u().fs()!.user(), note: 'the rights are theirs' },
  ]);
  constructor() {
    effect(() => this.u().status.set('Not connected yet'));
  }
  private async choose(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'An empty folder', want: 'folder', button: 'This folder' });
    if (p) this.to.set(p);
  }
  protected async go(): Promise<void> {
    this.busy.set(true);
    const ok = await this.shell.try(() => this.u().fs()!.ask({ do: 'mount', read_only: this.read(), no_exec: this.noexec(), allow_other: this.others(), sync: this.sync() }, { to: this.to()! }).then(() => true));
    this.busy.set(false);
    if (!ok) return;
    await this.u().again();
    this.close();
    this.u().showMounts();
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
}
@Component({
  selector: 'x-connect-side',
  template: `
    <section class="part"><h3>Linux</h3><p class="small">Works through FUSE, as a normal user.</p></section>
    <section class="part"><h3>Windows</h3><p class="small">Needs the part "Projected File System" of Windows. Once switched on, it stays.</p></section>
    <section class="part"><h3>macOS</h3><p class="small">Works through NFS, without other programs.</p></section>
    <section class="part"><p class="small">While it is connected, this window and all programs see the same files.</p></section>
  `,
})
export class ConnectSide {}

@Component({
  selector: 'x-mounts',
  imports: [List],
  template: `
    <div class="body">
      <div class="head"><h1>Connected folders</h1><span class="mut">of all .vcol files on this computer</span></div>
      <v-list [whole]="true" name="Connected folders" [height]="44" [rows]="u().mounts()" [cols]="cols" [icon]="icon" [(chosen)]="chosen" none="None is connected." />
      @if (u().mounts().length) {
        <div class="note plain"><b>While it is connected</b><span>Other programs open, change and save the files as in any folder. The rights are those of the user it is connected as.</span></div>
        <p class="small">Taking it off waits until everything is safe on the disk. Files that are still open in a program have to be closed first.</p>
      }
    </div>
    <div class="foot"><span class="said"></span><button type="button" class="btn" (click)="u().connect()">Connect ..</button>
      @if (one(); as m) {
        <button type="button" class="btn main" [disabled]="!m.mine" (click)="off(m)">Take it off</button>
      }
    </div>
  `,
})
export class Mounts {
  readonly u = input.required<ExplorerUse>();
  protected readonly chosen = signal<ReadonlySet<Mounted>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? null);
  protected readonly icon = () => 'drive' as const;
  protected readonly cols: readonly Col<Mounted>[] = [
    { title: 'Folder', grow: 2, text: (m) => m.folder },
    { title: 'File', text: (m) => m.file },
    { title: 'As', width: 110, look: 'mut', text: (m) => m.user },
    { title: 'How', width: 200, look: 'mut', text: (m) => (m.read_only ? 'only reading' : 'reading and writing') },
    { title: 'Since', width: 140, look: 'mut', text: (m) => said(m.since) },
  ];
  constructor() {
    effect(() => this.u().status.set(`${plural(this.u().mounts().length, 'folder')} ${this.u().mounts().length === 1 ? 'is' : 'are'} connected`));
  }
  protected off(m: Mounted): void {
    void this.u().does({ do: 'unmount', folder: m.folder }, `${m.folder} is taken off`);
  }
}
