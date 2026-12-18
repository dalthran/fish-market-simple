#include "session.hpp"
#include <vise/native_tracer.hpp>
#include <Xinput.h>
#include <memory>

namespace {
using namespace fm;
using Bridge = int(VISE_CALL*)(void*,uint32_t);
HMODULE module{};

fs::path inventoryPath() {
    std::wstring path(32768,L'\0');
    const DWORD n = GetModuleFileNameW(module,path.data(),static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) return {};
    path.resize(n);
    auto parent = fs::path(path).parent_path();
    if (parent.filename() == L".vise-hot") parent = parent.parent_path();
    // Prefer the public name; fall back to the pre-release filename so
    // existing stock carries over instead of starting empty.
    auto current = parent / L"fish-inventory.txt";
    std::error_code ec;
    if (!fs::exists(current, ec) && fs::exists(parent / L"fish-cooler.txt", ec))
        return parent / L"fish-cooler.txt";
    return current;
}

class Controls {
    HMODULE dll{};
    decltype(&XInputGetState) state{};
    Time nextScan{};
    bool tried{}, connected{};
    ButtonEdges previous{};
public:
    ~Controls() { if (dll) FreeLibrary(dll); }
    Input sample(Time now) {
        // Mirror the catch controls without consuming or emulating input.
        if (!tried) {
            tried = true;
            wchar_t sys[MAX_PATH];
            const auto size = GetSystemDirectoryW(sys,MAX_PATH);
            if (size && size < MAX_PATH) {
                auto file = fs::path(sys)/L"xinput1_4.dll";
                dll = LoadLibraryExW(file.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
                wchar_t actual[MAX_PATH]{};
                if (dll && GetModuleFileNameW(dll,actual,MAX_PATH) < MAX_PATH
                    && !_wcsicmp(actual,file.c_str()))
                    state = reinterpret_cast<decltype(state)>(GetProcAddress(dll,"XInputGetState"));
            }
        }
        ButtonEdges down{};
        bool justConnected = false;
        if (state && (connected || now >= nextScan)) {
            XINPUT_STATE s{};
            const bool was = connected;
            connected = state(0,&s) == ERROR_SUCCESS;
            nextScan = now + 1000;
            justConnected = connected && !was;
            down.a = connected && (s.Gamepad.wButtons & XINPUT_GAMEPAD_A);
            down.b = connected && (s.Gamepad.wButtons & XINPUT_GAMEPAD_B);
            down.padX = connected && (s.Gamepad.wButtons & XINPUT_GAMEPAD_X);
        }
        auto held = [](int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; };
        down.shift = held(VK_LSHIFT) || held(VK_RSHIFT) || held(VK_SHIFT);
        // Secondary prompt glyph is Space on keyboard, Pad X on pad.
        down.x = held('X') || held(VK_SPACE);
        down.r = held('R');
        down.nine = held(VK_NUMPAD9);
        return previous.sample(down,justConnected);
    }
};

struct Plugin {
    Game game{};
    Session session;
    Controls controls;
    vise_handle_t tick{};
    vise_native_tracer_api_v1 trace{};
    Bridge getUI{};
    Word seq{};
    Time retryUI{}, idleUntil{};
    Time refreshPlayer{}, nextCatchPoll{}, nextMenuCheck{}, nextSessionTick{};
    bool nativesReady = false, menuOpen = false;
    std::optional<Player> lastPlayer;
    bool ownsTrace = false, fault = false;

