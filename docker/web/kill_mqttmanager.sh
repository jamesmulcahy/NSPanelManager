#!/bin/bash
# Stop MQTTManager. supervisord restarts a killed MQTTManager, so ask it to stop instead.

exec supervisorctl -c "${NSPM_SUPERVISOR_CONF:-/usr/src/app/supervisord.conf}" stop mqttmanager
