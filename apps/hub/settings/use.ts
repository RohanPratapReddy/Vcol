import { Component, Injector, Type, computed, inject, input } from '@angular/core';
import { ColourName, OWN_COLOURS, SIZES } from '../../../packages/common/frame/look';
import { Shell } from '../../../packages/common/frame/shell';
import { LeftGroup, Page, Tool, Use } from '../../../packages/common/frame/use';
import { Icon } from '../../../packages/common/ui/icon';
import type { IconName } from '../../../packages/common/ui/icons';
import { Col, List } from '../../../packages/common/ui/list';
import { Choice, Pick, Tick } from '../../../packages/common/ui/parts';
import { LETTERS } from '../../../packages/common/view/hex-model';
import { Programs } from '../../../packages/common/view/other';
import { plural } from '../../../packages/common/data';
import { stateWords } from '../../database/src/app/state/servers';
import { FAR } from '../../database/src/app/state/servers';
import { Joint, USES } from '../joint';
import { FIRST, Hub, Settings, UseId } from '../state';

type Part = 'general' | 'text' | 'kinds' | 'others' | 'look' | 'keys' | 'terminal' | 'servers' | 'jobs';
const PARTS: readonly (readonly [Part, string, IconName])[] = [
  ['general', 'General', 'gear'], ['text', 'Text and bytes', 'text'], ['kinds', 'What opens how', 'pic'], ['others', 'Programs of others', 'out'], ['look', 'Look', 'colours'], ['keys', 'Keys', 'input'], ['terminal', 'Terminal', 'term'], ['servers', 'Servers', 'server'], ['jobs', 'Jobs', 'jobs'],
];

export class SettingsUse extends Use {
  override readonly computer = false;
  readonly id = 'settings';
  readonly word = 'Settings';
  readonly icon = 'gear' as const;
  private readonly shell: Shell;
  private readonly hub: Hub;
  private readonly joint: Joint;
  constructor(injector: Injector) {
    super(injector);
    this.shell = injector.get(Shell);
    this.hub = injector.get(Hub);
    this.joint = injector.get(Joint);
    this.status.set('Saved at once');
  }
  override readonly title = computed(() => 'Vcol');
  override readonly panes = computed(() => ['Settings']);
  override readonly foot = computed(() => 'only on this computer');
  override readonly count = computed(() => plural(this.hub.vcol().length, 'file'));
  override readonly chosen = computed(() => this.shell.now()?.key ?? '');
  override readonly left = computed<readonly LeftGroup[]>(() => [{ title: 'Settings', rows: PARTS.map(([key, name, icon]) => ({ key, icon, name, run: () => this.show(key) })) }]);
  override readonly tools = computed<readonly (Tool | '|')[]>(() => [{ icon: 'open', word: 'Open ..', run: () => void this.joint.choose() }]);
  home(): void {
    this.show('general');
  }
  /** One tab for all of them, as it is one place. */
  show(part: Part): void {
    if (part === 'jobs') return this.shell.choose(this.joint.work);
    const views: Readonly<Record<Exclude<Part, 'jobs'>, Type<unknown>>> = { general: General, text: TextPage, kinds: Kinds, others: Others, look: LookPage, keys: Keys, terminal: TerminalPage, servers: ServersPage };
    const old = this.shell.pages().filter((p) => p.use === this && p.key !== part);
    this.shell.open(new Page(this, part, 'Settings', views[part], { u: this }));
    for (const p of old) void this.shell.close(p, true);
  }
  openFile(): Promise<boolean> {
    return Promise.resolve(false);
  }
}

const BACK = `<div class="foot"><span class="said"></span><button type="button" class="btn" (click)="back()">As it was at the beginning</button></div>`;
const HOST = { class: 'sheet', '[style.height.%]': '100' };
const ROW = `'min-height: 44px'`;

