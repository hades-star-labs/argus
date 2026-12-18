# Headless Chromium, Node and Python for the scan candidates' pictures (tools/candidates). No game files are copied in.
# Node comes from its own image: the driver needs its built-in WebSocket (Node 22 and later).
FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends chromium python3 tzdata fonts-dejavu-core \
 && apt-get clean
COPY --from=node:24-slim /usr/local/bin/node /usr/local/bin/node
