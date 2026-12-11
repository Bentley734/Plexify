# Plexify

A PS5 app based on [hadobedo/FruityFish](https://github.com/hadobedo/FruityFish). Your Plex Media Server supplies music directly to **The Vault** on GTA VI’s radio. Browse your library, queue music and control playback through the FruitBasket phone app and widget.

## Features

- Browse artists, albums, genres and songs. An artist opens their albums, and an album shows its tracks in disc and track order.
- Jump to a letter or search artists, albums and songs with the phone keyboard.
- Play an album, queue songs or listen to a Plex playlist.
- Highlight The Vault on the radio wheel and use **L2** for the previous track or **R2** for the next.
- See the full album cover in the phone app and on the radio wheel. The Now Playing tab shows the track and artist below the cover. If Plex has no cover, the radio uses The Vault's stock artwork.

The radio targets **GTA VI PPSA38500 v01.002.001**. [FruitBasket Compat](https://github.com/Bentley734/FruitBasket-compat) provides the phone features used for the green accent theme.

## Install

Generate the install bundle using the build instructions below, then follow the [Plexify installation guide](PLEX_SETUP.md). The radio reads `/data/fruityfish/plex.txt`. The bundle includes a sample configuration:

```ini
url=http://192.168.1.10:32400
token=YOUR_PLEX_TOKEN
section_id=
playlist=
playlist_id=
limit=0
```

Use a server token accepted by your Plex Media Server. Set `section_id` to a numeric music-library ID, or select an audio playlist by exact `playlist` name or numeric `playlist_id`. Empty selection fields use all accessible music libraries. Set `limit=0` to load the full selection. Playlist order and duplicates are retained. Replace an expired token in the file.

The fork replaces the existing `fruityfish_radio` and `fruityfish` packages. Keep a backup of your original installation and use both replacement ELFs together. Their package IDs, local control protocol and ports are unchanged.

## What changed

- Plex JSON library discovery, pagination, music playlists and track metadata.
- Authentication in `X-Plex-Token` headers; credentials are excluded from request URLs and logs.
- Plex HTTP MP3 transcoding at 320 kbps, decoded on the PS5 using `dr_mp3`, then resampled to the radio’s 48 kHz stereo PCM.
- Plex configuration/help in the FruitBasket phone app.
- A local package builder with separate radio/phone manifests and checksums.

Use a trusted local network. The inherited HTTP transport accepts HTTPS certificates from unknown authorities. Enable audio transcoding on your Plex server.

## Build

Linux/macOS: install LLVM/Clang, lld, Python 3, NumPy and Pillow, and the [PS5 payload SDK v0.50](https://github.com/ps5-payload-dev/sdk/releases/tag/v0.50). Use the exact public FruitBasket v0.1 SDK:

```sh
git clone --branch v0.1 https://github.com/hadobedo/FruitBasket.git FruitBasket
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
make
make -C phone FRUITBASKET="$PWD/FruitBasket"
python3 tools/package_plex.py --output release
```

The build uses the public FruitBasket v0.1 SDK. The optional compatibility features run through the installed host on PS5.

Windows: use a portable LLVM distribution with `clang` and `ld.lld`, Python with NumPy/Pillow, SDK v0.50, and the FruitBasket v0.1 SDK:

```powershell
python tools/build_windows.py --sdk C:/path/to/ps5-payload-sdk --llvm C:/path/to/llvm/bin --fruitbasket C:/path/to/FruitBasket-v0.1
python tools/package_plex.py --output release
```

## Verification

The [host tests](tests/README.md) compile production backend and decoder code with a mocked HTTP transport. Audio fixtures are generated synthetic tones. The MP3 tests cover short nonseekable reads, resampling, mono upmix, startup before full download, end of stream and connection failures.

## Credits and license

Plexify by [@LSDMTHC](https://github.com/Bentley734). Based on FruityFish by [Nick’s Works / hadobedo](https://github.com/hadobedo), preserving its game/radio code and research credits to [mastersword64](https://github.com/mastersword64). See [NOTES.md](NOTES.md) for the inherited game address evidence. The Plex backend, native audio adapter, packaging and tests were added for this port.

GPL-3.0-or-later; see [LICENSE](LICENSE). `stb_image.h` and `dr_mp3.h` retain their own MIT/public-domain notices. See `src/third_party/dr_mp3.source.txt` for the decoder’s pinned source. This fork is not affiliated with Plex, Rockstar Games or the original authors.
