import { Component, computed, effect, inject, signal } from '@angular/core';
import { byName, kindOf, plural, size, sum } from '../data';
import { Shell } from '../frame/shell';
import { ask } from '../ui/ask';
import { iconOf } from '../ui/icon-of';
import { Col, List } from '../ui/list';
import { nameOf } from '../wire/link';
import { Drops, Held } from './drops';

const WORDS: Readonly<Record<Held['sort'], string>> = { vcol: 'file of Vcol', zip: 'packed files', tar: 'packed files', sqlite: 'database', dump: 'database as text', table: 'table', view: '' };

/** The files that were brought in from this computer. */
@Component({
  selector: 'v-held',
  imports: [List],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body" [style]="'display: flex; flex-direction: column'">
      <div class="head"><h1>From this computer</h1><span class="mut">copies, as long as this window is open. Your own files stay as they are</span></div>
      <v-list [style]="'flex: 1; min-height: 0'" name="Files from this computer" [many]="true" [rows]="rows()" [cols]="cols" [icon]="icon" [(chosen)]="chosen" none="Drop files or a folder on this window." (opened)="drops.open($event)" />
    </div>
    <div class="foot">
      <span class="said">{{ chosen().size ? plural(chosen().size, 'file') + ' chosen' : 'Enter opens a file' }}</span>
      <button type="button" class="btn" (click)="drops.choose()">More files ..</button>
      <button type="button" class="btn" [disabled]="!chosen().size" (click)="away()">Take away</button>
      <button type="button" class="btn" [disabled]="chosen().size !== 1" (click)="drops.back(one())">Save to this computer ..</button>
      <button type="button" class="btn main" [disabled]="chosen().size !== 1" (click)="drops.open(one())">Open</button>
    </div>
  `,
})
export class HeldPage {
  protected readonly drops = inject(Drops);
  private readonly shell = inject(Shell);
  protected readonly plural = plural;
  protected readonly chosen = signal<ReadonlySet<Held>>(new Set());
  protected readonly rows = computed(() => [...this.drops.held()].sort(byName));
  protected readonly icon = (h: Held) => iconOf(h.name);
  protected readonly cols: readonly Col<Held>[] = [
    { title: 'Name', grow: 3, text: (h) => h.name, order: byName },
    { title: 'Size', width: 110, right: true, look: 'num', text: (h) => size(h.size), order: (a, b) => a.size - b.size },
    { title: 'What it is', grow: 1, look: 'mut', text: (h) => WORDS[h.sort] || (kindOf(h.name) === 'other' ? 'file' : kindOf(h.name)) },
    { title: '', grow: 1, look: 'amb', text: (h) => (this.drops.changed().has(h) ? 'changed here only' : '') },
  ];
  constructor() {
    void this.drops.look();
    effect(() => {
      const p = this.shell.now();
      if (p?.key === 'drops') p.use.status.set(`${plural(this.rows().length, 'file')}, ${size(sum(this.rows().map((h) => h.size)))}`);
    });
  }
  protected one(): Held {
    return [...this.chosen()][0]!;
  }
  protected async away(): Promise<void> {
    const all = [...this.chosen()];
    const bad = all.filter((h) => this.drops.changed().has(h));
    if (bad.length && (await ask(this.shell, 'Take them away?', [`${bad.length === 1 ? `${nameOf(bad[0]!.name)} was` : `${plural(bad.length, 'file')} were`} changed here and not saved to this computer.`], [['Keep them', true], ['Take away']])) !== 1) return;
    // a page that shows one of them goes first, and may ask
    for (const p of this.shell.pages().filter((x) => all.some((h) => x.key === `loose:${h.folder}:${h.path}`))) if (!(await this.shell.close(p))) return;
    this.chosen.set(new Set());
    await this.drops.letGo(all);
  }
}
