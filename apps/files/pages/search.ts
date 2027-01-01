import { Component, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { count, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { iconOf } from '../../../packages/common/ui/icon-of';
import { Col, List } from '../../../packages/common/ui/list';
import { Pick } from '../../../packages/common/ui/parts';
import { TxtModel } from '../../../packages/common/view/txt';
import { Viewed } from '../../../packages/common/view/viewed';
import { aboveOf, nameOf } from '../../../packages/common/wire/link';
import type { ExplorerUse } from '../explorer';
import { outside } from '../model';

interface Hit {
  readonly path: string;
  readonly kind: 'folder' | 'file' | 'link';
  readonly line?: number;
  readonly text?: string;
}
@Component({
  selector: 'x-search',
  imports: [List, Pick],
  template: `
    <div class="view-main" [style]="'padding-top: 14px'">
      <div class="head"><h1>Search</h1><span class="mut">names and texts, only where you may look</span></div>
      <div class="line" [style]="'flex: none; margin-bottom: 20px'"><input #t class="field" [style]="'width: 380px'" autofocus aria-label="Text" [value]="text()" (input)="text.set(t.value)" (keydown.enter)="go()" /><v-pick name="Where" [of]="places()" [(value)]="where" /><button type="button" class="btn main" [disabled]="!text().trim() || !!stop()" (click)="go()">Search</button></div>
      <v-list [style]="'flex: 1'" name="Places" [height]="40" [rows]="hits()" [cols]="cols" [icon]="icon" [(chosen)]="chosen" [none]="stop() ? 'Looking ..' : asked() ? 'Nothing was found.' : ''" (opened)="open($event)" />
      <p class="small" [style]="'padding: 12px 0'">Files you may not read are not looked at, and nothing tells that they are there.</p>
    </div>
    <div class="foot"><span class="said">{{ asked() ? 'Looked through ' + plural(seen(), 'file') + (more() ? ', only the first places are shown' : '') : '' }}</span>
      @if (stop()) {
        <button type="button" class="btn" (click)="stop()!.abort()">Stop</button>
      }
      @if (asked() && u().changes() && u().notes()?.ready()) {
        <button type="button" class="btn" (click)="keep()">Keep this search ..</button>
      }
      @if (one(); as h) {
        <button type="button" class="btn" (click)="u().reveal(h.path)">Show in its folder</button><button type="button" class="btn main" (click)="open(h)">Open</button>
      }
    </div>
  `,
})
export class SearchFs {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly text = signal('');
  protected readonly where = signal('/');
  protected readonly asked = signal('');
  protected readonly hits = signal<readonly Hit[]>([]);
  protected readonly seen = signal(0);
  protected readonly more = signal(false);
  protected readonly stop = signal<AbortController | null>(null);
  protected readonly chosen = signal<ReadonlySet<Hit>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? null);
  protected readonly plural = plural;
  protected readonly places = computed(() => [['/', 'everywhere'] as const, ...[...new Set([this.u().folder(), this.where()])].filter((p) => p !== '/').map((p) => [p, outside(p)] as const)]);
  protected readonly icon = (h: Hit) => (h.kind === 'folder' ? ('folder' as const) : iconOf(h.path));
  protected readonly cols: readonly Col<Hit>[] = [
    { title: 'File', width: 260, text: (h) => nameOf(h.path) },
    { title: 'Folder', width: 220, look: 'mut', text: (h) => outside(aboveOf(h.path)).replaceAll('/', ' / ') },
    { title: 'Line', width: 70, right: true, look: 'num', text: (h) => (h.line ? count(h.line) : '') },
    { title: 'Text', text: (h) => h.text ?? 'the name fits' },
  ];
  constructor() {
    effect(() => {
      if (this.asked()) this.u().status.set(`${plural(this.hits().length, 'place')} found`);
    });
    effect(() => {
      const q = this.u().wantedSearch();
      if (!q) return;
      untracked(() => {
        this.u().wantedSearch.set(null);
        this.text.set(String(q['for'] ?? ''));
        this.where.set(typeof q['below'] === 'string' && q['below'] ? q['below'] : '/');
        void this.go();
      });
    });
  }
  protected async go(): Promise<void> {
    const text = this.text().trim();
    if (!text) return;
    const stop = new AbortController();
    this.stop.set(stop);
    this.hits.set([]);
    try {
      const r = await this.u().fs()!.ask<{ hits: readonly Hit[]; seen: number; more: boolean }>({ do: 'find', text, path: this.where(), inside: true, most: 1000 }, { stop: stop.signal });
      const said = await this.said(text, stop.signal);
      this.hits.set([...said, ...r.hits]);
      this.seen.set(r.seen);
      this.more.set(r.more);
      this.asked.set(text);
    } catch (e) {
      this.shell.fail(e);
    } finally {
      this.stop.set(null);
    }
  }
  /** Files found by what people say about them. Where they lie now is asked: they may have moved since. */
  private async said(text: string, stop: AbortSignal): Promise<readonly Hit[]> {
    const m = new Map((this.u().notes()?.matching('path', text) ?? []).map((x) => [Number(x.note.name), x.where]));
    if (!m.size) return [];
    const all = await this.u().fs()!.ask<readonly { readonly id: number; readonly path: string; readonly kind: Hit['kind'] }[]>({ do: 'walk', path: this.where(), most: 200_000 }, { stop });
    return all.flatMap((e): Hit[] => (m.has(e.id) ? [{ path: e.path, kind: e.kind, text: m.get(e.id)! }] : []));
  }
  protected keep(): void {
    void this.u().notes()!.keep('search', 'Keep this search', { for: this.asked(), ...(this.where() !== '/' ? { below: this.where() } : {}) }, this.asked());
  }
  protected async open(h: Hit): Promise<void> {
    await this.u().reveal(h.path, true);
    const v = this.shell.now()?.inputs['v'];
    if (v instanceof Viewed && h.line) TxtModel.of(v).goto.set(h.line);
  }
}
