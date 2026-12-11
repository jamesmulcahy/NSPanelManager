#!/bin/bash
# Container entrypoint: the one-off start-up steps, then supervisord as PID 1. supervisord runs nginx,
# the web server and MQTTManager (see supervisord.conf).

if [ "$TZ" != "" ]; then
	echo "Setting /etc/timezone to $TZ"
	echo "$TZ" >/etc/timezone
fi
# Exported before supervisord starts so that every program, MQTTManager included, inherits it.
export TZ="$(cat /etc/timezone)"
echo "Will use timezone: $TZ"

echo "Creating backup of database"
cp /data/nspanelmanager_db.sqlite3 /data/nspanelmanager_db.sqlite3.backup_"$(date +%Y-%m-%d_%H:%M:%S)"
echo "Backup complete, checking and removing backup files if more than 5 exists"
ls -t /data/nspanelmanager_db.sqlite3.backup_* | sed -e '1,5d' | xargs -d '\n' rm

echo "Running migrations..."
cd nspanelmanager
/usr/local/bin/python manage.py migrate
/usr/local/bin/python manage.py sync_addon_settings || echo "Warning: failed to sync the Home Assistant add-on settings."
cd ..

cp /etc/nginx/sites-templates/nspanelmanager_prod.template /etc/nginx/sites-enabled/nspanelmanager.conf

echo "Starting supervisord"
exec supervisord -n -c /usr/src/app/supervisord.conf
