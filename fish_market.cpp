#include "plugin.hpp"
#include <Xinput.h>
#include <memory>

namespace {
using namespace fm;
HMODULE module{};

fs::path pluginDir() {
    std::wstring path(32768,L'\0');
    const DWORD n = GetModuleFileNameW(module,path.data(),
                                       static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) return {};
    path.resize(n);
    auto parent = fs::path(path).parent_path();
    if (parent.filename() == L".vise-hot") parent = parent.parent_path();
    return parent;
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
                dll = LoadLibraryExW(file.wstring().c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
                wchar_t actual[MAX_PATH]{};
                if (dll && GetModuleFileNameW(dll,actual,MAX_PATH) < MAX_PATH
                    && !_wcsicmp(actual,file.wstring().c_str()))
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

struct Runtime {
    Plugin plugin;
    Controls controls;
};
std::unique_ptr<Runtime> runtime;

void VISE_CALL onTick(void* user, double) {
    auto& mod = *static_cast<Plugin*>(user);
    try {
        const Time now = GetTickCount64();
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        const bool focused = pid == GetCurrentProcessId();
        // Sample devices only when the loop is awake; held-button
        // edges survive the idle gate because ButtonEdges is untouched.
        Input input;
        if (mod.awake(now)) {
            static Game::Clock::time_point next{};
            Game::Timings measure{mod.game,"input scan",next};
            input = runtime->controls.sample(now);
        }
        mod.run(now,input,focused);
    } catch (...) {
        mod.fault = true;
        mod.session.suspend(mod.game);
        mod.stopTrace();
        mod.game.log("[fish-market] stopped after an unexpected tick error");
    }
}

const char* openErrorText(OpenError error) {
    switch (error) {
    case OpenError::lockedByOther:
        return "another copy already owns the inventory";
    case OpenError::pendingSale:
        return "an unsettled sale needs manual review";
    case OpenError::corrupt:
        return "inventory file is corrupt or truncated";
    case OpenError::conflict:
        return "inventory changed outside the plugin";
    default:
        return "inventory file could not be read or created";
    }
}
} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!vise_host_compatible(host) || !host->log || !host->register_tick
        || !host->unregister_tick || !host->query_capability
        || !host->invoke_native || !host->is_menu_open)
        return VISE_ERR_ABI_MISMATCH;
    if (!info) return VISE_ERR_INVALID_ARG;
    if (runtime) return VISE_ERR_ALREADY_REGISTERED;
    *info = {sizeof(*info),VISE_ABI_MAJOR,VISE_ABI_MINOR,{"fish-market",11},
             {"1.3.1",5},{"Christopher",11}};
    try {
        auto rt = std::make_unique<Runtime>();
        Plugin& mod = rt->plugin;
        mod.game.host = host;
        const auto parent = pluginDir();
        if (parent.empty()) return VISE_ERR_UNAVAILABLE;
        // Lock before migration (N-F1): openFromDirectory takes the
        // inventory lock first, records the persisted legacy
        // retirement decision under it (L3), then opens.
        if (!mod.session.inventory.openFromDirectory(parent)) {
            mod.game.log("[fish-market] %s (%ls). File left intact; rename or "
                         "repair it to recover.",
                         openErrorText(mod.session.inventory.error()),
                         mod.session.inventory.path().wstring().c_str());
            return VISE_ERR_UNAVAILABLE;
        }
        // Ready gate (M14): never enable tracing or register ticks
        // with a locked inventory.
        if (!mod.session.inventory.ready()) {
            mod.game.log("[fish-market] inventory not ready (%ls); refusing "
                         "to start", mod.session.inventory.path().wstring().c_str());
            return VISE_ERR_UNAVAILABLE;
        }
        if (!mod.session.inventory.openNote().empty())
            mod.game.log("[fish-market] inventory: %s",
                         mod.session.inventory.openNote().c_str());
        mod.game.log("[fish-market] inventory file %ls",
                     mod.session.inventory.path().wstring().c_str());
        HMODULE core = GetModuleHandleW(L"vise_core.dll");
        if (!core) return VISE_ERR_UNAVAILABLE;
        mod.getUI = reinterpret_cast<Bridge>(
            GetProcAddress(core,"vise_core_get_gameui_api"));
        auto getTrace = reinterpret_cast<Bridge>(
            GetProcAddress(core,"vise_core_get_native_tracer_bridge"));
        if (!mod.getUI || !mod.startTrace(getTrace)) {
            mod.stopTrace();
            mod.game.log("[fish-market] native UI or allowlisted tracer unavailable");
            return VISE_ERR_UNAVAILABLE;
        }
        auto status = host->register_tick(host->ctx,onTick,&mod,&mod.tick);
        if (status != VISE_OK) {
            mod.stopTrace();
            return status;
        }
        mod.game.log("[fish-market] v1.3.1 auto-inventory (sell at market or catch site) + Shift/Pad A primary, Pad X/Space secondary, %zu markets. Inventory %zu fish $%lld",
                     std::size(markets),mod.session.inventory.count(),
                     mod.session.inventory.total());
        runtime = std::move(rt);
        return VISE_OK;
    } catch (...) { return VISE_ERR_INTERNAL; }
}
VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    if (!runtime || runtime->plugin.game.host != host) return;
    host->unregister_tick(host->ctx,runtime->plugin.tick);
    runtime->plugin.stopTrace();
    // VISE shutdown is off the game thread. Do not invoke world/UI
    // natives here; journal compaction and lock release are file-only.
    runtime->plugin.session.inventory.compact();
    runtime.reset();
}
BOOL APIENTRY DllMain(HMODULE instance,DWORD reason,LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) module = instance;
    return TRUE;
}
