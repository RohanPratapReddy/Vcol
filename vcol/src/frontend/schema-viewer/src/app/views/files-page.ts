import { Component, DestroyRef, ElementRef, Injector, afterNextRender, computed, effect, inject, signal, untracked } from '@angular/core';
import { NgTemplateOutlet } from '@angular/common';
import { plural, size, when } from '../data/format';
import { FAR, Server, Servers, rightWords, stateWords } from '../state/servers';
import { Workspace } from '../state/workspace';
import { Desk } from '../state/desk';
import { Icon } from '../ui/icon';
import { Menu, MenuItem } from '../ui/menu';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { Entry, SERVER } from '../wire/messages';

interface Shelf {
  readonly folder: number;
  readonly name: string;
  readonly path: string;
  readonly entries: readonly Entry[];
  readonly problem: string | null;
  /** Also what exports have made. */
  readonly all: boolean;
}

const last = (path: string): string => path.slice(path.lastIndexOf('/') + 1);

/** The files below the folders that `vcol app` was started with. Others cannot be reached from a page. */
@Component({
  selector: 'v-files-page',
  imports: [Icon, Menu, NgTemplateOutlet],
  host: { class: 'files-page' },
  template: `
    <h1>Files and servers</h1>
    <div class="files-head">
      <button type="button" class="button" (click)="work.area.set('new-file')">New file</button>
      @if (desk.on) {
        <button type="button" class="button main" (click)="work.pick()">Open</button>
      }
      <button type="button" class="button" (click)="work.addServer()">Add server</button>
    </div>
    @for (s of shelves(); track s.folder) {
      @if (s.folder >= FAR && $first === false && shelves()[$index - 1]!.folder < FAR) {
        <ng-container *ngTemplateOutlet="table" />
      }
      <h2 class="crumbs">
        <button type="button" [disabled]="!s.path" (click)="go(s.folder, '')">{{ s.name }}</button>
        @for (c of crumbs(s); track c.path) {
          <span>/</span><button type="button" [disabled]="c.path === s.path" (click)="go(s.folder, c.path)">{{ c.name }}</button>
        }
      </h2>
      @if (s.problem) {
        <p class="wrong">{{ s.problem }}</p>
      } @else if (s.entries.length) {
        <table class="lines files">
          <thead><tr><th>File</th><th>Size</th><th>Last changed</th><th><span class="unseen">State</span></th></tr></thead>
          <tbody>
            @for (e of s.entries; track e.path) {
              <tr [class.marked]="isMarked(s, e)" [attr.aria-current]="isMarked(s, e) ? 'true' : null">
                <td>
                  @if (e.folder || opens(e.path)) {
                    <button type="button" class="link" (click)="e.folder ? go(s.folder, e.path) : open(s.folder, e.path)">
                      <v-icon [name]="e.folder ? 'open' : 'file'" />{{ nameOf(e.path) }}
                    </button>
                  } @else {
                    <span class="plain-file"><v-icon name="file" />{{ nameOf(e.path) }}</span>
                  }
                </td>
                <td>{{ e.folder ? '' : sizeOf(e.size) }}</td>
                <td>{{ e.folder ? '' : timeOf(e.mtime) }}</td>
                <td>{{ opened().has(s.folder + ':' + e.path) ? 'open' : '' }}</td>
              </tr>
            }
          </tbody>
        </table>
      } @else {
        <p>There is no {{ s.all ? '' : '.vcol ' }}file here.</p>
      }
    }
    @if (!far()) {
      <ng-container *ngTemplateOutlet="table" />
    }
    <ng-template #table>
      @if (servers.all().length) {
        <h2 class="servers-title">Servers</h2>
        <table class="lines files">
          <thead><tr><th>Name</th><th>Address</th><th>State</th><th>You may</th><th>Last used</th><th><span class="unseen">Commands</span></th></tr></thead>
          <tbody>
            @for (s of servers.all(); track s.no) {
              <tr [attr.aria-current]="s.no === far() ? 'true' : null">
                <td><button type="button" class="link" [attr.aria-expanded]="s.no === far()" (click)="show(s)"><v-icon name="server" />{{ s.name }}</button></td>
                <td>{{ s.hidden ? 'IP address hidden' : s.address }}</td>
                <td [class.good-text]="s.state === S.READY" [class.warn-text]="s.state >= S.LOST" [title]="s.text">{{ words(s) }}</td>
                <td>{{ rights(s) }}</td>
                <td>{{ s.used ? timeOf(s.used) : 'never' }}</td>
                <td class="row-end">
                  <span class="anchor">
                    <button type="button" class="plain small" [title]="'Commands of ' + s.name" [attr.aria-label]="'Commands of ' + s.name" aria-haspopup="menu" [attr.aria-expanded]="menu() === s.no" (click)="menu.set(menu() === s.no ? 0 : s.no)"><v-icon name="more" /></button>
                    @if (menu() === s.no) {
                      <v-menu [items]="items(s)" (closed)="menu.set(0)" />
                    }
                  </span>
                </td>
              </tr>
            }
          </tbody>
        </table>
      }
    </ng-template>
    @if (desk.on) {
      <p class="files-note">These are the folders that you have opened files from. Others: Open.</p>
    } @else {
      <p class="files-note">Only the folders that vcol app was started with are shown. For others: vcol app FOLDER</p>
    }
  `,
})
export class FilesPage {
  protected readonly work = inject(Workspace);
  protected readonly servers = inject(Servers);
  protected readonly desk = inject(Desk);
  protected readonly S = SERVER;
  protected readonly FAR = FAR;
  protected readonly far = this.work.far;
  protected readonly menu = signal(0);
  protected readonly words = stateWords;
  protected readonly rights = rightWords;
  private readonly link = inject(Connection);
  protected readonly shelves = signal<readonly Shelf[]>([]);
  protected readonly opened = computed(() => new Set(this.work.files.open().map((f) => f.key)));
  protected readonly nameOf = last;
  protected readonly sizeOf = size;
  protected readonly timeOf = (ms: number): string => when(ms);

  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  private readonly injector = inject(Injector);
  protected readonly opens = (path: string): boolean => /\.vcolx?$/.test(path);
  protected readonly isMarked = (s: Shelf, e: Entry): boolean => this.work.marked()?.folder === s.folder && this.work.marked()?.path === e.path;

