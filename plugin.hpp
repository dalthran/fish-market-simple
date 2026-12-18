#pragma once
// Plugin loop, separated from the ASI entry point and real input
// devices so the outer loop itself is mock-testable (finding 19):
// startup with stock, failed UI, focus/menu changes, queued catches
// and tracer setup failure all run headlessly in tests.cpp.
#include "session.hpp"
#include <vise/native_tracer.hpp>
#include <algorithm>
#include <functional>

namespace fm {
using Bridge = int(VISE_CALL*)(void*,uint32_t);

struct Plugin {
    Game game{};
    Session session;
    vise_handle_t tick{};
    vise_native_tracer_api_v1 trace{};
    Bridge getUI{};
    CatchQueue catches;
    Time retryUI{}, idleUntil{};
    Time refreshPlayer{}, nextCatchPoll{}, nextMenuCheck{}, nextSessionTick{};
    Time nextHookCheck{}, nextCompactTry{};
    bool nativesReady = false, menuOpen = false;
    std::optional<Player> lastPlayer;
    Entity lastKnownOwner{};  // survives suspend; attributes queued catches
    bool ownsTrace = false, fault = false, hookWarned = false;
    Time nextLockedToast{};

    // Bounded wait hook, injected so tests do not sleep.
    std::function<void(Time)> wait = [](Time ms) { Sleep(static_cast<DWORD>(ms)); };

