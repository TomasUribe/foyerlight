# Foyerlight

[![Latest release](https://img.shields.io/github/v/release/TomasUribe/foyerlight)](https://github.com/TomasUribe/foyerlight/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/TomasUribe/foyerlight/total)](https://github.com/TomasUribe/foyerlight/releases)
[![Buy Me a Coffee](https://img.shields.io/badge/support-buy%20me%20a%20coffee-ffdd00?logo=buymeacoffee&logoColor=black)](https://www.buymeacoffee.com/papux200)

![Home screen](docs/home.png)

A Stremio-compatible player for a modded Nintendo Switch. It is an independent project and is not made or endorsed by Stremio.

## Install
1. Copy `foyerlight.nro` to `switch/foyerlight/foyerlight.nro` on the SD card.
2. Hold **R** while starting any game to open the homebrew menu with full memory, then start Foyerlight. Opening it from the Album works for browsing, but leaves little memory for video.
3. Go to Settings, Stremio account. Scan the code with your phone and approve it. Your addons, library and progress sync.

Settings, the account key and logs are in `config/foyerlight/` on the SD card. **The account key and the Usenet login are stored unencrypted**, so don't share that folder. `log.txt` and `mpv.txt` are what to look at if something goes wrong.

| | |
|---|---|
| ![Stream list](docs/streams.png) | ![Playing a video](docs/play.png) |

The screenshots show a demo catalog. Foyerlight comes with no films, series or stream addons: you see what the addons you install provide, and it's up to you to use sources you have the right to watch.

If you like the project and want to support it, you can [buy me a coffee](https://www.buymeacoffee.com/papux200). Thank you!

[!["Buy Me A Coffee"](https://www.buymeacoffee.com/assets/img/custom_images/orange_img.png)](https://www.buymeacoffee.com/papux200)

## What works with addons
| Addon feature | Support |
|---|---|
| Catalogs, search, genres, paging, details, episodes | Yes |
| Subtitles, addon lists, installing by address | Yes |
| Direct links (HTTP, HTTPS, HLS), custom request headers | Yes |
| Torrents (info hash, magnet, trackers, DHT, peer exchange, encrypted peers, uTP) | Yes, on the console itself |
| YouTube streams | Through a Stremio streaming server on a computer, or the console's browser |
| Web page links and addon setup pages | Opened in the console's browser (full-memory mode only) |
| RAR archives (4 and 5, any number of parts) | Yes, with seeking when stored without compression, as video releases are. Compressed ones play from start to end only |
| ZIP, TAR | Yes, with seeking when stored without compression. Compressed ZIP, TGZ and 7z play from start to end only |
| Usenet (NZB) | Yes, posted directly or inside the archives above. Needs a news server: the addon's, or yours in Settings. No PAR2 repair: missing parts are skipped |
| Archives with a password, DRM services | No |

Video is kept in memory only and is gone when you stop watching. The SD card holds just settings, your addon and library lists, a list of public DHT contacts that makes torrents start sooner, and two logs that restart with every launch (1 MB each at most). Peers can see your IP address. Uploading can be turned off in Settings. Peers that require encryption (MSE/PE) are supported; that hides the traffic from simple filtering, not your IP address. Peers that do not answer over TCP are tried over uTP.

## Build
- Switch: `./build_switch.sh` (Docker image `devkitpro/devkita64`). `TEST=1` makes a scripted build for emulators.
- PC preview without video: copy `freetype2`, `mpv` and `webp` headers from the image's portlibs to `build/host/include`, then `./build_pc.sh`.
- Tests: `tests/test_core.cpp` (`--live` also talks to Stremio), `tests/test_torrent.cpp` (uses `tests/seeder.py`), `tests/run_media.py` (archives and Usenet, with `tests/test_media.cpp` and `tests/media_rig.py`), `tests/addon.py` (an addon with every stream type).

## Licence and credits
GPL-3.0, see [LICENSE](LICENSE). Video is played by [mpv](https://mpv.io) and [FFmpeg](https://ffmpeg.org). The app also uses libnx and devkitPro's ports of SDL2, curl, FreeType, libarchive, libwebp, libjpeg-turbo and libpng. The DejaVu font has its own licence in `romfs/fonts`.

*Sintel* (© Blender Foundation, [durian.blender.org](https://durian.blender.org)) appears in the screenshots under [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/). Not affiliated with Stremio, Nintendo or the Blender Foundation.

**AI use:** mostly AI-generated code, icon and text.
