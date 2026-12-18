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
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "game.hpp"

namespace fm {
enum class Action { none, keep, sell, confirm, cancel };
struct Options {
    std::array<Action,2> actions{};
    Cash amount = 0;
    size_t count = 0;
    bool operator==(const Options&) const = default;
    std::string label(Action action) const {
        switch (action) {
        case Action::keep: return "KEEP FISH ($" + std::to_string(amount) + ")";
        case Action::sell: return "SELL ALL (" + std::to_string(count) + " FISH, $" +
                                   std::to_string(amount) + ")";
        case Action::confirm: return "CONFIRM SALE ($" + std::to_string(amount) + ")";
        case Action::cancel: return "CANCEL";
        default: return "";
        }
    }
};

// Each VISE group uses the game's prompt manager with distinct control actions.
// Ownership stays on the script thread. An old edge never selects a new prompt.
class Prompts {
    Options shown{};
    uint32_t id = 0;
    Time activeAt = 0, retry = 0, refresh = 0;
public:
    bool visible() const { return id != 0; }
    bool clear(const Game& g) {
        if (id) {
            static Game::Clock::time_point next{};
            Game::Timings measure{g,"prompt close",next};
            const auto s = g.ui.group_close(g.ui.ctx,id);
            if (s != VISE_OK && s != VISE_ERR_NOT_FOUND) return false;
        }
        id = 0;
        shown = {};
        return true;
    }
    Action update(const Game& g, const Options& wanted, Time now) {
        if (!g.ui.group_show) return Action::none;
        if ((shown != wanted || now >= refresh) && !clear(g)) return Action::none;
        if (wanted.actions[0] == Action::none) return Action::none;
        if (!id && now >= retry) {
            static Game::Clock::time_point next{};
            Game::Timings measure{g,"prompt registration",next};
            std::string a = wanted.label(wanted.actions[0]), b = wanted.label(wanted.actions[1]);
            const char* labels[]{a.c_str(),b.c_str()};
            auto s = g.ui.group_show(g.ui.ctx,"",labels,b.empty()?1u:2u,&id);
            if (s != VISE_OK || !id) {
                id = 0;
                retry = now + 1500;
                g.log("[fish-market] GameUI group unavailable status=%d",int(s));
                return Action::none;
            }
            g.log("[fish-market] prompt: %s %s",labels[0],labels[1]);
            shown = wanted;
            activeAt = now + 200;
            // Reuse the catch prompt for the pending window. Recreating it
            // during the close-up caused visible hitches on the first run.
            refresh = now + (wanted.actions[0] == Action::keep ? 60000 : 20000);
            return Action::none;
        }
        // Render only. Direct Shift/Pad A (primary) and Pad X/Space (secondary)
        // edges drive every action; group_poll measured up to 15 ms/frame.
        (void)activeAt;
        return Action::none;
    }
};

// Primary = Shift / Pad A. Secondary = Pad X / Space (the glyphs the
// game's prompt manager actually shows for slot 2) + keyboard X alias.
// It is NOT keyboard-letter-X only: that was an old cancel bug.
enum class KeepKey { none, shift, secondary, padA };
struct Input {
    bool release = false, inspect = false;
    KeepKey keep = KeepKey::none;
};
struct ButtonEdges {
    bool shift{}, x{}, a{}, b{}, r{}, nine{}, padX{};

    Input sample(ButtonEdges down, bool padConnectedNow = false) {
        Input result{(down.b && !b && !padConnectedNow) || (down.r && !r),
                     down.nine && !nine};
        if (down.shift && !shift) result.keep = KeepKey::shift;
        else if ((down.x && !x) || (down.padX && !padX && !padConnectedNow))
            result.keep = KeepKey::secondary;
        else if (down.a && !a && !padConnectedNow) result.keep = KeepKey::padA;
        *this = down;
        return result;
    }
};

class Session {
    Prompts prompts;
    std::optional<Fish> pending;
    Time end = 0, readyAt = 0, localUntil = 0, confirmUntil = 0;
    Point catchSite{};
    Entity owner{};
    const Market* confirmMarket = nullptr;
    Point confirmPosition{};
    // Cached inventory totals: tick/options run far more often than keep/sell.
    Cash cachedTotal = 0;
    size_t cachedCount = 0;
    bool cacheValid = false;
    // Secondary edge latched through a short readyAt window (e.g. quick
    // CANCEL tap within 450 ms of SELL) so it is not silently eaten.
    bool latchedSecondary = false;
    Time latchUntil = 0;
    void syncCache() {
        cachedTotal = inventory.total();
        cachedCount = inventory.count();
        cacheValid = true;
    }