    bool startTrace(Bridge getTrace) {
        if (!getTrace || !getTrace(&trace,sizeof trace)
            || trace.size < sizeof trace
            || trace.version != VISE_NATIVE_TRACER_API_VERSION || !trace.ctx
            || !trace.is_enabled || !trace.set_enabled || !trace.set_flags
            || !trace.clear_filters || !trace.add_allow
            || !trace.snapshot_recent || !trace.stats) return false;
        if (trace.is_enabled(trace.ctx)) {
            game.log("[fish-market] tracer already in use. Leaving its filters unchanged.");
            return false;
        }
        // Ignore previously retained records without clearing another
        // session's data.
        vise_native_trace_event_v1 latest{};
        if (trace.snapshot_recent(trace.ctx,&latest,1)) catches.initSeq(latest.seq);
        // The tracer is disabled and not ours; taking it over replaces
        // any saved filter configuration (the bridge exposes no way to
        // read it back), so say so instead of doing it silently.
        game.log("[fish-market] taking over disabled native tracer; "
                 "replacing its saved filters/flags with the catch allowlist");
        // Filter order is load-bearing: an empty allowlist records
        // EVERYTHING, so disable before clearing, re-enable only after
        // the allow entry exists. Any failure leaves tracing disabled
        // with filters cleared and no owner (finding 6).
        trace.set_enabled(trace.ctx,0);
        trace.set_flags(trace.ctx,0,1,0,0);  // game-script only, no dedup
        trace.clear_filters(trace.ctx);
        auto failSetup = [&](const char* why) {
            trace.set_enabled(trace.ctx,0);
            trace.clear_filters(trace.ctx);
            ownsTrace = false;
            game.log("[fish-market] tracer setup failed (%s); tracing left disabled",why);
            return false;
        };
        if (trace.add_allow(trace.ctx,caught) != VISE_OK)
            return failSetup("allowlist insertion");
        trace.set_enabled(trace.ctx,1);
        ownsTrace = true;
        // Verify the game hook actually came up, with a bounded wait,
        // instead of reporting success on an inert tracer.
        for (int attempt = 0; attempt < 40; ++attempt) {
            vise_native_trace_stats_v1 stats{};
            trace.stats(trace.ctx,&stats);
            if (stats.enabled && stats.game_hook_active) {
                game.log("[fish-market] allowlist _STAT_FISH_CAUGHT enabled=%u hook=%u",
                         stats.enabled,stats.game_hook_active);
                return true;
            }
            if (attempt + 1 < 40) wait(25);
        }
        return failSetup("game hook did not activate");
    }
    void stopTrace() {
        if (ownsTrace) {
            trace.set_enabled(trace.ctx,0);
            trace.clear_filters(trace.ctx);
            ownsTrace = false;
        }
    }
    // Drain every new event into the queue, in sequence order. Nothing
    // is credited or dropped here; attribution happens when a player
    // is known, so focus/menu/UI state cannot eat a catch (finding 4).
    void drainTrace(Time now, Entity owner, bool ownerKnown) {
        vise_native_trace_event_v1 buf[64]{};
        const uint32_t n = trace.snapshot_recent(trace.ctx,buf,64);
        if (n == 64 && buf[0].seq > catches.cursor() + 1 && catches.cursor() != 0) {
            game.log("[fish-market] tracer snapshot overflow: events before "
                     "seq %llu may have been lost",
                     static_cast<unsigned long long>(buf[0].seq));
            game.toast("Catch queue overflow. Some catches may have been lost.");
        }
        std::sort(buf, buf + n, [](const auto& a, const auto& b) {
            return a.seq < b.seq;
        });
        for (uint32_t i = 0; i < n; ++i) {
            const auto& e = buf[i];
            if (e.source != VISE_NATIVE_TRACE_GAME_SCRIPT || e.hash != caught) {
                // Still advance the cursor past foreign records.
                if (e.seq > catches.cursor()) catches.initSeq(e.seq);
                continue;
            }
            const float weight = e.arg_count >= 4 ? asFloat(e.args[3]) : 0.f;
            switch (catches.push(e.seq,weight,now,owner,ownerKnown)) {
            case CatchQueue::Push::queued: break;
            case CatchQueue::Push::duplicate: break;
            case CatchQueue::Push::invalid:
                game.log("[fish-market] rejected catch event seq %llu: "
                         "implausible weight %.4f",
                         static_cast<unsigned long long>(e.seq),weight);
                break;
            case CatchQueue::Push::overflow:
                game.log("[fish-market] rejected catch event seq %llu: queue full",
                         static_cast<unsigned long long>(e.seq));
                game.toast("Catch queue full. Catch not banked.");
                break;
            }
        }
    }
    bool uiReady(Time now) {
        if (game.ui.group_show) return true;
        if (now < retryUI) return false;
        retryUI = now + 2500;
        vise_gameui_api_v1 table{};
        if (!getUI || !getUI(&table,sizeof table) || !table.available
            || !table.ctx || table.version != VISE_GAMEUI_API_VERSION
            || table.size < offsetof(vise_gameui_api_v1,group_close)
                          + sizeof(table.group_close)
            || !table.group_show || !table.group_close) {
            game.log("[fish-market] waiting for VISE GameUI prompt bridge");
            return false;
        }
        game.ui = table;
        game.log("[fish-market] native GameUI ready");
        return true;
    }
    bool awake(Time now) const {
        return !catches.empty() || session.active() || now >= idleUntil;
    }
    void maybeCompact(Time now) {
        if (!session.inventory.needsCompaction() || now < nextCompactTry) return;
        nextCompactTry = now + 30'000;
        static Game::Clock::time_point next{};
        Game::Timings measure{game,"inventory compaction",next};
        if (session.inventory.compact())
            game.log("[fish-market] inventory journal compacted");
        else if (!session.inventory.ready())
            game.log("[fish-market] inventory compaction locked the "
                     "inventory; sales/banking stopped, file kept: %ls",
                     session.inventory.path().wstring().c_str());
        else
            game.log("[fish-market] inventory compaction failed; journal kept");
    }
    // Credit queued catches to the current player (M1 peek/ack):
    // mismatched-owner events are terminally rejected, unknown-owner
    // events stay quarantined, and matching events are acked only on
    // a durable or uncertain (may-be-on-disk) result. Clean failures
    // stay queued and retry with backoff.
    void processCatches(Time now) {
        if (catches.empty() || !lastPlayer) return;
        if (!session.inventory.ready()) {
            if (now >= nextLockedToast) {
                nextLockedToast = now + 10000;
                game.toast("Inventory locked. Catch held, not banked - see log.");
                game.log("[fish-market] %zu catch(es) held: inventory locked: %ls",
                         catches.size(),
                         session.inventory.path().wstring().c_str());
            }
            return;
        }
        std::vector<QueuedCatch> due;
        for (const auto& e : catches.peekAll()) {
            if (!e.ownerKnown) continue;  // quarantined until expiry
            if (e.owner != lastPlayer->id) {
                game.log("[fish-market] rejected catch seq %llu: character changed",
                         static_cast<unsigned long long>(e.seq));
                game.toast("Catch rejected: character changed.");
                catches.ack(e.seq);
                continue;
            }
            if (now >= e.nextRetryAt) due.push_back(e);
        }
        if (due.empty()) return;
        std::vector<float> weights;
        for (const auto& e : due) weights.push_back(e.weight);
        const auto result = session.catchFishBatch(
            game, *lastPlayer, weights, now, due.front().seenAt);
        for (const auto& e : due) {
            if (result == KeepResult::added
                || result == KeepResult::uncertain)
                catches.ack(e.seq);  // uncertain may be on disk: no replay
            else
                catches.defer(e.seq, now);
        }
    }
    // Tracer health (L2): checked before any idle return so a hook
    // lost during empty-stock idle is reported, not slept through.
    void checkHookHealth(Time now) {
        if (!ownsTrace || now < nextHookCheck) return;
        nextHookCheck = now + 10000;
        vise_native_trace_stats_v1 stats{};
        trace.stats(trace.ctx,&stats);
        if ((!stats.enabled || !stats.game_hook_active) && !hookWarned) {
            hookWarned = true;
            game.log("[fish-market] WARNING tracer enabled=%u hook=%u; "
                     "catches may be missed",
                     stats.enabled,stats.game_hook_active);
            game.toast("Fish catch tracer inactive. Catches may be missed.");
        } else if (stats.enabled && stats.game_hook_active) {
            hookWarned = false;
        }
    }
    void run(Time now, Input input, bool focused) {
        if (fault) return;
        checkHookHealth(now);  // before idle exits (L2)
        auto h = game.host;
        if (!nativesReady) {
            int32_t available{};
            if (h->query_capability(h->ctx,{"natives",7},&available) == VISE_OK
                && available)
                nativesReady = true;
        }
        // Menu state before assigning new events, when due.
        if (focused && now >= nextMenuCheck) {
            nextMenuCheck = now + 250;
            int32_t menu{};
            menuOpen = h->is_menu_open(h->ctx,&menu) != VISE_OK || menu;
        }
        bool refreshedPlayer = false;
        // Tracer snapshot at 20 Hz, independent of focus/menu/UI:
        // events queue up instead of being discarded. When focused,
        // the player is refreshed BEFORE newly observed events are
        // assigned an owner (M1), so a fresh catch after a character
        // switch belongs to the new character; events seen while
        // unfocused/in a menu keep the established owner, and events
        // with no established owner are quarantined.
        if (now >= nextCatchPoll) {
            nextCatchPoll = now + 50;
            Entity owner = lastKnownOwner;
            bool ownerKnown = static_cast<bool>(lastKnownOwner);
            if (focused && !menuOpen && nativesReady) {
                lastPlayer = game.player();
                refreshedPlayer = true;
                refreshPlayer = now + 400;
                if (lastPlayer) {
                    owner = lastPlayer->id;
                    ownerKnown = true;
                    lastKnownOwner = lastPlayer->id;
                } else {
                    owner = {};
                    ownerKnown = false;  // ambiguous: quarantine
                }
            }
            drainTrace(now, owner, ownerKnown);
        }
        const auto expired = catches.expire(now);
        for (const auto& e : expired)
            game.log("[fish-market] rejected catch seq %llu: expired unattributed",
                     static_cast<unsigned long long>(e.seq));
        if (!expired.empty()) {
            uiReady(now);
            game.toast("Unattributed catch expired and was not banked.");
        }
        if (catches.empty() && !session.active() && !input.anyEdge()
            && now < idleUntil) return;
        idleUntil = now + 300;
        if (!nativesReady) {
            idleUntil = now + 1000;
            return;
        }
        // Menu/player state is refreshed immediately on any input edge
        // or queued catch, never served stale to a confirmation;
        // otherwise both are interval checks.
        const bool urgent = !catches.empty() || input.anyEdge()
                         || session.fastTick();
        if (urgent || now >= nextMenuCheck) {
            nextMenuCheck = now + 250;
            int32_t menu{};
            menuOpen = h->is_menu_open(h->ctx,&menu) != VISE_OK || menu;
        }
        if (!focused || menuOpen) {
            lastPlayer.reset();
            session.suspend(game);
            maybeCompact(now);  // disk work while the player is away
            return;
        }
        // Idle with no stock: refresh the character baseline slowly
        // (for catch attribution), compact if wanted, and skip
        // UI/session work entirely.
        const bool idleNoWork = catches.empty() && !session.active()
                             && !input.inspect && !session.confirming();
        if (idleNoWork && now < refreshPlayer && !refreshedPlayer) {
            session.suspend(game);
            maybeCompact(now);
            return;
        }
        if (!refreshedPlayer && (urgent || now >= refreshPlayer)) {
            lastPlayer = game.player();
            refreshPlayer = now + (idleNoWork ? 2000 : 400);
            if (lastPlayer) lastKnownOwner = lastPlayer->id;
        }
        if (!lastPlayer) { session.suspend(game); return; }
        if (idleNoWork) {
            session.suspend(game);
            maybeCompact(now);
            return;
        }
        // Accounting before prompt display: try to acquire the UI for
        // the toast, but a missing bridge must not eat a catch.
        if (!catches.empty()) uiReady(now);
        processCatches(now);
        // Ready gate (M14): a locked inventory stops sales/banking;
        // queued catches are held and reported, never dropped.
        if (!session.inventory.ready()) { session.suspend(game); return; }
        if (!uiReady(now)) { session.suspend(game); return; }
        if (catches.empty() && !session.active() && !input.inspect) {
            session.suspend(game);
            return;
        }
        if (!urgent && now < nextSessionTick) return;
        nextSessionTick = now + 150;
        static Game::Clock::time_point next{};
        Game::Timings measure{game,"session tick",next};
        session.tick(game,*lastPlayer,input,now);
    }
};
} // namespace fm
