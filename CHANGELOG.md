# Changelog

## 1.3.2 — 2026-12-18

Re-release of 1.3.1 with the built ASI included in the package (the first 1.3.1 upload was source-only). No code changes beyond the version number.

## 1.3.1 — 2026-12-18

Fix release from a fresh independent re-review of v1.3.0. No
gameplay or safety-design changes; the two-step sale, peek/ack catch
queue, checksummed journal/snapshot, pinned-file verification and
deferred compaction are unchanged. Verified headlessly only (Linux
test suite + host compile of the plugin TU) — not yet tested in game.

- The prompt quote after a sale could be sized from the pre-sale
  wallet balance for up to the 2 s balance-cache window: after a
  batch sale, the prompt for the remaining fish could offer a sale
  the wallet no longer had room for (the press-time recheck still
  stopped any wrong payment and showed the correct oldest-first
  message). A sale attempt now invalidates the cached balance, so
  the next quote re-reads the wallet.
- Journal byte accounting after a recovered torn catch record (H6)
  overcounted the journal by one byte — the strict-parse candidate
  already includes the recovered newline — which could trip the
  256 KB compaction trigger one byte early. The count now matches
  the bytes on disk exactly; a regression test asserts it.
- `build.cmd` now fails the build when the ASI exports check finds
  no `vise_plugin` symbols, instead of printing them informationally
  and packaging anyway.

## 1.3.0 — 2026-12-18

Second hardening release, from the ranked re-review of v1.2.0
(H4–H6, M1, M13–M15, L2–L4, plus lock-before-migration and
locked/full feedback). Auto-keep, two-step sell confirmation and the
64 markets are unchanged.

- A sale press now requires the prompt group to close successfully
  (`consume`); a disappeared confirmation group aborts the sale with
  no payment and a fresh intent is required (H4).
- The inventory file is pinned open share-read-only and every write
  or payment re-verifies its identity, size and content digest
  through that handle, so a same-size external substitution or
  same-total reordering stops before any credit. Snapshot
  verification is exact-bytes only, with no count-plus-sum fallback
  (H5).
- Journal tails are never truncated unvalidated. A complete
  checksum-valid catch missing only its final newline is recovered
  once after a byte-exact backup; partial, bad-checksum and torn
  sale records are preserved and refuse/lock instead (H6).
- Catch processing is peek/ack: the player is refreshed before new
  events are assigned an owner, unknown-owner catches are
  quarantined and expire with a toast, attributed catches survive
  long pauses, and clean save failures retry with 1/3/10 s backoff
  instead of dropping the fish (M1).
- Compaction is deferred out of catch processing and triggered by
  journal growth alone, with backpressure at a hard journal bound;
  a large snapshot no longer re-triggers rewrites (M13).
- Startup refuses to enable tracing or register ticks if inventory
  maintenance leaves it locked, and a live lock stops sales/banking
  with the path logged (M14).
- `build.cmd` stages the install kit in a fresh directory, one copy
  per allowlisted file, and publishes only after all checks pass
  (M15).
- Tracer hook health is checked before idle exits, so a hook lost
  during empty-stock idle is warned about (L2).
- The legacy-migration decision is persisted in
  `fish-inventory.txt.migrated` under the inventory lock, which is
  now taken before any migration; retired `fish-cooler.txt` stock
  can never resurrect (L3, N-F1).
- New catches are worth at least $1, the prompt distinguishes a full
  wallet from the oldest-first FIFO constraint, and historical $0
  rows can be discarded explicitly in two steps (L4). Locked
  inventory and wallet-full/FIFO outcomes toast distinctly (N-F2).

## 1.2.0 — 2026-12-18

Hardening release from an independent code review of v1.1.0. No
gameplay changes beyond batch selling; everything below is about not
losing fish, not selling unseen, and not corrupting the inventory.

- Selling now requires the exact prompt to have been shown on an
  earlier tick and visible for its activation delay. A failed prompt
  show/close clears any pending sale, Cancel outranks a simultaneous
  or buffered confirm press, and menu/player/location/quote are
  rechecked on the confirm tick.
- Catch events are queued by sequence number and banked independently
  of focus, menu and UI state. Multiple catches in one poll all bank;
  a catch observed under a different character, or left unattributed
  too long, is rejected with a log line instead of silently dropped
  or credited to the wrong character.
- Stock saved from a previous session is sellable immediately after
  restart, with no new catch or inspection press needed.
- Tracer setup failure (allowlist insertion or a game hook that never
  activates) now leaves tracing disabled with filters cleared instead
  of enabling broad tracing. An already-active tracer is left alone.
- Inventory storage is a checksummed snapshot plus append-only
  journal: a catch appends one small record instead of rewriting the
  whole file, sales append pending/commit records around the wallet
  credit, and compaction runs at startup or while suspended. Market
  prompts are no longer recreated every 20 seconds.
- The inventory is owned exclusively via `fish-inventory.txt.lock`;
  a second plugin copy refuses to start. Temp files are unique per
  transaction, and external edits to the inventory are detected.
- Stock worth more than fits under the $1,000,000 wallet limit sells
  in confirmed oldest-first batches; the remainder stays in
  inventory instead of stranding the whole stock.
- Zero-byte, truncated or checksum-failing inventory files are
  detected, preserved untouched, and reported with the path. Legacy
  `fish-cooler.txt` migration is explicit (backup, then rename) and
  cannot reactivate stale stock later. Old catch prices are never
  repriced during migration.
- Save feedback distinguishes a clean failure (nothing written) from
  an uncertain one (may be on disk; inventory locks until restart
  reconciles), including a paid sale whose commit record failed.
- The plugin loop is covered by headless outer-loop tests (startup,
  failed UI, focus/menu changes, tracer failure, cancellation
  races), and `build.cmd` assembles a release package containing the
  license, build script and sources the README references.

## 1.1.0 — 2026-12-18

- Removed the KEEP FISH prompt. Every catch now banks straight into
  inventory automatically, with a toast showing price and running
  total. The only prompt is SELL ALL (catch site for 20 seconds, or
  any market), still with two-step confirmation.

## 1.0.0 — 2026-12-18

First public release. The simple version: quick fish selling with an
invisible inventory, no physical cooler/bag/prop.

- Keep caught fish from the native catch prompt, priced by weight.
- Persistent inventory in `fish-inventory.txt` beside the plugin
  (pre-release `fish-cooler.txt` stock carries over automatically).
- Sell all at 64 market POIs, or at the catch site within 20 seconds
  of keeping a fish.
- Two-step sale confirmation, wallet-full and save-failure protection,
  inventory locks instead of double-paying if a sale is interrupted.
- Native game prompts and toasts; input mirrored, never consumed.
- `Numpad 9` shows inventory count and value.
