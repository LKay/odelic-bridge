# Builder image: ESP-IDF plus esp-matter. It takes long to build and changes rarely; CI rebuilds it only
# when this file changes.
#   docker build -f docker/Dockerfile.builder -t odelic-builder .

FROM espressif/idf:v6.0.2
# The esp-matter commit the firmware is written against; keep in step with README.md.
ARG ESP_MATTER_COMMIT=da68a3c654132ddd7f394594d9e71bc18abe5094
ENV ESP_MATTER_PATH=/opt/esp-matter
RUN apt-get update \
    && apt-get install -y --no-install-recommends build-essential ninja-build autoconf automake libtool \
       python3-venv python3-dev python-is-python3 git unzip pkg-config libssl-dev libffi-dev libglib2.0-dev \
       libdbus-1-dev libavahi-client-dev libgirepository1.0-dev libcairo2-dev libreadline-dev \
    && rm -rf /var/lib/apt/lists/*
RUN git config --global --add safe.directory '*' \
    && git init -q "$ESP_MATTER_PATH" \
    && cd "$ESP_MATTER_PATH" \
    && git fetch -q --depth 1 https://github.com/espressif/esp-matter.git "$ESP_MATTER_COMMIT" \
    && git checkout -q FETCH_HEAD \
    && git submodule update --init --depth 1 \
    && (cd connectedhomeip/connectedhomeip && ./scripts/checkout_submodules.py --platform esp32 linux --shallow)
RUN ["/bin/bash", "-c", ". $IDF_PATH/export.sh && cd $ESP_MATTER_PATH && ./install.sh --no-host-tool"]
