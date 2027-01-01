import { act, render } from "@testing-library/react";
import { expect, it, vi } from "vitest";
import NSPanelLogs from "./Logs";
import { useStompStore } from "../../stores/StompStore";
import { useSettingsStore } from "../../stores/SettingsStore";

const line = (message: string) => ({ time: "12:00", level: "INFO", message });

it("fetches the lines it missed when the page becomes active again", () => {
  const callbacks = new Map<string, (message: any) => void>();
  useSettingsStore.setState({ status: "loaded" } as any);
  useStompStore.setState({
    status: "connected",
    subscribe: vi.fn((topic, callback) => void callbacks.set(topic, callback)),
    unsubscribe: vi.fn((topic) => void callbacks.delete(topic)),
  });
  const backlog = (...messages: string[]) => act(() => callbacks.get("nspanel/AA/log_backlog")!({ body: JSON.stringify({ logs: messages.map(line) }) }));

  const { queryAllByText } = render(<NSPanelLogs nspanel_mac="AA" />);
  backlog("first", "older");
  expect(queryAllByText("first")).toHaveLength(1);
  expect(callbacks.has("nspanel/AA/log_backlog")).toBe(false);

  act(() => useStompStore.setState({ status: "connecting", resumes: 1 }));
  act(() => useStompStore.setState({ status: "connected" }));
  backlog("missed", "first");
  expect(queryAllByText("missed")).toHaveLength(1);
  expect(queryAllByText("first")).toHaveLength(1);
  expect(queryAllByText("older")).toHaveLength(1); // No longer in the manager's backlog, but still on screen
});
