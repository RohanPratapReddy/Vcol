import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { Page } from '../../../../packages/common/frame/use';
import { moment, plural, size, sum } from '../../../../packages/common/data';
import { Shell } from '../../../../packages/common/frame/shell';
import { askText } from '../../../../packages/common/ui/ask';
import { chooseFile } from '../../../../packages/common/ui/files';
import { iconOf } from '../../../../packages/common/ui/icon-of';
import { Col, List } from '../../../../packages/common/ui/list';
import { RowOf, Rows, Tick } from '../../../../packages/common/ui/parts';
import { Win } from '../../../../packages/common/ui/win';
import type { GitUse } from '../git';

/** Which folder of the file system. */
@Component({
  selector: 'g-begin',
  imports: [List, Rows],
  template: `
    <div class="body">
      @if (u().program()?.on) {
        <div class="head"><h1>Code in {{ u().holds }}</h1><span class="mut">folders with a history</span></div>
        <v-list [whole]="true" name="Folders with a history" [height]="44" [rows]="u().codes()" [cols]="cols" [icon]="icon" [(chosen)]="chosen" none="No folder has a history yet." (opened)="u().openCode($event.path)" />
        <h2 [style]="'margin: 32px 0 12px'">Begin with other code</h2>
        <v-rows [of]="ways()" [key]="300" />
        <p class="small gap">All of it lies in {{ u().holds }}: whoever may open the folder there can work on the code, on this computer or through your server.</p>
      } @else {
        <div class="head"><h1>Code with Git</h1><span class="mut">for source code that lies in a file system .vcol</span></div>
        <p class="mut">Nothing is started yet.</p>
        <button type="button" class="btn gap" (click)="off()">Use the Git of this computer ..</button>
      }
    </div>
    @if (one(); as x) {
      <div class="foot"><span class="said">{{ x.path }} is chosen</span><button type="button" class="btn main" (click)="u().openCode(x.path)">Open</button></div>
    }
  `,
})
export class Begin {
  private readonly shell = inject(Shell);
  readonly u = input.required<GitUse>();
  protected readonly chosen = signal<ReadonlySet<ReturnType<GitUse['codes']>[number]>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? null);
  protected readonly icon = () => 'code' as const;
  protected readonly cols: readonly Col<ReturnType<GitUse['codes']>[number]>[] = [
    { title: 'Folder', text: (x) => x.path },
    { title: 'Main branch', width: 130, text: (x) => x.main },
    { title: 'Last commit', grow: 2, text: (x) => (x.last ? `${x.last.title}, ${x.last.name}` : '') },
    { title: 'When', width: 150, look: 'mut', text: (x) => moment(x.last?.ms ?? 0) },
    { title: 'Open proposals', width: 130, right: true, look: 'num', text: (x) => String(x.open) },
  ];
  protected readonly ways = computed<readonly RowOf[]>(() => [
    { icon: 'folder', name: 'A folder that lies here', value: 'it gets a history, its files become the first commit', go: true, run: () => this.folder() },
    { icon: 'folderin', name: 'A repository of this computer', value: 'with all its branches, tags and commits', go: true, run: () => this.take('folder') },
    { icon: 'pack', name: 'A bundle', value: 'one file that git bundle or "Give out" has made', go: true, run: () => this.take('file') },
  ]);
  protected off(): void {
    void this.shell.window(GitOff, { u: this.u() });
  }
  private async folder(): Promise<void> {
    const f = await askText(this.shell, { title: 'A folder that lies here', word: 'Folder', value: '/', note: `Such as /code/till, in ${this.u().holds}. Folders without a history also stand at the left.`, button: 'Next' });
    if (!f) return;
    const at = `/${f.replace(/^\/+|\/+$/g, '')}`;
    if (at !== '/' && !this.u().folders().includes(at)) return this.shell.say(`There is no folder ${at}`);
    this.u().newHistory(at);
  }
  private async take(want: 'file' | 'folder'): Promise<void> {
    const from = await chooseFile(this.shell, { title: want === 'file' ? 'A bundle' : 'A repository', want, button: 'Take this' });
    if (from) await takeIn(this.u(), this.shell, from);
  }
}
/** All branches and tags of a repository, into an empty folder. */
export async function takeIn(u: GitUse, shell: Shell, from: { readonly folder: number; readonly path: string }, into?: string): Promise<boolean> {
  const to = into ?? (await askText(shell, { title: 'Into which folder?', word: 'Folder', value: `/code/${from.path.split('/').pop()!.replace(/\.(bundle|git)$/, '')}`, note: `A folder of ${u.holds} that is empty or not there yet. Hooks and settings are not taken along.`, button: 'Take in' }));
  if (!to) return false;
  const folder = `/${to.replace(/^\/+|\/+$/g, '')}`;
  if ((await shell.try(() => shell.job('git', `Take in ${from.path.split('/').pop()}`, (stop) => u.link.git(u.place()!, { folder, do: 'take', by: { name: u.user() } }, { to: from, stop }).then(() => true)))) === undefined) return false;
  await u.lookCodes();
  await u.openCode(folder);
  return true;
}

