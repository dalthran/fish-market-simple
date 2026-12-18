# Changelog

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
