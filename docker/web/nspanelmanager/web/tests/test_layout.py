"""Reading and deleting entities and scenes through the REST endpoints the React UI calls."""

from django.urls import reverse

from web.models import Entity, Scene

from .harness import NSPMTestCase


class ReadEntityTests(NSPMTestCase):
    def test_get_entity(self):
        room = self.make_room("Kitchen")
        light = self.make_light(room, "Ceiling", home_assistant_name="light.ceiling")

        response = self.client.get(reverse("rest_get_entity", kwargs={"entity_id": light.id}))

        self.assertEqual(response.status_code, 200)
        body = response.json()
        self.assertEqual((body["id"], body["friendly_name"]), (light.id, "Ceiling"))
        self.assertEqual((body["controller"], body["home_assistant_name"]), ("home_assistant", "light.ceiling"))


class DeleteEntityTests(NSPMTestCase):
    def setUp(self):
        super().setUp()
        self.room = self.make_room("Kitchen")

    def test_delete_entity(self):
        doomed = self.make_light(self.room, "Ceiling")
        kept = self.make_light(self.room, "Lamp")

        response = self.client.delete(reverse("rest_get_entity", kwargs={"entity_id": doomed.id}))

        self.assertEqual(response.status_code, 200)
        self.assertEqual(list(Entity.objects.values_list("id", flat=True)), [kept.id])
        self.assertManagerReloaded(times=1)

    def test_delete_unknown_entity_is_rejected(self):
        self.make_light(self.room)

        self.assertRejected(self.client.delete(reverse("rest_get_entity", kwargs={"entity_id": 999})))
        self.assertEqual(Entity.objects.count(), 1)
        self.assertManagerNotReloaded()

    def test_delete_scene(self):
        scene = self.make_scene(self.room)

        response = self.client.delete(reverse("rest_get_scene", kwargs={"scene_id": scene.id}))

        self.assertEqual(response.status_code, 200)
        self.assertFalse(Scene.objects.exists())

    def test_delete_scene_reloads_manager(self):
        scene = self.make_scene(self.room)

        self.client.delete(reverse("rest_get_scene", kwargs={"scene_id": scene.id}))

        self.assertManagerReloaded(times=1)

    def test_delete_unknown_scene_is_rejected(self):
        self.assertRejected(self.client.delete(reverse("rest_get_scene", kwargs={"scene_id": 999})))
