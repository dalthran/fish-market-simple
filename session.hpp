#pragma once
// Std headers first: game.hpp may rely on them transitively.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "game.hpp"

namespace fm {
enum class Action { none, sell, confirm, cancel };
struct Options {
    std::array<Action,2> actions{};
    Cash amount = 0;        // quoted batch amount
    size_t count = 0;       // quoted batch fish
    Cash totalAmount = 0;   // whole inventory
    size_t totalCount = 0;
    Cash headroom = -1;     // wallet room behind the quote (-1 unknown)
    Cash firstPrice = 0;    // oldest fish price (FIFO constraint, L4)
    bool operator==(const Options&) const = default;
    std::string label(Action action) const {
        const size_t kept = totalCount - count;
        switch (action) {
        case Action::sell:
            if (count == 0) {
                // Distinguish a genuinely full wallet from the FIFO
                // constraint: the oldest fish sells first, so a later
                // cheaper fish cannot jump the queue (L4).
                if (headroom > 0 && firstPrice > headroom)
                    return "OLDEST FISH $" + std::to_string(firstPrice)
                         + " - NEED $" + std::to_string(firstPrice - headroom)
                         + " MORE ROOM (OLDEST FIRST)";
                return "WALLET FULL - DEPOSIT CASH";
            }
            if (amount == 0)
                return "DISCARD ZERO-VALUE FISH (" + std::to_string(count)
                     + " FISH)";
            if (kept) return "SELL " + std::to_string(count) + " OF "
                           + std::to_string(totalCount) + " FISH ($"
                           + std::to_string(amount) + ")";
            return "SELL ALL (" + std::to_string(count) + " FISH, $"
                 + std::to_string(amount) + ")";
        case Action::confirm:
            if (amount == 0)
                return "CONFIRM DISCARD (" + std::to_string(count)
                     + " ZERO-VALUE FISH)";
            if (kept) return "CONFIRM SALE (" + std::to_string(count)
                           + " FISH, $" + std::to_string(amount) + ", "
                           + std::to_string(kept) + " KEPT)";
            return "CONFIRM SALE ($" + std::to_string(amount) + ")";
        case Action::cancel: return "CANCEL";
        default: return "";
        }
    }
};

// Each VISE group uses the game's prompt manager with distinct control
// actions. Ownership stays on the script thread. An action is only
// ever taken from a prompt that group_show successfully registered on
// an earlier tick and that has been visible for the activation delay
// (finding 3): a failed show/close makes the prompt non-actionable
// and the session drops any pending sale intent.
class Prompts {
    Options shown{};
    uint32_t id = 0;
    Time shownAt = 0, activeAt = 0, retry = 0;
public:
    bool visible() const { return id != 0; }
    bool actionable(const Options& wanted, Time now) const {
        return id != 0 && shown == wanted && now > shownAt && now >= activeAt;
    }
    bool clear(const Game& g) {
        if (id) {
            static Game::Clock::time_point next{};
            Game::Timings measure{g,"prompt close",next};
            const auto s = g.ui.group_close
                ? g.ui.group_close(g.ui.ctx,id) : VISE_ERR_UNAVAILABLE;
            if (s != VISE_OK && s != VISE_ERR_NOT_FOUND) {
                // The stale prompt may still be on screen; it must
                // never be actionable. Keep the id to retry closing.
                shown = {};
                activeAt = std::numeric_limits<Time>::max();
                return false;
            }
        }
        id = 0;
        shown = {};
        return true;
    }
    // Consume the prompt for a paid action (H4): only a group_close
    // that returns VISE_OK authorizes the action. A group that has
    // already disappeared (NOT_FOUND) or any other close failure
    // aborts it; passive cleanup via clear() stays best-effort.
    bool consume(const Game& g, const Options& wanted, Time now) {
        if (!actionable(wanted, now) || !g.ui.group_close) return false;
        static Game::Clock::time_point next{};
        Game::Timings measure{g,"prompt consume",next};
        const auto status = g.ui.group_close(g.ui.ctx, id);
        shown = {};
        activeAt = std::numeric_limits<Time>::max();
        if (status == VISE_OK || status == VISE_ERR_NOT_FOUND) id = 0;
        return status == VISE_OK;
    }
    // Returns false when the wanted prompt could not be shown or the
    // previous one could not be closed. No periodic recreation: an
    // unchanged prompt is left alone (finding 12).
    bool update(const Game& g, const Options& wanted, Time now) {
        if (wanted.actions[0] == Action::none) return clear(g);
        if (id && shown == wanted) return true;
        if (!clear(g)) return false;
        if (!g.ui.group_show || now < retry) return false;
        static Game::Clock::time_point next{};
        Game::Timings measure{g,"prompt registration",next};
        std::string a = wanted.label(wanted.actions[0]);
        std::string b = wanted.label(wanted.actions[1]);
        const char* labels[]{a.c_str(),b.c_str()};
        uint32_t newId = 0;
        auto s = g.ui.group_show(g.ui.ctx,"",labels,b.empty()?1u:2u,&newId);
        if (s != VISE_OK || !newId) {
            retry = now + 1500;
            g.log("[fish-market] GameUI group unavailable status=%d",int(s));
            return false;
        }
        id = newId;
        shown = wanted;
        shownAt = now;
        activeAt = now + 200;
        g.log("[fish-market] prompt: %s %s",labels[0],labels[1]);
        return true;
    }
};

// Primary = Shift / Pad A. Secondary = Pad X / Space (the glyphs the
// game's prompt manager actually shows for slot 2) + keyboard X alias.
// Both edges are reported independently so Cancel can outrank a
// simultaneous primary press (finding 3).
struct Input {
    bool release = false, inspect = false;
    bool primary = false, secondary = false;
    bool anyEdge() const { return release || inspect || primary || secondary; }
};
struct ButtonEdges {
    bool shift{}, x{}, a{}, b{}, r{}, nine{}, padX{};

