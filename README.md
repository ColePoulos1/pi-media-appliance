# Coldi

![Coldi](media/banner.png)

Coldi is a media appliance based on Kodi. It runs on a Raspberry Pi 5 with LibreELEC. Use your TV remote to join Wi-Fi, link TorBox or choose local-only playback. Search across TMDb, USB and SMB media. Save a movie or show to find it on Home. A playable downloaded copy takes priority, and your resume point follows the title across sources.

The `appliance` branch is in Pi field testing. Private online images include a project TMDb credential. Keep both the flash image and the matching update private. Each viewer links their own TorBox account on the Pi.

| Start here | What it covers |
| --- | --- |
| [Build a Pi 5 image](docs/appliance/build-image.md) | Prepare a Linux builder, launch a job and verify both artifacts |
| [Engineering handoff](docs/appliance/handoff.md) | Source map, upstream pins, focused tests, latest evidence and hardware checks |
| [Requirements](docs/appliance/requirements.md) | Viewer experience and release criteria |
| [Automatic source selection](docs/appliance/stream-selection.md) | Local priority, ranking, language, retries and resume |
| [AGENTS.md](AGENTS.md) | Contributor instructions |

## Upstream and licensing

Coldi builds on [Kodi](https://github.com/xbmc/xbmc). See the [upstream development documentation](docs/README.md), [contributors](https://github.com/xbmc/xbmc/graphs/contributors), [GPLv2 license](LICENSE.md) and [third-party notices](LICENSES/README.md).
