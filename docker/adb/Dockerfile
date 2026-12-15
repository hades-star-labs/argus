# adb, for fetching the installed game from a phone over Wireless debugging (pipeline/pull.sh). The pairing key is kept
# in a mounted folder.
FROM ubuntu:24.04
RUN apt-get update && apt-get install -y --no-install-recommends adb && rm -rf /var/lib/apt/lists/*