@Component({
  selector: 'g-off',
  imports: [Win, Tick],
  template: `
    <v-win title="Use the Git of this computer?" [width]="740" (closed)="shell.shut()">
      <p [style]="'line-height: 21px'">Vcol comes without Git and does not fetch it. If you have installed it, Vcol can use it to keep the history of source code. It is run as a program of its own, only when you do something in this window.</p>
      <h3 [style]="'margin: 20px 0 8px'">Found here</h3>
      <div class="box pale pad line"><span class="mono" [style]="'flex: 1'">{{ !u().program()?.found ? 'none was found' : u().program()!.found === true ? 'git, on this computer' : u().program()!.found }}</span><b>{{ u().program()?.version ? 'Git ' + u().program()!.version : '' }}</b></div>
      <p class="small gap">Another place is given with the command <code>vcol external link git PATH</code>, never from a page.</p>
      <h3 [style]="'margin: 20px 0 6px'">What it will not do</h3>
      <p class="mut">It does not go to the network. Programs and settings that lie in the code, as hooks, are not used.</p>
      <div [style]="'margin-top: 20px; padding-top: 18px; border-top: 1px solid var(--line)'"><v-tick [(value)]="yes" note="Its licence is between you and its makers. This can be switched off again under Settings, Programs of others."><b>I have installed Git myself, and Vcol may start it</b></v-tick></div>
      <ng-container foot><button type="button" class="btn" (click)="shell.shut()">Not now</button><button type="button" class="btn main" [disabled]="!yes() || !u().program()?.found" (click)="on()">Switch on</button></ng-container>
    </v-win>
  `,
})
export class GitOff {
  protected readonly shell = inject(Shell);
  readonly u = input.required<GitUse>();
  protected readonly yes = signal(false);
  protected async on(): Promise<void> {
    if ((await this.shell.try(() => this.u().link.outside('git', 'on').then(() => true))) === undefined) return;
    this.shell.shut(true);
    await this.u().lookProgram();
    await this.u().lookCodes();
  }
}

