import { Component, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { copyText, count, day, plural, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { iconOf } from '../../../packages/common/ui/icon-of';
import { Col, List } from '../../../packages/common/ui/list';
import { Seg } from '../../../packages/common/ui/parts';
import { aboveOf, nameOf } from '../../../packages/common/wire/link';
import { TxtModel } from '../../../packages/common/view/txt';
import { Viewed } from '../../../packages/common/view/viewed';
import type { ArchiveUse } from '../archive';
import type { Entry, GrepHit } from '../model';

/** Names, words in the texts, and files that lie in the archive more than once. */
@Component({
  selector: 'a-search',
  imports: [Seg, List, Icon],
  template: `
    <div class="body tight" [style]="'display: flex; flex-direction: column; padding: 14px 24px 0'">
      <div class="head"><h1>Search</h1><span class="mut">{{ what() === 'inside' ? 'texts only; others are left out unless you ask' : what() === 'twice' ? 'the same bytes under several names' : 'in the whole archive, nothing is unpacked for names' }}</span></div>
      <div class="line">
        <v-seg name="Where to look" [of]="ways" [width]="110" [(value)]="what" />
        @if (what() !== 'twice') {
          <input #t class="field" [class.mono]="what() === 'names'" [style]="'width: 320px'" [attr.aria-label]="what() === 'names' ? 'Pattern' : 'Text'" [placeholder]="what() === 'names' ? '**/price*' : ''" [value]="text()" (input)="text.set(t.value)" (keydown.enter)="go()" />
          <input #w class="field" [style]="'width: 200px'" aria-label="Where" placeholder="everywhere" [value]="where()" (input)="where.set(w.value)" (keydown.enter)="go()" />
          <button type="button" class="btn main" [disabled]="!text().trim() || !!stop()" (click)="go()">Search</button>
        }
      </div>
      @if (what() === 'names') {
        <p class="small" [style]="'margin: 8px 0 14px'">* stays in one folder, ** goes through all, ? is one letter</p>
        <v-list [style]="'flex: 1'" name="Found names" [rows]="names()" [cols]="cols" [icon]="icon" [many]="true" [(chosen)]="chosen" [none]="asked() ? 'No name fits.' : ''" (opened)="open($event)" />
        <div class="note plain" [style]="'flex: none; margin: 12px 0'"><b>Different capitals are different names here</b><span>"Price" and "price" are two files in Vcol. On Windows and macOS they may fall together when you unpack.</span></div>
      } @else if (what() === 'twice') {
        <div [style]="'flex: 1; overflow: auto; margin-top: 14px'">
          @for (g of u().archive()?.twice() ?? []; track g[0]!.path) {
            <div class="box pad" [style]="'margin-bottom: 8px'"><div [style]="'display: flex; justify-content: space-between'"><span class="strong">{{ g.length }} names</span><span class="num">{{ size(g[0]!.size) }}, kept once</span></div>
              @for (e of g; track e.path) {
                <button type="button" class="link" [style]="'display: block'" (click)="open(e)">{{ e.path }}</button>
              }
            </div>
          } @empty {
            <p class="wait">No file is in it twice.</p>
          }
        </div>
      } @else {
        <div class="line" [style]="'margin: 10px 0 14px'">
          <label class="tick"><input type="checkbox" [checked]="nocase()" (change)="nocase.set(!nocase())" /><span>capitals do not matter</span></label>
          <label class="tick"><input type="checkbox" [checked]="binary()" (change)="binary.set(!binary())" /><span>also files that are no text</span></label>
        </div>
        <div [style]="'flex: 1; overflow: auto'">
          @for (f of files(); track f.path) {
            <div [style]="'padding-bottom: 12px; border-bottom: 1px solid var(--line); margin-bottom: 12px'">
              <div class="line"><v-icon name="doc" /><span class="strong" [style]="'flex: 1'">{{ f.path }}</span><span class="mut">{{ lines(f.hits.length) }}</span></div>
              @for (h of f.hits; track $index) {
                <button type="button" class="left-row" (click)="line(h)"><span class="mono mut" [style]="'width: 56px; text-align: right'">{{ h.line || '' }}</span><span class="cut mut">{{ h.text.slice(0, h.at) }}<span class="hit" [style]="'color: var(--ink)'">{{ h.text.slice(h.at, h.at + asked().length) }}</span>{{ h.text.slice(h.at + asked().length) }}</span></button>
              }
            </div>
          } @empty {
            <p class="mut">{{ stop() ? 'Looking ..' : asked() ? 'No text has it.' : '' }}</p>
          }
        </div>
      }
    </div>
    <div class="foot">
      <span class="said">{{ foot() }}</span>
      @if (stop()) {
        <button type="button" class="btn" (click)="stop()!.abort()">Stop</button>
      }
      @if (asked() && what() !== 'twice' && u().changes() && u().notes()?.ready()) {
        <button type="button" class="btn" (click)="keep()">Keep this search ..</button>
      }
      @if (what() === 'names' && names().length) {
        <button type="button" class="btn" (click)="unpack()">Unpack these ..</button>
        <button type="button" class="btn main" [disabled]="chosen().size !== 1" (click)="folder()">Show in its folder</button>
      } @else if (what() === 'inside' && hits().length) {
        <button type="button" class="btn" (click)="copy()">Copy the list</button>
      }
    </div>
  `,
})
export class Search {
  private readonly shell = inject(Shell);
  readonly u = input.required<ArchiveUse>();
  protected readonly ways = [['names', 'Names'], ['inside', 'Inside files'], ['twice', 'In it twice']] as const;
  protected readonly what = signal<'names' | 'inside' | 'twice'>('names');
  protected readonly text = signal('');
  protected readonly where = signal('');
  protected readonly nocase = signal(true);
  protected readonly binary = signal(false);
  protected readonly asked = signal('');
  protected readonly names = signal<readonly Entry[]>([]);
  protected readonly hits = signal<readonly GrepHit[]>([]);
  protected readonly chosen = signal<ReadonlySet<Entry>>(new Set());
  protected readonly stop = signal<AbortController | null>(null);
  protected readonly ms = signal(0);
  protected readonly size = size;
  protected readonly icon = (e: Entry) => (e.kind === 'folder' ? ('folder' as const) : iconOf(e.path));
  protected readonly lines = (n: number): string => plural(n, 'line');
  protected readonly cols: readonly Col<Entry>[] = [
    { title: 'Name', grow: 2, text: (e) => nameOf(e.path), order: (a, b) => nameOf(a.path).localeCompare(nameOf(b.path)) },
    { title: 'Found in', grow: 2, look: 'mut', text: (e) => this.by().get(e.path) ?? 'the name' },
    { title: 'Folder', grow: 2, look: 'mut', text: (e) => aboveOf(e.path).replaceAll('/', ' / '), order: (a, b) => a.path.localeCompare(b.path) },
    { title: 'Size', width: 120, right: true, look: 'num', text: (e) => (e.kind === 'folder' ? '' : size(e.size)), order: (a, b) => a.size - b.size },
    { title: 'Changed', width: 160, look: 'mut', text: (e) => day(e.mtime_ms ?? 0), order: (a, b) => (a.mtime_ms ?? 0) - (b.mtime_ms ?? 0) },
  ];
  /** Found by what people say about it, not by its name. */
  private readonly by = signal<ReadonlyMap<string, string>>(new Map());
  protected readonly files = computed(() => {
    const by = new Map<string, GrepHit[]>();
    for (const h of this.hits()) by.set(h.path, [...(by.get(h.path) ?? []), h]);
    return [...by].map(([path, hits]) => ({ path, hits }));
  });
  protected readonly foot = computed(() => {
    const all = this.u().archive()?.total().files ?? 0;
    if (this.what() === 'twice') return 'What is there twice takes the room of one';
    if (!this.asked()) return '';
    return this.what() === 'names' ? `${count(this.names().length)} of ${count(all)} names` : `${plural(this.hits().length, 'line')} in ${plural(this.files().length, 'file')}, in ${(this.ms() / 1000).toFixed(1)} s`;
  });
  constructor() {
    effect(() => {
      const w = this.u().wanted();
      untracked(() => {
        this.what.set(w);
        if (w === 'inside' && this.u().folder()) this.where.set(this.u().folder());
      });
    });
    effect(() => {
      this.what();
      untracked(() => (this.asked.set(''), this.names.set([]), this.hits.set([])));
    });
    effect(() => {
      const q = this.u().wantedSearch();
      if (!q) return;
      untracked(() => {
        const o = (q['options'] ?? {}) as Readonly<Record<string, unknown>>;
        this.u().wantedSearch.set(null);
        this.what.set(q['in'] === 'inside' ? 'inside' : 'names');
        this.text.set(String(q['for'] ?? ''));
        this.where.set(typeof o['where'] === 'string' ? o['where'] : '');
        this.nocase.set(o['nocase'] !== false);
        this.binary.set(o['binary'] === true);
        setTimeout(() => void this.go()); // after the lists were emptied for the other kind of search
      });
    });
  }
  protected async go(): Promise<void> {
    const text = this.text().trim();
    const a = this.u().archive();
    if (!text || !a) return;
    this.stop()?.abort();
    const stop = new AbortController();
    this.stop.set(stop);
    const where = this.where().trim().replace(/^\/+|\/+$/g, '');
    const began = Date.now();
    try {
      if (this.what() === 'names') {
        // a word without signs means: anywhere in a name
        const p = /[*?/]/.test(text) ? text : `**/*${text}*`;
        const found = await a.ask<readonly Entry[]>({ do: 'find', pattern: where ? `${where}/${p}` : p, most: 5000 }, { stop: stop.signal });
        const said = /[*?/]/.test(text) ? [] : (this.u().notes()?.matching('entry', text) ?? []).filter((m) => !where || m.note.name.startsWith(`${where}/`));
        const have = new Set(found.map((e) => e.path));
        const more = said.flatMap((m): Entry[] => {
          const i = have.has(m.note.name) ? undefined : this.u().item(m.note.name);
          return i ? [i.entry ?? { path: i.path, kind: 'folder', size: 0 }] : [];
        });
        this.by.set(new Map(said.filter((m) => !have.has(m.note.name)).map((m) => [m.note.name, m.where])));
        this.names.set([...more, ...found.filter((e) => e.path)]);
        this.u().status.set(`${plural(this.names().length, 'name')} found`);
      } else {
        this.hits.set(await a.ask<readonly GrepHit[]>({ do: 'grep', text, name: where || undefined, nocase: this.nocase(), binary: this.binary(), most: 500 }, { stop: stop.signal }));
        this.u().status.set(`"${text}" in ${plural(this.files().length, 'file')}, ${plural(this.hits().length, 'line')}`);
      }
      this.asked.set(text);
      this.ms.set(Date.now() - began);
    } catch (e) {
      this.shell.fail(e);
    } finally {
      if (this.stop() === stop) this.stop.set(null);
    }
  }
  protected open(e: Entry): void {
    const i = this.u().item(e.path);
    if (i) void this.u().show(i);
  }
  protected async line(h: GrepHit): Promise<void> {
    const i = this.u().item(h.path);
    if (!i) return;
    await this.u().show(i, h.line ? 'text' : 'hex');
    const v = this.shell.now()?.inputs['v'];
    if (v instanceof Viewed && h.line) TxtModel.of(v).goto.set(h.line);
  }
  protected folder(): void {
    const e = [...this.chosen()][0];
    if (e) this.u().go(aboveOf(e.path));
  }
  protected unpack(): void {
    const some = this.chosen().size ? [...this.chosen()] : this.names();
    this.u().unpack(some.map((e) => this.u().item(e.path)).filter((i) => i !== undefined));
  }
  protected keep(): void {
    const inside = this.what() === 'inside';
    const where = this.where().trim();
    void this.u().notes()!.keep('search', 'Keep this search', { for: this.asked(), in: this.what(), options: { ...(where ? { where } : {}), ...(inside ? { nocase: this.nocase(), binary: this.binary() } : {}) } }, this.asked());
  }
  protected copy(): void {
    void copyText(this.hits().map((h) => `${h.path}:${h.line}: ${h.text}`).join('\n')).then(() => this.shell.say('Copied'));
  }
}
