#define FM_TEST_FAULTS 1
#include "plugin.hpp"
#include <cassert>
#include <fstream>
#include <iostream>

using namespace fm;
namespace {
bool writeRaw(const fs::path& file, const std::string& data) {
    return replaceFile(file, data);
}
std::string readRaw(const fs::path& file) {
    std::string data;
    assert(readBytes(file, data));
    return data;
}
bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}
bool logged(const std::vector<std::string>& logs, const std::string& needle) {
    for (const auto& line : logs) if (contains(line, needle)) return true;
    return false;
}

// Shared fake host/UI. Invisible inventory: no prop natives may ever
// be called; any unexpected native fails the test.
struct FakeWorld {
    vise_host_api_v1 host{};
    Player player{{13,14},{10,20,5},true};
    int payments = 0, polls = 0, showCount = 0, closeCount = 0;
    Cash balance = 10;
    bool menu = false, showFails = false, closeFails = false;
    vise_status_t closeStatus = VISE_OK;
    std::string a, b;
    std::vector<std::string> logs, toasts;

    static vise_status_t native(void* u, Word hash, vise_native_ctx_v1* c) {
        FakeWorld& f = *static_cast<FakeWorld*>(u);
        const auto* args = c->args;
        auto answer = [&](Word value) {
            c->return_count = 1;
            c->returns[0] = value;
        };
        assert(c->size == sizeof(*c) && c->flags == 0);
        switch (hash) {
        case playerPed:
            c->return_count = 2;
            c->returns[0] = f.player.id.lo;
            c->returns[1] = f.player.id.hi;
            break;
        case exists: answer(args[0] == f.player.id.lo && args[1] == f.player.id.hi); break;
        case dead: case inVehicle: answer(0); break;
        case coords:
            c->return_count = 2;
            c->returns[0] = xy(f.player.pos);
            c->returns[1] = bits(f.player.pos.z);
            break;
        case viseCash:
            assert(c->arg_count == 2 && args[0] == 0x96F2DE61u);
            if (args[1]) ++f.payments;
            f.balance += Cash(args[1]);
            answer(f.balance);
            break;
        default: assert(false && "Unexpected native call (physical prop?)");
        }
        return VISE_OK;
    }
    void initHost() {
        host.ctx = this;
        host.log = [](void* u, vise_log_level_t, vise_str_view_t message) {
            static_cast<FakeWorld*>(u)->logs.emplace_back(message.data, message.len);
        };
        host.invoke_native = native;
        host.query_capability = [](void*, vise_str_view_t, int32_t* out) {
            *out = 1;
            return VISE_OK;
        };
        host.is_menu_open = [](void* u, int32_t* out) {
            *out = static_cast<FakeWorld*>(u)->menu;
            return VISE_OK;
        };
    }
    void initUi(vise_gameui_api_v1& ui) {
        ui.ctx = this;
        ui.group_show = [](void* u, const char* title, const char* const* labels,
                           uint32_t count, uint32_t* id) {
            auto& f = *static_cast<FakeWorld*>(u);
            assert(!*title && count >= 1 && count <= 2 && f.a.empty());
            if (f.showFails) return VISE_ERR_UNAVAILABLE;
            f.a = labels[0];
            f.b = count > 1 ? labels[1] : "";
            *id = 7;
            ++f.showCount;
            return VISE_OK;
        };
        ui.group_poll = [](void* u, uint32_t, int32_t*) {
            ++static_cast<FakeWorld*>(u)->polls;
            assert(false && "group_poll must never be used");
            return VISE_OK;
        };
        ui.group_close = [](void* u, uint32_t id) {
            auto& f = *static_cast<FakeWorld*>(u);
            assert(id == 7);
            if (f.closeFails) return VISE_ERR_INTERNAL;
            if (f.closeStatus != VISE_OK) {
                if (f.closeStatus == VISE_ERR_NOT_FOUND) { f.a.clear(); f.b.clear(); }
                return f.closeStatus;
            }
            f.a.clear();
            f.b.clear();
            ++f.closeCount;
            return VISE_OK;
        };
        ui.notice_show = [](void* u, int32_t, const char*, const char* body,
                            uint64_t, float, const char* const*, uint32_t,
                            uint32_t* id) {
            static_cast<FakeWorld*>(u)->toasts.emplace_back(body);
            *id = 1;
            return VISE_OK;
        };
    }
};

struct Fake : FakeWorld {
    Game g{};
    Session s;
    fs::path dir;
    explicit Fake(const fs::path& path) {
        initHost();
        g.host = &host;
        initUi(g.ui);
        dir = path.parent_path();
        assert(s.inventory.open(path));
        assert(g.player()->id == player.id);
    }
    void tick(Time now, int button = 0, bool release = false) {
        Input input;
        input.release = release;
        input.primary = button == 1;
        input.secondary = button == 2;
        s.tick(g, player, input, now);
        assert(polls == 0);
    }
    // Catch at 1000 auto-banks; sell prompt opens at readyAt=2700.
    void catchFish() {
        s.catchFish(g, player, 1.5245f, 1000);
        assert(s.inventory.count() == 1 && s.inventory.total() == 58);
        tick(1000, 1);
        assert(a.empty() && s.inventory.count() == 1);
        tick(2600);
        assert(a.empty());
    }
};

// Outer-loop harness: real Plugin::run/startTrace against a mock
// tracer, mock UI bridge and mock host (finding 19).
struct FakePlugin : FakeWorld {
    Plugin p;
    bool uiAvailable = true;
    bool tracerEnabled = false, hookActive = true, allowOk = true;
    int hookAfterWaits = 0, waits = 0, clearCount = 0;
    std::vector<int> enabledLog;
    std::vector<vise_native_trace_event_v1> events;
    static FakePlugin* current;

