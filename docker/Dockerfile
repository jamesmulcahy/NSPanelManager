# Builds the React components into dist/ and templates/scripts.html, which are not committed.
# Only the package files are copied before npm ci, so editing the source reuses the dependency layer.
# Node 22 matches the CI workflows (Vite 8 needs ^22.12). The output is the same for any build
# platform, so this stage runs on the build host even for cross-platform images.
FROM --platform=$BUILDPLATFORM node:22-alpine AS react-builder
# rtttl.test.ts imports ../../../tests/rtttl_vectors.json and firmwareGithubModal.test.ts imports
# ../../../static/firmware_github.js, and tsc -b type-checks both, so the build needs those files at the
# same relative places: /ui/tests and /ui/static next to /ui/react-components.
WORKDIR /ui/react-components
COPY web/nspanelmanager/web/tests/rtttl_vectors.json /ui/tests/rtttl_vectors.json
COPY web/nspanelmanager/web/static/firmware_github.js /ui/static/firmware_github.js
COPY web/nspanelmanager/web/react-components/package.json web/nspanelmanager/web/react-components/package-lock.json ./
RUN --mount=type=cache,target=/root/.npm npm ci --no-audit --no-fund
COPY web/nspanelmanager/web/react-components/ ./
RUN npm run build

# Builds MQTTManager for the release image. The devel target does not use this stage, so
# docker build --target devel skips it.
FROM --platform=$BUILDPLATFORM python:3.12.16-trixie AS build
ARG TARGETPLATFORM
ARG BUILDPLATFORM
WORKDIR /MQTTManager
SHELL ["/bin/bash", "-c"]

# Update container
RUN apt-get update && apt-get -y upgrade

RUN echo "Running on $BUILDPLATFORM, building for $TARGETPLATFORM"
COPY build_scripts/ /build_scripts/
RUN bash /build_scripts/install_build_tools.sh no
COPY MQTTManager/ /MQTTManager/
# The Conan package cache (core.cache:storage_path in install_build_tools.sh) is a BuildKit cache
# mount, so rebuilds reuse the dependencies instead of compiling them from source again, and CI can
# save it between runs. Only /MQTTManager/build is copied out of this stage.
RUN --mount=type=cache,id=nspm-conan,target=/MQTTManager/conan_cache,sharing=locked \
    /bin/bash /MQTTManager/compile_mqttmanager.sh --target-platform "$TARGETPLATFORM" --strip

# Wheels for every Python requirement, built in the full image because it has the compilers: uWSGI
# is source-only on PyPI, and on the 32-bit platforms so are some others. The slim release image
# installs from these, so it needs no compiler. uWSGI links every optional library it finds; XML
# and JSON config files are not used here and their libraries are not in the slim image, so leave
# them out. The libraries it does link (PCRE, OpenSSL, libcap, libuuid, zlib) are installed by name
# in runtime-base.
FROM python:3.12.16-trixie AS wheels
COPY web/requirements.txt /tmp/requirements.txt
RUN UWSGI_PROFILE_OVERRIDE="xml=false;json=false" pip wheel --no-cache-dir --wheel-dir /wheels -r /tmp/requirements.txt

# The release image's base. It contains no source, so editing the source does not invalidate it.
FROM python:3.12.16-slim-trixie AS runtime-base
WORKDIR /usr/src/app
SHELL ["/bin/bash", "-c"]

# start.sh and MQTTManager read the timezone from /etc/timezone when TZ is not set. Since trixie,
# tzdata only updates that file and no longer creates it, so start it at the image's own timezone.
RUN [ -e /etc/timezone ] || echo "Etc/UTC" > /etc/timezone

# procps is for pgrep in the debug scripts. The libraries are the ones the wheels can link (uWSGI's).
RUN apt-get update && apt-get -y upgrade \
    && apt-get install -y --no-install-recommends nginx procps libcap2 libpcre2-8-0 libssl3t64 libuuid1 zlib1g \
    && rm -rf /var/lib/apt/lists/*
COPY web/requirements.txt /tmp/requirements.txt
RUN --mount=type=bind,from=wheels,source=/wheels,target=/wheels \
    pip install --no-cache-dir --no-index --find-links=/wheels -r /tmp/requirements.txt
# Fail the build here, not at startup, if a wheel links a library the slim image lacks.
RUN missing=$(find /usr/local/bin/uwsgi /usr/local/lib/python3.12/site-packages -name uwsgi -o -name '*.so' | xargs -r ldd 2>/dev/null | grep 'not found' | sort -u); \
    if [ -n "$missing" ]; then echo "Missing shared libraries:"; echo "$missing"; exit 1; fi

EXPOSE 8000

# Development image, built with --target devel (see docker-build_and_run_dev.sh). It has the
# tools to build MQTTManager but no source: web/, MQTTManager/, HMI_files/ and the nginx
# files are mounted in at runtime. It starts from the full image, not runtime-base: building
# the Conan dependencies needs its compilers, autotools and perl.
FROM wheels AS devel
WORKDIR /usr/src/app
SHELL ["/bin/bash", "-c"]
RUN [ -e /etc/timezone ] || echo "Etc/UTC" > /etc/timezone
RUN apt-get update && apt-get -y upgrade && apt-get install -y nginx
RUN pip install --no-cache-dir --no-index --find-links=/wheels -r /tmp/requirements.txt
EXPOSE 8000
# Install software needed to build the manager. This also runs npm install for the react
# components, which only needs their package files.
COPY build_scripts/ /build_scripts/
COPY web/nspanelmanager/web/react-components/package.json web/nspanelmanager/web/react-components/package-lock.json /usr/src/app/nspanelmanager/web/react-components/
RUN bash /build_scripts/install_build_tools.sh yes
# Django and kill_mqttmanager.sh reach supervisord (supervisord-dev.conf, started by runserver_devel.sh) through this.
ENV NSPM_SUPERVISOR_CONF=/usr/src/app/supervisord-dev.conf
CMD ["/bin/bash", "./runserver_devel.sh"]

# Release image. This must stay the last stage: it is what a plain docker build, and the
# Home Assistant builder in release.yml, build.
FROM runtime-base AS release
COPY web/ /usr/src/app/
COPY --from=react-builder /ui/react-components/dist/ /usr/src/app/nspanelmanager/web/react-components/dist/
COPY --from=react-builder /ui/react-components/templates/ /usr/src/app/nspanelmanager/web/react-components/templates/
COPY nginx/sites-enabled/ /etc/nginx/sites-enabled/
COPY nginx/sites-templates/ /etc/nginx/sites-templates/
COPY "HMI_files/terminal/" /usr/src/app/nspanelmanager/HMI_files/terminal/
# Only the binary: the rest of build/ is object files and a precompiled header (about 1.3 GB),
# which .dockerignore cannot keep out of a copy between stages. A Release build links its
# libraries statically, so there are no .so files to copy.
COPY --from=build /MQTTManager/build/nspm_mqttmanager /MQTTManager/build/nspm_mqttmanager
CMD ["/bin/bash", "./start.sh"]
