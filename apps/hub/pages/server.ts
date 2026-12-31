import { Component, WritableSignal, computed, effect, inject, input, resource, signal, untracked } from '@angular/core';
import { plural, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import type { Side } from '../../../packages/common/frame/use';
import { chooseFile } from '../../../packages/common/ui/files';
import { Icon } from '../../../packages/common/ui/icon';
import { Col, List } from '../../../packages/common/ui/list';
import { Kv } from '../../../packages/common/ui/parts';
import { Link, Place, nameOf } from '../../../packages/common/wire/link';
import { SERVER } from '../../../packages/common/wire/messages';
import { rightWords, stateWords } from '../../database/src/app/state/servers';
import type { HomeUse } from '../home';
import { Known, SIGN, WORD, What } from '../state';

interface Far extends Place {
  readonly what: What;
  readonly size: number;
  readonly mtime: number;
  readonly may?: string;
  readonly here?: 'same' | 'newer' | 'older';
}
const HERE = { same: 'the same as here', newer: 'newer than here', older: 'older than here' } as const;

/** The same uses, on another computer. */
@Component({
  selector: 'h-server',
  imports: [Icon, List],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let s = server();
    <div class="body">
      <div class="head"><h1>{{ s?.name }}</h1><span class="mut">the same uses, on another computer</span></div>
      @if (s && s.state !== S.READY) {
        <div class="note"><b>{{ s.name }}: {{ words(s) }}.</b><span>{{ s.text }}</span></div>
        <button type="button" class="btn main" (click)="servers().connect(s)">Connect</button>
      } @else {
        <v-list name="Files" [whole]="true" [height]="44" [cols]="cols" [rows]="shown()" [icon]="icon" [none]="files.isLoading() ? 'Asking ..' : 'There is nothing you may see.'" (chosenChange)="one.set([...$event][0] ?? null)" (opened)="open($event)" />
        <section class="block gap"><h2>What goes over the network</h2>
          @for (l of lines; track l[1]) {
            <div class="line"><v-icon [name]="l[0]" /><b [style]="'width: 190px'">{{ l[1] }}</b><span class="mut">{{ l[2] }}</span></div>
          }
        </section>
      }
    </div>
    <div class="foot"><span class="said">{{ rest() ? plural(rest(), 'more file') + ' below' : '' }}</span><button type="button" class="btn" [disabled]="!one()" (click)="copy()">Get a copy ..</button><button type="button" class="btn main" [disabled]="!one()" (click)="open(one()!)">{{ one() ? 'Open ' + name(one()!.path) : 'Open' }}</button></div>
  `,
})
export class ServerPage {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<HomeUse>();
  readonly folder = input.required<number>();
  readonly side = input.required<WritableSignal<Side | null>>();
  protected readonly S = SERVER;
  protected readonly name = nameOf;
  protected readonly plural = plural;
  protected readonly words = stateWords;
  protected readonly servers = computed(() => this.u().hub.servers);
  readonly server = computed(() => this.servers().of(this.folder()));
  protected readonly one = signal<Far | null>(null);
  protected readonly lines = [['tab', 'Rows and pages', 'only what you see, some kB'], ['box', 'A file from an archive', 'only this file, unpacked there'], ['drive', 'Use as a folder', 'not over the network, only on the computer itself'], ['term', 'Terminal', 'the same commands, run there']] as const;
  protected readonly files = resource({
    params: () => (this.server()?.state === SERVER.READY ? this.folder() : undefined),
    loader: async ({ params: folder }): Promise<readonly Far[]> => {
      const may = rightWords(this.server()!);
      const here = this.u().hub.files();
      const all = (await this.shell.try(() => this.link.list(folder, '', true))) ?? [];
      return all.filter((e) => !e.folder).map((e) => {
        const l: Known | undefined = here.find((h) => nameOf(h.path) === nameOf(e.path) && h.folder !== folder);
        return { folder, path: e.path, size: e.size, mtime: e.mtime, what: l?.what ?? (e.path.endsWith('.vcol') ? 'database' : 'other'), may, ...(l ? { here: l.size === e.size && Math.abs(l.mtime - e.mtime) < 2000 ? ('same' as const) : e.mtime > l.mtime ? ('newer' as const) : ('older' as const) } : {}) };
      });
    },
  });
  protected readonly shown = computed(() => (this.files.value() ?? []).slice(0, 60));
  protected readonly rest = computed(() => (this.files.value()?.length ?? 0) - this.shown().length);
  protected readonly icon = (f: Far) => SIGN[f.what];
  protected readonly cols: readonly Col<Far>[] = [
    { title: 'Name', text: (f) => f.path },
    { title: 'What it is', text: (f) => WORD[f.what] || 'a file', width: 130, look: 'mut' },
    { title: 'You may', text: (f) => f.may ?? '', width: 170 },
    { title: 'Here, too', text: (f) => (f.here ? HERE[f.here] : ''), width: 170 },
    { title: 'Size', text: (f) => size(f.size), width: 110, right: true, look: 'num mono' },
  ];
  constructor() {
    effect(() => {
      const s = this.side();
      untracked(() => s.set({ title: 'Connection', view: ServerSide, inputs: { p: this } }));
    });
    effect(() => {
      const s = this.server();
      if (s) this.u().status.set(stateWords(s).replace(/^./, (c) => c.toUpperCase()));
    });
  }
  protected open(f: Far): void {
    void this.u().joint.openIn('database', f);
  }
  protected async copy(): Promise<void> {
    const f = this.one()!;
    const to = await chooseFile(this.shell, { title: `A copy of ${nameOf(f.path)}`, want: 'new', first: nameOf(f.path), button: 'Get it' });
    if (!to) return;
    const ok = await this.shell.try(() => this.shell.job('home', `Copy of ${nameOf(f.path)}`, (stop, on) => this.link.use('places', f, { do: 'fetch' }, { to, stop, on: (p) => on(p.done, p.total) }).then(() => true)));
    if (ok) void this.u().hub.look();
  }
  leave(): void {
    const s = this.server();
    if (s) this.servers().leave(s);
  }
}
@Component({
  selector: 'h-server-side',
  imports: [Icon, Kv],
  template: `
    @let s = p().server();
    @if (s) {
      <section class="part"><div class="line"><v-icon [name]="s.state === S.READY ? 'tick' : 'warn'" [class]="s.state === S.READY ? 'grn' : 'amb'" /><b>{{ words(s) }}{{ s.state === S.READY ? ', encrypted' : '' }}</b></div><v-kv class="gap" [of]="[['You may', may(s)]]" /></section>
      <section class="part"><h3>If it breaks off</h3><p class="small">What you see stays, marked as old. Changes wait until the connection is back.</p></section>
      <section class="part"><button type="button" class="btn" [disabled]="s.state !== S.READY" (click)="p().leave()">Sign out</button></section>
    }
  `,
})
class ServerSide {
  readonly p = input.required<ServerPage>();
  protected readonly S = SERVER;
  protected readonly words = stateWords;
  protected readonly may = rightWords;
}

/** Vcol runs on a server, and this is a page of a browser: what that means. */
@Component({
  selector: 'h-browser',
  imports: [Icon],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Use {{ name() }} as a folder</h1><span class="mut">not possible in the browser</span></div>
      <div class="note plain"><b>You are using Vcol in a browser. The files are on the server.</b><span>A folder that all your programs can open needs the Vcol program on your own computer.</span></div>
      <section class="block"><h2>What works here</h2>
        @for (l of works; track l[0]) {
          <div class="line"><v-icon name="tick" class="grn" /><b [style]="'width: 312px'">{{ l[0] }}</b><span class="mut">{{ l[1] }}</span></div>
        }
      </section>
      <section class="block"><h2>What needs the program</h2>
        @for (l of needs; track l[0]) {
          <div class="line"><v-icon name="cross" class="amb" /><b [style]="'width: 312px'">{{ l[0] }}</b><span class="mut">{{ l[1] }}</span></div>
        }
      </section>
    </div>
    <div class="foot"><span class="said">The address of this server stays the same</span><button type="button" class="btn" (click)="copy()">Get a copy of {{ name() }} ..</button><button type="button" class="btn main" (click)="u().joint.openIn('explorer', at())">Back to the files</button></div>
  `,
})
export class BrowserPage {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<HomeUse>();
  readonly at = input.required<Place>();
  protected readonly name = computed(() => nameOf(this.at().path));
  protected readonly works = [['Databases, datasets, versions, archives, files', 'all of it'], ['Terminal', 'the commands of vcol, for the files of this server'], ['Files from your computer', 'drop them here, they are sent to the server'], ['Saving', 'goes through the downloads of the browser']] as const;
  protected readonly needs = [['Use as a folder', 'File system'], ['Open a file with another program', 'Archive, Files'], ['Pack a folder of your computer', 'Archive']] as const;
  protected async copy(): Promise<void> {
    const b = await this.shell.try(() => this.shell.job('home', `Copy of ${this.name()}`, (stop) => this.link.useBytes('file', this.at(), { do: 'read' }, { stop })));
    if (!b) return;
    const url = URL.createObjectURL(new Blob([b], { type: 'application/octet-stream' }));
    const a = document.createElement('a');
    a.href = url;
    a.download = this.name();
    a.click();
    setTimeout(() => URL.revokeObjectURL(url), 10_000);
  }
}
