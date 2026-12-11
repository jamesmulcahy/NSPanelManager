import logging
import os
import signal
import subprocess

import psutil
from django.apps import AppConfig

from web.protobuf import protobuf_mqttmanager_pb2

# supervisord (PID 1 in the container) owns MQTTManager; see supervisord.conf and start.sh.
SUPERVISOR_CONF = os.environ.get("NSPM_SUPERVISOR_CONF", "/usr/src/app/supervisord.conf")
SUPERVISORCTL_TIMEOUT_SECONDS = 15


class MQTTManagerRestartError(Exception):
    """supervisorctl could not restart MQTTManager."""


"""
Restart the MQTT Manager process through supervisord. Synchronous: supervisord sends TERM, waits for
the old process to exit, then starts a new one and waits until it has stayed up. Raises
MQTTManagerRestartError if that fails.
"""


def restart_mqtt_manager_process():
    command = ["supervisorctl", "-c", SUPERVISOR_CONF, "restart", "mqttmanager"]
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=SUPERVISORCTL_TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired as e:
        raise MQTTManagerRestartError(f"supervisorctl did not restart MQTTManager within {SUPERVISORCTL_TIMEOUT_SECONDS} s") from e
    except OSError as e:
        raise MQTTManagerRestartError(f"Could not run supervisorctl: {e}") from e
    output = (result.stdout + result.stderr).strip()
    # supervisorctl reports a failed spawn in its output ("mqttmanager: ERROR (spawn error)").
    if result.returncode != 0 or "ERROR" in output:
        raise MQTTManagerRestartError(f"supervisorctl failed to restart MQTTManager (exit code {result.returncode}): {output}")
    logging.info(f"Restarted MQTTManager: {output}")


"""
Send command to MQTT Manager to reload config
"""


def send_mqttmanager_reload_command():
    for proc in psutil.process_iter():
        if proc.status() == psutil.STATUS_ZOMBIE:
            print("Found zombie MQTTManager process. Will not process it as it's already dead. Looking for another running MQTTManager process.")
        else:
            if "/MQTTManager/build/nspm_mqttmanager" == proc.cmdline()[0]:
                logging.info("Found running MQTTManager. Sending reload command via SIGUSR1 signal.")
                os.kill(proc.pid, signal.SIGUSR1)


class WebConfig(AppConfig):
    default_auto_field = "django.db.models.BigAutoField"
    name = "web"

    def ready(self):
        # Keep room_order current whatever starts Django (gunicorn, runserver, manage.py, tests).
        # MQTTManager is started and supervised by supervisord, not by Django.
        from . import signals

        signals.connect()
