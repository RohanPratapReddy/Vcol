import { Component, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { LendSide } from '../../../packages/common/frame/lend';
import { moment, plural, size } from '../../../packages/common/data';
import { Drops } from '../../../packages/common/drop/drops';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { iconOf } from '../../../packages/common/ui/icon-of';
import { Kv } from '../../../packages/common/ui/parts';
import { CODE, VcolError } from '../../../packages/common/wire/connection';
import { Place, aboveOf, nameOf, under } from '../../../packages/common/wire/link';
import type { ArchiveUse } from '../archive';
import type { Entry } from '../model';

interface Row {
  readonly from: Place;
  readonly name: string;
  readonly size: number;
  readonly mtime: number;
  readonly was: Entry | null;
  readonly does: 'new' | 'replaces' | 'same';
}
/** Files from the disk, beside what the archive has under their names. */
@Component({
  selector: 'a-put-in',
  imports: [LendSide, Icon, Kv],
  template: `
    <div class="body">
      <div class="head"><h1>Put files into {{ into() || u().archive()!.name }}</h1></div>
      <table class="plain">
        <thead><tr><th>File</th><th [style]="'text-align: right'">New</th><th [style]="'text-align: right'">In the archive</th><th>What happens</th></tr></thead>
        <tbody>
          @for (r of rows(); track r.name) {
            <tr [style.background]="r === row() ? 'var(--cho)' : null" (click)="at.set($index)"><td><v-icon [name]="icon(r.name)" /> {{ r.name }}</td><td class="num" [style]="'text-align: right'">{{ size(r.size) }}</td><td class="mut" [style]="'text-align: right'">{{ r.was ? size(r.was.size) : '' }}</td><td>{{ r.does === 'same' ? 'the same, left out' : r.does }}</td></tr>
          }
        </tbody>
      </table>
      @if (gone().length) {
        <div class="note"><b>The old {{ gone().length === 1 ? gone()[0]!.name : plural(gone().length, 'file') }} {{ gone().length === 1 ? 'is' : 'are' }} gone afterwards.</b><span>Keep this packing first if you may need the old one. Then you can still get it from there.</span></div>
        <button type="button" class="btn" (click)="keep()">Keep this packing first</button>
      }
      @if (row(); as r) {
        <ng-template [vSide]="r.name">
          @if (r.was; as w) {
            <section class="part"><h3>In the archive</h3><v-kv [of]="[['Size', size(w.size)], ['Changed', moment(w.mtime_ms ?? 0)]]" /></section>
          }
          <section class="part"><h3>The new one</h3><v-kv [of]="[['Size', size(r.size)], ['Changed', moment(r.mtime)]]" /></section>
          <section class="part"><h3>Where to</h3><input #f class="field" aria-label="Where to" [value]="into()" (change)="into.set(f.value.trim())" /><h3>Under the name</h3><input #n class="field" aria-label="Under the name" [value]="r.name" (change)="rename(r, n.value)" /></section>
        </ng-template>
      }
    </div>
    <div class="foot"><span class="said">Nothing is changed before you press the button</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!todo().length || busy()" (click)="put()">Put {{ plural(todo().length, 'file') }} in</button></div>
  `,
})
export class PutIn {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly u = input.required<ArchiveUse>();
  readonly files = input.required<readonly Place[]>();
  readonly folder = input('');
  readonly as = input('');
  protected readonly into = signal('');
  protected readonly at = signal(0);
  protected readonly busy = signal(false);
  private readonly names = signal<ReadonlyMap<string, string>>(new Map());
  private readonly disk = signal<ReadonlyMap<string, { readonly size: number; readonly mtime: number }>>(new Map());
  private readonly equal = signal<ReadonlySet<string>>(new Set());
  protected readonly size = size;
  protected readonly plural = plural;
  protected readonly moment = moment;
  protected readonly icon = iconOf;
  protected readonly rows = computed<readonly Row[]>(() => {
    const there = new Map(this.u().archive()?.entries().map((e) => [e.path, e]) ?? []);
    return this.files().map((from) => {
      const key = `${from.folder}:${from.path}`;
      const name = this.names().get(key) ?? (this.as() || nameOf(from.path));
      const d = this.disk().get(key);
      const was = there.get(under(this.into(), name)) ?? null;
      return { from, name, size: d?.size ?? 0, mtime: d?.mtime ?? 0, was, does: !was ? 'new' : this.equal().has(`${key}>${was.path}`) ? 'same' : 'replaces' };
    });
  });
  protected readonly row = computed(() => this.rows()[this.at()] ?? null);
  protected readonly todo = computed(() => this.rows().filter((r) => r.does !== 'same'));
  protected readonly gone = computed(() => this.rows().filter((r) => r.does === 'replaces'));
  constructor() {
    effect(() => {
      const f = this.folder();
      untracked(() => this.into.set(f));
    });
    effect(() => {
      const files = this.files();
      untracked(() => void this.look(files));
    });
    // the same bytes are not put in again
    effect(() => {
      for (const r of this.rows()) {
        const key = `${r.from.folder}:${r.from.path}>${r.was?.path}`;
        if (!r.was || r.was.size !== r.size || r.was.kind !== 'file' || this.asked.has(key)) continue;
        this.asked.add(key);
        const a = this.u().archive()!;
        void a.link.use<boolean>('file', a.place, { do: 'same', inside: r.was.path }, { to: r.from }).then((same) => same && this.equal.update((s) => new Set([...s, key])), () => undefined);
      }
    });
    effect(() => this.u().status.set(`${plural(this.todo().length, 'file')} to be put into ${this.into() || this.u().archive()?.name}`));
  }
  private readonly drops = inject(Drops);
  private readonly asked = new Set<string>();
  private async look(files: readonly Place[]): Promise<void> {
    const m = new Map<string, { size: number; mtime: number }>();
    // copies of files of this computer lie in no folder that can be listed
    const here = files.filter((f) => this.drops.of(f));
    for (const f of here) {
      const d = await this.shell.try(() => this.u().link.use<{ size: number; mtime: number }>('file', f, { do: 'facts' }));
      if (d) m.set(`${f.folder}:${f.path}`, d);
    }
    for (const at of new Set(files.filter((f) => !here.includes(f)).map((f) => `${f.folder}:${aboveOf(f.path)}`))) {
      const folder = Number(at.slice(0, at.indexOf(':')));
      for (const e of (await this.shell.try(() => this.u().link.list(folder, at.slice(at.indexOf(':') + 1), 'every'))) ?? []) m.set(`${folder}:${e.path}`, { size: e.size, mtime: e.mtime });
    }
    this.disk.set(m);
  }
  protected rename(r: Row, name: string): void {
    if (name.trim() && !name.includes('/')) this.names.update((m) => new Map(m).set(`${r.from.folder}:${r.from.path}`, name.trim()));
  }
  protected async keep(): Promise<void> {
    await this.u().older()?.keepNow();
  }
  protected async put(): Promise<void> {
    const a = this.u().archive()!;
    this.busy.set(true);
    try {
      for (const r of this.todo()) await a.ask({ do: 'put', name: under(this.into(), r.name), only_if: r.was?.content ?? 0 }, { to: r.from });
      this.shell.say(`${plural(this.todo().length, 'file')} ${this.todo().length === 1 ? 'is' : 'are'} in ${a.name}`);
      const p = this.thisPage;
      await this.u().again();
      if (p) await this.shell.close(p);
    } catch (e) {
      if (e instanceof VcolError && e.code === CODE.CONFLICT) {
        this.shell.say('Somebody changed the archive in the meantime. The list is new now: look at it again');
        await this.u().again();
      } else this.shell.fail(e);
    } finally {
      this.busy.set(false);
    }
  }
  protected close(): void {
    void this.shell.close(this.thisPage);
  }
}
