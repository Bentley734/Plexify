# FruityFish

FruityFish: Jellyfin client for your iFruit phone, built using the [FruitBasket SDK](https://github.com/hadobedo/FruitBasket#make-an-app)
for building custom iFruit `cellphone` apps in GTA VI (currently for the PS5).

Your music plays on the car radio, as a station on the wheel.

FruityFish has two parts:

- **The radio** (`fruityfish.elf`): plays your library on the car radio. Works on its own.
- **The phone app** (optional, installed with it from FruitBasket): Now Playing, Up Next and your library on the
  iFruit phone, plus a home screen widget with the song and play / pause / skip.

# Installation

Install FruityFish from the [FruitBasket Store](https://github.com/hadobedo/FruitBasket/): you get the radio and the
phone app, and phoned starts the radio each time the game launches. Radio only, without FruitBasket: send
`fruityfish.elf` to your ELF loader (port 9021) once per game session (it stops when the game closes).

Then fill in `/data/fruityfish/jellyfin.txt` on your PS5:

```
url=http://<your server>:8096
api_key=<Jellyfin Dashboard -> API Keys>
```

# Use

Get in a car and tune to the FruityFish station. On the radio wheel: R2 / L2 skip, L3 shuffles.

In the phone app, Now Playing has two switches: **Home screen widget** shows or hides the widget, and **Triangle opens
FruityFish** lets Triangle on the home screen open the app.

# Build

Needs the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk), plus Python 3 with numpy and Pillow for the phone app.

```
git clone --recursive https://github.com/hadobedo/FruityFish
make              # the radio: fruityfish.elf
make -C phone     # the phone app: phone/build/fruityfish-phone.elf
```

GitHub Actions builds both on every push, and publishes them as a release on each `v*` tag.

# Credits

Based on the GTA6-FM radio research of [mastersword64](https://github.com/mastersword64).

**Not affiliated with the Jellyfin project or Rockstar Games.**

# License

GPL-3.0. `src/third_party/stb_image.h`: public domain / MIT (Sean Barrett).
