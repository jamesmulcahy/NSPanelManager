from django.db import migrations


def leave_page_ids_for_mqttmanager(apps, schema_editor):
    RoomEntitiesPage = apps.get_model("web", "RoomEntitiesPage")
    Settings = apps.get_model("web", "Settings")

    # MQTTManager published every page's state, retained, on nspanel/mqttmanager_<address>/entity_pages/<id>/state. The
    # table is dropped below, so leave the ids for MQTTManager to clear those topics once (it deletes these rows).
    for page_id in RoomEntitiesPage.objects.values_list("id", flat=True):
        Settings.objects.get_or_create(name=f"removed_entity_page_{page_id}", defaults={"value": "1"})


def drop_old_page_data(apps, schema_editor):
    NSPanelSettings = apps.get_model("web", "NSPanelSettings")
    Entity = apps.get_model("web", "Entity")

    NSPanelSettings.objects.filter(name="default_page").delete()

    # light_group replaced is_ceiling_light in room-layout migration 0080, which left both in place.
    for light in Entity.objects.filter(entity_type="light"):
        data = light.entity_data
        if isinstance(data, dict) and "is_ceiling_light" in data:
            data.pop("is_ceiling_light")
            light.entity_data = data
            light.save(update_fields=["entity_data"])


class Migration(migrations.Migration):
    dependencies = [
        ("web", "0080_room_layout"),
    ]

    operations = [
        migrations.RunPython(leave_page_ids_for_mqttmanager, migrations.RunPython.noop),
        migrations.RunPython(drop_old_page_data, migrations.RunPython.noop),
        migrations.RemoveField(model_name="entity", name="entities_page"),
        migrations.RemoveField(model_name="entity", name="room_view_position"),
        migrations.RemoveField(model_name="scene", name="entities_page"),
        migrations.RemoveField(model_name="scene", name="room_view_position"),
        migrations.DeleteModel(name="RoomEntitiesPage"),
    ]
