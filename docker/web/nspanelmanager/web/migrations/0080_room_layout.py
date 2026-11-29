from django.db import migrations, models

# Copies of the ordering in web/room_layout.py as it is today: a migration must not import the live
# module, which changes after it.
DOMAIN_ORDER = ("light", "media_player", "cover", "thermostat", "switch", "button", "scene")


def fill_room_layout(apps, schema_editor):
    Room = apps.get_model("web", "Room")
    Entity = apps.get_model("web", "Entity")
    Scene = apps.get_model("web", "Scene")
    RoomEntitiesPage = apps.get_model("web", "RoomEntitiesPage")

    # D8: the old page order is not kept. Every room starts automatic, with the density nearest to its pages.
    big_page_rooms = set(RoomEntitiesPage.objects.filter(page_type=12, room__isnull=False).values_list("room_id", flat=True))
    for room in Room.objects.all():
        room.tile_density = 8 if room.id in big_page_rooms else 6
        room.custom_order = False
        room.save(update_fields=["tile_density", "custom_order"])

    # Ceiling lights are group a, the rest group b. is_ceiling_light stays until cleanup.
    for light in Entity.objects.filter(entity_type="light"):
        data = light.entity_data if isinstance(light.entity_data, dict) else {}
        data["light_group"] = "a" if data.get("is_ceiling_light") else "b"
        light.entity_data = data
        light.save(update_fields=["entity_data"])

    for room in Room.objects.all():
        items = []
        for entity in Entity.objects.filter(room=room):
            items.append((entity.entity_type, entity.friendly_name, "entity", entity.id))
        for scene in Scene.objects.filter(room=room):
            items.append(("scene", scene.friendly_name, "scene", scene.id))
        items.sort(key=lambda item: (DOMAIN_ORDER.index(item[0]) if item[0] in DOMAIN_ORDER else len(DOMAIN_ORDER), item[1].casefold(), item[2], item[3]))
        for position, (_, _, kind, item_id) in enumerate(items):
            (Entity if kind == "entity" else Scene).objects.filter(id=item_id).update(room_order=position)


class Migration(migrations.Migration):
    dependencies = [
        ("web", "0079_nspanel_waveshare_p4_features"),
    ]

    operations = [
        migrations.AddField(
            model_name="room",
            name="tile_density",
            field=models.IntegerField(choices=[(4, "4"), (6, "6"), (8, "8")], db_default=6, default=6),
        ),
        migrations.AddField(
            model_name="room",
            name="custom_order",
            field=models.BooleanField(db_default=False, default=False),
        ),
        migrations.AddField(
            model_name="room",
            name="light_group_a_name",
            field=models.CharField(db_default="Ceiling", default="Ceiling", max_length=30),
        ),
        migrations.AddField(
            model_name="room",
            name="light_group_b_name",
            field=models.CharField(db_default="Table", default="Table", max_length=30),
        ),
        migrations.AddField(
            model_name="entity",
            name="room_order",
            field=models.IntegerField(null=True),
        ),
        migrations.AddField(
            model_name="scene",
            name="room_order",
            field=models.IntegerField(null=True),
        ),
        migrations.RunPython(fill_room_layout, migrations.RunPython.noop),
    ]
