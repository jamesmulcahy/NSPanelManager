"""
Tiles from Home Assistant labels. Every room has a label in Home Assistant, "NSPanel: <room>", and a script
or scene that carries it is a tile in that room; with several labels it is in several rooms.

NSPM creates the labels and renames one when its room is renamed. It never deletes a label. Only scenes
with label_synced set are renamed or deleted here, so the ones a user added by hand are left alone.

Everything is read from Home Assistant's registries, not its states: the registries are complete while Home
Assistant is still starting, so a restart never looks like "the scripts are gone". Any failed read
raises before the database is touched.
"""

import logging

from django.db import transaction

from web.apps import send_mqttmanager_reload_command
from web.home_assistant_api import HomeAssistantError
from web.home_assistant_websocket import HomeAssistantCommandError, HomeAssistantWebsocket
from web.models import Room, Scene

logger = logging.getLogger(__name__)

LABEL_PREFIX = "NSPanel: "
LABEL_ICON = "mdi:tablet-dashboard"
TILE_DOMAINS = ("script", "scene")
_NAME_MAX = Scene._meta.get_field("friendly_name").max_length


def _save_label(room, label_id, name):
    """update(), not save(): the room's tile order doesn't depend on it, and room may be stale by now."""
    if (room.home_assistant_label_id, room.home_assistant_label_name) != (label_id, name):
        Room.objects.filter(pk=room.pk).update(home_assistant_label_id=label_id, home_assistant_label_name=name)
        room.home_assistant_label_id, room.home_assistant_label_name = label_id, name


def _sync_labels(ha, rooms, labels):
    """Give every room its label. Returns the messages of the ones Home Assistant refused."""
    by_id = {label["label_id"]: label["name"] for label in labels}
    # Home Assistant compares label names without case and spaces.
    by_name = {_normalized(label["name"]): label["label_id"] for label in labels}
    claimed = {room.home_assistant_label_id for room in rooms if room.home_assistant_label_id in by_id}
    errors = []
    for room in rooms:
        wanted = LABEL_PREFIX + room.friendly_name
        try:
            if room.home_assistant_label_id in by_id:
                if room.home_assistant_label_name != wanted:  # The room was renamed
                    if by_id[room.home_assistant_label_id] != wanted:
                        ha.command("config/label_registry/update", label_id=room.home_assistant_label_id, name=wanted)
                    _save_label(room, room.home_assistant_label_id, wanted)
                continue
            label_id = by_name.get(_normalized(wanted))
            if label_id is None:
                label_id = ha.command("config/label_registry/create", name=wanted, icon=LABEL_ICON)["label_id"]
                by_name[_normalized(wanted)] = label_id
                logger.info("Created the Home Assistant label %r", wanted)
            elif label_id in claimed:
                errors.append(f'"{wanted}": the label already belongs to another room.')
                continue
            claimed.add(label_id)
            _save_label(room, label_id, wanted)
        except HomeAssistantCommandError as e:
            errors.append(f'"{wanted}": {e}')
    return errors


def _normalized(name):
    return name.casefold().replace(" ", "")


def _tile_name(entity):
    return (entity.get("name") or entity.get("original_name") or entity["entity_id"])[:_NAME_MAX]


def _sync_tiles(rooms, entities):
    result = {"created": [], "renamed": [], "removed": []}

    def report(kind, scene, room):
        result[kind].append({"entity_id": scene.backend_name, "name": scene.friendly_name, "room_name": room.friendly_name})

    tiles = [e for e in entities if e["entity_id"].split(".")[0] in TILE_DOMAINS and not e.get("disabled_by")]
    with transaction.atomic():
        for room in Room.objects.filter(pk__in=[r.pk for r in rooms]).order_by("displayOrder", "id"):
            label = room.home_assistant_label_id
            wanted = {e["entity_id"]: _tile_name(e) for e in tiles if label and label in e["labels"]}
            by_hand = set(Scene.objects.filter(room=room, scene_type="home_assistant", label_synced=False).values_list("backend_name", flat=True))
            existing = set()
            for scene in Scene.objects.filter(room=room, label_synced=True).order_by("id"):
                name = wanted.get(scene.backend_name)
                if name is None or scene.backend_name in by_hand or scene.backend_name in existing:
                    report("removed", scene, room)
                    scene.delete()
                    continue
                existing.add(scene.backend_name)
                if scene.friendly_name != name:
                    scene.friendly_name = name
                    scene.save()
                    report("renamed", scene, room)
            for entity_id, name in sorted(wanted.items()):
                if entity_id not in existing and entity_id not in by_hand:
                    report("created", Scene.objects.create(room=room, scene_type="home_assistant", backend_name=entity_id, friendly_name=name, label_synced=True), room)
    return result


def sync():
    """Bring labels and tiles up to date. Raises HomeAssistantError, with the tiles untouched, if Home Assistant can't be read."""
    rooms = list(Room.objects.order_by("displayOrder", "id"))
    with HomeAssistantWebsocket() as ha:
        labels = ha.command("config/label_registry/list")
        entities = ha.command("config/entity_registry/list")
        if not isinstance(labels, list) or not isinstance(entities, list):
            raise HomeAssistantError("Home Assistant returned an unexpected registry")
        try:
            label_errors = _sync_labels(ha, rooms, labels)
            result = _sync_tiles(rooms, entities)
        except (KeyError, TypeError, AttributeError) as e:
            raise HomeAssistantError(f"Home Assistant returned an unexpected registry: {e!r}") from e
    for error in label_errors:
        logger.warning("Could not set up a room label in Home Assistant: %s", error)
    if any(result.values()):
        logger.info("Synced tiles from Home Assistant labels: %s", result)
        send_mqttmanager_reload_command()
    return {**result, "label_errors": label_errors}
