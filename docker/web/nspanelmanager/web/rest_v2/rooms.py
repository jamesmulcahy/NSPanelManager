import logging

from django.db import transaction
from django.shortcuts import get_object_or_404
from rest_framework import serializers, status
from rest_framework.response import Response
from rest_framework.views import APIView, exception_handler

from web import room_layout
from web.apps import send_mqttmanager_reload_command
from web.models import Entity, NSPanel, Room

from .schema import extend_schema

logger = logging.getLogger(__name__)

# The Strict* fields accept only the matching JSON type: DRF's own fields also take "5000" for an
# integer, "yes" or 1 for a boolean and 5 for a string, which would hide a client sending the wrong type.


class StrictIntegerField(serializers.IntegerField):
    def to_internal_value(self, data):
        if isinstance(data, bool) or not isinstance(data, int):
            self.fail("invalid")
        return super().to_internal_value(data)


class StrictCharField(serializers.CharField):
    def __init__(self, **kwargs):
        # Stored exactly as sent; TrimmedCharField below overrides this for the fields that want trimming.
        kwargs.setdefault("trim_whitespace", False)
        super().__init__(**kwargs)

    def to_internal_value(self, data):
        if not isinstance(data, str):
            self.fail("invalid")
        return super().to_internal_value(data)


class StrictChoiceField(serializers.ChoiceField):
    def to_internal_value(self, data):
        if not isinstance(data, str):
            self.fail("invalid_choice", input=data)
        return super().to_internal_value(data)


class TrimmedCharField(StrictCharField):
    """Leading and trailing whitespace is removed. Only-whitespace input is an error, not blank, so a
    stray space can't be stored in place of a real value. max_length applies to the trimmed value."""

    default_error_messages = {"whitespace": "Only whitespace was entered."}

    def to_internal_value(self, data):
        value = super().to_internal_value(data)
        trimmed = value.strip()
        if value and not trimmed:
            self.fail("whitespace")
        return trimmed


def _max_length(name):
    return Room._meta.get_field(name).max_length


_TRIMMED = "Leading and trailing whitespace is removed."


class RoomSerializer(serializers.ModelSerializer):
    """A room, for reading and (with partial=True) for PATCH."""

    # Declared rather than left to ModelSerializer so they use the strict field classes.
    friendly_name = TrimmedCharField(allow_blank=False, max_length=_max_length("friendly_name"), help_text=_TRIMMED)
    # Not required on create: the model's default picks the next free number.
    displayOrder = StrictIntegerField(min_value=1, max_value=65535, required=False)
    room_temp_provider = TrimmedCharField(allow_blank=True, max_length=_max_length("room_temp_provider"), required=False, help_text=_TRIMMED)
    room_temp_sensor = TrimmedCharField(allow_blank=True, max_length=_max_length("room_temp_sensor"), required=False, help_text=_TRIMMED)
    home_assistant_link = StrictChoiceField(choices=Room.HomeAssistantLink.choices, required=False, help_text="Whether the room is linked to a Home Assistant area. Anything but linked clears home_assistant_area_id.")
    home_assistant_area_id = TrimmedCharField(allow_blank=True, max_length=_max_length("home_assistant_area_id"), required=False, help_text=_TRIMMED + " Required (and unique across rooms) when linked.")

    class Meta:
        model = Room
        fields = ["id", "friendly_name", "displayOrder", "room_temp_provider", "room_temp_sensor", "home_assistant_link", "home_assistant_area_id"]
        read_only_fields = ["id"]

    def validate(self, attrs):
        instance = self.instance
        link = attrs.get("home_assistant_link", instance.home_assistant_link if instance else Room.HomeAssistantLink.UNSET)
        if link == Room.HomeAssistantLink.LINKED:
            area_id = attrs.get("home_assistant_area_id", instance.home_assistant_area_id if instance else "")
            if not area_id:
                raise serializers.ValidationError({"home_assistant_area_id": ["Required when the room is linked to a Home Assistant area."]})
            others = Room.objects.filter(home_assistant_link=Room.HomeAssistantLink.LINKED, home_assistant_area_id=area_id)
            if instance:
                others = others.exclude(pk=instance.pk)
            other = others.first()
            if other:
                raise serializers.ValidationError({"home_assistant_area_id": [f'Already linked to the room "{other.friendly_name}" (id {other.id}).']})
        else:
            attrs["home_assistant_area_id"] = ""
        return attrs

    def to_internal_value(self, data):
        # Unknown keys are an error rather than ignored: the UI is built with the server, so one it
        # doesn't know is a bug (or a typo) that a 200 would hide.
        if isinstance(data, dict):
            writable = {name for name, field in self.fields.items() if not field.read_only}
            errors = {key: ["This field is read-only."] if key in self.fields else ["Unknown field."] for key in data if key not in writable}
            if errors:
                raise serializers.ValidationError(errors)
        return super().to_internal_value(data)


