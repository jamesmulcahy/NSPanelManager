import importlib
import types

from django.db import connection
from django.db.migrations import RunPython
from django.db.migrations.executor import MigrationExecutor
from django.test import SimpleTestCase

from web import room_layout
from web.entity_data import build_light_entity_data
from web.models import Entity, NSPanelSettings, Room, Scene, Settings
from web.room_layout import DOMAIN_ORDER, OVERVIEW_MAX_SCENE_CHIPS, Item, automatic_order, group_insert_index, overview_chips, pages

from . import room_fixtures
from .harness import NSPMTestCase


def entity(id, domain, name):
    return Item("entity", id, domain, name)


def scene(id, name):
    return Item("scene", id, "scene", name)


def names(items):
    return [item.name for item in items]


class OrderingTests(SimpleTestCase):
    def test_unknown_domain_sorts_last_instead_of_failing(self):
        odd = Item("entity", 9, "vacuum", "Robot")
        scene = Item("scene", 1, "scene", "Dinner")
        light = Item("entity", 2, "light", "Lamp")
        self.assertEqual(automatic_order([odd, scene, light]), [light, scene, odd])
        self.assertEqual(group_insert_index([light, scene], odd), 2)

    def test_domain_order(self):
        items = [scene(1, "A"), entity(2, "button", "A"), entity(3, "switch", "A"), entity(8, "todo", "A"), entity(4, "thermostat", "A"), entity(5, "cover", "A"), entity(6, "media_player", "A"), entity(7, "light", "A")]
        self.assertEqual([item.domain for item in automatic_order(items)], list(DOMAIN_ORDER))

    def test_names_ignore_case(self):
        items = [entity(1, "light", "bravo"), entity(2, "light", "Alpha"), entity(3, "light", "CHARLIE")]
        self.assertEqual(names(automatic_order(items)), ["Alpha", "bravo", "CHARLIE"])

    def test_ties_by_kind_then_id(self):
        items = [scene(1, "Same"), entity(9, "scene", "Same"), entity(3, "scene", "Same"), scene(0, "Same")]
        self.assertEqual([(item.kind, item.id) for item in automatic_order(items)], [("entity", 3), ("entity", 9), ("scene", 0), ("scene", 1)])

    def test_group_insert_index_after_the_same_domain(self):
        order = [entity(1, "light", "A"), entity(2, "light", "B"), entity(3, "cover", "C"), scene(1, "S")]
        self.assertEqual(group_insert_index(order, entity(9, "light", "Z")), 2)
        self.assertEqual(group_insert_index(order, scene(2, "T")), 4)

    def test_group_insert_index_after_the_last_of_a_shuffled_domain(self):
        order = [entity(1, "light", "A"), entity(3, "cover", "C"), entity(2, "light", "B")]
        self.assertEqual(group_insert_index(order, entity(9, "light", "Z")), 3)

    def test_group_insert_index_before_the_first_later_domain(self):
        order = [entity(1, "light", "A"), entity(3, "switch", "C"), scene(1, "S")]
        self.assertEqual(group_insert_index(order, entity(9, "cover", "Z")), 1)
        self.assertEqual(group_insert_index(order, entity(9, "media_player", "Z")), 1)
        self.assertEqual(group_insert_index(order, entity(9, "button", "Z")), 2)

    def test_group_insert_index_at_the_end_with_no_later_domain(self):
        order = [entity(1, "light", "A"), entity(2, "cover", "B")]
        self.assertEqual(group_insert_index(order, scene(1, "S")), 2)
        self.assertEqual(group_insert_index([], scene(1, "S")), 0)

    def test_group_insert_index_before_everything_for_the_first_domain(self):
        order = [entity(2, "cover", "B"), scene(1, "S")]
        self.assertEqual(group_insert_index(order, entity(1, "light", "A")), 0)

    def test_pages(self):
        order = [entity(i, "light", f"L{i:02d}") for i in range(10)]
        for density, sizes in ((4, [4, 4, 2]), (6, [6, 4]), (8, [8, 2])):
            self.assertEqual([len(page) for page in pages(order, density)], sizes)
        self.assertEqual(pages(order, 4)[0], order[:4])
        self.assertEqual(pages([], 6), [])
        self.assertEqual([len(page) for page in pages(order[:8], 8)], [8])

    def test_pages_rejects_other_densities(self):
        with self.assertRaises(ValueError):
            pages([], 5)

    def test_overview_chips_cap(self):
        order = [entity(1, "light", "L")] + [scene(i, f"S{i}") for i in range(OVERVIEW_MAX_SCENE_CHIPS + 3)]
        chips = overview_chips(order)
        self.assertEqual(len(chips), OVERVIEW_MAX_SCENE_CHIPS)
        self.assertTrue(all(chip.kind == "scene" for chip in chips))
        self.assertEqual(chips, order[1 : 1 + OVERVIEW_MAX_SCENE_CHIPS])
        self.assertEqual(overview_chips(order[:3]), order[1:3])


