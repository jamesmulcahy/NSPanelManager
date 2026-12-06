"""A REST request naming a row that does not exist is a 404, not a 500."""

from django.urls import reverse

from web.models import Entity, NSPanel, Room, Scene

from .harness import NSPMTestCase

MISSING_ID = 9999


class MissingRowTests(NSPMTestCase):
    def setUp(self):
        super().setUp()
        self.room = self.make_room()

    def assertNotFound(self, response, model=None):
        self.assertEqual(response.status_code, 404, response.content)
        body = response.json()
        self.assertEqual(body["status"], "error")
        if model:
            self.assertEqual(body["message"], f"No {model} with id {MISSING_ID}.")
        self.assertManagerNotReloaded()

    def test_get_missing_entity(self):
        self.assertNotFound(self.client.get(reverse("rest_get_entity", args=[MISSING_ID])), "entity")

    def test_get_existing_entity(self):
        light = self.make_light(self.room)
        response = self.client.get(reverse("rest_get_entity", args=[light.id]))
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.json()["id"], light.id)

    def test_delete_missing_entity(self):
        self.assertNotFound(self.client.delete(reverse("rest_get_entity", args=[MISSING_ID])), "entity")

    def test_get_and_delete_missing_scene(self):
        url = reverse("rest_get_scene", args=[MISSING_ID])
        self.assertNotFound(self.client.get(url), "scene")
        self.assertNotFound(self.client.delete(url), "scene")

    def test_delete_missing_room(self):
        self.assertNotFound(self.client.delete(reverse("rest_room_delete", args=[MISSING_ID])), "room")
        self.assertTrue(Room.objects.filter(id=self.room.id).exists())

    def test_delete_accept_deny_missing_panel(self):
        self.assertNotFound(self.client.delete(reverse("delete_nspanel", args=[MISSING_ID])), "nspanel")
        self.assertNotFound(self.post_json(reverse("nspanel_accept", args=[MISSING_ID]), {"room_id": self.room.id}), "nspanel")
        self.assertNotFound(self.post_json(reverse("nspanel_deny", args=[MISSING_ID]), {}), "nspanel")

    def test_accept_panel_into_missing_room(self):
        panel = self.make_panel(self.room)
        response = self.post_json(reverse("nspanel_accept", args=[panel.id]), {"room_id": MISSING_ID})
        self.assertNotFound(response)
        self.assertFalse(NSPanel.objects.get(id=panel.id).accepted)

    def test_update_missing_entity(self):
        payload = {
            "id": MISSING_ID,
            "room_id": self.room.id,
            "controller": "home_assistant",
            "type": "entity",
            "entity_type": "todo",
            "friendly_name": "Chores",
            "home_assistant_name": "todo.chores",
        }
        self.assertNotFound(self.put_json(reverse("rest_entities_todos"), payload))
        self.assertFalse(Entity.objects.exists())

    def test_update_scene_missing_id_and_room(self):
        payload = {"room_id": self.room.id, "controller": "home_assistant", "type": "scene", "friendly_name": "Movie", "scene_type": "home_assistant", "backend_name": "scene.movie"}
        self.assertNotFound(self.put_json(reverse("rest_entities_scenes"), payload | {"id": MISSING_ID}))
        self.assertNotFound(self.put_json(reverse("rest_entities_scenes"), payload | {"room_id": MISSING_ID}))
        self.assertFalse(Scene.objects.exists())

    def test_update_missing_room(self):
        self.assertNotFound(self.put_json(reverse("rest_rooms_create"), {"id": MISSING_ID, "friendly_name": "Gone"}), "room")
