"""
Signals that keep Entity.room_order and Scene.room_order current (web/room_layout.py) and light_group
and is_ceiling_light in agreement (web/entity_data.py). Connected in WebConfig.ready().

recompute writes with QuerySet.update(), so it doesn't come back through here. Code that creates or
changes rows with bulk_create() or update() sends no signals and has to call room_layout.recompute itself.
"""

from django.db.models.signals import post_delete, post_save, pre_save

from . import room_layout
from .entity_data import sync_light_group
from .models import Entity, Room, Scene


def _recompute(room_id):
    room = Room.objects.filter(pk=room_id).first() if room_id is not None else None
    if room is not None:  # A scene without a room is global; a deleted room has nothing to order
        room_layout.recompute(room)


def _remember_room_change(sender, instance, raw=False, **kwargs):
    """A row that moves to another room is placed afresh there, and the room it left is recomputed after the save."""
    instance._room_left = None
    if raw or instance.pk is None:
        return
    previous_room_id = sender.objects.filter(pk=instance.pk).values_list("room_id", flat=True).first()
    if previous_room_id is not None and previous_room_id != instance.room_id:
        instance.room_order = None
        instance._room_left = previous_room_id


def _sync_light_group(sender, instance, raw=False, **kwargs):
    if raw or instance.entity_type != Entity.EntityType.LIGHT or not isinstance(instance.entity_data, dict):
        return
    previous = sender.objects.filter(pk=instance.pk).values_list("entity_data", flat=True).first() if instance.pk is not None else None
    sync_light_group(instance.entity_data, previous if isinstance(previous, dict) else None)


def _row_saved(sender, instance, raw=False, **kwargs):
    if raw:
        return
    _recompute(instance.room_id)
    left = getattr(instance, "_room_left", None)
    if left is not None:
        _recompute(left)
        instance._room_left = None
    # recompute used update(), so bring the instance in line: a later save() of it must not write a stale position back.
    instance.room_order = sender.objects.filter(pk=instance.pk).values_list("room_order", flat=True).first()


def _row_deleted(sender, instance, **kwargs):
    _recompute(instance.room_id)


def _room_saved(sender, instance, created=False, raw=False, **kwargs):
    if not created and not raw:  # custom_order may have changed
        room_layout.recompute(instance)


def connect():
    for model in (Entity, Scene):
        pre_save.connect(_remember_room_change, sender=model, dispatch_uid=f"room_layout_pre_save_{model.__name__}")
        post_save.connect(_row_saved, sender=model, dispatch_uid=f"room_layout_post_save_{model.__name__}")
        post_delete.connect(_row_deleted, sender=model, dispatch_uid=f"room_layout_post_delete_{model.__name__}")
    pre_save.connect(_sync_light_group, sender=Entity, dispatch_uid="light_group_pre_save")
    post_save.connect(_room_saved, sender=Room, dispatch_uid="room_layout_post_save_Room")
