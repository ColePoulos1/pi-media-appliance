# Coldi

![Coldi](media/banner.png)

Coldi is a Kodi-based media appliance for Raspberry Pi 3B, 3B+ and 5 running LibreELEC. Use a TV remote to join Wi-Fi, link TorBox or choose local-only playback. Search TMDb and local, USB, SMB or NFS media. A playable downloaded copy takes priority, and your resume point follows the title across sources.

## Build and maintain a Pi

- [Build a flash image and matching update](docs/appliance/build-image.md). Choose `pi3` for 3B or 3B+ and `pi5` for Pi 5. Keep both artifacts private. Online builds include a project TMDb credential.
- [Finish a fresh flash](docs/appliance/updates.md#finish-a-fresh-flash). Verify the card, expand storage and enroll the device before first boot. Each viewer links their own TorBox account on the Pi.
- [Distribute updates](docs/appliance/updates.md). Each device family has its own signed updates and rollout.

## Develop Coldi

Start with the [engineering handoff](docs/appliance/handoff.md) for source paths, Linux tests and hardware acceptance. See the [requirements](docs/appliance/requirements.md), [source selection rules](docs/appliance/stream-selection.md), [provider guide](docs/appliance/providers.md) and [contributor instructions](AGENTS.md).

## Upstream and licensing

Coldi builds on [Kodi](https://github.com/xbmc/xbmc). See the [contributors](https://github.com/xbmc/xbmc/graphs/contributors), [GPLv2 license](LICENSE.md) and [third-party notices](LICENSES/README.md).