    void sell(const Game& g, Player p, Time now) {
        (void)p;
        auto total = inventory.total();
        auto count = inventory.count();
        confirmUntil = 0;
        readyAt = now + 1500;
        const auto outcome = inventory.sell([&](Cash delta) { return g.wallet(delta); });
        syncCache();
        switch (outcome) {
        case Sale::paid: {
            localUntil = 0;
            char receipt[96];
            std::snprintf(receipt,sizeof receipt,"Sold %zu fish  +$%lld",count,total);
            g.toast(receipt);
            break;
        }
        case Sale::full: g.toast("Wallet full. Deposit cash first."); break;
        case Sale::diskError: g.toast("Could not save fish inventory. No sale."); break;
        case Sale::uncertain: g.toast("Payment needs review. Inventory locked."); break;
        default: g.toast("Wallet unavailable. Fish kept."); break;
        }
    }
public:
    // Invisible inventory, persisted beside the plugin as
    // fish-inventory.txt. No physical prop of any kind.
    Inventory inventory;
    void suspend(const Game& g) {
        confirmUntil = 0;
        latchedSecondary = false;
        prompts.clear(g);
    }
    void catchFish(const Game& g, Player player, float lb, Time now) {
        auto fish = quote(lb);
        if (!fish || !inventory.ready()) return;
        suspend(g);
        latchedSecondary = false;
        owner = player.id;
        pending = *fish;
        end = now + 60000;
        readyAt = now + 550;
        catchSite = player.pos;
        localUntil = 0;
        g.log("[fish-market] caught %.4f lb $%lld",lb,fish->price);
    }
    void tick(const Game& g, Player p, Input input, Time now) {
        if (!cacheValid) syncCache();
        if (!inventory.ready()) { suspend(g); return; }
        if (owner != p.id) {
            suspend(g);
            owner = p.id;
            pending.reset();
            localUntil = 0;
        }
        if (pending && (now >= end || !withinRange(p.pos,catchSite,6.f,3.f))) {
            pending.reset();
            readyAt = now + 600;
        }
        if (input.release) {
            latchedSecondary = false;
            if (pending) {
                pending.reset();
                g.log("[fish-market] pending catch released");
                readyAt = now + 1000;
            }
            if (confirmUntil) { confirmUntil = 0; readyAt = now + 800; }
            prompts.clear(g);
        }
        if (input.inspect) {
            char text[96];
            std::snprintf(text,sizeof text,"Fish inventory   %zu fish   $%lld",cachedCount,cachedTotal);
            g.toast(text);
        }
        if (!p.onFoot || input.release) { suspend(g); return; }
        // Pending catch: only the Keep option can show. Skip the 64-market
        // scan entirely in that window.
        const Market* market = pending ? nullptr : marketAt(p.pos);
        const bool instant = !pending && now < localUntil && withinRange(p.pos,catchSite,3.f,2.f);
        // Sell at a market, or briefly at the catch site right after
        // keeping. No permanent sell-anywhere prompt.
        const bool canSell = !pending && cachedTotal > 0 && (market || instant);
        if (confirmUntil && (!canSell || market != confirmMarket || now >= confirmUntil
                            || !withinRange(p.pos,confirmPosition,2.f,1.5f))) {
            confirmUntil = 0;
            readyAt = now + 500;
        }
        Options options{};
        if (now >= readyAt) {
            if (pending) options = {{Action::keep},pending->price};
            else if (confirmUntil) options = {{Action::confirm,Action::cancel},cachedTotal};
            else if (canSell) options = {{Action::sell},cachedTotal,cachedCount};
        }
        prompts.update(g,options,now);
        // Latch a secondary edge that lands just before readyAt opens;
        // replay it once on the first tick the prompt is live. Primary is
        // never latched (SELL must not bleed into CONFIRM).
        if (input.keep == KeepKey::secondary && !pending && now < readyAt
            && readyAt - now <= 700) {
            latchedSecondary = true;
            latchUntil = readyAt + 400;
        }
        KeepKey effective = input.keep;
        if (latchedSecondary && now >= readyAt) {
            if (effective == KeepKey::none && now <= latchUntil)
                effective = KeepKey::secondary;
            latchedSecondary = false;
        }
        // Fresh edges only (ButtonEdges): held Shift/A never retriggers.
        // Primary Shift/Pad A = first option, secondary Pad X/Space =
        // second option (cancel), or keep on the pending-catch prompt.
        Action action = Action::none;
        if (effective == KeepKey::shift || effective == KeepKey::padA)
            action = options.actions[0];
        else if (effective == KeepKey::secondary)
            action = options.actions[0] == Action::keep ? Action::keep
                   : options.actions[1];
        const bool direct = action != Action::none && effective != KeepKey::none;
        if (direct) prompts.clear(g);
        switch (action) {
        case Action::keep:
            if (!pending) break;
            g.log("[fish-market] keep input=%s", !direct ? "GameUI" :
                  input.keep == KeepKey::shift ? "Shift" :
                  input.keep == KeepKey::secondary ? "secondary" : "Pad A");
            if (!inventory.keep(*pending)) {
                g.toast("Inventory save failed. Fish still pending.");
                readyAt = now + 1200;
                break;
            }
            syncCache();
            g.log("[fish-market] kept %.4f lb. Inventory %zu fish $%lld",
                  pending->weight,cachedCount,cachedTotal);
            pending.reset();
            g.toast("Fish kept");
            readyAt = now + 1700;
            localUntil = now + 20000;
            break;
        case Action::sell:
            if (!canSell) break;
            confirmPosition = p.pos;
            confirmMarket = market;
            confirmUntil = now + 5200;
            readyAt = now + 450;
            g.log("[fish-market] sale requested at %s",market ? market->name : "catch site");
            break;
        case Action::cancel:
            confirmUntil = 0;
            readyAt = now + 900;
            break;
        case Action::confirm:
            if (confirmUntil && canSell) sell(g,p,now);
            break;
        default: break;
        }
    }
    bool active() const { return pending.has_value() || cachedCount; }
    // Pending catch or sale confirmation needs frame-rate ticking;
    // stock in inventory alone does not.
    bool fastTick() const {
        return pending.has_value() || confirmUntil != 0;
    }
    bool worldPrompt() const { return !pending && prompts.visible(); }
};
} // namespace fm
