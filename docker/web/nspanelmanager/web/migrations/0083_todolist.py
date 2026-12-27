import logging

from django.db import migrations, models

DEFAULTS = {"added_sound": "", "reminder_sound": "", "reminder_interval_minutes": 15, "pin_seconds": 60}


def _stored_settings(data):
    """The sound settings in an entity_data, without the ones MQTTManager would have ignored for their type."""
    return {key: data[key] for key, default in DEFAULTS.items() if type(data.get(key)) is type(default)}


def share_settings(apps, schema_editor):
    """Each room's entry for a list had its own settings. Keep one set per list."""
    Entity = apps.get_model("web", "Entity")
    TodoList = apps.get_model("web", "TodoList")

    entries_by_list = {}
    for entity in Entity.objects.filter(entity_type="todo").order_by("id"):
        data = entity.entity_data
        name = data.get("home_assistant_name") if isinstance(data, dict) else None
        if isinstance(name, str) and name.strip():
            entries_by_list.setdefault(name.strip(), []).append(entity)

    for name, entries in entries_by_list.items():

        def preference(entity):
            settings = _stored_settings(entity.entity_data)
            has_sound = bool(settings.get("added_sound") or settings.get("reminder_sound"))
            return (not has_sound, not settings, entity.id)

        chosen = min(entries, key=preference)
        shared = {**DEFAULTS, **_stored_settings(chosen.entity_data)}
        TodoList.objects.create(home_assistant_name=name, friendly_name=chosen.friendly_name, **shared)

        for entity in entries:
            own = {**DEFAULTS, **_stored_settings(entity.entity_data)}
            if own != shared or entity.friendly_name != chosen.friendly_name:
                logging.warning(
                    "To-do list %s: entity %s had its own name or settings (%r, %s). It now uses those of entity %s (%r, %s).",
                    name, entity.id, entity.friendly_name, own, chosen.id, chosen.friendly_name, shared,
                )
            entity.friendly_name = chosen.friendly_name
            entity.entity_data = {key: value for key, value in entity.entity_data.items() if key not in DEFAULTS}
            entity.save(update_fields=["friendly_name", "entity_data"])


def copy_settings_to_entities(apps, schema_editor):
    Entity = apps.get_model("web", "Entity")
    TodoList = apps.get_model("web", "TodoList")

    lists = {row.home_assistant_name: row for row in TodoList.objects.all()}
    for entity in Entity.objects.filter(entity_type="todo"):
        data = entity.entity_data
        name = data.get("home_assistant_name") if isinstance(data, dict) else None
        row = lists.get(name.strip()) if isinstance(name, str) else None
        if row is not None:
            entity.entity_data = {**data, **{key: getattr(row, key) for key in DEFAULTS}}
            entity.save(update_fields=["entity_data"])


class Migration(migrations.Migration):
    dependencies = [
        ("web", "0082_alter_entity_entity_type"),
    ]

    operations = [
        migrations.CreateModel(
            name="TodoList",
            fields=[
                ("id", models.BigAutoField(auto_created=True, primary_key=True, serialize=False, verbose_name="ID")),
                ("home_assistant_name", models.CharField(max_length=255, unique=True)),
                ("friendly_name", models.CharField(default="", max_length=255)),
                ("added_sound", models.TextField(blank=True, default="")),
                ("reminder_sound", models.TextField(blank=True, default="")),
                ("reminder_interval_minutes", models.IntegerField(default=15)),
                ("pin_seconds", models.IntegerField(default=60)),
            ],
        ),
        migrations.RunPython(share_settings, copy_settings_to_entities),
    ]
