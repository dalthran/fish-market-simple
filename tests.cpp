#include "session.hpp"
#include <cassert>
#include <iostream>

using namespace fm;
namespace {
// Invisible inventory: no prop natives may ever be called. Any
// unexpected native (spawn/attach/bone/...) fails the test.
struct Fake {
    vise_host_api_v1 host{};
    Game g{};
    Player player{{13,14},{10,20,5},true};
    int presses = 0, payments = 0, polls = 0;
    Cash balance = 10;
    std::string a,b;
    Session s;
    fs::path dir;

    static vise_status_t native(void* u, Word hash, vise_native_ctx_v1* c) {
        Fake& f = *static_cast<Fake*>(u);
        const auto* args = c->args;
        auto answer = [&](Word value) {
            c->return_count = 1;
            c->returns[0] = value;
        };
        assert(c->size == sizeof(*c) && c->flags == 0);
        switch (hash) {
        case playerPed: c->return_count=2; c->returns[0]=13; c->returns[1]=14; break;
        case exists: answer(args[0]==13); break;
        case dead: case speed: case inVehicle: answer(0); break;
        case coords:
            c->return_count=2;
            c->returns[0]=xy(f.player.pos);
            c->returns[1]=bits(f.player.pos.z);
            break;
        case viseCash:
            assert(c->arg_count==2 && args[0]==0x96F2DE61u);
            if (args[1]) ++f.payments;
            f.balance += Cash(args[1]);
            answer(f.balance); break;
        default: assert(false && "Unexpected native call (physical prop?)");
        }
        return VISE_OK;
    }

