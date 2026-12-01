import { render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import MultiStep_AddEditEntity_Step3_Light from "./step3_edit_light";
import { useAvailableEntitiesStore } from "../../../stores/AvailableEntitiesStore";
import { useEntitiesPagesStore, type IEntityOrSceneData } from "../../../stores/EntitiesPagesStore";
import { fakeServer, ok } from "../../HomeAssistantSyncPage/fakeServer";

vi.mock("../../NSPanelToastContainer", () => ({ Notify: vi.fn() }));

let server: ReturnType<typeof fakeServer>;

beforeEach(() => {
  document.cookie = "csrftoken=token-123";
  useAvailableEntitiesStore.setState({ status: "loaded", home_assistant_entities: [], home_assistant_options: [], openhab_items: [], openhab_options: [] });
  useEntitiesPagesStore.setState({ entities: [], scenes: [], entities_pages: [] });
  server = fakeServer({
    "GET /rest/v2/rooms/1/layout": () => ok({ density: 6, custom: false, group_names: { a: "Ceiling", b: "Sconces" }, order: [], overview_chips: [] }),
    "PUT /rest/entities/lights": () => ok({ status: "ok" }),
  });
  vi.stubGlobal("fetch", server.fetchMock);
});

afterEach(() => vi.unstubAllGlobals());

function renderForm(props: { id?: number; placement?: "group" | "end"; onComplete?: () => void; pageless?: boolean } = {}) {
  return render(
    <MultiStep_AddEditEntity_Step3_Light controller="openhab" room_id={1} entities_page_id={props.pageless ? undefined : 2} room_view_position={props.pageless ? undefined : 3} id={props.id} placement={props.placement} onComplete={props.onComplete} />,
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
    ["Group A (Ceiling)", "a", true],
    ["Group B (Sconces)", "b", false],
    ["None", "", false],
  ])("saves %s as light_group %j with is_ceiling_light %s", async (label, group, ceiling) => {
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
    expect(saved()).toMatchObject({ light_group: group, is_ceiling_light: ceiling, friendly_name: "Lamp" });
    expect(saved()).not.toHaveProperty("placement");
  });

  it("starts an edit from the stored light_group", async () => {
    useEntitiesPagesStore.setState({
      entities: [{ id: 9, friendly_name: "Wall", type: "entity", entity_type: "light", controller: "openhab", room_view_position: 0, entities_page_id: 2, controlled_by_nspanel_main_page: true, light_group: "b", is_ceiling_light: false } as IEntityOrSceneData],
    });
    renderForm({ id: 9 });

    expect(await screen.findByRole("radio", { name: "Group B (Sconces)" })).toBeChecked();
  });

  it("derives the group of an older light from is_ceiling_light", async () => {
    useEntitiesPagesStore.setState({
      entities: [{ id: 9, friendly_name: "Old", type: "entity", entity_type: "light", controller: "openhab", room_view_position: 0, entities_page_id: 2, controlled_by_nspanel_main_page: true, is_ceiling_light: true } as IEntityOrSceneData],
    });
    renderForm({ id: 9 });

    expect(await screen.findByRole("radio", { name: "Group A (Ceiling)" })).toBeChecked();
  });

  it("saves without an entities page or slot when it has none", async () => {
    const user = userEvent.setup();
    renderForm({ pageless: true });
    await user.type(await screen.findByLabelText("Name"), "Lamp");
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(server.calls("PUT", "/rest/entities/lights")).toHaveLength(1));
    expect(saved()).toMatchObject({ room_id: 1, friendly_name: "Lamp" });
    expect(saved()).not.toHaveProperty("entities_page_id");
    expect(saved()).not.toHaveProperty("room_view_position");
  });

  it("edits a light that is on no page", async () => {
    useEntitiesPagesStore.setState({
      entities: [{ id: 9, friendly_name: "Loose", type: "entity", entity_type: "light", controller: "openhab", controlled_by_nspanel_main_page: true, light_group: "a", is_ceiling_light: true, room_id: 1, can_dim: false, can_color_temperature: false, can_rgb: false } as unknown as IEntityOrSceneData],
    });
    const user = userEvent.setup();
    renderForm({ id: 9, pageless: true });

    expect(await screen.findByRole("radio", { name: "Group A (Ceiling)" })).toBeChecked();
    await user.click(screen.getByRole("radio", { name: "None" }));
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(server.calls("PUT", "/rest/entities/lights")).toHaveLength(1));
    expect(saved()).toMatchObject({ id: 9, light_group: "", is_ceiling_light: false });
    expect(saved()).not.toHaveProperty("entities_page_id");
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
