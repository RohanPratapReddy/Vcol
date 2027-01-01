import { Component, DestroyRef, ElementRef, Injector, afterNextRender, computed, effect, inject, signal, untracked } from '@angular/core';
import { Spot, Thing, besideOf, kindWord } from '../../../../../packages/common/pc/drives';
import { size, when } from '../data/format';
import { Computer } from '../state/computer';
import { Desk } from '../state/desk';
import { FAR } from '../state/servers';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';

/** So many rows are drawn at first; a folder may have a hundred thousand. */
const ROWS = 500;

/** The drives and folders of this computer, and what is in them. */
@Component({
  selector: 'v-computer',
  imports: [Icon],
  host: { class: 'computer' },
  template: `
    @if (work.looked().many; as n) {
      <p><button type="button" class="link" (click)="work.area.set('looking')">{{ n === 1 ? 'Back to the file' : 'Back to the ' + n + ' files' }} in the viewer</button></p>
    }
    <h2 class="crumbs">
      <button type="button" [disabled]="!pc.at()" (click)="pc.at.set(null)">This computer</button>
      @for (c of crumbs(); track $index; let last = $last) {
        <span>/</span><button type="button" [disabled]="last" (click)="pc.at.set(c.at)">{{ c.name }}</button>
      }
    </h2>
    @if (pc.knows('may') && pc.whole()) {
      <p class="computer-may">
        <button type="button" class="button" [attr.aria-pressed]="pc.change()" (click)="work.trying(() => pc.turn(!pc.change()))">{{ pc.change() ? 'Only look' : 'Allow changes' }}</button>
        <span>{{ pc.change() ? 'Files on the drives can be changed from here.' : 'Files on the drives are only looked at.' }}</span>
      </p>
    }
    @if (!pc.at()) {
      @if (pc.spots().length) {
        <table class="lines files">
          <thead><tr><th>Name</th><th>What it is</th><th>Free</th><th>Size</th></tr></thead>
          <tbody>
            @for (s of pc.spots(); track s.no) {
              <tr>
                <td><button type="button" class="link" (click)="visit(s)"><v-icon name="open" />{{ s.name }}</button></td>
                <td>{{ about(s) }}</td><td>{{ s.size && s.kind !== 'place' ? size(s.free) : '' }}</td><td>{{ s.size && s.kind !== 'place' ? size(s.size) : '' }}</td>
              </tr>
            }
          </tbody>
        </table>
      } @else if (pc.looked()) {
        <p>Vcol was started without a folder. Start it with one: <code>vcol app Documents</code></p>
      }
      @if (pc.looked() && !pc.whole()) {
        <p class="files-note">{{ desk.on ? 'These are the folders that you have opened files from. Others: Open.' : 'Whole drives are only shown in the window of Vcol, not in a browser.' }}</p>
      }
    } @else {
      <label class="computer-filter"><span class="unseen">Filter by name</span><input #t class="field" type="search" placeholder="Filter by name" [value]="text()" (input)="text.set(t.value)" /></label>
      @if (problem(); as p) {
        <p class="wrong">{{ p }}</p>
      } @else {
        <table class="lines files">
          <thead><tr><th>Name</th><th>Size</th><th>Last changed</th><th><span class="unseen">State</span></th></tr></thead>
          <tbody>
            @for (t of shown().slice(0, rows()); track t.path) {
              <tr [class.marked]="isMarked(t)" [attr.aria-current]="isMarked(t) ? 'true' : null">
                <td>
                  @if (t.kind === 'folder' || t.kind === 'file') {
                    <button type="button" class="link" (click)="enter(t)"><v-icon [name]="t.kind === 'folder' ? 'open' : 'file'" />{{ t.name }}</button>
                  } @else {
                    <span class="plain-file"><v-icon name="file" />{{ t.name }}{{ t.link ? ', leads to ' + t.link : '' }}</span>
                  }
                </td>
                <td>{{ t.kind === 'file' ? size(t.size) : '' }}</td><td>{{ t.mtime ? time(t.mtime) : '' }}</td><td>{{ opened().has(pc.at()!.folder + ':' + t.path) ? 'open' : '' }}</td>
              </tr>
            } @empty {
              <tr><td>{{ busy() ? 'Looking ..' : text() ? 'Nothing here has this name.' : 'This folder is empty.' }}</td><td></td><td></td><td></td></tr>
            }
          </tbody>
        </table>
        @if (shown().length > rows()) {
          <button type="button" class="button" (click)="rows.set(rows() + 2000)">Show more: {{ shown().length - rows() }} are left</button>
        }
        <p class="files-note">Databases open here. Tables from CSV, JSON, Excel or a dump come in through Import. All other files open in a viewer.</p>
      }
    }
  `,
})
export class ComputerFiles {
  protected readonly pc = inject(Computer);
  protected readonly desk = inject(Desk);
  protected readonly work = inject(Workspace);
  private readonly injector = inject(Injector);
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  protected readonly size = size;
  protected readonly time = (ms: number): string => when(ms);
  protected readonly text = signal('');
  protected readonly rows = signal(ROWS);
  protected readonly busy = signal(false);
  protected readonly problem = signal('');
  private readonly things = signal<readonly Thing[]>([]);
  protected readonly opened = computed(() => new Set(this.work.files.open().map((f) => f.key)));
  protected readonly isMarked = (t: Thing): boolean => this.work.marked()?.folder === this.pc.at()?.folder && this.work.marked()?.path === t.path;
  protected readonly about = (s: Spot): string => (s.state === 'asking' ? 'asking ..' : s.state === 'silent' ? 'does not answer. Ask it again' : [kindWord(s), s.system, s.read_only ? 'read only' : ''].filter(Boolean).join(', '));
  protected readonly crumbs = computed(() => {
    const a = this.pc.at();
    if (!a) return [];
    const parts = a.path.split('/').filter(Boolean);
    return [{ name: this.pc.nameOf(a.folder), at: { folder: a.folder, path: '' } }, ...parts.map((name, k) => ({ name, at: { folder: a.folder, path: parts.slice(0, k + 1).join('/') } }))];
  });
  protected readonly shown = computed(() => {
    const t = this.text().trim().toLowerCase();
    const no = besideOf(this.things().map((x) => x.name));
    return this.things().filter((x) => !no.has(x.name) && (!t || x.name.toLowerCase().includes(t))).sort((a, b) => Number(b.kind === 'folder') - Number(a.kind === 'folder') || a.name.localeCompare(b.name, 'en', { numeric: true }));
  });

