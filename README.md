# Anchor

Make your wallet part of your desktop, not another browser tab.

Anchor is an ambient OpenSea experience for [Omarchy](https://omarchy.org), a Linux desktop. Your art
becomes the theme, your positions live in the bar, and meaningful offers, deadlines and price moves
become notifications. It also runs on small handheld devices that fetch and draw OpenSea data on
their own. Later, an agent will act for you within spend limits it cannot change.

It covers NFTs and fungible tokens ([docs/tokens.md](docs/tokens.md)) on every chain OpenSea
supports, Solana included ([docs/chains.md](docs/chains.md)).

> Status: early. The data service, bar widget, Stream Deck and both handhelds work. Packaging,
> notifications and execution are not built yet.
>
> Not an official OpenSea product. Anchor is a personal open-source project by
> [@ryanio](https://github.com/ryanio), not affiliated with or supported by OpenSea, and it uses
> only public APIs.

## Try the devices

A Cardputer-Adv or a Waveshare ESP32-S3-Touch-AMOLED-1.8, a USB C cable, and a Mac or Linux machine:

```bash
npm ci
node scripts/device.ts bootstrap esp32     # or cardputer
node scripts/device.ts flash esp32
```

[docs/device-development.md](docs/device-development.md) has the full guide, including the
simulators. [docs/devices.md](docs/devices.md) covers what each device does, and
[docs/party.md](docs/party.md) how to play a round across several.

## Principles

- Private keys and seed phrases never touch agents, device firmware or logs.
- The agent acts within a policy it cannot change, enforced at signing time outside the agent.
- Withdrawals go only to pre-registered addresses. Token approvals are never delegated.
- Credentials are least-privilege and live in the OS keyring, never in a file.
- Use OpenSea's own packages rather than a hand-written copy of its API.
- Show how fresh every number is. Treat floors and social signals as hints.
- Every visual change to your desktop is easy to undo.

[docs/security.md](docs/security.md) has the model and [docs/autonomy.md](docs/autonomy.md) the
spend controls.

## Layout

Code depends downward only: `apps/` on `opensea/` and `platform/`, `opensea/` on `platform/`,
`platform/` on nothing here. `scripts/check-layers.ts` enforces it in CI.

| Path | What |
|---|---|
| `platform/cardputer/` | flint, the Cardputer platform: menu, keyboard, storage, network, simulator, examples |
| `platform/esp32/` | The Waveshare board as an Arduino library: drivers, LVGL config, design primitives, simulator shims, bring-up sketches |
| `platform/common/` | C++ both boards share: request gate, freshness, number formatting, ESP-NOW link |
| `platform/toolchain.json` | Every pinned firmware tool, board package and library |
| `opensea/service/` | The local read-only data service the desktop reads from |
| `opensea/core/` | OpenSea C++ both boards share: request URLs, response readers, portfolio sums, token identity |
| `opensea/fixtures/` | Recorded responses and `golden.json`, what every device must read from them |
| `apps/cardputer/`, `apps/esp32/` | The handheld apps |
| `apps/party/` | Party mode's rules and wire protocol, shared by both boards |
| `apps/widget/` | Quickshell bar widget |
| `apps/streamdeck/` | Stream Deck support and the device review renderer |
| `executor/` | Policy-bound execution. Outside the layers, and changes need a human |
| `theme/` | Design tokens and components; `theme/omarchy/` holds the Omarchy themes |
| `site/` | The project site and build diary at [anchor.ryanio.com](https://anchor.ryanio.com) |
| `scripts/` | Repo tooling: checks, review capture, device builds and flashing |
| `packaging/` | Arch packaging for the `[omarchy]` repo |
| `docs/` | How things work, and why |

## Desktop

Not packaged yet. The target is `omarchy pkg install anchor` from Omarchy's own pacman repository;
see `packaging/`. Once installed, `anchor-service --install-service` installs and enables the
systemd user unit.

Nothing you configure lives in this checkout:

| What | Where |
|---|---|
| Wallets, chains, watched collections, port | `~/.config/anchor/config.json`, written on first run |
| Credentials | the OS keyring, via `--set-api-key` and `--set-pat` |
| Bar widget figures and refresh | `~/.config/omarchy/shell.json` |
| Stream Deck panels | `~/.config/anchor/devices.json`, falling back to [`apps/streamdeck/config/panel.json`](apps/streamdeck/config/panel.json) |
| Cache and last reading | `$XDG_DATA_HOME/anchor`, `$XDG_STATE_HOME/anchor` |

Wallets usually need no typing: a wallet PAT carries its linked addresses and the service reads all
of them. If you find a secret written to any file, that is a bug.

## Roadmap

1. Local read-only data service.
2. Quickshell widget.
3. Gallery and reversible theme palette.
4. Notifications with per-collection controls.
5. Read-only agent briefs.
6. Policy-bound execution ([docs/autonomy.md](docs/autonomy.md)).

Details in [docs/roadmap.md](docs/roadmap.md).

## Contributing

Read [AGENTS.md](AGENTS.md), and [docs/security.md](docs/security.md) before touching keys, signing
or network exposure.

## License

MIT. See [LICENSE](LICENSE).
