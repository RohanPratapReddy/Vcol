import { Component, computed, effect, inject, input, signal } from '@angular/core';
import { count, plural, said, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { NoteLost } from '../../../packages/common/notes/part';
import { Meter, RowOf, Rows } from '../../../packages/common/ui/parts';
import type { ExplorerUse } from '../explorer';
import type { Report } from '../model';

type Work = 'check' | 'clean' | 'alike' | 'join';
/** What takes the room, and what helps. */
@Component({
  selector: 'x-care',
  imports: [Meter, Rows, NoteLost],
  template: `
    <div class="body">
      <div class="head"><h1>Care</h1><span class="mut">what takes the room, and what helps</span></div>
      @for (k of room(); track k[0]) {
        <div class="line" [style]="'min-height: 22px'"><b [style]="'width: 230px'">{{ k[0] }}</b><v-meter [style]="'flex: 0 1 400px'" [name]="k[0]" [part]="k[1]" [all]="all()" /><span class="num" [style]="'width: 100px; text-align: right'">{{ size(k[1]) }}</span></div>
      }
      <h2 [style]="'margin: 28px 0 10px'">What can be done</h2>
      <v-rows [of]="does()" [key]="170" />
      <p class="small gap">Check only reads. The other three write, and are a change like any other.</p>
      @if (u().boss()) {
        <v-note-lost [notes]="u().notes()" [may]="u().changes()" [give]="give" />
      }
      @if (bad()) {
        <div class="note"><b>Not everything is right.</b><span>{{ bad() }}</span></div>
      }
    </div>
    <div class="foot"><span class="said">{{ at() ? 'Last checked ' + said(at()) : 'Not checked since it is open' }}</span></div>
  `,
})
export class Care {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly give = async (typed: string) => {
    const path = `/${typed.replace(/^\/+|\/+$/g, '')}`;
    const fs = this.u().fs()!;
    await fs.read(path.slice(0, path.lastIndexOf('/')) || '/').catch(() => undefined);
    const i = fs.item(path);
    return i ? { name: String(i.id), more: { path } } : null;
  };
  protected readonly size = size;
  protected readonly said = said;
  protected readonly at = signal(0);
  protected readonly bad = signal('');
  private readonly notes = signal<Partial<Record<Work, string>>>({});
  protected readonly room = computed(() => {
    const f = this.u().fs()?.facts();
    return [['files as they are now', f?.bytes ?? 0], ['older states', f?.older ?? 0], ['deleted, not given back yet', f?.unused ?? 0]] as const;
  });
  protected readonly all = computed(() => this.room().reduce((a, k) => a + k[1], 0) || 1);
  protected readonly does = computed<readonly RowOf[]>(() => {
    const n = this.notes();
    const w = this.u().changes();
    return [
      { icon: 'check', name: 'Check', value: 'reads everything, compares all checksums', note: n.check, go: true, run: () => this.run('check') },
      { icon: 'care', name: 'Clean', value: 'gives the room of deleted files back', note: n.clean ?? size(this.room()[2][1]), go: true, run: w ? () => this.run('clean') : null },
      { icon: 'copy', name: 'Find alike', value: 'what is the same in similar files is kept once', note: n.alike, go: true, run: w ? () => this.run('alike') : null },
      { icon: 'box', name: 'Join', value: 'small pieces of a file become one', note: n.join, go: true, run: w ? () => this.run('join') : null },
    ];
  });
  constructor() {
    effect(() => this.u().status.set(this.bad() ? 'Not everything is right' : this.at() ? 'Checked: all is right' : 'What takes the room, and what helps'));
  }
  private async run(what: Work): Promise<void> {
    const fs = this.u().fs()!;
    const before = fs.facts()!.size;
    try {
      const r = await this.shell.job('explorer', `${{ check: 'Check', clean: 'Clean', alike: 'Find alike in', join: 'Join in' }[what]} ${fs.name}`, (stop) => fs.ask<Report>({ do: what }, { stop }));
      if (what === 'check') {
        this.at.set(Date.now());
        this.bad.set('');
      }
      await fs.load();
      const less = before - fs.facts()!.size;
      const told = what === 'check' ? `${plural(r.files, 'file')} are right` : what === 'join' ? `${count(r.joined)} joined` : what === 'alike' ? `${count(r.alike)} alike` : less > 0 ? `${size(less)} given back` : 'nothing to give back';
      this.notes.update((n) => ({ ...n, [what]: told }));
    } catch (e) {
      if (what === 'check') this.bad.set(e instanceof Error ? e.message : String(e));
      this.shell.fail(e);
    }
  }
}
@Component({
  selector: 'x-care-side',
  template: `
    @if (u().fs()?.facts(); as f) {
      <section class="part"><h3>Older states</h3><label class="line"><span [style]="'flex: 1'">Keep of each file</span><input #m class="field" [style]="'width: 100px'" type="number" min="0" max="1000" [value]="f.most" /></label><label class="line" [style]="'margin-bottom: 10px'"><span [style]="'flex: 1'">At most one in, seconds</span><input #g class="field" [style]="'width: 100px'" type="number" min="0" [value]="f.gap_ms / 1000" /></label><button type="button" class="btn" [disabled]="!u().changes()" (click)="keep(+m.value, +g.value)">Take these</button></section>
      <section class="part"><h3>Large files</h3><p class="small">Further bytes go into files beside it, so no single file gets too large.</p><label class="line" [style]="'margin-bottom: 10px'"><span [style]="'flex: 1'">Each up to, in GB</span><input #d class="field" [style]="'width: 100px'" type="number" min="0" placeholder="off" [value]="f.data_files ? f.data_files / 1e9 : ''" /></label><button type="button" class="btn" [disabled]="!u().changes()" (click)="files(+d.value)">Take this</button></section>
      <section class="part"><p class="small">{{ u().fs()!.name }} and the files .data beside it belong together. Move them together.</p></section>
    }
  `,
})
export class CareSide {
  readonly u = input.required<ExplorerUse>();
  protected keep(most: number, s: number): void {
    void this.u().does({ do: 'versions_keep', most, gap_ms: Math.round(s * 1000) }, 'It counts from the next change on');
  }
  protected files(gb: number): void {
    void this.u().does({ do: 'data_files', most: Math.round(gb * 1e9) }, gb ? 'New bytes go into files beside it' : 'No new files are made beside it');
  }
}
