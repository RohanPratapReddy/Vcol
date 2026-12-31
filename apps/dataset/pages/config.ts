import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { LendSide } from '../../../packages/common/frame/lend';
import { plural, said, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { ask } from '../../../packages/common/ui/ask';
import { chooseFile } from '../../../packages/common/ui/files';
import { Col, List } from '../../../packages/common/ui/list';
import { Choice } from '../../../packages/common/ui/parts';
import { Link, nameOf } from '../../../packages/common/wire/link';
import type { DatasetUse } from '../spreadsheet';

interface Part {
  readonly name: string;
  readonly kind: string;
  readonly bytes: number;
  readonly changed: number;
  readonly of?: string;
  /** The data file is not in this folder any more. */
  readonly alone?: boolean;
}
interface Config {
  readonly exists: boolean;
  readonly files?: readonly Part[];
  /** Files beside Config.vcol that have a part of the same name in it. */
  readonly beside?: readonly (string | { readonly name: string })[];
}
const WORDS: Readonly<Record<string, string>> = { pages: 'pages and sheets', programs: 'programs and rights', versions: 'old versions', history: 'history', partitions: 'list of its parts', signature: 'signature', notes: 'notes', other: 'something else', wal: 'changes on their way', index: 'lookup files' };

@Component({
  selector: 'd-config',
  imports: [LendSide, List, Choice],
  template: `
    <div class="view-main" [style]="'display: flex; flex: 1; flex-direction: row; min-height: 0'">
      <div class="body" [style]="'flex: 1'">
        @if (twice(); as t) {
          <div class="head"><h1>{{ t }} is there twice</h1><span class="mut">once in Config.vcol, once beside it</span></div>
          <div class="note"><b>The one in Config.vcol counts. The other one is only shown here.</b><span>This happens when an older program, or a copy, put a file beside it. Nothing is overwritten by itself.</span></div>
          <h2 class="gap">What to do</h2>
          <v-choice name="What to do" [of]="[['keep', 'Keep the one in Config.vcol', t + ' is renamed to ' + t + '.old'], ['take', 'Take the one beside', 'the other goes to the history'], ['leave', 'Leave both', 'you are asked again next time']]" [(value)]="way" />
          <div class="line gap"><button type="button" class="btn main" (click)="settle(t)">Do it</button></div>
        }
        <div class="head"><h1>Config.vcol</h1><span class="mut">everything that belongs to the files of this folder, in one file</span></div>
        <v-list name="Parts" whole [rows]="files()" [cols]="cols" [(chosen)]="chosen" none="Nothing belongs to these files yet." />
        @for (f of alone(); track f.name) {
          <div class="note gap"><b>{{ f.of ?? f.name }} is not in this folder any more.</b><span>Its {{ words[f.kind] ?? f.kind }} are kept, nothing is deleted by itself.</span></div>
          <div class="line"><button type="button" class="link" (click)="is(f)">It is {{ u().d()!.name }} now</button><button type="button" class="link" (click)="take(f)">Take them out</button><button type="button" class="link" (click)="drop(f)">Delete them</button></div>
        }
        <h2 class="gap">Good to know</h2>
        <p>The name Config.vcol is reserved, with a capital C. No data file can be called so.</p>
        <p>It is not compressed, so one change writes only its own piece.</p>
        <p>Copy a data file with "vcol cp" or "Share", then its part goes along.</p>
        <p>Without this file all data can still be read. Pages, versions and history are gone then.</p>
      </div>
      <ng-template [vSide]="one() ? (one()!.of ?? one()!.name) + ': ' + (words[one()!.kind] ?? one()!.kind) : 'Config.vcol'">
        @if (one(); as f) {
          <section class="part"><h3>{{ f.of ?? f.name }}: {{ words[f.kind] ?? f.kind }}</h3><p class="mut">{{ size(f.bytes) }}, changed {{ time(f.changed) }}</p></section>
          <section class="part"><h3>Take out as a file of its own</h3><p class="mut">For programs that do not know Config.vcol. The part stays here as well.</p><button type="button" class="btn" (click)="take(f)">Take out</button></section>
        } @else {
          <section class="part"><p class="mut">Choose a part to see what it is.</p></section>
        }
      </ng-template>
    </div>
    <div class="foot"><span class="said">{{ plural(count_(), 'file') }} in this folder, {{ size(all()) }}</span><button type="button" class="btn" [disabled]="!found.value()?.exists" (click)="check()">Check it</button></div>
  `,
})
export class ConfigPage {
  readonly u = input.required<DatasetUse>();
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  protected readonly words = WORDS;
  protected readonly size = size;
  protected readonly plural = plural;
  protected readonly time = (ms: number): string => said(ms);
  protected readonly found = resource({ params: () => this.u().d()?.place, loader: ({ params }) => this.link.use<Config>('config', params, { do: 'list' }) });
  protected readonly files = computed(() => this.found.value()?.files ?? []);
  protected readonly alone = computed(() => this.files().filter((f) => f.alone));
  protected readonly all = computed(() => this.files().reduce((a, f) => a + f.bytes, 0));
  protected readonly count_ = computed(() => new Set(this.files().map((f) => f.of)).size);
  protected readonly chosen = signal<ReadonlySet<Part>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? null);
  protected readonly cols: readonly Col<Part>[] = [{ title: 'Belongs to', text: (f) => f.of ?? f.name }, { title: 'What', text: (f) => WORDS[f.kind] ?? f.kind, look: 'mut' }, { title: 'Last change', text: (f) => said(f.changed), look: 'mut', width: 170 }, { title: 'Size', text: (f) => size(f.bytes), look: 'num', right: true, width: 110 }];
  private readonly later = signal<readonly string[]>([]);
  protected readonly twice = computed(() => (this.found.value()?.beside ?? []).map((b) => (typeof b === 'string' ? b : b.name)).find((n) => !this.later().includes(n)) ?? '');
  protected readonly way = signal<'keep' | 'take' | 'leave'>('keep');
  constructor() {
    effect(() => this.u().status.set('Config.vcol of this folder'));
  }
  private do(q: { readonly do: string } & Readonly<Record<string, unknown>>): Promise<true | undefined> {
    return this.shell.try(() => this.link.use('config', this.u().d()!.place, q).then(() => true as const));
  }
  protected async settle(name: string): Promise<void> {
    if (this.way() === 'leave') this.later.update((l) => [...l, name]);
    else if (await this.do(this.way() === 'keep' ? { do: 'aside', name } : { do: 'take', name, replace: true })) {
      this.found.reload();
      if (this.way() === 'take') await this.u().again();
    }
  }
  protected async take(f: Part): Promise<void> {
    const to = await chooseFile(this.shell, { title: 'Take out as a file of its own', want: 'new', first: f.name, button: 'Take out' });
    if (to && (await this.shell.try(() => this.link.use('config', this.u().d()!.place, { do: 'out', name: f.name }, { to }).then(() => true)))) this.shell.say(`${nameOf(to.path)} is there`);
  }
  protected async drop(f: Part): Promise<void> {
    if ((await ask(this.shell, `Delete the ${WORDS[f.kind] ?? f.kind} of ${f.of ?? f.name}?`, ['They cannot be brought back.'], [['Delete them'], ['Keep them', true]])) === 0 && (await this.do({ do: 'drop', name: f.name }))) this.found.reload();
  }
  protected async is(f: Part): Promise<void> {
    if (await this.do({ do: 'move', name: f.name, of: this.u().d()!.name })) {
      this.found.reload();
      await this.u().again();
    }
  }
  protected async check(): Promise<void> {
    const r = await this.shell.try(() => this.link.use<{ readonly wrong?: number }>('config', this.u().d()!.place, { do: 'check' }));
    if (r) this.shell.say(r.wrong ? `${plural(r.wrong, 'part')} of Config.vcol are damaged` : 'Config.vcol is whole');
  }
}
