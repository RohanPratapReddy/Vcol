import { Component, computed, inject, input } from '@angular/core';
import { copyText, count, percent, plural, said, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { NoteLost } from '../../../packages/common/notes/part';
import { ask } from '../../../packages/common/ui/ask';
import { chooseFile } from '../../../packages/common/ui/files';
import { Icon } from '../../../packages/common/ui/icon';
import { Meter, RowOf, Rows } from '../../../packages/common/ui/parts';
import { aboveOf, nameOf } from '../../../packages/common/wire/link';
import type { ArchiveUse } from '../archive';
import type { Item } from '../model';

/** What takes the room, what helps, and what is broken. */
@Component({
  selector: 'a-care',
  imports: [Rows, Meter, Icon, NoteLost],
  template: `
    @if (u().archive(); as a) {
      @if (bad().length) {
        <div class="body">
          <div class="head"><h1>{{ bad().length }} of {{ count(a.total().files) }} files {{ bad().length === 1 ? 'is' : 'are' }} damaged</h1><span class="mut">the others are whole</span></div>
          <div class="note"><b>The file on the disk was changed or broke.</b><span>This is not repaired by itself. Do not write into this archive now.</span></div>
          <table class="plain">
            <thead><tr><th>File</th><th>Folder</th><th>State</th></tr></thead>
            <tbody>
              @for (n of bad().slice(0, 500); track n.path) {
                <tr><td><v-icon name="warn" class="amb" /> {{ name(n.path) }}</td><td class="mut">{{ above(n.path) }}</td><td>{{ n.error }}</td></tr>
              }
            </tbody>
          </table>
          <h2 [style]="'margin: 28px 0 10px'">What helps</h2>
          <v-rows [of]="helps()" [key]="280" />
          <p class="small gap">Damage like this often comes from an old disk or a transfer that stopped. Look at the disk, too.</p>
        </div>
        <div class="foot"><span class="said">Tested {{ said(a.tested()!.at) }}</span><button type="button" class="btn" (click)="copy()">Copy the list</button><button type="button" class="btn" (click)="u().test()">Test again</button></div>
      } @else {
        <div class="body">
          <div class="head"><h1>Room and care</h1><span class="mut">what takes the room, and what helps</span></div>
          <h2 [style]="'margin-bottom: 8px'">By kind</h2>
          <table class="plain">
            <thead><tr><th>Kind</th><th [style]="'text-align: right'">Unpacked</th><th [style]="'width: 40%'"></th><th [style]="'text-align: right'">Of all</th></tr></thead>
            <tbody>
              @for (k of a.kinds(); track k[0]) {
                <tr><td>{{ k[0] }}</td><td class="num" [style]="'text-align: right'">{{ size(k[1]) }}</td><td><v-meter [name]="k[0]" [part]="k[1]" [all]="a.total().bytes" /></td><td class="mut" [style]="'text-align: right'">{{ percent(k[1], a.total().bytes) }}</td></tr>
              }
              <tr><td>all</td><td class="num" [style]="'text-align: right'">{{ size(a.total().bytes) }}</td><td class="mut">packed in {{ size(a.info()!.size) }}, {{ percent(a.info()!.size, a.total().bytes) }}</td><td></td></tr>
            </tbody>
          </table>
          <h2 [style]="'margin: 28px 0 10px'">What can be done</h2>
          <v-rows [of]="does()" [key]="156" />
          <p class="small gap">Pack anew writes a second file first and takes its place only after the test. No other program may have the archive open.</p>
          <v-note-lost [notes]="u().notes()" [may]="u().changes()" [give]="give" />
        </div>
      }
    }
  `,
})
export class Care {
  private readonly shell = inject(Shell);
  readonly u = input.required<ArchiveUse>();
  protected readonly give = (typed: string) => {
    const i = this.u().item(typed.replace(/^\/+|\/+$/g, ''));
    return Promise.resolve(i ? { name: i.path, more: {} } : null);
  };
  protected readonly count = count;
  protected readonly size = size;
  protected readonly percent = percent;
  protected readonly said = said;
  protected readonly name = nameOf;
  protected readonly above = (p: string): string => aboveOf(p).replaceAll('/', ' / ');
  protected readonly bad = computed(() => this.u().archive()?.tested()?.report.notes ?? []);
  protected readonly does = computed<readonly RowOf[]>(() => {
    const a = this.u().archive();
    const w = !!a && !a.boxed();
    return [
      { icon: 'check', name: 'Test', value: 'reads everything and checks every file', go: true, run: () => this.u().test() },
      { icon: 'care', name: 'Clean', value: 'takes out what nobody needs any more', note: size(a?.info()?.dead ?? 0), go: true, run: w ? () => this.clean() : null },
      { icon: 'pack', name: 'Pack anew', value: 'as small as a fresh archive', go: true, run: w ? () => this.anew() : null },
    ];
  });
  protected readonly helps = computed<readonly RowOf[]>(() => [
    { icon: 'copy', name: 'Take them from a copy', value: `choose another ${this.u().archive()?.name}`, go: true, run: () => this.mend() },
    { icon: 'unpack', name: 'Unpack all that is whole', value: plural((this.u().archive()?.total().files ?? 0) - this.bad().length, 'file'), go: true, run: () => this.u().unpack(this.whole()) },
  ]);
  private whole(): readonly Item[] {
    const no = new Set(this.bad().map((n) => n.path));
    return (this.u().archive()?.entries() ?? []).filter((e) => e.kind !== 'folder' && !no.has(e.path)).map((e) => this.u().item(e.path)).filter((i) => i !== undefined);
  }
  private async clean(): Promise<void> {
    const a = this.u().archive()!;
    const before = a.info()?.size ?? 0;
    if (!(await this.shell.try(() => this.shell.job('archive', `Clean ${a.name}`, (stop) => a.ask({ do: 'clean' }, { stop }))))) return;
    await this.u().again();
    const gone = before - (a.info()?.size ?? 0);
    this.shell.say(gone > 0 ? `${size(gone)} left the file` : 'There was nothing to take out');
  }
  private async anew(): Promise<void> {
    const a = this.u().archive()!;
    if ((await ask(this.shell, `Pack ${a.name} anew?`, ['A second file is written first and takes its place only after the test.', 'So for a while both need room on the disk.'], [['Cancel'], ['Pack anew', true]])) !== 1) return;
    const before = a.info()!.size;
    if (!(await this.shell.try(() => this.shell.job('archive', `Pack ${a.name} anew`, (stop, on) => a.ask({ do: 'repack' }, { stop, on: (p) => on(p.done, p.total) }).then(() => true))))) return; // the answer itself is empty
    await this.u().again();
    this.shell.say(before > a.info()!.size ? `${size(before)} before, ${size(a.info()!.size)} now` : 'It was as small as it can be');
  }
  /** Damaged files come out of a second copy, but only when that one is whole. */
  private async mend(): Promise<void> {
    const a = this.u().archive()!;
    const p = await chooseFile(this.shell, { title: 'The other copy', end: '.vcol', button: 'Take this' });
    if (!p) return;
    const r = await this.shell.try(() => this.shell.job('archive', `Mend ${a.name}`, (stop) => this.u().link.use<{ taken: number; missing: readonly string[] }>('file', a.place, { do: 'mend', names: this.bad().map((n) => n.path) }, { to: p, stop })));
    if (!r) return;
    this.shell.say(`${plural(r.taken, 'file')} taken from the copy${r.missing.length ? `, ${r.missing.length} are not whole there either` : ''}`);
    await this.u().again();
    await this.u().test();
  }
  protected copy(): void {
    void copyText(this.bad().map((n) => `${n.path}\t${n.error}`).join('\n')).then(() => this.shell.say('Copied'));
  }
}
