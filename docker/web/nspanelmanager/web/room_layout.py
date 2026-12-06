"""
The order of a room's tiles (entities and scenes), see ROOM_PAGES_CONTRACT.md section 5.

This is the only place that knows the order. The pure functions at the top work on Items and need no
database. The functions below them read and write Entity.room_order and Scene.room_order, which
MQTTManager sorts by: Django writes a dense room_order for every row of every room, even in automatic
mode, and "automatic" just means that it is recomputed on every change.

recompute writes with QuerySet.update(), so it never sends signals. Code that creates rows with
bulk_create() or changes them with update() sends no signals either and must call recompute itself.
"""

from dataclasses import dataclass

from django.db import transaction

from .models import Entity, Room, Scene

# D2: lights, media, covers, climate, to-do lists, switches, buttons, scenes.
DOMAIN_ORDER = ("light", "media_player", "cover", "thermostat", "todo", "switch", "button", "scene")
# D15: the scenes of a room that also appear as chips on the overview.
OVERVIEW_MAX_SCENE_CHIPS = 8
DENSITIES = (4, 6, 8)

KIND_ENTITY = "entity"
KIND_SCENE = "scene"


@dataclass(frozen=True)
class Item:
    kind: str  # "entity" or "scene"
    id: int
    domain: str  # Entity.entity_type, or "scene"
    name: str

    @property
    def key(self):
        return (self.kind, self.id)


###########
### Pure ###
###########


def _rank(domain):
    """The domain's place in DOMAIN_ORDER; a type this module doesn't know sorts after all of them rather than failing the save."""
    return DOMAIN_ORDER.index(domain) if domain in DOMAIN_ORDER else len(DOMAIN_ORDER)


def _automatic_key(item):
    return (_rank(item.domain), item.name.casefold(), item.kind, item.id)


def automatic_order(items):
    """The items by domain (DOMAIN_ORDER), then name ignoring case, then kind and id for a stable tie."""
    return sorted(items, key=_automatic_key)


def group_insert_index(order, item):
    """Where to insert item into order so that it sits with its own kind (D13, "with other <type>s").

    After the last item of the same domain. With none of its domain, before the first item of a later
    domain in DOMAIN_ORDER. Otherwise at the end.
    """
    rank = _rank(item.domain)
    last_same = None
    first_later = None
    for index, other in enumerate(order):
        other_rank = _rank(other.domain)
        if other_rank == rank:
            last_same = index
        elif other_rank > rank and first_later is None:
            first_later = index
    if last_same is not None:
        return last_same + 1
    if first_later is not None:
        return first_later
    return len(order)


def pages(order, density):
    """order cut into pages of density tiles. The last page may be short."""
    if density not in DENSITIES:
        raise ValueError(f"density must be one of {DENSITIES}, not {density!r}")
    return [list(order[start : start + density]) for start in range(0, len(order), density)]


def overview_chips(order):
    """The first OVERVIEW_MAX_SCENE_CHIPS scenes in order."""
    return [item for item in order if item.kind == KIND_SCENE][:OVERVIEW_MAX_SCENE_CHIPS]


######################
### Database reads ###
######################


def _rows(room):
    """(Item, room_order) for the room's entities and scenes. Global scenes (room is null) are not in any room."""
    rows = []
    for entity in Entity.objects.filter(room=room):
        rows.append((Item(KIND_ENTITY, entity.id, entity.entity_type, entity.friendly_name), entity.room_order))
    for scene in Scene.objects.filter(room=room):
        rows.append((Item(KIND_SCENE, scene.id, "scene", scene.friendly_name), scene.room_order))
    return rows


def room_items(room):
    """The room's Entity and Scene rows as Items, in no particular order."""
    return [item for item, _ in _rows(room)]


def _placed_then_unplaced(rows):
    """Rows with a room_order, in that order (ties by automatic position), and the unplaced items in automatic order."""
    placed = sorted((row for row in rows if row[1] is not None), key=lambda row: (row[1], _automatic_key(row[0])))
    unplaced = automatic_order(item for item, order in rows if order is None)
    return [item for item, _ in placed], unplaced


def current_order(room):
    """The room's items by (room_order is None, room_order, automatic position)."""
    placed, unplaced = _placed_then_unplaced(_rows(room))
    return placed + unplaced


###############
### Writing ###
###############


def _write(order):
    """Write a dense room_order 0..n-1, touching only the rows whose value changes."""
    current = {}
    for model, kind in ((Entity, KIND_ENTITY), (Scene, KIND_SCENE)):
        ids = [item.id for item in order if item.kind == kind]
        current[kind] = dict(model.objects.filter(id__in=ids).values_list("id", "room_order"))
    for position, item in enumerate(order):
        if current[item.kind].get(item.id) != position:
            (Entity if item.kind == KIND_ENTITY else Scene).objects.filter(id=item.id).update(room_order=position)


def recompute(room):
    """Write room_order for every item of the room.

    Automatic: the automatic order. Custom: the placed rows keep their order, and each unplaced row
    (room_order None) goes where group_insert_index says. No save(), so no signals.
    """
    with transaction.atomic():
        rows = _rows(room)
        if not Room.objects.filter(pk=room.pk, custom_order=True).exists():
            order = automatic_order(item for item, _ in rows)
        else:
            order, unplaced = _placed_then_unplaced(rows)
            for item in unplaced:
                order.insert(group_insert_index(order, item), item)
        _write(order)


def next_end_order(room):
    """The room_order that puts a row last (D13, "at the end"). Set it on the row before save()."""
    highest = [value for value in (*Entity.objects.filter(room=room).values_list("room_order", flat=True), *Scene.objects.filter(room=room).values_list("room_order", flat=True)) if value is not None]
    return max(highest) + 1 if highest else 0


def set_custom_order(room, keys):
    """Make the order keys, a list of (kind, id), the room's order and the room custom.

    keys must be exactly the room's items, each once; ValueError lists what is missing, extra,
    duplicated or from another room.
    """
    keys = [(kind, int(item_id)) for kind, item_id in keys]
    wanted = {item.key: item for item in room_items(room)}

    problems = []
    seen = set()
    for key in keys:
        if key in seen:
            problems.append(f"Duplicate: {key[0]} {key[1]}.")
        seen.add(key)
    for kind, item_id in keys:
        if (kind, item_id) in wanted:
            continue
        model = {KIND_ENTITY: Entity, KIND_SCENE: Scene}.get(kind)
        if model is None:
            problems.append(f"Unknown kind: {kind}.")
        elif model.objects.filter(id=item_id).exists():
            problems.append(f"Not in this room: {kind} {item_id}.")
        else:
            problems.append(f"Unknown: {kind} {item_id}.")
    for key in wanted:
        if key not in seen:
            problems.append(f"Missing: {key[0]} {key[1]}.")
    if problems:
        raise ValueError(" ".join(problems))

    with transaction.atomic():
        Room.objects.filter(pk=room.pk).update(custom_order=True)
        room.custom_order = True
        _write([wanted[key] for key in keys])


def reset(room):
    """Back to the automatic order."""
    with transaction.atomic():
        Room.objects.filter(pk=room.pk).update(custom_order=False)
        room.custom_order = False
        recompute(room)