    explicit FakePlugin(const fs::path& inventory) {
        current = this;
        initHost();
        p.game.host = &host;
        p.getUI = [](void* out, uint32_t size) {
            auto& f = *current;
            if (!f.uiAvailable || size < sizeof(vise_gameui_api_v1)) return 0;
            auto& table = *static_cast<vise_gameui_api_v1*>(out);
            table = {};
            table.size = sizeof table;
            table.version = VISE_GAMEUI_API_VERSION;
            table.available = 1;
            f.initUi(table);
            return 1;
        };
        p.wait = [this](Time) {
            if (++waits >= hookAfterWaits) hookActive = true;
        };
        assert(p.session.inventory.open(inventory));
    }
    ~FakePlugin() { if (current == this) current = nullptr; }
    bool startTrace() {
        return p.startTrace([](void* out, uint32_t size) {
            auto& f = *current;
            if (size < sizeof(vise_native_tracer_api_v1)) return 0;
            auto& t = *static_cast<vise_native_tracer_api_v1*>(out);
            t = {};
            t.size = sizeof t;
            t.version = VISE_NATIVE_TRACER_API_VERSION;
            t.ctx = &f;
            t.is_enabled = [](void* u) {
                return uint32_t(static_cast<FakePlugin*>(u)->tracerEnabled);
            };
            t.set_enabled = [](void* u, uint32_t on) {
                auto& self = *static_cast<FakePlugin*>(u);
                self.tracerEnabled = on != 0;
                self.enabledLog.push_back(int(on));
            };
            t.set_flags = [](void*, uint32_t, uint32_t, uint32_t, uint32_t) {};
            t.clear_filters = [](void* u) {
                ++static_cast<FakePlugin*>(u)->clearCount;
            };
            t.add_allow = [](void* u, uint64_t) {
                return static_cast<FakePlugin*>(u)->allowOk
                     ? VISE_OK : VISE_ERR_UNAVAILABLE;
            };
            t.snapshot_recent = [](void* u, vise_native_trace_event_v1* buf,
                                   uint32_t count) {
                auto& self = *static_cast<FakePlugin*>(u);
                const size_t n = std::min<size_t>(count, self.events.size());
                const size_t first = self.events.size() - n;
                for (size_t i = 0; i < n; ++i) buf[i] = self.events[first + i];
                return uint32_t(n);
            };
            t.stats = [](void* u, vise_native_trace_stats_v1* stats) {
                auto& self = *static_cast<FakePlugin*>(u);
                *stats = {};
                stats->enabled = self.tracerEnabled;
                stats->game_hook_active = self.hookActive;
            };
            return 1;
        });
    }
    void addCatch(Word seq, float weight) {
        vise_native_trace_event_v1 e{};
        e.seq = seq;
        e.hash = caught;
        e.source = VISE_NATIVE_TRACE_GAME_SCRIPT;
        e.arg_count = 4;
        e.args[3] = bits(weight);
        events.push_back(e);
    }
    void run(Time now, int button = 0, bool focused = true,
             bool inspect = false) {
        Input input;
        input.primary = button == 1;
        input.secondary = button == 2;
        input.inspect = inspect;
        p.run(now, input, focused);
        assert(polls == 0);
    }
};
FakePlugin* FakePlugin::current = nullptr;

void runOriginal(const fs::path& dir) {
    assert(!quote(NAN) && !quote(500) && quote(1.5876f)->price == 61);
    assert(!marketAt({0,0,0}) && !marketAt({-2143,-5533,25}));
    for (const auto& market : markets) assert(marketAt(market.position));
    const auto saved = dir / L"inventory.txt";
    assert(writeRaw(saved, "#fish-market v2\n1.5876 61\n1.5245 58\n"));
    {
        Fake f(saved);
        assert(f.s.inventory.total() == 119 && f.s.inventory.count() == 2);
        f.tick(1);
        assert(f.a.empty());
        f.player.pos = {-2143.3f,-5533.f,5.9f};
        f.tick(1000);
        assert(f.a == "SELL ALL (2 FISH, $119)");
        f.tick(1300, 1);
        assert(f.payments == 0);
        f.tick(1800);
        assert(f.a == "CONFIRM SALE ($119)" && f.b == "CANCEL");
        f.tick(2100, 2);
        f.tick(3200); f.tick(3500, 1); f.tick(4150);
        f.player.pos = {10,20,5};
        f.tick(4550, 1);
        assert(f.payments == 0 && f.s.inventory.total() == 119);
        f.player.pos = markets[0].position;
        f.tick(5200); f.tick(5600, 1); f.tick(6300); f.tick(6600, 1);
        assert(f.payments == 1 && f.balance == 129);
        // A second writer is refused while the first owns the file.
        Inventory second;
        assert(!second.open(saved)
               && second.error() == OpenError::lockedByOther);
    }
    {
        Inventory loaded;
        assert(loaded.open(saved) && !loaded.count());
    }
    std::cout << "PASS market positions, load $119, cancel, leave area, exact payout, reload\n";
    {
        // Quick CANCEL inside the sell->confirm ready window cancels
        // immediately; a primary press right after cannot sell.
        const auto latchSave = dir / L"latch.txt";
        assert(writeRaw(latchSave, "#fish-market v2\n1.5876 61\n"));
        Fake f(latchSave);
        f.player.pos = markets[0].position;
        f.tick(1000);
        assert(f.a == "SELL ALL (1 FISH, $61)");
        f.tick(1300, 1);          // sale requested, readyAt=1750
        f.tick(1500, 2);          // cancel before confirm renders
        f.tick(1650, 1);          // fresh primary cannot resurrect it
        assert(f.payments == 0 && !f.s.confirming());
        f.tick(2800);
        assert(f.a == "SELL ALL (1 FISH, $61)" && f.payments == 0);
    }
    std::cout << "PASS quick cancel beats following primary\n";
    {
        Fake f(dir / L"auto-sell.txt");
        f.catchFish();
        f.tick(3700);
        assert(f.a == "SELL ALL (1 FISH, $58)" && f.b.empty());
        assert(!fs::exists(f.dir / L"fish-cooler-request.txt")); // no prop IPC
        assert(!fs::exists(f.dir / L"fish-cooler-result.txt"));
        f.tick(3900, 2);
        assert(f.payments == 0 && f.s.inventory.total() == 58);
        f.tick(4200, 1); f.tick(4700);
        assert(f.a == "CONFIRM SALE ($58)" && f.b == "CANCEL");
        f.tick(5000, 1);
        assert(f.payments == 1 && f.balance == 68 && !f.s.inventory.count());
        f.tick(7000);
        assert(f.a.empty());
    }
    std::cout << "PASS catch auto-banks, catch-site sell, no IPC/prop\n";
    {
        Fake f(dir / L"walk-away.txt");
        f.catchFish();
        f.player.pos = {30,20,5};
        f.tick(3700);
        assert(f.a.empty());
        f.player.pos = {10,20,5};
        f.tick(7000);
        assert(f.a == "SELL ALL (1 FISH, $58)");
        f.tick(23000); // localUntil was 21000
        assert(f.a.empty() && f.payments == 0);
        f.player.pos = markets[0].position;
        f.tick(24000);
        assert(f.a == "SELL ALL (1 FISH, $58)");
        f.tick(24300, 1); f.tick(24800); f.tick(25100, 1);
        assert(f.payments == 1 && f.balance == 68);
    }
    std::cout << "PASS walk away/return, instant expiry, market sell\n";
    {
        Fake f(dir / L"discard.txt");
        f.s.catchFish(f.g, f.player, 1.5245f, 1000);
        f.tick(1600); f.tick(1900, 1, true);
        assert(f.a.empty() && f.s.inventory.count() == 1
               && f.s.inventory.total() == 58);
        f.tick(62000);
        assert(f.a.empty() && f.s.inventory.count() == 1);
    }
    std::cout << "PASS release cannot discard auto-banked fish\n";
    {
        Fake f(dir / L"shift.txt");
        ButtonEdges edges{};
        ButtonEdges shifted{true};
        f.s.catchFish(f.g, f.player, 1.1897f, 1000);
        assert(f.s.inventory.total() == 44 && f.s.inventory.count() == 1);
        f.s.tick(f.g, f.player, edges.sample(shifted), 1000);
        f.s.tick(f.g, f.player, edges.sample(shifted), 2800);
        assert(f.a == "SELL ALL (1 FISH, $44)" && f.payments == 0);
        f.s.tick(f.g, f.player, edges.sample(shifted), 2900);
        assert(f.payments == 0 && !f.s.confirming());
        f.s.tick(f.g, f.player, edges.sample({}), 3000);
        f.s.tick(f.g, f.player, edges.sample(shifted), 3100);
        f.tick(3600);
        assert(f.a == "CONFIRM SALE ($44)" && f.b == "CANCEL" && f.payments == 0);
        // Both edges are reported; cancel can outrank primary.
        ButtonEdges both{};
        auto bothInput = both.sample({true,true});
        assert(bothInput.primary && bothInput.secondary);
        assert(edges.sample({false,true}).secondary);
        assert(edges.sample({false,false,false,false,false,false,true}).secondary);
        assert(!edges.sample({false,false,false,false,false,false,false}).secondary);
        assert(!edges.sample({false,false,false,false,false,false,true},true).secondary);
        assert(!edges.sample({false,false,false,false,false,false,true}).secondary);
        edges.sample({});
        assert(edges.sample({false,false,false,false,false,false,true}).secondary);
        assert(!edges.sample({false,false,true},true).primary);
        assert(!edges.sample({false,false,true}).primary);
        edges.sample({});
        assert(edges.sample({false,false,true}).primary);
        // Release + primary together cannot request a sale.
        Fake bothFake(dir / L"both.txt");
        bothFake.catchFish();
        bothFake.tick(2800);
        assert(bothFake.a == "SELL ALL (1 FISH, $58)");
        Input releasePrimary;
        releasePrimary.release = true;
        releasePrimary.primary = true;
        bothFake.s.tick(bothFake.g, bothFake.player, releasePrimary, 2900);
        assert(bothFake.a.empty() && bothFake.payments == 0
               && bothFake.s.inventory.count() == 1);
    }
    std::cout << "PASS held Shift cannot sell, fresh edge confirms, X, pad reconnect, release priority\n";
    {
        const auto file = dir / L"legacy.txt";
        assert(writeRaw(file, "1.5245 58\n"));
        Inventory c;
        assert(c.open(file));
        assert(c.sell([](Cash d) -> std::optional<Cash> {
                   assert(!d); return 999999;
               }) == Sale::full);
        assert(c.total() == 58);
        assert(c.sell([](Cash d) -> std::optional<Cash> {
                   return d ? 10 : 1;
               }) == Sale::uncertain);
        assert(!c.ready() && !c.open(file)
               && c.error() == OpenError::pendingSale);
        assert(writeRaw(file, "1.5245 58\nbroken\n") && !c.open(file));
        assert(!c.open(dir / L"missing" / L"invalid.txt"));
    }
    std::cout << "PASS full wallet, partial payment lock, corrupt data, failed open\n";
}

