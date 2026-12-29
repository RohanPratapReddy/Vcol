import type { Shown } from '../data/format';
import type { GridColumn } from '../data/schema';

export const ROW = 33;
const HEAD = 34;
/** The column with the row numbers; long numbers make it wider. */
const GUTTER = 48;
/** Browsers stop making elements taller somewhere above 16 million pixels; beyond this the scroll bar is scaled. */
const TALLEST = 8_000_000;
const NARROWEST = 48;
const WIDEST = 1200;

const WIDTHS: Readonly<Record<GridColumn['kind'], number>> = {
  whole: 140, number: 150, bool: 110, date: 170, text: 200, json: 240, bytes: 120, other: 160,
};

export interface GridHooks {
  /** What stands in a cell; undefined: not here yet. */
  cell(row: number, column: number): Shown | undefined;
  /** These rows are on the screen now. */
  seen(first: number, count: number): void;
  choose(row: number, column: number): void;
  open(row: number, column: number): void;
  copy(row: number, column: number): void;
}

interface Slot {
  readonly el: HTMLElement;
  text: string;
  look: string;
}

interface Line {
  readonly no: number;
  readonly el: HTMLElement;
  readonly number: HTMLElement;
  readonly slots: Slot[];
  row: number;
  layout: number;
  used: number;
}

const div = (name: string, role?: string): HTMLElement => {
  const e = document.createElement('div');
  e.className = name;
  if (role) e.setAttribute('role', role);
  return e;
};

/**
 * Draws a table of any size. Only the rows and columns on the screen exist as elements, and they are used again and again.
 *
 * `top` is the truth about the place, in pixels of the whole table. Up to TALLEST it is the place of the scroll bar; above, the bar is
 * scaled and the wheel moves `top` itself, so that one notch stays one notch in a table with a hundred million rows.
 */
export class GridView {
  private readonly scroller = div('grid-scroll');
  private readonly space = div('grid-space');
  private readonly sheet = div('grid-sheet');
  private readonly head = div('grid-head', 'row');
  private readonly body = div('grid-body', 'rowgroup');
  private readonly stack = div('grid-rows', 'presentation');
  private readonly lines: Line[] = [];
  private readonly size: ResizeObserver;

  private columns: readonly GridColumn[] = [];
  private widths: number[] = [];
  private lefts: number[] = [0];
  private rows = 0;
  private gutter = GUTTER;
  private top = 0;
  private placed = 0;
  private frame = 0;
  private layout = 0;
  private headLayout = -1;
  private at: { row: number; column: number } | null = null;

  constructor(
    private readonly host: HTMLElement,
    private readonly hooks: GridHooks,
    private readonly id: string,
    /** The row to begin with, once there are rows. */
    private begin = 0,
  ) {
    host.setAttribute('role', 'grid');
    host.setAttribute('aria-readonly', 'true');
    host.tabIndex = 0;
    this.scroller.tabIndex = -1;
    this.scroller.setAttribute('role', 'presentation');
    this.space.setAttribute('role', 'presentation');
    this.sheet.setAttribute('role', 'presentation');
    this.body.append(this.stack);
    this.sheet.append(this.head, this.body);
    this.space.append(this.sheet);
    this.scroller.append(this.space);
    host.append(this.scroller);

    this.scroller.addEventListener('scroll', this.onScroll, { passive: true });
    this.scroller.addEventListener('wheel', this.onWheel, { passive: false });
    this.body.addEventListener('click', this.onClick);
    this.body.addEventListener('dblclick', this.onDouble);
    this.head.addEventListener('pointerdown', this.onGrip);
    host.addEventListener('keydown', this.onKey);
    this.size = new ResizeObserver(() => {
      this.measure();
      this.soon();
    });
    this.size.observe(this.scroller);
  }

  end(): void {
    this.size.disconnect();
    cancelAnimationFrame(this.frame);
    this.host.removeEventListener('keydown', this.onKey);
    this.scroller.remove();
  }

