import { render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { RoomLayout, RoomLayoutItem } from "../../api/client";
import { fakeServer, ok, type Handler } from "../HomeAssistantSyncPage/fakeServer";
import RoomLayoutCard, { moveItem } from "./RoomLayoutCard";
import { layoutErrorMessages } from "./roomLayout";
import { useAvailableEntitiesStore } from "../../stores/AvailableEntitiesStore";
import { useEntitiesPagesStore } from "../../stores/EntitiesPagesStore";
import { useSettingsStore } from "../../stores/SettingsStore";

vi.mock("../NSPanelToastContainer", () => ({ Notify: vi.fn() }));

type Settings = NonNullable<ReturnType<typeof useSettingsStore.getState>["settings"]>;

const item = (kind: "entity" | "scene", id: number, domain: string, name: string): RoomLayoutItem => ({ kind, id, domain, name });

// The "full" fixture room, trimmed: 3 lights, 1 media player, 2 covers, 1 thermostat, 4 scenes (11 tiles).
const ORDER: RoomLayoutItem[] = [
  item("entity", 1, "light", "Island"),
  item("entity", 2, "light", "Pendant"),
  item("entity", 3, "light", "Sconce"),
  item("entity", 4, "media_player", "Kitchen Sonos"),
  item("entity", 5, "cover", "Blinds"),
  item("entity", 6, "cover", "Door blind"),
  item("entity", 7, "thermostat", "Nest"),
  item("scene", 1, "scene", "Bright"),
  item("scene", 2, "scene", "Dinner"),
  item("scene", 3, "scene", "Off"),
  item("scene", 4, "scene", "Movie"),
];

let layout: RoomLayout;
let overrides: Record<string, Handler>;
let server: ReturnType<typeof fakeServer>;

const base = (): RoomLayout => ({
  density: 6,
  custom: false,
  group_names: { a: "Ceiling", b: "Table" },
  order: ORDER,
  overview_chips: [
    { kind: "scene", id: 1 },
    { kind: "scene", id: 2 },
  ],
});

function start() {
  server = fakeServer({
    "GET /rest/v2/rooms/7/layout": () => ok(layout),
    "PUT /rest/v2/rooms/7/layout": (request) => {
      const body = request.body as { density?: 4 | 6 | 8; order?: { kind: string; id: number }[]; group_names?: { a: string; b: string } };
      const order = body.order?.map((key) => ORDER.find((entry) => entry.kind === key.kind && entry.id === key.id)!);
      return ok({ ...layout, ...body, order: order ?? layout.order, custom: order ? true : layout.custom });
    },
    "POST /rest/v2/rooms/7/layout/reset": () => ok({ ...layout, custom: false }),
    ...overrides,
  });
  vi.stubGlobal("fetch", server.fetchMock);
}

beforeEach(() => {
  document.cookie = "csrftoken=token-123";
  layout = base();
  overrides = {};
  useSettingsStore.setState({ status: "loaded", settings: { home_assistant_token_set: true, openhab_token_set: true } as Settings });
  useAvailableEntitiesStore.setState({ status: "loaded", home_assistant_entities: [], home_assistant_options: [], openhab_items: [], openhab_options: [] });
  useEntitiesPagesStore.setState({ entities: [], scenes: [], entities_pages: [] });
});

afterEach(() => vi.unstubAllGlobals());

async function renderCard() {
  start();
  const user = userEvent.setup();
  render(<RoomLayoutCard roomId={7} />);
  await screen.findByText("Island");
  return user;
}

const puts = () => server.calls("PUT", "/rest/v2/rooms/7/layout");
const names = () => within(screen.getByRole("list", { name: "Tiles in order" })).getAllByRole("listitem").map((li) => li.textContent ?? "");

describe("the order", () => {
  it("shows a loading state, then the overview with its chips and the tiles by page", async () => {
    start();
    render(<RoomLayoutCard roomId={7} />);
    expect(screen.getByText(/Loading room layout/)).toBeInTheDocument();
    await screen.findByText("Island");

    expect(screen.getByText("Overview (page 1)")).toBeInTheDocument();
    const chips = within(screen.getByRole("list", { name: "Scene chips" })).getAllByRole("listitem");
    expect(chips.map((chip) => chip.textContent)).toEqual(["Bright", "Dinner"]);
    expect(screen.getByText("Automatic")).toBeInTheDocument();

    // 11 tiles at density 6: page 2 has six, page 3 has five.
    const rows = names();
    expect(rows).toHaveLength(11);
    expect(rows[0]).toMatch(/^Page 2/);
    expect(rows[0]).toContain("Island");
    expect(rows[5]).not.toMatch(/Page/);
    expect(rows[6]).toMatch(/^Page 3/);
    expect(rows[6]).toContain("Nest");
    expect(screen.queryByText("Page 4")).not.toBeInTheDocument();
  });

  it.each([
    [4, ["Page 2", "Page 3", "Page 4"], 8],
    [8, ["Page 2", "Page 3"], 8],
  ])("pages the tiles %i at a time", async (density, pageLabels) => {
    layout = { ...base(), density: density as 4 | 8 };
    await renderCard();

    for (const label of pageLabels) expect(screen.getByText(label)).toBeInTheDocument();
    expect(screen.queryByText(`Page ${pageLabels.length + 2}`)).not.toBeInTheDocument();
    expect(screen.getByRole("button", { name: String(density) })).toHaveAttribute("aria-pressed", "true");
  });

  it("shows the domain of each tile", async () => {
    await renderCard();
    expect(screen.getAllByText("Light")).toHaveLength(3);
    expect(screen.getByText("Media player")).toBeInTheDocument();
    expect(screen.getAllByText("Scene")).toHaveLength(4);
  });

  it("says so when the room has no tiles or chips", async () => {
    layout = { ...base(), order: [], overview_chips: [] };
    start();
    render(<RoomLayoutCard roomId={7} />);
    expect(await screen.findByText("This room has no tiles yet.")).toBeInTheDocument();
    expect(screen.getByText("No scene chips")).toBeInTheDocument();
  });

  it("shows why the layout failed to load, and retries", async () => {
    let fail = true;
    overrides["GET /rest/v2/rooms/7/layout"] = () => (fail ? { status: 404, body: { detail: "Not found." } } : ok(layout));
    start();
    const user = userEvent.setup();
    render(<RoomLayoutCard roomId={7} />);
    expect(await screen.findByText(/Couldn't load the room layout: Not found\./)).toBeInTheDocument();

    fail = false;
    await user.click(screen.getByRole("button", { name: "Retry" }));
    expect(await screen.findByText("Island")).toBeInTheDocument();
  });
});

describe("reordering", () => {
  it("moveItem moves one item and leaves the rest in order", () => {
    expect(moveItem([1, 2, 3, 4], 0, 2)).toEqual([2, 3, 1, 4]);
    expect(moveItem([1, 2, 3, 4], 3, 0)).toEqual([4, 1, 2, 3]);
    const same = [1, 2];
    expect(moveItem(same, 1, 1)).toBe(same);
    expect(moveItem(same, 0, 5)).toBe(same);
  });

  it("sends the full order and shows Custom", async () => {
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "Move Island down" }));

    await waitFor(() => expect(puts()).toHaveLength(1));
    expect(puts()[0].body).toEqual({
      order: [
        { kind: "entity", id: 2 },
        { kind: "entity", id: 1 },
        ...ORDER.slice(2).map(({ kind, id }) => ({ kind, id })),
      ],
    });
    expect(await screen.findByText("Custom")).toBeInTheDocument();
    expect(names()[0]).toContain("Pendant");
  });

  it("can't move the first tile up or the last tile down", async () => {
    await renderCard();
    expect(screen.getByRole("button", { name: "Move Island up" })).toBeDisabled();
    expect(screen.getByRole("button", { name: "Move Movie down" })).toBeDisabled();
  });

  it("shows the server's messages from a 400 and puts the order back", async () => {
    overrides["PUT /rest/v2/rooms/7/layout"] = () => ({ status: 400, body: { order: ["Missing: entity 12.", "Not in this room: scene 9."] } });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "Move Island down" }));

    const alert = await screen.findByRole("alert");
    expect(alert).toHaveTextContent("order: Missing: entity 12.");
    expect(alert).toHaveTextContent("order: Not in this room: scene 9.");
    expect(names()[0]).toContain("Island");
    expect(screen.getByText("Automatic")).toBeInTheDocument();
  });

  it("maps DRF error bodies to messages", () => {
    expect(layoutErrorMessages({ density: ["bad"] })).toEqual(["density: bad"]);
    expect(layoutErrorMessages({ group_names: { a: ["Too long."] } })).toEqual(["group_names a: Too long."]);
    expect(layoutErrorMessages({ detail: "Nope." })).toEqual(["Nope."]);
    expect(layoutErrorMessages({ non_field_errors: ["Odd."] })).toEqual(["Odd."]);
    expect(layoutErrorMessages(undefined, { status: 500 })).toEqual(["HTTP 500"]);
  });
});

