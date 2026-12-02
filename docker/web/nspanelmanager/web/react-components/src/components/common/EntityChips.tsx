import { Icon } from "@mdi/react";
import { mdiHomeOutline } from "@mdi/js";
import { type INSPanelStatusData } from "../../stores/EntityStore.ts";

// A panel as a chip with its status dot, linking to the panel's page. Used by the rooms list and the room page.
export const PanelChip = ({ nspanel }: { nspanel: INSPanelStatusData }) => {
  const state = nspanel.state;
  return (
    <div className="badge badge-md bg-base-300" data-testid="panel-chip">
      {(() => {
        if (state == "online") {
          return <span className="indicator-item status status-success"></span>;
        } else if (state == "offline") {
          return <span className="indicator-item status status-error"></span>;
        } else if (state == "rebooting") {
          return (
            <span className="indicator-item status status-info animate-pulse"></span>
          );
        } else if (state == "waiting") {
          return (
            <span className="indicator-item status status-info animate-pulse"></span>
          );
        } else if (
          state == "updating_fw" ||
          state == "updating_fs" ||
          state == "updating_tft"
        ) {
          return (
            <span className="indicator-item status status-info animate-pulse"></span>
          );
        } else {
          return (
            <span className="indicator-item status status-error animate-ping">
              Unknown state: {state}
            </span>
          );
        }
      })()}

      <a href={`/nspanel/${nspanel.id}`}>{nspanel.name}</a>
    </div>
  );
};

// A room as a chip linking to the room's page.
export const RoomChip = ({
  room,
}: {
  room: { id: number; friendly_name: string };
}) => (
  <div className="badge badge-md bg-base-300" data-testid="room-chip">
    <Icon path={mdiHomeOutline} className="w-3 h-3"></Icon>
    <a href={`/rooms/${room.id}/`}>{room.friendly_name}</a>
  </div>
);
