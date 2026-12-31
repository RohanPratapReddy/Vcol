import { Channel, invoke, isTauri } from '@tauri-apps/api/core';
import type { Pipe, PipeEnds } from './pipe';

/** The page is in the desktop program (apps/desktop), not in a browser. */
export const DESK = isTauri();

/** A file of Vcol that somebody has chosen or dropped. programs: it was the .qvcol. */
export interface Chosen {
  readonly folder: number;
  readonly path: string;
  readonly programs: boolean;
}
/** Another file that was dropped. The page knows its number, not where it is. */
interface Loose {
  readonly no: number;
  /** With the folder that was dropped, if it was one. */
  readonly path: string;
  readonly size: number;
}
/** What came of a window of the system, or of a drop. folders: the names of all of them now. */
export interface Brought {
  readonly folders: readonly string[];
  readonly files: readonly Chosen[];
  readonly loose: readonly Loose[];
  /** A folder of files was named. */
  readonly folder: number | null;
  readonly problem: string | null;
}
export type News = { readonly is: 'over'; readonly on: boolean } | { readonly is: 'brought'; readonly what: Brought } | { readonly is: 'closing' };

/** What the import reads from: a File of the browser, or a dropped file in the desktop program. */
export interface Data {
  readonly size: number;
  slice(from: number, to: number): { arrayBuffer(): Promise<ArrayBuffer> };
}
export const dataOf = (l: Loose): Data => ({ size: l.size, slice: (from, to) => ({ arrayBuffer: () => invoke<ArrayBuffer>('piece', { no: l.no, from, to: Math.min(to, l.size) }) }) });

const hearers = new Set<(n: News) => void>();
export const onNews = (f: (n: News) => void): void => void hearers.add(f);

export type Began = { readonly locked: boolean; readonly brought: Brought };
let arrived: ((b: Began) => void) | null = null;
/** Called when a connection begins: what the program was started with, or that it needs the password of the users. */
export const onBegan = (f: (b: Began) => void): void => void (arrived = f);

export const desk = {
  unlock: (password: string): Promise<void> => invoke('unlock', { password }),
  files: (): Promise<Brought> => invoke('choose_files'),
  folder: (): Promise<Brought> => invoke('choose_folder'),
  notify: (title: string, body: string): Promise<void> => invoke('notify', { title, body }),
  /** The page has heard that the window shall close, and asks first. */
  heard: (): Promise<void> => invoke('heard'),
  quit: (): Promise<void> => invoke('quit'),
};

/**
 * The questions go to the service in the same program. They have to arrive in their order, which single calls do not promise: so there is one
 * call at a time, with all that has gathered meanwhile, each behind its length.
 */
export function deskPipe(ends: PipeEnds): Pipe {
  let open = false;
  let over = false;
  let busy = false;
  let waiting: Uint8Array[] = [];
  const end = (): void => {
    if (over) return;
    over = true;
    open = false;
    ends.closed();
  };
  const said = new Channel<ArrayBuffer>((b) => {
    if (over) return;
    if (b.byteLength) ends.said(new Uint8Array(b));
    else end();
  });
  const news = new Channel<News>((n) => {
    if (!over) for (const f of hearers) f(n);
  });
  invoke<Began>('begin', { said, news }).then(
    (b) => {
      if (over) return;
      arrived?.(b);
      if (b.locked) return;
      open = true;
      ends.opened();
    },
    (e: unknown) => {
      console.error(e);
      end();
    },
  );
  const go = async (): Promise<void> => {
    if (busy) return;
    busy = true;
    try {
      while (waiting.length) {
        const all = waiting;
        waiting = [];
        const packed = new Uint8Array(all.reduce((n, b) => n + 4 + b.length, 0));
        const view = new DataView(packed.buffer);
        let at = 0;
        for (const b of all) {
          view.setUint32(at, b.length, true);
          packed.set(b, at + 4);
          at += 4 + b.length;
        }
        await invoke('ask', packed);
      }
    } catch (e) {
      console.error(e);
      end();
    } finally {
      busy = false;
    }
  };
  return {
    get open() {
      return open;
    },
    send: (b) => {
      waiting.push(b);
      void go();
    },
    close: () => {
      over = true;
      open = false;
    },
  };
}