describe("density", () => {
  it("sends the chosen density and shows the layout it returns", async () => {
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "4" }));

    await waitFor(() => expect(puts()).toHaveLength(1));
    expect(puts()[0].body).toEqual({ density: 4 });
    expect(await screen.findByText("Page 4")).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "4" })).toHaveAttribute("aria-pressed", "true");
    expect(screen.getByText("Automatic")).toBeInTheDocument();
  });

  it("does nothing when the current density is clicked", async () => {
    const user = await renderCard();
    await user.click(screen.getByRole("button", { name: "6" }));
    expect(puts()).toHaveLength(0);
  });
});

describe("reset", () => {
  it("is disabled while the order is automatic", async () => {
    await renderCard();
    expect(screen.getByRole("button", { name: "Reset to automatic" })).toBeDisabled();
  });

  it("posts a reset when custom, then shows Automatic", async () => {
    layout = { ...base(), custom: true };
    const user = await renderCard();
    expect(screen.getByText("Custom")).toBeInTheDocument();

    await user.click(screen.getByRole("button", { name: "Reset to automatic" }));

    await waitFor(() => expect(server.calls("POST", "/rest/v2/rooms/7/layout/reset")).toHaveLength(1));
    expect(await screen.findByText("Automatic")).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "Reset to automatic" })).toBeDisabled();
  });
});

