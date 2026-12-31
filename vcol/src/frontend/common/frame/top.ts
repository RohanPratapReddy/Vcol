import { Component, ElementRef, computed, inject, resource, signal, viewChild } from '@angular/core';
import { Drops } from '../drop/drops';
import { Icon } from '../ui/icon';
import { Menu, MenuItem } from '../ui/menu';
import { patterns } from '../find/patterns';
import { folderTable } from '../sets/folder';
import { sets } from '../sets/sets';
import { protect } from '../guard/protect';
import { Shell } from './shell';
import type { Found } from './use';

function flat(items: readonly MenuItem[]): Found[] {
  return items.filter((i) => i.run).map((i) => ({ icon: i.icon ?? 'unfold', name: i.label.replace(/ \.\.$/, ''), where: i.note, run: () => void i.run!() }));
}

@Component({
  selector: 'v-top',
  imports: [Icon, Menu],
  host: { class: 'top', role: 'banner' },
  template: `
    <div class="anchor">
      <button type="button" class="round" aria-label="Menu" aria-haspopup="menu" (click)="open.set(open() === 'menu' ? '' : 'menu')"><v-icon name="menu" /></button>
      @if (open() === 'menu') {
        <v-menu [items]="menu()" (closed)="open.set('')" />
      }
    </div>
    @if (!shell.joined()) {
      <button type="button" class="round" aria-label="Start" title="Start" (click)="shell.use()?.home()"><v-icon name="home" /></button>
    }
    <div class="anchor">
      <button type="button" class="filename" aria-haspopup="menu" (click)="open.set(open() === 'files' ? '' : 'files')"><span class="cut">{{ shell.use()?.title() }}</span><v-icon name="choose-file" /></button>
      @if (open() === 'files') {
        <v-menu [items]="shell.use()?.files() ?? []" (closed)="open.set('')" />
      }
    </div>
    @if (shell.joined(); as j) {
      <button type="button" class="search all" aria-label="Find anything, in all files" (click)="j.find()"><v-icon name="search" /><span>Find anything, in all files</span><span class="end small">Alt K</span></button>
    }
    <div class="search" role="search" [hidden]="!!shell.joined()">
      <v-icon name="search" />
      <input #box type="search" placeholder="Find files and commands" aria-label="Find files and commands" autocomplete="off" role="combobox" aria-controls="found" [attr.aria-expanded]="!!text()" [value]="text()" (input)="text.set(box.value); at.set(0)" (keydown)="key($event)" (blur)="late()" />
      @if (text()) {
        <div id="found" class="menu" role="listbox" [style]="'right: 0; min-width: 340px'">
          @for (f of found(); track $index) {
            <button type="button" role="menuitem" [style.background]="$index === at() ? 'var(--cho)' : null" (pointerdown)="$event.preventDefault()" (click)="take(f)">
              <span class="menu-sign"><v-icon [name]="f.icon" /></span><span class="cut">{{ f.name }}</span>
              @if (f.where) {
                <span class="menu-note">{{ f.where }}</span>
              }
            </button>
          } @empty {
            <div class="menu-head">{{ names.isLoading() ? 'Looking ..' : 'Nothing with this name' }}</div>
          }
        </div>
      }
    </div>
    <div class="toggles" role="group" aria-label="Parts of the window">
      <button type="button" aria-label="List at the left" title="List at the left" [attr.aria-pressed]="shell.left()" (click)="shell.turn('left')"><v-icon name="pane-left" /></button>
      @let what = shell.joined() ? 'Terminal below' : 'Problems and jobs below';
      <button type="button" [attr.aria-label]="what" [title]="what" [attr.aria-pressed]="shell.below()" (click)="shell.turn('below')"><v-icon [name]="shell.joined() ? 'term' : 'pane-bottom'" /></button>
      <button type="button" aria-label="Details at the right" title="Details at the right" [attr.aria-pressed]="shell.right()" (click)="shell.turn('right')"><v-icon name="pane-right" /></button>
      <i></i>
      <button type="button" aria-label="Only the page" title="Only the page" (click)="shell.turnAll()"><v-icon name="pane-none" /></button>
    </div>
    <button type="button" class="theme" [attr.aria-label]="shell.theme() === 'dark' ? 'Light' : 'Dark'" (click)="shell.turnTheme()"><v-icon [name]="shell.theme() === 'dark' ? 'sun' : 'moon'" /></button>
  `,
})
export class Top {
  private readonly drops = inject(Drops);
  protected readonly shell = inject(Shell);
  protected readonly open = signal<'' | 'menu' | 'files'>('');
  protected readonly text = signal('');
  protected readonly at = signal(0);
  private readonly box = viewChild.required<ElementRef<HTMLInputElement>>('box');
  protected readonly names = resource({
    params: () => ({ text: this.text().trim(), use: this.shell.use() }),
    loader: async ({ params, abortSignal }) => {
      if (!params.text || !params.use) return [];
      await new Promise((ok) => setTimeout(ok, 120));
      return abortSignal.aborted ? [] : [...(await params.use.find(params.text))];
    },
  });
  protected readonly found = computed(() => {
    const t = this.text().trim().toLowerCase();
    const u = this.shell.use();
    if (!t || !u) return [];
    const words: Found[] = [...flat(u.menu()), ...u.tools().filter((x) => x !== '|' && !!x.run).map((x) => (x === '|' ? null! : { icon: x.icon, name: x.word, run: () => void x.run!() }))];
    const seen = new Set<string>();
    const commands = words.filter((f) => f.name.toLowerCase().includes(t) && !seen.has(f.name) && !!seen.add(f.name)).slice(0, 6);
    return [...(this.names.hasValue() ? this.names.value() : []).slice(0, 10), ...commands];
  });