@Component({
  selector: 'h-set-general',
  imports: [Choice, Icon, Pick, Tick],
  host: HOST,
  template: `
    @let s = hub.settings();
    <div class="body">
      <div class="head"><h1>General</h1><span class="mut">for all uses together</span></div>
      <div class="two" [style]="'gap: 40px 60px; align-items: start'">
        <div>
          <section class="block"><h2>Uses in the bar at the left</h2>
            @for (x of uses; track x[0]) {
              <div class="box line" [style]="'min-height: 34px; margin-bottom: 6px; padding: 0 14px'"><v-tick [style]="'width: 142px'" [value]="!s.hidden.includes(x[0])" (valueChange)="turn(x[0], $event)">{{ x[1] }}</v-tick><v-icon [name]="x[2]" /><span class="mut">{{ x[4] }}</span></div>
            }
            <p class="small">A use that is not ticked is only hidden. Its files still open.</p>
          </section>
          <section class="block"><h2>When Vcol opens</h2><v-choice name="When Vcol opens" [of]="[['last', 'go on where I was'], ['start', 'the page Start']]" [value]="s.begin" (valueChange)="hub.set({ begin: $any($event) })" /></section>
          <section class="block"><h2>The command of a page</h2><v-tick note="A click on it opens it in the terminal." [value]="s.command" (valueChange)="hub.set({ command: $event })">show it in the line at the bottom</v-tick></section>
        </div>
        <div>
          <section class="block"><h2>Terminal</h2>
            <div class="line" [style]="${ROW}"><span [style]="'width: 200px'">Place</span><v-pick name="Place" [of]="places" [value]="s.terminal" (valueChange)="hub.set({ terminal: $event })" /></div>
            <div class="line" [style]="${ROW}"><span [style]="'width: 200px'">Begins with</span><v-pick name="Begins with" [of]="modes" [value]="s.mode" (valueChange)="hub.set({ mode: $event })" /></div>
          </section>
          <section class="block"><h2>One program for each use</h2><p class="mut">Database, Dataset, Versions, Archive and Files can also be installed one by one. They use the same files and settings, and can be open at the same time.</p></section>
          <section class="block"><h2>A file opens in</h2>
            @for (k of kinds; track k[0]) {
              <div class="line" [style]="${ROW}"><span [style]="'width: 200px'">{{ k[1] }}</span><v-pick [name]="'Opens ' + k[1]" [of]="k[2]" [value]="s.opens[k[0]]" (valueChange)="opens(k[0], $event)" /></div>
            }
          </section>
        </div>
      </div>
    </div>
    ${BACK}
  `,
})
class General {
  readonly u = input.required<SettingsUse>();
  protected readonly hub = inject(Hub);
  protected readonly uses = USES;
  protected readonly places = [['tab', 'as a tab'], ['below', 'below the page']] as const;
  protected readonly modes = [['look', 'Look only'], ['ask', 'Asks before a change']] as const;
  protected readonly kinds: readonly (readonly [keyof Settings['opens'], string, readonly (readonly [UseId, string])[]])[] = [
    ['database', 'database', [['database', 'Database'], ['dataset', 'Dataset'], ['versions', 'Versions']]],
    ['dataset', 'table', [['dataset', 'Dataset'], ['database', 'Database'], ['versions', 'Versions']]],
    ['archive', 'archive', [['archive', 'Archive'], ['versions', 'Versions']]],
    ['fs', 'file system', [['explorer', 'Files'], ['versions', 'Versions']]],
  ];
  protected turn(id: UseId, on: boolean): void {
    this.hub.set({ hidden: on ? this.hub.settings().hidden.filter((x) => x !== id) : [...this.hub.settings().hidden, id] });
  }
  protected opens(k: keyof Settings['opens'], id: UseId): void {
    this.hub.set({ opens: { ...this.hub.settings().opens, [k]: id } });
  }
  protected back(): void {
    const { short } = this.hub.settings();
    this.hub.set({ ...FIRST, text: this.hub.settings().text, short });
  }
}