    bool startTrace(HMODULE core) {
        auto get = reinterpret_cast<Bridge>(GetProcAddress(core,"vise_core_get_native_tracer_bridge"));
        if (!get || !get(&trace,sizeof trace) || trace.size < sizeof trace ||
            trace.version != VISE_NATIVE_TRACER_API_VERSION || !trace.ctx ||
            !trace.is_enabled || !trace.set_enabled || !trace.set_flags || !trace.clear_filters ||
            !trace.add_allow || !trace.snapshot_recent || !trace.stats) return false;
        if (trace.is_enabled(trace.ctx)) {
            game.log("[fish-market] tracer already in use. Leaving its filters unchanged.");
            return false;
        }
        // Ignore previously retained records without clearing another session's data.
        vise_native_trace_event_v1 latest{};
        if (trace.snapshot_recent(trace.ctx,&latest,1)) seq = latest.seq;
        // Filter order is load-bearing: empty allowlist records
        // EVERYTHING, so disable before clearing, re-enable after adding.
        // Game-script only (trace_mods=0), dedup 0.
        trace.set_enabled(trace.ctx,0);
        trace.set_flags(trace.ctx,0,1,0,0);
        trace.clear_filters(trace.ctx);
        if (trace.add_allow(trace.ctx,caught) != VISE_OK) {
            trace.set_enabled(trace.ctx,1);
            return false;
        }
        trace.set_enabled(trace.ctx,1);
        ownsTrace = true;
        vise_native_trace_stats_v1 stats{};
        trace.stats(trace.ctx,&stats);
        game.log("[fish-market] allowlist _STAT_FISH_CAUGHT enabled=%u hook=%u",
                 stats.enabled,stats.game_hook_active);
        return stats.enabled != 0;
    }
    void stopTrace() {
        if (ownsTrace) {
            trace.set_enabled(trace.ctx,0);
            trace.clear_filters(trace.ctx);
            ownsTrace = false;
        }
    }
    // Drain every new event in order; last catch in the batch wins.
    // (Newest-only snapshot would eat a catch sharing the poll window.)
    std::optional<float> drainTrace() {
        vise_native_trace_event_v1 buf[8]{};
        const uint32_t n = trace.snapshot_recent(trace.ctx,buf,8);
        std::optional<float> weight;
        for (uint32_t i = 0; i < n; ++i) {
            const auto& e = buf[i];
            if (e.seq <= seq) continue;
            seq = e.seq;
            if (e.source != VISE_NATIVE_TRACE_GAME_SCRIPT) continue;
            if (e.hash == caught && e.arg_count >= 4)
                weight = asFloat(e.args[3]);
        }
        return weight;
    }
    bool uiReady(Time now) {
        if (game.ui.group_show) return true;
        if (now < retryUI) return false;
        retryUI = now + 2500;
        vise_gameui_api_v1 table{};
        if (!getUI(&table,sizeof table) || !table.available || !table.ctx ||
            table.version != VISE_GAMEUI_API_VERSION ||
            table.size < offsetof(vise_gameui_api_v1,group_close)+sizeof(table.group_close) ||
            !table.group_show || !table.group_close) {
            game.log("[fish-market] waiting for VISE GameUI prompt bridge");
            return false;
        }
        game.ui = table;
        game.log("[fish-market] native GameUI ready");
        return true;
    }
    void run(Time now) {
        if (fault) return;
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        // Tracer snapshot at 20 Hz: catch prompt has a 550 ms ready delay,
        // so 50 ms detection latency is invisible and avoids a host call
        // (and any tracer lock) on every frame, including idle frames.
        std::optional<float> caughtWeight;
        if (now >= nextCatchPoll) {
            nextCatchPoll = now + 50;
            caughtWeight = drainTrace();
        }
        if (!caughtWeight && !session.active() && now < idleUntil) return;
        idleUntil = now + 300;
        auto h = game.host;
        // Capability is static once available; query once, not per frame.
        if (!nativesReady) {
            int32_t available{};
            if (h->query_capability(h->ctx,{"natives",7},&available) != VISE_OK || !available) {
                idleUntil = now + 1000;
                return;
            }
            nativesReady = true;
        }
        Input input;
        {
            static Game::Clock::time_point next{};
            Game::Timings measure{game,"input scan",next};
            input = controls.sample(now);
        }
        // Menu state at 4 Hz; foreground check stays per-frame (cheap Win32).
        if (now >= nextMenuCheck) {
            nextMenuCheck = now + 250;
            int32_t menu{};
            menuOpen = h->is_menu_open(h->ctx,&menu) != VISE_OK || menu;
        }
        if (pid != GetCurrentProcessId() || menuOpen) {
            lastPlayer.reset();
            session.suspend(game);
            return;
        }
        if (!uiReady(now)) return;
        if (!caughtWeight && !session.active() && !input.inspect) {
            session.suspend(game);
            return;
        }
        // With fish in inventory the session is "active" forever; outside a
        // pending catch / sale confirmation, tick at ~7 Hz instead of frame
        // rate. Any input edge or catch forces an immediate tick, so
        // prompts/actions stay responsive.
        const bool urgent = caughtWeight || input.inspect ||
            input.release || input.keep != KeepKey::none || session.fastTick();
        // Interval refresh only; immediate on catch/input edge. No
        // per-frame player queries while a world prompt is visible.
        if (now >= refreshPlayer || caughtWeight || input.release || input.keep != KeepKey::none) {
            lastPlayer = game.player();
            refreshPlayer = now + 400;
        }
        if (!lastPlayer) { session.suspend(game); return; }
        if (!urgent && now < nextSessionTick) return;
        nextSessionTick = now + 150;
        if (caughtWeight) session.catchFish(game,*lastPlayer,*caughtWeight,now);
        static Game::Clock::time_point next{};
        Game::Timings measure{game,"session tick",next};
        session.tick(game,*lastPlayer,input,now);
    }
};

std::unique_ptr<Plugin> plugin;
void VISE_CALL onTick(void* user, double) {
    auto& mod = *static_cast<Plugin*>(user);
    try { mod.run(GetTickCount64()); }
    catch (...) {
        mod.fault = true;
        mod.session.suspend(mod.game);
        mod.stopTrace();
        mod.game.log("[fish-market] stopped after an unexpected tick error");
    }
}
} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!vise_host_compatible(host) || !host->log || !host->register_tick ||
        !host->unregister_tick || !host->query_capability || !host->invoke_native ||
        !host->is_menu_open) return VISE_ERR_ABI_MISMATCH;
    if (!info) return VISE_ERR_INVALID_ARG;
    if (plugin) return VISE_ERR_ALREADY_REGISTERED;
    *info = {sizeof(*info),VISE_ABI_MAJOR,VISE_ABI_MINOR,{"fish-market",11},
             {"1.0.0",5},{"Christopher",11}};
    try {
        auto mod = std::make_unique<Plugin>();
        mod->game.host = host;
        const auto path = inventoryPath();
        if (path.empty() || !mod->session.inventory.open(path)) {
            mod->game.log("[fish-market] fish inventory unreadable or unsettled sale. File left intact.");
            return VISE_ERR_UNAVAILABLE;
        }
        HMODULE core = GetModuleHandleW(L"vise_core.dll");
        if (!core) return VISE_ERR_UNAVAILABLE;
        mod->getUI = reinterpret_cast<Bridge>(GetProcAddress(core,"vise_core_get_gameui_api"));
        if (!mod->getUI || !mod->startTrace(core)) {
            mod->stopTrace();
            mod->game.log("[fish-market] native UI or allowlisted tracer unavailable");
            return VISE_ERR_UNAVAILABLE;
        }
        auto status = host->register_tick(host->ctx,onTick,mod.get(),&mod->tick);
        if (status != VISE_OK) {
            mod->stopTrace();
            return status;
        }
        mod->game.log("[fish-market] v1.0.0 invisible inventory (sell at market or catch site) + Shift/Pad A primary, Pad X/Space secondary, %zu markets. Inventory %zu fish $%lld",
                      std::size(markets),mod->session.inventory.count(),mod->session.inventory.total());
        plugin = std::move(mod);
        return VISE_OK;
    } catch (...) { return VISE_ERR_INTERNAL; }
}
VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    if (!plugin || plugin->game.host != host) return;
    host->unregister_tick(host->ctx,plugin->tick);
    plugin->stopTrace();
    // VISE shutdown is off the game thread. Do not invoke world/UI natives here.
    plugin.reset();
}
BOOL APIENTRY DllMain(HMODULE instance,DWORD reason,LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) module = instance;
    return TRUE;
}
