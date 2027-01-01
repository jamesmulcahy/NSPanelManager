import { create } from "zustand";
import { RxStomp, RxStompConfig, Versions, type IMessage } from "@stomp/rx-stomp";
import { Notify, RemoveNotification } from "../components/NSPanelToastContainer";
import type { Subscription } from "rxjs";
import { watchPageActivity } from "../lib/pageActivity";

export interface IMqttManagerWarningData {
  level: "error" | "warning" | "info" | "debug";
  text: string;
}

const rxStompConfig: RxStompConfig = {
  brokerURL: "/websocket/stomp",
  connectHeaders: {
    login: "",
    passcode: "",
  },
  // debug: (msg) => {
  //   console.log("Got STOMP message:", msg);
  // },
  heartbeatIncoming: 1000,
  heartbeatOutgoing: 1000,
  reconnectDelay: 1000,
  stompVersions: new Versions([]),
};

// How long the connection may be down before the user is told. Reconnecting after the page was hidden is normally faster than this.
const DISCONNECTED_NOTICE_DELAY_MS = 5000;
let disconnectedNoticeTimer: ReturnType<typeof setTimeout> | undefined;
const cancelDisconnectedNotice = () => {
  clearTimeout(disconnectedNoticeTimer);
  disconnectedNoticeTimer = undefined;
};

interface ISubscriptionData {
  topic: string;
  last_message?: IMessage;
  callbacks: ((message: IMessage) => void)[];
  subscription?: Subscription;
}

export interface IStompStore {
  status: "none" | "connecting" | "connected" | "disconnected";
  // Counts the times the page became active again. Messages sent while it was inactive were missed, except the latest one of each retained topic.
  resumes: number;
  stompClient: RxStomp | null;
  mqttmanager_warnings: IMqttManagerWarningData[];
  connect: () => void;
  subscribe: (topic: string, callback: (message: IMessage) => void) => void;
  unsubscribe: (topic: string, callback: (message: IMessage) => void) => void;
  send: (topic: string, body: string) => void;
  _subscriptions: Map<string, ISubscriptionData>;
}

export const useStompStore = create<IStompStore>((set, get) => ({
  status: "none",
  resumes: 0,
  stompClient: null as RxStomp | null,
  mqttmanager_warnings: [],
  connect: () => {
    set({ status: "connecting" });
    if (!get().stompClient) {
      set({ stompClient: new RxStomp() });
      // Stay disconnected while nobody sees the page. Otherwise every update sent in the meantime is replayed when the page is shown again.
      // The manager never answers a STOMP DISCONNECT, so only a forced deactivate closes the connection. It also drops messages not yet processed.
      watchPageActivity(
        () => {
          cancelDisconnectedNotice();
          set({ status: "connecting" });
          get().stompClient?.deactivate({ force: true });
        },
        () => {
          cancelDisconnectedNotice();
          set({ status: "connecting", resumes: get().resumes + 1 });
          get()
            .stompClient?.deactivate({ force: true })
            .then(() => {
              if (!document.hidden) {
                get().stompClient?.activate();
              }
            });
        },
      );
    }

    get().stompClient?.configure(rxStompConfig);
    if (!document.hidden) {
      get().stompClient?.activate();
    }
    get().stompClient?.connected$.subscribe(() => {
      cancelDisconnectedNotice();
      set({ status: "connected" });
      RemoveNotification("stomp_disconnected");
    });
    get().stompClient?.webSocketErrors$.subscribe(() => {
      set({ status: "disconnected" });
      disconnectedNoticeTimer ??= setTimeout(() => {
        Notify({ message: "Disconnected from MQTTManager.", level: "error", toast_id: "stomp_disconnected" });
      }, DISCONNECTED_NOTICE_DELAY_MS);
    });

    get().subscribe("mqttmanager/warnings", (message) => {
      const data = JSON.parse(message.body);
      const warnings = data.warnings as IMqttManagerWarningData[];

      // Remove any set warnings that have been resolved
      const resolvedWarnings = get().mqttmanager_warnings.filter((warning: IMqttManagerWarningData) => {
        return !warnings.some((new_warning) => new_warning.text == warning.text);
      });
      for (const warning of resolvedWarnings) {
        RemoveNotification(warning.text);
      }

      // Show any warnings currently active
      for (const warning of warnings) {
        Notify({ message: warning.text, level: warning.level, toast_id: warning.text });
      }

      set({ mqttmanager_warnings: data.warnings });
    });
  },
  subscribe: (topic: string, callback: (message: IMessage) => void) => {
    if (!get()._subscriptions.has(topic)) {
      const stompClient = get().stompClient;
      if (stompClient) {
        const subscription = stompClient.watch(topic).subscribe((message) => {
          if (!get()._subscriptions.has(topic)) {
            get()._subscriptions.set(topic, { topic, callbacks: [], subscription });
          }
          const topicData = get()._subscriptions.get(topic);
          if (topicData) {
            topicData.last_message = message;
            for (const cb of topicData.callbacks) {
              cb(message);
            }
          }
        });

        get()._subscriptions.set(topic, { topic, callbacks: [callback], subscription });
      } else {
        console.error("Tried to subscribe to ", topic, " but stompClient is null");
      }
    } else {
      const subscription = get()._subscriptions.get(topic);
      if (subscription) {
        subscription.callbacks.push(callback);
        if (subscription.last_message) {
          callback(subscription.last_message);
        }
      }
    }
  },
  unsubscribe: (topic: string, callback: (message: IMessage) => void) => {
    if (get()._subscriptions.has(topic)) {
      const subscription = get()._subscriptions.get(topic);
      if (subscription) {
        const index = subscription.callbacks.indexOf(callback);
        if (index !== -1) {
          subscription.callbacks.splice(index, 1);

          if (subscription.callbacks.length === 0) {
            subscription.subscription?.unsubscribe();
            get()._subscriptions.delete(topic);
          }
        }
      }
    }
  },
  send: (topic: string, body: string) => {
    get().stompClient?.publish({ destination: topic, body });
  },
  _subscriptions: new Map<string, ISubscriptionData>(),
}));