describe("light group names", () => {
  it("starts from the room's names and saves both with a PUT", async () => {
    const user = await renderCard();
    const a = screen.getByLabelText("Light group A name");
    expect(a).toHaveValue("Ceiling");
    expect(screen.getByLabelText("Light group B name")).toHaveValue("Table");
    expect(screen.getByRole("button", { name: "Save names" })).toBeDisabled();

    await user.clear(a);
    await user.type(a, "  Downlights ");
    await user.click(screen.getByRole("button", { name: "Save names" }));

    await waitFor(() => expect(puts()).toHaveLength(1));
    expect(puts()[0].body).toEqual({ group_names: { a: "Downlights", b: "Table" } });
  });

  it("shows the server's message for a rejected name", async () => {
    overrides["PUT /rest/v2/rooms/7/layout"] = () => ({ status: 400, body: { group_names: { a: ["Ensure this field has no more than 30 characters."] } } });
    const user = await renderCard();
    await user.type(screen.getByLabelText("Light group A name"), "!");
    await user.click(screen.getByRole("button", { name: "Save names" }));

    expect(await screen.findByRole("alert")).toHaveTextContent("group_names a: Ensure this field has no more than 30 characters.");
  });
});

// The wizard tests click through several steps, which is slow when the whole suite runs in parallel.
describe("managing entities and scenes", { timeout: 20000 }, () => {
  const entity = (overrides: Record<string, unknown> = {}) => ({
    id: 1,
    friendly_name: "Island",
    type: "entity",
    entity_type: "light",
    room_id: 7,
    entities_page_id: 3,
    room_view_position: 2,
    controller: "home_assistant",
    home_assistant_name: "light.island",
    can_dim: true,
    can_color_temperature: false,
    can_rgb: false,
    controlled_by_nspanel_main_page: true,
    is_ceiling_light: false,
    light_group: "b",
    ...overrides,
  });
  const layoutGets = () => server.calls("GET", "/rest/v2/rooms/7/layout");

  it("shows the room's name for each light's group, and nothing for an ungrouped light or another type", async () => {
    layout = {
      ...base(),
      order: [{ ...ORDER[0], light_group: "a" }, { ...ORDER[1], light_group: "b" }, { ...ORDER[2], light_group: "" }, ...ORDER.slice(3)],
    };
    await renderCard();

    const rows = names();
    expect(rows[0]).toContain("Island");
    expect(rows[0]).toContain("Ceiling");
    expect(rows[1]).toContain("Table");
    expect(rows[2]).not.toMatch(/Ceiling|Table/);
    expect(rows[3]).not.toMatch(/Ceiling|Table/);
  });

  it("adds an entity without an entities page or slot, then refetches the layout", async () => {
    overrides["PUT /rest/entities/lights"] = () => ok({ status: "ok" });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: /Add entity/ }));
    const wizard = within(await screen.findByRole("dialog"));
    await user.click(wizard.getByText("Light"));
    await user.click(await wizard.findByText("Home Assistant"));
    await user.type(await screen.findByLabelText("Name"), "Reading lamp");
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
    const fetched = layoutGets().length; // the wizard reads the layout for the placement choice and the group names
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(server.calls("PUT", "/rest/entities/lights")).toHaveLength(1));
    const { values } = server.calls("PUT", "/rest/entities/lights")[0].body as { values: Record<string, unknown> };
    expect(values).toMatchObject({ room_id: 7, friendly_name: "Reading lamp", entity_type: "light" });
    expect(values).not.toHaveProperty("entities_page_id");
    expect(values).not.toHaveProperty("room_view_position");
    expect(values).not.toHaveProperty("placement"); // automatic room
    await waitFor(() => expect(layoutGets()).toHaveLength(fetched + 1));
  });

  it("asks where a new entity goes in a custom room and sends the answer", async () => {
    layout = { ...base(), custom: true };
    overrides["PUT /rest/entities/lights"] = () => ok({ status: "ok" });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: /Add entity/ }));
    const wizard = within(await screen.findByRole("dialog"));
    await user.click(wizard.getByText("Light"));
    await user.click(await wizard.findByText("Home Assistant"));
    await user.click(await wizard.findByRole("radio", { name: "At the end" }));
    await user.type(await screen.findByLabelText("Name"), "Reading lamp");
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(server.calls("PUT", "/rest/entities/lights")).toHaveLength(1));
    expect((server.calls("PUT", "/rest/entities/lights")[0].body as { values: Record<string, unknown> }).values).toMatchObject({ placement: "end" });
  });

  it("adds a scene without an entities page", async () => {
    overrides["PUT /rest/entities/scenes"] = () => ok({ status: "ok" });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: /Add scene/ }));
    const wizard = within(await screen.findByRole("dialog"));
    await user.click(await wizard.findByText("Home Assistant"));
    await user.type(await wizard.findByRole("textbox"), "Calm");
    await waitFor(() => expect(screen.getByRole("button", { name: "Save" })).toBeEnabled());
    const fetched = layoutGets().length;
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(server.calls("PUT", "/rest/entities/scenes")).toHaveLength(1));
    const body = server.calls("PUT", "/rest/entities/scenes")[0].body as Record<string, unknown>;
    expect(body).toMatchObject({ room_id: 7, friendly_name: "Calm", scene_type: "home_assistant" });
    expect(body).not.toHaveProperty("entities_page_id");
    await waitFor(() => expect(layoutGets()).toHaveLength(fetched + 1));
  });

  it("opens a light's edit form with its group and saves without moving it", async () => {
    overrides["GET /rest/entities/1"] = () => ok(entity());
    overrides["PUT /rest/entities/lights"] = () => ok({ status: "ok" });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "Edit Island" }));

    expect(await screen.findByRole("radio", { name: "Group B (Table)" })).toBeChecked();
    expect(screen.getByLabelText("Name")).toHaveValue("Island");
    const fetched = layoutGets().length; // the form reads the group names
    await user.click(screen.getByRole("radio", { name: "Group A (Ceiling)" }));
    await user.click(screen.getByRole("button", { name: "Save" }));

    await waitFor(() => expect(server.calls("PUT", "/rest/entities/lights")).toHaveLength(1));
    const { values } = server.calls("PUT", "/rest/entities/lights")[0].body as { values: Record<string, unknown> };
    expect(values).toMatchObject({ id: 1, light_group: "a", is_ceiling_light: true });
    expect(values).not.toHaveProperty("entities_page_id");
    expect(values).not.toHaveProperty("room_view_position");
    await waitFor(() => expect(layoutGets()).toHaveLength(fetched + 1));
  });

  it("opens a scene's edit form", async () => {
    overrides["GET /rest/scenes/2"] = () => ok({ status: "success", result: { id: 2, room_id: 7, friendly_name: "Dinner", type: "scene", controller: "home_assistant", backend_name: "scene.dinner", entities_page_id: 4, room_view_position: 1 } });
    overrides["PUT /rest/entities/scenes"] = () => ok({ status: "ok" });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "Edit Dinner" }));

    expect(await within(await screen.findByRole("dialog")).findByRole("textbox")).toHaveValue("Dinner");
    await user.click(screen.getByRole("button", { name: "Save" }));
    await waitFor(() => expect(server.calls("PUT", "/rest/entities/scenes")).toHaveLength(1));
    const body = server.calls("PUT", "/rest/entities/scenes")[0].body as Record<string, unknown>;
    expect(body).toMatchObject({ id: 2, backend_name: "scene.dinner", scene_type: "home_assistant" });
    expect(body).not.toHaveProperty("entities_page_id");
  });

  it("says why a row couldn't be opened", async () => {
    overrides["GET /rest/entities/1"] = () => ({ status: 500, body: { error: "Internal server error" } });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "Edit Island" }));

    expect(await screen.findByRole("alert")).toHaveTextContent("Couldn't load Island");
  });

  it("deletes an entity after a confirm, then refetches the layout", async () => {
    overrides["DELETE /rest/entities/1"] = () => ok({ status: "success" });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "Delete Island" }));
    expect(server.calls("DELETE", "/rest/entities/1")).toHaveLength(0);
    await user.click(within(screen.getByRole("dialog", { name: "Delete Island" })).getByRole("button", { name: "Delete" }));

    await waitFor(() => expect(server.calls("DELETE", "/rest/entities/1")).toHaveLength(1));
    await waitFor(() => expect(layoutGets()).toHaveLength(2));
  });

  it("deletes a scene through the scene endpoint", async () => {
    overrides["DELETE /rest/scenes/3"] = () => ok({ status: "success" });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "Delete Off" }));
    await user.click(within(screen.getByRole("dialog", { name: "Delete Off" })).getByRole("button", { name: "Delete" }));

    await waitFor(() => expect(server.calls("DELETE", "/rest/scenes/3")).toHaveLength(1));
  });

  it("keeps the row when the delete is cancelled", async () => {
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "Delete Island" }));
    await user.click(within(screen.getByRole("dialog", { name: "Delete Island" })).getByRole("button", { name: "Cancel" }));

    expect(screen.queryByRole("dialog", { name: "Delete Island" })).not.toBeInTheDocument();
    expect(server.requests.some((request) => request.method === "DELETE")).toBe(false);
  });

  it("shows why a delete failed and keeps the layout", async () => {
    overrides["DELETE /rest/entities/1"] = () => ({ status: 500, body: { error: "Internal server error" } });
    const user = await renderCard();

    await user.click(screen.getByRole("button", { name: "Delete Island" }));
    await user.click(within(screen.getByRole("dialog", { name: "Delete Island" })).getByRole("button", { name: "Delete" }));

    expect(await screen.findByRole("alert")).toHaveTextContent("Couldn't delete Island");
    expect(layoutGets()).toHaveLength(1);
  });
});
