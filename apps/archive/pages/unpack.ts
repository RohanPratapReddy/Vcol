import { Component, computed, effect, inject, input, signal } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { LendSide } from '../../../packages/common/frame/lend';
import { copyText, count, kindOf, plural, size, sum } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { chooseFile } from '../../../packages/common/ui/files';
import { Icon } from '../../../packages/common/ui/icon';
import { Choice, Meter, RowOf, Rows, Tick } from '../../../packages/common/ui/parts';
import { VcolError } from '../../../packages/common/wire/connection';
import { Place, aboveOf, nameOf, under } from '../../../packages/common/wire/link';
import type { ArchiveUse } from '../archive';
import type { Item, Note, Report } from '../model';

type Answer = 'mine' | 'replace' | 'both';

/** What goes where, how far it is, and what needs an answer afterwards. */
@Component({
  selector: 'a-unpack',
  imports: [LendSide, Rows, Choice, Tick, Meter, Icon],
  template: `
    @switch (step()) {
      @case ('ask') {
        <div class="body">
          <div class="head"><h1>Unpack</h1><span class="mut">what goes where</span></div>
          <v-rows [of]="rows()" [key]="216" />
          <h2 [style]="'margin: 28px 0 10px'">If a file is there already</h2>
          <v-choice name="If a file is there already" [of]="there" [(value)]="replace" />
          <h2 [style]="'margin: 28px 0 10px'">It will look like this</h2>
          <div class="box pad">
            @for (r of like(); track $index) {
              <div class="line" [style]="'margin: 0; min-height: 27px'" [style.padding-left.px]="22 * $index"><v-icon name="folder" /><span [class.strong]="$index === like().length - 1">{{ r }}</span></div>
            }
          </div>
          <ng-template vSide="More">
            <section class="part"><h3>Also give back</h3><p class="small">Times, and rights such as "may be started", always come back.</p><v-tick [(value)]="owners" note="Only if they were kept in this archive.">owner and group</v-tick></section>
            <section class="part"><h3>For your safety</h3><v-tick [(value)]="links">links may lead out of the folder</v-tick><v-tick [(value)]="setuid">keep the setuid bits</v-tick><p class="small">Leave both off unless you made the archive yourself.</p>
              @if (programs().length) {
                <v-tick [(value)]="without">without the {{ programs().length }} programs</v-tick>
              }
            </section>
            <section class="part"><p class="small">Names that lead out of the folder are refused always, whatever is ticked here.</p></section>
          </ng-template>
        </div>
        <div class="foot"><span class="said">Every file is checked while it is written</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!into()" (click)="go()">Unpack {{ files(number()) }}</button></div>
      }
      @case ('runs') {
        <div class="body">
          <div class="head"><h1>Unpacking {{ what() }}</h1><span class="mut">you can go on working, this runs beside it</span></div>
          <div class="line"><span class="half" [style]="'flex: 1'">{{ total() ? size(done()) + ' of ' + size(total()) : 'It begins ..' }}</span><span class="mut">{{ left() }}</span></div>
          <v-meter class="gap" [style]="'display: block'" name="Unpacked" [big]="true" [part]="done()" [all]="total() || 1" />
          <div class="note plain"><b>If you stop now</b><span>The finished files stay. The one that is being written is taken away, so no half file is left.</span></div>
        </div>
        <div class="foot"><span class="said">Into {{ where() }}</span><button type="button" class="btn" (click)="stop.abort()">Stop</button></div>
      }
      @default {
        <div class="body">
          <div class="head"><h1>{{ stopped() ? 'Stopped' : files(report()?.files ?? 0) + ' ' + ((report()?.files ?? 0) === 1 ? 'is' : 'are') + ' unpacked' }}</h1><span class="mut">{{ notes().length ? many(notes().length) + ' need an answer' : stopped() ? 'the finished files stay' : 'all of them were checked' }}</span></div>
          @if (notes().length) {
            <div class="note"><b>{{ clash().length ? files(clash().length) + ' were there already' : '' }}{{ clash().length && other().length ? ', ' : '' }}{{ other().length ? files(other().length) + ' could not be written' : '' }}.</b><span>Nothing was overwritten.</span></div>
            <table class="plain">
              <thead><tr><th>File</th><th>Why</th><th></th></tr></thead>
              <tbody>
                @for (n of notes().slice(0, 300); track n.path) {
                  <tr [style.background]="n === chosen() ? 'var(--cho)' : null" (click)="chosen.set(n)"><td>{{ n.path }}</td><td class="mut">{{ exists(n) ? 'there already, other content' : n.error }}</td><td class="mut">{{ exists(n) ? words[answer(n)] : 'stays packed' }}</td></tr>
                }
              </tbody>
            </table>
            @if (chosen() && exists(chosen()!)) {
              <h2 [style]="'margin: 28px 0 10px'">For {{ name(chosen()!.path) }}</h2>
              <v-choice name="What to do" [of]="ways()" [value]="answer(chosen()!)" (valueChange)="say($event)" />
              <v-tick class="gap" [(value)]="all">the same for all files like this</v-tick>
            }
          }
        </div>
        <div class="foot"><span class="said">In {{ where() }}</span>
          @if (notes().length) {
            <button type="button" class="btn" (click)="copy()">Copy the list</button>
          }
          <button type="button" class="btn" [class.main]="!todo()" (click)="close()">Done</button>
          @if (todo()) {
            <button type="button" class="btn main" (click)="settle()">Do it</button>
          }
        </div>
      }
    }
  `,
})
export class Unpack {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly u = input.required<ArchiveUse>();
  readonly items = input.required<readonly Item[]>();
  protected readonly step = signal<'ask' | 'runs' | 'end'>('ask');
  protected readonly into = signal<Place | null>(null);
  protected readonly flat = signal(true);
  protected readonly replace = signal(false);
  protected readonly owners = signal(false);
  protected readonly links = signal(false);
  protected readonly setuid = signal(false);
  protected readonly without = signal(true);
  protected readonly done = signal(0);
  protected readonly total = signal(0);
  protected readonly began = signal(0);
  protected readonly report = signal<Report | null>(null);
  protected readonly stopped = signal(false);
  protected readonly chosen = signal<Note | null>(null);
  protected readonly all = signal(false);
  private readonly answers = signal<ReadonlyMap<string, Answer>>(new Map());
  protected stop = new AbortController();
  protected readonly size = size;
  protected readonly name = nameOf;
  protected readonly there = [[false, 'Leave it, and tell me', 'nothing is overwritten'], [true, 'Replace it', 'only where the content is different']] as const;
  protected readonly words = { mine: 'leave mine', replace: 'replace mine', both: 'keep both' } as const;
  protected readonly files = (n: number): string => plural(n, 'file');
  protected readonly many = (n: number): string => (n === 1 ? 'one file' : count(n));