def _build_errors_serializer():
    messages = {"__module__": __name__, "__doc__": "A 400 from POST/PATCH: error messages by field name. Maps onto react-hook-form's setError()."}
    for name in [*RoomSerializer().fields, "non_field_errors"]:
        messages[name] = serializers.ListField(child=serializers.CharField(), required=False)
    # Instead of the above, for a body that isn't valid JSON.
    messages["detail"] = serializers.CharField(required=False)
    return type("RoomErrorsSerializer", (serializers.Serializer,), messages)


RoomErrorsSerializer = _build_errors_serializer()


def create_entity_pages_for_room(room):
    from web.models import RoomEntitiesPage

    # Check if an existing scenes page exists, if it does not, create one
    existing_pages = RoomEntitiesPage.objects.filter(room=room, is_scenes_page=True)
    if not existing_pages.exists():
        page = RoomEntitiesPage()
        page.room = room
        page.display_order = 0
        page.page_type = 4
        page.is_scenes_page = True
        page.save()

    # Check if an existing entities page exists, if it doesn not, create one.
    existing_pages = RoomEntitiesPage.objects.filter(room=room, is_scenes_page=False)
    if not existing_pages.exists():
        page = RoomEntitiesPage()
        page.room = room
        page.display_order = 0
        page.page_type = 4
        page.is_scenes_page = False
        page.save()


class RoomDetailSerializer(serializers.Serializer):
    """DRF's error body for a request it rejects before validation, e.g. invalid JSON or a failed CSRF check."""

    detail = serializers.CharField()


def _error_message(data):
    """Flatten DRF's error body ({"detail": ...}, {"field": [...]}, or a list) into one string."""
    if isinstance(data, dict):
        parts = []
        for field, messages in data.items():
            if isinstance(messages, (list, tuple)):
                messages = " ".join(str(m) for m in messages)
            parts.append(str(messages) if field in ("detail", "non_field_errors") else f"{field}: {messages}")
        return "; ".join(parts)
    if isinstance(data, (list, tuple)):
        return " ".join(str(m) for m in data)
    return str(data)


def error_exception_handler(exc, context):
    response = exception_handler(exc, context)
    if response is not None:
        response.data = {"status": "error", "message": _error_message(response.data)}
    return response


class JsonErrorAPIView(APIView):
    """An APIView whose errors are {"status": "error", "message": ...} instead of {"detail": ...}."""

    def get_exception_handler(self):
        return error_exception_handler


class RoomOrderItemSerializer(serializers.Serializer):
    id = StrictIntegerField()
    displayOrder = StrictIntegerField(min_value=0, max_value=65535)


class RoomOrderSerializer(serializers.Serializer):
    # Wrapping in an object leaves room to add fields later,
    # but you could also use many=True directly on RoomOrderItemSerializer.
    rooms = RoomOrderItemSerializer(many=True, allow_empty=False)

    def validate_rooms(self, items):
        ids = [item["id"] for item in items]
        if len(ids) != len(set(ids)):
            raise serializers.ValidationError("Duplicate room ids in request.")

        existing = set(Room.objects.filter(id__in=ids).values_list("id", flat=True))
        missing = set(ids) - existing
        if missing:
            raise serializers.ValidationError(f"Unknown room ids: {sorted(missing)}")
        return items


