/** Our own icons, as drawn in the design: lines of 1.5 px on a square of 14, 16 or 18 px. */
export interface IconShape {
  readonly size: number;
  readonly line: string;
  readonly fill?: string;
}

const shapes = {
  open: { size: 14, line: 'M1.5 11.5L1.5 3L5 3L6.5 4.5L11.5 4.5L11.5 6.5M1.5 11.5L3.5 6.5L13 6.5L11 11.5L1.5 11.5' },
  fold: { size: 14, line: 'M4 5.5L7 8.5L10 5.5' },
  unfold: { size: 14, line: 'M5.5 4L8.5 7L5.5 10' },
  save: { size: 14, line: 'M2 2L10 2L12 4L12 12L2 12L2 2M4.5 2L4.5 5L9 5L9 2M4.5 12L4.5 8L9.5 8L9.5 12' },
  'save-as': { size: 14, line: 'M6 12L2 12L2 2L9.5 2L11.5 4L11.5 5.5M4.5 2L4.5 4.5L8.5 4.5L8.5 2M7.8 12.5L8.2 10.6L11.7 7.1L13.2 8.6L9.7 12.1L7.8 12.5' },
  before: { size: 14, line: 'M8.5 4L5.5 7L8.5 10' },
  after: { size: 14, line: 'M5.5 4L8.5 7L5.5 10' },
  database: { size: 14, line: 'M2.2 3.2a4.8 1.8 0 1 0 9.6 0a4.8 1.8 0 1 0 -9.6 0zM2.2 3.2L2.2 10.8C2.2 11.8 4.3 12.6 7 12.6C9.7 12.6 11.8 11.8 11.8 10.8L11.8 3.2M2.2 7C2.2 8 4.3 8.8 7 8.8C9.7 8.8 11.8 8 11.8 7' },
  home: { size: 16, line: 'M2 7.5L8 2.5L14 7.5M3.5 6.5L3.5 13.5L12.5 13.5L12.5 6.5M6.5 13.5L6.5 9.5L9.5 9.5L9.5 13.5' },
  table: { size: 14, line: 'M2.5 2h9a1 1 0 0 1 1 1v8a1 1 0 0 1 -1 1h-9a1 1 0 0 1 -1 -1v-8a1 1 0 0 1 1 -1zM1.5 5.3L12.5 5.3M1.5 8.6L12.5 8.6M5.5 5.3L5.5 12' },
  plus: { size: 14, line: 'M7 2.5L7 11.5M2.5 7L11.5 7' },
  'pane-bottom': { size: 14, line: 'M2.5 2h9a1.5 1.5 0 0 1 1.5 1.5v7a1.5 1.5 0 0 1 -1.5 1.5h-9a1.5 1.5 0 0 1 -1.5 -1.5v-7a1.5 1.5 0 0 1 1.5 -1.5zM1 8.5L13 8.5' },
  'pane-left': { size: 14, line: 'M2.5 2h9a1.5 1.5 0 0 1 1.5 1.5v7a1.5 1.5 0 0 1 -1.5 1.5h-9a1.5 1.5 0 0 1 -1.5 -1.5v-7a1.5 1.5 0 0 1 1.5 -1.5zM5.5 2L5.5 12', fill: 'M1 2h4.5v10h-4.5v-10z' },
  'pane-right': { size: 14, line: 'M2.5 2h9a1.5 1.5 0 0 1 1.5 1.5v7a1.5 1.5 0 0 1 -1.5 1.5h-9a1.5 1.5 0 0 1 -1.5 -1.5v-7a1.5 1.5 0 0 1 1.5 -1.5zM8.5 2L8.5 12' },
  'pane-none': { size: 14, line: 'M1.5 5L1.5 1.5L5 1.5M9 1.5L12.5 1.5L12.5 5M12.5 9L12.5 12.5L9 12.5M5 12.5L1.5 12.5L1.5 9' },
  filter: { size: 14, line: 'M1.8 2.5L12.2 2.5L8.3 7.3L8.3 11.5L5.7 10.2L5.7 7.3L1.8 2.5' },
  sort: { size: 14, line: 'M4 2L4 12M1.8 9.8L4 12L6.2 9.8M8 3.5L12.5 3.5M8 7L11.5 7M8 10.5L10.5 10.5' },
  'add-row': { size: 14, line: 'M2.5 2h9a1 1 0 0 1 1 1v3a1 1 0 0 1 -1 1h-9a1 1 0 0 1 -1 -1v-3a1 1 0 0 1 1 -1zM7 9L7 13M5 11L9 11' },
  'delete-row': { size: 14, line: 'M2.5 2h9a1 1 0 0 1 1 1v3a1 1 0 0 1 -1 1h-9a1 1 0 0 1 -1 -1v-3a1 1 0 0 1 1 -1zM5 11L9 11' },
  moon: { size: 14, line: 'M12 8.5C11.33 10.98 8.98 12.62 6.42 12.39C3.86 12.17 1.83 10.14 1.6 7.58C1.38 5.02 3.02 2.67 5.5 2C3.71 3.79 3.71 6.71 5.5 8.5C7.29 10.29 10.21 10.29 12 8.5' },
  sun: { size: 14, line: 'M4.5 7a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0 -5 0zM7 1L7 2.3M7 11.7L7 13M1 7L2.3 7M11.7 7L13 7M2.8 2.8L3.7 3.7M10.3 10.3L11.2 11.2M11.2 2.8L10.3 3.7M3.7 10.3L2.8 11.2' },
  close: { size: 14, line: 'M3.5 3.5L10.5 10.5M10.5 3.5L3.5 10.5' },
  query: { size: 18, line: 'M3.5 5L7.5 9L3.5 13M9.5 13.5L14.5 13.5' },
  file: { size: 14, line: 'M3 1.5L8 1.5L11 4.5L11 12.5L3 12.5L3 1.5M8 1.5L8 4.5L11 4.5' },
  server: { size: 14, line: 'M2.5 2h9a1 1 0 0 1 1 1v2a1 1 0 0 1 -1 1h-9a1 1 0 0 1 -1 -1v-2a1 1 0 0 1 1 -1zM2.5 8h9a1 1 0 0 1 1 1v2a1 1 0 0 1 -1 1h-9a1 1 0 0 1 -1 -1v-2a1 1 0 0 1 1 -1zM4 4L4.01 4M4 10L4.01 10' },
  import: { size: 14, line: 'M7 1.5L7 8.5M4.2 5.8L7 8.6L9.8 5.8M2 9.5L2 12.5L12 12.5L12 9.5' },
  refresh: { size: 14, line: 'M12 7C11.98 9.36 10.31 11.39 8 11.86C5.68 12.34 3.35 11.12 2.41 8.95C1.47 6.78 2.18 4.25 4.11 2.88C6.04 1.52 8.67 1.69 10.4 3.3M12 1.8L12 4.5L9.3 4.5' },
  menu: { size: 14, line: 'M1.5 3L12.5 3M1.5 7L12.5 7M1.5 11L12.5 11' },
  export: { size: 14, line: 'M8 2L12 2L12 6M12 2L6.5 7.5M10 8.5L10 12L2 12L2 4L5.5 4' },
  'export-as': { size: 14, line: 'M8 1.5L12.5 1.5L12.5 6M12.5 1.5L7 7M5 3.5L2 3.5L2 12L4.5 12M7.2 12L7.21 12M9.8 12L9.81 12M12.4 12L12.41 12' },
  search: { size: 14, line: 'M2 6a4 4 0 1 0 8 0a4 4 0 1 0 -8 0zM9 9L12.5 12.5' },
  check: { size: 14, line: 'M2.5 7.5L5.5 10.5L11.5 3.5' },
  move: { size: 14, line: 'M3 5L11 5M3 9L11 9' },
  'add-column': { size: 14, line: 'M3 1.5h3a1 1 0 0 1 1 1v9a1 1 0 0 1 -1 1h-3a1 1 0 0 1 -1 -1v-9a1 1 0 0 1 1 -1zM9 7L13 7M11 5L11 9' },
  'delete-column': { size: 14, line: 'M3 1.5h3a1 1 0 0 1 1 1v9a1 1 0 0 1 -1 1h-3a1 1 0 0 1 -1 -1v-9a1 1 0 0 1 1 -1zM9 7L13 7' },
  edit: { size: 14, line: 'M2 12L2.6 9.2L9.8 2L12 4.2L4.8 11.4L2 12' },
  'add-rule': { size: 14, line: 'M1.5 3L9 3M1.5 7L6.5 7M1.5 11L6.5 11M11 7L11 12M8.5 9.5L13.5 9.5' },
  'delete-rule': { size: 14, line: 'M1.5 3L9 3M1.5 7L6.5 7M1.5 11L6.5 11M8.5 9.5L13.5 9.5' },
} satisfies Record<string, IconShape>;

export type IconName = keyof typeof shapes;
export const ICONS: Readonly<Record<IconName, IconShape>> = shapes;
