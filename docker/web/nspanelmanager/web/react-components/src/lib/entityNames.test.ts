import { describe, expect, it } from "vitest";
import { suggestEntityName } from "./entityNames";

// The same cases as web/tests/test_entity_names.py, so the two ports agree.
describe("suggestEntityName", () => {
  it.each<[string | null, (string | null)[], string]>([
    ["Kitchen Island Light", ["Kitchen"], "Island Light"],
    ["kitchen island light", ["KITCHEN"], "island light"],
    ["Kitchen - Island Light", ["Kitchen"], "Island Light"],
    ["Kitchen: Island Light", ["Kitchen"], "Island Light"],
    ["Kitchen:Island", ["Kitchen"], "Island"],
    ["Kitchen   Island", ["Kitchen"], "Island"],
    ["Oliver’s Bedroom Main Lights", ["Oliver Bedroom", "Oliver’s Bedroom"], "Main Lights"],
    ["Oliver's Bedroom Main Lights", ["Oliver’s Bedroom"], "Main Lights"],
    ["Oliver’s Bedroom Main Lights", ["Oliver Bedroom"], "Main Lights"],
    ["Alex's Lamp", ["Alex"], "Lamp"],
    ["Alexs Lamp", ["Alex"], "Alexs Lamp"],
    ["Laundry Room Main Lights", ["Laundry", "Laundry Room"], "Main Lights"],
    ["Laundry Room Main Lights", ["Laundry Room", "Laundry"], "Main Lights"],
    ["Kitchenette Light", ["Kitchen"], "Kitchenette Light"],
    ["Island Kitchen Light", ["Kitchen"], "Island Kitchen Light"],
    ["Kitchen", ["Kitchen"], "Kitchen"],
    ["Kitchen -", ["Kitchen"], "Kitchen -"],
    ["Kitchen’s", ["Kitchen"], "Kitchen’s"],
    ["Garage Main Lights", [], "Garage Main Lights"],
    ["Garage Main Lights", ["", null, "  "], "Garage Main Lights"],
    ["  Kitchen Island  ", ["Kitchen"], "Island"],
    ["Master Bedroom Ceiling Fan Light", ["Master Bedroom"], "Ceiling Fan Light"],
    ["Living Room", ["Living", "Living Room"], "Living Room"],
    ["Front Porch Overhead Light", ["Porch", "Front Porch"], "Overhead Light"],
    ["Porch Light", ["Porch", "Front Porch"], "Light"],
    ["Room (1) Light", ["Room (1)"], "Light"],
    ["", ["Kitchen"], ""],
    [null, ["Kitchen"], ""],
  ])("%j in %j -> %j", (friendlyName, rooms, expected) => {
    expect(suggestEntityName(friendlyName, rooms)).toBe(expected);
  });

  it("cuts to max length", () => {
    expect(suggestEntityName("Kitchen " + "x".repeat(20), ["Kitchen"], 10)).toBe("x".repeat(10));
    expect(suggestEntityName("Kitchen abcd efgh", ["Kitchen"], 5)).toBe("abcd");
    expect(suggestEntityName("y".repeat(400), [])).toHaveLength(255);
  });
});
