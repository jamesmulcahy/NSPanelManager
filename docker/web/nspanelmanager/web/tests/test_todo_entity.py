"""The to-do list entity type: /rest/entities/todos (the payload the React add/edit modal sends) and its place in the room order."""

from django.db import connection
from django.db.migrations.executor import MigrationExecutor
from django.test import TransactionTestCase
from django.urls import reverse

from web import room_layout
from web.models import Entity, TodoList

from . import room_fixtures
from .harness import NSPMTestCase
from .test_entities import EntityRESTCommonTests, EntityRESTTestCase


class TodoTests(EntityRESTCommonTests, EntityRESTTestCase):
    url = "rest_entities_todos"
    optional_fields = ("type", "entity_type")  # Sent by the form, not needed

    def payload(self, **overrides):
        return {
            "room_id": self.room.id,
            "controller": "home_assistant",
            "type": "entity",
            "entity_type": "todo",
            "friendly_name": "Alex's routine",
            "home_assistant_name": "todo.alex_routine",
        } | overrides

    def test_add_todo(self):
        self.assertEqual(self.save(self.payload(id=None)).status_code, 200)

        todo = Entity.objects.get()
        self.assertEqual(todo.entity_type, Entity.EntityType.TODO)
        self.assertEqual(todo.entity_type, "todo")
        self.assertEqual(todo.friendly_name, "Alex's routine")
        self.assertEqual(todo.entity_data, {"controller": "home_assistant", "home_assistant_name": "todo.alex_routine"})
        self.assertLoadableByManager(todo)
        self.assertManagerReloaded(times=1)

    def test_sounds_are_stored_on_the_list(self):
        sounds = {"added_sound": "tick:d=64,o=7,b=625:b", "reminder_sound": "", "reminder_interval_minutes": 30, "pin_seconds": 0}
        self.assertEqual(self.save(self.payload(**sounds)).status_code, 200)

        todo = Entity.objects.get()
        self.assertEqual(todo.entity_data, {"controller": "home_assistant", "home_assistant_name": "todo.alex_routine"})
        self.assertLoadableByManager(todo)
        todo_list = TodoList.objects.get()
        self.assertEqual((todo_list.home_assistant_name, todo_list.friendly_name), ("todo.alex_routine", "Alex's routine"))
        self.assertEqual({key: getattr(todo_list, key) for key in sounds}, sounds)
        self.assertEqual(self.get_entity(todo), self.get_entity(todo) | sounds)

    def test_edit_keeps_sounds_that_are_not_sent(self):
        self.save(self.payload(added_sound="tick:d=64,o=7,b=625:b", reminder_interval_minutes=20))
        todo = Entity.objects.get()

        self.assertEqual(self.save(self.payload(id=todo.id, friendly_name="Renamed", pin_seconds=90)).status_code, 200)

        todo_list = TodoList.objects.get()
        self.assertEqual((todo_list.added_sound, todo_list.reminder_interval_minutes, todo_list.pin_seconds), ("tick:d=64,o=7,b=625:b", 20, 90))

    def test_a_list_without_sounds_has_the_defaults(self):
        self.save(self.payload())
        defaults = {"added_sound": "", "reminder_sound": "", "reminder_interval_minutes": 15, "pin_seconds": 60}
        stored = self.get_entity(Entity.objects.get())
        self.assertEqual({key: stored[key] for key in defaults}, defaults)

    def get_entity(self, todo):
        return self.client.get(reverse("rest_get_entity", kwargs={"entity_id": todo.id})).json()

    def test_settings_and_name_are_shared_between_rooms(self):
        kitchen, office = self.room, self.make_room("Office")
        self.save(self.payload(added_sound="tick:d=64,o=7,b=625:b", pin_seconds=90))
        self.save(self.payload(room_id=office.id))  # Adding it without sounds keeps the list's
        self.save(self.payload(home_assistant_name="todo.oliver_routine", friendly_name="Oliver's routine"))
        in_kitchen, in_office, other = Entity.objects.order_by("id")
        self.assertEqual((in_kitchen.room, in_office.room), (kitchen, office))
        self.assertEqual(self.get_entity(in_office)["added_sound"], "tick:d=64,o=7,b=625:b")
        self.mqttmanager.reset()

        self.save(self.payload(id=in_office.id, room_id=office.id, friendly_name="Alex", reminder_interval_minutes=45))

        self.assertManagerReloaded(times=1)
        for todo in (in_kitchen, in_office):
            stored = self.get_entity(todo)
            self.assertEqual((stored["friendly_name"], stored["added_sound"], stored["reminder_interval_minutes"], stored["pin_seconds"]), ("Alex", "tick:d=64,o=7,b=625:b", 45, 90))
        self.assertEqual((self.get_entity(in_kitchen)["room_id"], self.get_entity(in_office)["room_id"]), (kitchen.id, office.id))
        stored = self.get_entity(other)
        self.assertEqual((stored["friendly_name"], stored["added_sound"], stored["reminder_interval_minutes"]), ("Oliver's routine", "", 15))

    def test_changing_an_entry_to_another_list_uses_that_lists_settings(self):
        self.save(self.payload(added_sound="tick:d=64,o=7,b=625:b"))
        self.save(self.payload(home_assistant_name="todo.oliver_routine", friendly_name="Oliver", pin_seconds=5))
        todo = Entity.objects.order_by("id").first()

        self.save(self.payload(id=todo.id, home_assistant_name="todo.oliver_routine", friendly_name="Oliver"))

        stored = self.get_entity(todo)
        self.assertEqual((stored["added_sound"], stored["pin_seconds"]), ("", 5))
        self.assertEqual(TodoList.objects.get(home_assistant_name="todo.alex_routine").added_sound, "tick:d=64,o=7,b=625:b")

    def test_other_methods_are_rejected(self):
        # GET lists the to-do lists (test_get_lists)
        self.assertCreatesNothing(self.post_json(reverse(self.url), self.payload()))
        self.assertFalse(TodoList.objects.exists())

    def test_get_lists(self):
        office = self.make_room("Office")
        self.save(self.payload(pin_seconds=90))
        self.save(self.payload(room_id=office.id))
        response = self.client.get(reverse(self.url))
        self.assertEqual(response.status_code, 200)
        self.assertEqual(
            response.json(),
            {
                "todo_lists": [
                    {
                        "home_assistant_name": "todo.alex_routine",
                        "friendly_name": "Alex's routine",
                        "added_sound": "",
                        "reminder_sound": "",
                        "reminder_interval_minutes": 15,
                        "pin_seconds": 90,
                        "rooms": [{"id": self.room.id, "friendly_name": self.room.friendly_name}, {"id": office.id, "friendly_name": "Office"}],
                    }
                ]
            },
        )

    def test_a_list_removed_from_every_room_keeps_its_settings(self):
        self.save(self.payload(pin_seconds=90))
        Entity.objects.get().delete()
        (todo_list,) = self.client.get(reverse(self.url)).json()["todo_lists"]
        self.assertEqual((todo_list["pin_seconds"], todo_list["rooms"]), (90, []))
        self.save(self.payload())
        self.assertEqual(self.get_entity(Entity.objects.get())["pin_seconds"], 90)

    def test_invalid_sounds_are_rejected(self):
        for overrides in (
            {"added_sound": "beep"},
            {"reminder_sound": "x:b=999:c"},
            {"added_sound": 5},
            {"reminder_interval_minutes": 0},
            {"reminder_interval_minutes": 241},
            {"reminder_interval_minutes": "15"},
            {"reminder_interval_minutes": True},
            {"reminder_interval_minutes": 1.5},
            {"pin_seconds": -1},
            {"pin_seconds": 601},
            {"pin_seconds": None},
        ):
            with self.subTest(overrides=overrides):
                self.assertEqual(self.save(self.payload(**overrides)).status_code, 400)
        self.assertFalse(Entity.objects.exists())
        self.assertFalse(TodoList.objects.exists())

    def test_limits_are_inclusive(self):
        for overrides in ({"reminder_interval_minutes": 1, "pin_seconds": 0}, {"reminder_interval_minutes": 240, "pin_seconds": 600}):
            with self.subTest(overrides=overrides):
                self.assertEqual(self.save(self.payload(id=None, **overrides)).status_code, 200)

    def test_only_home_assistant(self):
        for controller in ("openhab", "nspm", ""):
            with self.subTest(controller=controller):
                self.assertEqual(self.save(self.payload(controller=controller)).status_code, 400)
        self.assertFalse(Entity.objects.exists())

    def test_home_assistant_name_must_be_a_todo_entity(self):
        for name in ("switch.fan", "", "todo"):
            with self.subTest(name=name):
                self.assertEqual(self.save(self.payload(home_assistant_name=name)).status_code, 400)
        self.assertCreatesNothing(self.save(self.payload(friendly_name="  ")))

    def test_edit_keeps_the_source(self):
        self.save(self.payload())
        todo = Entity.objects.get()

        self.assertEqual(self.save(self.payload(id=todo.id, friendly_name="Renamed")).status_code, 200)

        todo.refresh_from_db()
        self.assertEqual((todo.friendly_name, todo.entity_data["home_assistant_name"]), ("Renamed", "todo.alex_routine"))

    def test_edit_of_another_type_is_rejected(self):
        light = self.make_light(self.room)
        self.assertEqual(self.save(self.payload(id=light.id)).status_code, 409)
        light.refresh_from_db()
        self.assertEqual(light.entity_type, Entity.EntityType.LIGHT)

    def test_delete(self):
        self.save(self.payload())
        todo = Entity.objects.get()
        self.mqttmanager.reset()
        self.assertEqual(self.client.delete(reverse("rest_get_entity", kwargs={"entity_id": todo.id}), HTTP_X_CSRFTOKEN=self.csrf_token).status_code, 200)
        self.assertFalse(Entity.objects.exists())
        self.assertManagerReloaded(times=1)


