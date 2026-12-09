# Control protocol

The interface the FruityFish phone app (`phone/app.c`, slug `fruityfish`) uses. FruityFish keeps it byte for byte
compatible with the GTA6-FM-jellyfin radio it replaces.

## Transport

- **Control:** UDP, bound to `0.0.0.0:9112`. If 9112 is taken, `9122` is used instead (the phone app does not know
  about the fallback). the phone app sends to `127.0.0.1:9112`.
- One command per datagram, ASCII, no terminator needed (trailing `\r` / `\n` are stripped). Max 127 bytes.
- Commands are matched by **prefix** (`next`, `nextxyz` and `next 3` are all `next`).
- Queries are answered with one datagram to the sender's address and port. Other commands get no reply.
- **File fallback:** `/data/fruityfish/cmd.txt`, checked every 0.5 s. Its first line is run as one command, then the
  file is deleted. Queries in it get no reply.
- **Single instance:** UDP `127.0.0.1:9118`. A copy that can't bind it posts a notification and exits.

## Queries (reply sent)

| Command | Reply |
|---|---|
| `np` | `<elapsed s> <length s> <playing\|paused> <cur>/<n> vol <v> sh <0\|1> q <queued> <artist - title>` |
| `status` | `<playing\|paused> <cur>/<n> vol <v> mode <car\|always> <artist - title>` |
| `upnext <off> <n>` | `<total>` then, per entry, `\n<q\|o><index>\t<artist - title>` |
| `lib <off> <n>` | `<total>` then, per track, `\no<index>\t<artist - title>` |
| `diag` | free-form multi-line text for people (not parsed by the phone app) |

- `np`: elapsed and length are `-1` when the length is unknown. `cur` is 1-based (0 with an empty library).
  The phone app parses it with `"%d %d %15s %d/%d vol %d sh %d q %d %n"` and takes the rest as the title. It falls back to
  `status` if `np` fails.
- `upnext`: the queue first (`q<j>`, j = queue position, for `playq`), then the play order after the current
  track (`o<i>`, i = track index, for `play`). `total` = queue length + (n - 1).
- `lib`: every track in library order (`o<i>`).
- `n` is capped at 12. Each title is cut to 63 bytes (possibly mid UTF-8 sequence, as before). A reply is at
  most 1,399 bytes.
- Tabs and newlines in titles are replaced by spaces. The title is `Artist - Title`, or just `Name` when the
  item has no artist. The phone app splits on the first ` - `.

## Commands (no reply)

| Command | Effect |
|---|---|
| `next` / `prev` | skip. `prev` steps back in the play order (from a queued track: back to the order's track) |
| `play <i>` | play track i now; the order continues from it |
| `playq <j>` | play queue entry j now; entries before it are dropped |
| `enqueue <i>` | add track i to the queue (max 64), with a notification |
| `shuffle` | toggle shuffle, reshuffle (the playing track stays), save `shuffle=` to radio.txt |
| `pause` / `resume` | pause: the station's own audio plays, our queue is held. the phone app toggles by reading `status` first |
| `vol<N>` / `vol <N>` | stores N (the phone app sends 0..200 in steps of 10). Reported in `np` / `status`; **no audible effect**: the game's radio volume applies (same as the old radio in radio-output mode) |
| `mode car\|always` | stored and reported; no effect |
| `reload` | fetch the library again; the playing track and the queue are kept (matched by item id) |
| `stop` | stop and exit (also accepted while waiting for the game, so a new copy can take over) |

Unknown commands are ignored.

## Files (`/data/fruityfish/`)

| File | |
|---|---|
| `jellyfin.txt` | server config: `url=`, `api_key=`, `user=`, `playlist=`, `parent_id=`, `genre=`, `limit=` (template written if missing) |
| `radio.txt` | `shuffle=`, `track_notify=`, `station=vault\|tuned` (template written if missing; old keys tolerated) |
| `radio.log` | log, truncated at start. Never contains the api key |
| `nowplaying.txt` | the current `artist - title`, cut to 30 bytes |
| `cmd.txt` | command file fallback (see above) |
| `vault_icon.bin` | the game's own wheel icon (64 KB BC7), saved the first time, restored on `stop` |

FruitBasket installs the ELF itself as `/data/fruitbasket/apps/fruityfish_radio/app.elf` (slug `fruityfish_radio`, started once
per game process). FruityFish does not write to that folder.

## Cover art on the FruityFish card

The FruityFish card shows the game texture `audio_mix_the_vault`. FruityFish paints each track's cover into that texture
(BC7, 256x256), so the card and the radio wheel show the same picture. There is no file involved.
