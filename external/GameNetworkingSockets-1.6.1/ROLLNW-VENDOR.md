# GameNetworkingSockets

- Upstream: https://github.com/ValveSoftware/GameNetworkingSockets
- Release: `v1.6.1`
- Archive: https://github.com/ValveSoftware/GameNetworkingSockets/archive/refs/tags/v1.6.1.tar.gz
- Archive SHA-256: `4091ddcb5285134d5d0e97385ae4792b828e5b103c8ae2c79652dc7d177366d9`
- License: BSD-3-Clause; see `LICENSE` and notices in bundled source files.

The release archive is preserved unchanged, including upstream tests and
documentation. This note is the only added file. The upstream `GNS_VERSION`
framework stamp still says `1.6.0`; the archive/tag above identifies this snapshot.
Upstream optional submodules are not populated, as in the release archive.

rollnw builds this source through `cmake/GameNetworkingSockets.cmake`, in a
separate CMake build to keep system protobuf/Abseil separate from rollnw's
vendored Abseil. OpenSSL, protobuf and `protoc` remain system prerequisites.
ICE, SteamWebRTC, examples, tools and upstream tests are disabled. Configuring
rollnw does not download GNS or initialize its optional submodules.

To update, replace the directory with the verified upstream release archive,
retain this note with the new version/hash, update the CMake source/build paths,
and run a clean GNS build plus the server protocol and process integration tests.
