import type { Placement } from "../../api/client";

/** D13: where a new entity goes in a custom-ordered room. */
export default function PlacementChoice({
  value,
  onChange,
  typeLabel,
}: {
  value: Placement;
  onChange: (placement: Placement) => void;
  /** The plural type shown in the first option, e.g. "lights". Omitted when several types are added at once. */
  typeLabel?: string;
}) {
  return (
    <fieldset className="fieldset my-4" aria-label="Placement in the room's order">
      <legend className="block mb-2 text-sm font-medium">This room has a custom tile order. Where should the new tile go?</legend>
      <label className="label cursor-pointer justify-start gap-2">
        <input type="radio" className="radio radio-sm" name="placement" checked={value === "group"} onChange={() => onChange("group")} />
        <span>{typeLabel ? `With other ${typeLabel}` : "With other tiles of the same type"}</span>
      </label>
      <label className="label cursor-pointer justify-start gap-2">
        <input type="radio" className="radio radio-sm" name="placement" checked={value === "end"} onChange={() => onChange("end")} />
        <span>At the end</span>
      </label>
    </fieldset>
  );
}
