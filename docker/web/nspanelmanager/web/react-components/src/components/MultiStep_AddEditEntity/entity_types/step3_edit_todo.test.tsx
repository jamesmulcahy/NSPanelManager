import { render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import MultiStep_AddEditEntity_Step3_Todo from "./step3_edit_todo";
import { useAvailableEntitiesStore } from "../../../stores/AvailableEntitiesStore";
import { useRoomEntitiesStore } from "../../../stores/RoomEntitiesStore";
import { Notify } from "../../NSPanelToastContainer";

vi.mock("../../NSPanelToastContainer", () => ({ Notify: vi.fn() }));
// The room lookup behind the name suggestion is covered in useNameSuggestion.test.tsx; these tests count every fetch.
vi.mock("../useNameSuggestion", () => ({ useNameSuggestion: () => () => {} }));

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
// The react-select input; the sound dropdowns are comboboxes too.
const haCombobox = () => document.querySelector<HTMLInputElement>("input[role=combobox]") as HTMLInputElement;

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
    await user.click(haCombobox());

    expect(await screen.findByText("Alex routine")).toBeInTheDocument();
    expect(screen.queryByText("Kitchen light")).not.toBeInTheDocument();
  });

  it("can't be saved without a name and a list", async () => {
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Todo controller="home_assistant" room_id={1} />);
    expect(saveButton()).toBeDisabled();

    await user.type(screen.getByLabelText("Name"), "Alex");
    expect(saveButton()).toBeDisabled();

    await user.click(haCombobox());
    await user.click(await screen.findByText("Alex routine"));
    await waitFor(() => expect(saveButton()).toBeEnabled());
  });

  it("saves a to-do list", async () => {
    const user = userEvent.setup();
    const onComplete = vi.fn();
    render(<MultiStep_AddEditEntity_Step3_Todo controller="home_assistant" room_id={1} onComplete={onComplete} placement="end" />);

    await user.type(screen.getByLabelText("Name"), "Alex");
    await user.click(haCombobox());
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
      added_sound: "",
      reminder_sound: "",
      reminder_interval_minutes: 15,
      pin_seconds: 60,
    });
  });

  describe("sounds", () => {
    const rtttl = (label: string) => screen.getByLabelText(`${label} RTTTL`) as HTMLInputElement;
    const minutes = () => screen.getByLabelText("Remind after (minutes without progress)") as HTMLInputElement;
    const pin = () => screen.getByLabelText("Hold the list's screensaver card for (seconds, 0 = don't)") as HTMLInputElement;

    it("shows the defaults for a list that has none", () => {
      useRoomEntitiesStore.setState({
        entities: [{ id: 7, entity_type: "todo", controller: "home_assistant", room_id: 1, friendly_name: "Alex", home_assistant_name: "todo.alex_routine" } as never],
        scenes: [],
      });
      render(<MultiStep_AddEditEntity_Step3_Todo controller="home_assistant" room_id={1} id={7} />);

      expect(screen.getByText("Sounds")).toBeInTheDocument();
      expect(rtttl("When items are added")).toHaveValue("");
      expect(rtttl("Reminder")).toHaveValue("");
      expect(minutes()).toHaveValue(15);
      expect(pin()).toHaveValue(60);
    });

    it("round-trips stored values", async () => {
      const user = userEvent.setup();
      useRoomEntitiesStore.setState({
        entities: [
          {
            id: 7,
            entity_type: "todo",
            controller: "home_assistant",
            room_id: 1,
            friendly_name: "Alex",
            home_assistant_name: "todo.alex_routine",
            added_sound: "a:d=8:c,d",
            reminder_sound: "r:d=8:e",
            reminder_interval_minutes: 30,
            pin_seconds: 0,
          } as never,
        ],
        scenes: [],
      });
      render(<MultiStep_AddEditEntity_Step3_Todo controller="home_assistant" room_id={1} id={7} />);

      expect(rtttl("When items are added")).toHaveValue("a:d=8:c,d");
      expect(minutes()).toHaveValue(30);
      expect(pin()).toHaveValue(0);

      await user.clear(minutes());
      await user.type(minutes(), "45");
      await waitFor(() => expect(saveButton()).toBeEnabled());
      await user.click(saveButton());

      await waitFor(() => expect(fetchMock).toHaveBeenCalled());
      expect(sentBody()).toMatchObject({ id: 7, added_sound: "a:d=8:c,d", reminder_sound: "r:d=8:e", reminder_interval_minutes: 45, pin_seconds: 0 });
    });

    it("marks invalid RTTTL as it is typed and doesn't save it", async () => {
      const user = userEvent.setup();
      render(<MultiStep_AddEditEntity_Step3_Todo controller="home_assistant" room_id={1} />);
      await user.type(screen.getByLabelText("Name"), "Alex");
      await user.click(haCombobox());
      await user.click(await screen.findByText("Alex routine"));
      await waitFor(() => expect(saveButton()).toBeEnabled());

      await user.selectOptions(screen.getByLabelText("Reminder"), "Custom…");
      await user.type(rtttl("Reminder"), "x:b=999:c");

      expect(screen.getByText("b must be 1 to 900.")).toBeInTheDocument();
      expect(rtttl("Reminder")).toHaveAttribute("aria-invalid", "true");
      await waitFor(() => expect(saveButton()).toBeDisabled());
      expect(fetchMock).not.toHaveBeenCalled();

      await user.clear(rtttl("Reminder"));
      await user.type(rtttl("Reminder"), "x:b=900:c");
      await waitFor(() => expect(saveButton()).toBeEnabled());
      await user.click(saveButton());
      await waitFor(() => expect(fetchMock).toHaveBeenCalled());
      expect(sentBody().reminder_sound).toBe("x:b=900:c");
    });

    it("can't be saved with the numbers out of range", async () => {
      const user = userEvent.setup();
      render(<MultiStep_AddEditEntity_Step3_Todo controller="home_assistant" room_id={1} />);
      await user.type(screen.getByLabelText("Name"), "Alex");
      await user.click(haCombobox());
      await user.click(await screen.findByText("Alex routine"));
      await waitFor(() => expect(saveButton()).toBeEnabled());

      await user.clear(minutes());
      await user.type(minutes(), "241");
      await waitFor(() => expect(saveButton()).toBeDisabled());
      await user.clear(minutes());
      await user.type(minutes(), "240");
      await user.clear(pin());
      await user.type(pin(), "601");
      await waitFor(() => expect(saveButton()).toBeDisabled());
      await user.clear(pin());
      await user.type(pin(), "600");
      await waitFor(() => expect(saveButton()).toBeEnabled());
    });
  });
});
