/**
 * Turning a Home Assistant friendly name into an NSPM entity name. A port of suggest_entity_name in
 * web/entity_names.py (used by the Home Assistant sync), so both ways of adding an entity offer the same name.
 */

// Characters that may sit between the room name and the rest of the name.
const SEPARATORS = String.raw`[\s\-:]+`;
const APOSTROPHES = "'’ʼ`";
// An optional possessive after a word: "Oliver’s", "Oliver's".
const POSSESSIVE = `(?:[${APOSTROPHES}]s)?`;

const escapeRegExp = (text: string) => text.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");

/** A regex matching roomName at the start of a name, ignoring case, ’s and spacing. */
function roomPattern(roomName: string): RegExp | null {
  // Drop possessives from the room name itself ("Oliver’s Bedroom" -> "Oliver Bedroom"), then allow them back anywhere.
  const cleaned = roomName.replace(new RegExp(`[${APOSTROPHES}]s\\b`, "gi"), "");
  const words = cleaned.split(/\s+/).filter(Boolean);
  if (words.length == 0) return null;
  const body = words.map((word) => escapeRegExp(word) + POSSESSIVE).join(String.raw`\s+`);
  return new RegExp(`^\\s*${body}(?=$|${SEPARATORS})`, "i");
}

/**
 * The name to offer for an entity: friendlyName without the room name in front.
 *
 * roomNames are the names to try removing (the NSPM room name and the HA area name). The longest name that
 * matches wins. Matching ignores case and ’s / 's, and the name must be followed by a space, "-" or ":" (so
 * "Kitchenette" is not stripped for "Kitchen"). If stripping would leave nothing, the full name is kept.
 */
export function suggestEntityName(friendlyName: string | null | undefined, roomNames: (string | null | undefined)[], maxLength = 255): string {
  const name = (friendlyName ?? "").trim();
  let result = name;
  const candidates = roomNames
    .map((roomName) => (roomName ?? "").trim())
    .filter((roomName) => roomName != "")
    .sort((a, b) => b.length - a.length);
  for (const roomName of candidates) {
    const match = roomPattern(roomName)?.exec(name);
    if (!match) continue;
    const remainder = name
      .slice(match[0].length)
      .replace(new RegExp(`^${SEPARATORS}`), "")
      .trim();
    // The whole name is the room name: keep it as is.
    if (remainder) result = remainder;
    break;
  }
  return result.slice(0, maxLength).trimEnd();
}