  setColumns(columns: readonly GridColumn[]): void {
    const same = columns.length === this.columns.length && columns.every((c, k) => c.name === this.columns[k]!.name && c.type === this.columns[k]!.type);
    if (same) return;
    const known = new Map(this.columns.map((c, k) => [c.name, this.widths[k]!]));
    this.columns = columns;
    // the name and its type stand beside each other in the heading: about 8 pixels a letter
    this.widths = columns.map((c) => known.get(c.name) ?? Math.min(360, Math.max(WIDTHS[c.kind], 44 + 8 * (c.name.length + c.type.length + (c.key ? 5 : 0)))));
    this.host.setAttribute('aria-colcount', String(columns.length + 1));
    this.lay();
  }

  setRows(rows: number): void {
    if (rows === this.rows) return;
    this.rows = rows;
    this.host.setAttribute('aria-rowcount', String(rows + 1));
    const gutter = String(rows).length > 4 ? 22 + 8 * String(rows).length : GUTTER;
    if (gutter !== this.gutter) {
      this.gutter = gutter;
      this.lay();
    }
    if (rows && this.begin) {
      this.top = this.begin * ROW;
      this.begin = 0;
    }
    this.measure();
    this.soon();
  }

  setChosen(at: { row: number; column: number } | null): void {
    this.at = at;
    if (!at) this.host.removeAttribute('aria-activedescendant');
    this.soon();
  }

  /** Draws with the next picture, however often it is asked. */
  soon(): void {
    this.frame ||= requestAnimationFrame(() => {
      this.frame = 0;
      this.draw();
    });
  }

  toTop(): void {
    this.begin = 0;
    this.go(0);
    this.scroller.scrollLeft = 0;
  }

  byScreen(n: number): void {
    this.go(this.top + n * Math.max(ROW, Math.floor(this.room / ROW - 1) * ROW));
  }

  /* ---- places */

  private get whole(): number {
    return this.rows * ROW;
  }

  private get scaled(): boolean {
    return this.whole > TALLEST;
  }

  /** Height for the rows. */
  private get room(): number {
    return Math.max(0, this.scroller.clientHeight - HEAD);
  }

  private get lowest(): number {
    return Math.max(0, this.whole - this.room);
  }

  private lay(): void {
    this.lefts = [0];
    for (const w of this.widths) this.lefts.push(this.lefts[this.lefts.length - 1]! + w);
    this.space.style.width = `${this.gutter + this.lefts[this.lefts.length - 1]!}px`;
    this.host.style.setProperty('--gutter', `${this.gutter}px`);
    this.layout++;
    this.soon();
  }

  private measure(): void {
    this.space.style.height = `${Math.min(this.whole, TALLEST) + HEAD}px`;
    this.sheet.style.height = `${this.scroller.clientHeight}px`;
    this.go(this.top);
  }

  private go(top: number): void {
    this.top = Math.max(0, Math.min(this.lowest, top));
    const s = this.scroller;
    const most = s.scrollHeight - s.clientHeight;
    s.scrollTop = this.scaled ? (this.lowest ? (this.top / this.lowest) * most : 0) : this.top;
    this.placed = s.scrollTop; // the browser rounds it
    this.soon();
  }

  private readonly onScroll = (): void => {
    const s = this.scroller;
    if (Math.abs(s.scrollTop - this.placed) > 0.5) {
      this.placed = s.scrollTop;
      const most = s.scrollHeight - s.clientHeight;
      this.top = this.scaled ? (most ? (s.scrollTop / most) * this.lowest : 0) : s.scrollTop;
    }
    this.soon();
  };

  private readonly onWheel = (e: WheelEvent): void => {
    if (!this.scaled || e.ctrlKey || e.shiftKey || !e.deltaY) return;
    e.preventDefault();
    const unit = e.deltaMode === WheelEvent.DOM_DELTA_LINE ? ROW : e.deltaMode === WheelEvent.DOM_DELTA_PAGE ? this.room : 1;
    this.go(this.top + e.deltaY * unit);
    this.scroller.scrollLeft += e.deltaX * unit;
  };

  /* ---- drawing */

  /** The first column whose right edge lies behind x. */
  private columnAt(x: number): number {
    let low = 0;
    let high = this.columns.length;
    while (low < high) {
      const mid = (low + high) >> 1;
      if (this.lefts[mid + 1]! <= x) low = mid + 1;
      else high = mid;
    }
    return low;
  }