class RoomLayoutCase(NSPMTestCase):
    def setUp(self):
        super().setUp()
        self.room = self.make_room("Kitchen")

    def stored_order(self, room=None):
        """(kind, name) by stored room_order."""
        room = room or self.room
        rows = [(e.room_order, "entity", e.friendly_name) for e in Entity.objects.filter(room=room)] + [(s.room_order, "scene", s.friendly_name) for s in Scene.objects.filter(room=room)]
        return [(kind, name) for _, kind, name in sorted(rows)]

    def stored_names(self, room=None):
        return [name for _, name in self.stored_order(room)]

    def custom_room(self, *rows):
        """A custom room holding the given Entity/Scene rows in that order."""
        room_layout.set_custom_order(self.room, [("scene" if isinstance(row, Scene) else "entity", row.id) for row in rows])
        self.room.refresh_from_db()


class RecomputeTests(RoomLayoutCase):
    def test_automatic_order_is_written_on_every_save(self):
        self.make_entity(self.room, Entity.EntityType.COVER, "Blind")
        scene = self.make_scene(self.room, "Dinner")
        light = self.make_light(self.room, "Zed")
        self.assertEqual(self.stored_names(), ["Zed", "Blind", "Dinner"])
        self.assertEqual(sorted(Entity.objects.values_list("room_order", flat=True)) + [Scene.objects.get().room_order], [0, 1, 2])
        light.friendly_name = "Alpha"
        light.save()
        scene.friendly_name = "A scene"
        scene.save()
        self.assertEqual(self.stored_names(), ["Alpha", "Blind", "A scene"])

    def test_the_saved_instance_sees_its_position(self):
        self.make_light(self.room, "B")
        a = self.make_light(self.room, "A")
        self.assertEqual(a.room_order, 0)

    def test_delete_closes_the_gap(self):
        a = self.make_light(self.room, "A")
        self.make_light(self.room, "B")
        c = self.make_light(self.room, "C")
        a.delete()
        self.assertEqual(self.stored_names(), ["B", "C"])
        self.assertEqual(sorted(Entity.objects.values_list("room_order", flat=True)), [0, 1])
        c.delete()
        self.assertEqual(self.stored_names(), ["B"])

    def test_deleting_a_scene_recomputes(self):
        self.make_light(self.room, "L")
        s = self.make_scene(self.room, "S")
        self.make_scene(self.room, "T")
        s.delete()
        self.assertEqual(self.stored_names(), ["L", "T"])

    def test_global_scenes_are_ignored(self):
        scene = self.make_scene(None, "Global")
        scene.save()
        self.assertIsNone(Scene.objects.get(id=scene.id).room_order)

    def test_custom_room_keeps_placed_rows(self):
        a = self.make_light(self.room, "A")
        b = self.make_light(self.room, "B")
        c = self.make_light(self.room, "C")
        self.custom_room(c, a, b)
        a.friendly_name = "Renamed"
        a.save()
        self.assertEqual(self.stored_names(), ["C", "Renamed", "B"])

    def test_unplaced_row_in_a_custom_room_goes_with_its_domain(self):
        light_a = self.make_light(self.room, "A")
        cover = self.make_entity(self.room, Entity.EntityType.COVER, "Blind")
        light_b = self.make_light(self.room, "B")
        s = self.make_scene(self.room, "S")
        self.custom_room(cover, light_b, s, light_a)
        # A new light: after the last light, which is "A" at the end.
        self.make_light(self.room, "New light")
        self.assertEqual(self.stored_names(), ["Blind", "B", "S", "A", "New light"])
        # A new thermostat: no thermostat yet, so before the first later domain (the scene).
        self.make_entity(self.room, Entity.EntityType.THERMOSTAT, "Heat")
        names_now = self.stored_names()
        self.assertEqual(names_now.index("Heat"), names_now.index("S") - 1)
        # A new media player goes before the first later domain: the cover.
        self.make_entity(self.room, Entity.EntityType.MEDIA_PLAYER, "Sonos")
        self.assertEqual(self.stored_names().index("Sonos"), self.stored_names().index("Blind") - 1)
        # A new scene goes right after the last scene, which is not the end here.
        self.make_scene(self.room, "Late")
        self.assertEqual(self.stored_names().index("Late"), self.stored_names().index("S") + 1)
        self.assertEqual(self.stored_names()[-2:], ["A", "New light"])

    def test_unplaced_row_in_an_automatic_room_is_sorted(self):
        self.make_light(self.room, "B")
        Entity.objects.filter(room=self.room).update(room_order=None)
        room_layout.recompute(self.room)
        self.assertEqual(Entity.objects.get().room_order, 0)

    def test_next_end_order_places_a_row_last_in_a_custom_room(self):
        a = self.make_light(self.room, "A")
        b = self.make_light(self.room, "B")
        self.custom_room(b, a)
        self.assertEqual(room_layout.next_end_order(self.room), 2)
        new = Entity(room=self.room, friendly_name="Aardvark", entity_type="light", entity_data={"controller": "home_assistant"}, room_order=room_layout.next_end_order(self.room))
        new.save()
        self.assertEqual(self.stored_names(), ["B", "A", "Aardvark"])

    def test_next_end_order_of_an_empty_room(self):
        self.assertEqual(room_layout.next_end_order(self.room), 0)

    def test_recompute_does_not_send_signals(self):
        self.make_light(self.room, "A")
        calls = []
        from django.db.models.signals import post_save

        def listener(**kwargs):
            calls.append(kwargs)

        post_save.connect(listener, sender=Entity, weak=False, dispatch_uid="test_listener")
        self.addCleanup(post_save.disconnect, sender=Entity, dispatch_uid="test_listener")
        Entity.objects.update(room_order=None)
        room_layout.recompute(self.room)
        self.assertEqual(calls, [])

    def test_rooms_are_independent(self):
        other = self.make_room("Other")
        self.make_light(self.room, "A")
        self.make_light(other, "Z")
        self.make_light(other, "Y")
        self.assertEqual(self.stored_names(other), ["Y", "Z"])
        self.assertEqual(Entity.objects.get(room=self.room).room_order, 0)

    def test_current_order_puts_unplaced_last(self):
        a = self.make_light(self.room, "A")
        b = self.make_light(self.room, "B")
        Entity.objects.filter(id=a.id).update(room_order=None)
        Entity.objects.filter(id=b.id).update(room_order=5)
        self.assertEqual(names(room_layout.current_order(self.room)), ["B", "A"])

    def test_room_items_exclude_other_rooms_and_global_scenes(self):
        other = self.make_room("Other")
        self.make_light(self.room, "Mine")
        self.make_light(other, "Theirs")
        self.make_scene(None, "Global")
        self.make_scene(self.room, "Scene")
        self.assertEqual(sorted(names(room_layout.room_items(self.room))), ["Mine", "Scene"])

    def test_leaving_custom_mode_via_a_room_save(self):
        a = self.make_light(self.room, "A")
        b = self.make_light(self.room, "B")
        self.custom_room(b, a)
        Room.objects.filter(id=self.room.id).update(custom_order=False)
        self.room.refresh_from_db()
        self.room.save()
        self.assertEqual(self.stored_names(), ["A", "B"])


