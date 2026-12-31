/** From the numbers of a chart to its places on the screen. No Angular here: paper, pictures and the page use the same. */
import { ChartOf, Drawing, Drawn, unitOf } from './model';
import { Look, Val, asNumber, numberText, oneYear, place } from './values';

export interface Mark {
  readonly d?: string;
  readonly at?: readonly [number, number, number];
  readonly fill?: string;
  readonly line?: string;
  readonly wide?: number;
  readonly dash?: string;
  readonly pale?: boolean;
  /** Which value of the axis, and of the colours, it stands for; -1: none. */
  readonly x: number;
  readonly s: number;
  readonly said?: string;
  readonly soft?: number;
}
export interface Word {
  readonly x: number;
  readonly y: number;
  readonly text: string;
  readonly to?: 'start' | 'middle' | 'end';
  readonly look?: string;
  readonly fill?: string;
}
export interface Plot {
  readonly wide: number;
  readonly high: number;
  readonly grid: string;
  readonly base: string;
  readonly marks: readonly Mark[];
  readonly words: readonly Word[];
  /** Names with their colours, when they do not stand at the marks. */
  readonly names: readonly { readonly name: string; readonly colour: string; readonly pattern: number }[];
  /** For charts along an axis: the middle of each place, and its half width. */
  readonly places: readonly number[];
  readonly half: number;
  readonly lying: boolean;
  readonly box: readonly [number, number, number, number];
}
const COLOURS = ['var(--s1)', 'var(--s4)', 'var(--s3)', 'var(--s2)'] as const;
/** Four colours can be told apart by everybody; the fifth value begins them again with a pattern, never with a colour that looks alike. */
export const colourOf = (k: number): string => COLOURS[k % 4]!;
export const patternOf = (k: number): number => Math.floor(k / 4);
const DASH = ['', '7 4', '2 4', '10 3 2 3'] as const;
const PALE = 'var(--cho)';

const round = (n: number): number => Math.round(n * 10) / 10;
function nice(span: number, parts: number): number {
  if (!(span > 0)) return 1;
  const p = 10 ** Math.floor(Math.log10(span / parts));
  const m = span / parts / p;
  return (m <= 1 ? 1 : m <= 2 ? 2 : m <= 2.5 ? 2.5 : m <= 5 ? 5 : 10) * p;
}
export function scale(low: number, high: number, parts = 4): { readonly from: number; readonly to: number; readonly step: number } {
  if (!(high > low)) high = low + (Math.abs(low) || 1);
  const step = nice(high - low, parts);
  return { from: Math.floor(low / step + 1e-9) * step, to: Math.ceil(high / step - 1e-9) * step, step };
}
const short = (n: number, look: Look, thousands?: boolean): string => {
  if (thousands) return `${numberText(n / 1000, { places: n % 1000 ? 1 : 0 })}k`;
  return numberText(Math.abs(n) < 1e-12 ? 0 : n, { ...look, unit: undefined, places: look.percent ? 0 : Number.isInteger(n) ? 0 : undefined } as Look);
};
const wideOf = (s: string, z = 12): number => s.length * z * 0.56;
const bar = (x: number, y: number, w: number, h: number, end: 'up' | 'down' | 'right' | 'left' | ''): string => {
  const r = Math.min(4, w / 2, h / 2);
  if (!end || r < 0.5) return `M${round(x)},${round(y)}h${round(w)}v${round(h)}h${round(-w)}z`;
  if (end === 'up') return `M${round(x)},${round(y + h)}v${round(-(h - r))}q0,${-r} ${r},${-r}h${round(w - 2 * r)}q${r},0 ${r},${r}v${round(h - r)}z`;
  if (end === 'down') return `M${round(x)},${round(y)}v${round(h - r)}q0,${r} ${r},${r}h${round(w - 2 * r)}q${r},0 ${r},${-r}v${round(-(h - r))}z`;
  if (end === 'right') return `M${round(x)},${round(y)}h${round(w - r)}q${r},0 ${r},${r}v${round(h - 2 * r)}q0,${r} ${-r},${r}h${round(-(w - r))}z`;
  return `M${round(x + w)},${round(y)}h${round(-(w - r))}q${-r},0 ${-r},${r}v${round(h - 2 * r)}q0,${r} ${r},${r}h${round(w - r)}z`;
};
export interface PlotAsk {
  readonly of: Drawing;
  readonly part?: Drawing | null;
  readonly chart: ChartOf;
  readonly drawn?: Drawn;
  readonly look?: Look;
  readonly wide: number;
  readonly high: number;
  /** The place in the palette of a value, from 0. */
  readonly colour: (name: Val, k: number) => number;
  /** Chosen: everything else is pale. */
  readonly chosen?: ReadonlySet<string>;
}
interface Line {
  readonly name: Val;
  readonly values: readonly number[];
}
/** Values as the settings of the drawing want them: added up, or as shares. */
export function linesOf(d: Drawing, o: Drawn = {}): readonly Line[] {
  let all: Line[] = (d.series ?? []).map((s) => ({ name: s.name, values: s.values.map(asNumber) }));
  if (o.gap === 'zero') all = all.map((s) => ({ ...s, values: s.values.map((v) => (Number.isNaN(v) ? 0 : v)) }));
  if (o.running) all = all.map((s) => {
    let sum = 0;
    return { ...s, values: s.values.map((v) => (sum += Number.isNaN(v) ? 0 : v)) };
  });
  if (o.shares) {
    const whole = all.flatMap((s) => s.values).reduce((a, v) => a + (Number.isNaN(v) ? 0 : v), 0);
    const at = (k: number): number => (o.shares === 'all' ? whole : all.reduce((a, s) => a + (Number.isNaN(s.values[k]!) ? 0 : s.values[k]!), 0));
    all = all.map((s) => ({ ...s, values: s.values.map((v, k) => (at(k) ? v / at(k) : NaN)) }));
  }
  return all;
}
/** Slope and beginning of the straight line through the points. */
export function trendOf(v: readonly number[]): { readonly by: number; readonly at: number } | null {
  const p = v.map((y, x) => [x, y] as const).filter(([, y]) => !Number.isNaN(y));
  if (p.length < 2) return null;
  const n = p.length;
  const mx = p.reduce((a, [x]) => a + x, 0) / n;
  const my = p.reduce((a, [, y]) => a + y, 0) / n;
  const by = p.reduce((a, [x, y]) => a + (x - mx) * (y - my), 0) / p.reduce((a, [x]) => a + (x - mx) ** 2, 0);
  return { by, at: my - by * mx };
}
export const meanOf = (v: readonly number[]): number => {
  const l = v.filter((x) => !Number.isNaN(x));
  return l.reduce((a, b) => a + b, 0) / l.length;
};
export function medianOf(v: readonly number[]): number {
  const l = v.filter((x) => !Number.isNaN(x)).sort((a, b) => a - b);
  return l.length ? (l[(l.length - 1) >> 1]! + l[l.length >> 1]!) / 2 : NaN;
}

