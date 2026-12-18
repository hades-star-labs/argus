# The service image: argus-service, the argus-pilot it runs, the game's library with its name index, and the viewer. It carries the game's files,
# so it stays on the machine that built it and is never pushed. `make service-image` assembles the build context.
FROM argus/android-userland:local
# Readable whatever the modes in the build context: the pilot runs as Android's system user.
COPY --chmod=755 game/ /game/
COPY --chmod=755 argus-service argus-pilot /app/
COPY --chmod=755 viewer/ /viewer/
# Viewer, control API, metrics.
EXPOSE 7200 7300 9470
ENTRYPOINT ["/entrypoint.sh", "/app/argus-service", "run", "-viewer", "/viewer", "--", "/app/argus-pilot", "serve", "--library", "/game/libHs.App.Android.so", "--index", "/game/names.tsv", "--state", "/state", "--out", "/captures", "--plan", "/plan", "--api", "7301"]
