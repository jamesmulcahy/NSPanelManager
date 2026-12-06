import { render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import MultiStep_AddOrEditEntity from "./MultiStep_AddEditEntity";
import { useAvailableEntitiesStore } from "../../stores/AvailableEntitiesStore";
import { useRoomEntitiesStore, type IEntityOrSceneData } from "../../stores/RoomEntitiesStore";
import { useSettingsStore } from "../../stores/SettingsStore";

vi.mock("../NSPanelToastContainer", () => ({ Notify: vi.fn() }));

type Settings = NonNullable<ReturnType<typeof useSettingsStore.getState>["settings"]>;

function renderWizard(id?: number) {
  return render(
    <MultiStep_AddOrEditEntity room_id={1} id={id} opened={true} setOpened={() => {}} />,
  );
}

beforeEach(() => {
  // Both Home Assistant and OpenHAB are configured, so the controller step is limited only by the entity type.
  useSettingsStore.setState({ status: "loaded", settings: { home_assistant_token_set: true, openhab_token_set: true } as Settings });
  useAvailableEntitiesStore.setState({ status: "loaded", home_assistant_entities: [], home_assistant_options: [], openhab_items: [], openhab_options: [] });
  useRoomEntitiesStore.setState({ entities: [], scenes: [] });
});

describe("add or edit entity wizard", () => {
  it("only offers Home Assistant as the controller for a media player", async () => {
    const user = userEvent.setup();
    renderWizard();

    await user.click(screen.getByText("Media player"));

    expect(await screen.findByText("Home Assistant")).toBeInTheDocument();
    expect(screen.queryByText("OpenHAB")).not.toBeInTheDocument();
    expect(screen.queryByText("NSPanel Manager")).not.toBeInTheDocument();
  });

  it("offers OpenHAB for other entity types when it is configured", async () => {
    // Guards the test above: OpenHAB missing for media players must come from the entity type, not the settings.
    const user = userEvent.setup();
    renderWizard();

    await user.click(screen.getByText("Light"));

    expect(await screen.findByText("OpenHAB")).toBeInTheDocument();
  });

  it("offers both controllers for a cover", async () => {
    const user = userEvent.setup();
    renderWizard();

    await user.click(screen.getByText("Cover / blind"));

    expect(await screen.findByText("Home Assistant")).toBeInTheDocument();
    expect(screen.getByText("OpenHAB")).toBeInTheDocument();
  });

  it("offers a to-do list with Home Assistant as its only controller", async () => {
    const user = userEvent.setup();
    renderWizard();

    await user.click(screen.getByText("To-do list"));

    expect(await screen.findByText("Home Assistant")).toBeInTheDocument();
    expect(screen.queryByText("OpenHAB")).not.toBeInTheDocument();
    expect(screen.queryByText("NSPanel Manager")).not.toBeInTheDocument();

    await user.click(screen.getByText("Home Assistant"));
    expect(await screen.findByText("Home Assistant entity")).toBeInTheDocument();
  });

  it("goes from the cover type to the cover form", async () => {
    const user = userEvent.setup();
    renderWizard();

    await user.click(screen.getByText("Cover / blind"));
    await user.click(await screen.findByText("Home Assistant"));

    expect(await screen.findByText("Home Assistant entity")).toBeInTheDocument();
  });

  it("goes from the media player type to the media player form", async () => {
    const user = userEvent.setup();
    renderWizard();

    await user.click(screen.getByText("Media player"));
    await user.click(await screen.findByText("Home Assistant"));

    expect(await screen.findByLabelText(/Standalone device/)).toBeChecked();
  });

  it("opens an existing media player straight on its form", async () => {
    useRoomEntitiesStore.setState({
      entities: [
        {
          id: 7,
          friendly_name: "Kitchen speakers",
          type: "entity",
          entity_type: "media_player",
          room_id: 1,
          controller: "home_assistant",
          controlled_by_nspanel_main_page: false,
          home_assistant_name: "media_player.kitchen_zone",
          volume_step: 5,
          source_volume_strategy: "none",
          source_entity_attribute: "",
          source_volume_attribute: "",
        } as IEntityOrSceneData,
      ],
    });
    renderWizard(7);

    expect(await screen.findByDisplayValue("Kitchen speakers")).toBeInTheDocument();
    expect(screen.queryByText("Media player")).not.toBeInTheDocument();
  });
});

describe("placement in a custom-ordered room (D13)", () => {
  function serveLayout(custom: boolean) {
    const calls: string[] = [];
    vi.stubGlobal(
      "fetch",
      vi.fn(async (input: Request | string) => {
        const url = typeof input === "string" ? input : new URL(input.url).pathname;
        calls.push(url);
        return new Response(JSON.stringify({ density: 6, custom, group_names: { a: "A", b: "B" }, order: [], overview_chips: [] }), {
          status: 200,
          headers: { "Content-Type": "application/json" },
        });
      }),
    );
    return calls;
  }

  afterEach(() => vi.unstubAllGlobals());

  async function toLightForm() {
    const user = userEvent.setup();
    renderWizard();
    await user.click(screen.getByText("Light"));
    await user.click(await screen.findByText("OpenHAB"));
    await screen.findByText("Light group");
    return user;
  }

  it("offers with-other-lights and at-the-end when the room is custom", async () => {
    serveLayout(true);
    await toLightForm();

    expect(await screen.findByRole("radio", { name: "With other lights" })).toBeChecked();
    expect(screen.getByRole("radio", { name: "At the end" })).not.toBeChecked();
  });

  it("hides the choice when the room is automatic", async () => {
    const calls = serveLayout(false);
    await toLightForm();
    await waitFor(() => expect(calls).toContain("/rest/v2/rooms/1/layout"));

    expect(screen.queryByRole("radio", { name: "At the end" })).not.toBeInTheDocument();
  });

  it("never offers the choice when editing", async () => {
    serveLayout(true);
    useRoomEntitiesStore.setState({
      entities: [{ id: 5, friendly_name: "Lamp", type: "entity", entity_type: "light", controller: "openhab", controlled_by_nspanel_main_page: true } as IEntityOrSceneData],
    });
    renderWizard(5);
    await screen.findByText("Light group");

    expect(screen.queryByRole("radio", { name: "At the end" })).not.toBeInTheDocument();
  });
});
