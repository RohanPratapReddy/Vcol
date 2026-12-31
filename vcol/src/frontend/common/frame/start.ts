import { Component, InjectionToken, Injector, computed, effect, inject, provideBrowserGlobalErrorListeners, untracked, viewChild } from '@angular/core';
import { bootstrapApplication } from '@angular/platform-browser';
import { DESK, desk, onBegan, onNews } from '../wire/desk';
import { Link, Place } from '../wire/link';
import { ask } from '../ui/ask';
import { Frame } from './frame';
import { Shell } from './shell';
import { SignIn } from './sign-in';
import type { Use } from './use';

/** What every one of the programs does when it begins, and before it ends. */
export function begin(shell: Shell, link: Link, locked: (on: boolean) => void = () => undefined): void {
  let first: readonly Place[] = [];
  const unsaved = (): boolean => shell.pages().some((p) => p.mark()) || shell.kept() > 0;
  onBegan((b) => {
    locked(b.locked);
    if (b.brought.problem) shell.say(b.brought.problem);
    first = b.brought.files;
  });
  onNews((n) => {
    if (n.is === 'brought') {
      link.folders.set(n.what.folders);
      if (n.what.problem) shell.say(n.what.problem);
      shell.arrive(n.what.files);
    } else if (n.is === 'closing') {
      void desk.heard();
      if (!unsaved() && !shell.going()) return void desk.quit();
      const why = unsaved() ? 'There are changes that are not saved. Closing drops them.' : 'A job is still running. Closing stops it, and nothing half done stays behind.';
      void ask(shell, 'Close the window?', [why], [['Stay', true], ['Close']]).then((k) => (k === 1 ? desk.quit() : undefined));
    }
  });
  addEventListener('beforeunload', (e) => {
    if (!DESK && !link.going && unsaved()) e.preventDefault();
  });
  let began = false;
  effect(() => {
    if (!link.ready() || began) return;
    began = true;
    untracked(() => {
      shell.uses()[0]?.home();
      shell.arrive(first.length ? first : link.arrival.files);
    });
  });
  link.start();
}

const USE = new InjectionToken<new (i: Injector) => Use>('the use of this app');

@Component({
  selector: 'v-app',
  imports: [Frame, SignIn],
  template: `
    @if (shown()) {
      <v-frame />
    } @else {
      <v-sign-in />
    }
  `,
})
class App {
  private readonly link = inject(Link);
  private readonly sign = viewChild(SignIn);
  private was = false;
  protected readonly shown = computed(() => {
    const s = this.link.state();
    if (this.link.covered() || s === 'refused' || s === 'signing') return false;
    if (s === 'ready') this.was = true;
    return this.was;
  });
  constructor() {
    const shell = inject(Shell);
    const u = new (inject(USE))(inject(Injector));
    shell.uses.set([u]);
    shell.use.set(u);
    effect(() => {
      document.title = u.place() ? `${u.title()} - ${u.word}` : u.word;
    });
    begin(shell, this.link, (on) => this.sign()?.locked.set(on));
  }
}

/** An app with one use. */
export function startApp(use: new (i: Injector) => Use): void {
  bootstrapApplication(App, { providers: [provideBrowserGlobalErrorListeners(), { provide: USE, useValue: use }] }).catch((e) => console.error(e));
}