export function plot(a: PlotAsk): Plot {
  const { of: d, wide: W, high: H } = a;
  const o = a.drawn ?? {};
  const look: Look = o.shares ? { percent: true, places: 0 } : { ...a.look, ...o.look };
  const kind = a.chart.kind;
  const marks: Mark[] = [];
  const words: Word[] = [];
  let names: { name: string; colour: string; pattern: number }[] = [];
  let grid = '';
  let base = '';
  let places: number[] = [];
  let half = 0;
  const unit = unitOf(a.chart.x);
  const xs = d.x?.values ?? [];
  const one = oneYear(xs);
  const label = (v: Val): string => place(v, unit, one);
  const lines = linesOf(d, o);
  const part = a.part ? linesOf(a.part, o) : null;
  const say = (v: number): string => `${numberText(v, look)}${look.unit ? ` ${look.unit.trim()}` : ''}`;
  const many = lines.length > 1 || !!a.chart.series;
  const seriesWord = (v: Val): string => (v === null ? 'empty' : place(v, unitOf(a.chart.series)));
  const isPale = (x: Val, s: Val | undefined): boolean => !!a.chosen?.size && !a.chosen.has(JSON.stringify(x)) && !(s !== undefined && a.chosen.has(JSON.stringify(s)));
  const done = (lying = false, box: readonly [number, number, number, number] = [0, 0, W, H]): Plot => ({ wide: W, high: H, grid, base, marks, words, names, places, half, lying, box });

  if (kind === 'pie') {
    const v = lines[0]?.values ?? [];
    const all = v.reduce((s, x) => s + Math.max(0, x || 0), 0);
    const r = Math.max(20, Math.min(H / 2 - 10, W / 2 - 96));
    const [cx, cy] = [W / 2, H / 2];
    let at = -Math.PI / 2;
    v.forEach((x, k) => {
      if (!(x > 0)) return;
      const to = at + (2 * Math.PI * x) / all;
      const p = (t: number): string => `${round(cx + r * Math.cos(t))},${round(cy + r * Math.sin(t))}`;
      const c = a.colour(xs[k]!, k);
      marks.push({ d: x === all ? `M${cx - r},${cy}a${r},${r} 0 1,0 ${2 * r},0a${r},${r} 0 1,0 ${-2 * r},0z` : `M${cx},${cy}L${p(at)}A${r},${r} 0 ${to - at > Math.PI ? 1 : 0},1 ${p(to)}z`, fill: colourOf(c), line: 'var(--surf)', wide: 2, x: k, s: -1, said: `${label(xs[k]!)}: ${say(x)}, ${numberText(x / all, { percent: true, places: 1 })}`, pale: isPale(xs[k]!, undefined) });
      const m = (at + to) / 2;
      if (x / all > 0.02) words.push({ x: cx + (r + 12) * Math.cos(m), y: cy + (r + 12) * Math.sin(m) + 4, text: `${label(xs[k]!)} ${numberText(x / all, { percent: true, places: 0 })}`, to: Math.cos(m) > 0 ? 'start' : 'end' });
      at = to;
    });
    return done();
  }
  if (kind === 'treemap') {
    const v = (lines[0]?.values ?? []).map((x, k) => ({ x: Math.max(0, x || 0), k })).filter((q) => q.x > 0).sort((p, q) => q.x - p.x);
    // slices along the shorter side, each as square as it gets
    let [x, y, w, h] = [0, 0, W, H];
    let rest = v.reduce((s, q) => s + q.x, 0);
    const whole = rest;
    let k = 0;
    while (k < v.length && w > 1 && h > 1) {
      const side = Math.min(w, h);
      const area = (w * h) / rest;
      let n = 1;
      let sum = v[k]!.x;
      const worst = (m: number, s: number): number => Math.max(...v.slice(k, k + m).map((q) => Math.max((side * side * q.x * area) / (s * area) ** 2, (s * area) ** 2 / (side * side * q.x * area))));
      while (k + n < v.length && worst(n + 1, sum + v[k + n]!.x) <= worst(n, sum)) sum += v[k + n++]!.x;
      const thick = (sum * area) / side;
      let at = 0;
      for (const q of v.slice(k, k + n)) {
        const len = (q.x * area) / thick;
        const [bx, by, bw, bh] = w < h ? [x + at, y, len, thick] : [x, y + at, thick, len];
        marks.push({ d: bar(bx + 1, by + 1, Math.max(0, bw - 2), Math.max(0, bh - 2), ''), fill: 'var(--s1)', soft: 0.18 + 0.4 * (q.x / v[0]!.x), x: q.k, s: -1, said: `${label(xs[q.k]!)}: ${say(q.x)}, ${numberText(q.x / whole, { percent: true, places: 1 })}`, pale: isPale(xs[q.k]!, undefined) });
        const t = label(xs[q.k]!);
        if (bw > wideOf(t) + 12 && bh > 22) words.push({ x: bx + 8, y: by + 18, text: t });
        if (bw > wideOf(say(q.x)) + 12 && bh > 42) words.push({ x: bx + 8, y: by + 35, text: say(q.x), look: 'pale' });
        at += len;
      }
      if (w < h) (y += thick), (h -= thick);
      else (x += thick), (w -= thick);
      rest -= sum;
      k += n;
    }
    return done();
  }
  if (kind === 'radar') {
    const all = lines.flatMap((s) => s.values).filter((v) => !Number.isNaN(v));
    const top = scale(0, Math.max(0, ...all), 3).to;
    const r = Math.max(20, Math.min(H / 2 - 24, W / 2 - (many ? 110 : 60)));
    const [cx, cy] = [W / 2, H / 2];
    const at = (k: number, v: number): string => {
      const t = -Math.PI / 2 + (2 * Math.PI * k) / xs.length;
      return `${round(cx + (r * v * Math.cos(t)) / top)},${round(cy + (r * v * Math.sin(t)) / top)}`;
    };
    for (const f of [1 / 3, 2 / 3, 1]) grid += `M${xs.map((_, k) => at(k, top * f)).join('L')}z`;
    xs.forEach((v, k) => {
      const t = -Math.PI / 2 + (2 * Math.PI * k) / xs.length;
      words.push({ x: cx + (r + 14) * Math.cos(t), y: cy + (r + 14) * Math.sin(t) + 4, text: label(v), to: Math.abs(Math.cos(t)) < 0.2 ? 'middle' : Math.cos(t) > 0 ? 'start' : 'end', look: 'pale' });
    });
    lines.forEach((s, n) => {
      const c = many ? a.colour(s.name, n) : 0;
      marks.push({ d: `M${s.values.map((v, k) => at(k, v || 0)).join('L')}z`, line: colourOf(c), dash: DASH[patternOf(c) % 4], wide: 2, x: -1, s: n });
      s.values.forEach((v, k) => {
        const [x, y] = at(k, v || 0).split(',').map(Number);
        marks.push({ at: [x!, y!, 4], fill: colourOf(c), line: 'var(--surf)', wide: 2, x: k, s: n, said: `${many ? `${seriesWord(s.name)}, ` : ''}${label(xs[k]!)}: ${say(v)}` });
      });
    });
    if (many) names = lines.map((s, n) => ({ name: seriesWord(s.name), colour: colourOf(a.colour(s.name, n)), pattern: patternOf(a.colour(s.name, n)) }));
    return done();
  }
  if (kind === 'heatmap') {
    const left = Math.min(130, 12 + Math.max(20, ...lines.map((s) => wideOf(seriesWord(s.name), 13))));
    const cw = (W - left) / Math.max(1, xs.length);
    const ch = Math.min(30, (H - 24) / Math.max(1, lines.length));
    const all = lines.flatMap((s) => s.values).filter((v) => !Number.isNaN(v));
    const [lo, hi] = [Math.min(...all), Math.max(...all)];
    const every = Math.max(1, Math.ceil((Math.max(...xs.map((v) => wideOf(label(v)))) + 8) / cw));
    xs.forEach((v, k) => k % every === 0 && words.push({ x: left + (k + 0.5) * cw, y: 13, text: label(v), to: 'middle', look: 'pale' }));
    lines.forEach((s, n) => {
      words.push({ x: 0, y: 24 + (n + 0.5) * ch + 4, text: seriesWord(s.name) });
      s.values.forEach((v, k) => {
        if (Number.isNaN(v)) return;
        const t = hi > lo ? (v - lo) / (hi - lo) : 0.5;
        marks.push({ d: bar(left + k * cw + 1, 24 + n * ch + 1, Math.max(1, cw - 2), ch - 2, ''), fill: 'var(--s1)', soft: 0.12 + 0.78 * t, x: k, s: n, said: `${seriesWord(s.name)}, ${label(xs[k]!)}: ${say(v)}`, pale: isPale(xs[k]!, s.name) });
        if (o.ends === false || (cw > wideOf(say(v)) + 6 && ch >= 20 && xs.length <= 14 && !look.unit)) words.push({ x: left + (k + 0.5) * cw, y: 24 + (n + 0.5) * ch + 4, text: numberText(v, look), to: 'middle', look: t > 0.55 ? 'onmark' : '' });
      });
    });
    return done();
  }
  if (kind === 'bar' || kind === 'funnel') {
    const tall = 34;
    const left = Math.min(W * 0.35, 14 + Math.max(20, ...xs.map((v) => wideOf(label(v), 13))));
    const all = [...lines, ...(part ?? [])].flatMap((s) => s.values).filter((v) => !Number.isNaN(v));
    const [low, high] = [Math.min(0, ...all), Math.max(0, ...all, o.goal ?? 0)];
    const room = 14 + Math.max(0, ...all.map((v) => wideOf(numberText(v, look), 13)));
    const n = lines.length;
    const each = Math.min(tall + (n - 1) * 16, H / Math.max(1, xs.length));
    const thick = Math.max(3, Math.min(24, (each - 10) / n - (n > 1 ? 2 : 0)));
    const sx = (v: number): number => left + ((W - left - room) * (v - low)) / (high - low || 1);
    xs.forEach((v, k) => {
      const y = k * each + (each - n * (thick + (n > 1 ? 2 : 0))) / 2;
      words.push({ x: 0, y: k * each + each / 2 + 5, text: label(v), look: 'name' });
      places.push(k * each + each / 2);
      lines.forEach((s, m) => {
        const z = s.values[k]!;
        if (Number.isNaN(z)) return;
        const yy = y + m * (thick + 2);
        const c = many ? a.colour(s.name, m) : 0;
        const p = part ? (part[m]?.values[k] ?? 0) || 0 : null;
        const draw = (q: number, fill: string, pale = false, said?: string): void => void marks.push({ d: bar(Math.min(sx(0), sx(q)), yy, Math.abs(sx(q) - sx(0)), thick, q < 0 ? 'left' : 'right'), fill, x: k, s: m, said, pale });
        const text = `${many ? `${seriesWord(s.name)}, ` : ''}${label(v)}: ${say(z)}`;
        if (p !== null) (draw(z, PALE, false, text), p && draw(p, colourOf(c), false, `${text}, of that ${say(p)}`));
        else draw(z, isPale(v, s.name) ? PALE : colourOf(c), false, text);
        if (thick >= 11) words.push({ x: Math.max(sx(0), sx(p ?? z)) + 8, y: yy + thick / 2 + 5, text: numberText(p ?? z, look), look: 'num' });
      });
    });
    half = each / 2;
    base = `M${round(sx(0)) - 0.5},0V${round(xs.length * each)}`;
    if (o.goal !== undefined) marks.push({ d: `M${round(sx(o.goal))},0V${round(xs.length * each)}`, line: 'var(--ink)', dash: '4 3', wide: 1.5, x: -1, s: -1, said: `goal ${say(o.goal)}` });
    if (many) names = lines.map((s, m) => ({ name: seriesWord(s.name), colour: colourOf(a.colour(s.name, m)), pattern: patternOf(a.colour(s.name, m)) }));
    return done(true, [left, 0, W - room, xs.length * each]);
  }

  // everything that stands on a grid with an axis at the left
  const boxes = d.boxes ?? [];
  const points = d.points ?? [];
  const isPoint = kind === 'scatter' || kind === 'bubble';
  const stacked = kind === 'stacked' || (kind === 'area' && many);
  const n = kind === 'box' ? boxes.length : kind === 'histogram' ? (d.counts?.length ?? 0) : xs.length;
  let low = 0;
  let high = 0;
  const take = (v: number): void => {
    if (Number.isNaN(v)) return;
    low = Math.min(low, v);
    high = Math.max(high, v);
  };
  if (isPoint) {
    const ys = points.map((p) => asNumber(p[1])).filter((v) => !Number.isNaN(v));
    low = Math.min(...ys);
    high = Math.max(...ys);
    if (low > 0 && low < high / 2) low = 0;
  } else if (kind === 'box') {
    const all = boxes.flatMap((b) => [asNumber(b[1]), asNumber(b[5])]);
    low = Math.min(0, ...all);
    high = Math.max(...all);
  } else if (kind === 'histogram') high = Math.max(0, ...(d.counts ?? []));
  else if (kind === 'waterfall') (d.steps ?? []).forEach(([p, q]) => (take(p), take(q)));
  else if (stacked) xs.forEach((_, k) => (take(lines.reduce((s, l) => s + Math.max(0, l.values[k] || 0), 0)), take(lines.reduce((s, l) => s + Math.min(0, l.values[k] || 0), 0))));
  else {
    lines.forEach((l) => l.values.forEach(take));
    if (o.zero === false && kind === 'line') {
      low = Math.min(...lines.flatMap((l) => l.values).filter((v) => !Number.isNaN(v)));
      high = Math.max(...lines.flatMap((l) => l.values).filter((v) => !Number.isNaN(v)));
    }
  }
  if (o.goal !== undefined) take(o.goal);
  if (o.band) o.band.forEach(take);
  const s = scale(o.from ?? low, o.to ?? high, H < 150 ? 2 : 4);
  const from = o.from ?? s.from;
  const to = o.to ?? s.to;
  const steps: number[] = [];
  for (let v = s.from; v <= to + s.step * 1e-6; v += s.step) if (v >= from - s.step * 1e-6) steps.push(v);
  const left = 10 + Math.max(16, ...steps.map((v) => wideOf(short(v, look, o.thousands))));
  const atEnd = many && !isPoint && (kind === 'line' || kind === 'area') && (o.names ?? 'end') === 'end' && lines.length <= 8;
  const right = atEnd ? 24 + Math.max(...lines.map((l) => wideOf(seriesWord(l.name), 13))) : o.goal !== undefined || o.mean || o.trend || o.median ? 96 : 10;
  const [x0, x1, y0, y1] = [left, W - right, 10, H - 24];
  const sy = (v: number): number => y1 - ((y1 - y0) * (Math.min(to, Math.max(from, v)) - from)) / (to - from || 1);
  for (const v of steps) {
    if (o.grid !== false && v !== Math.max(from, 0)) grid += `M${x0},${Math.round(sy(v)) + 0.5}H${x1}`;
    words.push({ x: x0 - 8, y: sy(v) + 4, text: short(v, look, o.thousands), to: 'end', look: 'pale' });
  }
  base = `M${x0},${Math.round(sy(Math.max(from, Math.min(to, 0)))) + 0.5}H${x1}`;
  const ahead = kind === 'line' && lines.length === 1 ? (o.ahead ?? 0) : 0;
  const k0 = (x1 - x0) / Math.max(1, n + ahead);
  const sx = (k: number): number => x0 + k0 * (k + 0.5);
  half = k0 / 2;
  if (!isPoint) places = Array.from({ length: n }, (_, k) => sx(k));

  if (isPoint) {
    const X = points.map((p) => (typeof p[0] === 'string' ? Date.parse(`${p[0]}${p[0].length === 10 ? 'T00:00Z' : ''}`) : asNumber(p[0])));
    const [a0, a1] = [Math.min(...X), Math.max(...X)];
    const time = typeof points[0]?.[0] === 'string';
    const q = time ? { from: a0, to: a1, step: (a1 - a0) / 4 || 1 } : scale(a0, a1, Math.max(2, Math.floor((x1 - x0) / 90)));
    const px = (v: number): number => x0 + ((x1 - x0) * (v - q.from)) / (q.to - q.from || 1);
    for (let v = q.from; v <= q.to + q.step * 1e-6; v += q.step) words.push({ x: px(v), y: y1 + 17, text: time ? new Date(v).toISOString().slice(0, 10) : numberText(v, { places: Number.isInteger(q.step) ? 0 : 2 }), to: 'middle', look: 'pale' });
    const zAt = (d.fields ?? []).indexOf('size');
    const sAt = (d.fields ?? []).indexOf('series');
    const most = zAt < 0 ? 1 : Math.max(1e-9, ...points.map((p) => Math.abs(asNumber(p[zAt])) || 0));
    const groups = sAt < 0 ? [] : [...new Set(points.map((p) => p[sAt]!))];
    points.forEach((p, k) => {
      const c = sAt < 0 ? 0 : a.colour(p[sAt]!, groups.indexOf(p[sAt]!));
      marks.push({ at: [round(px(X[k]!)), round(sy(asNumber(p[1]))), zAt < 0 ? 4 : round(4 + 18 * Math.sqrt((Math.abs(asNumber(p[zAt])) || 0) / most))], fill: colourOf(c), soft: zAt < 0 ? undefined : 0.65, line: 'var(--surf)', wide: 1, x: k, s: sAt < 0 ? -1 : groups.indexOf(p[sAt]!), said: (d.names ?? []).map((nm, z) => `${nm} ${typeof p[z] === 'number' ? numberText(p[z] as number) : String(p[z])}`).join(', ') });
    });
    if (sAt >= 0) names = groups.map((g, k) => ({ name: seriesWord(g), colour: colourOf(a.colour(g, k)), pattern: 0 }));
    return done(false, [x0, y0, x1, y1]);
  }
  // the words below, as many as have room
  const text = (k: number): string => (kind === 'box' ? label(boxes[k]![0]!) : kind === 'histogram' ? numberText(d.edges?.[k] ?? 0) : label(xs[k]!));
  const widest = Math.max(1, ...Array.from({ length: Math.min(n, 400) }, (_, k) => wideOf(text(k))));
  const every = Math.max(1, Math.ceil((widest + 10) / k0));
  for (let k = 0; k < n; k += every) words.push({ x: kind === 'histogram' ? sx(k) - k0 / 2 : sx(k), y: y1 + 17, text: text(k), to: 'middle', look: 'pale' });

  if (kind === 'histogram') {
    (d.counts ?? []).forEach((v, k) => v && marks.push({ d: bar(sx(k) - k0 / 2 + 1, sy(v), Math.max(1, k0 - 2), y1 - sy(v), 'up'), fill: 'var(--s1)', x: k, s: -1, said: `${numberText(d.edges![k]!)} to ${numberText(d.edges![k + 1]!)}: ${numberText(v)}` }));
    return done(false, [x0, y0, x1, y1]);
  }
  if (kind === 'box') {
    const w = Math.min(44, k0 * 0.5);
    boxes.forEach((b, k) => {
      const [min, q1, mid, q3, max] = [1, 2, 3, 4, 5].map((z) => sy(asNumber(b[z]))) as [number, number, number, number, number];
      const x = sx(k);
      const said = `${label(b[0]!)}: from ${say(asNumber(b[1]))} to ${say(asNumber(b[5]))}, half of them between ${say(asNumber(b[2]))} and ${say(asNumber(b[4]))}, median ${say(asNumber(b[3]))}`;
      marks.push({ d: `M${round(x)},${round(max)}V${round(q3)}M${round(x)},${round(q1)}V${round(min)}M${round(x - w / 4)},${round(max)}H${round(x + w / 4)}M${round(x - w / 4)},${round(min)}H${round(x + w / 4)}`, line: 'var(--field)', wide: 1.5, x: k, s: -1 });
      marks.push({ d: bar(x - w / 2, q3, w, Math.max(1, q1 - q3), ''), fill: 'var(--s1)', x: k, s: -1, said });
      marks.push({ d: `M${round(x - w / 2)},${round(mid)}H${round(x + w / 2)}`, line: 'var(--surf)', wide: 2, x: k, s: -1 });
    });
    return done(false, [x0, y0, x1, y1]);
  }
  if (o.band) marks.push({ d: bar(x0, sy(o.band[1]), x1 - x0, sy(o.band[0]) - sy(o.band[1]), ''), fill: 'var(--s4)', soft: 0.14, x: -1, s: -1 });
  if (kind === 'waterfall') {
    const w = Math.min(44, k0 * 0.62);
    (d.steps ?? []).forEach(([p, q], k) => {
      marks.push({ d: bar(sx(k) - w / 2, sy(Math.max(p, q)), w, Math.max(1, Math.abs(sy(p) - sy(q))), q >= p ? 'up' : 'down'), fill: q >= p ? 'var(--s1)' : 'var(--s2)', x: k, s: -1, said: `${label(xs[k]!)}: ${q >= p ? '+' : ''}${say(q - p)}, together ${say(q)}` });
      if (k) grid += `M${round(sx(k - 1) + w / 2)},${Math.round(sy(p)) + 0.5}H${round(sx(k) - w / 2)}`;
    });
    return done(false, [x0, y0, x1, y1]);
  }
  if (kind === 'column' || kind === 'stacked') {
    const m = lines.length;
    const w = stacked || m === 1 ? Math.min(44, k0 * 0.62) : Math.max(2, Math.min(24, (k0 * 0.74) / m - 2));
    xs.forEach((v, k) => {
      let [up, down] = [0, 0];
      lines.forEach((l, z) => {
        const q = l.values[k]!;
        if (Number.isNaN(q) || !q) return;
        const c = many ? a.colour(l.name, z) : 0;
        const said = `${many ? `${seriesWord(l.name)}, ` : ''}${label(v)}: ${say(q)}`;
        const start = stacked ? (q > 0 ? up : down) : 0;
        const x = stacked || m === 1 ? sx(k) - w / 2 : sx(k) - (m * (w + 2) - 2) / 2 + z * (w + 2);
        const last = !stacked || z === m - 1;
        const [top, foot] = [sy(Math.max(start, start + q)), sy(Math.min(start, start + q))];
        const p = part ? part[z]?.values[k] || 0 : null;
        const fill = p !== null || isPale(v, l.name) ? PALE : colourOf(c);
        marks.push({ d: bar(x, top, w, Math.max(1, foot - top - (stacked && z ? 2 : 0)), last ? (q > 0 ? 'up' : 'down') : ''), fill, x: k, s: z, said });
        if (p) marks.push({ d: bar(x, sy(start + p), w, Math.max(1, foot - sy(start + p)), last ? 'up' : ''), fill: colourOf(c), x: k, s: z, said: `${said}, of that ${say(p)}` });
        if (o.ends === false && !stacked && w > 18) words.push({ x: x + w / 2, y: top - 5, text: numberText(q, { ...look, places: 0 }), to: 'middle' });
        if (q > 0) up += q;
        else down += q;
      });
    });
    if (many) names = lines.map((l, z) => ({ name: seriesWord(l.name), colour: colourOf(a.colour(l.name, z)), pattern: patternOf(a.colour(l.name, z)) }));
  } else {
    // lines and areas
    const path = (v: readonly number[], at = 0): string => {
      let out = '';
      let on = false;
      v.forEach((q, k) => {
        if (Number.isNaN(q)) on = o.gap === 'join' && on;
        else (out += `${on ? 'L' : 'M'}${round(sx(k + at))},${round(sy(q))}`), (on = true);
      });
      return out;
    };
    const under = xs.map(() => 0);
    const ends: { y: number; at: number; name: string; c: number }[] = [];
    lines.forEach((l, z) => {
      const c = many ? a.colour(l.name, z) : 0;
      const off = part !== null || (!!a.chosen?.size && many && !a.chosen.has(JSON.stringify(l.name)));
      let v = l.values;
      if (stacked) {
        const lo = [...under];
        v = l.values.map((q, k) => (under[k]! += q || 0));
        marks.push({ d: `${path(v)}L${lo.map((q, k) => `${round(sx(k))},${round(sy(q))}`).reverse().join('L')}z`, fill: colourOf(c), line: 'var(--surf)', wide: 1.5, x: -1, s: z, pale: off });
      } else {
        if (kind === 'area' && v.some((q) => !Number.isNaN(q))) {
          const has = v.flatMap((q, k) => (Number.isNaN(q) ? [] : [k]));
          marks.push({ d: `${path(v).replace(/M(?!$)/g, (q, i: number) => (i ? 'L' : q))}L${round(sx(has.at(-1)!))},${round(sy(Math.max(from, 0)))}L${round(sx(has[0]!))},${round(sy(Math.max(from, 0)))}z`, fill: colourOf(c), soft: 0.16, x: -1, s: z });
        }
        marks.push({ d: path(v), line: off ? 'var(--field)' : colourOf(c), dash: DASH[patternOf(c) % 4], wide: 2, x: -1, s: z, soft: off ? 0.5 : undefined });
        const p = part?.[z]?.values;
        if (p) marks.push({ d: path(p), line: colourOf(c), wide: 2.5, x: -1, s: z });
        if (n <= 60) v.forEach((q, k) => {
          // a point between two gaps has no line
          if (!Number.isNaN(q) && (n === 1 || (Number.isNaN(v[k - 1] ?? NaN) && Number.isNaN(v[k + 1] ?? NaN)))) marks.push({ at: [round(sx(k)), round(sy(q)), 4], fill: colourOf(c), line: 'var(--surf)', wide: 2, x: k, s: z });
        });
      }
      const lastAt = l.values.reduce((at, q, k) => (Number.isNaN(q) ? at : k), -1);
      if (atEnd && lastAt >= 0) {
        const y = stacked ? (sy(v[lastAt]!) + sy(v[lastAt]! - (l.values[lastAt] || 0))) / 2 : sy(v[lastAt]!);
        ends.push({ y, at: y, name: seriesWord(l.name), c });
        if (!stacked) marks.push({ at: [round(sx(lastAt)), round(y), 4], fill: off ? 'var(--field)' : colourOf(c), line: 'var(--surf)', wide: 2, x: lastAt, s: z });
      }
    });
    if (lines.length === 1 && !many && n > 3 && n <= 24 && !part && o.ends !== false) {
      // only the largest and the smallest are written at the line
      const v = lines[0]!.values;
      const ok = v.map((q, k) => [q, k] as const).filter(([q]) => !Number.isNaN(q));
      const [hi, lo] = [ok.reduce((p, q) => (q[0] > p[0] ? q : p)), ok.reduce((p, q) => (q[0] < p[0] ? q : p))];
      for (const [q, k] of hi === lo ? [hi] : [hi, lo]) {
        marks.push({ at: [round(sx(k)), round(sy(q)), 4], fill: 'var(--s1)', line: 'var(--surf)', wide: 2, x: k, s: 0 });
        words.push({ x: Math.min(x1 - 30, Math.max(x0 + 34, sx(k))), y: q === hi[0] ? sy(q) - 10 : sy(q) + 20 > y1 ? sy(q) - 10 : sy(q) + 20, text: `${label(xs[k]!)} ${numberText(q, { ...look, places: 0 })}`, to: 'middle', look: 'strong' });
      }
    }
    ends.sort((p, q) => p.y - q.y);
    ends.forEach((e, k) => k && (e.at = Math.max(e.at, ends[k - 1]!.at + 18)));
    const over = (ends.at(-1)?.at ?? 0) - y1;
    if (over > 0) ends.forEach((e) => (e.at -= over));
    for (const e of ends) {
      grid += `M${round(sx(n - 1) + 6)},${round(e.y)}L${x1 + 6},${round(e.at)}`;
      words.push({ x: x1 + 12, y: e.at + 4, text: e.name, look: 'name', fill: stacked ? colourOf(e.c) : undefined });
    }
    if (many && !atEnd && o.names !== 'none') names = lines.map((l, z) => ({ name: seriesWord(l.name), colour: colourOf(a.colour(l.name, z)), pattern: patternOf(a.colour(l.name, z)) }));
  }
  // help lines, for one line or one row of columns
  const v = lines[0]?.values ?? [];
  if (lines.length === 1) {
    const side: { y: number; text: string }[] = [];
    const flat = (q: number, text: string, dash: string): void => {
      marks.push({ d: `M${x0},${round(sy(q))}H${x1}`, line: 'var(--ink)', dash, wide: 1.25, x: -1, s: -1 });
      side.push({ y: sy(q), text });
    };
    if (o.goal !== undefined) flat(o.goal, `goal ${numberText(o.goal, { ...look, places: 0 })}`, '6 3');
    if (o.mean) flat(meanOf(v), `mean ${numberText(meanOf(v), { ...look, places: 0 })}`, '2 3');
    if (o.median) flat(medianOf(v), `median ${numberText(medianOf(v), { ...look, places: 0 })}`, '1 4');
    const t = o.trend || ahead ? trendOf(v) : null;
    if (t && o.trend) {
      marks.push({ d: `M${round(sx(0))},${round(sy(t.at))}L${round(sx(n - 1))},${round(sy(t.at + t.by * (n - 1)))}`, line: 'var(--pur)', wide: 1.5, x: -1, s: -1 });
      side.push({ y: sy(t.at + t.by * (n - 1)), text: `trend ${t.by > 0 ? '+' : ''}${numberText(t.by, { ...look, places: 0 })}` });
    }
    if (t && ahead) {
      const next = Array.from({ length: ahead }, (_, k) => t.at + t.by * (n + k));
      marks.push({ d: `M${round(sx(n - 1))},${round(sy(v[n - 1]!))}${next.map((q, k) => `L${round(sx(n + k))},${round(sy(q))}`).join('')}`, line: 'var(--field)', dash: '3 4', wide: 2, x: -1, s: -1, said: 'a guess: the straight line carried on' });
      words.push({ x: sx(n), y: y0 + 4, text: 'a guess', to: 'middle', look: 'pale' });
    }
    if (o.moving && o.moving > 1) marks.push({ d: v.map((_, k) => (k + 1 < o.moving! ? NaN : meanOf(v.slice(k + 1 - o.moving!, k + 1)))).reduce((p, q, k) => (Number.isNaN(q) ? p : `${p}${p ? 'L' : 'M'}${round(sx(k))},${round(sy(q))}`), ''), line: 'var(--s2)', wide: 2, x: -1, s: -1, said: `mean of the last ${o.moving}` });
    if (o.year && n > 12) marks.push({ d: v.map((_, k) => (k < 12 ? NaN : v[k - 12]!)).reduce((p, q, k) => (Number.isNaN(q) ? p : `${p}${p ? 'L' : 'M'}${round(sx(k))},${round(sy(q))}`), ''), line: 'var(--field)', dash: '3 3', wide: 1.5, x: -1, s: -1, said: 'a year ago' });
    side.sort((p, q) => p.y - q.y);
    side.forEach((q, k) => k && (q.y = Math.max(q.y, side[k - 1]!.y + 16)));
    for (const q of side) words.push({ x: x1 + 6, y: q.y + 4, text: q.text });
  }
  for (const w of o.said ?? []) {
    const k = xs.findIndex((q) => String(q) === String(w.at));
    const top = k < 0 ? NaN : Math.max(...lines.map((l) => l.values[k]!).filter((q) => !Number.isNaN(q)));
    if (Number.isNaN(top)) continue;
    marks.push({ d: `M${round(sx(k))},${round(sy(top) - 6)}V${round(Math.max(y0, sy(top) - 22))}`, line: 'var(--ink)', wide: 1, x: -1, s: -1 });
    words.push({ x: sx(k), y: Math.max(y0 + 2, sy(top) - 26), text: w.text, to: 'middle', look: 'strong' });
  }
  return done(false, [x0, y0, x1, y1]);
}