  protected readonly number = computed(() => (this.items().length ? sum(this.items().map((i) => (i.folder ? i.files : 1))) : (this.u().archive()?.total().files ?? 0)) - (this.without() ? this.programs().length : 0));
  protected readonly what = computed(() => (!this.items().length ? (this.u().archive()?.name ?? '') : this.items().length === 1 ? this.items()[0]!.name : plural(this.items().length, 'file')));
  protected readonly where = computed(() => {
    const p = this.into();
    return p ? [this.shell.folderName(p.folder), ...p.path.split('/').filter(Boolean)].join(' / ') : '';
  });
  /** In an archive of somebody else: what could be started. */
  protected readonly programs = computed(() => {
    const a = this.u().archive();
    if (!a?.boxed()) return [];
    return a.entries().filter((e) => e.kind === 'file' && kindOf(e.path) === 'program' && (!this.items().length || this.items().some((i) => e.path === i.path || e.path.startsWith(`${i.path}/`))));
  });
  protected readonly rows = computed<readonly RowOf[]>(() => [
    { icon: this.items()[0]?.folder === false ? 'doc' : 'folder', name: 'What', value: `${this.what()}, ${this.files(this.number())}, ${size(this.items().length ? sum(this.items().map((i) => i.size)) : (this.u().archive()?.total().bytes ?? 0))}` },
    { icon: 'folderin', name: 'Into the folder', value: this.where() || 'choose one ..', now: true, run: () => this.choose() },
    ...(this.items().some((i) => i.path.includes('/')) ? [{ icon: 'folder', name: 'With the folders above', value: this.flat() ? `no, only "${this.what()}"` : 'yes', run: () => this.flat.update((f) => !f) } as const] : []),
  ]);
  protected readonly like = computed(() => {
    const i = this.items()[0];
    const above = i && !this.flat() ? aboveOf(i.path).split('/').filter(Boolean) : [];
    return [this.shell.folderName(this.into()?.folder ?? 0), ...(this.into()?.path.split('/').filter(Boolean) ?? []), ...above, ...(this.items().length === 1 && i ? [i.name] : ['..'])];
  });
  protected readonly left = computed(() => {
    const ms = Date.now() - this.began();
    if (!this.done() || ms < 1000) return '';
    const s = Math.round((ms * (this.total() - this.done())) / this.done() / 1000);
    return s > 0 ? `about ${s < 90 ? plural(s, 'second') : plural(Math.round(s / 60), 'minute')} left` : '';
  });
  protected readonly notes = computed(() => this.report()?.notes ?? []);
  protected readonly exists = (n: Note): boolean => n.code === -3;
  protected readonly clash = computed(() => this.notes().filter(this.exists));
  protected readonly other = computed(() => this.notes().filter((n) => !this.exists(n)));
  protected readonly answer = (n: Note): Answer => this.answers().get(n.path) ?? 'mine';
  protected readonly todo = computed(() => this.clash().some((n) => this.answer(n) !== 'mine'));
  protected readonly ways = computed(() => [['mine', 'Leave mine', 'the archive keeps its own'], ['replace', 'Replace mine', 'the one on the disk would be gone'], ['both', 'Both', `the one from the archive becomes ${nameOf(this.otherName(this.chosen()?.path ?? ''))}`]] as const);

