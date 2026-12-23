# The computer-side checks on Linux (tools/check_all.sh linux). Nothing here builds the firmware.
FROM debian:trixie
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends g++ clang libclang-rt-dev patch python3 python3-venv ca-certificates \
    && rm -rf /var/lib/apt/lists/*
RUN python3 -m venv /opt/venv && /opt/venv/bin/pip install -q --no-cache-dir cryptography protobuf