// Finding 3: no sale without a visible, uncancelled confirmation.
void runFinding3(const fs::path& dir) {
    {
        // group_show always fails: two primary presses sell nothing.
        const auto file = dir / L"f3-noui.txt";
        assert(writeRaw(file, "#fish-market v2\n1.5245 58\n"));
        FakePlugin f(file);
        f.player.pos = markets[0].position;
        f.showFails = true;
        assert(f.startTrace());
        f.run(1000);
        f.run(2800, 1);
        f.run(3300, 1);
        f.run(6000, 1);
        assert(f.payments == 0 && f.p.session.inventory.count() == 1
               && !f.p.session.confirming());
    }
    {
        // Activation delay: a press 100 ms after the prompt appears
        // does nothing; after 200 ms it works.
        const auto file = dir / L"f3-activation.txt";
        assert(writeRaw(file, "#fish-market v2\n1.5245 58\n"));
        Fake f(file);
        f.player.pos = markets[0].position;
        f.tick(1000);
        assert(f.a == "SELL ALL (1 FISH, $58)");
        f.tick(1100, 1);
        assert(!f.s.confirming());
        f.tick(1250, 1);
        assert(f.s.confirming());
        f.tick(1800);
        assert(f.a == "CONFIRM SALE ($58)");
        f.tick(1900, 1);
        assert(f.payments == 0);
        f.tick(2100, 1);
        assert(f.payments == 1);
    }
    {
        // Simultaneous primary+secondary at confirm: cancel wins.
        const auto file = dir / L"f3-simultaneous.txt";
        assert(writeRaw(file, "#fish-market v2\n1.5245 58\n"));
        Fake f(file);
        f.player.pos = markets[0].position;
        f.tick(1000); f.tick(1300, 1); f.tick(1800);
        assert(f.a == "CONFIRM SALE ($58)");
        Input both;
        both.primary = both.secondary = true;
        f.s.tick(f.g, f.player, both, 2100);
        assert(f.payments == 0 && !f.s.confirming()
               && f.s.inventory.count() == 1);
    }
    {
        // Prompt close failure aborts the confirm press.
        const auto file = dir / L"f3-close.txt";
        assert(writeRaw(file, "#fish-market v2\n1.5245 58\n"));
        Fake f(file);
        f.player.pos = markets[0].position;
        f.tick(1000); f.tick(1300, 1); f.tick(1800);
        f.closeFails = true;
        f.tick(2100, 1);
        assert(f.payments == 0 && !f.s.confirming());
        f.closeFails = false;
        f.tick(3200);
        assert(f.a == "SELL ALL (1 FISH, $58)" && f.payments == 0);
    }
    {
        // Menu opening on the confirm tick is seen immediately.
        const auto file = dir / L"f3-menu.txt";
        assert(writeRaw(file, "#fish-market v2\n1.5245 58\n"));
        FakePlugin f(file);
        f.player.pos = markets[0].position;
        assert(f.startTrace());
        f.run(1000); f.run(1300, 1); f.run(1800);
        assert(f.a == "CONFIRM SALE ($58)");
        f.menu = true;
        f.run(2100, 1);
        assert(f.payments == 0 && f.p.session.inventory.count() == 1);
    }
    {
        // Balance change between quote and confirm aborts the sale.
        const auto file = dir / L"f3-quote.txt";
        assert(writeRaw(file, "#fish-market v2\n1.5876 61\n1.5245 58\n"));
        Fake f(file);
        f.player.pos = markets[0].position;
        f.tick(1000); f.tick(1300, 1); f.tick(1800);
        assert(f.a == "CONFIRM SALE ($119)");
        f.balance = 999950;  // only $50 of room now
        f.tick(2100, 1);
        assert(f.payments == 0 && f.s.inventory.total() == 119
               && logged(f.logs, "quote changed"));
    }
    std::cout << "PASS finding 3: visible prompt, activation, cancel priority, "
                 "close/menu/quote rechecks\n";
}

