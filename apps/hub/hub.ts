import { Component, Injector, computed, effect, inject, signal, untracked, viewChild } from '@angular/core';
import { Frame } from '../../packages/common/frame/frame';
import { Shell } from '../../packages/common/frame/shell';
import { SignIn } from '../../packages/common/frame/sign-in';
import { begin } from '../../packages/common/frame/start';
import type { Use } from '../../packages/common/frame/use';
import { Icon } from '../../packages/common/ui/icon';
import { Link } from '../../packages/common/wire/link';
import { Way, taste } from '../../packages/common/view/viewed';
import { ArchiveUse } from '../archive/archive';
import { ExplorerUse } from '../files/explorer';
import { DatasetUse } from '../dataset/spreadsheet';
import { VersionUse } from '../versions/version';
import { DatabaseUse } from './database/use';
import { DatabaseWindows } from './database/view';
import { FindWindow } from './find';
import { HomeUse } from './home';
import { Joint, USES } from './joint';
import { SettingsUse } from './settings/use';
import { Hub, UseId } from './state';
import { Below, TerminalUse } from './terminal/use';
import { Ways } from './ways';
import { JobsUse } from './work';

/** All uses in one window. */
@Component({
  selector: 'v-app',
  imports: [DatabaseWindows, FindWindow, Frame, Icon, SignIn],
  template: `
    @if (shown()) {
      <v-frame [bar]="true">
        <nav uses class="uses" aria-label="Uses">
          <button type="button" [attr.aria-current]="shell.use() === joint.home ? 'page' : null" (click)="shell.choose(joint.home)"><v-icon name="home" /><span>Start</span></button>
          @for (u of uses(); track u[0]) {
            @if (u[0] === 'terminal') {
              <i></i>
            }
            <button type="button" [attr.aria-current]="shell.use()?.id === u[0] ? 'page' : null" [title]="u[4]" (click)="shell.choose(joint.use(u[0]))"><v-icon [name]="u[2]" /><span>{{ u[1] }}</span></button>
          }
          <span class="gap"></span>
          <button type="button" [attr.aria-current]="shell.use() === joint.work ? 'page' : null" (click)="shell.choose(joint.work)"><v-icon name="jobs" /><span>Jobs</span>
            @if (work.open().length) {
              <b class="many" [attr.aria-label]="work.open().length + ' open'">{{ work.open().length }}</b>
            }
          </button>
          <button type="button" [attr.aria-current]="shell.use() === joint.settings ? 'page' : null" (click)="shell.choose(joint.settings)"><v-icon name="gear" /><span>Settings</span></button>
        </nav>
      </v-frame>
      @if (joint.finding()) {
        <h-find />
      }
      <h-db-windows />
    } @else {
      <v-sign-in />
    }
  `,
})
export class HubApp {
  protected readonly shell = inject(Shell);
  protected readonly joint = inject(Joint);
  private readonly link = inject(Link);
  private readonly hub = inject(Hub);
  private readonly sign = viewChild(SignIn);
  protected readonly work: JobsUse;
  private readonly was = signal(false);
  protected readonly shown = computed(() => {
    const s = this.link.state();
    if (this.link.covered() || s === 'refused' || s === 'signing') return false;
    return s === 'ready' || this.was();
  });
  protected readonly uses = computed(() => USES.filter((u) => !this.hub.settings().hidden.includes(u[0])));

  constructor() {
    const i = inject(Injector);
    const j = this.joint;
    j.home = new HomeUse(i);
    j.dataset = new DatasetUse(i);
    j.versions = new VersionUse(i);
    j.archive = new ArchiveUse(i);
    j.explorer = new ExplorerUse(i);
    j.term = new TerminalUse(i);
    this.work = new JobsUse(i);
    j.work = this.work;
    j.settings = new SettingsUse(i);
    j.below = Below;
    j.ways = Ways;
    // it watches the pages from its first moment on, so the others are there before it
    j.database = new DatabaseUse(i);
    const all: readonly Use[] = [j.home, j.database, j.dataset, j.versions, j.archive, j.explorer, j.term, this.work, j.settings];
    this.shell.uses.set(all);
    this.shell.use.set(j.home);
    this.shell.joined.set(j);

    let began = false;
    effect(() => {
      if (!this.link.ready()) return;
      untracked(() => {
        this.was.set(true);
        if (began) return;
        began = true;
        const named = this.link.arrival.files.length > 0;
        void this.hub.begin().then(() => (named ? undefined : this.goOn()));
      });
    });
    effect(() => {
      const t = this.hub.settings().text;
      const md: Way = t.md === 'md' ? 'read' : t.md === 'text' ? 'source' : 'hex';
      taste.set({ first: { markdown: md, text: t.txt, picture: t.picture }, signs: t.signs, wraps: t.wraps, per: t.per, letters: t.letters });
    });
    effect(() => {
      const u = this.shell.use();
      document.title = u?.place() ? `${u.title()} - ${u.word}` : 'Vcol';
    });
    begin(this.shell, this.link, (on) => this.sign()?.locked.set(on));
  }
  /** Where this person was when the window was closed. */
  private async goOn(): Promise<void> {
    const w = this.hub.went()[0];
    if (this.hub.settings().begin !== 'last' || !w?.at || this.shell.pages().length > 1) return;
    // a file that is gone meanwhile is no reason to complain: the start page is there
    const there = await this.hub.ask({ do: 'what' }, w.at).then(() => true, () => false);
    if (there && this.shell.pages().length <= 1) await this.joint.openIn(w.use as UseId, w.at);
  }
}