class RoomChangeTests(RoomLayoutCase):
    def test_an_entity_moves_to_another_room(self):
        other = self.make_room("Other")
        a = self.make_light(self.room, "A")
        self.make_light(self.room, "B")
        self.make_light(other, "Z")
        a.room = other
        a.save()
        self.assertEqual(self.stored_names(), ["B"])
        self.assertEqual(self.stored_names(other), ["A", "Z"])
        self.assertEqual(sorted(Entity.objects.filter(room=self.room).values_list("room_order", flat=True)), [0])

    def test_a_scene_moves_to_another_room(self):
        other = self.make_room("Other")
        s = self.make_scene(self.room, "Dinner")
        self.make_scene(self.room, "Bright")
        s.room = other
        s.save()
        self.assertEqual(self.stored_names(), ["Bright"])
        self.assertEqual(self.stored_names(other), ["Dinner"])

    def test_a_moved_row_is_placed_with_its_group_in_a_custom_room(self):
        other = self.make_room("Other")
        light = self.make_light(self.room, "Moving")
        cover = self.make_entity(other, Entity.EntityType.COVER, "Blind")
        s = self.make_scene(other, "S")
        light2 = self.make_light(other, "Other light")
        room_layout.set_custom_order(other, [("scene", s.id), ("entity", light2.id), ("entity", cover.id)])
        light.room = other
        light.save()
        self.assertEqual(self.stored_names(other), ["S", "Other light", "Moving", "Blind"])

    def test_the_old_room_is_closed_up_in_a_custom_room(self):
        other = self.make_room("Other")
        a = self.make_light(self.room, "A")
        b = self.make_light(self.room, "B")
        c = self.make_light(self.room, "C")
        self.custom_room(c, b, a)
        b.room = other
        b.save()
        self.assertEqual(self.stored_names(), ["C", "A"])

    def test_deleting_a_room_is_fine(self):
        self.make_light(self.room, "A")
        self.make_scene(self.room, "S")
        self.room.delete()
        self.assertFalse(Entity.objects.exists())