class RoomListView(JsonErrorAPIView):
    http_method_names = ["get", "post", "head", "patch"]

    @extend_schema(responses=RoomSerializer(many=True))
    def get(self, request):
        rooms = Room.objects.order_by("displayOrder", "id")
        return Response(RoomSerializer(rooms, many=True).data)

    @extend_schema(
        request=RoomSerializer,
        responses={201: RoomSerializer, 400: RoomErrorsSerializer, 403: RoomDetailSerializer, 415: RoomDetailSerializer},
    )
    def post(self, request):
        serializer = RoomSerializer(data=request.data)
        serializer.is_valid(raise_exception=True)

        room = serializer.save()
        logger.info("Room created: %s", room)

        with transaction.atomic():
            create_entity_pages_for_room(room)

        send_mqttmanager_reload_command()
        return Response(RoomSerializer(room).data, status=status.HTTP_201_CREATED)

    @extend_schema(request=RoomOrderSerializer, responses={200: RoomSerializer(many=True), 400: RoomErrorsSerializer, 403: RoomDetailSerializer, 415: RoomDetailSerializer}, operation_id="reorder_rooms")
    def patch(self, request):
        serializer = RoomOrderSerializer(data=request.data)
        serializer.is_valid(raise_exception=True)

        new_orders = {item["id"]: item["displayOrder"] for item in serializer.validated_data["rooms"]}

        with transaction.atomic():
            rooms = list(Room.objects.select_for_update().filter(id__in=new_orders))
            for room in rooms:
                room.displayOrder = new_orders[room.id]
            Room.objects.bulk_update(rooms, ["displayOrder"])

        logger.info("Room display order updated for ids: %s", sorted(new_orders))
        send_mqttmanager_reload_command()

        rooms = Room.objects.order_by("displayOrder", "id")
        return Response(RoomSerializer(rooms, many=True).data)


class RoomDetailView(JsonErrorAPIView):
    http_method_names = ["get", "patch", "delete", "head"]

    @extend_schema(responses={200: RoomSerializer, 404: RoomDetailSerializer})
    def get(self, request, pk):
        return Response(RoomSerializer(get_object_or_404(Room, pk=pk)).data)

    @extend_schema(
        request=RoomSerializer,
        responses={200: RoomSerializer, 400: RoomErrorsSerializer, 403: RoomDetailSerializer, 404: RoomDetailSerializer, 415: RoomDetailSerializer},
    )
    def patch(self, request, pk):
        with transaction.atomic():
            room = get_object_or_404(Room.objects.select_for_update(), pk=pk)
            serializer = RoomSerializer(room, data=request.data, partial=True)
            serializer.is_valid(raise_exception=True)

            # Write only what differs, so a client sending back the values it was given changes nothing.
            changed = [name for name, value in serializer.validated_data.items() if getattr(room, name) != value]
            if changed:
                serializer.save()
        if changed:
            logger.info("Room %s changed: %s", room.id, ", ".join(changed))
            send_mqttmanager_reload_command()
        return Response(RoomSerializer(room).data)

    @extend_schema(responses={204: None, 404: RoomDetailSerializer})
    def delete(self, request, pk):
        room = get_object_or_404(Room, pk=pk)
        try:
            # Panels are not deleted with their room; move them to another room.
            new_room = Room.objects.exclude(id=room.id).first()
            if new_room:
                NSPanel.objects.filter(room=room).update(room=new_room)
            elif Room.objects.count() <= 1:
                # Panels must belong to a room, so the last room can not be deleted.
                return Response(status=status.HTTP_400_BAD_REQUEST, data={"status": "error", "message": "The last room cannot be deleted."})

            logger.info("Room deleted: %s", room)
            room.delete()
            send_mqttmanager_reload_command()
            return Response(status=status.HTTP_204_NO_CONTENT)
        except Exception as ex:
            logging.exception(ex)
            return Response(status=status.HTTP_400_BAD_REQUEST, data={"status": "error", "message": ex})