// Finding 4: catch events queue instead of being silently lost.
void runFinding4(const fs::path& dir) {
    {
        CatchQueue q;
        q.initSeq(10);
        assert(q.push(10, 1.5f, 0, {13,14}, true) == CatchQueue::Push::duplicate);
        assert(q.push(11, 1.5f, 0, {13,14}, true) == CatchQueue::Push::queued);
        assert(q.push(11, 1.5f, 0, {13,14}, true) == CatchQueue::Push::duplicate);
        assert(q.push(12, -1.f, 0, {13,14}, true) == CatchQueue::Push::invalid);
        // Attributed events never expire; unknown-owner ones do (M1).
        assert(q.expire(CatchQueue::maxAgeMs + 1).empty());
        assert(q.size() == 1);
        CatchQueue unknown;
        assert(unknown.push(1, 1.5f, 0, {}, false) == CatchQueue::Push::queued);
        assert(unknown.expire(CatchQueue::maxAgeMs + 1).size() == 1);
        // Peek/ack/defer: peek is non-destructive, defer backs off.
        assert(q.peekAll().size() == 1 && q.size() == 1);
        q.defer(11, 1000);
        assert(q.peekAll()[0].nextRetryAt == 2000);
        q.ack(11);
        assert(q.empty());
        CatchQueue big;
        for (Word seq = 1; seq <= CatchQueue::capacity; ++seq)
            assert(big.push(seq, 1.5f, 0, {}, false) == CatchQueue::Push::queued);
        assert(big.push(9999, 1.5f, 0, {}, false) == CatchQueue::Push::overflow);
    }
    {
        // Two catches in one poll bank as two fish.
        FakePlugin f(dir / L"f4-batch.txt");
        assert(f.startTrace());
        f.run(0);
        f.addCatch(1, 1.5245f);
        f.addCatch(2, 1.5876f);
        f.run(100);
        assert(f.p.session.inventory.count() == 2
               && f.p.session.inventory.total() == 119);
        f.run(200);  // snapshot repeats: dedup, no double-bank
        assert(f.p.session.inventory.count() == 2);
    }
    {
        // Catch while unfocused banks when focus returns, same player.
        FakePlugin f(dir / L"f4-focus.txt");
        assert(f.startTrace());
        f.run(0);
        f.addCatch(1, 1.5245f);
        f.run(100, 0, false);
        assert(f.p.session.inventory.count() == 0);
        f.run(200, 0, false);
        f.run(300);
        assert(f.p.session.inventory.count() == 1);
    }
    {
        // Catch while the menu is open banks after it closes.
        FakePlugin f(dir / L"f4-menu.txt");
        assert(f.startTrace());
        f.run(0);
        f.addCatch(1, 1.5245f);
        f.menu = true;
        f.run(100);
        assert(f.p.session.inventory.count() == 0);
        f.menu = false;
        f.run(200);
        assert(f.p.session.inventory.count() == 1);
    }
    {
        // Character change: the queued catch is rejected, not credited
        // to the new character, and the rejection is logged.
        FakePlugin f(dir / L"f4-owner.txt");
        assert(f.startTrace());
        f.run(0);
        f.addCatch(1, 1.5245f);
        f.run(100, 0, false);
        f.player.id = {99,100};
        f.run(200);
        assert(f.p.session.inventory.count() == 0
               && logged(f.logs, "character changed"));
    }
    {
        // UI bridge missing: accounting still happens.
        FakePlugin f(dir / L"f4-noui.txt");
        f.uiAvailable = false;
        assert(f.startTrace());
        f.run(0);
        f.addCatch(1, 1.5245f);
        f.run(100);
        assert(f.p.session.inventory.count() == 1);
        f.uiAvailable = true;
        f.player.pos = markets[0].position;
        f.run(5000);
        assert(f.a == "SELL ALL (1 FISH, $58)");
    }
    {
        // Unknown owner (never established, unfocused): quarantined,
        // expires with log + toast, never credited to a later player.
        FakePlugin f(dir / L"f4-expire.txt");
        assert(f.startTrace());
        f.addCatch(1, 1.5245f);
        f.run(100, 0, false);
        assert(f.p.catches.size() == 1);
        f.run(100 + CatchQueue::maxAgeMs + 1000, 0, false);
        assert(logged(f.logs, "expired unattributed"));
        assert(logged(f.logs, "Unattributed catch expired"));
        f.run(100 + CatchQueue::maxAgeMs + 2000);
        assert(f.p.session.inventory.count() == 0);
    }
    {
        // Attributed catch retained through a long pause banks once.
        FakePlugin f(dir / L"f4-longpause.txt");
        assert(f.startTrace());
        f.run(0);
        f.addCatch(1, 1.5245f);
        f.run(100, 0, false);
        f.run(100 + CatchQueue::maxAgeMs + 60000, 0, false);
        assert(f.p.catches.size() == 1);
        f.run(100 + CatchQueue::maxAgeMs + 61000);
        assert(f.p.session.inventory.count() == 1);
    }
    {
        // Snapshot window overflow is reported, survivors still bank.
        FakePlugin f(dir / L"f4-overflow.txt");
        f.addCatch(1, 1.5245f);
        assert(f.startTrace());  // baseline seq = 1
        f.run(0);
        for (Word seq = 10; seq < 80; ++seq) f.addCatch(seq, 1.5245f);
        f.run(100);
        assert(logged(f.logs, "snapshot overflow"));
        assert(f.p.session.inventory.count() == 64);
    }
    std::cout << "PASS finding 4: catch queue dedup/expiry/batch/focus/menu/owner/UI\n";
}

// Finding 5: saved stock is visible after restart with no new catch
// and no inspection input, through the outer plugin loop.
void runFinding5(const fs::path& dir) {
    const auto file = dir / L"f5-restart.txt";
    assert(writeRaw(file, "#fish-market v2\n1.5876 61\n1.5245 58\n"));
    FakePlugin f(file);
    assert(f.p.session.active());
    f.player.pos = markets[0].position;
    assert(f.startTrace());
    for (Time now = 0; now <= 2000; now += 100) f.run(now);
    assert(f.a == "SELL ALL (2 FISH, $119)");
    {
        // Inspect with empty stock still answers through the loop.
        FakePlugin empty(dir / L"f5-inspect.txt");
        assert(empty.startTrace());
        empty.run(0, 0, true, true);
        assert(logged(empty.logs, "Fish inventory   0 fish   $0"));
    }
    std::cout << "PASS finding 5: restart stock prompts through outer loop\n";
}

// Finding 6: tracer setup failure never leaves broad tracing on.
void runFinding6(const fs::path& dir) {
    {
        FakePlugin f(dir / L"f6-allow.txt");
        f.allowOk = false;
        assert(!f.startTrace());
        assert(!f.tracerEnabled && !f.p.ownsTrace && f.clearCount >= 1);
    }
    {
        FakePlugin f(dir / L"f6-hook.txt");
        f.hookActive = false;
        f.hookAfterWaits = 9999;
        assert(!f.startTrace());
        assert(!f.tracerEnabled && !f.p.ownsTrace && f.waits == 39);
    }
    {
        FakePlugin f(dir / L"f6-delayed-hook.txt");
        f.hookActive = false;
        f.hookAfterWaits = 3;
        assert(f.startTrace());
        assert(f.tracerEnabled && f.p.ownsTrace);
        f.p.stopTrace();
        assert(!f.tracerEnabled && !f.p.ownsTrace);
    }
    {
        // Already in use: filters are left completely alone.
        FakePlugin f(dir / L"f6-inuse.txt");
        f.tracerEnabled = true;
        assert(!f.startTrace());
        assert(f.tracerEnabled && f.clearCount == 0 && f.enabledLog.empty());
    }
    std::cout << "PASS finding 6: tracer failure cleanup, hook verification, in-use refusal\n";
}

