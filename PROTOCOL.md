# Control protocol

The interface the FruityFish phone app (`phone/app.c`, slug `fruityfish`) uses. FruityFish preserves the original
transport commands and adds versioned queries for browsing the Plex library.

## Transport

- **Control:** UDP, bound to `0.0.0.0:9112`. The phone app sends to `127.0.0.1:9112`.
  Since 0.1.4, an unavailable port aborts startup before game access; there is no alternate-port fallback.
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
| `browse <kind> <group> <off> <n> <revision>` | `<total> <revision>` followed by `\ng<group>\t<title>\t<subtitle>` for groups or `\no<index>\t<title>\t<artist>` for songs |
| `jump <kind> <letter> <n>` | `<total> <revision> <offset>` followed by the same rows as a top-level browse from the given offset |
| `search <off> <n> <query>` | `<total> <revision>` followed by rows in browse format with prefixes `a` for artists, `g` for albums, and `o` for songs |
| `diag` | free-form multi-line text for people (not parsed by the phone app) |

- Since 0.1.2, `np` and `status` can return `waiting`: playback is armed but the car-radio stream is idle.
  The updated phone freezes progress and shows "Waiting for car radio". Select FruityFish on the wheel
  in a running vehicle; selecting a track on the phone queues it for that radio. In 0.1.3 select the native **The Vault** station; custom wheel labels are removed.
- `np`: elapsed and length are `-1` when the length is unknown. `cur` is 1-based (0 with an empty library).
  The phone app parses it with `"%d %d %15s %d/%d vol %d sh %d q %d %n"` and takes the rest as the title. It falls back to
  `status` if `np` fails.
- `upnext`: the queue first (`q<j>`, j = queue position, for `playq`), then the play order after the current
  track (`o<i>`, i = track index, for `play`). `total` = queue length + (n - 1).
- `lib`: every track in library order (`o<i>`).
- `browse` accepts `artists`, `albums`, `genres`, or `songs`. Use group `-1` and revision `0` for a top-level list.
  For songs inside a group, pass the group ID and its reply revision. An expired request returns zero rows with the current revision.
  All four sections show the configured Plex selection. Tracks without genre metadata still appear in Songs.
- `browse artistalbums <artist> <off> <n> <revision>` lists the albums represented in the selected artist's tracks.
  Its group IDs are the IDs from the Albums section. Open one with `browse albums` to see the album's songs in disc and track order.
- `jump` accepts `#` or `A` through `Z` in any top-level Library section. An absent letter returns offset `-1` and no rows.
  Top-level Songs are ordered by title. Album track order and playback order are preserved.
- `search` accepts up to 96 bytes of query text. All words must match an artist, album, or track metadata field within a result.
  Matching ignores case and common Latin accents. Artist and album IDs can be passed to the corresponding `browse` query.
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
| `bplay <revision> <i>` / `bqueue <revision> <i>` | play or queue a song from `browse` while its library revision is current |
| `bplayalbum <revision> <album>` | play the current album in disc and track order, then continue with the existing queue and play order |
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
| `plex.txt` | server config: `url=`, `token=`, `section_id=`, `playlist=`, `playlist_id=`, `limit=` (template written if missing) |
| `radio.txt` | `shuffle=`, `track_notify=`, `station=vault` (template written if missing; 0.1.4 refuses other station settings) |
| `radio.log` | log, truncated at start. Never contains the token |
| `nowplaying.txt` | the current `artist - title`, cut to 30 bytes |
| `cmd.txt` | command file fallback (see above) |

Legacy `vault_icon.bin` and `label.txt` files are not used in 0.1.3. Stopping joins the PCM worker; the unhidden station remains visible until the game restarts.

Version 0.1.4 binds only a uniquely identified The Vault station. Missing/ambiguous station discovery stops output; it never broadens to whichever station is tuned. Transport controls are phone-only in this coexistence test, avoiding button overlap with another menu.

Version 0.1.6 uses the same station binding. With The Vault highlighted on the native radio wheel, a fresh L2 press selects the previous track and a fresh R2 press selects the next track. These presses use the same queue and play order as the phone controls.

FruitBasket installs the ELF itself as `/data/fruitbasket/apps/fruityfish_radio/app.elf` (slug `fruityfish_radio`, started once
per game process). FruityFish does not write to that folder.

## Cover art on the FruityFish card

The Plexify card and the radio wheel reference the same `audio_mix_the_vault` texture. The radio encodes and applies the Plex cover. When no cover is available, it restores the stock artwork. The phone renders the track and artist as separate labels below the cover.
