"""The room layout API (/rest/v2/rooms/<id>/layout, web/rest_v2/rooms.py) and "placement" on the create paths (D13)."""

from django.urls import reverse

from web import room_layout
from web.models import Entity, Room, Scene

from . import room_fixtures
from .harness import NSPMTestCase
from .test_ha_sync_import import ImportTestCase


def url(room, suffix=""):
    return reverse("rest_v2_room_layout", kwargs={"pk": room.id}) if not suffix else reverse("rest_v2_room_layout_reset", kwargs={"pk": room.id})


def key(item):
    return {"kind": item["kind"], "id": item["id"]}


class LayoutTestCase(NSPMTestCase):
    def full_room(self):
        room = self.make_room("Kitchen")
        room_fixtures.build_full(room)
        return room

    def get(self, room):
        response = self.client.get(url(room))
        self.assertEqual(response.status_code, 200, response.content)
        return response.json()

    def put(self, room, body):
        return self.put_json(url(room), body)

    def names(self, room):
        return [item["name"] for item in self.get(room)["order"]]


class GetTests(LayoutTestCase):
    def test_full(self):
        room = self.full_room()
        data = self.get(room)
        self.assertEqual(set(data), {"density", "custom", "group_names", "order", "overview_chips"})
        self.assertEqual((data["density"], data["custom"], data["group_names"]), (6, False, {"a": "Ceiling", "b": "Table"}))
        self.assertEqual([item["name"] for item in data["order"]], room_fixtures.FULL_ORDER)
        self.assertEqual(data["order"][0], {"kind": "entity", "id": Entity.objects.get(friendly_name="Ceiling Spots").id, "domain": "light", "name": "Ceiling Spots", "light_group": "a"})
        scene = next(item for item in data["order"] if item["name"] == "Dinner")
        self.assertEqual((scene["kind"], scene["domain"]), ("scene", "scene"))
        # 9 scenes, chips capped at 8; the one left out is the last in order.
        self.assertEqual(len(data["overview_chips"]), room_layout.OVERVIEW_MAX_SCENE_CHIPS)
        self.assertEqual(data["overview_chips"], [key(item) for item in data["order"] if item["kind"] == "scene"][:8])
        self.assertManagerNotReloaded()

    def test_lights_carry_their_group(self):
        room = self.make_room("Hall")
        for name, data in (("A", {"light_group": "a"}), ("B", {"light_group": "b"}), ("None", {"light_group": ""}), ("Old ceiling", {"is_ceiling_light": True}), ("Old table", {"is_ceiling_light": False})):
            Entity.objects.create(room=room, entity_type=Entity.EntityType.LIGHT, friendly_name=name, entity_data={"controller": "home_assistant", **data})
        Entity.objects.create(room=room, entity_type=Entity.EntityType.SWITCH, friendly_name="Switch", entity_data={"controller": "home_assistant"})
        Scene.objects.create(room=room, friendly_name="Scene", scene_type="home_assistant", backend_name="scene.x", room_view_position=0)
        groups = {item["name"]: item.get("light_group") for item in self.get(room)["order"]}
        self.assertEqual(groups, {"A": "a", "B": "b", "None": "", "Old ceiling": "a", "Old table": "b", "Switch": None, "Scene": None})

    def test_tiles_only_has_no_chips(self):
        room = self.make_room("Garage")
        expected = room_fixtures.build_tiles_only(room)
        data = self.get(room)
        self.assertEqual([item["name"] for item in data["order"]], expected)
        self.assertEqual(data["overview_chips"], [])

    def test_empty_room(self):
        room = self.make_room("Empty")
        self.assertEqual(self.get(room)["order"], [])

    def test_unknown_room(self):
        self.assertEqual(self.client.get(reverse("rest_v2_room_layout", kwargs={"pk": 9999})).status_code, 404)

    def test_other_rooms_tiles_are_not_included(self):
        room = self.full_room()
        other = self.make_room("Hall")
        room_fixtures.switch(other, "Hall Fan")
        self.assertNotIn("Hall Fan", self.names(room))


