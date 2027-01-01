import { Component, inject, signal } from '@angular/core';
import { Shell } from '../frame/shell';
import { Icon } from '../ui/icon';
import { onNews } from '../wire/desk';
import { Drops } from './drops';
import { hasFiles } from './given';

/** The whole window takes files. What it says is only there while something is held over it. */
@Component({
  selector: 'v-drop',
  imports: [Icon],
  host: { '(window:dragenter)': 'over($event)', '(window:dragover)': 'over($event)', '(window:dragleave)': 'out($event)', '(window:drop)': 'drop($event)' },
  template: `
    @if (shown()) {
      <div class="drop-over" role="status">
        <div class="center"><span class="ring"><v-icon name="folderin" /></span><h1>Let go to open</h1><p>Files of any kind, or a folder. They are copied into this window. Yours stay as they are.</p></div>
      </div>
    }
  `,
})
export class DropPlace {
  private readonly shell = inject(Shell);
  private readonly drops = inject(Drops);
  protected readonly shown = signal(false);
  constructor() {
    this.shell.other = (at) => this.drops.file(at);
    this.shell.older = (at, keep) => this.drops.older(at, keep);
    onNews((n) => {
      if (n.is === 'over') this.shown.set(n.on && this.free());
      else if (n.is === 'brought') void this.drops.brought(n.what);
    });
  }
  /** No window lies over the page. */
  private free(): boolean {
    return !this.shell.over().length;
  }
  protected over(e: DragEvent): void {
    if (!hasFiles(e.dataTransfer)) return;
    if (e.defaultPrevented) return this.shown.set(false); // a page has a place of its own for it, such as the import of the database app
    e.preventDefault(); // else the browser would leave this page and show the file
    if (!this.free()) return;
    e.dataTransfer!.dropEffect = 'copy';
    this.shown.set(true);
  }
  protected out(e: DragEvent): void {
    if (!e.relatedTarget) this.shown.set(false);
  }
  protected drop(e: DragEvent): void {
    this.shown.set(false);
    if (e.defaultPrevented || !hasFiles(e.dataTransfer)) return;
    e.preventDefault();
    if (this.free()) void this.drops.dropped(e.dataTransfer!);
  }
}

/** For the first page of an app: files of this computer, without a folder of the service. */
@Component({
  selector: 'v-bring',
  template: `
    <p class="mut gap">Or drop files here: tables, texts, pictures, sound, PDF, packed files and others.
      <button type="button" class="link" (click)="drops.choose()">Files ..</button>&ngsp;<button type="button" class="link" (click)="drops.choose(true)">A folder ..</button>
    </p>
  `,
})
export class Bring {
  protected readonly drops = inject(Drops);
}