class SetCustomOrderTests(RoomLayoutCase):
    def setUp(self):
        super().setUp()
        self.a = self.make_light(self.room, "A")
        self.b = self.make_light(self.room, "B")
        self.s = self.make_scene(self.room, "S")

    def keys(self, *rows):
        return [("scene" if isinstance(row, Scene) else "entity", row.id) for row in rows]

    def test_sets_order_and_custom(self):
        room_layout.set_custom_order(self.room, self.keys(self.s, self.b, self.a))
        self.room.refresh_from_db()
        self.assertTrue(self.room.custom_order)
        self.assertEqual(self.stored_names(), ["S", "B", "A"])

    def test_missing(self):
        with self.assertRaisesMessage(ValueError, f"Missing: entity {self.b.id}."):
            room_layout.set_custom_order(self.room, self.keys(self.a, self.s))
        self.room.refresh_from_db()
        self.assertFalse(self.room.custom_order)

    def test_extra(self):
        with self.assertRaisesMessage(ValueError, "Unknown: entity 99999."):
            room_layout.set_custom_order(self.room, self.keys(self.a, self.b, self.s) + [("entity", 99999)])

    def test_duplicate(self):
        with self.assertRaisesMessage(ValueError, f"Duplicate: entity {self.a.id}."):
            room_layout.set_custom_order(self.room, self.keys(self.a, self.a, self.b, self.s))

    def test_wrong_room(self):
        other = self.make_room("Other")
        stranger = self.make_light(other, "Stranger")
        with self.assertRaisesMessage(ValueError, f"Not in this room: entity {stranger.id}."):
            room_layout.set_custom_order(self.room, self.keys(self.a, self.b, self.s, stranger))
        with self.assertRaises(ValueError):
            room_layout.set_custom_order(self.room, [("widget", 1)] + self.keys(self.a, self.b, self.s))

    def test_a_scene_id_is_not_an_entity_id(self):
        keys = [("entity", self.s.id) if (self.s.id not in (self.a.id, self.b.id)) else ("entity", 0)] + self.keys(self.a, self.b)
        with self.assertRaises(ValueError):
            room_layout.set_custom_order(self.room, keys)

    def test_reset(self):
        room_layout.set_custom_order(self.room, self.keys(self.s, self.b, self.a))
        room_layout.reset(self.room)
        self.room.refresh_from_db()
        self.assertFalse(self.room.custom_order)
        self.assertEqual(self.stored_names(), ["A", "B", "S"])
        self.assertEqual(Room.objects.get(id=self.room.id).custom_order, False)


class LightGroupTests(NSPMTestCase):
    def setUp(self):
        super().setUp()
        self.room = self.make_room("Kitchen")

    def test_group_is_stored_as_given(self):
        for group in ("a", "b", ""):
            light = self.make_light(self.room, "Lamp", light_group=group)
            light.refresh_from_db()
            self.assertEqual(light.entity_data["light_group"], group)

    def test_other_types_are_untouched(self):
        cover = self.make_entity(self.room, Entity.EntityType.COVER, "Blind")
        cover.refresh_from_db()
        self.assertNotIn("light_group", cover.entity_data)

    def test_builder(self):
        kwargs = dict(controller="home_assistant", home_assistant_name="light.x", can_dim=True, can_color_temperature=False, can_rgb=False, controlled_by_nspanel_main_page=True)
        self.assertEqual(build_light_entity_data(**kwargs)["light_group"], "b")
        self.assertEqual(build_light_entity_data(light_group="a", **kwargs)["light_group"], "a")
        self.assertNotIn("is_ceiling_light", build_light_entity_data(**kwargs))

    def test_builder_rejects_an_unknown_group(self):
        kwargs = dict(controller="home_assistant", home_assistant_name="light.x", can_dim=True, can_color_temperature=False, can_rgb=False, controlled_by_nspanel_main_page=True)
        with self.assertRaises(ValueError):
            build_light_entity_data(light_group="c", **kwargs)