class PutTests(LayoutTestCase):
    def test_density_only(self):
        room = self.full_room()
        response = self.put(room, {"density": 8})
        self.assertEqual(response.status_code, 200, response.content)
        self.assertEqual(response.json(), self.get(room))
        self.assertEqual(response.json()["density"], 8)
        self.assertFalse(response.json()["custom"])
        self.assertManagerReloaded(times=1)

    def test_order_only(self):
        room = self.full_room()
        keys = [key(item) for item in reversed(self.get(room)["order"])]
        self.mqttmanager.reset()
        response = self.put(room, {"order": keys})
        self.assertEqual(response.status_code, 200, response.content)
        data = response.json()
        self.assertTrue(data["custom"])
        self.assertEqual([key(item) for item in data["order"]], keys)
        self.assertEqual(data["density"], 6)
        self.assertEqual(self.get(room), data)
        self.assertManagerReloaded(times=1)

    def test_group_names_only(self):
        room = self.full_room()
        response = self.put(room, {"group_names": {"a": "  Overhead "}})
        self.assertEqual(response.status_code, 200, response.content)
        self.assertEqual(response.json()["group_names"], {"a": "Overhead", "b": "Table"})
        response = self.put(room, {"group_names": {"b": "Desk"}})
        self.assertEqual(response.json()["group_names"], {"a": "Overhead", "b": "Desk"})
        self.assertFalse(response.json()["custom"])
        self.assertManagerReloaded(times=2)

    def test_all_together(self):
        room = self.full_room()
        keys = [key(item) for item in reversed(self.get(room)["order"])]
        response = self.put(room, {"density": 4, "order": keys, "group_names": {"a": "Up", "b": "Down"}})
        self.assertEqual(response.status_code, 200, response.content)
        data = response.json()
        self.assertEqual((data["density"], data["custom"], data["group_names"]), (4, True, {"a": "Up", "b": "Down"}))
        self.assertEqual([key(item) for item in data["order"]], keys)
        room.refresh_from_db()
        self.assertEqual((room.tile_density, room.custom_order, room.light_group_a_name, room.light_group_b_name), (4, True, "Up", "Down"))
        self.assertManagerReloaded(times=1)

    def test_empty_body_changes_nothing(self):
        room = self.full_room()
        self.assertEqual(self.put(room, {}).status_code, 200)

    def test_unknown_room(self):
        self.assertEqual(self.put_json(reverse("rest_v2_room_layout", kwargs={"pk": 9999}), {"density": 4}).status_code, 404)
        self.assertManagerNotReloaded()


