# FruityFish: notes for contributors and agents

Game: GTA VI PPSA38500 v01.002.001. Game facts and their evidence: [NOTES.md](NOTES.md). Control protocol:
[PROTOCOL.md](PROTOCOL.md).

## How it works

- Plex transcodes each track to MP3; the PS5 decodes and resamples to 48 kHz stereo PCM. FruityFish writes that PCM into the decoded-audio
  ring of a station the game really streams (The Vault, unhidden on the wheel). The game does the rest: speakers,
  position, muffling, volume.
- Version 0.1.3 is an audio-only test: checked PCM writes and the two one-byte station-unhide writes. No wheel-label pointer replacement, synthetic label events, song-line hook, code cave or artwork writes.
- The FruitBasket phone app uses UDP 9112. Version 0.1.6 reads L2/R2 only after the native wheel confirms fresh focus on The Vault.
- The library index groups the configured Plex song selection. Group replies and phone play or queue commands use a library revision so a refresh cannot reuse a stale selection.
- Version 0.1.4 requires a unique native The Vault station and a nonzero explicit PCM binding. Never restore the former any-tuned fallback or treat an unset binding as authorization. This is a coexistence test, not a proven Leonida provider API or exclusivity agreement.
- The radio wheel shows the native name **The Vault**. Version 0.1.5 applies Plex covers only to the validated Vault texture during playback. It keeps the existing station guards, avoids reasserting art after a conflicting update, and leaves game-owned text allocations untouched.
- One instance (UDP 9118). Data in `/data/fruityfish` (moved from `/data/gta6-fm` at start) (`plex.txt`: `url`, `token`, music selection; `radio.log`).
- FruitBasket installs it as the `fruityfish_radio` payload (`start: game`): phoned starts it once per game session.

## Layout

- `src/plex/`: config, library discovery, authentication, metadata, streaming MP3 decoder/resampler. No game code.
- `src/radio/`: process/build guards, station unhide, passthrough feed, read-only wheel buttons, page-safe kernel wrappers. Worker shutdown joins via `pt_stop()`.
- `src/net/`: HTTP(S) on libSceHttp (from FruitBasket).
- `src/main.c`: player, queue, control protocol.
- `phone/`: the phone app and home screen widget (a FruitBasket app: `layout.py`, `app.c`). Slug `fruityfish`.
- `FruitBasket/`: submodule, the SDK the phone app builds against (`FRUITBASKET=<checkout>` to use another).
- `.github/workflows/build.yml`: CI; a `v*` tag publishes `fruityfish.elf`, `fruityfish-phone.elf`, `app.json`,
  `icon.bc7` as a release.

## Build

`make` (`fruityfish.elf`), `make release` (`release/fruityfish.elf`), `make -C phone` (the phone app). SDK: `PS5_PAYLOAD_SDK` or
`~/.local/opt/ps5-payload-sdk`. The name is set once: `NAME` / `APP_NAME` in the Makefile (default in
`src/config.h`).

## Rules

- No GTA6-FM code (mastersword64's code is unlicensed). Credit him; don't copy from it.
- Every game address goes in NOTES.md with its evidence from the binary.
- Never log the api_key.