###################################
### Layout: order, density, groups ###
###################################

_GROUP_NAME_MAX = min(_max_length("light_group_a_name"), _max_length("light_group_b_name"))


class LayoutItemSerializer(serializers.Serializer):
    kind = serializers.ChoiceField(choices=[room_layout.KIND_ENTITY, room_layout.KIND_SCENE])
    id = serializers.IntegerField()
    domain = serializers.CharField(help_text='The entity type, or "scene".')
    name = serializers.CharField()
    light_group = serializers.CharField(required=False, help_text='Lights only: the light group, "a", "b" or "" for none.')


class LayoutChipSerializer(serializers.Serializer):
    kind = serializers.ChoiceField(choices=[room_layout.KIND_ENTITY, room_layout.KIND_SCENE])
    id = serializers.IntegerField()


class LayoutGroupNamesSerializer(serializers.Serializer):
    a = serializers.CharField()
    b = serializers.CharField()


class RoomLayoutSerializer(serializers.Serializer):
    """A room's layout. order is the order of the tiles on the panel, which pages them density at a time."""

    density = serializers.ChoiceField(choices=room_layout.DENSITIES, help_text="Tiles per page.")
    custom = serializers.BooleanField(help_text="False: the order is computed (lights, media players, covers, climate, switches, buttons, scenes; then by name). True: as set by the user.")
    group_names = LayoutGroupNamesSerializer()
    order = LayoutItemSerializer(many=True)
    overview_chips = LayoutChipSerializer(many=True, help_text="The scenes shown as chips on the panel's overview: the first scenes in order.")


class LayoutOrderKeySerializer(serializers.Serializer):
    kind = serializers.ChoiceField(choices=[room_layout.KIND_ENTITY, room_layout.KIND_SCENE])
    id = StrictIntegerField()

    def to_internal_value(self, data):
        if isinstance(data, dict):
            _reject_unknown_keys(self, data)
        return super().to_internal_value(data)


class LayoutGroupNamesUpdateSerializer(serializers.Serializer):
    a = TrimmedCharField(allow_blank=False, max_length=_GROUP_NAME_MAX, required=False, help_text=_TRIMMED)
    b = TrimmedCharField(allow_blank=False, max_length=_GROUP_NAME_MAX, required=False, help_text=_TRIMMED)

    def to_internal_value(self, data):
        if isinstance(data, dict):
            _reject_unknown_keys(self, data)
        return super().to_internal_value(data)


def _reject_unknown_keys(serializer, data):
    unknown = {key: ["Unknown field."] for key in data if key not in serializer.fields}
    if unknown:
        raise serializers.ValidationError(unknown)


class RoomLayoutUpdateSerializer(serializers.Serializer):
    density = StrictIntegerField(required=False, help_text="Tiles per page: 4, 6 or 8.")
    order = LayoutOrderKeySerializer(many=True, required=False, help_text="Every tile of the room, each once. Sets custom to true.")
    group_names = LayoutGroupNamesUpdateSerializer(required=False)

    def validate_density(self, value):
        if value not in room_layout.DENSITIES:
            raise serializers.ValidationError(f"density must be one of {', '.join(str(d) for d in room_layout.DENSITIES)}.")
        return value

    def to_internal_value(self, data):
        if isinstance(data, dict):
            _reject_unknown_keys(self, data)
        return super().to_internal_value(data)


class RoomLayoutErrorsSerializer(serializers.Serializer):
    """A 400 from PUT: error messages by field name."""

    density = serializers.ListField(child=serializers.CharField(), required=False)
    order = serializers.ListField(child=serializers.CharField(), required=False, help_text='For example "Missing: entity 12." and "Not in this room: scene 9."')
    group_names = serializers.DictField(child=serializers.ListField(child=serializers.CharField()), required=False)
    non_field_errors = serializers.ListField(child=serializers.CharField(), required=False)
    detail = serializers.CharField(required=False)