class TodoRoomOrderTests(NSPMTestCase):
    def test_domain_order(self):
        order = room_layout.DOMAIN_ORDER
        self.assertEqual(order.index("todo"), order.index("thermostat") + 1)
        self.assertEqual(order.index("switch"), order.index("todo") + 1)

    def test_todo_sorts_between_thermostat_and_switch(self):
        room = self.make_room("Kitchen")
        room_fixtures.build_full(room)
        for name in ("Alex", "Oliver"):
            Entity.objects.create(
                room=room,
                friendly_name=name,
                entity_type=Entity.EntityType.TODO,
                entity_data={"controller": "home_assistant", "home_assistant_name": f"todo.{name.lower()}"},
            )

        response = self.client.get(reverse("rest_v2_room_layout", kwargs={"pk": room.id}))
        self.assertEqual(response.status_code, 200, response.content)
        order = response.json()["order"]
        names = [item["name"] for item in order]
        thermostat = names.index("Kitchen Thermostat")
        self.assertEqual(names[thermostat + 1 : thermostat + 4], ["Alex", "Oliver", "Coffee Machine"])
        self.assertEqual(order[thermostat + 1]["domain"], "todo")


class TodoListMigrationTests(TransactionTestCase):
    BEFORE = [("web", "0082_alter_entity_entity_type")]
    AFTER = [("web", "0083_todolist")]

    def migrate(self, target):
        executor = MigrationExecutor(connection)
        executor.migrate(target)
        return MigrationExecutor(connection).loader.project_state(target).apps

    def setUp(self):
        self.addCleanup(lambda: self.migrate(MigrationExecutor(connection).loader.graph.leaf_nodes()))
        apps = self.migrate(self.BEFORE)
        self.Entity = apps.get_model("web", "Entity")
        self.room = apps.get_model("web", "Room").objects.create(friendly_name="Kitchen")

    def add(self, home_assistant_name, friendly_name="Chores", **settings):
        data = {"controller": "home_assistant", "home_assistant_name": home_assistant_name, **settings}
        return self.Entity.objects.create(room=self.room, friendly_name=friendly_name, entity_type="todo", entity_data=data).id

    def test_settings_move_to_the_list_and_back(self):
        chime = {"added_sound": "a:d=8:c", "reminder_sound": "", "reminder_interval_minutes": 25, "pin_seconds": 0}
        self.add("todo.chores")  # No settings: not the one to keep, though it is the oldest
        self.add("todo.chores", added_sound="", reminder_sound="", reminder_interval_minutes=5, pin_seconds=5)
        self.add("todo.chores", "House Chores", **chime)
        self.add("todo.chores", added_sound="b:d=8:d", reminder_interval_minutes=30)
        self.add("todo.plain", "Plain")
        self.add("todo.odd", "Odd", added_sound=5, reminder_interval_minutes=True, pin_seconds=30)
        self.Entity.objects.create(room=self.room, friendly_name="Broken", entity_type="todo", entity_data={"controller": "home_assistant"})
        light = self.Entity.objects.create(room=self.room, entity_type="light", entity_data={"controller": "openhab", "pin_seconds": 1}).id

        with self.assertLogs(level="WARNING") as logs:
            apps = self.migrate(self.AFTER)
        self.assertEqual(len(logs.output), 3)

        lists = {row.pop("home_assistant_name"): row for row in apps.get_model("web", "TodoList").objects.values()}
        for row in lists.values():
            row.pop("id")
        defaults = {"added_sound": "", "reminder_sound": "", "reminder_interval_minutes": 15, "pin_seconds": 60}
        self.assertEqual(
            lists,
            {
                "todo.chores": {"friendly_name": "House Chores", **chime},
                "todo.plain": {"friendly_name": "Plain", **defaults},
                "todo.odd": {"friendly_name": "Odd", **defaults, "pin_seconds": 30},
            },
        )
        Entity = apps.get_model("web", "Entity")
        chores = Entity.objects.filter(entity_data__home_assistant_name="todo.chores")
        self.assertEqual(chores.count(), 4)
        for entity in chores:
            self.assertEqual((entity.friendly_name, entity.entity_data), ("House Chores", {"controller": "home_assistant", "home_assistant_name": "todo.chores"}))
        self.assertEqual(Entity.objects.get(id=light).entity_data, {"controller": "openhab", "pin_seconds": 1})

        apps = self.migrate(self.BEFORE)
        for entity in apps.get_model("web", "Entity").objects.filter(entity_data__home_assistant_name="todo.chores"):
            self.assertEqual(entity.entity_data, {"controller": "home_assistant", "home_assistant_name": "todo.chores", **chime})