  constructor() {
    inject(DestroyRef).onDestroy(() => this.work.marked.set(null));
    effect(() => {
      const m = this.work.marked();
      if (m && this.link.ready()) untracked(() => void this.find(m.folder, m.path));
    });
    // the files of one server; asking for them connects it
    effect(() => {
      const s = this.servers.all().find((x) => x.no === this.far());
      const state = s?.state;
      const name = s?.name;
      if (!this.link.ready() || !this.servers.loaded()) return;
      untracked(() => {
        this.shelves.update((all) => all.filter((x) => x.folder < FAR || (s && x.folder === FAR + s.no)));
        if (!s || !name) return;
        const here = this.shelves().find((x) => x.folder === FAR + s.no);
        const m = this.work.marked();
        const at = m?.folder === FAR + s.no ? m.path.slice(0, Math.max(0, m.path.lastIndexOf('/'))) : null;
        if (state === SERVER.READY || (!here && state === SERVER.OFF)) void this.go(FAR + s.no, at ?? here?.path ?? '', at !== null || !!here?.all);
        else this.put({ folder: FAR + s.no, name, path: here?.path ?? '', entries: here?.entries ?? [], problem: state === SERVER.COMES ? 'Connecting.' : (s.text || `Not connected to ${name}.`), all: false });
      });
    });
    effect(() => {
      this.link.epoch();
      if (!this.link.ready()) return;
      untracked(() => {
        const before = this.shelves();
        const marked = this.work.marked()?.folder;
        for (const [k] of this.link.folders().entries()) if (k !== marked) void this.go(k, before.find((s) => s.folder === k)?.path ?? '');
      });
    });
  }

  protected items(s: Server): readonly MenuItem[] {
    const on = s.state === SERVER.READY || s.state === SERVER.COMES || s.state === SERVER.LOST;
    return [
      on ? { label: 'Disconnect', run: () => this.servers.leave(s) } : { label: 'Connect', run: () => this.servers.connect(s) },
      { label: 'Change', line: true, run: () => {
        this.servers.editing.set(s);
        this.work.area.set('server');
      } },
      { label: 'Remove', run: () => this.remove(s) },
    ];
  }

  private remove(s: Server): void {
    const open = this.work.files.open().filter((f) => f.folder === FAR + s.no);
    if (open.length) {
      this.work.note.set(`${plural(open.length, 'file')} of ${s.name} ${open.length === 1 ? 'is' : 'are'} open. Close ${open.length === 1 ? 'it' : 'them'} first.`);
      return;
    }
    this.work.asking.set({
      title: `Remove ${s.name} from the list?`,
      text: 'Its files stay as they are, and so does your key. To connect again, you add it once more.',
      yes: 'Remove',
      run: async () => {
        try {
          await this.link.server('remove', s.no);
          if (this.far() === s.no) this.far.set(0);
          await this.servers.load();
          return null;
        } catch (e) {
          return messageOf(e);
        }
      },
    });
  }

  protected show(s: Server): void {
    if (s.state === SERVER.LOCKED) this.servers.asking.set(s);
    this.far.set(this.far() === s.no ? 0 : s.no);
  }

  protected crumbs(s: Shelf): { name: string; path: string }[] {
    if (!s.path) return [];
    const parts = s.path.split('/');
    return parts.map((name, k) => ({ name, path: parts.slice(0, k + 1).join('/') }));
  }

  private async find(folder: number, path: string): Promise<void> {
    await this.go(folder, path.includes('/') ? path.slice(0, path.lastIndexOf('/')) : '', true);
    afterNextRender(() => this.host.querySelector('.marked')?.scrollIntoView({ block: 'center' }), { injector: this.injector });
  }

  protected async go(folder: number, path: string, all = this.shelves().find((s) => s.folder === folder)?.all ?? false): Promise<void> {
    let entries: readonly Entry[] = [];
    let problem: string | null = null;
    try {
      entries = [...(await this.link.list(folder, path, all))].sort((a, b) => Number(b.folder) - Number(a.folder) || a.path.localeCompare(b.path));
    } catch (e) {
      if (e instanceof VcolError && e.quiet) return;
      if (folder >= FAR && this.servers.of(folder)?.state !== SERVER.READY) return; // its state says why
      problem = messageOf(e);
    }
    if (folder >= FAR && folder !== FAR + this.far()) return;
    this.put({ folder, name: this.servers.nameOf(folder), path, entries, problem, all });
  }

  private put(shelf: Shelf): void {
    this.shelves.update((all) => [...all.filter((s) => s.folder !== shelf.folder), shelf].sort((a, b) => a.folder - b.folder));
  }

  protected async open(folder: number, path: string): Promise<void> {
    if (await this.work.openFile(folder, path)) this.work.home();
  }
}
