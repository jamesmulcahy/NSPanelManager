"""Room labels in Home Assistant, and the tiles of the scripts and scenes that carry them (web/room_label_sync.py)."""

import json
from io import StringIO
from unittest import mock

import websocket
from django.core.management import call_command

from web.models import Room, Scene

from .harness import NSPMTestCase

URL = "/rest/v2/home_assistant/room_labels/sync"


class FakeRegistrySocket:
    """Home Assistant's side of the WebSocket: labels and entity registry, with an admin or a normal token."""

    def __init__(self):
        self.labels = []
        self.entities = []
        self.admin = True
        self.auth_ok = True
        self.fail_on = None
        self.commands = []
        self.replies = []

    def connect(self, url, **kwargs):
        self.url = url
        self.replies = [{"type": "auth_required"}]
        return self

    def close(self):
        pass

    def recv(self):
        return json.dumps(self.replies.pop(0))

    def send(self, text):
        message = json.loads(text)
        if message["type"] == "auth":
            self.replies.append({"type": "auth_ok" if self.auth_ok else "auth_invalid"})
            return
        self.commands.append(message)
        if message["type"] == self.fail_on:
            raise websocket.WebSocketConnectionClosedException("gone")
        self.replies.append({"type": "event", "id": 999})  # Anything else on the wire is skipped
        self.replies.append({"id": message["id"], "type": "result", **self._run(message)})

    def _run(self, message):
        kind = message["type"]
        if kind == "config/label_registry/list":
            return {"success": True, "result": self.labels}
        if kind == "config/entity_registry/list":
            return {"success": True, "result": self.entities}
        if not self.admin:
            return {"success": False, "error": {"code": "unauthorized", "message": "Unauthorized"}}
        if kind == "config/label_registry/create":
            label = {"label_id": message["name"].lower().replace(": ", "_").replace(" ", "_"), "name": message["name"]}
            self.labels.append(label)
            return {"success": True, "result": label}
        if kind == "config/label_registry/update":
            label = next(l for l in self.labels if l["label_id"] == message["label_id"])
            label["name"] = message["name"]
            return {"success": True, "result": label}
        raise AssertionError(f"Unexpected command {kind}")

    def entity(self, entity_id, *labels, name=None, **fields):
        self.entities.append({"entity_id": entity_id, "name": None, "original_name": name or entity_id, "labels": list(labels), "disabled_by": None, **fields})

    def writes(self):
        return [c["type"].rsplit("/", 1)[1] for c in self.commands if not c["type"].endswith("/list")]


