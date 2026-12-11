# Plexify installation on PS5

This fork connects from the PS5 directly to your Plex Media Server. Install both native payloads to replace the upstream Jellyfin radio and its phone app. It uses FruitBasket v0.1 and keeps the existing `fruityfish` and `fruityfish_radio` package IDs and control ports.

The radio targets GTA VI `PPSA38500` version `01.002.001`.

## Files in the bundle

| File | Purpose |
| --- | --- |
| `fruityfish.elf` | Radio payload; rename to `app.elf` in the radio package folder |
| `fruityfish-phone.elf` | Phone app payload; rename to `app.elf` in the phone package folder |
| `app.json` | Phone package metadata, including its radio dependency |
| `fruityfish-radio-app.json` | Radio metadata; rename to `app.json` in the radio package folder |
| `icon.bc7` | Optional FruitBasket list icon; the phone's own icon is embedded in its ELF |
| `plex.txt.example` | Blank Plex configuration template |
| `SHA256SUMS` | SHA-256 hashes for this bundle |

The two ELFs above are raw application payloads. `fruityfish-phone.elf` is not the SDK's self-installing `install-fruityfish-phone.elf`. Sending the raw phone ELF to port 9021 starts it for that session; it does not install it.

## Replace an existing FruityFish installation over FTP

For a fresh installation, install a FruitBasket v0.1 host first. Use [FruitBasket Compat](https://github.com/Bentley734/FruitBasket-compat) for the full green theme. Create `/data/fruityfish/`,
`/data/fruitbasket/apps/fruityfish/` and `/data/fruitbasket/apps/fruityfish_radio/` if missing,
then follow the same mapping below. There is no need to install the upstream Jellyfin package first.
With no previous copies running, the clean-stop part of step 2 can be skipped; keep both new packages
disabled until all files and the configuration have been uploaded.

1. Close GTA VI. Back up `/data/fruityfish/` and both `/data/fruitbasket/apps/fruityfish/` and `/data/fruitbasket/apps/fruityfish_radio/` to your computer.
2. In **both** package folders, create an empty file named `disabled`, then an empty file named `stop`. The first prevents FruitBasket from launching another copy while files are replaced; the second requests a clean exit. Wait at least five seconds. The phone log should end with `FruityFish stop`; the radio log should show its clean shutdown. If either is still running, keep both disabled and restart the console before replacing the files.
3. Upload the bundle files using this mapping. If your FTP client supports it, upload each ELF under a temporary name and rename it to `app.elf` after the transfer finishes.

   | Local file | Console destination |
   | --- | --- |
   | `fruityfish.elf` | `/data/fruitbasket/apps/fruityfish_radio/app.elf` |
   | `fruityfish-radio-app.json` | `/data/fruitbasket/apps/fruityfish_radio/app.json` |
   | `fruityfish-phone.elf` | `/data/fruitbasket/apps/fruityfish/app.elf` |
   | `app.json` | `/data/fruitbasket/apps/fruityfish/app.json` |
   | `icon.bc7`, if present | `/data/fruitbasket/apps/fruityfish/icon.bc7` |

4. Keep your existing `/data/fruityfish/plex.txt` and `radio.txt` when updating. For a fresh installation only, copy `plex.txt.example` to `/data/fruityfish/plex.txt` and fill in the configuration below.
5. Remove any leftover `stop` files from the two package folders, then remove both `disabled` files. Restart the PS5. This clears the phone screen cached by the previous build and resets FruitBasket's stopped-app state.
6. Start your FruitBasket host **before** launching GTA VI. FruitBasket starts the phone app, and the radio's `start: game` metadata starts it once for the game session.
7. Open the phone, select Plexify, and check that Settings mentions Plex. Enter a vehicle and tune to **The Vault**. Allow the usual attachment delay, about a minute after the game starts.

Do not reinstall the upstream FruityFish package from Get Apps over this fork: it shares the same package IDs and would replace these files. Keep your backups to restore the Jellyfin build.

## Configure Plex

Use a Plex server address reachable from the PS5. Example:

```ini
url=http://192.168.1.10:32400
token=YOUR_PLEX_TOKEN
section_id=
playlist=
playlist_id=
limit=0
```

`token` is your Plex authentication token (`X-Plex-Token`), not your account password. Keep it in the local console configuration and out of screenshots, logs and shared archives. [Plex explains how to find a token](https://support.plex.tv/articles/204059436-finding-an-authentication-token-x-plex-token/).

Use the server's LAN URL, not `app.plex.tv`. Plex must allow audio transcoding: this version requests
320 kbps MP3 and decodes/resamples it on the PS5. No companion program is required. Login by PIN,
server discovery and automatic token renewal are not included.

Leave `section_id` blank to select music sections, or set a numeric music-library section ID. To select a playlist, set its exact name in `playlist`, or use its numeric ID in `playlist_id`. Set `limit=0` to load the full selection, or enter a positive number to cap it. Select **Refresh library** after changing the configuration. If changing the server or token while a track is playing, restart the game for a clean connection.

## First-run checks

- Settings and the empty-library hint refer to `/data/fruityfish/plex.txt`.
- The library shows your selected Plex music, with artist/title and usable durations.
- Playback starts, and pause/resume, next/previous, shuffle and queue controls work from the phone.
- Highlight The Vault on the radio wheel to change tracks with L2 and R2. The wheel displays the album cover when Plex supplies one.
- Closing and reopening GTA VI launches one radio instance; rebooting and loading FruitBasket restores the phone app.

Logs are `/data/fruityfish/radio.log`, `/data/fruitbasket/apps/fruityfish/fruityfish.log` and `/data/fruitbasket/phoned/phoned.log`. Report these only after checking that they contain no token or other private server details.

## Build and package

Build the radio using the repository's root Makefile. For the phone, use the public FruitBasket **v0.1** SDK tag (`477a8cc7a79f1bf768e323c05e9b3a48f367bff1`):

```sh
make -C phone FRUITBASKET=/path/to/FruitBasket-v0.1
python3 tools/package_plex.py --output /path/to/local-bundle
```

The phone build generates `phone/build/fruityfish-phone.elf`, `app.json` and `icon.bc7`. The packager adds the radio metadata needed for automatic startup, records the actual ELF sizes/hashes, and copies these instructions and the credential-free template. It does not connect to or install anything on a console.
