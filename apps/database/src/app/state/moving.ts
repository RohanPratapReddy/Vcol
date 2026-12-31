import { Injectable, computed, inject, signal } from '@angular/core';
import { Prefs } from './prefs';
import { Edge, TableTab, Workspace } from './workspace';

/** What is being moved: the list at the side, or a table. */
export type Moved = { readonly what: 'list'; readonly name: string } | { readonly what: 'table'; readonly name: string; readonly tab: TableTab };

const FAR_ENOUGH = 6; // pixels: less than that is a click

/** Dragging a pane to another place. The menu of each pane does the same without a mouse. */
@Injectable({ providedIn: 'root' })
export class Moving {
  private readonly work = inject(Workspace);
  private readonly prefs = inject(Prefs);
  readonly now = signal<Moved | null>(null);
  readonly edge = signal<Edge | null>(null);
  readonly at = signal<readonly [x: number, y: number]>([0, 0]);
  readonly edges = computed<readonly Edge[]>(() => (this.now()?.what === 'list' ? ['left', 'right'] : ['left', 'right', 'top', 'bottom']));
  /** The element that the places lie over. */
  place: HTMLElement | null = null;

  start(e: PointerEvent, what: Moved): void {
    if (e.button || !e.isPrimary) return;
    const from = e.currentTarget as HTMLElement;
    const [x, y] = [e.clientX, e.clientY];
    const move = (m: PointerEvent): void => {
      if (m.pointerId !== e.pointerId) return;
      if (!this.now()) {
        if (Math.hypot(m.clientX - x, m.clientY - y) < FAR_ENOUGH) return;
        from.setPointerCapture(e.pointerId);
        this.now.set(what);
      }
      this.at.set([m.clientX, m.clientY]);
      this.edge.set(this.edgeAt(m.clientX, m.clientY));
    };
    const end = (drop: boolean): void => {
      removeEventListener('pointermove', move);
      removeEventListener('pointerup', up);
      removeEventListener('pointercancel', off);
      removeEventListener('keydown', key, true);
      const edge = this.edge();
      if (!this.now()) return;
      // the click that follows was not meant
      const swallow = (c: Event): void => (c.stopPropagation(), c.preventDefault());
      addEventListener('click', swallow, { capture: true, once: true });
      setTimeout(() => removeEventListener('click', swallow, true));
      this.now.set(null);
      this.edge.set(null);
      if (drop && edge) this.put(what, edge);
    };
    const up = (): void => end(true);
    const off = (): void => end(false);
    const key = (k: KeyboardEvent): void => {
      if (k.key !== 'Escape' || !this.now()) return;
      k.preventDefault();
      k.stopPropagation();
      end(false);
    };
    addEventListener('pointermove', move);
    addEventListener('pointerup', up);
    addEventListener('pointercancel', off);
    addEventListener('keydown', key, true);
  }

  put(what: Moved, edge: Edge): void {
    if (what.what === 'table') this.work.put(what.tab, edge);
    else if (edge === 'left' || edge === 'right') this.prefs.at.set(edge);
  }

  /** The nearest of the edges, when the pointer is in the outer third. */
  private edgeAt(x: number, y: number): Edge | null {
    const r = this.place?.getBoundingClientRect();
    if (!r || x < r.left || x > r.right || y < r.top || y > r.bottom) return null;
    const far: Record<Edge, number> = { left: (x - r.left) / r.width, right: (r.right - x) / r.width, top: (y - r.top) / r.height, bottom: (r.bottom - y) / r.height };
    const best = this.edges().reduce((a, b) => (far[b] < far[a] ? b : a));
    return far[best] <= 1 / 3 ? best : null;
  }
}
