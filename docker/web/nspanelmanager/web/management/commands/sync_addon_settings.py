import os

from django.core.management.base import BaseCommand

from web.settings_helper import get_setting_with_default, set_setting_value


class Command(BaseCommand):
    help = "In the Home Assistant add-on, store the Supervisor token and address as the Home Assistant settings. Does nothing elsewhere."

    def handle(self, *args, **options):
        if os.environ.get("IS_HOME_ASSISTANT_ADDON") != "true" or "SUPERVISOR_TOKEN" not in os.environ:
            return

        token = os.environ["SUPERVISOR_TOKEN"]
        if get_setting_with_default("home_assistant_token") == "" and get_setting_with_default("home_assistant_address") == "":
            self.stdout.write("No home assistant address or token stored, setting according to addon environment.")
            set_setting_value("home_assistant_token", token)
            set_setting_value("home_assistant_address", "http://supervisor")
        elif get_setting_with_default("home_assistant_token") != token:
            self.stdout.write("Home Assistant token has changed. Will update database.")
            set_setting_value("home_assistant_token", token)