def _light_groups(room):
    """{entity id: "a" | "b" | ""} for the room's lights. A light saved before groups existed follows is_ceiling_light."""
    groups = {}
    for entity_id, entity_data in Entity.objects.filter(room=room, entity_type=Entity.EntityType.LIGHT).values_list("id", "entity_data"):
        group = entity_data.get("light_group")
        groups[entity_id] = group if group in ("a", "b", "") else ("a" if entity_data.get("is_ceiling_light") else "b")
    return groups


def _layout_response(room):
    order = room_layout.current_order(room)
    light_groups = _light_groups(room)
    return {
        "density": room.tile_density,
        "custom": room.custom_order,
        "group_names": {"a": room.light_group_a_name, "b": room.light_group_b_name},
        "order": [
            {"kind": item.kind, "id": item.id, "domain": item.domain, "name": item.name, **({"light_group": light_groups[item.id]} if item.kind == room_layout.KIND_ENTITY and item.id in light_groups else {})}
            for item in order
        ],
        "overview_chips": [{"kind": item.kind, "id": item.id} for item in room_layout.overview_chips(order)],
    }


def _split_problems(message):
    """set_custom_order raises one ValueError with its messages joined by spaces; every message ends in a full stop."""
    return [problem if problem.endswith(".") else problem + "." for problem in message.split(". ")]


class RoomLayoutView(APIView):
    """DRF's own error shape ({"field": [messages]}, {"detail": ...}), as the layout editor maps it onto its fields."""

    http_method_names = ["get", "put", "head"]

    @extend_schema(responses={200: RoomLayoutSerializer, 404: RoomDetailSerializer}, operation_id="get_room_layout")
    def get(self, request, pk):
        return Response(_layout_response(get_object_or_404(Room, pk=pk)))

    @extend_schema(
        request=RoomLayoutUpdateSerializer,
        responses={200: RoomLayoutSerializer, 400: RoomLayoutErrorsSerializer, 403: RoomDetailSerializer, 404: RoomDetailSerializer, 415: RoomDetailSerializer},
        operation_id="update_room_layout",
    )
    def put(self, request, pk):
        serializer = RoomLayoutUpdateSerializer(data=request.data)
        serializer.is_valid(raise_exception=True)
        data = serializer.validated_data

        # One transaction, so a 400 on order leaves density and group names as they were.
        with transaction.atomic():
            room = get_object_or_404(Room.objects.select_for_update(), pk=pk)
            if "order" in data:
                try:
                    room_layout.set_custom_order(room, [(item["kind"], item["id"]) for item in data["order"]])
                except ValueError as e:
                    raise serializers.ValidationError({"order": _split_problems(str(e))}) from e
            fields = {}
            if "density" in data:
                fields["tile_density"] = data["density"]
            for key, value in data.get("group_names", {}).items():
                fields[f"light_group_{key}_name"] = value
            if fields:
                Room.objects.filter(pk=room.pk).update(**fields)
            room.refresh_from_db()

        logger.info("Room %s layout changed: %s", room.id, ", ".join(data))
        send_mqttmanager_reload_command()
        return Response(_layout_response(room))


class RoomLayoutResetView(APIView):
    http_method_names = ["post", "head"]

    @extend_schema(request=None, responses={200: RoomLayoutSerializer, 403: RoomDetailSerializer, 404: RoomDetailSerializer}, operation_id="reset_room_layout")
    def post(self, request, pk):
        with transaction.atomic():
            room = get_object_or_404(Room.objects.select_for_update(), pk=pk)
            room_layout.reset(room)
            room.refresh_from_db()
        logger.info("Room %s layout reset to the automatic order", room.id)
        send_mqttmanager_reload_command()
        return Response(_layout_response(room))
