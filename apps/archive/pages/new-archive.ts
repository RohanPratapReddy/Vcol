import { Component, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { LendSide } from '../../../packages/common/frame/lend';
import { Kind, kindOf, percent, plural, size, sum } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { chooseFile } from '../../../packages/common/ui/files';
import { Icon } from '../../../packages/common/ui/icon';
import { Meter, RowOf, Rows, Tick } from '../../../packages/common/ui/parts';
import { VcolError } from '../../../packages/common/wire/connection';
import { Place, aboveOf, nameOf, under } from '../../../packages/common/wire/link';
import type { ArchiveUse } from '../archive';
import { type Report, larger } from '../model';

/** A folder becomes one file; it appears only when all of it is proved. */
@Component({
  selector: 'a-new-archive',
  imports: [LendSide, Rows, Tick, Meter, Icon],
  template: `
    @switch (step()) {
      @case ('ask') {
        <div class="body">
          <div class="head"><h1>Pack a folder</h1><span class="mut">into one file that can be read without unpacking it</span></div>
          <v-rows [of]="rows()" [key]="136" />
          <h2 [style]="'margin: 28px 0 10px'">Smaller or faster</h2>
          <v-tick [(value)]="together" note="less: one file opens faster">files with much in common are packed together, up to 16 MB</v-tick>
          <v-tick [(value)]="lepton" note="slower to unpack">JPEG a fifth smaller</v-tick>
          <v-tick [(value)]="sha" note="to compare with other lists">a fingerprint for every file</v-tick>
          @if (kinds().length) {
            <h2 [style]="'margin: 28px 0 10px'">What is in the folder</h2>
            @for (k of kinds(); track k[0]) {
              <div class="line" [style]="'margin: 0; min-height: 30px'"><span class="half" [style]="'width: 126px'">{{ k[0] }}</span><v-meter [style]="'width: 300px'" [name]="k[0]" [part]="k[1]" [all]="bytes()" /><span class="num" [style]="'width: 90px'">{{ size(k[1]) }}</span><span class="mut">{{ k[2] }}</span></div>
            }
            <p class="small">How small it will be is known only after packing. Packing takes time, unpacking is quick.</p>
          }
          <ng-template vSide="More">
            <section class="part"><h3>Documents</h3><v-tick [(value)]="open">open office files to pack them better</v-tick><p class="small">They come back byte for byte. That is proved before the archive is there.</p></section>
            <section class="part"><h3>Keep</h3><p class="small">Times and rights are always kept.</p><v-tick [(value)]="owners">owner and group</v-tick></section>
            <section class="part"><h3>Afterwards</h3><v-tick [(value)]="test">test the whole archive</v-tick></section>
            <section class="part"><p class="small">The folder is never deleted by this. Do that yourself, after the test.</p></section>
          </ng-template>
        </div>
        <div class="foot"><span class="said">The folder itself is only read</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!folder() || !target()" (click)="go()">Pack</button></div>
      }
      @case ('runs') {
        <div class="body">
          <div class="head"><h1>Packing {{ name() }}</h1><span class="mut">the archive appears only when all of it is proved</span></div>
          @for (s of steps(); track $index) {
            <div class="step" [class.now]="s.state === 1" [class.later]="s.state === 0">
              @if (s.state === 2) {
                <v-icon class="no grn" name="tick" />
              } @else {
                <span class="no">{{ $index + 1 }}</span>
              }
              <span class="half">{{ s.name }}</span><span class="mut">{{ s.note }}</span>
            </div>
          }
          <v-meter [style]="'display: block; margin-top: 20px'" name="Packed" [big]="true" [part]="done()" [all]="total() || 1" />
          <p class="gap">{{ total() ? percent(done(), total()) : '' }}</p>
        </div>
        <div class="foot"><span class="said">If the computer stops now, the folder is untouched and no half archive is left</span><button type="button" class="btn" (click)="stop.abort()">Stop</button></div>
      }
      @default {
        <div class="center">
          <span class="ring"><v-icon name="pack" /></span>
          <h1>{{ name() }} is there</h1>
          <p>{{ files(report()!.files) }}, {{ size(report()!.bytes) }}, packed in {{ size(took()) }}{{ took() > report()!.bytes ? ': ' + larger(report()!.bytes) + '.' : ': ' + percent(took(), report()!.bytes) + ' of its size.' }}{{ report()!.notes.length ? ' ' + files(report()!.notes.length) + ' could not be read and are not in it.' : '' }}</p>
          <div class="line"><button type="button" class="btn main" (click)="show()">Open it</button><button type="button" class="btn" (click)="close()">Done</button></div>
          @if (report()!.notes.length) {
            <div class="wide">
              @for (n of report()!.notes.slice(0, 50); track n.path) {
                <div class="line"><v-icon name="warn" class="amb" /><span class="half">{{ n.path }}</span><span class="mut">{{ n.error }}</span></div>
              }
            </div>
          }
        </div>
      }
    }
  `,
})
export class NewArchive {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly u = input.required<ArchiveUse>();
  readonly from = input<Place | null>(null);
  protected readonly step = signal<'ask' | 'runs' | 'end'>('ask');
  protected readonly folder = signal<Place | null>(null);
  protected readonly target = signal<Place | null>(null);
  protected readonly found = signal<readonly { readonly path: string; readonly size: number }[]>([]);
  protected readonly together = signal(true);
  protected readonly lepton = signal(false);
  protected readonly sha = signal(false);
  protected readonly open = signal(true);
  protected readonly owners = signal(false);
  protected readonly test = signal(true);
  protected readonly done = signal(0);
  protected readonly total = signal(0);
  protected readonly phase = signal('');
  protected readonly report = signal<Report | null>(null);
  protected readonly larger = larger;
  /** The size of the finished file. */
  protected readonly took = signal(0);
  protected stop = new AbortController();
  protected readonly size = size;
  protected readonly percent = percent;
  protected readonly files = (n: number): string => plural(n, 'file');
  protected readonly bytes = computed(() => sum(this.found().map((f) => f.size)));
  protected readonly name = computed(() => nameOf(this.target()?.path ?? ''));
  private readonly told = (p: Place): string => [this.shell.folderName(p.folder), ...p.path.split('/').filter(Boolean)].join(' / ');
  protected readonly rows = computed<readonly RowOf[]>(() => [
    { icon: 'folder', name: 'Folder', value: this.folder() ? this.told(this.folder()!) : 'choose one ..', note: this.found().length ? `${this.files(this.found().length)}, ${size(this.bytes())}` : '', now: true, run: () => this.choose() },
    { icon: 'pack', name: 'Archive', value: this.target() ? this.told(this.target()!) : '', run: () => this.where() },
  ]);
  protected readonly kinds = computed(() => {
    const words: Partial<Record<Kind, readonly [string, string]>> = { picture: ['pictures', 'JPEG, stay as they are'], sound: ['film and sound', 'stay as they are'], film: ['film and sound', 'stay as they are'], table: ['tables and texts', 'get much smaller'], text: ['tables and texts', 'get much smaller'], markdown: ['tables and texts', 'get much smaller'], document: ['documents', 'opened, packed, and closed again exactly'], sheet: ['documents', 'opened, packed, and closed again exactly'], slides: ['documents', 'opened, packed, and closed again exactly'], pdf: ['documents', 'opened, packed, and closed again exactly'], packed: ['packed files', 'hardly get smaller'] };
    const by = new Map<string, readonly [string, number, string]>();
    for (const f of this.found()) {
      const [w, note] = words[kindOf(f.path)] ?? ['all else', ''];
      by.set(w, [w, (by.get(w)?.[1] ?? 0) + f.size, note]);
    }
    return [...by.values()].sort((a, b) => b[1] - a[1]);
  });
  protected readonly steps = computed(() => {
    const names = [['look', 'Look at all files'], ['twice', 'Find what is there twice'], ['pack', 'Pack'], ['prove', 'Prove: unpack all and compare byte for byte']] as const;
    const now = Math.max(0, names.findIndex((n) => n[0] === this.phase()));
    return names.map(([, name], k) => ({ name, state: k < now ? 2 : k === now ? 1 : 0, note: k === now && this.total() ? `${size(this.done())} of ${size(this.total())}` : k > now ? 'not yet' : k === 0 ? this.files(this.found().length) : '' }));
  });

  constructor() {
    effect(() => {
      const f = this.from();
      untracked(() => (f ? void this.take(f) : undefined));
    });
    effect(() => this.u().status.set(this.step() === 'ask' ? 'New archive: nothing is written yet' : this.step() === 'runs' ? `Packing: step ${this.steps().findIndex((s) => s.state === 1) + 1} of 4` : `${this.name()} is there`));
  }
  protected async choose(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'Which folder', want: 'folder', button: 'This folder' });
    if (p) await this.take(p);
  }
  private async take(p: Place): Promise<void> {
    if (!p.path) return this.shell.say('A folder below the first one has to be chosen');
    this.folder.set(p);
    this.target.set({ folder: p.folder, path: `${p.path}.vcol` });
    this.found.set([]);
    this.found.set((await this.shell.try(() => this.u().link.use<readonly { path: string; size: number }[]>('file', p, { do: 'below', most: 200_000 }))) ?? []);
  }
  protected async where(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'Where to', want: 'new', first: this.name() || 'new.vcol', end: '.vcol', button: 'Take this' });
    if (p) this.target.set({ ...p, path: p.path.endsWith('.vcol') ? p.path : under(aboveOf(p.path), `${nameOf(p.path)}.vcol`) });
  }
  protected async go(): Promise<void> {
    const to = this.target()!;
    this.stop = new AbortController();
    this.phase.set('look');
    this.step.set('runs');
    try {
      const r = await this.shell.job(this.u().id, `Pack ${this.name()}`, (s, on) => {
        s.addEventListener('abort', () => this.stop.abort());
        return this.u().link.use<Report>('archive', to, { do: 'pack', lepton: this.lepton(), sha256: this.sha(), keep_packed: !this.open(), owners: this.owners(), ...(this.together() ? {} : { group: 1 }), ...(this.test() ? { prove: true } : {}) }, { to: this.folder()!, stop: this.stop.signal, on: (p) => (this.phase.set(p.phase), this.done.set(p.done), this.total.set(p.total), on(p.done, p.total)) });
      });
      // the whole file, with the list of names and all that belongs to it
      this.took.set((await this.u().link.use<{ size: number }>('file', to, { do: 'facts' }).catch(() => null))?.size ?? r.packed);
      this.report.set(r);
      this.step.set('end');
    } catch (e) {
      if (!(e instanceof VcolError && this.stop.signal.aborted)) this.shell.fail(e);
      this.step.set('ask');
    }
  }
  protected async show(): Promise<void> {
    await this.shell.close(this.thisPage, true);
    await this.shell.try(() => this.u().openFile(this.target()!));
  }
  protected close(): void {
    void this.shell.close(this.thisPage);
  }
}