interface Goes {
  readonly path: string;
  readonly size: number;
  readonly n: number;
}
/** A folder gets a history. */
@Component({
  selector: 'g-new-history',
  imports: [Rows, List],
  template: `
    <div class="body">
      <div class="head"><h1>New history</h1><span class="mut">for {{ folder() }}</span></div>
      <v-rows [of]="rows()" [key]="130" />
      <h3 [style]="'margin: 24px 0 8px'">What the first commit is called</h3>
      <input #t class="field" [style]="'width: 100%'" aria-label="Text" [value]="text()" (input)="text.set(t.value)" />
      <h2 [style]="'margin: 24px 0 10px'">Goes in <span class="mut">{{ plural(number(), 'file') }}</span></h2>
      <v-list [whole]="true" name="Files" [height]="36" [rows]="goes()" [cols]="cols" [icon]="icon" [picks]="false" [none]="all.isLoading() ? 'Looking ..' : 'The folder is empty.'" />
      @if (ignores()) {
        <p class="small gap">What .gitignore names stays out.</p>
      }
    </div>
    <div class="foot"><span class="said">Your files stay where they are</span><button type="button" class="btn" (click)="shut()">Cancel</button><button type="button" class="btn main" [disabled]="busy() || !text().trim()" (click)="go()">Make it</button></div>
  `,
})
export class NewHistory {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly u = input.required<GitUse>();
  readonly folder = input.required<string>();
  protected readonly plural = plural;
  protected readonly main = signal('main');
  protected readonly text = signal('First commit');
  protected readonly busy = signal(false);
  protected readonly rows = computed<readonly RowOf[]>(() => [
    { icon: 'folder', name: 'Folder', value: this.folder() },
    { icon: 'branch', name: 'Main branch', value: this.main(), run: () => this.name() },
    { icon: 'person', name: 'By', value: this.u().user(), note: 'taken from who is signed in' },
  ]);
  protected readonly all = resource({ params: () => this.folder(), loader: ({ params: path }) => this.u().link.use<readonly { path: string; kind: string; size: number }[]>('fs', this.u().place()!, { do: 'walk', path, most: 100_000 }) });
  private readonly inner = computed(() => (this.all.hasValue() ? this.all.value() : []).filter((e) => e.kind === 'file').map((e) => ({ path: e.path.slice(this.folder() === '/' ? 1 : this.folder().length + 1), size: e.size })));
  protected readonly number = computed(() => this.inner().length);
  protected readonly ignores = computed(() => this.inner().some((e) => e.path.split('/').pop() === '.gitignore'));
  protected readonly goes = computed<readonly Goes[]>(() => {
    const by = new Map<string, { path: string; size: number }[]>();
    for (const e of this.inner()) {
      const top = e.path.includes('/') ? `${e.path.split('/')[0]}/` : e.path;
      by.set(top, [...(by.get(top) ?? []), e]);
    }
    return [...by].map(([path, l]) => ({ path, size: sum(l.map((e) => e.size)), n: l.length }));
  });
  protected readonly icon = (g: Goes) => (g.path.endsWith('/') ? ('folder' as const) : iconOf(g.path));
  protected readonly cols: readonly Col<Goes>[] = [{ title: 'File', text: (g) => (g.path.endsWith('/') ? `${g.path} .. ${plural(g.n, 'file')}` : g.path) }, { title: 'Size', width: 120, right: true, look: 'mut num', text: (g) => size(g.size) }];
  constructor() {
    effect(() => this.u().status.set(`Nothing is written yet, ${plural(this.number(), 'file')}`));
  }
  private async name(): Promise<void> {
    const n = await askText(this.shell, { title: 'Name of the main branch', value: this.main(), button: 'Take it' });
    if (n) this.main.set(n);
  }
  protected async go(): Promise<void> {
    this.busy.set(true);
    const u = this.u();
    const ok = await this.shell.try(() => u.link.git(u.place()!, { folder: this.folder(), do: 'make', main: this.main(), text: this.text(), by: { name: u.user() } }).then(() => true));
    this.busy.set(false);
    if (!ok) return;
    if (!keepsCopy()) await u.link.git(u.place()!, { folder: this.folder(), do: 'info', keep: false }).catch(() => undefined);
    await u.lookCodes();
    await u.openCode(this.folder());
  }
  protected shut(): void {
    void this.shell.close(this.thisPage, true);
  }
}
const keepsCopy = signal(true);
@Component({
  selector: 'g-new-history-side',
  imports: [Tick],
  template: `
    <section class="part"><h3>Where the history lies</h3><p class="small">In the folder .vgit beside the code, inside the same .vcol. Nothing is kept elsewhere.</p></section>
    <section class="part"><h3>Who can see it</h3><p class="small">Whoever may read .vgit can read all earlier states of all files of this code. Rights on single files do not hold for the past.</p></section>
    <section class="part"><h3>On this computer</h3><p class="small">Git works on a private copy that may go at any time. It is not encrypted.</p><v-tick [(value)]="keep">keep that copy, it is faster</v-tick></section>
  `,
})
export class NewHistorySide {
  protected readonly keep = keepsCopy;
}
