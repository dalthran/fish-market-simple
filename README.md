# Fish Market

Sell the fish you catch in GTA VI. Every catch goes straight into a
simple invisible inventory — no Keep button to press — then sell
everything at a market, or right at the catch site if you're quick. No
physical cooler, bag, or prop to carry around; this is the lightweight
version.

A native [VISE](https://github.com/letilav0/VISE) plugin (`.asi`), built
and tested on game build **1.0.2.1** under VODKA with VISE 0.8.0.
Story mode only.

## How it works

1. Catch a fish. It is added to your inventory automatically, with a
   toast showing its price and your running total. Price is by weight:
   heavier fish are worth disproportionately more.
2. Inventory is saved to `fish-inventory.txt` next to the plugin, so
   stock survives restarts.
3. Sell:
   - **At any market** — grocery, seafood, convenience, and tackle POIs
     across the map (64 locations). Walk up and **SELL ALL (… FISH, $…)**
     appears.
   - **At the catch site** — for 20 seconds after a catch you can
     sell on the spot without travelling.
4. Selling is two-step (**SELL ALL** → **CONFIRM SALE**) so a stray
   button press can't dump your stock, and payment goes straight to
   your wallet. If the wallet is full or a save fails, nothing is sold
   and your fish stay put.

## Controls

| Action | Keyboard | Controller |
| --- | --- | --- |
| Sell / Confirm (primary) | `Shift` | `A` |
| Cancel sale (secondary) | `Space` or `X` | `X` |
| Show inventory (count + value) | `Numpad 9` | — |

Prompts use the game's own UI. Input is mirrored, never consumed, so
vanilla controls keep working exactly as before.

## Install

1. Install VISE (Runner Bundle) for your runner as usual.
2. Copy `fish-market.asi` into the game's `plugins\` folder.
3. Launch the game and go fishing. Catches bank automatically; use **SELL ALL** at a market or the catch site.

That's it — no addon, no extra files. Your inventory is created
automatically as `plugins\fish-inventory.txt`. (Upgrading from a
pre-release build? If `fish-cooler.txt` exists and `fish-inventory.txt`
doesn't, the old file is used so your stock carries over.)

To uninstall, delete `fish-market.asi`. Deleting `fish-inventory.txt`
clears your stock.

## Build from source

Requires Visual Studio 2022+ with the Desktop C++ workload (x64).

```bat
.\build.cmd
```

This builds `build\fish-market.asi`, builds and runs the test suite
(`build\tests.exe`), and prints the plugin exports/dependencies. The
VISE headers needed to compile are vendored under `third_party\vise\`
(MIT, see `third_party\vise\LICENSE`).

## Source layout

| File | What it is |
| --- | --- |
| `fish_market.cpp` | Plugin entry, input mirroring, catch detection via the allowlisted native tracer |
| `session.hpp` | Prompt/session state machine: auto-bank, sell, confirm, cancel |
| `inventory.hpp` | Pricing by weight, persistent inventory, crash-safe sale |
| `markets.hpp` | Sell locations (POIs selected from VISE's world catalog) |
| `game.hpp` | Minimal native-call layer (player, wallet, prompts, toasts) |
| `tests.cpp` | Headless tests, including a guard that no prop native is ever called |

## Notes

- Fish are priced by weight only — species isn't exposed to the catch
  event, so a heavy fish of any species pays the same.
- There is no Keep prompt: the Sell prompt appears a moment after each
  catch at the catch site, and at markets whenever you have stock.
- If a sale is interrupted mid-payment, the inventory locks rather
  than risk paying twice or losing fish; the file is left intact for
  review.

## License

MIT — see [LICENSE](LICENSE). VISE headers under `third_party\vise\`
are MIT © letilav0. Not affiliated with Rockstar Games or Take-Two.
