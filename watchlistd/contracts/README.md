# Watchlist data contracts

`marked_folders.json` is written by MyMedia and read by watchlistd so the daemon
can resolve local paths and gate LAN serving. Its schema and fixture pin the
shape of that small client-owned file.

`openapi.yaml` is the service contract for all daemon-owned watchlist state and
operations. MyMedia's generated client and watchlistd's generated strict server
are produced from that specification.

The startup contract revision hashes `openapi.yaml` and the remaining data
contract files. Both binaries are stamped with that digest and refuse to run
against an incompatible published build.