    Input sample(ButtonEdges down, bool padConnectedNow = false) {
        Input result;
        result.release = (down.b && !b && !padConnectedNow) || (down.r && !r);
        result.inspect = down.nine && !nine;
        result.primary = (down.shift && !shift)
                      || (down.a && !a && !padConnectedNow);
        result.secondary = (down.x && !x)
                        || (down.padX && !padX && !padConnectedNow);
        *this = down;
        return result;
    }
};

// Catch events waiting to be banked (finding 4). Every observed event
// is queued by sequence number, deduplicated, and only credited to
// the character who was current when it was observed (or the first
// character seen after startup). Events that cannot be attributed
// within the expiry window are rejected explicitly, never silently.
struct QueuedCatch {
    Word seq = 0;
    float weight = 0;
    Time seenAt = 0;
    Entity owner{};
    bool ownerKnown = false;  // false: quarantined, never credited (M1)
    int attempts = 0;
    Time nextRetryAt = 0;
};
class CatchQueue {
    std::deque<QueuedCatch> queue;
    Word lastSeq = 0;
    bool seqKnown = false;
public:
    static constexpr size_t capacity = 256;
    static constexpr Time maxAgeMs = 120'000;
    void initSeq(Word seq) { lastSeq = seq; seqKnown = true; }
    Word cursor() const { return lastSeq; }
    bool empty() const { return queue.empty(); }
    size_t size() const { return queue.size(); }
    enum class Push { queued, duplicate, invalid, overflow };
    Push push(Word seq, float weight, Time now, Entity owner, bool ownerKnown) {
        if (seqKnown && seq <= lastSeq) return Push::duplicate;
        lastSeq = seq;
        seqKnown = true;
        if (!quote(weight)) return Push::invalid;
        for (const auto& e : queue) if (e.seq == seq) return Push::duplicate;
        if (queue.size() >= capacity) return Push::overflow;
        queue.push_back({seq,weight,now,owner,ownerKnown});
        return Push::queued;
    }
    // Only quarantined (unknown-owner) events expire, visibly (M1).
    // Attributed events are retained through long pauses; the queue
    // cap and its overflow toast bound them instead.
    std::vector<QueuedCatch> expire(Time now) {
        std::vector<QueuedCatch> gone;
        for (auto it = queue.begin(); it != queue.end();) {
            if (!it->ownerKnown && now > it->seenAt
                && now - it->seenAt > maxAgeMs) {
                gone.push_back(*it);
                it = queue.erase(it);
            } else ++it;
        }
        return gone;
    }
    // Peek/ack (M1): processing never destructively takes events.
    // Only durable successes and explicit terminal decisions are
    // acked; clean failures stay queued with bounded backoff.
    std::vector<QueuedCatch> peekAll() const {
        return {queue.begin(), queue.end()};
    }
    void ack(Word seq) {
        for (auto it = queue.begin(); it != queue.end(); ++it)
            if (it->seq == seq) { queue.erase(it); return; }
    }
    void defer(Word seq, Time now) {
        for (auto& e : queue) if (e.seq == seq) {
            const Time delay = e.attempts == 0 ? 1000
                             : e.attempts == 1 ? 3000 : 10000;
            ++e.attempts;
            e.nextRetryAt = now + delay;
            return;
        }
    }
};

class Session {
    Prompts prompts;
    Time readyAt = 0, localUntil = 0, confirmUntil = 0;
    Point catchSite{};
    Entity owner{};
    const Market* confirmMarket = nullptr;
    Point confirmPosition{};
    Batch confirmBatch{};
    std::optional<Cash> balance;
    Time balanceAt = 0;
    bool balanceTried = false;

