import { create } from "zustand";
import { useStompStore } from "./StompStore";
import { Notify } from "../components/NSPanelToastContainer";
import { type PanelModel } from "../lib/panelModels";

export interface IRoomData {
  id: number;
  friendly_name: string;
  display_order: number;
  room_temp_provider: string;
  room_temp_sensor: string;
}

interface INSPanelInfoData {
  id: number;
  mac: string;
}

export interface INSPanelWarningData {
  level: "error" | "warning" | "info" | "debug";
  text: string;
  // A button the manager offers next to the warning: "gui_update" sends the panel its GUI update.
  action?: "gui_update";
}

// Which firmware build a panel runs, or the manager has staged. Every field is "" when unknown.
export interface IFirmwareBuild {
  version: string;
  project: string;
  build_date: string;
  idf_version: string;
  elf_sha256: string;
  image_sha256: string;
  chip: string;
  ota_partition: string;
}

export interface INSPanelStatusData {
  id: number;
  mac: string;
  name: string;
  ip_address: string;
  // Wi-Fi signal in dBm, reported whenever Wi-Fi is associated (also while Ethernet is active). 0 means Wi-Fi is not associated.
  rssi: number;
  // The interface carrying MQTT. "unknown" or absent (older manager or firmware) means Wi-Fi.
  // The Wi-Fi link, independent of the interface in use. rssi is valid only when "connected"; "unknown"/absent (older firmware) means read rssi as before (0 = not associated).
  wifi_state?: "unknown" | "not_configured" | "disconnected" | "connected";
  network_interface?: "wifi" | "ethernet" | "unknown";
  temperature: number;
  temperature_unit: string;
  humidity?: number;
  pressure?: number;
  ram_usage: number;
  update_progress: number;
  warnings: INSPanelWarningData[];
  accepted: boolean;
  denied: boolean;
  default_room_id: number;
  model: PanelModel | "unknown";
  // What the panel registered with ("lvgl_look", "no_tft", ...). Absent from a manager that predates it.
  features?: string[];
  has_humidity?: boolean;
  has_pressure?: boolean;
  has_temperature?: boolean;
  // The running build, or null/absent when the panel's firmware does not report it. staged_build is the firmware staged for the panel's model.
  build?: IFirmwareBuild | null;
  staged_build?: IFirmwareBuild | null;
  state: "online" | "offline" | "updating_fw" | "updating_fs" | "updating_tft" | "waiting" | "awaiting_accept" | "rebooting" | "unknown";
}

// interface IEntityStatesData {
//   nspanels: INSPanelInfoData[];
// }

// export interface INSpanelData {
//   type: "entity" | "scene" | "entity_page";
//   config?: IEntityOrSceneData;
//   entity_page_config?: IEntityPageData;
// }

interface IEntityStatesStore {
  status: "none" | "loading" | "loaded";
  _nspanels: INSPanelInfoData[];
  nspanels: { [key: string]: INSPanelStatusData };
  rooms: { [key: number]: IRoomData };
  fetchData: () => Promise<void>;
  _update_nspanel_status: (mac: string, status: INSPanelStatusData) => void;
  _attachNSPanelStatusDataSubscriptions: () => Promise<void>;
}

// function getCookie(name: string) {
//   let cookieValue = "";
//   if (document.cookie && document.cookie !== "") {
//     const cookies = document.cookie.split(";");
//     for (let i = 0; i < cookies.length; i++) {
//       const cookie = cookies[i].trim();
//       if (cookie.substring(0, name.length + 1) === name + "=") {
//         cookieValue = decodeURIComponent(cookie.substring(name.length + 1));
//         break;
//       }
//     }
//   }
//   return cookieValue;
// }

const nspanel_stomp_status_update_callback = (message: any) => {
  const json_data = JSON.parse(message.body);
  useEntityStatesStore.getState()._update_nspanel_status(json_data.mac, json_data);
};

export const useEntityStatesStore = create<IEntityStatesStore>((set) => ({
  status: "none",
  _nspanels: [],
  nspanels: {},
  rooms: {},
  fetchData: async () => {
    set({ status: "loading" });
    if (useStompStore.getState().status == "none") {
      useStompStore.getState().connect();
    }
    console.debug("Subscribing to entity_states...");
    useStompStore.getState().subscribe("entity_states", (message) => {
      console.debug("Got entity states update over STOMP.");
      const json_data = JSON.parse(message.body);
      set({ _nspanels: json_data.nspanels, status: "loaded" });
      useEntityStatesStore.getState()._attachNSPanelStatusDataSubscriptions();
    });

    console.debug("Loading rooms...");
    fetch("/rest/rooms")
      .then((response) => response.json())
      .then((data) => {
        console.debug("Got rooms data.");
        for (const room of data.rooms) {
          set({ rooms: { ...useEntityStatesStore.getState().rooms, [room.id]: room } });
        }
      })
      .catch((error) => {
        Notify({ message: "Failed to fetch rooms. Error: " + error, level: "error" });
      });
  },
  _update_nspanel_status: (mac: string, status: INSPanelStatusData) => {
    set({ nspanels: { ...useEntityStatesStore.getState().nspanels, [mac]: status } });
  },
  _attachNSPanelStatusDataSubscriptions: async () => {
    for (const panel of Object.entries(useEntityStatesStore.getState().nspanels)) {
      let nspanel_removed = true;
      for (const existingPanel of useEntityStatesStore.getState()._nspanels) {
        if (existingPanel.mac === panel[0]) {
          nspanel_removed = false;
          break;
        }
      }
      if (nspanel_removed) {
        console.log("Removing ", panel[0]);
        const current_nspanels = useEntityStatesStore.getState().nspanels;
        delete current_nspanels[panel[0]];
        useStompStore.getState().unsubscribe(`nspanel/${panel[0]}/status`, nspanel_stomp_status_update_callback);
        set({ nspanels: { ...current_nspanels } });
      }
    }

    for (const panel of useEntityStatesStore.getState()._nspanels) {
      useStompStore.getState().subscribe(`nspanel/${panel.mac}/status`, nspanel_stomp_status_update_callback);
    }
  },
}));
