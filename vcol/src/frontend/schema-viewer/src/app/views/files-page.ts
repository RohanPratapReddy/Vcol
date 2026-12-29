import { Component, DestroyRef, ElementRef, Injector, afterNextRender, computed, effect, inject, signal, untracked } from '@angular/core';
import { size, when } from '../data/format';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { Connection, VcolError, messageOf } from '../wire/connection';
import type { Entry } from '../wire/messages';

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
  imports: [Icon],
  host: { class: 'files-page' },
  template: `
    <h1>Files</h1>
    @for (s of shelves(); track s.folder) {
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
    <p class="files-note">Only the folders that vcol app was started with are shown. For others: vcol app FOLDER</p>
  `,
})
export class FilesPage {
  private readonly work = inject(Workspace);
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
      problem = messageOf(e);
    }
    const shelf: Shelf = { folder, name: this.link.folders()[folder] ?? '', path, entries, problem, all };
    this.shelves.update((all) => [...all.filter((s) => s.folder !== folder), shelf].sort((a, b) => a.folder - b.folder));
  }

  protected async open(folder: number, path: string): Promise<void> {
    if (await this.work.openFile(folder, path)) this.work.home();
  }
}