/** One sentence or two about a chart, from its numbers. */
export function inWords(d: Drawing, title: string, look: Look, unit?: string, series?: string): string {
  const say = (v: number): string => `${numberText(v, look)}${look.unit ? ` ${look.unit.trim()}` : ''}`;
  const xs = d.x?.values ?? [];
  const one = oneYear(xs);
  if (d.kind === 'histogram') {
    const c = d.counts ?? [];
    const k = c.indexOf(Math.max(...c));
    return k < 0 ? `${title}: nothing.` : `${title}: most often from ${numberText(d.edges![k]!)} to ${numberText(d.edges![k + 1]!)}, ${numberText(c[k]!)} times.`;
  }
  if (d.points) return `${title}: ${numberText(d.points.length)} points${d.all && d.all > d.points.length ? ` of ${numberText(d.all)}, taken evenly` : ''}.`;
  if (d.boxes) return `${title}: ${d.boxes.map((b) => `${place(b[0]!, unit, one)} median ${say(asNumber(b[3]))}`).join(', ')}.`;
  const all = (d.series ?? []).flatMap((s) => s.values.map((v, k) => ({ v: asNumber(v), s: s.name, x: xs[k]! }))).filter((p) => !Number.isNaN(p.v));
  if (!all.length) return `${title}: nothing.`;
  const name = (p: (typeof all)[number]): string => `${place(p.x, unit, one)}${series ? ` in ${place(p.s)}` : ''}`;
  if (all.length <= 6 && !series) return `${title}: ${all.map((p) => `${name(p)} ${say(p.v)}`).join(', ')}.${d.series!.length === 1 ? ` Together ${say(all.reduce((a, p) => a + p.v, 0))}.` : ''}`;
  const [hi, lo] = [all.reduce((a, p) => (p.v > a.v ? p : a)), all.reduce((a, p) => (p.v < a.v ? p : a))];
  return `${title ? `${title}. ` : ''}The largest is ${name(hi)} with ${say(hi.v)}, the smallest is ${name(lo)} with ${say(lo.v)}.`;
}