class RoomLabelSyncTests(NSPMTestCase):
    def setUp(self):
        super().setUp()
        self.ha = FakeRegistrySocket()
        self._patch("web.home_assistant_websocket.websocket.create_connection", side_effect=self.ha.connect)
        self.oliver = self.make_room("Oliver")
        self.alex = self.make_room("Alex")

    def sync(self, status=200):
        response = self.post_json(URL, {})
        self.assertEqual(response.status_code, status, response.content)
        return response.json()

    def tiles(self, room):
        return list(Scene.objects.filter(room=room, label_synced=True).order_by("backend_name").values_list("backend_name", "friendly_name"))

    def label_of(self, room):
        return Room.objects.get(pk=room.pk).home_assistant_label_id

    # ------------------------------------------------------------ labels

    def test_creates_a_label_per_room_once(self):
        self.sync()
        self.assertEqual([l["name"] for l in self.ha.labels], ["NSPanel: Oliver", "NSPanel: Alex"])
        self.assertEqual(self.label_of(self.oliver), "nspanel_oliver")
        self.sync()
        self.assertEqual(self.ha.writes(), ["create", "create"])
        self.assertEqual(self.ha.url, "ws://home-assistant.test/api/websocket")

    def test_adopts_a_label_that_has_the_name(self):
        self.ha.labels = [{"label_id": "mine", "name": "nspanel:oliver"}]
        self.sync()
        self.assertEqual(self.label_of(self.oliver), "mine")
        self.assertEqual(self.ha.writes(), ["create"])  # Alex's

    def test_renaming_the_room_renames_its_label(self):
        self.sync()
        self.oliver.refresh_from_db()
        self.oliver.friendly_name = "Ollie"
        self.oliver.save()
        self.sync()
        self.assertEqual(self.ha.labels[0], {"label_id": "nspanel_oliver", "name": "NSPanel: Ollie"})
        self.assertEqual(self.label_of(self.oliver), "nspanel_oliver")

    def test_a_label_renamed_in_home_assistant_keeps_its_name_and_room(self):
        self.sync()
        self.ha.labels[0]["name"] = "Oliver's panel"
        self.ha.entity("script.clean_room", "nspanel_oliver")
        self.sync()
        self.assertEqual(self.ha.labels[0]["name"], "Oliver's panel")
        self.assertEqual(len(self.tiles(self.oliver)), 1)

    def test_deleting_a_room_keeps_the_label(self):
        self.sync()
        self.oliver.delete()
        self.sync()
        self.assertEqual(len(self.ha.labels), 2)

    def test_rooms_with_the_same_name_do_not_share_a_label(self):
        twin = self.make_room("Oliver")
        self.assertEqual(len(self.sync()["label_errors"]), 1)
        self.assertEqual(self.label_of(twin), "")

    def test_without_admin_rights_known_labels_still_work(self):
        self.ha.admin = False
        self.ha.labels = [{"label_id": "mine", "name": "NSPanel: Oliver"}]
        self.ha.entity("script.clean_room", "mine", name="Clean Room")
        result = self.sync()
        self.assertEqual(result["label_errors"], ['"NSPanel: Alex": Unauthorized'])
        self.assertEqual(self.tiles(self.oliver), [("script.clean_room", "Clean Room")])

    # ------------------------------------------------------------- tiles

    def test_one_script_in_two_rooms(self):
        self.sync()
        self.ha.entity("script.clean_room", "nspanel_oliver", "nspanel_alex", name="Clean Room")
        self.ha.entity("scene.relax", "nspanel_alex", "other", name="Relax")
        self.ha.entity("light.lamp", "nspanel_oliver")
        self.ha.entity("script.unlabelled")
        self.ha.entity("script.disabled", "nspanel_oliver", disabled_by="user")
        self.mqttmanager.reset()
        result = self.sync()
        self.assertEqual(self.tiles(self.oliver), [("script.clean_room", "Clean Room")])
        self.assertEqual(self.tiles(self.alex), [("scene.relax", "Relax"), ("script.clean_room", "Clean Room")])
        self.assertEqual(len(result["created"]), 3)
        self.assertManagerReloaded(times=1)
        self.mqttmanager.reset()
        self.sync()
        self.assertManagerNotReloaded()

    def test_rename_keeps_the_tile_and_its_place(self):
        self.sync()
        self.ha.entity("script.a", "nspanel_oliver", name="A")
        self.ha.entity("script.b", "nspanel_oliver", name="B")
        self.sync()
        Room.objects.filter(pk=self.oliver.pk).update(custom_order=True)
        before = Scene.objects.get(backend_name="script.a")
        self.ha.entities[0]["name"] = "Zebra"
        self.assertEqual(self.sync()["renamed"], [{"entity_id": "script.a", "name": "Zebra", "room_name": "Oliver"}])
        after = Scene.objects.get(backend_name="script.a")
        self.assertEqual((after.pk, after.room_order), (before.pk, before.room_order))

    def test_removing_a_label_removes_only_that_rooms_tile(self):
        self.sync()
        self.ha.entity("script.clean_room", "nspanel_oliver", "nspanel_alex")
        self.sync()
        self.ha.entities[0]["labels"] = ["nspanel_alex"]
        self.sync()
        self.assertEqual(self.tiles(self.oliver), [])
        self.assertEqual(len(self.tiles(self.alex)), 1)

    def test_scenes_added_by_hand_are_left_alone_and_not_doubled(self):
        by_hand = self.make_scene(self.oliver, "My name", backend_name="script.clean_room")
        other = self.make_scene(self.oliver, "Other", backend_name="script.other")
        self.sync()
        self.ha.entity("script.clean_room", "nspanel_oliver", name="Clean Room")
        self.sync()
        self.assertEqual(self.tiles(self.oliver), [])
        by_hand.refresh_from_db()
        self.assertEqual(by_hand.friendly_name, "My name")
        self.assertTrue(Scene.objects.filter(pk=other.pk).exists())

    def test_a_long_name_is_cut(self):
        self.sync()
        self.ha.entity("script.long", "nspanel_oliver", name="x" * 100)
        self.sync()
        self.assertEqual(self.tiles(self.oliver), [("script.long", "x" * 64)])

    # ---------------------------------------------------------- failures

    def test_a_failed_read_changes_nothing(self):
        self.sync()
        self.ha.entity("script.clean_room", "nspanel_oliver")
        self.sync()
        for command in ("config/label_registry/list", "config/entity_registry/list"):
            self.ha.fail_on = command
            self.assertIn("Lost the connection", self.sync(status=502)["detail"])
        self.ha.fail_on = None
        self.ha.auth_ok = False
        self.assertIn("rejected", self.sync(status=502)["detail"])
        self.assertEqual(len(self.tiles(self.oliver)), 1)

    def test_command_logs_an_unreachable_home_assistant(self):
        with mock.patch("web.home_assistant_websocket.websocket.create_connection", side_effect=ConnectionRefusedError("no")):
            with self.assertLogs("web.management.commands.sync_room_labels", "WARNING"):
                call_command("sync_room_labels", stdout=StringIO())
