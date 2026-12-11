#!/bin/bash
# Started by supervisord. If the previous start was less than 10 s ago, MQTTManager is crash-looping:
# wait 2 s so that it doesn't spin and flood the broker with reconnects.
STATE_FILE=/dev/shm/mqttmanager.last_start

now=$(date +%s)
if [ -r "$STATE_FILE" ]; then
	last=$(cat "$STATE_FILE")
	if [[ "$last" =~ ^[0-9]+$ ]] && [ $((now - last)) -lt 10 ]; then
		echo "MQTTManager was started less than 10 s ago, waiting 2 s before starting it again"
		sleep 2
		now=$(date +%s)
	fi
fi
echo "$now" >"$STATE_FILE"

exec /MQTTManager/build/nspm_mqttmanager
