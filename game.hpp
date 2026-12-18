#pragma once
#include "inventory.hpp"
#include "markets.hpp"
#include <vise.h>
#include <vise/game_ui.hpp>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <utility>

namespace fm {
using Word = uint64_t;
using Time = ULONGLONG;

// VISE 0.8.0, natives.1.0.2.1.json. Handles and Vec3 each occupy two slots.
enum Native : Word {
    playerPed = 0x6471F11FF69D8A77ull, exists = 0xD1F0E9882BD42914ull,
    dead = 0x18AFB44582A4E077ull, inVehicle = 0xE2DA35F466854298ull,
    coords = 0x6C660BB25792A0F9ull,
    caught = 0x214712413F4F66B0ull,
    viseCash = 0x5649534543415331ull
};

inline float asFloat(Word w) { return std::bit_cast<float>(uint32_t(w)); }
inline Word bits(float v) { return std::bit_cast<uint32_t>(v); }
inline Word xy(Point p) { return bits(p.x) | (bits(p.y) << 32); }
inline bool sane(Point p) {
    return std::abs(p.x) < 32768 && std::abs(p.y) < 32768 && std::abs(p.z) < 2700
        && (p.x != 0 || p.y != 0 || p.z != 0);
}

struct Entity {
    Word lo{}, hi{};
    explicit operator bool() const { return lo || hi; }
    bool operator==(const Entity&) const = default;
};
struct Result {
    vise_status_t status;
    uint32_t count;
    Word first, second;
    bool ok(unsigned n = 1) const { return status == VISE_OK && count >= n; }
    bool yes() const { return ok() && uint32_t(first) != 0; }
    Entity entity() const { return ok(2) ? Entity{first, second} : Entity{}; }
    std::optional<Point> point() const {
        Point p{asFloat(first), asFloat(first >> 32), asFloat(second)};
        if (ok(2) && sane(p)) return p;
        return {};
    }
};
struct Player {
    Entity id{};
    Point pos{};
    bool onFoot = false;
};

struct Game {
    const vise_host_api_v1* host{};
    vise_gameui_api_v1 ui{};

    template<typename... Args> void log(const char* format, Args... args) const {
        char message[512];
        std::snprintf(message, sizeof message, format, args...);
        host->log(host->ctx, VISE_LOG_INFO, {message, std::strlen(message)});
    }
    using Clock = std::chrono::steady_clock;
    // Slow paths only. Rate limit messages so the log cannot become a per-frame cost.
    struct Timings {
        const Game& game;
        const char* label;
        Clock::time_point& next;
        Clock::time_point started = Clock::now();
        ~Timings() {
            auto now = Clock::now();
            if (now < next) return;
            auto us = std::chrono::duration_cast<std::chrono::microseconds>(now-started).count();
            if (us >= 2000) {
                next = now + std::chrono::seconds(5);
                game.log("[fish-market] slow %s %lld us",label,static_cast<long long>(us));
            }
        }
    };
    void toast(const char* message) const {
        log("[fish-market] %s", message);
        uint32_t id{};
        if (ui.notice_show)
            ui.notice_show(ui.ctx, VISE_GAMEUI_NOTICE_TOAST, "", message,
                           0, 2.0f, nullptr, 0, &id);
    }
    Result call(Native name, std::initializer_list<Word> args = {}) const {
        vise_native_ctx_v1 ctx{};
        if (args.size() > VISE_NATIVE_MAX_ARGS) return {VISE_ERR_INVALID_ARG, 0, 0, 0};
        ctx.size = sizeof ctx;
        ctx.arg_count = static_cast<uint32_t>(args.size());
        std::copy(args.begin(), args.end(), ctx.args);
        const auto s = host->invoke_native(host->ctx, name, &ctx);
        return {s, ctx.return_count, ctx.returns[0], ctx.returns[1]};
    }
    std::optional<Cash> wallet(Cash delta) const {
        auto r = call(viseCash, {0x96F2DE61u, Word(delta)});
        if (r.ok() && r.first <= 999999999u) return Cash(r.first);
        return {};
    }
    std::optional<Point> position(Entity h) const {
        return call(coords, {h.lo,h.hi,1}).point();
    }
    std::optional<Player> player() const {
        static Clock::time_point next{};
        Timings measure{*this,"player checks",next};
        const auto h = call(playerPed).entity();
        if (!h || !call(exists, {h.lo,h.hi}).yes()) return {};
        auto p = position(h);
        auto vehicle = call(inVehicle, {h.lo,h.hi,1,0,0});
        auto death = call(dead, {h.lo,h.hi});
        if (!p || !vehicle.ok() || !death.ok()) return {};
        return Player{h,*p,!vehicle.yes() && !death.yes()};
    }

};
} // namespace fm