class FixtureRoomTests(RoomLayoutCase):
    def check(self, builder, expected_names):
        self.assertEqual(builder(self.room), expected_names)
        self.assertEqual(self.stored_names(), expected_names)
        self.assertEqual(names(room_layout.current_order(self.room)), expected_names)
        return room_layout.current_order(self.room)

    def test_full(self):
        order = self.check(room_fixtures.build_full, room_fixtures.FULL_ORDER)
        self.assertEqual(len(order), 23)
        self.assertEqual([len(page) for page in pages(order, 6)], [6, 6, 6, 5])
        self.assertEqual(names(overview_chips(order)), ["Bright", "Cleaning", "Dinner", "Morning", "Movie", "Night", "Off", "Party"])
        groups = {light.friendly_name: light.entity_data["light_group"] for light in Entity.objects.filter(entity_type="light")}
        self.assertEqual(sorted(groups.values()), ["", "a", "a", "a", "b", "b"])

    def test_big(self):
        order = self.check(room_fixtures.build_big, [name for name in room_fixtures.build_big(self.make_room("scratch"))])
        self.assertEqual(len(order), 40)
        self.assertEqual([len(page) for page in pages(order, 6)], [6] * 6 + [4])
        self.assertEqual(len(pages(order, 8)), 5)
        self.assertEqual(len(pages(order, 4)), 10)
        self.assertEqual(len(overview_chips(order)), 8)

    def test_tiles_only(self):
        order = self.check(room_fixtures.build_tiles_only, ["Attic Fan", "Porch Fan", "Chime", "Garage Door"])
        self.assertEqual(overview_chips(order), [])
        self.assertEqual(len(pages(order, 4)), 1)


class MigrationTests(NSPMTestCase):
    """The data step of 0081 on the historical models, and 0080's reversal and column defaults."""

    def migrate(self):
        migration = importlib.import_module("web.migrations.0081_remove_entities_pages")
        apps = MigrationExecutor(connection).loader.project_state([("web", "0081_remove_entities_pages")]).apps
        migration.drop_old_page_data(apps, None)

    def test_the_ids_of_the_removed_pages_are_left_for_mqttmanager(self):
        # The test database has no such table any more, so the model is a stand-in that lists two pages.
        pages = types.SimpleNamespace(objects=types.SimpleNamespace(values_list=lambda *args, **kwargs: [4, 9]))
        real = MigrationExecutor(connection).loader.project_state([("web", "0081_remove_entities_pages")]).apps
        apps = types.SimpleNamespace(get_model=lambda app, name: pages if name == "RoomEntitiesPage" else real.get_model(app, name))
        migration = importlib.import_module("web.migrations.0081_remove_entities_pages")
        Settings.objects.filter(name__startswith="removed_entity_page_").delete()  # What migrating the test database itself left

        migration.leave_page_ids_for_mqttmanager(apps, None)
        migration.leave_page_ids_for_mqttmanager(apps, None)  # Once only

        self.assertEqual(sorted(Settings.objects.filter(name__startswith="removed_entity_page_").values_list("name", flat=True)), ["removed_entity_page_4", "removed_entity_page_9"])

    def test_default_page_rows_are_deleted_and_other_settings_kept(self):
        panel = self.make_panel(self.make_room("Kitchen"))
        NSPanelSettings.objects.create(nspanel=panel, name="default_page", value="2")
        NSPanelSettings.objects.create(nspanel=panel, name="reverse_relays", value="True")

        self.migrate()

        self.assertEqual(list(NSPanelSettings.objects.values_list("name", flat=True)), ["reverse_relays"])

    def test_is_ceiling_light_is_dropped_from_lights_only(self):
        room = self.make_room("Kitchen")
        light = self.make_light(room, "Lamp", light_group="a", is_ceiling_light=True)
        switch = self.make_entity(room, Entity.EntityType.SWITCH, "Fan", is_ceiling_light=True)

        self.migrate()

        light.refresh_from_db()
        switch.refresh_from_db()
        self.assertEqual(light.entity_data, {"controller": "home_assistant", "light_group": "a"})
        self.assertIn("is_ceiling_light", switch.entity_data)

    def test_0080_reverses_to_a_no_op(self):
        migration = importlib.import_module("web.migrations.0080_room_layout")
        self.assertIs(migration.Migration.operations[-1].reverse_code, RunPython.noop)

    def test_new_columns_have_database_defaults(self):
        with connection.cursor() as cursor:
            cursor.execute("INSERT INTO web_room (friendly_name, \"displayOrder\", room_temp_provider, room_temp_sensor, home_assistant_link, home_assistant_area_id) VALUES ('Raw', 1, '', '', 'unset', '')")
        room = Room.objects.get(friendly_name="Raw")
        self.assertEqual((room.tile_density, room.custom_order, room.light_group_a_name, room.light_group_b_name), (6, False, "Ceiling", "Table"))
