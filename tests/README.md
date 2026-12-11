# Host verification

0.1.3 adds production-source tests for the remaining station setup writes and radio worker shutdown:

```sh
clang -std=c11 -O2 -Wall -Wextra -Werror -Itests/stubs tests/game_station_test.c -pthread -o tests/build/game_station_test
tests/build/game_station_test
clang -std=c11 -O2 -Wall -Wextra -Werror -Itests/stubs tests/passthru_bounds_test.c -pthread -o tests/build/passthru_bounds_test
tests/build/passthru_bounds_test
```

The station test permits only the two intended one-byte writes and exercises invalid/read-raced lists and read-only wheel polling. The worker test checks bounds, stale identities, partial failures and stopping during a wrapped write: `pt_stop()` waits for the in-flight copy and prevents the second half. These tests do not prove live game-allocation lifetime or a crash-free console session.

These tests compile the production C modules and replace only the PS5 HTTP transport (or Sce HTTP
library calls). They require a host C compiler; the audio tests also require FFmpeg with libmp3lame.
Run from the repository root. Generated fixtures and executables stay in `tests/build/`.

```sh
mkdir -p tests/build
clang -std=c11 -Wall -Wextra -Werror tests/plex_backend_test.c src/plex/plex.c -o tests/build/plex_backend_test
tests/build/plex_backend_test
clang -std=c11 -Wall -Wextra -Werror tests/net_headers_test.c src/net/net.c -pthread -o tests/build/net_headers_test
tests/build/net_headers_test
clang -std=c11 -Wall -Wextra -Werror tests/kwrap_copy_test.c src/radio/kwrap.c -pthread -o tests/build/kwrap_copy_test
tests/build/kwrap_copy_test
python3 tests/run_pcm_tests.py --cc clang --ffmpeg ffmpeg
```

On Windows use `clang.exe` from a portable LLVM distribution and name the backend executable
`plex_backend_test.exe`. Pass the full compiler and FFmpeg paths to the audio test runner if they
are not on PATH.

The backend tests cover metadata and Unicode, paginated music sections/playlists, order and duplicates,
limits, malformed or failed responses, credential containment, long tokens and rollback after a
failed configuration refresh. Audio tests use generated tones and the actual streaming decoder,
including nonseekable short reads, startup before full download, resampling, mono upmix, final samples
and network failures. The transport tests verify that long tokens reach the HTTP library intact and that
oversized or rejected headers abort and clean up before sending a request.
The kernel-copy mocks verify both page boundaries, exact transfer tails and canaries,
range overflow, fail-fast error propagation, recursive SDK calls and serialization.
See `docs/SDK_COPY_SAFETY.md` for the verified SDK fallback defect this addresses.

These tests do not emulate the PS5 networking library or game. Actual PMS responses, console playback,
artwork and FruitBasket lifecycle still need verification on a PS5 with the supported game version.

`plex_live_probe.c` is an optional host diagnostic linking the production request builder and decoder.
Its `request` mode emits a URL and private authentication headers; capture that output internally and
never log or share it. Its `decode` mode consumes MP3 from stdin and prints only format/sample statistics.
Version 0.1.1-plex was verified against an actual Plex server using this helper: the raw profile header
returned MP3 and the production decoder emitted nonzero stereo PCM. The earlier percent-encoded HTTP
header returned HTTP 400. Query parameters still require URL encoding; the header value must be raw.