  constructor() {
    // a file was asked for: the folder that it lies in
    effect(() => {
      const m = this.work.marked();
      if (m && m.folder < FAR) untracked(() => this.pc.at.set({ folder: m.folder, path: m.path.slice(0, Math.max(0, m.path.lastIndexOf('/'))) }));
    });
    // another program may have changed something meanwhile
    const back = (): void => {
      const at = this.pc.at();
      if (at && !this.busy()) this.pc.list(at, false, new AbortController().signal, (all, more) => more || this.pc.at() !== at || this.things.set(all)).catch(() => undefined);
    };
    addEventListener('focus', back);
    inject(DestroyRef).onDestroy(() => removeEventListener('focus', back));
    effect((clean) => {
      const at = this.pc.at();
      const stop = new AbortController();
      clean(() => stop.abort());
      untracked(() => {
        this.things.set([]);
        this.text.set('');
        this.rows.set(ROWS);
        this.problem.set('');
        this.busy.set(!!at);
        if (!at) return;
        this.pc.list(at, false, stop.signal, (all, more) => {
          this.things.set(all);
          this.busy.set(more);
          if (!more) this.showMarked();
        }, (to) => this.pc.at.set(to)).catch((e: unknown) => {
          if (stop.signal.aborted) return;
          this.busy.set(false);
          this.problem.set(e instanceof Error ? e.message : String(e));
        });
      });
    });
  }
  protected visit(s: Spot): void {
    if (s.state === 'silent') this.work.trying(() => this.pc.look(true));
    else this.pc.at.set({ folder: s.no, path: '' });
  }
  private showMarked(): void {
    const m = this.work.marked();
    if (!m || m.folder !== this.pc.at()?.folder) return;
    const k = this.shown().findIndex((t) => t.path === m.path);
    if (k >= this.rows()) this.rows.set(k + 1);
    afterNextRender(() => this.host.querySelector('.marked')?.scrollIntoView({ block: 'center' }), { injector: this.injector });
  }
  protected async enter(t: Thing): Promise<void> {
    const folder = this.pc.at()!.folder;
    if (t.kind === 'folder') this.pc.at.set({ folder, path: t.path });
    else if (!/\.vcolx?$/.test(t.name)) this.work.look({ folder, path: t.path });
    else if (await this.work.openFile(folder, t.path)) this.work.home();
  }
}
