import { render, screen } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, describe, expect, it, vi } from "vitest";
import { fakeServer, ok, type Reply } from "./fakeServer";
import LabelledTiles from "./LabelledTiles";

const tile = { entity_id: "script.clean_room", name: "Clean Room", room_name: "Oliver" };

async function syncWith(reply: Reply) {
  vi.stubGlobal("fetch", fakeServer({ "POST /rest/v2/home_assistant/room_labels/sync": () => reply }).fetchMock);
  render(<LabelledTiles />);
  await userEvent.setup().click(screen.getByRole("button", { name: "Sync tiles now" }));
}

afterEach(() => vi.unstubAllGlobals());

describe("LabelledTiles", () => {
  it("reports what changed", async () => {
    await syncWith(ok({ created: [tile, tile], renamed: [], removed: [tile], label_errors: [] }));
    expect(await screen.findByRole("status")).toHaveTextContent("Tiles: 2 created, 1 removed.");
    expect(screen.queryByRole("alert")).not.toBeInTheDocument();
  });

  it("shows labels Home Assistant refused", async () => {
    await syncWith(ok({ created: [], renamed: [], removed: [], label_errors: ['"NSPanel: Alex": Unauthorized'] }));
    expect(await screen.findByRole("status")).toHaveTextContent("already up to date");
    expect(screen.getByRole("alert")).toHaveTextContent("Unauthorized");
  });

  it("shows Home Assistant's error", async () => {
    await syncWith({ status: 502, body: { detail: "Could not reach Home Assistant" } });
    expect(await screen.findByRole("alert")).toHaveTextContent("Could not reach Home Assistant");
  });
});
