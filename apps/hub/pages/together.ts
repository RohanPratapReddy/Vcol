import { Component, WritableSignal, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import type { Side } from '../../../packages/common/frame/use';
import { chooseFiles } from '../../../packages/common/ui/files';
import { Icon } from '../../../packages/common/ui/icon';
import { Tick } from '../../../packages/common/ui/parts';
import { Link, Place, nameOf } from '../../../packages/common/wire/link';
import { messageOf } from '../../../packages/common/wire/connection';
import type { HomeUse } from '../home';
import { Known, SIGN, WORD, changedWords, same } from '../state';

/** Many files get a version with the same name, one after the other. */
@Component({
  selector: 'h-together',
  imports: [Icon, Tick],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Keep everything under one name</h1><span class="mut">for the end of a month or a year</span></div>
      <h3>Name</h3>
      <div class="line gap"><input #n class="field" [style]="'width: 420px'" aria-label="Name" autofocus [value]="name()" (input)="name.set(n.value)" (keydown.enter)="keep()" /><v-tick [(value)]="good">for good</v-tick></div>
      <table class="plain gap" [style]="'width: 100%; margin-top: 22px'">
        <thead><tr><th></th><th>File</th><th>What it is</th><th>Since the last version</th><th>Becomes</th></tr></thead>
        <tbody>
          @for (f of files(); track f.path + f.folder) {
            <tr><td><input type="checkbox" [attr.aria-label]="nameOf(f.path)" [checked]="on(f)" [disabled]="busy()" (change)="turn(f)" /></td><td><span class="line"><v-icon [name]="sign[f.what]" /><b>{{ nameOf(f.path) }}</b></span></td><td class="mut">{{ word[f.what] }}</td><td>{{ changed(f) }}</td><td [class.amb]="went().get(key(f))?.wrong" [class.mut]="!went().get(key(f))">{{ went().get(key(f))?.text ?? becomes(f) }}</td></tr>
          }
        </tbody>
      </table>
      <p class="small gap">One file after the other. If one of them cannot be kept, the others stay kept, and this page says which.</p>
    </div>
    <div class="foot"><span class="said">{{ chosen().length ? 'Only what is different is written' : 'Nothing is chosen' }}</span><button type="button" class="btn" [disabled]="busy()" (click)="more()">Choose files ..</button><button type="button" class="btn main" [disabled]="busy() || !name().trim() || !chosen().length" (click)="keep()">Keep {{ plural(chosen().length, 'file') }}</button></div>
  `,
})
export class TogetherPage {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<HomeUse>();
  readonly chosen0 = input<readonly Place[]>([], { alias: 'chosen' });
  readonly side = input.required<WritableSignal<Side | null>>();
  protected readonly plural = plural;
  protected readonly nameOf = nameOf;
  protected readonly sign = SIGN;
  protected readonly word = WORD;
  protected readonly changed = changedWords;
  protected readonly name = signal(`End of ${new Date().getFullYear()}`);
  protected readonly good = signal(true);
  readonly alone = signal(false);
  protected readonly busy = signal(false);
  private readonly off = signal<ReadonlySet<string>>(new Set());
  private readonly extra = signal<readonly Known[]>([]);
  protected readonly went = signal<ReadonlyMap<string, { readonly text: string; readonly wrong?: boolean }>>(new Map());
  protected readonly key = (f: Place): string => `${f.folder}:${f.path}`;
  protected readonly files = computed<readonly Known[]>(() => {
    const some = this.chosen0();
    const all = this.u().hub.vcol().filter((f) => f.what !== 'settings' && f.folder < 1000);
    return [...(some.length ? all.filter((f) => some.some((s) => same(s, f))) : all.filter((f) => f.versions || f.changed)), ...this.extra()];
  });
  protected readonly chosen = computed(() => this.files().filter((f) => this.on(f)));

  constructor() {
    effect(() => {
      const s = this.side();
      untracked(() => s.set({ title: 'Not at the same moment', view: TogetherSide, inputs: { p: this } }));
    });
    effect(() => this.u().status.set(this.busy() ? 'Keeping ..' : this.went().size ? `${plural([...this.went().values()].filter((x) => !x.wrong).length, 'file')} kept` : `${plural(this.chosen().length, 'file')} will be kept`));
  }
  protected on(f: Place): boolean {
    return !this.off().has(this.key(f));
  }
  protected turn(f: Place): void {
    this.off.update((s) => {
      const n = new Set(s);
      if (!n.delete(this.key(f))) n.add(this.key(f));
      return n;
    });
  }
  protected becomes(f: Known): string {
    return f.changed || !f.versions ? `${f.what === 'fs' ? 'state' : 'version'} ${f.versions + 1}` : 'only the name is added';
  }
  protected async more(): Promise<void> {
    for (const at of await chooseFiles(this.shell, { title: 'Which files?', many: true, button: 'Take them', end: '.vcol' })) {
      if (this.files().some((f) => same(f, at))) continue;
      const f = await this.shell.try(() => this.u().hub.ask<Known>({ do: 'what' }, at));
      if (f) this.extra.update((all) => [...all, f]);
    }
  }
  protected async keep(): Promise<void> {
    const name = this.name().trim();
    const files = this.chosen();
    if (!name || !files.length || this.busy()) return;
    this.busy.set(true);
    this.went.set(new Map());
    const put = (f: Place, text: string, wrong?: boolean): void => this.went.update((m) => new Map(m).set(this.key(f), { text, wrong }));
    // with nobody writing meanwhile the service holds all files until the last one is kept
    const held = this.alone() ? await this.shell.try(() => this.u().hub.ask<{ hold: number }>({ do: 'hold', files: files.map((f) => ({ folder: f.folder, path: f.path })) })) : null;
    if (this.alone() && !held) {
      this.busy.set(false);
      return;
    }
    await this.shell.try(() => this.shell.job('home', `Keep ${plural(files.length, 'file')} as "${name}"`, async (stop, on) => {
      for (const [k, f] of files.entries()) {
        if (stop.aborted) break;
        on(k, files.length);
        try {
          const r = await this.link.use<{ version: number; changed: boolean }>('versions', f, { do: 'commit', note: name, author: this.link.me()?.name ?? '' }, { stop });
          if (!r.changed) await this.link.use('versions', f, { do: 'label', name, version: r.version }, { stop });
          if (this.good()) await this.link.use('versions', f, { do: 'keep', version: r.version, on: true }, { stop });
          put(f, r.changed ? `kept, version ${r.version}` : 'the name is added');
        } catch (e) {
          put(f, messageOf(e), true);
        }
      }
    }));
    if (held) await this.shell.try(() => this.u().hub.ask({ do: 'let', hold: held.hold }));
    this.busy.set(false);
    void this.u().hub.look();
  }
}
@Component({
  selector: 'h-together-side',
  imports: [Tick],
  template: `
    <section class="part"><p class="small">Each file is kept as it is when its turn comes. If numbers in two files must fit together, nobody should change them now.</p><v-tick class="gap" [(value)]="p().alone">let nobody write meanwhile</v-tick></section>
    <section class="part"><h3>Later</h3><p class="small">Under this name you find all of them again, and can open them side by side.</p></section>
  `,
})
class TogetherSide {
  readonly p = input.required<TogetherPage>();
}
