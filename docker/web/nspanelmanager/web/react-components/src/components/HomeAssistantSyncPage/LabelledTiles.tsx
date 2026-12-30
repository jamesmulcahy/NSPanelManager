import { useState } from "react";
import { api, type RoomLabelSyncResult } from "../../api/client";
import { ErrorBanner } from "./common";
import { errorMessage } from "./sync";

function summary(result: RoomLabelSyncResult): string {
  const parts = (["created", "renamed", "removed"] as const).filter((kind) => result[kind].length > 0).map((kind) => `${result[kind].length} ${kind}`);
  return parts.length > 0 ? `Tiles: ${parts.join(", ")}.` : "Tiles are already up to date.";
}

/** Scripts and scenes with a room's label become tiles in that room. It runs by itself every few minutes; this runs it now. */
export default function LabelledTiles() {
  const [syncing, setSyncing] = useState(false);
  const [result, setResult] = useState<RoomLabelSyncResult | null>(null);
  const [problem, setProblem] = useState<string | null>(null);

  async function sync() {
    setSyncing(true);
    setResult(null);
    setProblem(null);
    try {
      const { data, error, response } = await api.POST("/rest/v2/home_assistant/room_labels/sync");
      if (data) setResult(data);
      else setProblem(errorMessage(error, response));
    } catch (caught) {
      setProblem(errorMessage(caught));
    } finally {
      setSyncing(false);
    }
  }

  return (
    <section aria-label="Labelled scripts and scenes" className="mb-4">
      <div className="flex items-center justify-between gap-4">
        <p>
          Give a script or scene the label <strong>NSPanel: room name</strong> in Home Assistant to show it as a tile in that room. Changes are picked up every few minutes.
        </p>
        <button type="button" className="btn btn-primary" disabled={syncing} onClick={sync}>
          {syncing ? "Syncing..." : "Sync tiles now"}
        </button>
      </div>
      {problem && <ErrorBanner message={problem} />}
      {result && <p role="status">{summary(result)}</p>}
      {result && result.label_errors.length > 0 && <ErrorBanner message={`Couldn't set up some room labels in Home Assistant. ${result.label_errors.join(" ")}`} />}
    </section>
  );
}
