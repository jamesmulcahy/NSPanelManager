#!/bin/bash
# Stop MQTTManager. supervisord restarts a killed MQTTManager, so ask it to stop instead.

if ! supervisorctl -c /usr/src/app/supervisord.conf stop mqttmanager; then
	# supervisord is not running (e.g. the dev stack): fall back to killing the process.
	pids=$(pgrep -f nspm_mqttmanager)
	[ -n "$pids" ] && kill -9 $pids
fi
