import { describe, expect, it } from "vitest";
import { mdiEthernet, mdiWifiStrength4, mdiWifiStrengthAlertOutline } from "@mdi/js";
import { networkStatus } from "./networkStatus";

describe("networkStatus", () => {
  it("shows Wi-Fi bars and dBm on Wi-Fi, also when the manager does not report the interface", () => {
    expect(networkStatus({ rssi: -50, network_interface: "wifi" })).toEqual({ icon: mdiWifiStrength4, text: "-50 dBm", wired: false, warning: false });
    expect(networkStatus({ rssi: -50 }).text).toBe("-50 dBm");
    expect(networkStatus({ rssi: -50, network_interface: "unknown" }).wired).toBe(false);
  });

  it("does not show rssi 0 as the best signal", () => {
    expect(networkStatus({ rssi: 0, network_interface: "wifi" })).toEqual({ icon: mdiWifiStrengthAlertOutline, text: "No Wi-Fi", wired: false, warning: false });
    expect(networkStatus({ rssi: 0 }).text).toBe("No Wi-Fi");
  });

  it("shows Wired on Ethernet, with the standby Wi-Fi signal when Wi-Fi is associated", () => {
    expect(networkStatus({ rssi: -62, network_interface: "ethernet" })).toEqual({
      icon: mdiEthernet,
      text: "Wired · Wi-Fi standby -62 dBm",
      wired: true,
      warning: false,
    });
    expect(networkStatus({ rssi: 0, network_interface: "ethernet" }).text).toBe("Wired");
  });

  it("on Ethernet follows wifi_state rather than rssi", () => {
    expect(networkStatus({ rssi: 0, network_interface: "ethernet", wifi_state: "not_configured" })).toMatchObject({ text: "Wired", warning: false });
    expect(networkStatus({ rssi: -62, network_interface: "ethernet", wifi_state: "connected" })).toMatchObject({
      text: "Wired · Wi-Fi standby -62 dBm",
      warning: false,
    });
    expect(networkStatus({ rssi: 0, network_interface: "ethernet", wifi_state: "disconnected" })).toMatchObject({
      text: "Wired · Wi-Fi standby down",
      warning: true,
    });
  });

  it("on Wi-Fi follows wifi_state", () => {
    expect(networkStatus({ rssi: 0, network_interface: "wifi", wifi_state: "disconnected" }).text).toBe("No Wi-Fi");
    expect(networkStatus({ rssi: 0, network_interface: "wifi", wifi_state: "not_configured" }).text).toBe("No Wi-Fi configured");
    expect(networkStatus({ rssi: -62, network_interface: "wifi", wifi_state: "connected" }).text).toBe("-62 dBm");
  });
});
