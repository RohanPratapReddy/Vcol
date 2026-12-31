import { Component, WritableSignal, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { count, plural, said, size, sum } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import type { Side } from '../../../packages/common/frame/use';
import { ask } from '../../../packages/common/ui/ask';
import { Icon } from '../../../packages/common/ui/icon';
import { Col, List } from '../../../packages/common/ui/list';
import { RowOf, Rows } from '../../../packages/common/ui/parts';
import { Link, Place, nameOf } from '../../../packages/common/wire/link';
import type { HomeUse } from '../home';
import { What } from '../state';

interface Line {
  readonly what: What | 'versions';
  readonly files: number;
  readonly whole: number;
  readonly open: { readonly rows?: number; readonly values?: number; readonly files?: number } | null;
  readonly dead: number;
  readonly time: number;
}
interface Damage extends Place {
  readonly what: What;
  readonly parts: readonly string[];
  readonly all: number;
  /** Another copy that has them whole. */
  readonly copy: (Place & { readonly where: string }) | null;
}
export interface Found {
  readonly time: number;
  readonly files: number;
  readonly lines: readonly Line[];
  readonly damaged: readonly Damage[];
  readonly dead: number;
}
const WORDS: Readonly<Record<string, string>> = { database: 'Databases', dataset: 'Datasets', archive: 'Archives', fs: 'File systems', versions: 'Versions', settings: 'Settings', import: 'Others', other: 'Others' };
const SIGNS = { database: 'db', dataset: 'chart', archive: 'box', fs: 'drive', versions: 'clock', settings: 'gear', import: 'doc', other: 'doc' } as const;

/** Every byte of every file is read. */
@Component({
  selector: 'h-checks',
  imports: [List, Rows],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Checks</h1><span class="mut">every file, every byte</span></div>
      @if (found(); as f) {
        @if (f.damaged.length) {
          <div class="note"><b>{{ f.damaged.length }} of {{ plural(f.files, 'file') }} {{ f.damaged.length === 1 ? 'is' : 'are' }} damaged.</b><span>{{ words(f) }}</span></div>
        } @else {
          <div class="note plain"><b>All {{ plural(f.files, 'file') }} are whole.</b><span>Checked {{ said(f.time) }}</span></div>
        }
        <v-list class="gap" name="Checks" [whole]="true" [height]="42" [cols]="cols" [rows]="f.lines" [icon]="icon" [iconLook]="look" [picks]="false" />
        @if (help().length) {
          <section class="block gap"><h2>What helps</h2><v-rows [of]="help()" [key]="280" /></section>
        }
      } @else {
        <div class="wait">{{ busy() ? 'Reading every byte. You can go on working meanwhile.' : 'Nothing was checked yet.' }}</div>
      }
    </div>
    <div class="foot"><span class="said">Checking only reads</span><button type="button" class="btn main" [disabled]="busy()" (click)="check()">{{ found() ? 'Check again' : 'Check all' }}</button></div>
  `,
})
export class ChecksPage {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<HomeUse>();
  readonly side = input.required<WritableSignal<Side | null>>();
  protected readonly plural = plural;
  protected readonly said = said;
  protected readonly found = signal<Found | null>(null);
  protected readonly busy = signal(false);
  protected readonly icon = (l: Line) => SIGNS[l.what];
  protected readonly look = (l: Line): string => (l.whole < l.files ? 'amb' : '');
  protected readonly cols: readonly Col<Line>[] = [
    { title: 'Use', text: (l) => WORDS[l.what] ?? l.what },
    { title: 'Files', text: (l) => count(l.files), width: 90, right: true, look: 'num mono' },
    { title: 'Whole', text: (l) => count(l.whole), width: 90, right: true, look: 'num mono' },
    { title: 'Not kept', text: (l) => (l.open ? (l.open.files ? plural(l.open.files, 'file') : plural((l.open.rows ?? 0) + (l.open.values ?? 0), 'change')) : l.what === 'versions' || l.what === 'other' ? '' : '0'), width: 120, right: true, look: 'num mono' },
    { title: 'To give back', text: (l) => (l.what === 'other' ? '' : size(l.dead)), width: 120, right: true, look: 'num mono' },
    { title: 'Last checked', text: (l) => said(l.time), width: 140, look: 'mut' },
  ];
  protected readonly help = computed<readonly RowOf[]>(() => {
    const f = this.found();
    if (!f) return [];
    return [
      ...f.damaged.filter((d) => d.copy).map((d) => ({ icon: 'copy' as const, name: `Take ${d.parts.length === 1 ? 'it' : `the ${d.parts.length} parts`} from a copy`, value: `${d.copy!.where} has a whole ${nameOf(d.path)}`, go: true, run: () => this.mend(d) })),
      ...(f.dead ? [{ icon: 'care' as const, name: 'Give room back', value: `${size(f.dead)} in ${plural(f.lines.filter((l) => l.dead).length, 'use')}`, go: true, run: () => this.tidy() }] : []),
    ];
  });
  constructor() {
    effect(() => {
      const d = this.found()?.damaged[0];
      const s = this.side();
      untracked(() => s.set(d ? { title: nameOf(d.path), view: DamageSide, inputs: { u: this.u(), d } } : null));
    });
    effect(() => {
      const u = this.u();
      untracked(() => void this.shell.try(() => u.hub.ask<Found | null>({ do: 'checked', all: true })).then((f) => f && !this.found() && this.found.set(f)));
    });
    effect(() => {
      const f = this.found();
      this.u().status.set(this.busy() ? 'Checking ..' : !f ? '' : f.damaged.length ? `${f.damaged.length} of ${plural(f.files, 'file')} damaged` : 'Everything is whole');
    });
  }
  protected words(f: Found): string {
    return f.damaged.map((d) => `${nameOf(d.path)}: ${d.parts.length === 1 ? '1 part' : plural(d.parts.length, 'part')} cannot be read.${d.all > d.parts.length ? ` The other ${count(d.all - d.parts.length)} in it are whole.` : ''}`).join('\n');
  }
  protected async check(): Promise<void> {
    this.busy.set(true);
    const f = await this.shell.try(() => this.shell.job('home', 'Check all files', (stop, on) => this.link.use<Found>('places', { folder: 0, path: '' }, { do: 'check' }, { stop, on: (p) => on(p.done, p.total) })));
    this.busy.set(false);
    if (f) this.found.set(f);
  }
  private async mend(d: Damage): Promise<void> {
    if ((await ask(this.shell, `Mend ${nameOf(d.path)}?`, [`${plural(d.parts.length, 'part')} of it ${d.parts.length === 1 ? 'is' : 'are'} taken from ${d.copy!.where}. Nothing else is changed.`], [['Mend it', true], ['Cancel']])) !== 0) return;
    const r = await this.shell.try(() => this.shell.job('home', `Mend ${nameOf(d.path)}`, (stop) => this.link.use<{ taken: number; missing: readonly string[] }>('file', d, { do: 'mend', names: d.parts }, { to: d.copy!, stop })));
    if (!r) return;
    this.shell.say(r.missing.length ? `${plural(r.missing.length, 'part')} could not be found whole` : `${nameOf(d.path)} is mended`);
    void this.check();
  }
  private async tidy(): Promise<void> {
    const f = this.found()!;
    if ((await ask(this.shell, 'Give room back?', [`About ${size(sum(f.lines.map((l) => l.dead)))} that nothing uses any more. No version and no file is lost. A file that somebody uses is left out.`], [['Give it back', true], ['Cancel']])) !== 0) return;
    const r = await this.shell.try(() => this.shell.job('home', 'Give room back', (stop, on) => this.link.use<{ bytes: number }>('places', { folder: 0, path: '' }, { do: 'tidy' }, { stop, on: (p) => on(p.done, p.total) })));
    if (!r) return;
    this.shell.say(`${size(r.bytes)} are free again`);
    void this.check();
  }
}
@Component({
  selector: 'h-damage-side',
  imports: [Icon],
  template: `
    @let x = d();
    <section class="part"><h3>Damaged</h3>
      @for (p of x.parts.slice(0, 20); track p) {
        <div class="line"><v-icon name="warn" class="amb" /><span class="cut" [title]="p">{{ p }}</span></div>
      }
    </section>
    <section class="part"><h3>Until it is mended</h3><p class="small">Do not write into this file. All that is whole can still be read{{ x.what === 'archive' ? ' and unpacked' : '' }}.</p></section>
    <section class="part"><button type="button" class="link" (click)="u().joint.open(x)">Open it</button></section>
  `,
})
class DamageSide {
  readonly u = input.required<HomeUse>();
  readonly d = input.required<Damage>();
}