    void clearConfirm() {
        confirmUntil = 0;
        confirmMarket = nullptr;
        confirmBatch = {};
    }
    // Wallet balance for batch quoting (finding 14). Refreshed at most
    // every 2 s for the prompt label, and forcibly on sell/confirm so
    // the quoted batch is rechecked against the live balance.
    std::optional<Cash> refreshBalance(const Game& g, Time now, bool force) {
        if (!force && balanceTried && now - balanceAt < 2000) return balance;
        balance = g.wallet(0);
        balanceAt = now;
        balanceTried = true;
        return balance;
    }
    struct Quote { Batch batch; Cash headroom = -1; };
    Quote quotedBatch(const Game& g, Time now, bool force) {
        const auto bal = refreshBalance(g, now, force);
        if (!bal) return {inventory.batchAll(), -1};  // label only; press rechecks
        const Cash room = *bal >= walletLimit ? 0 : walletLimit - *bal;
        return {inventory.batchFor(room), room};
    }
    // Toast for a sell press that cannot proceed (N-F2/L4): wallet
    // genuinely full vs the oldest fish not fitting the room left.
    void toastNoRoom(const Game& g, Cash balance) {
        const Cash room = balance >= walletLimit ? 0 : walletLimit - balance;
        if (room > 0 && inventory.firstPrice() > room) {
            char text[128];
            std::snprintf(text, sizeof text,
                          "Oldest fish is $%lld; need $%lld more wallet room "
                          "(oldest sells first).",
                          inventory.firstPrice(),
                          inventory.firstPrice() - room);
            g.toast(text);
        } else {
            g.toast("Wallet full. Deposit cash first.");
        }
    }
    void sell(const Game& g, Time now) {
        const Batch batch = confirmBatch;
        const size_t keptBefore = inventory.count() - batch.count;
        clearConfirm();
        // A sale attempt reads and may move the wallet, so the cached
        // balance behind the next prompt quote is stale the moment the
        // sale lands: force the next quote to re-read it instead of
        // offering a batch sized for the pre-sale balance.
        balanceTried = false;
        readyAt = now + 1500;
        static Game::Clock::time_point next{};
        Game::Timings measure{g,"sale save",next};
        const auto outcome = inventory.sellBatch(
            batch, [&](Cash delta) { return g.wallet(delta); });
        switch (outcome) {
        case Sale::paid: {
            localUntil = 0;
            char receipt[128];
            if (batch.amount == 0) {
                std::snprintf(receipt,sizeof receipt,
                              "Discarded %zu zero-value fish", batch.count);
                g.toast(receipt);
                break;
            }
            if (keptBefore)
                std::snprintf(receipt,sizeof receipt,
                              "Sold %zu fish  +$%lld  (%zu kept)",
                              batch.count,batch.amount,keptBefore);
            else
                std::snprintf(receipt,sizeof receipt,"Sold %zu fish  +$%lld",
                              batch.count,batch.amount);
            g.toast(receipt);
            break;
        }
        case Sale::paidUnrecorded:
            g.toast("Paid, but the sale record could not be saved. "
                    "Inventory locked - see log.");
            g.log("[fish-market] paid $%lld for %zu fish but commit record "
                  "failed; inventory locked, file kept for review: %ls",
                  batch.amount,batch.count,inventory.path().wstring().c_str());
            break;
        case Sale::full: g.toast("Wallet full. Deposit cash first."); break;
        case Sale::diskError:
            g.toast("Could not save fish inventory. No sale."); break;
        case Sale::conflict:
            g.toast("Fish inventory changed on disk. Inventory locked."); break;
        case Sale::uncertain:
            g.toast("Payment needs review. Inventory locked.");
            g.log("[fish-market] sale outcome uncertain; inventory locked, "
                  "file kept for review: %ls",
                  inventory.path().wstring().c_str());
            break;
        default: g.toast("Wallet unavailable. Fish kept."); break;
        }
    }
public:
    // Invisible inventory, persisted beside the plugin as
    // fish-inventory.txt. No physical prop of any kind.
    Inventory inventory;
    void suspend(const Game& g) {
        clearConfirm();
        prompts.clear(g);
    }
    bool confirming() const { return confirmUntil != 0; }
    // Bank a batch of catches with one journal append. Accounting is
    // independent of prompt display; feedback distinguishes a clean
    // save failure from an uncertain one (findings 4, 12, 18).
    KeepResult catchFishBatch(const Game& g, Player player,
                              const std::vector<float>& weights, Time now,
                              Time oldestSeenAt) {
        std::vector<Fish> fish;
        Cash value = 0;
        for (float lb : weights) {
            auto quoted = quote(lb);
            if (!quoted) {
                g.log("[fish-market] rejected catch %.4f lb: implausible weight",lb);
                continue;
            }
            fish.push_back(*quoted);
            value += quoted->price;
        }
        if (fish.empty()) return KeepResult::added;  // terminal rejects logged
        if (!inventory.ready()) {
            g.toast("Inventory locked. Catch not banked - see log.");
            g.log("[fish-market] %zu catch(es) not banked: inventory locked",
                  fish.size());
            return KeepResult::unavailable;
        }
        if (inventory.count() + fish.size() > maxStock) {
            g.toast("Inventory full. Sell fish before catching more.");
            return KeepResult::unavailable;
        }
        suspend(g);
        owner = player.id;
        catchSite = player.pos;
        static Game::Clock::time_point next{};
        Game::Timings measure{g,"catch save",next};
        const auto result = inventory.keepMany(fish);
        if (result == KeepResult::failedClean
            || result == KeepResult::unavailable) {
            g.toast("Inventory save failed. Fish not added.");
            readyAt = now + 1200;
            localUntil = 0;
            g.log("[fish-market] %zu catch(es) worth $%lld not added: save failed",
                  fish.size(),value);
            return result;
        }
        if (result == KeepResult::uncertain) {
            g.toast("Inventory save uncertain. Inventory locked - see log.");
            readyAt = now + 1200;
            localUntil = 0;
            g.log("[fish-market] %zu catch(es) worth $%lld may be on disk; "
                  "inventory locked until restart reconciles: %ls",
                  fish.size(),value,inventory.path().wstring().c_str());
            return KeepResult::uncertain;
        }
        readyAt = now + 1700;
        // Catch-site selling only for promptly banked catches; a catch
        // queued through a menu/focus change banks without opening a
        // sell window wherever the player now stands.
        localUntil = now >= oldestSeenAt && now - oldestSeenAt <= 5000
            ? now + 20000 : 0;
        char added[128];
        if (fish.size() == 1)
            std::snprintf(added,sizeof added,"Fish added  +$%lld   (%zu fish, $%lld)",
                          value,inventory.count(),inventory.total());
        else
            std::snprintf(added,sizeof added,"%zu fish added  +$%lld   (%zu fish, $%lld)",
                          fish.size(),value,inventory.count(),inventory.total());
        g.toast(added);
        g.log("[fish-market] banked %zu catch(es) $%lld. Inventory %zu fish $%lld",
              fish.size(),value,inventory.count(),inventory.total());
        return KeepResult::added;
    }
    KeepResult catchFish(const Game& g, Player player, float lb, Time now) {
        return catchFishBatch(g, player, {lb}, now, now);
    }
    void tick(const Game& g, Player p, Input input, Time now) {
        if (!inventory.ready()) { suspend(g); return; }
        if (owner != p.id) {
            suspend(g);
            owner = p.id;
            localUntil = 0;
        }
        if (input.inspect) {
            char text[96];
            std::snprintf(text,sizeof text,"Fish inventory   %zu fish   $%lld",
                          inventory.count(),inventory.total());
            g.toast(text);
        }
        // Release cancels any pending sale and outranks primary.
        if (input.release) {
            if (confirmUntil) readyAt = now + 800;
            suspend(g);
            return;
        }
        if (!p.onFoot) { suspend(g); return; }
        const Market* market = marketAt(p.pos);
        const bool instant = now < localUntil && withinRange(p.pos,catchSite,3.f,2.f);
        // Sell at a market, or briefly at the catch site right after a
        // catch. No permanent sell-anywhere prompt.
        const bool canSell = inventory.count() > 0 && (market || instant);
        if (confirmUntil && (!canSell || market != confirmMarket
                            || now >= confirmUntil
                            || !withinRange(p.pos,confirmPosition,2.f,1.5f))) {
            clearConfirm();
            readyAt = now + 500;
        }
        // Cancel outranks everything, including a simultaneous or
        // buffered primary press, and works even before the confirm
        // prompt has rendered: aborting a sale is always safe.
        if (input.secondary && confirmUntil) {
            clearConfirm();
            readyAt = now + 900;
            prompts.clear(g);
            g.log("[fish-market] sale cancelled");
            return;
        }
        Options options{};
        if (now >= readyAt) {
            if (confirmUntil)
                options = {{Action::confirm,Action::cancel},
                           confirmBatch.amount,confirmBatch.count,
                           inventory.total(),inventory.count(),-1,
                           inventory.firstPrice()};
            else if (canSell) {
                const Quote quote = quotedBatch(g, now, false);
                options = {{Action::sell},quote.batch.amount,quote.batch.count,
                           inventory.total(),inventory.count(),quote.headroom,
                           inventory.firstPrice()};
            }
        }
        if (!prompts.update(g,options,now)) {
            // UI creation/close failed: drop pending intent so no
            // later press can act on an unseen prompt (finding 3).
            if (confirmUntil) {
                clearConfirm();
                readyAt = now + 900;
                g.log("[fish-market] confirm prompt unavailable; sale intent cleared");
            }
            return;
        }
        if (!input.primary || input.secondary) return;
        // Fresh edge on a prompt shown on an earlier tick, past its
        // activation delay, quoting exactly these options.
        if (!prompts.actionable(options,now)) return;
        const Action action = options.actions[0];
        if (action == Action::none) return;
        if (!prompts.consume(g, options, now)) {
            // The prompt group is gone or would not close: no sale
            // intent survives and a fresh intent is required (H4).
            clearConfirm();
            readyAt = now + 900;
            g.log("[fish-market] prompt group gone or close failed; "
                  "action aborted");
            return;
        }
        if (action == Action::sell) {
            if (!canSell) return;
            // Recheck the quote against the live balance before
            // asking for confirmation of an exact batch.
            const auto bal = refreshBalance(g, now, true);
            if (!bal) { g.toast("Wallet unavailable. Fish kept."); return; }
            const Batch batch = inventory.batchFor(
                *bal >= walletLimit ? 0 : walletLimit - *bal);
            if (batch.count == 0) {
                toastNoRoom(g, *bal);
                readyAt = now + 1200;
                return;
            }
            confirmBatch = batch;
            confirmPosition = p.pos;
            confirmMarket = market;
            confirmUntil = now + 5200;
            readyAt = now + 450;
            g.log("[fish-market] sale requested at %s: %zu fish $%lld",
                  market ? market->name : "catch site",
                  batch.count,batch.amount);
        } else if (action == Action::confirm) {
            if (!confirmUntil || !canSell) return;
            // Recheck player, place (above) and the quoted batch
            // against live balance + inventory before paying.
            const auto bal = refreshBalance(g, now, true);
            const Batch nowBatch = !bal ? Batch{} : inventory.batchFor(
                *bal >= walletLimit ? 0 : walletLimit - *bal);
            if (!bal || nowBatch != confirmBatch) {
                clearConfirm();
                readyAt = now + 500;
                g.toast("Sale quote changed. Review the new prompt.");
                g.log("[fish-market] confirm aborted: quote changed");
                return;
            }
            sell(g, now);
        }
    }
    // Direct inventory count: stock loaded at startup is active
    // immediately, with no catch or inspection needed (finding 5).
    bool active() const { return inventory.count() != 0; }
    // Sale confirmation needs frame-rate ticking; stock alone does not.
    bool fastTick() const { return confirmUntil != 0; }
    bool worldPrompt() const { return prompts.visible(); }
};
} // namespace fm