@Component({
  selector: 'h-set-text',
  imports: [Pick, Tick],
  host: HOST,
  template: `
    @let t = hub.settings().text;
    <div class="body">
      <div class="head"><h1>Text and bytes</h1><span class="mut">the same in Archive, Files, Versions and here</span></div>
      <div class="two" [style]="'gap: 40px 60px; align-items: start'">
        <div>
          <section class="block"><h2>A file opens as</h2>
            <div class="line" [style]="${ROW}"><span [style]="'width: 180px'">.md</span><v-pick name="Opens .md" [of]="md" [value]="t.md" (valueChange)="set({ md: $event })" /></div>
            <div class="line" [style]="${ROW}"><span [style]="'width: 180px'">.txt, .csv</span><v-pick name="Opens .txt, .csv" [of]="txt" [value]="t.txt" (valueChange)="set({ txt: $event })" /></div>
            <div class="line" [style]="${ROW}"><span [style]="'width: 180px'">pictures</span><v-pick name="Opens pictures" [of]="pic" [value]="t.picture" (valueChange)="set({ picture: $event })" /></div>
            <div class="line" [style]="${ROW}"><span [style]="'width: 180px'">everything else</span><b>Bytes</b></div>
          </section>
          <section class="block"><h2>Writing</h2><div class="ticks">
            <v-tick [value]="true" [off]="true">every file opens only for reading</v-tick>
            <v-tick [value]="t.signs" (valueChange)="set({ signs: $event })">show spaces and tabs</v-tick>
            <v-tick [value]="t.wraps" (valueChange)="set({ wraps: $event })">break long lines</v-tick>
          </div></section>
        </div>
        <div>
          <section class="block"><h2>Bytes</h2>
            <div class="line" [style]="${ROW}"><span [style]="'width: 180px'">In a row</span><v-pick name="In a row" [of]="per" [value]="t.per" (valueChange)="set({ per: $event })" /></div>
            <div class="line" [style]="${ROW}"><span [style]="'width: 180px'">Letters beside them</span><v-pick name="Letters beside them" [of]="letters" [value]="t.letters" (valueChange)="set({ letters: $event })" /></div>
            <div class="line" [style]="${ROW}"><span [style]="'width: 180px'">Numbers</span><b>both ends first, side by side</b></div>
            <div class="line" [style]="${ROW}"><span [style]="'width: 180px'">Addresses</span><b>0x, from 0</b></div>
          </section>
          <section class="block"><h2>Files from strangers</h2><div class="ticks"><v-tick [value]="true" [off]="true">HTML in Markdown stays text</v-tick><v-tick [value]="true" [off]="true">pictures from the internet are not loaded</v-tick></div>
            <p class="small gap">Both cannot be switched off. Only http, https and mail addresses can be clicked, and the address is shown first.</p></section>
          <section class="block"><h2>Not opened at all</h2><p class="small">Devices, and the memory of programs. Only ordinary files.</p></section>
        </div>
      </div>
    </div>
    ${BACK}
  `,
})
class TextPage {
  readonly u = input.required<SettingsUse>();
  protected readonly hub = inject(Hub);
  protected readonly md = [['md', 'Markdown, read'], ['text', 'Source'], ['hex', 'Bytes']] as const;
  protected readonly txt = [['text', 'Text'], ['hex', 'Bytes']] as const;
  protected readonly pic = [['picture', 'Picture'], ['hex', 'Bytes']] as const;
  protected readonly per = [[8, '8'], [16, '16'], [32, '32']] as const;
  protected readonly letters = LETTERS;
  protected set(o: Partial<Settings['text']>): void {
    this.hub.set({ text: { ...this.hub.settings().text, ...o } });
  }
  protected back(): void {
    this.hub.set({ text: FIRST.text });
  }
}

