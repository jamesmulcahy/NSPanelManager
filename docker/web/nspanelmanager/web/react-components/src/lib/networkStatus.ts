import { mdiEthernet, mdiWifiStrength1Alert, mdiWifiStrength2, mdiWifiStrength3, mdiWifiStrength4, mdiWifiStrengthAlertOutline } from "@mdi/js";
import type { INSPanelStatusData } from "../stores/EntityStore";

export interface NetworkStatus {
  icon: string;
  // "Wired", "Wired · Wi-Fi standby -62 dBm", "Wired · Wi-Fi standby down", "-70 dBm" or "No Wi-Fi".
  text: string;
  wired: boolean;
  // The panel is on Ethernet and its standby Wi-Fi is configured but down.
  warning: boolean;
}

/**
 * How a panel is connected. `rssi` is meaningful only while `wifi_state` is "connected". Firmware that does not
 * report the Wi-Fi state ("unknown" or absent) uses rssi 0 for "not associated", which is not a perfect signal.
 * A manager or firmware that does not report `network_interface` means Wi-Fi.
 */
export const networkStatus = (status: Pick<INSPanelStatusData, "rssi" | "network_interface" | "wifi_state">): NetworkStatus => {
  const rssi = status.rssi;
  const wifi_state = status.wifi_state ?? "unknown";
  const connected = wifi_state === "connected" || (wifi_state === "unknown" && rssi !== 0);
  if (status.network_interface === "ethernet") {
    const standby = connected ? ` · Wi-Fi standby ${rssi} dBm` : wifi_state === "disconnected" ? " · Wi-Fi standby down" : "";
    return { icon: mdiEthernet, text: `Wired${standby}`, wired: true, warning: wifi_state === "disconnected" };
  }
  if (!connected) return { icon: mdiWifiStrengthAlertOutline, text: wifi_state === "not_configured" ? "No Wi-Fi configured" : "No Wi-Fi", wired: false, warning: false };
  const icon = rssi <= -80 ? mdiWifiStrength1Alert : rssi <= -70 ? mdiWifiStrength2 : rssi <= -55 ? mdiWifiStrength3 : mdiWifiStrength4;
  return { icon, text: `${rssi} dBm`, wired: false, warning: false };
};
