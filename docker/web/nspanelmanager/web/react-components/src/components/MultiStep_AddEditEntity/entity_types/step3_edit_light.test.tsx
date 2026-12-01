import { render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import MultiStep_AddEditEntity_Step3_Light from "./step3_edit_light";
import { useAvailableEntitiesStore } from "../../../stores/AvailableEntitiesStore";
import { useRoomEntitiesStore, type IEntityOrSceneData } from "../../../stores/RoomEntitiesStore";
import { fakeServer, ok } from "../../HomeAssistantSyncPage/fakeServer";

vi.mock("../../NSPanelToastContainer", () => ({ Notify: vi.fn() }));

let server: ReturnType<typeof fakeServer>;

beforeEach(() => {
  document.cookie = "csrftoken=token-123";
  useAvailableEntitiesStore.setState({ status: "loaded", home_assistant_entities: [], home_assistant_options: [], openhab_items: [], openhab_options: [] });
  useRoomEntitiesStore.setState({ entities: [], scenes: [] });
  server = fakeServer({
    "GET /rest/v2/rooms/1/layout": () => ok({ density: 6, custom: false, group_names: { a: "Ceiling", b: "Sconces" }, order: [], overview_chips: [] }),
    "PUT /rest/entities/lights": () => ok({ status: "ok" }),
  });
  vi.stubGlobal("fetch", server.fetchMock);
});

afterEach(() => vi.unstubAllGlobals());

function renderForm(props: { id?: number; placement?: "group" | "end"; onComplete?: () => void } = {}) {
  return render(
    <MultiStep_AddEditEntity_Step3_Light controller="openhab" room_id={1} id={props.id} placement={props.placement} onComplete={props.onComplete} />,
  );
}

const saved = () => (server.calls("PUT", "/rest/entities/lights")[0].body as { values: Record<string, unknown> }).values;

describe("light group choice", () => {
  it("offers group A and B by the room's names, and None", async () => {
    renderForm();

    expect(await screen.findByRole("radio", { name: "Group A (Ceiling)" })).toBeInTheDocument();
    expect(screen.getByRole("radio", { name: "Group B (Sconces)" })).toBeInTheDocument();
    expect(screen.getByRole("radio", { name: "None" })).toBeChecked();
    expect(screen.queryByText("Ceiling light")).not.toBeInTheDocument();
  });

  it.each([
    ["Group A (Ceiling)", "a"],
    ["Group B (Sconces)", "b"],
    ["None", ""],
  ])("saves %s as light_group %j", async (label, group) => {
    const user = userEvent.setup();
    const onComplete = vi.fn();
    renderForm({ onComplete });
    // Start from another choice so the click is a change.
    await user.click(await screen.findByRole("radio", { name: group === "a" ? "Group B (Sconces)" : "Group A (Ceiling)" }));
    await user.type(screen.getByLabelText("Name"), "Lamp");
    await user.click(screen.getByRole("radio", { name: label }));
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(onComplete).toHaveBeenCalled());
    expect(saved()).toMatchObject({ light_group: group, friendly_name: "Lamp" });
    expect(saved()).not.toHaveProperty("is_ceiling_light");
    expect(saved()).not.toHaveProperty("placement");
  });

  it("starts an edit from the stored light_group", async () => {
    useRoomEntitiesStore.setState({
      entities: [{ id: 9, friendly_name: "Wall", type: "entity", entity_type: "light", controller: "openhab", controlled_by_nspanel_main_page: true, light_group: "b" } as IEntityOrSceneData],
    });
    renderForm({ id: 9 });

    expect(await screen.findByRole("radio", { name: "Group B (Sconces)" })).toBeChecked();
  });

  it("puts a light without a stored group in group B", async () => {
    useRoomEntitiesStore.setState({
      entities: [{ id: 9, friendly_name: "Old", type: "entity", entity_type: "light", controller: "openhab", controlled_by_nspanel_main_page: true } as IEntityOrSceneData],
    });
    renderForm({ id: 9 });

    expect(await screen.findByRole("radio", { name: "Group B (Sconces)" })).toBeChecked();
  });

  it("saves a new light", async () => {
    const user = userEvent.setup();
    renderForm();
    await user.type(await screen.findByLabelText("Name"), "Lamp");
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(server.calls("PUT", "/rest/entities/lights")).toHaveLength(1));
    expect(saved()).toMatchObject({ room_id: 1, friendly_name: "Lamp" });
  });

  it("edits a light", async () => {
    useRoomEntitiesStore.setState({
      entities: [{ id: 9, friendly_name: "Loose", type: "entity", entity_type: "light", controller: "openhab", controlled_by_nspanel_main_page: true, light_group: "a", room_id: 1, can_dim: false, can_color_temperature: false, can_rgb: false } as unknown as IEntityOrSceneData],
    });
    const user = userEvent.setup();
    renderForm({ id: 9 });

    expect(await screen.findByRole("radio", { name: "Group A (Ceiling)" })).toBeChecked();
    await user.click(screen.getByRole("radio", { name: "None" }));
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(server.calls("PUT", "/rest/entities/lights")).toHaveLength(1));
    expect(saved()).toMatchObject({ id: 9, light_group: "" });
  });

  it("sends the placement it is given", async () => {
    const user = userEvent.setup();
    renderForm({ placement: "end" });
    await user.type(await screen.findByLabelText("Name"), "Lamp");
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(server.calls("PUT", "/rest/entities/lights")).toHaveLength(1));
    expect(saved()).toMatchObject({ placement: "end" });
  });
});
