import { useCallback, useEffect, useState } from "react";
import { DragDropProvider } from "@dnd-kit/react";
import { isSortable, useSortable } from "@dnd-kit/react/sortable";
import { api, getCookie, type RoomLayout, type RoomLayoutItem, type RoomLayoutUpdateRequest } from "../../api/client";
import { useEntitiesPagesStore, type IEntityOrSceneData } from "../../stores/EntitiesPagesStore";
import MultiStep_AddOrEditEntity from "../MultiStep_AddEditEntity/MultiStep_AddEditEntity";
import { ErrorBanner, Loading } from "../HomeAssistantSyncPage/common";
import { errorMessage } from "../HomeAssistantSyncPage/sync";
import { layoutErrorMessages, pagesOf } from "./roomLayout";

const DENSITIES = [4, 6, 8] as const;
const GROUP_NAME_MAX = 30;

const DOMAINS: Record<string, { icon: string; label: string }> = {
  light: { icon: "mdi-lightbulb", label: "Light" },
  media_player: { icon: "mdi-speaker", label: "Media player" },
  cover: { icon: "mdi-blinds", label: "Cover" },
  thermostat: { icon: "mdi-thermostat", label: "Thermostat" },
  switch: { icon: "mdi-toggle-switch", label: "Switch" },
  button: { icon: "mdi-gesture-tap-button", label: "Button" },
  scene: { icon: "mdi-palette", label: "Scene" },
};
const domainOf = (domain: string) => DOMAINS[domain] ?? { icon: "mdi-help-circle-outline", label: domain };

const keyOf = (item: { kind: string; id: number }) => `${item.kind}-${item.id}`;

/** The order with the item at `from` moved to `to`. */
export function moveItem<T>(order: T[], from: number, to: number): T[] {
  if (from === to || from < 0 || from >= order.length || to < 0 || to >= order.length) return order;
  const next = [...order];
  const [moved] = next.splice(from, 1);
  next.splice(to, 0, moved);
  return next;
}

/** What the add/edit dialog is open for. Without an id it adds. */
type Editor = { kind: "entity" | "scene"; id?: number };

/** An edit form must not send an entities page or slot, so the row keeps its own: leave them out of what the form starts from. */
function withoutPlacement<T extends object>(row: T): T {
  const rest: Record<string, unknown> = { ...(row as Record<string, unknown>) };
  delete rest.entities_page_id;
  delete rest.room_view_position;
  return rest as T;
}

function Row({ item, index, pageNumber, firstOfPage, disabled, last, groupName, onMove, onEdit, onDelete }: {
  item: RoomLayoutItem;
  index: number;
  pageNumber: number;
  firstOfPage: boolean;
  disabled: boolean;
  last: boolean;
  /** The room's name for the light's group, empty for an ungrouped light or another type. */
  groupName: string;
  onMove: (from: number, to: number) => void;
  onEdit: (item: RoomLayoutItem) => void;
  onDelete: (item: RoomLayoutItem) => void;
}) {
  const [handle, setHandle] = useState<Element | null>(null);
  const { ref } = useSortable({ id: keyOf(item), index, data: { type: "layout_item" }, handle, disabled });
  const domain = domainOf(item.domain);
  return (
    <li ref={ref} className="list-none">
      {firstOfPage && <div className="mt-3 mb-1 text-xs font-medium uppercase tracking-wide text-base-content/60">Page {pageNumber}</div>}
      <div className="flex items-center gap-2 rounded-md bg-base-200 p-2">
        <span
          ref={setHandle}
          className={`mdi mdi-drag text-xl ${disabled ? "text-base-content/30" : "cursor-grab"}`}
          title="Drag to reorder"
          aria-hidden="true"
        ></span>
        <span className={`mdi ${domain.icon} text-xl`} title={domain.label} aria-hidden="true"></span>
        <span className="text-xs text-base-content/60 w-24 shrink-0">{domain.label}</span>
        <button type="button" className="flex-1 truncate text-left cursor-pointer hover:underline" aria-label={`Edit ${item.name}`} disabled={disabled} onClick={() => onEdit(item)}>
          {item.name}
        </button>
        {groupName && <span className="badge badge-outline badge-sm">{groupName}</span>}
        <button type="button" className="btn btn-ghost btn-xs btn-square" aria-label={`Move ${item.name} up`} disabled={disabled || index === 0} onClick={() => onMove(index, index - 1)}>
          <span className="mdi mdi-chevron-up"></span>
        </button>
        <button type="button" className="btn btn-ghost btn-xs btn-square" aria-label={`Move ${item.name} down`} disabled={disabled || last} onClick={() => onMove(index, index + 1)}>
          <span className="mdi mdi-chevron-down"></span>
        </button>
        <button type="button" className="btn btn-ghost btn-xs btn-square text-error" aria-label={`Delete ${item.name}`} disabled={disabled} onClick={() => onDelete(item)}>
          <span className="mdi mdi-delete"></span>
        </button>
      </div>
    </li>
  );
}

/**
 * The room's tile order, density and light group names (PUT /rest/v2/rooms/<id>/layout). Every
 * successful call returns the new layout, which is what the card then shows.
 */
