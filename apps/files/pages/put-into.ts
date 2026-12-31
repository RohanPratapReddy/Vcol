import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { moment, plural, size, sum } from '../../../packages/common/data';
import { Drops } from '../../../packages/common/drop/drops';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { iconOf } from '../../../packages/common/ui/icon-of';
import { Pick } from '../../../packages/common/ui/parts';
import { Place, aboveOf, nameOf } from '../../../packages/common/wire/link';
import type { ExplorerUse } from '../explorer';
import { outside } from '../model';

/** Files from the disk, beside what the folder has under their names. */
@Component({
  selector: 'x-put-into',
  imports: [Icon, Pick],
  template: `
    <div class="body">
      <div class="head"><h1>Put into {{ where() }}</h1><span class="mut">from {{ from() }}</span></div>
      <table class="plain">
        <thead><tr><th>File</th><th [style]="'text-align: right'">Size</th><th>There already</th><th>What happens</th></tr></thead>
        <tbody>
          @for (r of rows.value() ?? []; track r.name) {
            <tr><td><v-icon [name]="icon(r.name)" /> {{ r.name }}</td><td class="num" [style]="'text-align: right'">{{ size(r.size) }}</td><td class="mut">{{ r.was ? size(r.was.size) + ', ' + moment(r.was.mtime_ms) : '' }}</td><td>{{ r.does === 'new' ? 'new' : r.does === 'same' ? 'the same, left out' : r.does === 'no' ? 'a folder is called so, left out' : 'replaces it, the old state is kept' }}</td></tr>
          } @empty {
            <tr><td class="mut">Looking ..</td><td></td><td></td><td></td></tr>
          }
        </tbody>
      </table>
      <h2 [style]="'margin: 28px 0 10px'">Belongs to</h2>
      <div class="line"><span [style]="'width: 90px'">Owner</span><v-icon name="person" /><b>{{ u().fs()!.user() }}</b></div>
      <div class="line"><span [style]="'width: 90px'">Group</span><v-pick name="Group" [of]="groups()" [(value)]="group" /></div>
      <p class="small gap">Their rights are as usual in this folder.</p>
    </div>
    <div class="foot"><span class="said">{{ plural(todo().length, 'file') }}, {{ size(bytes()) }}</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!todo().length || busy()" (click)="put()">Put {{ plural(todo().length, 'file') }} in</button></div>
  `,
})
export class PutInto {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly drops = inject(Drops);
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  readonly files = input.required<readonly Place[]>();
  readonly folder = input.required<string>();
  protected readonly group = signal(0);
  protected readonly busy = signal(false);
  protected readonly size = size;
  protected readonly plural = plural;
  protected readonly moment = moment;
  protected readonly icon = iconOf;
  protected readonly where = computed(() => outside(this.folder()).replaceAll('/', ' / ') || this.u().fs()!.name);
  protected readonly from = computed(() => {
    if (this.files().some((f) => this.drops.of(f))) return 'this computer';
    const f = this.files()[0]!;
    return [this.shell.folderName(f.folder), ...aboveOf(f.path).split('/').filter(Boolean)].join(' / ');
  });
  protected readonly groups = computed(() => {
    const fs = this.u().fs()!;
    const mine = new Set(fs.groupsOf(fs.facts()!.user.id));
    return [[0, 'as usual in this folder'] as const, ...fs.people().filter((p) => p.kind === 'group' && mine.has(p.name)).map((p) => [p.id, p.name] as const)];
  });
  protected readonly rows = resource({
    params: () => ({ files: this.files(), folder: this.folder() }),
    loader: async ({ params: p }) => {
      const fs = this.u().fs()!;
      await fs.read(p.folder);
      const there = new Map((fs.folders().get(p.folder) ?? []).map((i) => [i.name, i]));
      return Promise.all(p.files.map(async (from) => {
        const name = nameOf(from.path);
        const was = there.get(name);
        const f = await fs.link.use<{ size: number }>('file', from, { do: 'facts' });
        const same = was?.kind === 'file' && was.size === f.size && (await fs.link.use<boolean>('file', fs.place, { do: 'same', inside: was.path }, { to: from }).catch(() => false));
        return { from, name, size: f.size, was, does: !was ? ('new' as const) : was.kind !== 'file' ? ('no' as const) : same ? ('same' as const) : ('replaces' as const) };
      }));
    },
  });
  protected readonly todo = computed(() => (this.rows.value() ?? []).filter((r) => r.does === 'new' || r.does === 'replaces'));
  protected readonly bytes = computed(() => sum(this.todo().map((r) => r.size)));
  constructor() {
    effect(() => this.u().status.set(`${plural(this.files().length, 'file')} into ${this.where()}`));
  }
  protected async put(): Promise<void> {
    const fs = this.u().fs()!;
    const at = this.folder() === '/' ? '' : this.folder();
    this.busy.set(true);
    const n = this.todo().length;
    const ok = await this.shell.try(() => this.shell.job('explorer', `Put ${plural(n, 'file')} into ${this.where()}`, async (stop, on) => {
      let done = 0;
      for (const r of this.todo()) {
        await fs.ask({ do: 'take', path: `${at}/${r.name}`, ...(this.group() ? { group: this.group() } : {}) }, { to: r.from, stop });
        on(++done, n);
      }
      return true;
    }));
    this.busy.set(false);
    await this.u().again();
    if (ok) this.close();
  }
  protected close(): void {
    void this.shell.close(this.thisPage);
  }
}