class ValidationTests(LayoutTestCase):
    def setUp(self):
        super().setUp()
        self.room = self.full_room()
        self.keys = [key(item) for item in self.get(self.room)["order"]]
        self.mqttmanager.reset()

    def assertRejectedUnchanged(self, body, field):
        response = self.put(self.room, body)
        self.assertEqual(response.status_code, 400, response.content)
        self.assertIn(field, response.json())
        self.assertManagerNotReloaded()
        self.room.refresh_from_db()
        self.assertEqual((self.room.tile_density, self.room.custom_order, self.room.light_group_a_name), (6, False, "Ceiling"))
        return response.json()

    def test_missing(self):
        victim = self.keys[0]
        errors = self.assertRejectedUnchanged({"order": self.keys[1:]}, "order")
        self.assertEqual(errors["order"], [f"Missing: {victim['kind']} {victim['id']}."])

    def test_extra_unknown_row(self):
        errors = self.assertRejectedUnchanged({"order": [*self.keys, {"kind": "entity", "id": 99999}]}, "order")
        self.assertEqual(errors["order"], ["Unknown: entity 99999."])

    def test_duplicate(self):
        errors = self.assertRejectedUnchanged({"order": [*self.keys, self.keys[0]]}, "order")
        self.assertEqual(errors["order"], [f"Duplicate: {self.keys[0]['kind']} {self.keys[0]['id']}."])

    def test_other_room(self):
        other = self.make_room("Hall")
        fan = room_fixtures.switch(other, "Hall Fan")
        errors = self.assertRejectedUnchanged({"order": [*self.keys, {"kind": "entity", "id": fan.id}]}, "order")
        self.assertEqual(errors["order"], [f"Not in this room: entity {fan.id}."])

    def test_several_problems_are_separate_messages(self):
        other = self.make_room("Hall")
        scene = room_fixtures.scene(other, "Away")
        order = [*self.keys[2:], {"kind": "scene", "id": scene.id}]
        errors = self.assertRejectedUnchanged({"order": order}, "order")
        self.assertEqual(len(errors["order"]), 3, errors)
        self.assertIn(f"Not in this room: scene {scene.id}.", errors["order"])
        self.assertTrue(all(message.startswith(("Missing", "Not in this room")) for message in errors["order"]))

    def test_unknown_kind(self):
        self.assertRejectedUnchanged({"order": [*self.keys[1:], {"kind": "light", "id": self.keys[0]["id"]}]}, "order")

    def test_bad_order_shapes(self):
        for order in ("x", [1], [{"kind": "entity"}], [{"kind": "entity", "id": "1"}], [{"kind": "entity", "id": 1, "extra": 1}]):
            with self.subTest(order=order):
                self.assertRejectedUnchanged({"order": order}, "order")

    def test_bad_density(self):
        for density in (0, 5, 7, 10, -4, "6", 6.5, None, True):
            with self.subTest(density=density):
                self.assertRejectedUnchanged({"density": density}, "density")

    def test_bad_group_names(self):
        for value in ("", "   ", "x" * 31, 5, None, ["a"]):
            with self.subTest(value=value):
                self.assertRejectedUnchanged({"group_names": {"a": value}}, "group_names")
        self.assertRejectedUnchanged({"group_names": {"c": "Nope"}}, "group_names")
        self.assertRejectedUnchanged({"group_names": "Ceiling"}, "group_names")

    def test_group_name_of_30_characters_is_fine(self):
        self.assertEqual(self.put(self.room, {"group_names": {"a": "x" * 30}}).status_code, 200)

    def test_unknown_key(self):
        self.assertRejectedUnchanged({"colour": "red"}, "colour")

    def test_bad_order_does_not_save_density_or_group_names(self):
        self.assertRejectedUnchanged({"density": 8, "order": self.keys[1:], "group_names": {"a": "Changed"}}, "order")

    def test_bad_density_does_not_save_order(self):
        self.assertRejectedUnchanged({"density": 5, "order": list(reversed(self.keys))}, "density")


class ResetTests(LayoutTestCase):
    def test_reset(self):
        room = self.full_room()
        keys = [key(item) for item in reversed(self.get(room)["order"])]
        self.put(room, {"order": keys, "density": 4})
        self.mqttmanager.reset()
        response = self.post_json(url(room, "reset"), {})
        self.assertEqual(response.status_code, 200, response.content)
        data = response.json()
        self.assertFalse(data["custom"])
        self.assertEqual([item["name"] for item in data["order"]], room_fixtures.FULL_ORDER)
        self.assertEqual(data["density"], 4)  # reset is about the order only
        self.assertManagerReloaded(times=1)

    def test_unknown_room(self):
        response = self.post_json(reverse("rest_v2_room_layout_reset", kwargs={"pk": 9999}), {})
        self.assertEqual(response.status_code, 404)
        self.assertManagerNotReloaded()


class PlacementTestCase(LayoutTestCase):
    def custom_room(self):
        room = self.full_room()
        # A custom order that differs from the automatic one, so "group" and "end" can be told apart.
        keys = [key(item) for item in self.get(room)["order"]]
        self.assertEqual(self.put(room, {"order": keys}).status_code, 200)
        self.mqttmanager.reset()
        return room


