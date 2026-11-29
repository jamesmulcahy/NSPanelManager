"""
The fixture rooms of ROOM_PAGES_CONTRACT.md section 7, built as Django rows.

Each builder takes a saved Room and creates its entities and scenes (the signals place them), and
returns the names in the order the room should come out in automatic order, so a test can assert
against the same expectations as the simulator, MQTTManager and QEMU tests.
"""

from web.entity_data import build_cover_entity_data, build_light_entity_data, build_media_player_entity_data, build_thermostat_entity_data
from web.models import Entity, Scene


def light(room, name, group="", can_color_temperature=True):
    return Entity.objects.create(
        room=room,
        friendly_name=name,
        entity_type=Entity.EntityType.LIGHT,
        entity_data=build_light_entity_data(
            controller="home_assistant",
            home_assistant_name=f"light.{name.lower().replace(' ', '_')}",
            can_dim=True,
            can_color_temperature=can_color_temperature,
            can_rgb=False,
            is_ceiling_light=group == "a",
            light_group=group,
            controlled_by_nspanel_main_page=True,
        ),
    )


def media_player(room, name):
    return Entity.objects.create(room=room, friendly_name=name, entity_type=Entity.EntityType.MEDIA_PLAYER, entity_data=build_media_player_entity_data(controller="home_assistant", home_assistant_name=f"media_player.{name.lower().replace(' ', '_')}"))


def cover(room, name):
    return Entity.objects.create(room=room, friendly_name=name, entity_type=Entity.EntityType.COVER, entity_data=build_cover_entity_data(controller="home_assistant", home_assistant_name=f"cover.{name.lower().replace(' ', '_')}"))


def thermostat(room, name):
    return Entity.objects.create(room=room, friendly_name=name, entity_type=Entity.EntityType.THERMOSTAT, entity_data=build_thermostat_entity_data(controller="home_assistant", home_assistant_name=f"climate.{name.lower().replace(' ', '_')}"))


def switch(room, name):
    return Entity.objects.create(room=room, friendly_name=name, entity_type=Entity.EntityType.SWITCH, entity_data={"controller": "home_assistant", "home_assistant_name": f"switch.{name.lower().replace(' ', '_')}"})


def button(room, name):
    return Entity.objects.create(room=room, friendly_name=name, entity_type=Entity.EntityType.BUTTON, entity_data={"controller": "home_assistant", "home_assistant_name": f"button.{name.lower().replace(' ', '_')}"})


def scene(room, name):
    return Scene.objects.create(room=room, friendly_name=name, scene_type="home_assistant", backend_name=f"scene.{name.lower().replace(' ', '_')}", room_view_position=0)


def build_full(room):
    """23 tiles: 6 lights (group a 3, group b 2, 1 ungrouped), 1 media player, 3 covers, 1 thermostat, 2 switches, 1 button, 9 scenes."""
    for name in ("Ceiling Spots", "Hallway Ceiling", "Island Pendants"):
        light(room, name, "a")
    for name in ("Dining Lamp", "Reading Lamp"):
        light(room, name, "b")
    light(room, "Under Cabinet", "")
    media_player(room, "Kitchen Sonos")
    for name in ("Blind Left", "Blind Right", "Patio Shade"):
        cover(room, name)
    thermostat(room, "Kitchen Thermostat")
    for name in ("Coffee Machine", "Extractor Fan"):
        switch(room, name)
    button(room, "Doorbell")
    for name in ("Dinner", "Bright", "Off", "Movie", "Night", "Morning", "Cleaning", "Party", "Reading"):
        scene(room, name)
    return FULL_ORDER


FULL_ORDER = [
    "Ceiling Spots",
    "Dining Lamp",
    "Hallway Ceiling",
    "Island Pendants",
    "Reading Lamp",
    "Under Cabinet",
    "Kitchen Sonos",
    "Blind Left",
    "Blind Right",
    "Patio Shade",
    "Kitchen Thermostat",
    "Coffee Machine",
    "Extractor Fan",
    "Doorbell",
    "Bright",
    "Cleaning",
    "Dinner",
    "Morning",
    "Movie",
    "Night",
    "Off",
    "Party",
    "Reading",
]


def build_big(room):
    """40 tiles: 20 lights, 4 media players, 6 covers, 10 scenes. Names sort in creation order within a domain."""
    names = []
    for index in range(20):
        names.append(light(room, f"Light {index:02d}").friendly_name)
    for index in range(4):
        names.append(media_player(room, f"Player {index:02d}").friendly_name)
    for index in range(6):
        names.append(cover(room, f"Cover {index:02d}").friendly_name)
    for index in range(10):
        names.append(scene(room, f"Scene {index:02d}").friendly_name)
    return names


def build_tiles_only(room):
    """2 switches, 2 buttons: every overview section is empty."""
    switch(room, "Porch Fan")
    switch(room, "Attic Fan")
    button(room, "Garage Door")
    button(room, "Chime")
    return ["Attic Fan", "Porch Fan", "Chime", "Garage Door"]
