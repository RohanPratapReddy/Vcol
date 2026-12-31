import { Component, computed, effect, inject, input, linkedSignal, signal, untracked } from '@angular/core';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { Pick, Tick } from '../../../packages/common/ui/parts';
import type { TableTab } from '../../database/src/app/state/workspace';
import { PageDraft, PageView } from '../../dataset/pages/page';
import type { Val } from '../../dataset/values';
import type { HomeUse } from '../home';

/** A page of a dataset beside a table of a database. Each keeps its own rights; only the chosen value goes across. */
@Component({
  selector: 'h-beside',
  imports: [Icon, PageView, Pick, Tick],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @if (page(); as v) {
      <div [style]="'flex: 1; min-height: 0; display: flex; flex-direction: column; border-left: 1px solid var(--line)'">
        <div class="line" [style]="'padding: 12px 24px 0'"><h2 [style]="'margin: 0'">{{ v.title() }}</h2><span class="mut">dataset {{ d()?.name }}</span>
          @if (pages().length > 1) {
            <v-pick class="end" name="Page" [of]="pages()" [(value)]="which" />
          }
        </div>
        <div [style]="'flex: 1; min-height: 0; overflow: auto'"><d-page [u]="u().joint.dataset" [v]="v" /></div>
        <div [style]="'flex: none; padding: 12px 24px'">
          <h2>How they belong together</h2>
          <div class="line"><v-icon name="link" /><v-pick name="Column at the left" [of]="lefts()" [(value)]="from" /><span class="mut">is</span><v-pick name="Column at the right" [of]="rights()" [(value)]="to" /></div>
          <p class="mut gap">{{ said() }}</p>
          <div class="ticks"><v-tick [(value)]="right">a choice at the left goes to the right</v-tick><v-tick [(value)]="left">a choice at the right goes to the left</v-tick></div>
        </div>
      </div>
    } @else {
      <div class="center"><p>This dataset has no page yet.</p></div>
    }
    <div class="foot"><span class="said">Each side keeps its own rights</span><button type="button" class="btn" (click)="change()">Change sides</button><button type="button" class="btn" (click)="u().joint.beside.set(null)">Only the left one</button></div>
  `,
})
export class Beside {
  private readonly shell = inject(Shell);
  readonly u = input.required<HomeUse>();
  protected readonly d = computed(() => this.u().joint.dataset.d());
  protected readonly pages = computed(() => (this.d()?.pages() ?? []).map((p) => [p.number, this.d()!.title(p)] as const));
  protected readonly which = linkedSignal(() => this.pages()[0]?.[0] ?? 0);
  protected readonly page = computed(() => {
    const d = this.d();
    const o = d?.object('page', this.which());
    // a draft of its own: what is chosen here does not change the page in its tab
    return d && o ? untracked(() => new PageDraft(this.u().joint.dataset, d, o)) : null;
  });
  private readonly tab = computed<TableTab | null>(() => this.u().joint.database.work.tab());
  protected readonly lefts = computed(() => (this.tab()?.info()?.columns ?? []).map((c) => [c.name, `${c.name} of ${this.tab()!.name}`] as const));
  protected readonly rights = computed(() => (this.d()?.tables() ?? []).flatMap((t) => t.columns.map((c) => [`${t.name}\u0000${c.name}`, `${c.name} of ${t.name}`] as const)));
  /** Proposed: columns with the same name; the person says what fits. */
  protected readonly from = linkedSignal(() => this.lefts().find((l) => this.rights().some((r) => r[0].endsWith(`\u0000${l[0]}`)))?.[0] ?? this.lefts()[0]?.[0] ?? '');
  protected readonly to = linkedSignal(() => this.rights().find((r) => r[0].endsWith(`\u0000${this.from()}`))?.[0] ?? this.rights()[0]?.[0] ?? '');
  protected readonly right = signal(true);
  protected readonly left = signal(false);
  private readonly value = computed<Val | undefined>(() => {
    const t = this.tab();
    const at = t?.chosen();
    if (!t || !at) return undefined;
    t.rows.drawn();
    const c = t.rows.columns().findIndex((x) => x.name === this.from());
    const v = c < 0 ? undefined : t.rows.cell(at.row, c);
    return typeof v === 'bigint' ? Number(v) : v instanceof Uint8Array ? undefined : (v as Val | undefined);
  });
  protected readonly said = computed(() => {
    const v = this.value();
    return this.right() && v !== undefined && v !== null ? `${String(v)} is chosen at the left, so it is marked here, too.` : 'Choose a row at the left: its part is marked at the right.';
  });
  constructor() {
    effect(() => {
      const v = this.value();
      const p = this.page();
      const [table, column] = this.to().split('\u0000');
      if (!p || !table || !column) return;
      const on = this.right() && v !== undefined && v !== null;
      // block 0 is none of the page, so every block shows the part
      untracked(() => p.marks.set(on ? [{ block: 0, column: [table, column], value: v }] : []));
    });
    effect(() => {
      const m = this.page()?.marks().find((x) => x.block > 0);
      const t = this.tab();
      if (!this.left() || !t || !m || m.value === null) return;
      untracked(() => t.rows.filter.set({ any: false, conditions: [{ column: this.from(), test: 'is', value: String(m.value) }], text: null }));
    });
    effect(() => this.u().joint.database.status.set(this.page() ? 'Database and dataset side by side' : ''));
  }
  /** The dataset comes to the front; the database is a tab as before. */
  protected change(): void {
    this.u().joint.beside.set(null);
    this.shell.choose(this.u().joint.dataset);
  }
}