class RestPlacementTests(PlacementTestCase):
    def create_switch(self, room, **extra):
        page = self.entities_page(room)
        payload = {
            "room_id": room.id,
            "entities_page_id": page.id,
            "room_view_position": 0,
            "controller": "home_assistant",
            "type": "switch",
            "friendly_name": "Aaa Heater",
            "home_assistant_name": "switch.heater",
            "openhab_item_switch": "",
        } | extra
        return self.put_json(reverse("rest_entities_switches"), payload)

    def create_scene(self, room, **extra):
        payload = {
            "room_id": room.id,
            "entities_page_id": self.scenes_page(room).id,
            "room_view_position": 0,
            "controller": "home_assistant",
            "type": "scene",
            "friendly_name": "Aaa Calm",
            "scene_type": "home_assistant",
            "backend_name": "scene.calm",
        } | extra
        return self.put_json(reverse("rest_entities_scenes"), payload)

    def test_group_is_the_default_and_goes_with_its_type(self):
        room = self.custom_room()
        for extra in ({}, {"placement": "group"}):
            Entity.objects.filter(friendly_name="Aaa Heater").delete()
            self.assertEqual(self.create_switch(room, **extra).status_code, 200)
            names = self.names(room)
            self.assertEqual(names.index("Aaa Heater"), names.index("Extractor Fan") + 1)

    def test_end(self):
        room = self.custom_room()
        self.assertEqual(self.create_switch(room, placement="end").status_code, 200)
        self.assertEqual(self.names(room)[-1], "Aaa Heater")
        self.assertManagerReloaded(times=1)

    def test_end_for_a_scene(self):
        room = self.custom_room()
        self.assertEqual(self.create_scene(room, placement="end").status_code, 200)
        self.assertEqual(self.names(room)[-1], "Aaa Calm")

    def test_group_for_a_scene(self):
        room = self.custom_room()
        self.assertEqual(self.create_scene(room, placement="group").status_code, 200)
        self.assertEqual(self.names(room)[-1], "Aaa Calm")  # scenes are the last group, so the same place
        self.assertEqual(self.names(room).index("Aaa Calm"), len(room_fixtures.FULL_ORDER))

    def test_automatic_room_ignores_it(self):
        room = self.full_room()
        self.assertEqual(self.create_switch(room, placement="end").status_code, 200)
        names = self.names(room)
        self.assertEqual(names.index("Aaa Heater"), names.index("Coffee Machine") - 1)  # by name, within the switches
        self.assertFalse(self.get(room)["custom"])

    def test_invalid_placement(self):
        room = self.custom_room()
        for value in ("start", "", None, 1):
            with self.subTest(value=value):
                response = self.create_switch(room, placement=value)
                self.assertEqual(response.status_code, 400, response.content)
                response = self.create_scene(room, placement=value)
                self.assertEqual(response.status_code, 400, response.content)
        self.assertFalse(Entity.objects.filter(friendly_name="Aaa Heater").exists())
        self.assertFalse(Scene.objects.filter(friendly_name="Aaa Calm").exists())
        self.assertManagerNotReloaded()

    def test_update_does_not_move_a_row(self):
        room = self.custom_room()
        before = self.names(room)
        fan = Entity.objects.get(friendly_name="Coffee Machine")
        response = self.create_switch(room, id=fan.id, friendly_name="Coffee Machine", placement="end")
        self.assertEqual(response.status_code, 200, response.content)
        self.assertEqual(self.names(room), before)


class PagelessPlacementTests(PlacementTestCase):
    """Creating without an entities page and slot (the Room layout card): only "placement" says where the row goes."""

    def create_switch(self, room, **extra):
        payload = {
            "room_id": room.id,
            "controller": "home_assistant",
            "type": "switch",
            "friendly_name": "Aaa Heater",
            "home_assistant_name": "switch.heater",
            "openhab_item_switch": "",
        } | extra
        return self.put_json(reverse("rest_entities_switches"), payload)

    def create_scene(self, room, **extra):
        payload = {
            "room_id": room.id,
            "controller": "home_assistant",
            "type": "scene",
            "friendly_name": "Aaa Calm",
            "scene_type": "home_assistant",
            "backend_name": "scene.calm",
        } | extra
        return self.put_json(reverse("rest_entities_scenes"), payload)

    def test_rows_get_no_page(self):
        room = self.full_room()
        self.assertEqual(self.create_switch(room).status_code, 200)
        self.assertEqual(self.create_scene(room).status_code, 200)
        for row in (Entity.objects.get(friendly_name="Aaa Heater"), Scene.objects.get(friendly_name="Aaa Calm")):
            self.assertEqual((row.entities_page, row.room_view_position), (None, 0))
            self.assertIsNotNone(row.room_order)

    def test_automatic_room_sorts_by_name(self):
        room = self.full_room()
        for extra in ({}, {"placement": "end"}):
            Entity.objects.filter(friendly_name="Aaa Heater").delete()
            self.assertEqual(self.create_switch(room, **extra).status_code, 200)
            names = self.names(room)
            self.assertEqual(names.index("Aaa Heater"), names.index("Coffee Machine") - 1)
        self.assertFalse(self.get(room)["custom"])

    def test_custom_room_group(self):
        room = self.custom_room()
        for extra in ({}, {"placement": "group"}):
            Entity.objects.filter(friendly_name="Aaa Heater").delete()
            self.assertEqual(self.create_switch(room, **extra).status_code, 200)
            names = self.names(room)
            self.assertEqual(names.index("Aaa Heater"), names.index("Extractor Fan") + 1)
        self.assertTrue(self.get(room)["custom"])

    def test_custom_room_end(self):
        room = self.custom_room()
        self.assertEqual(self.create_switch(room, placement="end").status_code, 200)
        self.assertEqual(self.names(room)[-1], "Aaa Heater")
        self.assertEqual(self.create_scene(room, placement="end").status_code, 200)
        self.assertEqual(self.names(room)[-1], "Aaa Calm")
        self.assertManagerReloaded(times=2)

    def test_custom_room_group_for_a_scene(self):
        room = self.custom_room()
        self.assertEqual(self.create_scene(room).status_code, 200)
        self.assertEqual(self.names(room).index("Aaa Calm"), len(room_fixtures.FULL_ORDER))

    def test_edit_keeps_page_and_position(self):
        room = self.custom_room()
        before = self.names(room)
        fan = Entity.objects.get(friendly_name="Coffee Machine")
        page, slot = fan.entities_page, fan.room_view_position
        response = self.create_switch(room, id=fan.id, friendly_name="Coffee Machine", placement="end")
        self.assertEqual(response.status_code, 200, response.content)
        fan.refresh_from_db()
        self.assertEqual((fan.entities_page, fan.room_view_position), (page, slot))
        self.assertEqual(self.names(room), before)