// Finding 12: catches append; prompts are not recreated on a timer.
void runFinding12(const fs::path& dir) {
    {
        const auto file = dir / L"f12-journal.txt";
        {
            Inventory inv;
            assert(inv.open(file));
            const auto before = readRaw(file);
            assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
            const auto after = readRaw(file);
            assert(after.rfind(before, 0) == 0);  // pure append
            assert(contains(after, "+ 1.5245 58 "));
            const auto sizeBefore = after.size();
            assert(inv.keepMany({*quote(1.5f), *quote(1.5f), *quote(1.5f)})
                   == KeepResult::added);
            assert(readRaw(file).size() - sizeBefore < 3 * 24);
            assert(inv.count() == 4);
        }
        Inventory reloaded;
        assert(reloaded.open(file) && reloaded.count() == 4);
    }
    {
        // A large stock still appends O(1) bytes per catch.
        const auto file = dir / L"f12-large.txt";
        std::vector<Fish> stock(5000, {1.5245f, 58});
        assert(writeRaw(file, snapshotText(stock, 5000 * 58)));
        Inventory inv;
        assert(inv.open(file) && inv.count() == 5000);
        const auto sizeBefore = readRaw(file).size();
        assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
        assert(readRaw(file).size() - sizeBefore < 24);
    }
    {
        // Unchanged market prompt is shown once, not every 20 s.
        const auto file = dir / L"f12-prompt.txt";
        assert(writeRaw(file, "#fish-market v2\n1.5245 58\n"));
        Fake f(file);
        f.player.pos = markets[0].position;
        for (Time now = 1000; now <= 61000; now += 1000) f.tick(now);
        assert(f.showCount == 1 && f.a == "SELL ALL (1 FISH, $58)");
    }
    {
        // Journal compaction happens while suspended, off the sale tick.
        const auto file = dir / L"f12-compact.txt";
        FakePlugin f(file);
        std::vector<Fish> many(300, {1.5245f, 58});
        assert(f.p.session.inventory.keepMany(many) == KeepResult::added);
        assert(f.p.session.inventory.needsCompaction());
        assert(f.startTrace());
        f.run(1000, 0, false);  // unfocused: compaction slot
        assert(!f.p.session.inventory.needsCompaction());
        const auto text = readRaw(file);
        assert(contains(text, "#snapshot 300 17400 "));
        assert(!contains(text, "\n+ "));
    }
    {
        // Repeated keep/sell cycles replay correctly from the journal.
        const auto file = dir / L"f12-cycles.txt";
        Cash balance = 0;
        auto wallet = [&](Cash d) -> std::optional<Cash> {
            balance += d;
            return balance;
        };
        {
            Inventory inv;
            assert(inv.open(file));
            for (int cycle = 0; cycle < 3; ++cycle) {
                assert(inv.keepMany({*quote(1.5245f), *quote(1.5876f)})
                       == KeepResult::added);
                assert(inv.sellBatch({1, cycle == 1 ? 61 : 58}, wallet) == Sale::paid);
            }
            assert(inv.count() == 3 && inv.total() == 180);
        }
        Inventory reloaded;
        assert(reloaded.open(file) && reloaded.count() == 3
               && reloaded.total() == 180);
    }
    std::cout << "PASS finding 12: journal append, no prompt refresh, idle compaction\n";
}

// Finding 13: exclusive ownership, unique temps, external-change check.
void runFinding13(const fs::path& dir) {
    {
        const auto file = dir / L"f13-lock.txt";
        {
            Inventory first;
            assert(first.open(file));
            assert(first.keep(*quote(1.5245f)) == KeepResult::added);
            Inventory second;
            assert(!second.open(file)
                   && second.error() == OpenError::lockedByOther);
            assert(second.count() == 0);
        }
        Inventory after;
        assert(after.open(file) && after.count() == 1);
    }
    {
        const auto file = dir / L"f13-temp.txt";
        assert(uniqueTempPath(file) != uniqueTempPath(file));
        assert(replaceFile(file, "x\n"));
        for (const auto& item : fs::directory_iterator(dir))
            assert(!contains(item.path().filename().string(), ".tmp-"));
    }
    {
        // A writer ignoring the lock is either denied by the pinned
        // share-read handle or caught by the digest check (H5).
        const auto file = dir / L"f13-external.txt";
        Inventory inv;
        assert(inv.open(file));
        assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
        const auto before = readRaw(file);
        {
            std::ofstream out(file, std::ios::binary | std::ios::app);
            out << "+ 1.5245 58 deadbeef\n";
        }
        if (readRaw(file) == before) {
            assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
            assert(inv.count() == 2 && inv.ready());
        } else {
            assert(inv.keep(*quote(1.5245f)) == KeepResult::uncertain);
            assert(!inv.ready());
        }
    }
    std::cout << "PASS finding 13: lock ownership, unique temps, external change\n";
}

// Finding 14: oversized stock sells in confirmed batches.
void runFinding14(const fs::path& dir) {
    {
        const auto file = dir / L"f14-batch.txt";
        Inventory inv;
        assert(inv.open(file));
        std::vector<Fish> big(5, {499.f, 202690});
        assert(inv.keepMany(big) == KeepResult::added);
        assert(inv.total() == 1013450);
        const Batch batch = inv.batchFor(walletLimit);
        assert(batch.count == 4 && batch.amount == 810760);
        Cash balance = 0;
        assert(inv.sellBatch(batch, [&](Cash d) -> std::optional<Cash> {
                   balance += d;
                   return balance;
               }) == Sale::paid);
        assert(balance == 810760 && inv.count() == 1
               && inv.total() == 202690);
        // The remainder sells once the wallet has room again.
        balance = 0;
        assert(inv.sell([&](Cash d) -> std::optional<Cash> {
                   balance += d;
                   return balance;
               }) == Sale::paid);
        assert(!inv.count());
    }
    {
        const auto file = dir / L"f14-prompt.txt";
        {
            Inventory inv;
            assert(inv.open(file));
            assert(inv.keepMany(std::vector<Fish>(5, {499.f, 202690}))
                   == KeepResult::added);
        }
        Fake f(file);
        f.balance = 0;
        f.player.pos = markets[0].position;
        f.tick(1000);
        assert(f.a == "SELL 4 OF 5 FISH ($810760)");
        f.tick(1300, 1);
        f.tick(1800);
        assert(f.a == "CONFIRM SALE (4 FISH, $810760, 1 KEPT)");
        f.tick(2100, 1);
        assert(f.payments == 1 && f.balance == 810760
               && f.s.inventory.count() == 1);
        assert(logged(f.logs, "(1 kept)"));
        // The sale moved the wallet, so the next quote (inside the
        // 2 s balance-cache window) must re-read it: the remaining
        // fish no longer fits and the prompt must say so, not offer
        // a sale the wallet cannot take.
        f.tick(3600);
        assert(contains(f.a, "OLDEST FISH $202690"));
        assert(contains(f.a, "NEED $13450 MORE ROOM"));
    }
    std::cout << "PASS finding 14: batch sale quotes, pays prefix, keeps remainder\n";
}

