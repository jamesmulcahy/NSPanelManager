"""MQTTManager is owned by supervisord; Django only asks it to restart MQTTManager (web/apps.py)."""

import os
import signal
import subprocess
from io import StringIO
from unittest import mock

from django.apps import apps
from django.core.management import call_command
from django.test import SimpleTestCase, TestCase

import web.apps
from web.apps import MQTTManagerRestartError
from web.settings_helper import get_setting_with_default, set_setting_value


class RestartMQTTManagerProcessTests(SimpleTestCase):
    # Not NSPMTestCase: its harness replaces restart_mqtt_manager_process, and this tests the real one.

    def run_restart(self, **kwargs):
        completed = subprocess.CompletedProcess([], kwargs.pop("returncode", 0), kwargs.pop("stdout", ""), kwargs.pop("stderr", ""))
        with mock.patch("web.apps.subprocess.run", return_value=completed) as run:
            web.apps.restart_mqtt_manager_process()
        return run

    def test_calls_supervisorctl_restart(self):
        run = self.run_restart(stdout="mqttmanager: stopped\nmqttmanager: started\n")

        args, kwargs = run.call_args
        self.assertEqual(args[0], ["supervisorctl", "-c", web.apps.SUPERVISOR_CONF, "restart", "mqttmanager"])
        self.assertEqual(kwargs["timeout"], web.apps.SUPERVISORCTL_TIMEOUT_SECONDS)

    def test_non_zero_exit_is_an_error(self):
        with self.assertRaisesMessage(MQTTManagerRestartError, "no such file"):
            self.run_restart(returncode=2, stderr="unix:///run/supervisor.sock no such file")

    def test_spawn_error_in_output_is_an_error(self):
        with self.assertRaises(MQTTManagerRestartError):
            self.run_restart(stdout="mqttmanager: stopped\nmqttmanager: ERROR (spawn error)\n")

    def test_timeout_is_an_error(self):
        with mock.patch("web.apps.subprocess.run", side_effect=subprocess.TimeoutExpired("supervisorctl", 15)):
            with self.assertRaisesMessage(MQTTManagerRestartError, "within"):
                web.apps.restart_mqtt_manager_process()

    def test_missing_supervisorctl_is_an_error(self):
        with mock.patch("web.apps.subprocess.run", side_effect=FileNotFoundError("supervisorctl")):
            with self.assertRaisesMessage(MQTTManagerRestartError, "Could not run supervisorctl"):
                web.apps.restart_mqtt_manager_process()


class ReadyTests(SimpleTestCase):
    def test_ready_spawns_nothing_and_installs_no_sigchld_handler(self):
        with (
            mock.patch("web.apps.subprocess.Popen", side_effect=AssertionError("ready() must not spawn processes")),
            mock.patch("web.apps.subprocess.run", side_effect=AssertionError("ready() must not run commands")),
            mock.patch("web.apps.os.kill", side_effect=AssertionError("ready() must not signal processes")),
            mock.patch("signal.signal") as signal_signal,
        ):
            apps.get_app_config("web").ready()

        for call in signal_signal.call_args_list:
            self.assertNotEqual(call.args[0], signal.SIGCHLD)
        self.assertFalse(hasattr(web.apps, "sigchld_handler"))
        self.assertFalse(hasattr(web.apps, "start_mqtt_manager"))


class SyncAddonSettingsTests(TestCase):
    ADDON_ENV = {"IS_HOME_ASSISTANT_ADDON": "true", "SUPERVISOR_TOKEN": "supervisor-token"}

    def sync(self, env):
        with mock.patch.dict("os.environ", env, clear=False):
            call_command("sync_addon_settings", stdout=StringIO())

    def test_empty_address_and_token_are_set_from_the_add_on_environment(self):
        set_setting_value("home_assistant_address", "")
        set_setting_value("home_assistant_token", "")

        self.sync(self.ADDON_ENV)

        self.assertEqual(get_setting_with_default("home_assistant_token"), "supervisor-token")
        self.assertEqual(get_setting_with_default("home_assistant_address"), "http://supervisor")

    def test_a_changed_token_is_updated_and_the_address_kept(self):
        set_setting_value("home_assistant_address", "http://supervisor")
        set_setting_value("home_assistant_token", "old-token")

        self.sync(self.ADDON_ENV)

        self.assertEqual(get_setting_with_default("home_assistant_token"), "supervisor-token")
        self.assertEqual(get_setting_with_default("home_assistant_address"), "http://supervisor")

    def test_a_user_configured_address_is_not_overwritten(self):
        set_setting_value("home_assistant_address", "http://ha.example:8123")
        set_setting_value("home_assistant_token", "user-token")

        self.sync(self.ADDON_ENV)

        self.assertEqual(get_setting_with_default("home_assistant_address"), "http://ha.example:8123")

    def test_outside_the_add_on_nothing_changes(self):
        set_setting_value("home_assistant_address", "")
        set_setting_value("home_assistant_token", "")

        with mock.patch.dict("os.environ", {"SUPERVISOR_TOKEN": "supervisor-token"}):
            os.environ.pop("IS_HOME_ASSISTANT_ADDON", None)
            call_command("sync_addon_settings", stdout=StringIO())

        self.assertEqual(get_setting_with_default("home_assistant_token"), "")
        self.assertEqual(get_setting_with_default("home_assistant_address"), "")
