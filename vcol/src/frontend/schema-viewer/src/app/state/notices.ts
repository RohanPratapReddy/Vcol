import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { DESK, desk } from '../wire/desk';
import { Job, JobAction, Jobs } from './jobs';
import { Prefs } from './prefs';
import { Workspace } from './workspace';

const WORDS = { waiting: '', running: '', done: 'done', stopped: 'stopped', failed: 'did not work' } as const;
export const titleOf = (j: Job): string => `${j.note.name}: ${WORDS[j.state()]}`;

/**
 * Says that a job is over: on the page when another part of it is shown, on the desktop when nobody looks at the page.
 *
 * Buttons on the desktop need a service worker (notify.js), which does nothing else. The permission belongs to the address, and that has
 * another number with every start, so the browser asks once more when the first job begins.
 */
@Injectable({ providedIn: 'root' })
export class Notices {
  private readonly jobs = inject(Jobs);
  private readonly prefs = inject(Prefs);
  private readonly work = inject(Workspace);
  readonly can = DESK || 'Notification' in window;
  readonly shown = signal<readonly Job[]>([]);
  private readonly allowed = signal<NotificationPermission>(DESK ? 'granted' : this.can ? Notification.permission : 'denied');
  private readonly known = new Set<Job>();
  private worker: ServiceWorkerRegistration | null = null;

  readonly words = computed(() => {
    if (!this.can) return 'This browser cannot do it.';
    if (!this.prefs.tell()) return 'Only while you look at something else.';
    if (DESK) return 'With a notification of the system.';
    if (this.allowed() === 'denied') return 'The browser does not allow it for this page. That is changed in the settings of the browser.';
    return 'The browser asks again after each start of vcol app, because the page then has another address. With vcol app --port N it asks once.';
  });

  constructor() {
    effect(() => {
      const over = this.jobs.finished();
      const going = this.jobs.going().length;
      untracked(() => {
        if (going) this.ask();
        for (const j of over) {
          if (this.known.has(j)) continue;
          this.known.add(j);
          if (j.state() !== 'stopped') this.tell(j); // who has stopped it knows it
        }
      });
    });
    // whoever has read the list of jobs needs no notice
    effect(() => {
      if (this.work.area() === 'jobs') this.shown.set([]);
    });
    if (!DESK && 'serviceWorker' in navigator) {
      navigator.serviceWorker.addEventListener('message', (e: MessageEvent<{ readonly job?: string }>) => {
        const j = this.jobs.all().find((x) => x.note.id === e.data?.job);
        if (j) this.open(j);
      });
      addEventListener('pagehide', () => void this.worker?.unregister());
    }
  }

  turn(): void {
    this.prefs.tell.set(!this.prefs.tell());
    this.ask();
  }

  private ask(): void {
    if (!this.can || !this.prefs.tell() || this.allowed() !== 'default') return;
    void Notification.requestPermission().then((p) => this.allowed.set(p));
  }

  action(j: Job): JobAction {
    return this.jobs.kinds.get(j.note.kind)?.after(j) ?? { word: 'Show jobs', run: () => this.work.area.set('jobs') };
  }

  open(j: Job): void {
    this.close(j);
    j.seen.set(true);
    this.action(j).run();
  }

  close(j: Job): void {
    this.shown.update((all) => all.filter((x) => x !== j));
  }

  private tell(j: Job): void {
    const away = document.visibilityState !== 'visible' || !document.hasFocus();
    if (away && this.prefs.tell() && this.can && (DESK || Notification.permission === 'granted')) void this.onDesktop(j);
    // the pages of jobs, imports and exports show the end themselves
    if (['jobs', 'import', 'export'].includes(this.work.area())) return;
    this.shown.update((all) => [...all, j].slice(-3));
  }

  private async onDesktop(j: Job): Promise<void> {
    const body = j.said();
    if (DESK) return void desk.notify(titleOf(j), body).catch(() => undefined);
    const o = { body, tag: j.note.id, icon: 'favicon.svg', data: { job: j.note.id } };
    try {
      if (!('serviceWorker' in navigator)) throw new Error('none');
      this.worker ??= await navigator.serviceWorker.register('notify.js');
      await navigator.serviceWorker.ready;
      await this.worker.showNotification(titleOf(j), { ...o, actions: [{ action: 'open', title: 'Open' }, { action: 'close', title: 'Close' }] } as NotificationOptions);
    } catch {
      // without buttons: a click on it opens
      const n = new Notification(titleOf(j), o);
      n.onclick = () => {
        window.focus();
        n.close();
        this.open(j);
      };
    }
  }
}
