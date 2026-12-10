import { useEffect, useRef, useState } from "react";
import { api } from "../../api/client";
import { suggestEntityName } from "../../lib/entityNames";
import { type IOptionType } from "../../stores/AvailableEntitiesStore";

/**
 * Fills the Name field from the Home Assistant entity picked above it: the entity's friendly name without the
 * room (or its Home Assistant area) in front, as the Home Assistant sync names entities.
 *
 * The name is only filled while it is empty or still holds the last suggestion, so a name the user typed, or the
 * stored name of an entity being edited, is never replaced.
 */
export function useNameSuggestion({
  room_id,
  controller,
  id,
  getName,
  setName,
}: {
  room_id: number;
  controller: string;
  /** The entity being edited, if any. Only a new entity looks up the room's names. */
  id?: number;
  getName: () => string | undefined;
  setName: (name: string) => void;
}) {
  const [roomNames, setRoomNames] = useState<string[]>([]);
  const lastSuggestion = useRef<string | null>(null);

  useEffect(() => {
    if (controller != "home_assistant" || id != null) return;
    let current = true;
    (async () => {
      const { data: room } = await api.GET("/rest/v2/rooms/{id}", { params: { path: { id: room_id } } });
      if (!current || !room) return;
      setRoomNames([room.friendly_name]);
      if (room.home_assistant_link != "linked" || !room.home_assistant_area_id) return;
      const { data: areas } = await api.GET("/rest/v2/home_assistant/areas");
      const area = areas?.find((candidate) => candidate.area_id == room.home_assistant_area_id);
      if (current && area) setRoomNames([room.friendly_name, area.name]);
    })().catch(() => {
      // Without the room's names the suggestion is the full friendly name, which is still a fine default.
    });
    return () => {
      current = false;
    };
  }, [room_id, controller, id]);

  /** Call with the option picked in the Home Assistant entity select. */
  return (option: IOptionType | null | undefined) => {
    // An entity without a friendly name is listed by its entity_id, which is no name to offer.
    if (!option || option.label == option.value) return;
    const name = (getName() ?? "").trim();
    if (name != "" && name != lastSuggestion.current) return;
    const suggestion = suggestEntityName(option.label, roomNames);
    lastSuggestion.current = suggestion;
    setName(suggestion);
  };
}