// Finding 15: truncation/corruption detection and explicit migration.
void runFinding15(const fs::path& dir) {
    {
        const auto file = dir / L"f15-zero.txt";
        assert(writeRaw(file, ""));
        Inventory inv;
        assert(!inv.open(file) && inv.error() == OpenError::corrupt);
        assert(readRaw(file).empty());  // preserved, not overwritten
    }
    {
        const auto file = dir / L"f15-truncated.txt";
        assert(writeRaw(file, "1.5245 5"));  // cut-off row, no newline
        Inventory inv;
        assert(!inv.open(file));
        assert(writeRaw(file, "1.5245 58\n1.58"));
        assert(!inv.open(file));
    }
    {
        // v3 checksum catches a same-size price edit.
        const auto file = dir / L"f15-tamper.txt";
        {
            Inventory inv;
            assert(inv.open(file));
            assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
        }
        auto text = readRaw(file);
        const auto at = text.find("+ 1.5245 58");
        assert(at != std::string::npos);
        text[at + 10] = '9';
        assert(writeRaw(file, text));
        Inventory inv;
        assert(!inv.open(file) && inv.error() == OpenError::corrupt);
    }
    {
        // Torn partial append: never truncated, open refused, bytes
        // preserved exactly (H6).
        const auto file = dir / L"f15-torn.txt";
        std::string original;
        {
            Inventory inv;
            assert(inv.open(file));
            assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
            original = readRaw(file) + "+ 1.58";
        }
        {
            std::ofstream out(file, std::ios::binary | std::ios::app);
            out << "+ 1.58";
        }
        Inventory inv;
        assert(!inv.open(file) && inv.error() == OpenError::corrupt);
        assert(readRaw(file) == original);
    }
    {
        // Legacy format migrates with backup; old price is not repriced.
        const auto file = dir / L"f15-legacy-format.txt";
        assert(writeRaw(file, "1.5245 999\n"));
        {
            Inventory inv;
            assert(inv.open(file) && inv.total() == 999);
            assert(contains(inv.openNote(), "migrated"));
        }
        assert(presence(fs::path(file.wstring() + L".bak")) == Presence::present);
        assert(readRaw(fs::path(file.wstring() + L".bak")) == "1.5245 999\n");
        assert(readRaw(file).rfind("#fish-market v3", 0) == 0);
    }
    {
        // Selector: errors are not absence; both-present keeps current.
        const auto parent = dir / L"f15-select";
        assert(selectInventory(parent, Presence::error, Presence::absent).choice
               == InventoryChoice::error);
        assert(selectInventory(parent, Presence::absent, Presence::error).choice
               == InventoryChoice::error);
        auto both = selectInventory(parent, Presence::present, Presence::present);
        assert(both.choice == InventoryChoice::current && both.legacyIgnored);
        assert(selectInventory(parent, Presence::absent, Presence::present).choice
               == InventoryChoice::migrateLegacy);
        assert(selectInventory(parent, Presence::absent, Presence::absent).choice
               == InventoryChoice::current);
        // Retired legacy never migrates again (L3).
        auto retired = selectInventory(parent, Presence::absent,
                                       Presence::present, true);
        assert(retired.choice == InventoryChoice::current && retired.legacyIgnored);
    }
    {
        // Legacy filename migration: backup + rename, no reactivation.
        const auto parent = dir / L"f15-migrate";
        fs::create_directory(parent);
        const auto legacy = parent / L"fish-cooler.txt";
        assert(writeRaw(legacy, "1.5245 58\n1.5876 61\n"));
        auto selection = selectInventory(parent);
        assert(selection.choice == InventoryChoice::migrateLegacy);
        std::string note;
        assert(migrateLegacyFile(selection.legacy, selection.path, note));
        assert(presence(legacy) == Presence::absent);
        assert(presence(fs::path(legacy.wstring() + L".bak")) == Presence::present);
        {
            Inventory inv;
            assert(inv.open(selection.path) && inv.total() == 119);
        }
        fs::remove(selection.path);
        assert(selectInventory(parent).choice == InventoryChoice::current);
        assert(presence(legacy) == Presence::absent);
    }
    std::cout << "PASS finding 15: zero-byte/truncated/tamper/torn, migration + backup\n";
}

// Finding 18: feedback distinguishes clean failure from uncertainty.
void runFinding18(const fs::path& dir) {
    {
        const auto file = dir / L"f18-clean.txt";
        Inventory inv;
        assert(inv.open(file));
        inv.faults.failAppendBeforeWrite = true;
        assert(inv.keep(*quote(1.5245f)) == KeepResult::failedClean);
        assert(inv.count() == 0 && inv.ready());
        inv.faults.failAppendAfterWrite = true;  // written, then rolled back
        assert(inv.keep(*quote(1.5245f)) == KeepResult::failedClean);
        assert(inv.count() == 0 && inv.ready());
        assert(!contains(readRaw(file), "+ 1.5245"));
        assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
    }
    {
        const auto file = dir / L"f18-uncertain.txt";
        {
            Inventory inv;
            assert(inv.open(file));
            inv.faults.failAppendAfterWrite = true;
            inv.faults.failRollback = true;
            assert(inv.keep(*quote(1.5245f)) == KeepResult::uncertain);
            assert(!inv.ready() && inv.count() == 1);
        }
        Inventory reloaded;  // restart reconciles from disk
        assert(reloaded.open(file) && reloaded.count() == 1);
    }
    {
        // Session toast wording matches the disk outcome.
        Fake f(dir / L"f18-toast.txt");
        f.s.inventory.faults.failAppendBeforeWrite = true;
        f.s.catchFish(f.g, f.player, 1.5245f, 1000);
        assert(logged(f.logs, "Fish not added"));
        f.s.inventory.faults.failAppendAfterWrite = true;
        f.s.inventory.faults.failRollback = true;
        f.s.catchFish(f.g, f.player, 1.5245f, 3000);
        assert(logged(f.logs, "save uncertain"));
    }
    {
        // Sale journal failure before credit: no sale, fish kept.
        const auto file = dir / L"f18-sale-clean.txt";
        Inventory inv;
        assert(inv.open(file));
        assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
        Cash balance = 0;
        inv.faults.failAppendBeforeWrite = true;
        assert(inv.sell([&](Cash d) -> std::optional<Cash> {
                   balance += d; return balance;
               }) == Sale::diskError);
        assert(balance == 0 && inv.count() == 1 && inv.ready());
    }
    {
        // Commit record fails once: retry succeeds, sale completes.
        const auto file = dir / L"f18-commit-retry.txt";
        {
            Inventory inv;
            assert(inv.open(file));
            assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
            Cash balance = 0;
            inv.faults.failCommitOnce = true;
            assert(inv.sell([&](Cash d) -> std::optional<Cash> {
                       balance += d; return balance;
                   }) == Sale::paid);
            assert(balance == 58 && !inv.count() && inv.ready());
        }
        Inventory reloaded;
        assert(reloaded.open(file) && !reloaded.count());
    }
    {
        // Commit record cannot be saved: paid but locked for review,
        // and a restart refuses to replay it.
        const auto file = dir / L"f18-paid-unrecorded.txt";
        {
            Inventory inv;
            assert(inv.open(file));
            assert(inv.keep(*quote(1.5245f)) == KeepResult::added);
            Cash balance = 0;
            inv.faults.failCommitAppend = true;
            assert(inv.sell([&](Cash d) -> std::optional<Cash> {
                       balance += d; return balance;
                   }) == Sale::paidUnrecorded);
            assert(balance == 58 && !inv.count() && !inv.ready());
        }
        Inventory reloaded;
        assert(!reloaded.open(file)
               && reloaded.error() == OpenError::pendingSale);
    }
    {
        // Snapshot verify failure locks; the file itself recovers on
        // restart because compaction is stock-preserving.
        const auto file = dir / L"f18-verify.txt";
        {
            Inventory inv;
            assert(inv.open(file));
            assert(inv.keepMany(std::vector<Fish>(300, {1.5245f, 58}))
                   == KeepResult::added);
            inv.faults.failVerify = true;
            assert(!inv.compact() && !inv.ready());
        }
        Inventory reloaded;
        assert(reloaded.open(file) && reloaded.count() == 300);
    }
    std::cout << "PASS finding 18: clean vs uncertain keep/sale feedback + recovery\n";
}

