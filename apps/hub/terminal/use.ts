import { Component, Injector, computed, inject, input } from '@angular/core';
import { clock, copyText, day } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Found, LeftGroup, Page, Tool, Use } from '../../../packages/common/frame/use';
import { chooseFiles } from '../../../packages/common/ui/files';
import { Joint } from '../joint';
import { Hub } from '../state';
import { Session, Sessions } from './sessions';
import { TerminalView } from './view';

@Component({
  selector: 'h-terminal-page',
  imports: [TerminalView],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `<h-terminal [s]="s()" />`,
})
class TerminalPage {
  readonly s = input.required<Session>();
}

/** Commands that are asked for most, in the words of the page that gives them. */
const OFTEN: readonly (readonly [string, string])[] = [['archive .. test', 'vcol archive FILE test'], ['ver .. log', 'vcol ver FILE log'], ['sql ..', 'vcol sql FILE "select "']];

export class TerminalUse extends Use {
  override readonly computer = false;
  readonly id = 'terminal';
  readonly word = 'Terminal';
  readonly icon = 'term' as const;
  private readonly shell: Shell;
  private readonly sessions: Sessions;
  private readonly hub: Hub;
  private readonly joint: Joint;
  constructor(injector: Injector) {
    super(injector);
    this.shell = injector.get(Shell);
    this.sessions = injector.get(Sessions);
    this.hub = injector.get(Hub);
    this.joint = injector.get(Joint);
  }
  override readonly title = computed(() => 'Terminal');
  override readonly panes = computed(() => ['Terminal']);
  override readonly foot = computed(() => `${this.sessions.alive().length} open`);
  override readonly count = computed(() => {
    const s = this.sessions.now();
    return s ? this.hub.placeWords({ ...s.at, path: s.at.path ? `${s.at.path}/` : '' }) : 'no terminal open';
  });
  override readonly chosen = computed(() => this.shell.now()?.key ?? '');
  override readonly left = computed<readonly LeftGroup[]>(() => {
    const today = day(Date.now());
    const early = this.hub.typed().filter((t) => day(t.time) === today).slice(0, 12);
    const short = this.hub.settings().short;
    return [
      { title: 'Open', rows: this.sessions.all().map((s) => ({ key: `term:${s.no}`, icon: 'term' as const, name: s.title, right: s.over() ? 'ended' : '', run: () => this.show(s) })), add: { word: 'Another terminal', run: () => this.another() } },
      { title: 'Used often', rows: [...short.map((x) => ({ key: `short:${x.name}`, icon: 'code' as const, name: x.name, run: () => void this.type(x.command), menu: () => [{ label: 'Take this name away', icon: 'trash' as const, run: () => this.hub.set({ short: short.filter((y) => y !== x) }) }] })), ...OFTEN.map(([name, command]) => ({ key: `often:${name}`, icon: 'code' as const, name, run: () => void this.type(command) }))] },
      ...(early.length ? [{ title: 'Earlier today', rows: early.map((t) => ({ key: `early:${t.command}`, icon: 'clock' as const, name: t.command.replace(/^vcol\s+/, ''), right: clock(t.time), run: () => void this.type(t.command) })) }] : []),
    ];
  });
  override readonly tools = computed<readonly (Tool | '|')[]>(() => {
    const s = this.sessions.now();
    return [
      { icon: 'open', word: 'Terminal for a file or a folder ..', run: () => void this.choose() }, '|',
      { icon: 'plus', word: 'Another terminal', run: () => this.another() },
      { icon: 'copy', word: 'Copy what stands there', run: s ? () => void copyText(s.screen.text()).then(() => this.shell.say('Copied')) : null },
      { icon: 'search', word: 'All commands', run: s ? () => s.keys('/') : null },
    ];
  });
  home(): void {
    const s = this.sessions.now();
    if (s) this.show(s);
    else this.another();
  }
  openFile(): Promise<boolean> {
    return Promise.resolve(false);
  }
  show(s: Session): void {
    this.sessions.now.set(s);
    this.status.set(s.ask ? 'Asks before a change' : 'Look only');
    const p = this.shell.open(new Page(this, `term:${s.no}`, s.title, TerminalPage, { s }));
    // closing the page ends the program behind it
    p.leaving = () => {
      this.sessions.close(s);
      return true;
    };
  }
  another(): void {
    this.show(this.sessions.open(this.shell.uses().map((u) => u.place()).find((x) => x) ?? { folder: 0, path: '' }));
  }
  private async choose(): Promise<void> {
    const [at] = await chooseFiles(this.shell, { title: 'Terminal for', button: 'Begin' });
    if (at) this.show(this.sessions.open(at));
  }
  private type(command: string): Promise<void> {
    return this.joint.typeAt(command, this.sessions.now()?.at ?? { folder: 0, path: '' });
  }
  override find(text: string): readonly Found[] {
    const q = text.toLowerCase();
    return [
      ...this.hub.settings().short.filter((x) => `${x.name} ${x.command}`.toLowerCase().includes(q)).map((x) => ({ icon: 'term' as const, name: x.name, where: x.command, run: () => void this.type(x.command) })),
      ...this.hub.typed().filter((t) => t.command.toLowerCase().includes(q)).slice(0, 5).map((t) => ({ icon: 'term' as const, name: t.command, where: 'a command', run: () => void this.type(t.command) })),
    ];
  }
}

/** Below the page: the terminal, or the command of the page above it. */
@Component({
  selector: 'h-below',
  imports: [TerminalView],
  host: { '[style]': "'display: flex; flex-direction: column; min-height: 0'", '[style.height.px]': "joint.panel() === 'command' ? 170 : 330" },
  template: `
    @if (joint.panel() === 'command') {
      @let c = shell.use()?.command() ?? '';
      <div [style]="'padding: 14px 24px'">
        <div class="line"><h2>The same as a command</h2><span class="mut">it changes with every tick above</span></div>
        <pre class="field mono cut" [style]="'display: block; margin: 10px 0; padding: 9px 16px; background: var(--bar)'">{{ c || 'This page has no command' }}</pre>
        <div class="line gap">
          <button type="button" class="btn" [disabled]="!c" (click)="joint.copy(c)">Copy</button>
          <button type="button" class="btn" [disabled]="!c" (click)="joint.type(c)">Open in the terminal</button>
          <button type="button" class="btn" [disabled]="!c" (click)="joint.short(c)">Keep as a short name ..</button>
          <button type="button" class="btn end" (click)="shell.below.set(false)">Close</button>
        </div>
      </div>
    } @else if (sessions.now(); as s) {
      <h-terminal [s]="s" />
    } @else {
      <div class="center"><p>No terminal is open.</p><button type="button" class="btn main" (click)="open()">Begin one here</button></div>
    }
  `,
})
export class Below {
  protected readonly joint = inject(Joint);
  protected readonly shell = inject(Shell);
  protected readonly sessions = inject(Sessions);
  protected open(): void {
    this.sessions.for(this.shell.use()?.place() ?? { folder: 0, path: '' });
  }
}
