"""The to-do list entity type: /rest/entities/todos (the payload the React add/edit modal sends) and its place in the room order."""

from django.urls import reverse

from web import room_layout
from web.models import Entity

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

    def test_sounds_are_stored_under_the_plan_keys(self):
        sounds = {"added_sound": "tick:d=64,o=7,b=625:b", "reminder_sound": "", "reminder_interval_minutes": 30, "pin_seconds": 0}
        self.assertEqual(self.save(self.payload(**sounds)).status_code, 200)

        todo = Entity.objects.get()
        self.assertEqual(todo.entity_data, {"controller": "home_assistant", "home_assistant_name": "todo.alex_routine", **sounds})
        self.assertLoadableByManager(todo)

    def test_edit_keeps_sounds_that_are_not_sent(self):
        sounds = {"added_sound": "tick:d=64,o=7,b=625:b", "reminder_interval_minutes": 20}
        self.save(self.payload(**sounds))
        todo = Entity.objects.get()

        self.assertEqual(self.save(self.payload(id=todo.id, friendly_name="Renamed", pin_seconds=90)).status_code, 200)

        todo.refresh_from_db()
        self.assertEqual(todo.entity_data["added_sound"], "tick:d=64,o=7,b=625:b")
        self.assertEqual(todo.entity_data["reminder_interval_minutes"], 20)
        self.assertEqual(todo.entity_data["pin_seconds"], 90)
        self.assertEqual(todo.entity_data["home_assistant_name"], "todo.alex_routine")

    def test_existing_list_without_sounds_still_saves_and_loads(self):
        self.save(self.payload())
        todo = Entity.objects.get()
        self.assertNotIn("added_sound", todo.entity_data)
        self.assertEqual(self.save(self.payload(id=todo.id)).status_code, 200)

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