// Audit R2 fixes: H4-H6, M1, M13-M15, L2-L4, N-F1/N-F2.
void runAudit(const fs::path& dir) {
    // H4: group disappears before confirm -> no payment, fresh intent.
    {
        const auto file = dir / L"h4-gone.txt";
        assert(writeRaw(file, "#fish-market v2\n1.5245 58\n"));
        Fake f(file);
        f.player.pos = markets[0].position;
        f.tick(1000); f.tick(1300, 1); f.tick(1800);
        assert(f.a == "CONFIRM SALE ($58)");
        f.closeStatus = VISE_ERR_NOT_FOUND;
        f.tick(2100, 1);
        assert(f.payments == 0 && f.s.inventory.count() == 1
               && !f.s.confirming());
        f.closeStatus = VISE_OK;
        f.tick(3200);
        assert(f.a == "SELL ALL (1 FISH, $58)" && f.payments == 0);
        // Same at the sell press itself.
        f.closeStatus = VISE_ERR_NOT_FOUND;
        f.tick(3500, 1);
        assert(!f.s.confirming() && f.payments == 0);
    }
    std::cout << "PASS H4 consume requires group_close OK\n";
    // H5: same-size substitution / reordered same-total stock.
    {
        const auto file = dir / L"h5-samesize.txt";
        Inventory inv;
        assert(inv.open(file));
        assert(inv.keep({1.5245f, 58}) == KeepResult::added);
        const auto alt = snapshotText({}, 0) + journalRecord("+ 1.5245 59");
        assert(readRaw(file).size() == alt.size());
        Cash balance = 0;
        auto wallet = [&](Cash d) -> std::optional<Cash> {
            balance += d; return balance;
        };
        if (!writeRaw(file, alt)) {
            // Pinned share-read handle denied replacement; sale of the
            // real stock still works exactly once.
            assert(inv.sell(wallet) == Sale::paid && balance == 58);
        } else {
            assert(inv.sell(wallet) != Sale::paid && balance == 0);
            assert(!inv.ready());
        }
    }
    {
        const auto file = dir / L"h5-reorder.txt";
        Inventory inv;
        assert(inv.open(file));
        assert(inv.keepMany({{1.5245f, 58}, {1.5876f, 61}}) == KeepResult::added);
        const auto alt = snapshotText({{1.5876f, 61}, {1.5245f, 58}}, 119);
        Cash balance = 0;
        if (writeRaw(file, alt)) {
            // Compaction must not accept count+sum-equal foreign stock.
            std::vector<Fish> many(300, {1.5245f, 58});
            assert(inv.keepMany(many) == KeepResult::uncertain);
            assert(!inv.ready() && balance == 0);
        }
    }
    std::cout << "PASS H5 pinned handle + digest, no stale credit\n";
    // H6: complete catch missing only newline recovers once, backed up.
    {
        const auto file = dir / L"h6-tail.txt";
        const std::string original = snapshotText({}, 0)
            + journalRecord("+ 1.5245 58").substr(
                  0, journalRecord("+ 1.5245 58").size() - 1);
        assert(writeRaw(file, original));
        {
            Inventory inv;
            assert(inv.open(file) && inv.count() == 1 && inv.total() == 58);
            assert(contains(inv.openNote(), "recovered"));
            // Journal accounting must match the bytes on disk exactly:
            // one record, including its recovered newline.
            assert(inv.journalEntryCount() == 1);
            assert(inv.journalByteCount()
                   == journalRecord("+ 1.5245 58").size());
        }
        assert(readRaw(fs::path(file.wstring() + L".bak")) == original);
        Inventory again;
        assert(again.open(file) && again.count() == 1);  // exactly once
    }
    // H6: partial / bad-CRC / torn S / torn C preserved, never truncated.
    for (const char* tail : {"+ 1.58", "+ 1.5245 58 deadbeef",
                             "S 0 58 1", "C 58 1"}) {
        static int n = 0;
        const auto file = dir / (L"h6-bad" + std::to_wstring(++n) + L".txt");
        std::string data = snapshotText({{1.5245f, 58}}, 58);
        if (std::string(tail).rfind("C ", 0) == 0)
            data += journalRecord("S 0 58 1");
        data += tail;
        assert(writeRaw(file, data));
        Inventory inv;
        assert(!inv.open(file));
        assert(readRaw(file) == data);
    }
    std::cout << "PASS H6 tail recovery with backup, no truncation\n";
    // M1: fresh catch after switch banks; clean failure retries.
    {
        FakePlugin f(dir / L"m1-switch.txt");
        assert(f.startTrace());
        f.run(1000);
        f.player.id = {99, 100};
        f.addCatch(1, 1.5245f);
        f.run(1100);
        assert(f.p.session.inventory.count() == 1);
    }
    {
        FakePlugin f(dir / L"m1-retry.txt");
        assert(f.startTrace());
        f.run(1000);
        f.p.session.inventory.faults.failAppendBeforeWrite = true;
        f.addCatch(1, 1.5245f);
        f.run(1100);
        assert(f.p.session.inventory.count() == 0 && f.p.catches.size() == 1);
        f.run(1500);  // backoff: not yet
        assert(f.p.session.inventory.count() == 0);
        f.run(2100);  // 1 s retry succeeds exactly once
        assert(f.p.session.inventory.count() == 1 && f.p.catches.empty());
        f.run(5200);
        assert(f.p.session.inventory.count() == 1);
    }
    std::cout << "PASS M1 peek/ack, switch attribution, clean retry\n";
    // M13: deferred compaction, journal-only trigger.
    {
        const auto file = dir / L"m13-defer.txt";
        Inventory inv;
        assert(inv.open(file));
        assert(inv.keepMany(std::vector<Fish>(9999, {1.5245f, 58}))
               == KeepResult::added);
        assert(inv.keep({1.5245f, 58}) == KeepResult::added);
        assert(inv.needsCompaction());  // scheduled, not done inline
        assert(contains(readRaw(file), "\n+ "));
        assert(inv.compact() && !inv.needsCompaction());
    }
    {
        const auto file = dir / L"m13-large.txt";
        assert(writeRaw(file, snapshotText(
            std::vector<Fish>(50000, {1.5245f, 58}), 50000 * 58)));
        Inventory inv;
        assert(inv.open(file) && !inv.needsCompaction());
        assert(inv.keep({1.5245f, 58}) == KeepResult::added);
        assert(!inv.needsCompaction());  // snapshot bytes don't trigger
    }
    std::cout << "PASS M13 deferred journal-only compaction\n";
    // M14: startup compaction verification failure fails open.
    {
        const auto file = dir / L"m14-ready.txt";
        std::string data = snapshotText({}, 0);
        for (int i = 0; i < 256; ++i) data += journalRecord("+ 1.5245 58");
        assert(writeRaw(file, data));
        {
            Inventory inv;
            inv.faults.failVerify = true;
            assert(!inv.open(file) && !inv.ready());
        }
        Inventory reloaded;  // lock released, validated copy opens
        assert(reloaded.open(file) && reloaded.ready()
               && reloaded.count() == 256);
    }
    std::cout << "PASS M14 ready gate after startup maintenance\n";
    // L2: hook lost during empty-stock idle is reported.
    {
        FakePlugin f(dir / L"l2-idle.txt");
        assert(f.startTrace());
        f.run(1000);
        f.hookActive = false;
        for (int i = 2; i < 32; ++i) f.run(i * 1000);
        assert(logged(f.logs, "WARNING tracer"));
    }
    std::cout << "PASS L2 health check before idle\n";
    // L3/N-F1: persisted retirement, lock before migration.
    {
        const auto parent = dir / L"l3-both";
        fs::create_directory(parent);
        assert(writeRaw(parent / L"fish-cooler.txt", "1.5245 58\n"));
        assert(writeRaw(parent / L"fish-inventory.txt", snapshotText({}, 0)));
        {
            Inventory inv;
            assert(inv.openFromDirectory(parent) && inv.count() == 0);
            assert(inv.legacyIgnored());
            // Second copy is refused by the lock before any migration.
            Inventory second;
            assert(!second.openFromDirectory(parent)
                   && second.error() == OpenError::lockedByOther);
        }
        assert(presence(migrationMarkerPath(parent)) == Presence::present);
        fs::remove(parent / L"fish-inventory.txt");
        Inventory reopened;  // legacy stock must not resurrect
        assert(reopened.openFromDirectory(parent) && reopened.count() == 0);
        assert(readRaw(parent / L"fish-cooler.txt") == "1.5245 58\n");
    }
    {
        const auto parent = dir / L"l3-legacy-only";
        fs::create_directory(parent);
        assert(writeRaw(parent / L"fish-cooler.txt", "1.5245 58\n"));
        {
            Inventory inv;
            assert(inv.openFromDirectory(parent) && inv.total() == 58);
        }
        assert(presence(parent / L"fish-cooler.txt") == Presence::absent);
        assert(presence(migrationMarkerPath(parent)) == Presence::present);
        fs::remove(parent / L"fish-inventory.txt");
        Inventory reopened;
        assert(reopened.openFromDirectory(parent) && reopened.count() == 0);
    }
    std::cout << "PASS L3/N-F1 persisted migration under lock\n";
    // L4: $1 minimum, FIFO label/toast, zero-value discard.
    {
        assert(quote(0.02f) && quote(0.02f)->price == 1);
        const auto file = dir / L"l4-fifo.txt";
        assert(writeRaw(file, "#fish-market v2\n1.5245 58\n0.5000 10\n"));
        Fake f(file);
        f.balance = walletLimit - 50;
        f.player.pos = markets[0].position;
        f.tick(1000);
        assert(contains(f.a, "OLDEST FISH $58"));
        assert(contains(f.a, "NEED $8 MORE ROOM"));
        f.tick(1300, 1);
        assert(logged(f.logs, "Oldest fish is $58"));
        assert(f.payments == 0 && !f.s.confirming());
        f.balance = walletLimit;  // genuinely full
        f.tick(3600);  // past the 2 s balance-label cache
        assert(f.a == "WALLET FULL - DEPOSIT CASH");
    }
    {
        const auto file = dir / L"l4-zero.txt";
        assert(writeRaw(file, "#fish-market v2\n0.0200 0\n"));
        Fake f(file);
        f.player.pos = markets[0].position;
        f.tick(1000);
        assert(contains(f.a, "DISCARD ZERO-VALUE FISH"));
        f.tick(1300, 1); f.tick(1800);
        assert(contains(f.a, "CONFIRM DISCARD"));
        f.tick(2100, 1);
        assert(f.s.inventory.count() == 0 && f.balance == 10);
        assert(logged(f.logs, "Discarded 1 zero-value fish"));
    }
    std::cout << "PASS L4 $1 minimum, FIFO label, zero discard\n";
    // N-F2: locked inventory holds catch with toast; full wallet toast.
    {
        FakePlugin f(dir / L"nf2-locked.txt");
        assert(f.startTrace());
        f.run(1000);
        f.p.session.inventory.faults.failAppendAfterWrite = true;
        f.p.session.inventory.faults.failRollback = true;
        f.addCatch(1, 1.5245f);
        f.run(1100);  // uncertain: locks, acked (may be on disk)
        assert(!f.p.session.inventory.ready());
        f.addCatch(2, 1.5245f);
        f.run(1200);  // held in queue with a locked toast
        assert(f.p.catches.size() == 1);
        assert(logged(f.logs, "Inventory locked. Catch held"));
    }
    std::cout << "PASS N-F2 locked/full toasts\n";
    // M15: packaging script stages an allowlist, publishes on success.
    {
        std::ifstream build("build.cmd");
        if (build) {
            std::string text((std::istreambuf_iterator<char>(build)),
                             std::istreambuf_iterator<char>());
            assert(contains(text, "package-staging"));
            assert(contains(text, "for %%F in (README.md CHANGELOG.md"));
            assert(contains(text, "package_fail"));
        }
    }
    std::cout << "PASS M15 staged allowlist packaging script\n";
}
} // namespace