class ImportPlacementTests(ImportTestCase, PlacementTestCase):
    def setUp(self):
        super().setUp()
        self.room = self.linked_room("Kitchen", "kitchen")
        room_fixtures.build_full(self.room)
        keys = [key(item) for item in self.get(self.room)["order"]]
        self.assertEqual(self.put(self.room, {"order": keys}).status_code, 200)
        self.entities = [
            {"entity_id": "cover.zzz", "friendly_name": "z", "attributes": {}, "area_id": "kitchen", "hidden": False, "labels": []},
            {"entity_id": "cover.yyy", "friendly_name": "y", "attributes": {}, "area_id": "kitchen", "hidden": False, "labels": []},
        ]
        self.mqttmanager.reset()

    def do_import(self, **extra):
        items = [{"entity_id": f"cover.{n}", "room_id": self.room.id, "entity_type": "cover", "friendly_name": f"New {n}"} for n in ("zzz", "yyy")]
        return self.post_json("/rest/v2/home_assistant/import", {"items": items, **extra})

    def test_group_is_the_default(self):
        response = self.do_import()
        self.assertEqual(response.status_code, 201, response.content)
        names = self.names(self.room)
        self.assertEqual(names[names.index("Patio Shade") + 1 : names.index("Patio Shade") + 3], ["New zzz", "New yyy"])

    def test_end_keeps_the_request_order(self):
        response = self.do_import(placement="end")
        self.assertEqual(response.status_code, 201, response.content)
        self.assertEqual(self.names(self.room)[-2:], ["New zzz", "New yyy"])
        self.assertManagerReloaded(times=1)

    def test_automatic_room_ignores_it(self):
        self.post_json(url(self.room, "reset"), {})
        response = self.do_import(placement="end")
        self.assertEqual(response.status_code, 201, response.content)
        names = self.names(self.room)
        start = names.index("Blind Left")
        self.assertEqual(names[start : start + 5], ["Blind Left", "Blind Right", "New yyy", "New zzz", "Patio Shade"])  # by name

    def test_invalid_placement(self):
        for value in ("start", 1, None):
            with self.subTest(value=value):
                response = self.do_import(placement=value)
                self.assertEqual(response.status_code, 400, response.content)
        self.assertFalse(Entity.objects.filter(friendly_name__startswith="New").exists())
        self.assertManagerNotReloaded()

    def put(self, room, body):
        return self.put_json(url(room), body)

    def get(self, room):
        return self.client.get(url(room)).json()

    def names(self, room):
        return [item["name"] for item in self.get(room)["order"]]
