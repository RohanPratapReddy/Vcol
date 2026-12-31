import { Component, computed, inject } from '@angular/core';
import { plural } from '../../packages/common/data';
import { Shell } from '../../packages/common/frame/shell';
import { ask } from '../../packages/common/ui/ask';
import { Icon } from '../../packages/common/ui/icon';
import type { IconName } from '../../packages/common/ui/icons';
import { chooseFile } from '../../packages/common/ui/files';
import { Link, nameOf } from '../../packages/common/wire/link';
import { PageDraft } from '../dataset/pages/page';
import { shown } from '../dataset/values';
import { Joint } from './joint';
import type { UseId } from './state';

interface Way {
  readonly icon: IconName;
  readonly word: string;
  readonly use?: UseId;
  readonly run: () => unknown;
}

/** Under the details of every page: what the other uses can do with the same file. */
@Component({
  selector: 'h-ways',
  imports: [Icon],
  template: `
    @if (ways().length) {
      <section class="part"><h3>With the other uses</h3>
        @for (w of ways(); track w.word) {
          <div class="line" [style]="'min-height: 30px'"><v-icon [name]="w.icon" /><button type="button" class="link cut" (click)="w.run()">{{ w.word }}</button></div>
        }
      </section>
    }
  `,
})
export class Ways {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  private readonly j = inject(Joint);
  /** Files that another use has, by the last one that was open there. */
  private near(use: UseId): string {
    const at = this.j.hub.went().find((w) => w.use === use && w.at)?.at;
    return at ? nameOf(at.path) : '';
  }
  protected readonly ways = computed<readonly Way[]>(() => {
    const j = this.j;
    const u = this.shell.use();
    const at = u?.place();
    if (!u || !at || u === j.home || u === j.term || u === j.settings || u === j.work) return [];
    const f = j.hub.of(at);
    const n = f?.versions ?? 0;
    const hidden = j.hub.settings().hidden;
    const list: Way[] = [];
    const versions: Way = { icon: 'clock', use: 'versions', word: n ? `${plural(n, 'version')}, compare ..` : 'Keep it as it is now ..', run: () => (n ? j.home.compare(at) : j.home.keep(at)) };
    const pack: Way = { icon: 'box', use: 'archive', word: 'Put into an archive ..', run: () => j.intoArchive([at]) };
    const files: Way = { icon: 'drive', use: 'explorer', word: this.near('explorer') ? `Give it to people in ${this.near('explorer')} ..` : 'Give it to people, with rights ..', run: () => j.intoFiles([at]) };
    if (u === j.database) {
      const t = j.database.work.tab();
      if (t) list.push({ icon: 'chart', use: 'dataset', word: 'Look at it as a dataset ..', run: () => j.database.asDataset() });
      list.push({ ...versions, word: n ? `${plural(n, 'version')} ..` : versions.word, run: () => (n ? j.withVersions(at) : j.home.keep(at)) }, { ...pack, word: t ? `Pack ${t.name} ..` : pack.word, run: () => (t ? this.packTable(t.name) : j.intoArchive([at])) });
    } else if (u === j.dataset) {
      const v = j.dataset.draft();
      const b = v instanceof PageDraft ? v.block() : null;
      const s = b?.summary ? j.dataset.d()?.object('summary', b.summary) : null;
      if (s && 'formula' in s.text) {
        const x = s.text;
        list.push({ icon: 'sigma', word: `Where ${j.dataset.d()!.title(s)} comes from ..`, run: () => j.home.origin(at, x.table, shown(j.dataset.now().get(s.number), 'number', x.look), `Page ${this.shell.now()?.title() ?? ''}`) });
      }
      list.push(versions, { icon: 'db', use: 'database', word: this.near('database') ? `Join with a table of ${this.near('database')} ..` : 'Join with a table of a database ..', run: () => this.join() }, pack, files);
    } else if (u === j.versions) {
      const own = j.own(f);
      if (own && own !== 'versions') list.push({ icon: own === 'database' ? 'db' : own === 'dataset' ? 'chart' : own === 'archive' ? 'box' : 'drive', use: own, word: `Open ${nameOf(at.path)} itself`, run: () => j.openIn(own, at) });
      list.push(pack, files);
    } else if (u === j.archive) {
      const one = j.archive.picked()[0];
      if (one && !one.folder && one.path.endsWith('.vcol')) list.push({ icon: 'open', word: `Open ${nameOf(one.path)} inside`, run: () => j.home.inside(at, one.path) });
      list.push(versions, files);
    } else if (u === j.explorer) {
      const one = j.explorer.picked()[0];
      if (one && one.path.endsWith('.vcol')) list.push({ icon: 'open', word: `Open ${nameOf(one.path)} inside`, run: () => j.home.inside(at, one.path) });
      list.push({ ...versions, word: n ? `${plural(n, 'state')}, compare ..` : versions.word }, pack);
    }
    if (u.command()) list.push({ icon: 'term', use: 'terminal', word: 'Show the command', run: () => j.show() });
    return list.filter((w) => !w.use || !hidden.includes(w.use));
  });
  private async packTable(table: string): Promise<void> {
    const at = this.shell.use()!.place()!;
    const into = await chooseFile(this.shell, { title: `Pack ${table} into which archive?`, end: '.vcol', button: 'Put it in' });
    if (into) this.j.home.pack(into, [{ at, use: 'database', what: table, from: 'database', table }]);
  }
  /** A link needs both tables in one file: the one of the database is copied in. */
  private async join(): Promise<void> {
    const j = this.j;
    const to = this.shell.use()!.place()!;
    const from = await chooseFile(this.shell, { title: 'A table of which database?', end: '.vcol', button: 'Choose' });
    if (!from) return;
    const facts = await this.shell.try(() => this.link.use<{ tables: readonly { name: string; database: string; rows: number }[] }>('pages', from, { do: 'facts' }));
    if (!facts?.tables.length) return;
    const list = facts.tables.slice(0, 8);
    const k = await ask(this.shell, `Join with ${nameOf(from.path)}`, ['Which table? It is copied into this dataset as it is now. Rows that come later are not in it.'], [...list.map((t) => [`${t.name}, ${plural(t.rows, 'row')}`] as const), ['Cancel', true]]);
    const t = list[k];
    if (!t) return;
    const r = await this.shell.try(() => this.shell.job('dataset', `Copy ${t.name} into ${nameOf(to.path)}`, (stop, on) => this.link.use<{ rows: number }>('pages', from, { do: 'copy', table: t.name, database: t.database, into: true }, { to, stop, on: (p) => on(p.done, p.total) })));
    if (!r) return;
    await j.dataset.again();
    j.dataset.newLink();
  }
}
