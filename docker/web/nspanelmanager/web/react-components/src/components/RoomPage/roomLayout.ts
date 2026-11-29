import { useEffect, useState } from "react";
import { api, type RoomLayout, type RoomLayoutItem } from "../../api/client";
import { errorMessage } from "../HomeAssistantSyncPage/sync";

/** Every message of a failed layout call: DRF's {"field": [messages]} shape, flattened to "field: message" lines. */
export function layoutErrorMessages(error: unknown, response?: { status: number }): string[] {
  if (error && typeof error === "object") {
    const lines: string[] = [];
    for (const [field, value] of Object.entries(error as Record<string, unknown>)) {
      const prefix = field === "detail" || field === "non_field_errors" ? "" : `${field}: `;
      if (typeof value === "string") lines.push(`${prefix}${value}`);
      else if (Array.isArray(value)) lines.push(...value.filter((entry): entry is string => typeof entry === "string").map((entry) => `${prefix}${entry}`));
      else if (value && typeof value === "object") {
        // group_names: {"a": ["..."]}
        for (const [key, inner] of Object.entries(value as Record<string, unknown>)) {
          if (Array.isArray(inner)) lines.push(...inner.filter((entry): entry is string => typeof entry === "string").map((entry) => `${field} ${key}: ${entry}`));
        }
      }
    }
    if (lines.length > 0) return lines;
  }
  return [errorMessage(error, response)];
}

/** The pages of the tiles after the overview: `density` tiles each, the same split the panel makes. */
export function pagesOf(order: RoomLayoutItem[], density: number): RoomLayoutItem[][] {
  const pages: RoomLayoutItem[][] = [];
  for (let i = 0; i < order.length; i += density) pages.push(order.slice(i, i + density));
  return pages;
}

export const GROUP_LABELS = { a: "Group A", b: "Group B" } as const;

/** Loads a room's layout once. `layout` stays null while loading and when the call fails (`error` says why). */
export function useRoomLayout(roomId: number | null | undefined) {
  const [layout, setLayout] = useState<RoomLayout | null>(null);
  const [error, setError] = useState<string | null>(null);
  useEffect(() => {
    if (roomId == null) return;
    let current = true;
    api
      .GET("/rest/v2/rooms/{id}/layout", { params: { path: { id: roomId } } })
      .then(({ data, error: failure, response }) => {
        if (!current) return;
        if (data) setLayout(data);
        else setError(errorMessage(failure, response));
      })
      .catch((caught) => current && setError(errorMessage(caught)));
    return () => {
      current = false;
    };
  }, [roomId]);
  return { layout, error };
}