  private draw(): void {
    const s = this.scroller;
    if (!s.clientHeight) return; // hidden
    const left = s.scrollLeft;
    const c0 = Math.min(this.columnAt(left), Math.max(0, this.columns.length - 1));
    const c1 = Math.min(this.columns.length, this.columnAt(left + s.clientWidth - this.gutter) + 1);
    const layout = this.layout * 100_000 + c0; // as long as it is the same, all slots stay where they are
    this.drawHead(c0, c1, layout);

    this.top = Math.min(this.top, this.lowest);
    const first = Math.floor(this.top / ROW);
    const shift = this.top - first * ROW;
    const n = Math.min(this.rows - first, Math.ceil((this.room + shift) / ROW));
    while (this.lines.length < n) this.lines.push(this.addLine());
    this.stack.style.transform = `translateY(${-shift}px)`;

    let active = '';
    for (let k = 0; k < this.lines.length; k++) {
      const line = this.lines[k]!;
      if (k >= n) {
        if (!line.el.hidden) line.el.hidden = true;
        line.row = -1;
        continue;
      }
      const row = first + k;
      if (line.el.hidden) line.el.hidden = false;
      if (line.row !== row) {
        line.row = row;
        line.number.textContent = String(row + 1); // rows count from 0 in the engine and from 1 on the screen: only here
        line.el.setAttribute('aria-rowindex', String(row + 2));
      }
      const mine = this.at?.row === row;
      line.el.classList.toggle('chosen', mine);
      this.drawLine(line, row, c0, c1, layout);
      if (mine) {
        const slot = line.slots[this.at!.column - c0];
        if (slot && this.at!.column < c1) active = slot.el.id;
      }
    }
    if (active) this.host.setAttribute('aria-activedescendant', active);
    else this.host.removeAttribute('aria-activedescendant');
    this.hooks.seen(first, Math.max(0, n));
  }

  private drawLine(line: Line, row: number, c0: number, c1: number, layout: number): void {
    const n = c1 - c0;
    while (line.slots.length < n) {
      const el = div('grid-cell', 'gridcell');
      el.id = `${this.id}-${line.no}-${line.slots.length}`;
      line.el.append(el);
      line.slots.push({ el, text: '', look: '' });
    }
    if (line.layout !== layout || line.used !== n) {
      for (let k = 0; k < line.slots.length; k++) {
        const el = line.slots[k]!.el;
        el.hidden = k >= n;
        if (k >= n) continue;
        el.style.left = `${this.gutter + this.lefts[c0 + k]!}px`;
        el.style.width = `${this.widths[c0 + k]!}px`;
        el.setAttribute('aria-colindex', String(c0 + k + 2));
      }
      line.layout = layout;
      line.used = n;
    }
    for (let k = 0; k < n; k++) {
      const slot = line.slots[k]!;
      const shown = this.hooks.cell(row, c0 + k);
      const text = shown?.text ?? '';
      let look = shown?.look ?? 'wait';
      if (this.at && this.at.row === row && this.at.column === c0 + k) look += ' at';
      if (slot.text !== text) slot.el.textContent = slot.text = text;
      if (slot.look !== look) {
        slot.look = look;
        slot.el.className = `grid-cell ${look}`;
      }
    }
  }

  private addLine(): Line {
    const el = div('grid-row', 'row');
    const number = div('grid-number', 'rowheader');
    number.setAttribute('aria-colindex', '1');
    el.append(number);
    this.stack.append(el);
    return { no: this.lines.length, el, number, slots: [], row: -1, layout: -1, used: -1 };
  }

  private drawHead(c0: number, c1: number, layout: number): void {
    const key = layout * 1000 + (c1 - c0);
    if (this.headLayout === key) return;
    this.headLayout = key;
    const corner = div('grid-number', 'columnheader');
    corner.setAttribute('aria-label', 'Row');
    const cells = [corner];
    for (let k = c0; k < c1; k++) {
      const c = this.columns[k]!;
      const el = div('grid-name', 'columnheader');
      el.setAttribute('aria-colindex', String(k + 2));
      el.style.left = `${this.gutter + this.lefts[k]!}px`;
      el.style.width = `${this.widths[k]!}px`;
      const name = document.createElement('b');
      name.textContent = c.name;
      const type = document.createElement('span');
      type.textContent = c.key ? `${c.type}, key` : c.type;
      const grip = div('grid-grip');
      grip.dataset['column'] = String(k);
      el.title = `${c.name} ${type.textContent}`;
      el.append(name, type, grip);
      cells.push(el);
    }
    this.head.replaceChildren(...cells);
  }

