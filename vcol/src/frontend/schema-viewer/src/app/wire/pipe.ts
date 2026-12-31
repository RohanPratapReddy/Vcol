/** The way to the service: a WebSocket in a browser, calls in the desktop program. Whole messages, in their order. */
export interface Pipe {
  readonly open: boolean;
  send(b: Uint8Array): void;
  /** Nothing is heard of it any more, also not that it has closed. */
  close(): void;
}
export interface PipeEnds {
  opened(): void;
  said(b: Uint8Array): void;
  closed(): void;
}

export function webPipe(ends: PipeEnds): Pipe {
  const s = new WebSocket(`ws://${location.host}/ws`, 'vcol-app-1');
  let over = false;
  s.binaryType = 'arraybuffer';
  s.onopen = () => over || ends.opened();
  s.onmessage = (e: MessageEvent<ArrayBuffer>) => over || ends.said(new Uint8Array(e.data));
  s.onclose = () => over || ends.closed();
  return {
    get open() {
      return s.readyState === WebSocket.OPEN;
    },
    send: (b) => s.send(b as Uint8Array<ArrayBuffer>),
    close: () => {
      over = true;
      s.close();
    },
  };
}