type KindRow = readonly [files: string, as: string, by: string, change: string, icon: IconName];
const KINDS: readonly KindRow[] = [
  ['.md', 'Markdown', 'Vcol', 'yes', 'mark'], ['.txt, .log and other text', 'Text', 'Vcol', 'yes', 'text'], ['.csv, .json, .xlsx, .parquet', 'Table', 'Vcol', 'yes, saved in their own format', 'tab'], ['.docx', 'Pages', 'Vcol', 'yes, paragraph by paragraph', 'doc'], ['.pdf', 'Pages', 'Vcol', 'marks, notes, forms, order of pages', 'doc'],
  ['.pptx, .ppt, .odp', 'Slides', 'LibreOffice', 'no, open in a program', 'slide'], ['.doc, .odt, .rtf, .vsd', 'Pages', 'LibreOffice', 'by way of .docx, or in a program', 'doc'], ['.xls, .ods, .dbf', 'Table', 'LibreOffice', 'by way of .xlsx, or in a program', 'tab'],
  ['.jpg, .png, .webp, .svg, .gif', 'Picture', 'the browser', 'no, only saved as another kind', 'pic'], ['.heic, .tiff, .psd, .jxl', 'Picture', 'ffmpeg', 'no, open in a program', 'pic'], ['.mp3, .flac, .ogg, .wav', 'Sound', 'the browser, drawing by ffmpeg', 'no, only cut and saved as another kind', 'sound'], ['.webm, .mp4', 'Film', 'the browser, if it can', 'no, only cut and saved as another kind', 'film'], ['.mkv, .avi, .mov', 'Film', 'ffmpeg', 'no, only cut and saved as another kind', 'film'],
  ['.mdb, .accdb, .odb', 'nothing', '', 'only in a program', 'db'], ['everything else', 'Hex', 'Vcol', 'yes, byte by byte', 'hex'],
];
@Component({
  selector: 'h-set-kinds',
  imports: [List],
  host: HOST,
  template: `
    <div class="body">
      <div class="head"><h1>What opens how</h1><span class="mut">the same in Archive, Files, Versions and here</span></div>
      <v-list name="What opens how" [whole]="true" [height]="38" [cols]="cols" [rows]="rows" [icon]="icon" [picks]="false" />
      <p class="small gap">Every file can also be shown as Hex. A program is only asked after you have switched it on.</p>
    </div>
  `,
})
class Kinds {
  readonly u = input.required<SettingsUse>();
  protected readonly rows = KINDS;
  protected readonly icon = (r: KindRow): IconName => r[4];
  protected readonly cols: readonly Col<KindRow>[] = [{ title: 'Files', text: (r) => r[0], grow: 1.3 }, { title: 'Opens as', text: (r) => r[1], width: 180 }, { title: 'Shown by', text: (r) => r[2], width: 260, look: 'mut' }, { title: 'Can be changed here', text: (r) => r[3] }];
}

@Component({ selector: 'h-set-others', imports: [Programs], host: HOST, template: `<v-programs [style]="'flex: 1; min-height: 0'" />` })
class Others {
  readonly u = input.required<SettingsUse>();
}

@Component({
  selector: 'h-set-look',
  imports: [Choice, Tick],
  host: HOST,
  template: `
    <div class="body">
      <div class="head"><h1>Look</h1><span class="mut">for all uses together</span></div>
      <section class="block"><h2>Theme</h2><v-choice name="Theme" [of]="themes" [value]="shell.looks().theme" (valueChange)="shell.dress({ theme: $event })" /></section>
      <section class="block"><h2>Colours</h2><v-choice name="Colours" [of]="colours" [value]="shell.looks().colours" (valueChange)="shell.dress({ colours: $event })" />
        @if (shell.looks().colours === 'own') {
          <div class="ticks">
            @for (c of names; track c[0]) {
              <label><input #x type="color" [value]="shell.looks().own[c[0]] ?? '#808080'" (input)="paint(c[0], x.value)" /> {{ c[1] }}</label>
            }
          </div>
        }
      </section>
      <section class="block"><h2>Size of the text</h2><v-choice name="Size of the text" [of]="sizes" [value]="shell.looks().size" (valueChange)="shell.dress({ size: $event })" /></section>
      <section class="block"><h2>Size of code and tables</h2><v-choice name="Size of code and tables" [of]="sizes" [value]="shell.looks().code" (valueChange)="shell.dress({ code: $event })" /></section>
      <section class="block"><h2>Parts of the window</h2><div class="ticks"><v-tick [value]="shell.left()" (valueChange)="shell.turn('left')">list at the left</v-tick><v-tick [value]="shell.right()" (valueChange)="shell.turn('right')">details at the right</v-tick></div></section>
    </div>
  `,
})
class LookPage {
  readonly u = input.required<SettingsUse>();
  protected readonly shell = inject(Shell);
  protected readonly themes = [['system', 'as the computer'], ['light', 'light'], ['dark', 'dark']] as const;
  protected readonly names = OWN_COLOURS;
  protected readonly colours = [['standard', 'as delivered'], ['blind', 'blue and orange, not green and red'], ['own', 'own colours for code']] as const;
  protected readonly sizes = SIZES.map((s) => [s, s] as const);
  protected paint(name: ColourName, colour: string): void {
    this.shell.dress({ own: { ...this.shell.looks().own, [name]: colour } });
  }
}

