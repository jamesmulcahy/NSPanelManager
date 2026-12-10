import { render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import MultiStep_AddEditEntity_Step3_Switch from "./entity_types/step3_edit_switch";
import { useAvailableEntitiesStore } from "../../stores/AvailableEntitiesStore";
import { useRoomEntitiesStore, type IEntityOrSceneData } from "../../stores/RoomEntitiesStore";
import { fakeServer, ok, type Handler } from "../HomeAssistantSyncPage/fakeServer";
import { area } from "../HomeAssistantSyncPage/testFixtures";

vi.mock("../NSPanelToastContainer", () => ({ Notify: vi.fn() }));

let server: ReturnType<typeof fakeServer>;

const option = (value: string, label: string) => ({ value, label, icon: "mdi-toggle-switch-variant", type: "home_assistant" });

function serve(room: { friendly_name: string; home_assistant_link?: string; home_assistant_area_id?: string }, routes: Record<string, Handler> = {}) {
  server = fakeServer({
    "GET /rest/v2/rooms/1": () => ok({ id: 1, home_assistant_link: "unset", ...room }),
    "GET /rest/v2/home_assistant/areas": () => ok([area({ area_id: "living", name: "Living Room", linked_room_id: 1 }), area({ area_id: "den", name: "Den" })]),
    ...routes,
  });
  vi.stubGlobal("fetch", server.fetchMock);
}

beforeEach(() => {
  useAvailableEntitiesStore.setState({
    status: "loaded",
    home_assistant_entities: [],
    home_assistant_options: [
      option("switch.lounge_fan", "Lounge Fan"),
      option("switch.lounge_lamp", "Lounge Lamp"),
      option("switch.living_room_tv", "Living Room TV"),
      option("switch.no_name", "switch.no_name"),
    ],
    openhab_items: [],
    openhab_options: [],
  });
  useRoomEntitiesStore.setState({ entities: [], scenes: [] });
  serve({ friendly_name: "Lounge" });
});

afterEach(() => vi.unstubAllGlobals());

async function pick(user: ReturnType<typeof userEvent.setup>, label: string) {
  await user.click(screen.getByRole("combobox"));
  await user.click(await screen.findByText(label));
}

const name = () => screen.getByLabelText<HTMLInputElement>("Name");

describe("name suggestion", () => {
  it("puts the Home Assistant entity above the name", () => {
    render(<MultiStep_AddEditEntity_Step3_Switch controller="home_assistant" room_id={1} />);

    const entity = screen.getByText("Home Assistant entity");
    expect(entity.compareDocumentPosition(name()) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
  });

  it("names the entity after its friendly name, without the room in front", async () => {
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Switch controller="home_assistant" room_id={1} />);
    await waitFor(() => expect(server.calls("GET", "/rest/v2/rooms/1")).toHaveLength(1));

    await pick(user, "Lounge Fan");
    expect(name().value).toBe("Fan");
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
  });

  it("also strips the room's Home Assistant area name", async () => {
    serve({ friendly_name: "Lounge", home_assistant_link: "linked", home_assistant_area_id: "living" });
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Switch controller="home_assistant" room_id={1} />);
    await waitFor(() => expect(server.calls("GET", "/rest/v2/home_assistant/areas")).toHaveLength(1));

    await pick(user, "Living Room TV");
    await waitFor(() => expect(name().value).toBe("TV"));
  });

  it("follows a change of entity while the name is still the suggestion", async () => {
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Switch controller="home_assistant" room_id={1} />);
    await waitFor(() => expect(server.calls("GET", "/rest/v2/rooms/1")).toHaveLength(1));

    await pick(user, "Lounge Fan");
    await pick(user, "Lounge Lamp");
    expect(name().value).toBe("Lamp");
  });

  it("keeps a name the user typed", async () => {
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Switch controller="home_assistant" room_id={1} />);

    await pick(user, "Lounge Fan");
    await user.clear(name());
    await user.type(name(), "Ceiling fan");
    await pick(user, "Lounge Lamp");
    expect(name().value).toBe("Ceiling fan");
  });

  it("offers nothing for an entity without a friendly name", async () => {
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Switch controller="home_assistant" room_id={1} />);

    await pick(user, "switch.no_name");
    expect(name().value).toBe("");
  });

  it("keeps the stored name of an entity being edited, and doesn't look up the room", async () => {
    useRoomEntitiesStore.setState({
      entities: [{ id: 9, friendly_name: "Big fan", type: "entity", entity_type: "switch", controller: "home_assistant", home_assistant_name: "switch.lounge_fan" } as unknown as IEntityOrSceneData],
    });
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Switch controller="home_assistant" room_id={1} id={9} />);
    await waitFor(() => expect(name().value).toBe("Big fan"));

    await pick(user, "Lounge Lamp");
    expect(name().value).toBe("Big fan");
    expect(server.calls("GET", "/rest/v2/rooms/1")).toHaveLength(0);
  });

  it("still suggests the full friendly name when the room can't be read", async () => {
    serve({ friendly_name: "Lounge" }, { "GET /rest/v2/rooms/1": () => ({ status: 500, body: { detail: "boom" } }) });
    const user = userEvent.setup();
    render(<MultiStep_AddEditEntity_Step3_Switch controller="home_assistant" room_id={1} />);

    await pick(user, "Lounge Fan");
    expect(name().value).toBe("Lounge Fan");
  });
});
