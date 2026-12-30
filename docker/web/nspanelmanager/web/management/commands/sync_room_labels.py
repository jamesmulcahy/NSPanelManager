import logging
import time

from django.core.management.base import BaseCommand
from django.db import close_old_connections

from web.home_assistant_api import HomeAssistantError
from web.room_label_sync import sync
from web.settings_helper import get_setting_with_default

INTERVAL_SECONDS = 180

logger = logging.getLogger(__name__)


class Command(BaseCommand):
    help = "Create the rooms' Home Assistant labels and sync the tiles of labelled scripts and scenes."

    def add_arguments(self, parser):
        parser.add_argument("--loop", action="store_true", help=f"Repeat every {INTERVAL_SECONDS} seconds.")

    def handle(self, *args, loop=False, **options):
        while True:
            self.sync_once()
            if not loop:
                return
            time.sleep(INTERVAL_SECONDS)

    def sync_once(self):
        close_old_connections()
        try:
            if get_setting_with_default("home_assistant_address") == "" or get_setting_with_default("home_assistant_token") == "":
                return  # Home Assistant isn't used
            sync()
        except HomeAssistantError as e:
            logger.warning("Room label sync skipped: %s", e)
        except Exception:
            logger.exception("Room label sync failed")