  protected readonly menu = computed(() => {
    const u = this.shell.use();
    const at = u?.place();
    const own: readonly MenuItem[] = [...(u?.menu() ?? []), { label: 'Open files of this computer ..', icon: 'open' as const, line: !!u?.menu().length, run: () => void this.drops.choose() }, { label: 'Open a folder of this computer ..', icon: 'folderin' as const, run: () => void this.drops.choose(true) }, ...(this.drops.many() ? [{ label: `Files from this computer (${this.drops.many()})`, icon: 'doc' as const, run: () => this.drops.list() }] : []), ...(u && at && u.searchedAs() ? [{ label: 'Search with a pattern ..', icon: 'search' as const, run: () => patterns(this.shell, u, at) }] : []), ...(u && at ? [{ label: 'Seal and sign ..', icon: 'lock' as const, run: () => protect(this.shell, u, at) }, { label: 'Tables in many files ..', icon: 'table' as const, run: () => sets(this.shell, u, at) }, { label: 'A folder as one table ..', icon: 'folder' as const, run: () => folderTable(this.shell, u, at) }] : [])];
    const more = this.shell.joined()?.menu() ?? [];
    return own.length && more.length ? [...own, { ...more[0]!, line: true }, ...more.slice(1)] : [...own, ...more];
  });
  focus(): void {
    const j = this.shell.joined();
    if (j) return j.find();
    this.box().nativeElement.focus();
    this.box().nativeElement.select();
  }
  protected late(): void {
    setTimeout(() => this.text.set(''), 150);
  }
  protected take(f: Found): void {
    this.text.set('');
    this.box().nativeElement.blur();
    f.run();
  }
  protected key(e: KeyboardEvent): void {
    const all = this.found();
    if (e.key === 'ArrowDown') this.at.update((k) => Math.min(all.length - 1, k + 1));
    else if (e.key === 'ArrowUp') this.at.update((k) => Math.max(0, k - 1));
    else if (e.key === 'Enter') {
      const f = all[this.at()];
      if (f) this.take(f);
    } else if (e.key === 'Escape') this.box().nativeElement.blur();
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}
