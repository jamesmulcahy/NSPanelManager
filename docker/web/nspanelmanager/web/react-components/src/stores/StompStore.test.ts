import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

// A manager that answers CONNECT, sends each retained topic once per subscription and, like the real one, ignores DISCONNECT.
const TOPIC = "nspanel/AA/status";
let sockets: FakeSocket[] = [];
let retained = "1";
let refuse = false;

class FakeSocket {
  readyState = 0;
  binaryType = "";
  subscriptionId: string | null = null;
  onopen: (() => void) | null = null;
  onmessage: ((event: { data: string }) => void) | null = null;
  onclose: ((event: object) => void) | null = null;
  onerror: ((event: object) => void) | null = null;
  constructor() {
    sockets.push(this);
    setTimeout(() => {
      if (refuse) {
        this.readyState = 3;
        this.onerror?.({});
        this.onclose?.({ code: 1006, reason: "" });
      } else if (this.readyState === 0) {
        this.readyState = 1;
        this.onopen?.();
      }
    }, 1);
  }
  send(data: string) {
    if (data.startsWith("CONNECT")) {
      setTimeout(() => this.onmessage?.({ data: "CONNECTED\nversion:1.2\n\n\0" }), 1);
    } else if (data.startsWith("SUBSCRIBE") && data.includes(`destination:${TOPIC}\n`)) {
      this.subscriptionId = /^id:(.*)$/m.exec(data)![1];
      setTimeout(() => this.publish(retained), 1);
    }
  }
  publish(body: string) {
    this.onmessage?.({ data: `MESSAGE\ndestination:${TOPIC}\nmessage-id:1\nsubscription:${this.subscriptionId}\n\n${body}\0` });
  }
  close() {
    this.readyState = 3;
  }
}

const notify = vi.hoisted(() => vi.fn());
vi.mock("../components/NSPanelToastContainer", () => ({ Notify: notify, RemoveNotification: vi.fn() }));

const setHidden = (hidden: boolean) => {
  Object.defineProperty(document, "hidden", { configurable: true, value: hidden });
  document.dispatchEvent(new Event("visibilitychange"));
};

describe("StompStore while the page is inactive", () => {
  let received: string[];
  let listeners: EventListener[]; // Of this test's store, which listens for as long as the page exists
  let store: typeof import("./StompStore").useStompStore;

  beforeEach(async () => {
    vi.useFakeTimers();
    vi.stubGlobal("WebSocket", FakeSocket);
    vi.resetModules();
    setHidden(false);
    sockets = [];
    retained = "1";
    refuse = false;
    received = [];
    notify.mockClear();
    listeners = [];
    const addEventListener = document.addEventListener.bind(document);
    vi.spyOn(document, "addEventListener").mockImplementation((type: string, listener: any) => {
      if (type === "visibilitychange") listeners.push(listener);
      addEventListener(type, listener);
    });
    store = (await import("./StompStore")).useStompStore;
    store.getState().connect();
    store.getState().subscribe(TOPIC, (message) => received.push(message.body));
    await vi.advanceTimersByTimeAsync(100);
  });

  afterEach(() => {
    listeners.forEach((listener) => document.removeEventListener("visibilitychange", listener));
    vi.restoreAllMocks();
    vi.clearAllTimers();
    vi.useRealTimers();
    vi.unstubAllGlobals();
  });

  it("disconnects when hidden and only gets the latest value when shown", async () => {
    expect(received).toEqual(["1"]);
    setHidden(true);
    expect(sockets[0].readyState).toBe(3);
    sockets[0].publish("2");
    retained = "3";
    await vi.advanceTimersByTimeAsync(3_600_000);
    expect(sockets).toHaveLength(1);

    setHidden(false);
    await vi.advanceTimersByTimeAsync(100);
    expect(received).toEqual(["1", "3"]);
    expect(store.getState().status).toBe("connected");
    expect(notify).not.toHaveBeenCalled();
  });

  it("stays disconnected when hidden again right away", async () => {
    setHidden(true);
    setHidden(false);
    setHidden(true);
    await vi.advanceTimersByTimeAsync(10_000);
    expect(sockets.filter((socket) => socket.readyState !== 3)).toHaveLength(0);
  });

  it("reconnects after the computer slept with the page visible", async () => {
    vi.setSystemTime(Date.now() + 3_600_000);
    await vi.advanceTimersByTimeAsync(1_100);
    expect(sockets).toHaveLength(2);
    sockets[0].publish("2");
    expect(received).toEqual(["1", "1"]);
  });

  it("only reports a connection that stays down", async () => {
    refuse = true;
    setHidden(true);
    setHidden(false);
    await vi.advanceTimersByTimeAsync(3_000);
    expect(notify).not.toHaveBeenCalled();
    await vi.advanceTimersByTimeAsync(3_000);
    expect(notify).toHaveBeenCalledTimes(1);
  });
});
