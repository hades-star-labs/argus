# The service image: argus-pilot, the game's library with its name index, and the viewer. It carries the game's files,
# so it stays on the machine that built it and is never pushed. `make service-image` assembles the build context.
FROM argus/android-userland:local
# Readable whatever the modes in the build context: the pilot runs as Android's system user.
COPY --chmod=755 game/ /game/
COPY --chmod=755 argus-pilot /app/argus-pilot
COPY --chmod=755 viewer/ /viewer/
EXPOSE 7200 7300
ENTRYPOINT ["/entrypoint.sh", "/app/argus-pilot", "serve", "--library", "/game/libHs.App.Android.so", "--index", "/game/names.tsv", "--state", "/state", "--out", "/captures", "--viewer", "/viewer", "--plan", "/plan"]