  /* ---- mouse and keys */

  private placeOf(e: MouseEvent): { row: number; column: number } | null {
    const box = this.body.getBoundingClientRect();
    const row = Math.floor((this.top + e.clientY - box.top) / ROW);
    const x = e.clientX - this.scroller.getBoundingClientRect().left - this.gutter;
    if (row < 0 || row >= this.rows || !this.columns.length) return null;
    const column = x < 0 ? (this.at?.column ?? 0) : this.columnAt(x + this.scroller.scrollLeft);
    return column < this.columns.length ? { row, column } : null;
  }

  private readonly onClick = (e: MouseEvent): void => {
    const p = this.placeOf(e);
    this.host.focus({ preventScroll: true });
    if (p) this.hooks.choose(p.row, p.column);
  };

  private readonly onDouble = (e: MouseEvent): void => {
    const p = this.placeOf(e);
    if (p) this.hooks.open(p.row, p.column);
  };

  private readonly onGrip = (e: PointerEvent): void => {
    const grip = e.target as HTMLElement;
    const column = Number(grip.dataset['column'] ?? -1);
    if (column < 0 || e.button) return;
    e.preventDefault();
    const from = e.clientX;
    const was = this.widths[column]!;
    // the heading is drawn anew while it is dragged, so the listeners are on the window
    const move = (m: PointerEvent): void => {
      this.widths[column] = Math.round(Math.max(NARROWEST, Math.min(WIDEST, was + m.clientX - from)));
      this.lay();
    };
    const up = (): void => {
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', up);
      window.removeEventListener('pointercancel', up);
    };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', up);
    window.addEventListener('pointercancel', up);
  };

  private readonly onKey = (e: KeyboardEvent): void => {
    if (!this.rows || !this.columns.length || e.altKey) return;
    const all = e.ctrlKey || e.metaKey;
    let { row, column } = this.at ?? { row: Math.floor(this.top / ROW), column: 0 };
    const screen = Math.max(1, Math.floor(this.room / ROW) - 1);
    const last = this.rows - 1;
    const end = this.columns.length - 1;
    switch (e.key) {
      case 'ArrowDown':
        row = all ? last : this.at ? row + 1 : row;
        break;
      case 'ArrowUp':
        row = all ? 0 : row - 1;
        break;
      case 'ArrowRight':
        column = all ? end : column + 1;
        break;
      case 'ArrowLeft':
        column = all ? 0 : column - 1;
        break;
      case 'PageDown':
        row += screen;
        break;
      case 'PageUp':
        row -= screen;
        break;
      case 'Home':
        column = 0;
        if (all) row = 0;
        break;
      case 'End':
        column = end;
        if (all) row = last;
        break;
      case 'Enter':
        if (!this.at) return;
        this.hooks.open(row, column);
        e.preventDefault();
        return;
      case 'c':
        if (!all || !this.at) return;
        this.hooks.copy(row, column);
        e.preventDefault();
        return;
      default:
        return;
    }
    e.preventDefault();
    row = Math.max(0, Math.min(last, row));
    column = Math.max(0, Math.min(end, column));
    this.show(row, column);
    this.hooks.choose(row, column);
  };

  /** Scrolls only as far as it must. */
  private show(row: number, column: number): void {
    const y = row * ROW;
    if (y < this.top) this.go(y);
    else if (y + ROW > this.top + this.room) this.go(y + ROW - this.room);
    const s = this.scroller;
    const width = s.clientWidth - this.gutter;
    const left = this.lefts[column]!;
    const right = this.lefts[column + 1]!;
    if (left < s.scrollLeft) s.scrollLeft = left;
    else if (right > s.scrollLeft + width) s.scrollLeft = Math.min(left, right - width);
  }
}
