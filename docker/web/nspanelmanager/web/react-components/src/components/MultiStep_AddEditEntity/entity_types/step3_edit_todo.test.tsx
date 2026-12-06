import { render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import MultiStep_AddEditEntity_Step3_Todo from "./step3_edit_todo";
import { useAvailableEntitiesStore } from "../../../stores/AvailableEntitiesStore";
import { useRoomEntitiesStore } from "../../../stores/RoomEntitiesStore";
import { Notify } from "../../NSPanelToastContainer";

vi.mock("../../NSPanelToastContainer", () => ({ Notify: vi.fn() }));

const home_assistant_entities = [
  { type: "home_assistant", label: "Alex routine", item_id: "todo.alex_routine", item: { entity_id: "todo.alex_routine", attributes: { friendly_name: "Alex routine" } } },
  { type: "home_assistant", label: "Kitchen light", item_id: "light.kitchen", item: { entity_id: "light.kitchen", attributes: { friendly_name: "Kitchen light" } } },
];

const fetchMock = vi.fn();

function respondWith(status: number, body: object) {
  fetchMock.mockResolvedValue({ ok: status >= 200 && status < 300, status: status, json: async () => body });
}

function sentBody() {
  expect(fetchMock).toHaveBeenCalledTimes(1);
  const [url, options] = fetchMock.mock.calls[0];
  expect(url).toBe("/rest/entities/todos");
  expect(options.method).toBe("PUT");
  return JSON.parse(options.body);
}

const saveButton = () => screen.getByRole("button", { name: "Save" });

beforeEach(() => {
  vi.stubGlobal("fetch", fetchMock);
  respondWith(200, { status: "ok" });
  useAvailableEntitiesStore.setState({
    status: "loaded",
    home_assistant_entities: home_assistant_entities,
    home_assistant_options: home_assistant_entities.map((entity) => ({ value: entity.item_id, label: entity.label, icon: "mdi-clipboard-check-outline", type: entity.type })),
    openhab_items: [],
    openhab_options: [],
  });
  useRoomEntitiesStore.setState({ entities: [], scenes: [] });
});

afterEach(() => {
  fetchMock.mockReset();
  vi.mocked(Notify).mockClear();
  vi.unstubAllGlobals();
});

describe("to-do list form", () => {
  it("only offers Home Assistant todo entities", async () => {
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Todo controller="home_assistant" room_id={1} />);
    await user.click(screen.getByRole("combobox"));

    expect(await screen.findByText("Alex routine")).toBeInTheDocument();
    expect(screen.queryByText("Kitchen light")).not.toBeInTheDocument();
  });

  it("can't be saved without a name and a list", async () => {
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Todo controller="home_assistant" room_id={1} />);
    expect(saveButton()).toBeDisabled();

    await user.type(screen.getByLabelText("Name"), "Alex");
    expect(saveButton()).toBeDisabled();

    await user.click(screen.getByRole("combobox"));
    await user.click(await screen.findByText("Alex routine"));
    await waitFor(() => expect(saveButton()).toBeEnabled());
  });

  it("saves a to-do list", async () => {
    const user = userEvent.setup();
    const onComplete = vi.fn();
    render(<MultiStep_AddEditEntity_Step3_Todo controller="home_assistant" room_id={1} onComplete={onComplete} placement="end" />);

    await user.type(screen.getByLabelText("Name"), "Alex");
    await user.click(screen.getByRole("combobox"));
    await user.click(await screen.findByText("Alex routine"));
    await waitFor(() => expect(saveButton()).toBeEnabled());
    await user.click(saveButton());

    await waitFor(() => expect(onComplete).toHaveBeenCalled());
    expect(sentBody()).toEqual({
      id: null,
      type: "entity",
      entity_type: "todo",
      controller: "home_assistant",
      room_id: 1,
      friendly_name: "Alex",
      home_assistant_name: "todo.alex_routine",
      placement: "end",
    });
  });
});