  constructor() {
    effect(() => {
      if (this.step() === 'ask') this.u().status.set(`${this.what()} chosen, ${this.files(this.number())}`);
      else if (this.step() === 'runs') this.u().status.set(this.total() ? `Unpacking: ${Math.floor((100 * this.done()) / this.total())} %` : 'Unpacking ..');
      else this.u().status.set(`${count(this.report()?.files ?? 0)} unpacked${this.notes().length ? `, ${count(this.notes().length)} left out` : ''}`);
    });
  }
  private otherName(path: string): string {
    return path.replace(/(\.[^./]*)?$/, (e) => `-2${e}`);
  }
  protected async choose(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'Into which folder', want: 'folder', button: 'Into this folder' });
    if (p) this.into.set(p);
  }
  private names(): readonly string[] | undefined {
    if (!this.programs().length || !this.without()) return this.items().length ? this.items().map((i) => i.path) : undefined;
    const no = new Set(this.programs().map((e) => e.path));
    return (this.u().archive()?.entries() ?? []).filter((e) => e.kind !== 'folder' && !no.has(e.path) && (!this.items().length || this.items().some((i) => e.path === i.path || e.path.startsWith(`${i.path}/`)))).map((e) => e.path);
  }
  protected async go(): Promise<void> {
    const a = this.u().archive()!;
    this.stop = new AbortController();
    this.began.set(Date.now());
    this.step.set('runs');
    try {
      const r = await this.shell.job(this.u().id, `Unpack ${this.what()}`, (s, on) => {
        s.addEventListener('abort', () => this.stop.abort());
        return a.ask<Report>({ do: 'unpack', names: this.names(), replace: this.replace(), flat: this.flat() && this.items().length > 0, links_out: this.links(), restore: this.owners(), setuid: this.setuid() }, { to: this.into()!, stop: this.stop.signal, on: (p) => (this.done.set(p.done), this.total.set(p.total), on(p.done, p.total)) });
      });
      this.report.set(r);
      this.chosen.set(r.notes[0] ?? null);
      this.step.set('end');
    } catch (e) {
      if (e instanceof VcolError && this.stop.signal.aborted) {
        this.stopped.set(true);
        this.step.set('end');
      } else {
        this.shell.fail(e);
        this.step.set('ask');
      }
    }
  }
  protected say(a: Answer): void {
    this.answers.update((m) => {
      const n = new Map(m);
      for (const x of this.all() ? this.clash() : [this.chosen()!]) n.set(x.path, a);
      return n;
    });
  }
  protected async settle(): Promise<void> {
    const a = this.u().archive()!;
    const over = this.clash().filter((n) => this.answer(n) === 'replace').map((n) => n.path);
    const both = this.clash().filter((n) => this.answer(n) === 'both');
    await this.shell.try(async () => {
      if (over.length) await a.ask<Report>({ do: 'unpack', names: over, replace: true, flat: this.flat() && this.items().length > 0 }, { to: this.into()! });
      for (const n of both) await this.u().link.use('file', a.place, { do: 'out', inside: n.path }, { to: { folder: this.into()!.folder, path: under(this.into()!.path, this.otherName(this.flat() ? this.short(n.path) : n.path)) } });
      this.report.update((r) => r && { ...r, files: r.files + over.length + both.length, notes: r.notes.filter((n) => !this.exists(n) || this.answer(n) === 'mine') });
      this.chosen.set(this.notes()[0] ?? null);
    });
  }
  /** Where a file stands when only what was chosen is unpacked. */
  private short(path: string): string {
    const i = this.items().find((x) => path === x.path || path.startsWith(`${x.path}/`));
    return i ? path.slice(aboveOf(i.path).length).replace(/^\//, '') : path;
  }
  protected copy(): void {
    void copyText(this.notes().map((n) => `${n.path}\t${n.error}`).join('\n')).then(() => this.shell.say('Copied'));
  }
  protected close(): void {
    void this.shell.close(this.thisPage);
  }
}
