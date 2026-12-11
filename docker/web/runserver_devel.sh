#!/bin/bash
# Dev stack start-up (see dev/README.md): the one-off steps, then supervisord as PID 1 running nginx,
# runserver and MQTTManager (supervisord-dev.conf).

export NSPM_SUPERVISOR_CONF="${NSPM_SUPERVISOR_CONF:-/usr/src/app/supervisord-dev.conf}"

if [ "$TZ" != "" ]; then
	echo "Setting /etc/timezone to $TZ"
	echo "$TZ" >/etc/timezone
fi
export TZ="$(cat /etc/timezone)"
echo "Will use timezone: $TZ"

echo "Creating backup of database"
cp /data/nspanelmanager_db.sqlite3 /data/nspanelmanager_db.sqlite3.backup_"$(date +%Y-%m-%d_%H:%M:%S)"
echo "Backup complete, checking and removing backup files if more than 5 exists"
ls -t /data/nspanelmanager_db.sqlite3.backup_* | sed -e '1,5d' | xargs -d '\n' rm

echo "Running migrations..."
cd nspanelmanager
/usr/local/bin/python manage.py migrate
cd ..

cp /etc/nginx/sites-templates/nspanelmanager_devel.template /etc/nginx/sites-enabled/nspanelmanager.conf

# MQTTManager has autostart=false because its binary may not exist yet. If it does, start it once
# supervisord is up. A build that finishes later starts it itself (nspm-entrypoint.sh).
(
	until supervisorctl -c "$NSPM_SUPERVISOR_CONF" pid >/dev/null 2>&1; do sleep 0.5; done
	if [ -x /MQTTManager/build/nspm_mqttmanager ]; then
		supervisorctl -c "$NSPM_SUPERVISOR_CONF" start mqttmanager
	fi
) &

echo "Starting supervisord"
exec supervisord -n -c "$NSPM_SUPERVISOR_CONF"
