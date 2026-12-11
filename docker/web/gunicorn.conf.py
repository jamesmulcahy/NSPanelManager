# gunicorn settings for the web tier. supervisord runs it as `gunicorn -c /usr/src/app/gunicorn.conf.py`
# and nginx proxies to it over HTTP on 127.0.0.1:8001.

wsgi_app = "nspanelmanager.wsgi:application"
# MEDIA_ROOT and the firmware paths resolve against the working directory.
chdir = "/usr/src/app/nspanelmanager"
bind = "127.0.0.1:8001"

# Sync workers: one request at a time each, and the arbiter's timeout then covers every request. A
# threaded worker would heartbeat from its main thread and lose that backstop, and SQLite has a
# single writer anyway.
workers = 5
worker_class = "sync"
# Load Django once in the arbiter and fork, so the workers share its memory copy-on-write.
preload_app = True

# A worker that has not finished its request after 20 s is aborted. github_firmware.py keeps its
# own deadline (15 s) inside this.
timeout = 20
# How long workers get to finish after a stop signal. supervisord waits stopwaitsecs=5 for the arbiter.
graceful_timeout = 5

# Recycle workers now and then; the jitter keeps them from restarting together.
max_requests = 5000
max_requests_jitter = 500

# Match or exceed nginx's large_client_header_buffers (4 x 8k). The request line maxes out at 8190.
limit_request_line = 8190
limit_request_field_size = 16384

# Per-request lines go to the container log (the add-on's Log tab), as uWSGI's did.
accesslog = "-"
errorlog = "-"