const KEYS = [['Find anything, in all files', 'Alt K or Ctrl K'], ['Next page, the page before', 'Ctrl Tab, Ctrl Shift Tab'], ['Close the page', 'Ctrl W'], ['Open what is chosen', 'Enter'], ['Choose more', 'Ctrl click, Shift click'], ['End a choice, close a window', 'Escape']] as const;
@Component({
  selector: 'h-set-keys',
  host: HOST,
  template: `
    <div class="body">
      <div class="head"><h1>Keys</h1><span class="mut">the same in all uses</span></div>
      <table class="plain"><tbody>@for (k of keys; track k[0]) {<tr><td [style]="'width: 320px'"><b>{{ k[0] }}</b></td><td class="mono">{{ k[1] }}</td></tr>}</tbody></table>
      <p class="gap"><button type="button" class="link" (click)="database()">Keys of Database, which can be changed ..</button></p>
    </div>
  `,
})
class Keys {
  readonly u = input.required<SettingsUse>();
  private readonly shell = inject(Shell);
  private readonly joint = inject(Joint);
  protected readonly keys = KEYS;
  protected database(): void {
    this.shell.use.set(this.joint.database);
    this.joint.database.work.area.set('shortcuts');
  }
}

@Component({
  selector: 'h-set-terminal',
  imports: [Icon, Pick],
  host: HOST,
  template: `
    @let s = hub.settings();
    <div class="body">
      <div class="head"><h1>Terminal</h1><span class="mut">the commands of vcol, in this window</span></div>
      <div class="line" [style]="${ROW}"><span [style]="'width: 200px'">Place</span><v-pick name="Place" [of]="places" [value]="s.terminal" (valueChange)="hub.set({ terminal: $event })" /></div>
      <div class="line" [style]="${ROW}"><span [style]="'width: 200px'">Begins with</span><v-pick name="Begins with" [of]="modes" [value]="s.mode" (valueChange)="hub.set({ mode: $event })" /></div>
      <section class="block gap"><h2>Short names</h2>
        @for (x of s.short; track x.name) {
          <div class="line"><b [style]="'width: 190px'">{{ x.name }}</b><span class="mono cut">{{ x.command }}</span><button type="button" class="sq" [attr.aria-label]="'Take ' + x.name + ' away'" (click)="drop(x.name)"><v-icon name="cross" /></button></div>
        } @empty {
          <p class="mut">None yet. "Keep as a short name" stands below the command of a page.</p>
        }
      </section>
    </div>
  `,
})
class TerminalPage {
  readonly u = input.required<SettingsUse>();
  protected readonly hub = inject(Hub);
  protected readonly places = [['tab', 'as a tab'], ['below', 'below the page']] as const;
  protected readonly modes = [['look', 'Look only'], ['ask', 'Asks before a change']] as const;
  protected drop(name: string): void {
    this.hub.set({ short: this.hub.settings().short.filter((x) => x.name !== name) });
  }
}

@Component({
  selector: 'h-set-servers',
  imports: [Icon],
  host: HOST,
  template: `
    <div class="body">
      <div class="head"><h1>Servers</h1><span class="mut">other computers with files of Vcol</span></div>
      @for (s of hub.servers.all(); track s.no) {
        <div class="box pad line" [style]="'margin-bottom: 10px'"><v-icon name="server" /><b>{{ s.name }}</b><span class="mut">{{ words(s) }}</span><button type="button" class="btn end" (click)="joint.home.serverPage(far + s.no)">Look ..</button></div>
      } @empty {
        <p class="mut">None yet.</p>
      }
      <p class="small gap">Keys and passwords stay in the service. This page never sees them.</p>
    </div>
    <div class="foot"><span class="said"></span><button type="button" class="btn main" (click)="joint.home.addServer()">Add a server ..</button></div>
  `,
})
class ServersPage {
  readonly u = input.required<SettingsUse>();
  protected readonly hub = inject(Hub);
  protected readonly joint = inject(Joint);
  protected readonly words = stateWords;
  protected readonly far = FAR;
}