int main() {
#ifdef _WIN32
    const auto module = LoadLibraryW(
        fs::absolute(L"build/fish-market.asi").wstring().c_str());
    assert(module);
    const auto init = reinterpret_cast<vise_plugin_entry_fn>(
        GetProcAddress(module, "vise_plugin_init"));
    assert(init && GetProcAddress(module, "vise_plugin_shutdown"));
    assert(init(nullptr, nullptr) == VISE_ERR_ABI_MISMATCH);
    assert(FreeLibrary(module));
    std::cout << "PASS x64 ASI load, VISE exports and ABI rejection\n";
#else
    std::cout << "SKIP ASI load test (not Windows)\n";
#endif
    const auto dir = fs::temp_directory_path()
        / (L"fish-market-test-" + std::to_wstring(GetCurrentProcessId())
           + L"-" + std::to_wstring(GetTickCount64()));
    assert(fs::create_directory(dir));
    runOriginal(dir);
    runFinding3(dir);
    runFinding4(dir);
    runFinding5(dir);
    runFinding6(dir);
    runFinding12(dir);
    runFinding13(dir);
    runFinding14(dir);
    runFinding15(dir);
    runFinding18(dir);
    runAudit(dir);
    fs::remove_all(dir);
    std::cout << "ALL TESTS PASS\n";
}
