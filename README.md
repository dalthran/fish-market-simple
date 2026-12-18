# Fish Market

Sell the fish you catch in GTA VI. Every catch goes straight into a
simple invisible inventory — no Keep button to press — then sell at a
market, or right at the catch site if you're quick. No physical
cooler, bag, or prop to carry around; this is the lightweight version.

A native [VISE](https://github.com/letilav0/VISE) plugin (`.asi`), built
and tested on game build **1.0.2.1** under VODKA with VISE 0.8.0.
Story mode only. Current version: **1.3.2** (see CHANGELOG.md).
Source: https://github.com/dalthran/fish-market-simple

## How it works

1. Catch a fish. It is added to your inventory automatically, with a
   toast showing its price and your running total. Price is by weight
   (minimum $1 for a new catch): heavier fish are worth
   disproportionately more. Catches are queued by the plugin, so a
   catch made while a menu is open or the game is unfocused still
   banks when you return — as long as you are still the same
   character. A catch whose owner cannot be established is held in
   quarantine and expires with a toast rather than being credited to
   whoever appears next; a clean save failure retries with backoff
   instead of dropping the fish.
2. Inventory is saved to `fish-inventory.txt` next to the plugin, so
   stock survives restarts and is sellable immediately on the next
   launch.
3. Sell:
   - **At any market** — grocery, seafood, convenience, and tackle POIs
     across the map (64 locations). Walk up and the sell prompt appears.
   - **At the catch site** — for 20 seconds after a catch you can
     sell on the spot without travelling.
4. Selling is two-step (**SELL** → **CONFIRM SALE**) and only ever
   acts on a prompt that is actually on screen: the prompt group must
   close successfully on the press, so a prompt that has already
   disappeared aborts the sale and a fresh intent is required. Cancel
   always wins, including a cancel pressed at the same moment as
   confirm. Payment goes straight to your wallet.
5. If your whole stock is worth more than fits under the $1,000,000
   wallet limit, the prompt quotes the oldest fish that fit
   (**SELL 4 OF 5 FISH ($810760)**) and the rest stay in inventory for
   the next sale. Deposit cash and sell again to clear the remainder.
   Fish sell oldest-first: if the oldest fish alone does not fit the
   room left, the prompt says so (**OLDEST FISH $58 - NEED $8 MORE
   ROOM**) instead of claiming the wallet is full. Historical $0 rows
   from old saves are never repriced; a zero-value oldest prefix can
   be cleared explicitly with **DISCARD ZERO-VALUE FISH** (also
   two-step).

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
3. Launch the game and go fishing. Catches bank automatically; use the
   sell prompt at a market or the catch site.

That's it — no addon, no extra files. Your inventory is created
automatically as `plugins\fish-inventory.txt`.

Upgrading from a pre-release build? The inventory lock is taken
before any migration decision. If `fish-cooler.txt` exists and
`fish-inventory.txt` doesn't, the old file is backed up
(`fish-cooler.txt.bak`) and renamed to `fish-inventory.txt` on first
launch, so your stock carries over. The one-time decision is recorded
in `fish-inventory.txt.migrated`: the legacy name is retired forever,
so deleting `fish-inventory.txt` later can never resurrect old
`fish-cooler.txt` stock. If both files exist, `fish-inventory.txt` is
used, the legacy file is left untouched, and it is retired the same
way. Rows already missing from an old-format file cannot be inferred
during migration.

To uninstall, delete `fish-market.asi`. Deleting `fish-inventory.txt`
clears your stock.

## Inventory file, locking and recovery

`fish-inventory.txt` is a checksummed snapshot plus an append-only
journal: each catch appends one small record, each sale appends a
pending record before your wallet is credited and a commit record
after. The journal is compacted back into the snapshot at startup,
while the game is in a menu/unfocused/idle, or at shutdown — never
during catch processing or a sale. Only journal growth triggers
compaction, so a large snapshot alone never causes repeated rewrites;
at a hard journal bound catches are held and retried (backpressure)
instead of compacting on the catch tick.

- **One owner at a time.** The plugin holds `fish-inventory.txt.lock`
  open for the session, taken before any migration, and pins
  `fish-inventory.txt` itself open share-read-only. A second copy
  refuses to start instead of double-selling the same stock, and
  every write or payment first re-verifies the pinned file's identity,
  size and content digest, so even a same-size external substitution
  stops the sale before any credit. The `.lock` and `.migrated` files
  may remain after exit; that is harmless. If the inventory ends up
  locked at startup the plugin refuses to enable tracing or register
  ticks at all.
- **Save failures are reported honestly.** If a catch cannot be saved
  and nothing was written, the toast says the fish was not added. If
  a write may have reached disk but could not be verified, the toast
  says the save is uncertain and the inventory locks until restart,
  when the file is reconciled. The same applies to a sale whose
  payment landed but whose commit record could not be saved: you are
  told you were paid and the inventory locks for review.
- **Unsettled sales lock, never replay.** If the game crashes between
  the pending and commit records, the next launch refuses to open the
  inventory rather than risk paying twice or losing fish. Check your
  wallet against the `S` record in the file before touching it; never
  delete that record without reconciling the payment first.
- **Corrupt files are preserved.** A zero-byte, truncated, or
  checksum-failing inventory is left exactly as found and the plugin
  refuses to start, logging the path and reason. Unvalidated bytes
  are never truncated. The one automatic repair is a complete,
  checksum-valid catch record missing only its final newline: the
  original is backed up byte-exact first, then the newline is
  appended and the fish is kept exactly once. A torn sale record
  locks for reconciliation instead. Rename the file to start fresh,
  or repair it by hand — rows are `weight price` with four decimal
  places (for example `1.5245 58`).
- **Backups.** Format migrations keep a byte-exact `.bak` copy beside
  the inventory (`.bak.1`, `.bak.2`, … if earlier backups exist).

## Build from source

Requires Visual Studio 2022+ with the Desktop C++ workload (x64).

```bat
.\build.cmd
```

This builds `build\fish-market.asi`, builds and runs the test suite
(`build\tests.exe`), prints the plugin exports/dependencies, and
assembles the install kit in `build\package\` (the `.asi`, this
README, the changelog, the license, the build script and the full
source tree) from a fresh staging directory with one copy per
allowlisted file. The package is published only after every file
checks out, so a missing input fails packaging without a partial
package, and the repository root is never archived. The VISE
headers needed to compile are vendored under `third_party\vise\`
(MIT, see `third_party\vise\LICENSE`).

## Source layout

| File | What it is |
| --- | --- |
| `fish_market.cpp` | Plugin entry, input mirroring, inventory file selection |
| `plugin.hpp` | Plugin loop: catch queue, tracer setup, focus/menu handling |
| `session.hpp` | Prompt/session state machine: auto-bank, sell, confirm, cancel |
| `inventory.hpp` | Pricing, journal/snapshot inventory, locking, batch sales |
| `markets.hpp` | Sell locations (POIs selected from VISE's world catalog) |
| `game.hpp` | Minimal native-call layer (player, wallet, prompts, toasts) |
| `tests.cpp` | Headless tests, including outer-loop mocks and a guard that no prop native is ever called |

## Notes

- Fish are priced by weight only — species isn't exposed to the catch
  event, so a heavy fish of any species pays the same.
- There is no Keep prompt: the Sell prompt appears a moment after each
  catch at the catch site, and at markets whenever you have stock.
- The plugin uses VISE's native tracer with a one-hash allowlist for
  the catch event. If the tracer is already in use it refuses to
  start and leaves the other configuration alone; if the tracer is
  disabled, the plugin takes it over (replacing any saved filter
  configuration, which the bridge cannot read back) and says so in
  the log. Any setup failure leaves tracing disabled. Hook health is
  checked on a timer even while idle with no stock, and a lost hook
  is reported in the log and with a toast.
- The inventory sidecar is shared across the installation and is not
  tied to a game-save slot; loading an earlier save does not roll
  back fish or payments.

## License

MIT — see [LICENSE](LICENSE). VISE headers under `third_party\vise\`
are MIT © letilav0. Not affiliated with Rockstar Games or Take-Two.
