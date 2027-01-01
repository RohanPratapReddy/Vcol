import { Injector, Signal, TemplateRef, Type, WritableSignal, computed, signal } from '@angular/core';
import type { IconName } from '../ui/icons';
import type { MenuItem } from '../ui/menu';
import type { As, PatternHit } from '../find/patterns';
import type { Place } from '../wire/link';

export interface LeftRow {
  /** Unlike all others of its use. */
  readonly key: string;
  readonly icon: IconName;
  readonly name: string;
  readonly right?: string;
  readonly deep?: number;
  /** There is something below it, and whether it is shown. */
  readonly open?: boolean;
  readonly look?: string;
  readonly run: () => void;
  readonly turn?: () => void;
  readonly menu?: () => readonly MenuItem[];
}
export interface LeftGroup {
  readonly title: string;
  readonly rows: readonly LeftRow[];
  readonly add?: { readonly word: string; readonly run: () => void };
}
export interface Tool {
  readonly icon: IconName;
  readonly word: string;
  readonly on?: boolean;
  readonly run?: (() => unknown) | null;
}
/** Two ways to stand before a file: only looking, or changing. */
export interface Mode {
  readonly words: readonly [string, string];
  readonly change: Signal<boolean>;
  turn(change: boolean): void;
  /** Left out: always; else only while it says so. */
  readonly shown?: () => boolean;
}
export interface Found {
  readonly icon: IconName;
  readonly name: string;
  readonly where?: string;
  readonly run: () => void;
}

let numbers = 0;
/** What stands behind a tab. */
export class Page {
  readonly no = ++numbers;
  readonly title: WritableSignal<string>;
  /** Something in it is not saved. */
  readonly mark = signal(false);
  readonly lent = signal<readonly Lent[]>([]);
  /** What the last line of the window said when another page came to the front. */
  said: string | null = null;
  /** Asked before it closes; false: it stays. */
  leaving: (() => boolean | Promise<boolean>) | null = null;
  constructor(
    readonly use: Use,
    readonly key: string,
    title: string,
    readonly view: Type<unknown>,
    readonly inputs: Readonly<Record<string, unknown>> = {},
    /** It has no cross. */
    readonly stays = false,
  ) {
    this.title = signal(title);
  }
}

/** A part of a page that stands in the right pane (common/frame/lend.ts). */
export interface Lent {
  readonly title: Signal<string>;
  readonly template: TemplateRef<unknown>;
}
/** What stands in the right pane. Tabs: when there are several. */
export interface Side {
  readonly title: string;
  readonly view: Type<unknown>;
  readonly inputs?: Readonly<Record<string, unknown>>;
}

/** A file or folder of this computer that is chosen in a list. */
export interface Picked {
  readonly at: Place;
  readonly name: string;
  readonly folder: boolean;
  readonly file: boolean;
}
export interface Handle {
  readonly word: string;
  readonly icon: IconName;
  readonly run: () => unknown;
}

/** What the window of all uses adds to the frame. An app by itself has none of it. */
export interface Joined {
  /** The sign in the tab of a page. */
  sign(p: Page): IconName;
  /** The search over everything opens. */
  find(): void;
  jobs(): void;
  /** Opens a file in the app that it belongs to. */
  open(at: Place): Promise<boolean>;
  /** Another page: which one is asked. */
  plus(at: { readonly clientX: number; readonly clientY: number }): void;
  menu(): readonly MenuItem[];
  /** Puts the command of the page into the terminal. */
  type(command: string): void;
  /** What stands below the page: the terminal. */
  readonly below: Type<unknown>;
  /** What stands below the details: ways to the other uses. */
  readonly ways: Type<unknown>;
  /** Whether the command of a page stands in the line at the bottom. */
  readonly commands: Signal<boolean>;
  /** Where the files are. */
  readonly where: Signal<string>;
  /** The page that stands beside the chosen one, and what holds them together. */
  readonly beside: Signal<{ readonly view: Type<unknown>; readonly inputs: Readonly<Record<string, unknown>> } | null>;
}

/** One use of Vcol: an app by itself, or a part of the hub. The frame shows what it says here and knows nothing else of it. */
export abstract class Use {
  abstract readonly id: string;
  abstract readonly word: string;
  abstract readonly icon: IconName;
  /** The file that is open. */
  readonly place = signal<Place | null>(null);
  readonly title: Signal<string> = computed(() => this.place()?.path.split('/').pop() ?? this.word);
  readonly panes: Signal<readonly string[]> = signal(['Contents']);
  readonly pane = signal(0);
  readonly left: Signal<readonly LeftGroup[]> = signal([]);
  readonly chosen: Signal<string> = signal('');
  readonly foot: Signal<string> = signal('');
  readonly count: Signal<string> = signal('no file open');
  readonly status = signal('');
  readonly tools: Signal<readonly (Tool | '|')[]> = signal([]);
  /** Commands that are more than buttons stand here in place of them. */
  readonly bar: Type<unknown> | null = null;
  readonly mode: Mode | null = null;
  readonly side: Signal<readonly Side[]> = signal([]);
  readonly sideAt = signal(0);
  /** The command that gives the same as the page; '': there is none. */
  readonly command: Signal<string> = signal('');
  constructor(readonly injector: Injector) {}
  /** Set when a page of it came to the front for the first time. */
  begun = false;
  /** What the last line of the window says when a page has no words of its own; null: it stays as it is. */
  usual(): string | null {
    return null;
  }
  /** Finds the files of its kind for the left pane. */
  look(): unknown {
    return null;
  }
  /** The first page, when nothing is open. */
  abstract home(): void;
  /** true: it was of this use and is open now. */
  abstract openFile(at: Place): Promise<boolean>;
  menu(): readonly MenuItem[] {
    return [];
  }
  files(): readonly MenuItem[] {
    return [];
  }
  /** What its open file is searched as with patterns; null: not at all. */
  searchedAs(): As | null {
    return null;
  }
  /** Goes to a place that was found so. */
  showHit(_h: PatternHit): unknown {
    return null;
  }
  /** What it can do with files that were brought in, besides showing them. */
  takes(): { readonly word: string; readonly run: (files: readonly Place[]) => unknown } | null {
    return null;
  }
  /** Whether a file of this computer with that name is one for this use; null: the question makes no sense here. */
  readonly own: ((name: string) => boolean) | null = null;
  /** The drives and folders of this computer stand in its left pane. */
  readonly computer: boolean = true;
  /** What it can make of files and folders of this computer, besides opening them. */
  handles(_of: readonly Picked[]): readonly Handle[] {
    return [];
  }
  find(_text: string): readonly Found[] | Promise<readonly Found[]> {
    return [];
  }
  key(_e: KeyboardEvent): boolean {
    return false;
  }
}
/** Pages that are the same in every app say themselves what stands beside them, when the app says nothing. */
export function besides(p: Page | null, own: readonly Side[]): readonly Side[] {
  if (own.length) return own;
  const f = p?.inputs['f'] as { sides?: (p: Page) => readonly Side[] } | undefined;
  return p && typeof f?.sides === 'function' ? f.sides(p) : own;
}