export default function RoomLayoutCard({ roomId }: { roomId: number }) {
  const [layout, setLayout] = useState<RoomLayout | null>(null);
  const [loadError, setLoadError] = useState<string | null>(null);
  const [errors, setErrors] = useState<string[]>([]);
  const [saving, setSaving] = useState(false);
  const [names, setNames] = useState({ a: "", b: "" });
  const [editor, setEditor] = useState<Editor | null>(null);
  const [deleting, setDeleting] = useState<RoomLayoutItem | null>(null);

  const adopt = useCallback((next: RoomLayout) => {
    setLayout(next);
    setNames(next.group_names);
  }, []);

  const load = useCallback(() => {
    setLoadError(null);
    api
      .GET("/rest/v2/rooms/{id}/layout", { params: { path: { id: roomId } } })
      .then(({ data, error, response }) => {
        if (data) adopt(data);
        else setLoadError(errorMessage(error, response));
      })
      .catch((caught) => setLoadError(errorMessage(caught)));
  }, [roomId, adopt]);

  useEffect(load, [load]);

  /** Runs a layout call; shows its 400 messages or adopts the layout it returns. Resolves true on success. */
  async function run(call: () => Promise<{ data?: RoomLayout; error?: unknown; response: Response }>): Promise<boolean> {
    setSaving(true);
    setErrors([]);
    try {
      const { data, error, response } = await call();
      if (data) {
        adopt(data);
        return true;
      }
      setErrors(layoutErrorMessages(error, response));
    } catch (caught) {
      setErrors([errorMessage(caught)]);
    } finally {
      setSaving(false);
    }
    return false;
  }

  const update = (body: RoomLayoutUpdateRequest) => run(() => api.PUT("/rest/v2/rooms/{id}/layout", { params: { path: { id: roomId } }, body }));
  const reset = () => run(() => api.POST("/rest/v2/rooms/{id}/layout/reset", { params: { path: { id: roomId } } }));

  /** Sends the full order with the item at `from` moved to `to`. Shown at once; put back if the server refuses. */
  async function reorder(from: number, to: number) {
    if (!layout || saving) return;
    const order = moveItem(layout.order, from, to);
    if (order === layout.order) return;
    const before = layout;
    setLayout({ ...layout, order, custom: true });
    const ok = await update({ order: order.map(({ kind, id }) => ({ kind, id })) });
    if (!ok) setLayout(before);
  }

  /** Opens the edit form for a row. The form reads the row from the entities store, which only has rows on a page, so load it from the server first. */
  async function edit(item: RoomLayoutItem) {
    setErrors([]);
    try {
      const response = await fetch(item.kind === "scene" ? `/rest/scenes/${item.id}` : `/rest/entities/${item.id}`, { credentials: "same-origin", headers: { "X-CSRFToken": getCookie("csrftoken") } });
      const body = await response.json();
      if (!response.ok) throw new Error(body?.message ?? body?.error ?? `HTTP ${response.status}`);
      if (item.kind === "scene") {
        const scene = body.result;
        useEntitiesPagesStore.getState().upsertScene(withoutPlacement({ ...scene, scene_type: scene.controller }) as IEntityOrSceneData);
      } else {
        useEntitiesPagesStore.getState().upsertEntity(withoutPlacement(body) as IEntityOrSceneData);
      }
      setEditor({ kind: item.kind, id: item.id });
    } catch (caught) {
      setErrors([`Couldn't load ${item.name}: ${errorMessage(caught)}`]);
    }
  }

  async function confirmDelete(item: RoomLayoutItem) {
    setDeleting(null);
    setSaving(true);
    setErrors([]);
    try {
      const response = await fetch(item.kind === "scene" ? `/rest/scenes/${item.id}` : `/rest/entities/${item.id}`, {
        method: "DELETE",
        credentials: "same-origin",
        headers: { "X-CSRFToken": getCookie("csrftoken") },
      });
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      load();
    } catch (caught) {
      setErrors([`Couldn't delete ${item.name}: ${errorMessage(caught)}`]);
    } finally {
      setSaving(false);
    }
  }

  if (loadError) return <ErrorBanner message={`Couldn't load the room layout: ${loadError}`} onRetry={load} />;
  if (!layout) return <Loading text="Loading room layout..." />;

  const pages = pagesOf(layout.order, layout.density);
  const nameOf = (key: { kind: string; id: number }) => layout.order.find((item) => item.kind === key.kind && item.id === key.id)?.name ?? "";
  const namesDirty = names.a.trim() !== layout.group_names.a || names.b.trim() !== layout.group_names.b;
  const namesTooLong = names.a.trim().length > GROUP_NAME_MAX || names.b.trim().length > GROUP_NAME_MAX;

  return (
    <section aria-label="Room layout">
      <div className="flex flex-wrap items-center gap-2 mb-4">
        <span className="text-xl">Room layout</span>
        <span className={`badge ${layout.custom ? "badge-info" : "badge-neutral"}`}>{layout.custom ? "Custom" : "Automatic"}</span>
        <div className="flex-1"></div>
        <button type="button" className="btn btn-sm btn-info" disabled={saving} onClick={() => setEditor({ kind: "entity" })}>
          <span className="mdi mdi-plus"></span>Add entity
        </button>
        <button type="button" className="btn btn-sm btn-info" disabled={saving} onClick={() => setEditor({ kind: "scene" })}>
          <span className="mdi mdi-plus"></span>Add scene
        </button>
        <button type="button" className="btn btn-sm btn-neutral" disabled={!layout.custom || saving} onClick={reset}>
          Reset to automatic
        </button>
      </div>

      {errors.length > 0 && (
        <div role="alert" className="alert alert-error my-2 flex-col items-start">
          {errors.map((message) => (
            <span key={message}>{message}</span>
          ))}
        </div>
      )}

      <div className="flex flex-wrap items-center gap-2 mb-4">
        <span className="text-sm font-medium" id="room_layout_density_label">
          Tiles per page
        </span>
        <div className="join" role="group" aria-labelledby="room_layout_density_label">
          {DENSITIES.map((density) => (
            <button
              key={density}
              type="button"
              className={`btn btn-sm join-item ${layout.density === density ? "btn-active btn-accent" : ""}`}
              aria-pressed={layout.density === density}
              disabled={saving}
              onClick={() => layout.density !== density && update({ density })}
            >
              {density}
            </button>
          ))}
        </div>
      </div>

      <form
        className="grid gap-2 sm:grid-cols-[1fr_1fr_auto] items-end mb-4"
        onSubmit={(event) => {
          event.preventDefault();
          update({ group_names: { a: names.a.trim(), b: names.b.trim() } });
        }}
      >
        <label className="block text-sm font-medium">
          Light group A name
          <input
            className="outline-none bg-base-300 border-neutral rounded-md border focus:border-accent block w-full text-sm p-2.5 mt-1"
            type="text"
            maxLength={GROUP_NAME_MAX}
            value={names.a}
            onChange={(event) => setNames({ ...names, a: event.target.value })}
          />
        </label>
        <label className="block text-sm font-medium">
          Light group B name
          <input
            className="outline-none bg-base-300 border-neutral rounded-md border focus:border-accent block w-full text-sm p-2.5 mt-1"
            type="text"
            maxLength={GROUP_NAME_MAX}
            value={names.b}
            onChange={(event) => setNames({ ...names, b: event.target.value })}
          />
        </label>
        <button type="submit" className="btn btn-success" disabled={!namesDirty || namesTooLong || saving}>
          Save names
        </button>
      </form>

      <div className="mb-2 rounded-md border border-neutral p-2">
        <div className="text-xs font-medium uppercase tracking-wide text-base-content/60">Overview (page 1)</div>
        {layout.overview_chips.length > 0 ? (
          <ul className="flex flex-wrap gap-1 mt-1" aria-label="Scene chips">
            {layout.overview_chips.map((chip) => (
              <li key={keyOf(chip)} className="badge badge-outline list-none">
                {nameOf(chip)}
              </li>
            ))}
          </ul>
        ) : (
          <span className="text-sm text-base-content/50">No scene chips</span>
        )}
      </div>

      {layout.order.length === 0 ? (
        <p className="text-base-content/50">This room has no tiles yet.</p>
      ) : (
        <DragDropProvider
          onDragEnd={(event) => {
            if (event.canceled) return;
            const { source } = event.operation;
            if (source && isSortable(source)) reorder(source.initialIndex, source.index);
          }}
        >
          <ul className="flex flex-col gap-1 p-0" aria-label="Tiles in order">
            {pages.flatMap((page, pageIndex) =>
              page.map((item, i) => {
                const index = pageIndex * layout.density + i;
                return (
                  <Row
                    key={keyOf(item)}
                    item={item}
                    index={index}
                    pageNumber={pageIndex + 2}
                    firstOfPage={i === 0}
                    disabled={saving}
                    last={index === layout.order.length - 1}
                    groupName={item.light_group === "a" || item.light_group === "b" ? layout.group_names[item.light_group] : ""}
                    onMove={reorder}
                    onEdit={edit}
                    onDelete={setDeleting}
                  />
                );
              }),
            )}
          </ul>
        </DragDropProvider>
      )}

      {editor && (
        <MultiStep_AddOrEditEntity
          key={`${editor.kind}-${editor.id ?? "new"}`}
          room_id={roomId}
          kind={editor.kind}
          type={editor.kind}
          id={editor.id}
          opened={true}
          setOpened={(opened) => !opened && setEditor(null)}
          onComplete={() => {
            setEditor(null);
            load();
          }}
        />
      )}

      {deleting && (
        <dialog open className="modal" aria-label={`Delete ${deleting.name}`}>
          <div className="modal-box bg-base-100 text-base-content">
            <p>
              Delete <strong>{deleting.name}</strong>? It is removed from the room and its panels.
            </p>
            <div className="modal-action">
              <button type="button" className="btn" onClick={() => setDeleting(null)}>
                Cancel
              </button>
              <button type="button" className="btn btn-error" onClick={() => confirmDelete(deleting)}>
                Delete
              </button>
            </div>
          </div>
        </dialog>
      )}
    </section>
  );
}
