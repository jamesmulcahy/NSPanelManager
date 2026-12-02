import { useEffect } from "react";
import { useEntityStatesStore } from "../../stores/EntityStore";
import { RoomChip } from "../common/EntityChips";

// The panel page's link to the panel's room.
export default function NSPanelRoomLink({
  nspanel_mac,
}: {
  nspanel_mac: string;
}) {
  const { nspanels, rooms, status, fetchData } = useEntityStatesStore();
  useEffect(() => {
    if (status === "none") {
      fetchData();
    }
  }, [status, fetchData]);

  const room = rooms[nspanels[nspanel_mac]?.default_room_id];
  if (!room) return null;
  return (
    <div className="flex flex-wrap items-center gap-1 mt-1 text-xs">
      <span className="font-light">Room:</span>
      <RoomChip room={room}></RoomChip>
    </div>
  );
}
