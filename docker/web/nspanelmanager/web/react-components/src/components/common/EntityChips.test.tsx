import { render } from "@testing-library/react";
import { describe, expect, it } from "vitest";
import { PanelChip, RoomChip } from "./EntityChips";
import { type INSPanelStatusData } from "../../stores/EntityStore";

describe("EntityChips", () => {
  it("links a panel chip to the panel's page", () => {
    const { getByText } = render(
      <PanelChip
        nspanel={
          { id: 7, name: "Office", state: "online" } as INSPanelStatusData
        }
      />,
    );

    expect(getByText("Office").getAttribute("href")).toBe("/nspanel/7");
  });

  it("links a room chip to the room's page", () => {
    const { getByText } = render(
      <RoomChip room={{ id: 3, friendly_name: "Kitchen" }} />,
    );

    expect(getByText("Kitchen").getAttribute("href")).toBe("/rooms/3/");
  });
});
