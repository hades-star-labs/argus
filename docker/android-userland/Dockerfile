# An Android userland for 64-bit ARM: builds and runs argus-pilot against the game's NativeAOT library, natively on an
# arm64 host. Build and run with --platform linux/arm64. The game's files are mounted at run time, never copied in.
FROM termux/termux-docker:aarch64@sha256:cd3f166fad38077285a087a61564a1f69de87afab90312ee81033050a731f69a
SHELL ["/system/bin/sh", "-c"]
# Termux's package manager refuses to run as root; uid 1000 is Android's "system" user, which the image's entrypoint
# switches to.
USER 1000:1000
# clang and bionic's sysroot build the pilot; OpenSSL is its cryptography; the game's runtime loads ICU by name.
RUN yes | pkg install -y clang make openssl libicu && clang --version | head -1
ENV LD_LIBRARY_PATH=/data/data/com.termux/files/usr/lib