    explicit Fake(const fs::path& path) {
        host.ctx=this;
        host.log=[](void*,vise_log_level_t,vise_str_view_t){};
        host.invoke_native=native;
        g.host=&host;
        g.ui.ctx=this;
        g.ui.group_show=[](void* u,const char* title,const char*const* labels,uint32_t count,uint32_t* id) {
            auto& f=*static_cast<Fake*>(u);
            assert(!*title && count>=1 && count<=2 && f.a.empty());
            f.a=labels[0]; f.b=count>1?labels[1]:""; *id=7;
            return VISE_OK;
        };
        g.ui.group_poll=[](void* u,uint32_t id,int32_t* out) {
            auto& f=*static_cast<Fake*>(u);
            assert(id==7 && !f.a.empty());
            ++f.polls;
            *out=std::exchange(f.presses,0);
            if (*out) { f.a.clear(); f.b.clear(); }
            return VISE_OK;
        };
        g.ui.group_close=[](void* u,uint32_t id) {
            auto& f=*static_cast<Fake*>(u);
            assert(id==7);
            f.a.clear(); f.b.clear();
            return VISE_OK;
        };
        dir = path.parent_path();
        assert(s.inventory.open(path));
        assert(g.player()->id == player.id);
    }
    void tick(Time now, int button = 0, bool release = false) {
        // Direct edges: 1=Shift primary, 2=secondary (Pad X/Space). No group_poll.
        KeepKey key = button==1?KeepKey::shift:button==2?KeepKey::secondary:KeepKey::none;
        s.tick(g,player,{release,false,key},now);
        assert(polls==0);
    }
    // Catch at 1000, keep at 1900; sell prompt opens at readyAt=3600.
    void keep() {
        s.catchFish(g,player,1.5245f,1000);
        tick(1000,1);
        assert(a.empty() && !s.inventory.count());
        tick(1600);
        assert(a=="KEEP FISH ($58)");
        s.tick(g,player,{false,false,KeepKey::shift},1900);
        assert(s.inventory.count()==1 && s.inventory.total()==58);
    }
};
void run(const fs::path& dir) {

    assert(!quote(NAN) && !quote(500) && quote(1.5876f)->price==61);
    assert(!marketAt({0,0,0}) && !marketAt({-2143,-5533,25}));
    for (const auto& market : markets) assert(marketAt(market.position));
    const auto saved=dir/L"inventory.txt";
    assert(replaceFile(saved,"#fish-market v2\n1.5876 61\n1.5245 58\n"));
    {
        Fake f(saved);
        assert(f.s.inventory.total()==119 && f.s.inventory.count()==2);
        f.tick(1);
        assert(f.a.empty());
        f.player.pos={-2143.3f,-5533.f,5.9f};
        f.tick(1000);
        assert(f.a=="SELL ALL (2 FISH, $119)");
        f.tick(1300,1);
        assert(f.payments==0);
        f.tick(1800);
        assert(f.a=="CONFIRM SALE ($119)" && f.b=="CANCEL");
        f.tick(2100,2);
        f.tick(3200); f.tick(3500,1); f.tick(4150);
        f.player.pos={10,20,5};
        f.tick(4550,1);
        assert(f.payments==0 && f.s.inventory.total()==119);
        f.player.pos=markets[0].position;
        f.tick(5200); f.tick(5600,1); f.tick(6300); f.tick(6600,1);
        assert(f.payments==1 && f.balance==129);
        Inventory loadedStock;
        assert(loadedStock.open(saved) && !loadedStock.count());
    }
    std::cout<<"PASS market positions, load $119, cancel, leave area, exact payout, reload\n";
    {
        // Quick CANCEL tap inside the 450 ms sell->confirm readyAt window
        // is latched and fires once the confirm prompt opens.
        const auto latchSave=dir/L"latch.txt";
        assert(replaceFile(latchSave,"#fish-market v2\n1.5876 61\n"));
        Fake f(latchSave);
        f.player.pos=markets[0].position;
        f.tick(1000);
        assert(f.a=="SELL ALL (1 FISH, $61)");
        f.tick(1300,1);          // sale requested, readyAt=1750
        f.tick(1500,2);          // secondary inside window: latched
        assert(f.payments==0);
        f.tick(1800);            // latch replays -> CANCEL
        f.tick(2800);
        assert(f.a=="SELL ALL (1 FISH, $61)" && f.payments==0);
    }
    std::cout<<"PASS secondary latch through readyAt (quick cancel)\n";
    {
        // Keep -> invisible inventory -> sell at catch site (instant
        // window). No IPC files, no prop, secondary is a no-op on the
        // sell-only prompt.
        Fake f(dir/L"keep-sell.txt");
        f.keep();
        f.tick(3700);
        assert(f.a=="SELL ALL (1 FISH, $58)" && f.b.empty());
        assert(!fs::exists(f.dir/L"fish-cooler-request.txt")); // no prop IPC
        assert(!fs::exists(f.dir/L"fish-cooler-result.txt"));
        f.tick(3900,2);
        assert(f.payments==0 && f.s.inventory.total()==58);
        f.tick(4200,1); f.tick(4700);
        assert(f.a=="CONFIRM SALE ($58)" && f.b=="CANCEL");
        f.tick(5000,1);
        assert(f.payments==1 && f.balance==68 && !f.s.inventory.count());
        f.tick(7000);
        assert(f.a.empty());
    }
    std::cout<<"PASS keep to invisible inventory, catch-site sell, no IPC/prop\n";
    {
        // Walk away: no sell prompt off-market. Return inside the
        // instant window: prompt back. After it expires, catch site
        // alone no longer sells; a market still does.
        Fake f(dir/L"walk-away.txt");
        f.keep();
        f.player.pos={30,20,5};
        f.tick(3700);
        assert(f.a.empty());
        f.player.pos={10,20,5};
        f.tick(7000);
        assert(f.a=="SELL ALL (1 FISH, $58)");
        f.tick(23000); // localUntil was 21900
        assert(f.a.empty() && f.payments==0);
        f.player.pos=markets[0].position;
        f.tick(24000);
        assert(f.a=="SELL ALL (1 FISH, $58)");
        f.tick(24300,1); f.tick(24800); f.tick(25100,1);
        assert(f.payments==1 && f.balance==68);
    }
    std::cout<<"PASS walk away/return, instant expiry, market sell\n";
    {
        Fake f(dir/L"discard.txt");
        f.s.catchFish(f.g,f.player,1.5245f,1000);
        f.tick(1600); f.tick(1900,1,true);
        assert(f.a.empty() && !f.s.inventory.count());
        f.s.catchFish(f.g,f.player,1.5245f,2000);
        f.tick(3000); f.tick(62000,1);
        assert(f.a.empty() && !f.s.inventory.count());
    }
    std::cout<<"PASS simultaneous release overrides keep, wall-clock expiry\n";
    {
        Fake f(dir/L"shift.txt");
        ButtonEdges edges{};
        ButtonEdges shifted{true};
        f.s.catchFish(f.g,f.player,1.1897f,1000);
        f.s.tick(f.g,f.player,edges.sample(shifted),1000);
        f.s.tick(f.g,f.player,edges.sample(shifted),1600);
        assert(f.a=="KEEP FISH ($44)" && !f.s.inventory.count());
        f.s.tick(f.g,f.player,edges.sample({}),1700);
        assert(f.polls==0);
        // The live fishing card did not deliver a GameUI completion.
        f.s.tick(f.g,f.player,edges.sample(shifted),1800);
        assert(f.s.inventory.total()==44 && f.s.inventory.count()==1 && f.a.empty());
        f.s.tick(f.g,f.player,edges.sample(shifted),1950);
        // Keep at 1800 sets readyAt=3500. Release and re-press Shift before
        // that so the fresh edge cannot select a prompt that is not up yet;
        // the sell prompt then appears on the first tick past readyAt.
        f.s.tick(f.g,f.player,edges.sample({}),3400);
        f.s.tick(f.g,f.player,edges.sample(shifted),3450);
        f.tick(3600);
        assert(f.a=="SELL ALL (1 FISH, $44)" && f.payments==0);
        assert(edges.sample({false,true}).keep==KeepKey::secondary);
        assert(edges.sample({false,false,false,false,false,false,true}).keep==KeepKey::secondary);
        assert(edges.sample({false,false,false,false,false,false,false}).keep==KeepKey::none);
        assert(edges.sample({false,false,false,false,false,false,true},true).keep==KeepKey::none);
        assert(edges.sample({false,false,false,false,false,false,true}).keep==KeepKey::none);
        assert(edges.sample({false,false,false,false,false,false,false}).keep==KeepKey::none);
        assert(edges.sample({false,false,false,false,false,false,true}).keep==KeepKey::secondary);
        assert(edges.sample({false,false,true},true).keep==KeepKey::none);
        assert(edges.sample({false,false,true}).keep==KeepKey::none);
        edges.sample({});
        assert(edges.sample({false,false,true}).keep==KeepKey::padA);
        Fake both(dir/L"both.txt");
        both.s.catchFish(both.g,both.player,1.1897f,1000);
        both.tick(1600);
        both.s.tick(both.g,both.player,{true,false,KeepKey::shift},1900);
        assert(both.a.empty() && !both.s.inventory.count());
    }
    std::cout<<"PASS pending-only Shift without GameUI input, held keys, X, pad reconnect, release priority\n";
    {
        const auto file=dir/L"legacy.txt";
        assert(replaceFile(file,"1.5245 58\n"));
        Inventory c;
        assert(c.open(file));
        assert(c.sell([](Cash d)->std::optional<Cash>{assert(!d);return 999999;})==Sale::full);
        assert(c.total()==58);
        assert(c.sell([](Cash d)->std::optional<Cash>{return d?10:1;})==Sale::uncertain);
        assert(!c.ready() && !c.open(file));
        assert(replaceFile(file,"1.5245 58\nbroken\n") && !c.open(file));
        assert(c.open(dir/L"missing"/L"invalid.txt") && !c.keep(*quote(1.5f)) && !c.count());
    }
    std::cout<<"PASS full wallet, partial payment lock, corrupt data, failed writes\n";
}
}
int main() {
    const auto module = LoadLibraryW(fs::absolute(L"build/fish-market.asi").c_str());
    assert(module);
    const auto init = reinterpret_cast<vise_plugin_entry_fn>(GetProcAddress(module,"vise_plugin_init"));
    assert(init && GetProcAddress(module,"vise_plugin_shutdown"));
    assert(init(nullptr,nullptr)==VISE_ERR_ABI_MISMATCH);
    assert(FreeLibrary(module));
    std::cout<<"PASS x64 ASI load, VISE exports and ABI rejection\n";
    const auto dir=fs::temp_directory_path()/(L"fish-market-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    assert(fs::create_directory(dir));
    run(dir);
    for(const auto& item:fs::directory_iterator(dir)) fs::remove(item.path());
    fs::remove(dir);
}
