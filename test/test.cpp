// Tests the real ExitGame.asi without the game: a fake VISE host in here, fake ViceHook DLLs beside. Each case starts
// with fresh copies. The only windows that can get WM_CLOSE are the dummies of this process: the mod looks at no other.
#include "fake.h"
#include "menu_row.h"
#include <cstddef>
#include <cstdio>
#include <functional>
#include <thread>
#include <vector>

namespace {
int g_pass, g_total;
void check(bool ok, const char* what) {
    g_total++, g_pass += ok;
    printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
}
bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
bool tagged(const std::string& log) {  // every line starts with the mod's tag
    for (size_t i = 0; i < log.size(); i = log.find('\n', i) + 1)
        if (log.compare(i, 11, "[ExitGame] ")) return false;
    return !log.empty();
}
std::wstring g_dir, g_plugins, g_mods;

// ---- dummy windows
std::vector<HWND> g_closed;
LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_CLOSE) return g_closed.push_back(w), 0;
    return DefWindowProcW(w, m, a, b);
}
HWND makeWindow(const wchar_t* cls, int size, DWORD ex = 0, HWND owner = nullptr, bool visible = true) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc, wc.hInstance = GetModuleHandleW(nullptr), wc.lpszClassName = cls;
    RegisterClassW(&wc);  // again for the same name: fails, harmless
    HWND w = CreateWindowExW(ex, cls, L"ExitGame test", WS_POPUP, -30000, -30000, size, size, owner, nullptr, wc.hInstance, nullptr);
    if (visible) ShowWindow(w, SW_SHOWNA);
    return w;
}
std::vector<HWND> closedNow() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    return std::move(g_closed);
}
bool only(const std::vector<HWND>& got, HWND w) { return got.size() == 1 && got[0] == w; }

// ---- fake VISE
struct Vise {
    HMODULE module = nullptr;
    vise_host_api_v1 host{};
    vise_plugin_info_v1 info{};
    std::string log, label;
    int rows = 0, capability = 1;
    uint32_t descSize = 0, flags = 0, icon = 0, iconIndex = 0;
    bool knowsFlags = true, knowsIcon = true, mainListFull = false;
    vise_status_t registerStatus = VISE_OK;
    vise_pause_select_fn select = nullptr;
    void* user = nullptr;

    Vise() {
        host.size = sizeof(host) + 0x20, host.abi_major = 1, host.abi_minor = 10, host.ctx = this;  // as 0.9.10: bigger
        host.log = [](void* c, vise_log_level_t, vise_str_view_t m) { of(c).log += std::string(m.data, m.len) + "\n"; };
        host.query_capability = [](void* c, vise_str_view_t n, int32_t* out) {
            return *out = std::string(n.data, n.len) == "pause_menu" && of(c).capability, VISE_OK;
        };
        host.register_pause_entry = [](void* c, const vise_pause_entry_desc_v1* d, vise_handle_t* out) {
            Vise& v = of(c);
            if (v.registerStatus != VISE_OK) return v.registerStatus;
            // The checks of VISE 0.9.10 (offline_core.cpp), and of versions before the flags and the icon
            if (d->size < VISE_PAUSE_ENTRY_DESC_V15_SIZE || (d->flags & ~1u) || !d->on_select || !d->label.len) return VISE_ERR_INVALID_ARG;
            if (!v.knowsFlags && (d->flags || d->size != VISE_PAUSE_ENTRY_DESC_V15_SIZE)) return VISE_ERR_INVALID_ARG;
            const bool icon = d->size >= VISE_PAUSE_ENTRY_DESC_ICON_SIZE;
            if (icon && d->icon_kind == VISE_PAUSE_ICON_STOCK && (d->icon_index > 6 || !v.knowsIcon)) return VISE_ERR_NOT_SUPPORTED;
            if (v.mainListFull && d->flags) return VISE_ERR_OUT_OF_MEMORY;
            v.flags = d->flags, v.icon = icon ? d->icon_kind : 0, v.iconIndex = icon ? d->icon_index : 0;
            v.rows++, v.descSize = d->size, v.label.assign(d->label.data, d->label.len), v.select = d->on_select, v.user = d->user;
            return *out = {7, 1}, VISE_OK;
        };
        host.unregister_pause_entry = [](void* c, vise_handle_t h) {
            return h.id == 7 && of(c).rows ? (of(c).rows--, VISE_OK) : VISE_ERR_NOT_FOUND;
        };
    }
    static Vise& of(void* c) { return *static_cast<Vise*>(c); }
    vise_status_t load() {
        module = LoadLibraryW(g_plugins.c_str());
        auto init = reinterpret_cast<vise_plugin_entry_fn>(GetProcAddress(module, "vise_plugin_init"));
        return init ? init(&host, &info) : VISE_ERR_INTERNAL;
    }
    void shutdown() { reinterpret_cast<vise_plugin_shutdown_fn>(GetProcAddress(module, "vise_plugin_shutdown"))(&host); }
    int press() { return select(user, {7, 1}); }
    ~Vise() { if (module) FreeLibrary(module); }
};

// ---- a pause menu layout, made here with the parts the game's has. Nothing in it comes from the game's files.
using keywright::rbf::Document;
using namespace keywright::rbf;
Node listRow(const char* name, const char* key, const char* page, const char* icon) {
    const std::string own = std::string("@.SCRN_PauseMenu.Children.STACK_Main.Children.") + name + ".Focused";
    return make_typed("Item", "UIPanel", {
        element("Name", name),
        make("BehaviorSet", {make("Behaviors", {
            make_typed("Item", "uiFocusable", {element("Name", "focusable")}),
            make_typed("Item", "uiSelectable", {element("Name", "selectable"), make("FlowOp", {element("Op", "FLOW_OPEN")}), element("SubscreenLink", page), value_bool("Enabled", true)})})}),
        make("Children", {
            make_typed("Item", "UIImage", {element("Name", "IMG_Icon"), element("Texture", std::string("Index_") + icon), make("Binding", {element("Path", own + own)})}),
            make_typed("Item", "UIImage", {element("Name", "IMG_IconFocus"), value_string("texture", std::string("index_") + icon + "_focus")}),
            make_typed("Item", "UIText", {element("Name", "TXT_Label"), element("Text", key), value_double("width", 1.5)})})});
}
struct Layout {
    Document doc;
    Layout() {
        doc.wide = true;
        std::vector<Node> rows;
        for (const char* n : {"Map", "Game", "Offers", "Help", "PhotoMode", "Settings"})
            rows.push_back(listRow((std::string("PREFAB_List_Item_") + n).c_str(), n[0] == 'S' ? "PM_INDX_SET" : n, (std::string("SS_") + n).c_str(), n));
        rows.push_back(make_typed("Item", "UIPanel", {element("Name", "PANEL_Counter")}));
        doc.root = make("Screen", {element("Name", "SCRN_PauseMenu"), make("Children", {
            make_typed("Item", "UIStack", {element("Name", "STACK_Main"), make("Children", std::move(rows))})})});
    }
    Node& node(const char* name) { return *find_named(doc.root, name); }
    std::vector<uint8_t> bytes() { std::vector<uint8_t> b; write(doc, b, nullptr); return b; }
};
bool readBack(const std::string& b, Document& d) { return parse(reinterpret_cast<const uint8_t*>(b.data()), b.size(), d, nullptr); }
bool same(const std::string& a, const std::vector<uint8_t>& b) { return a.size() == b.size() && !memcmp(a.data(), b.data(), b.size()); }
bool mentions(const Node& n, const char* text) {
    if (std::string(n.data.begin(), n.data.end()).find(text) != std::string::npos) return true;
    for (const Node& c : n.children) if (mentions(c, text)) return true;
    return false;
}

// ---- fake ViceHook
struct Hook {
    HMODULE dll;
    explicit Hook(const wchar_t* folder) : dll(LoadLibraryW((g_dir + L"fake\\" + folder + L"\\ViceHook.dll").c_str())) {}
    template <typename F> F fn(const char* n) { return reinterpret_cast<F>(GetProcAddress(dll, n)); }
    FakeState& state() { return *fn<FakeState* (*)()>("fakeState")(); }
    bool load() { return fn<HMODULE (*)(const wchar_t*)>("fakeLoad")(g_mods.c_str()) != nullptr; }
    int unload() { return fn<int (*)()>("fakeUnload")(); }
    uint64_t read(const std::vector<uint8_t>& d) { return fn<uint64_t (*)(const uint8_t*, int)>("fakeRead")(d.data(), static_cast<int>(d.size())); }
    int post(uint32_t kind, const char* name, const char* channel = "PAUSE_MENU") {
        const uint32_t payload[6] = {kind, 6, menurow::hashOf(name), 0, 0, 0};
        return fn<int (*)(uint32_t, const uint32_t*)>("fakePost")(menurow::hashOf(channel), payload);
    }
    int press() { return post(0xB841988C, "EXITGAMEMOD_PRESSED"); }
    // How many rows of ours the game gets when it opens its pause menu
    int menuRows();
    ~Hook() { FreeLibrary(dll); }
};
int Hook::menuRows() {
    read(Layout().bytes());
    Document d;
    return readBack(state().layout, d) ? static_cast<int>(find_all(d.root, "PREFAB_List_Item_ExitGameMod").size()) : -1;
}
struct ViseCore {
    HMODULE dll = LoadLibraryW((g_dir + L"fake\\vise\\vise_core.dll").c_str());
    ~ViseCore() { FreeLibrary(dll); }
};

void group(const char* name, const std::function<void()>& run) {
    printf("%s\n", name);
    run();
    check(!GetModuleHandleW(g_plugins.c_str()) && !GetModuleHandleW(g_mods.c_str()) && !GetModuleHandleW(L"vise_core.dll"), "(all unloaded again)");
}

void fileChecks() {
    HMODULE m = LoadLibraryW(g_plugins.c_str());
    check(m != nullptr, "ExitGame.asi loads with no ViceHook and no VISE in the process");
    if (!m) return;
    for (const char* e : {"vise_plugin_init", "vise_plugin_shutdown", "ViceHookOnLoad"}) check(GetProcAddress(m, e) != nullptr, e);
    auto base = reinterpret_cast<const uint8_t*>(m);
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    bool plain = true;
    for (auto d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + nt->OptionalHeader.DataDirectory[1].VirtualAddress); d->Name; d++) {
        const char* n = reinterpret_cast<const char*>(base + d->Name);
        plain = plain && (!_stricmp(n, "KERNEL32.dll") || !_stricmp(n, "USER32.dll"));
    }
    check(plain, "imports only KERNEL32 and USER32");
    FreeLibrary(m);
}

void viseAlone() {
    Vise v;
    check(v.load() == VISE_OK && v.rows == 1 && v.label == "Exit Game", "one row, \"Exit Game\"");
    check(v.descSize == sizeof(vise_pause_entry_desc_v1), "row descriptor has the right size");
    check(v.flags == VISE_PAUSE_ENTRY_FLAG_TOP_LEVEL && has(v.log, "in the main list"), "asks for the main list, not the VISE Plugins menu");
    check(v.icon == VISE_PAUSE_ICON_STOCK && v.iconIndex == 6, "with the game's Quit icon");
    check(v.info.size == sizeof(v.info) && v.info.abi_major == 1 && v.info.abi_minor == 5, "declares interface 1.5");
    check(std::string(v.info.name.data, v.info.name.len) == "Exit Game", "gives its name");
    check(v.press() == 1 && closedNow().empty() && has(v.log, "was not found"), "no window: nothing closed, logged, Settings stays shut");
    HWND w = makeWindow(L"sgaWindowClass", 100);
    const ULONGLONG t = GetTickCount64();
    check(v.press() == 1 && GetTickCount64() - t < 200, "one press returns 1 at once");
    check(only(closedNow(), w), "the window got WM_CLOSE from one press");
    check(v.press() == 1 && closedNow().empty(), "a second press does nothing more");
    Sleep(5200);
    check(v.press() == 1 && only(closedNow(), w), "still open 5 s later: a new press tries again");
    check(tagged(v.log), "every log line starts with [ExitGame]");
    v.shutdown();
    check(v.rows == 0, "shutdown removes the row");
    v.shutdown();
    check(v.rows == 0, "shutdown twice is safe");
    DestroyWindow(w);
}

void viseTooOld() {
    { Vise v; v.host.abi_major = 2; check(v.load() == VISE_ERR_ABI_MISMATCH && !v.rows && v.log.empty(), "wrong major: refused, table untouched"); }
    { Vise v; v.host.size = 8; check(v.load() == VISE_ERR_ABI_MISMATCH && !v.rows, "table too short even to log: refused"); }
    { Vise v; v.host.size = offsetof(vise_host_api_v1, register_pause_entry); check(v.load() == VISE_OK && !v.rows && has(v.log, "no row"), "short table: no row, logged"); v.shutdown(); }
    { Vise v; v.host.abi_minor = 4; check(v.load() == VISE_OK && !v.rows && has(v.log, "no row"), "interface 1.4: no row, logged"); }
    { Vise v; v.host.abi_minor = 5; v.host.size = offsetof(vise_host_api_v1, set_pause_page_active); check(v.load() == VISE_OK && v.rows == 1, "interface 1.5 is enough"); v.shutdown(); }
    { Vise v; v.knowsIcon = false; check(v.load() == VISE_OK && v.rows == 1 && v.flags == 1 && v.icon == 0, "no Quit icon: still in the main list"); v.shutdown(); }
    { Vise v; v.knowsFlags = false; check(v.load() == VISE_OK && v.rows == 1 && v.flags == 0 && has(v.log, "refused a place"), "VISE before the main list flag: one plain row, logged"); v.shutdown(); }
    { Vise v; v.mainListFull = true; check(v.load() == VISE_OK && v.rows == 1 && v.flags == 0 && has(v.log, "refused a place"), "main list full: one row in the VISE menu, logged"); v.shutdown(); }
    { Vise v; v.capability = 0; check(v.load() == VISE_OK && !v.rows && has(v.log, "no row"), "no pause_menu capability: no row, logged"); }
    { Vise v; v.registerStatus = VISE_ERR_OUT_OF_MEMORY; check(v.load() == VISE_OK && !v.rows && has(v.log, "out_of_memory"), "registration refused: no row, reason logged"); v.shutdown(); }
}

void layoutRow() {
    std::vector<uint8_t> out;
    std::string why, note;
    const auto add = [&](const std::vector<uint8_t>& b) { return menurow::addRow(b.data(), b.size(), "Exit Game", out, why, note); };
    Layout l;
    const auto before = l.bytes();
    check(add(before), "the row goes into the layout");
    Document d;
    check(parse(out.data(), out.size(), d, nullptr), "the changed layout reads back");
    Node& list = *find_named(d.root, "STACK_Main")->child("Children");
    check(list.children.size() == 8 && list.children[5].child("Name")->text() == "PREFAB_List_Item_Settings" &&
          list.children[6].child("Name")->text() == "PREFAB_List_Item_ExitGameMod", "right after Settings");
    Node row = list.children[6];
    const Node* label = find_named(row, "TXT_Label");
    check(!label->child("Text") && label->child("RawText")->text() == "Exit Game", "with its own words");
    Node* press = find_named(row, "selectable");
    check(!press->child("FlowOp") && !press->child("SubscreenLink") && press->value("Enabled"), "Settings' action is gone from it, the rest is kept");
    const Node* event = press->child("ScriptEventOp");
    check(event && event->child("EventChannel")->text() == "PAUSE_MENU" && event->child("HashParameter")->text() == "EXITGAMEMOD_PRESSED", "and it posts its own event");
    check(!mentions(row, "PREFAB_List_Item_Settings") && mentions(row, "PREFAB_List_Item_ExitGameMod.Focused@"), "nothing in it points at Settings any more, also twice in one path");
    check(note == "Settings' press held: Name FlowOp SubscreenLink; exit pictures: 2", "what Settings' row held is noted for the log");
    check(find_named(row, "IMG_Icon")->child("Texture")->text() == "index_quit" && find_named(row, "IMG_IconFocus")->value("texture")->string() == "index_quit_focus", "the exit door, plain and highlighted");
    Node& stock = *find_named(d.root, "PREFAB_List_Item_Settings");
    check(find_named(stock, "IMG_Icon")->child("Texture")->text() == "Index_Settings" && !mentions(stock, "index_quit"), "Settings keeps its own icon");
    {
        Layout x;
        find_named(x.node("PREFAB_List_Item_Settings"), "IMG_Icon")->child("Texture")->set_text("index_settings_new");
        find_named(x.node("PREFAB_List_Item_Settings"), "IMG_IconFocus")->value("texture")->data.clear();
        check(add(x.bytes()) && has(note, "exit pictures: 0"), "other pictures there: the row still goes in, with the icon it finds");
        add(before);
    }
    list.children.erase(list.children.begin() + 6);
    std::vector<uint8_t> again;
    write(d, again, nullptr);
    check(again == before, "without the row, every byte is the game's again");
    check(!add(out) && out.empty() && has(why, "already"), "a layout that has the row gets no second one");
    const auto refused = [&](const char* what, const char* reason, const std::function<void(Layout&)>& edit) {
        Layout x; edit(x); check(!add(x.bytes()) && out.empty() && has(why, reason), what);
    };
    refused("another screen: left alone", "no pause menu", [](Layout& x) { x.doc.root.child("Name")->set_text("SCRN_Other"); });
    refused("no Settings row: left alone", "no Settings", [](Layout& x) { x.node("PREFAB_List_Item_Settings").child("Name")->set_text("X"); });
    refused("a Settings row without label: left alone", "no label", [](Layout& x) { find_named(x.node("PREFAB_List_Item_Settings"), "TXT_Label")->child("Name")->set_text("X"); });
    refused("a Settings row that can't be pressed: left alone", "pressed", [](Layout& x) { find_named(x.node("PREFAB_List_Item_Settings"), "selectable")->child("Name")->set_text("X"); });
    refused("not GTA VI's form: left alone", "form", [](Layout& x) { x.doc.wide = false; x.doc.root = make("Screen", {}); });
    int bad = 0;
    for (size_t n = 0; n < before.size(); n++) bad += add({before.begin(), before.begin() + static_cast<std::ptrdiff_t>(n)});
    check(!bad, "cut short at any byte: refused, no crash");
    uint32_t seed = 12345;  // the same damage on every run
    for (int i = 0; i < 20000; i++) {
        auto b = before;
        for (int k = 0; k < 4; k++) seed = seed * 1664525u + 1013904223u, b[(seed >> 8) % b.size()] = static_cast<uint8_t>(seed >> 24);
        if (add(b)) bad += !parse(out.data(), out.size(), d, nullptr);
    }
    check(!bad, "20000 damaged copies: no crash, and whatever comes out can be read");
}

void hookAlone() {
    Hook h(L"new");
    check(h.load() && h.state().hooks == 2 && has(h.state().log, "ready"), "two game functions hooked, logged");
    check(h.state().rows == 0, "ViceHook's own pause rows are not used");
    check(h.state().initStatus == VISE_OK && !h.state().viseRegisterCalls && !h.state().faulted, "its vise_plugin_init answers ok and adds nothing");
    check(h.menuRows() == 1 && has(h.state().log, "row put in the pause menu"), "the game gets its pause menu with one Exit Game row, logged");
    check(h.menuRows() == 1, "and again the next time it opens");
    check(h.read(Layout().bytes()) == 709, "the reader's other values and its answer pass through");
    Layout other;
    other.doc.root.child("Name")->set_text("SCRN_Other");
    h.read(other.bytes());
    check(same(h.state().layout, other.bytes()), "another screen: the game gets its own bytes");
    auto cut = Layout().bytes();
    cut.resize(cut.size() - 5);
    h.read(cut);
    check(same(h.state().layout, cut) && has(h.state().log, "left as it is"), "a damaged pause menu: its own bytes, logged");
    const int reads = h.state().reads;
    h.fn<uint64_t (*)(const uint8_t*, int)>("fakeRead")(nullptr, 100);
    h.fn<uint64_t (*)(const uint8_t*, int)>("fakeRead")(cut.data(), -1);
    h.fn<uint64_t (*)(const uint8_t*, int)>("fakeRead")(reinterpret_cast<const uint8_t*>(0x10000), 5000);
    check(h.state().reads == reads + 3, "no bytes, a bad size, a bad address: passed on, no crash");
    HWND w = makeWindow(L"sgaWindowClass", 100);
    h.post(0x984750E7, "EXITGAMEMOD_PRESSED"), h.post(0xDA4D50F6, "EXITGAMEMOD_PRESSED"), h.post(0xB841988C, "SETTINGS");
    h.post(0xB841988C, "EXITGAMEMOD_PRESSED", "CELLPHONE");
    h.fn<int (*)(uint32_t, const uint32_t*)>("fakePost")(menurow::kChannelHash, nullptr);
    check(h.state().posts == 5 && closedNow().empty(), "highlighting it, leaving it, and other events: nothing closed, the game gets them");
    check(h.press() == 1 && h.state().posts == 5 && only(closedNow(), w), "one press: WM_CLOSE, and the game never sees the press");
    check(h.press() == 1 && closedNow().empty(), "a second press does nothing more");
    check(tagged(h.state().log), "every log line starts with [ExitGame]");
    check(h.unload() == 0 && has(h.state().log, "row removed"), "unload: the mod takes its hooks out itself");
    check(!GetModuleHandleW(g_mods.c_str()), "unloaded");
    check(h.menuRows() == 0, "without the mod: the game's own menu");
    check(h.load() && h.menuRows() == 1 && h.press() == 1 && only(closedNow(), w), "after the reload: the row is back and works");
    h.unload();
    DestroyWindow(w);
    { Hook n(L"new"); n.load(); n.press(); check(closedNow().empty() && has(n.state().log, "was not found"), "no window: nothing closed, logged"); n.unload(); }
}

// A reload while a game thread is in the middle of reading the pause menu. Runs last: a kept copy stays loaded.
void reloadInTheMiddle() {
    const auto layout = Layout().bytes();
    HANDLE go = CreateEventW(nullptr, TRUE, FALSE, nullptr), stopped = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    {
        Hook h(L"new"); h.load();
        h.state().stopInMod = go, h.state().stopped = stopped;
        uint64_t answer = 0;
        std::thread game([&] { answer = h.read(layout); });
        WaitForSingleObject(stopped, 5000);
        std::thread later([&] { Sleep(100), SetEvent(go); });
        const int left = h.unload();
        game.join(), later.join();
        check(left == 0 && answer == 709 && !GetModuleHandleW(g_mods.c_str()), "a call halfway in the mod gets out first, then the mod goes");
        check(!has(h.state().log, "stays in memory"), "and no copy is kept");
    }
    ResetEvent(go), ResetEvent(stopped);
    {
        Hook h(L"new"); h.load();
        h.state().stopInGame = go, h.state().stopped = stopped;
        uint64_t answer = 0;
        std::thread game([&] { answer = h.read(layout); });
        WaitForSingleObject(stopped, 5000);
        const ULONGLONG t = GetTickCount64();
        h.unload();
        check(GetTickCount64() - t < 2000 && has(h.state().log, "stays in memory"), "a call that doesn't come out: the reload goes on, logged");
        check(GetModuleHandleW(g_mods.c_str()) != nullptr, "and the copy stays, so the call can come back to it");
        SetEvent(go), game.join();
        check(answer == 709, "it does, without a crash");
    }
    CloseHandle(go), CloseHandle(stopped);
}

void hookTrouble() {
    const auto none = [](const char* what, const char* reason, const std::function<void(FakeState&)>& set) {
        Hook h(L"new"); set(h.state()); h.load();
        check(h.state().hooks == 0 && h.menuRows() == 0 && has(h.state().log, reason), what);
        check(h.unload() == 0, "  and it unloads");
    };
    { Hook h(L"old"); check(h.load() && !h.state().hooks && has(h.state().log, "0.28.1"), "ViceHook before pause rows: nothing hooked, logged"); h.unload(); }
    none("the game not found: no row, logged", "not found the game", [](FakeState& s) { s.noImage = true; });
    none("another build of the game: no row, logged", "not game build", [](FakeState& s) { s.otherBuild = true; });
    none("other code there: no row, logged", "not the one known", [](FakeState& s) { s.otherCode = true; });
    none("the events can't be hooked: no row, logged", "menu's events", [](FakeState& s) { s.refuseEvents = true; });
    none("the layout can't be hooked: no row and no hook left", "menu's layout", [](FakeState& s) { s.refuseReader = true; });
    none("another mod's hook is there already: no row, logged", "another mod", [](FakeState& s) { s.jumped = true; });
    { Hook h(L"new"); h.state().major = 2; check(h.load() && h.state().initStatus == VISE_ERR_ABI_MISMATCH && h.menuRows() == 1, "ViceHook's VISE host refused: its shutdown call leaves the row"); h.unload(); }
    { Hook old(L"old"), h(L"new"); check(h.load() && h.menuRows() == 1 && old.state().log.empty(), "two ViceHook.dll loaded: the one that called is used"); h.unload(); }
}

void bothHosts() {
    {
        ViseCore core; Vise v; Hook old(L"old"), h(L"new");
        check(v.load() == VISE_OK && h.load() && v.rows == 1 && h.menuRows() == 0 && h.state().hooks == 0, "VISE first: exactly one row, VISE's, and no hooks");
        check(has(h.state().log, "VISE is in the game"), "the mods copy says why it adds none");
        h.unload(); h.load();
        check(v.rows == 1 && h.menuRows() == 0, "after a ViceHook reload: still exactly one row");
        h.unload(); v.shutdown();
    }
    {
        ViseCore core; Vise v; Hook h(L"new");
        check(h.load() && h.menuRows() == 0 && v.load() == VISE_OK && v.rows == 1, "ViceHook's copy first, vise_core.dll loaded: one row, VISE's");
        h.unload(); v.shutdown();
    }
    {
        Hook h(L"new"); h.load(); ViseCore core; Vise v;
        check(h.menuRows() == 1, "vise_core.dll loads after ViceHook: until then our own row");
        check(v.load() == VISE_OK && v.rows == 1 && h.menuRows() == 0, "then VISE's row replaces it: exactly one");
        check(h.state().hooks == 2 && h.press() == 0, "the hooks stay under VISE's and only pass things on");
        check(h.unload() == 0, "and the mods copy still unloads cleanly");
        v.shutdown();
    }
    {
        Hook h(L"new"); h.load(); ViseCore core; Vise v; v.capability = 0;
        check(v.load() == VISE_OK && v.rows == 0 && h.menuRows() == 1, "a late VISE without pause menu: our own row stays");
        h.unload();
    }
}

void windowChoice() {
    HWND game = makeWindow(L"sgaWindowClass", 100), big = makeWindow(L"ExitGameTestBig", 900);
    HWND hidden = makeWindow(L"sgaWindowClass", 950, 0, nullptr, false), owned = makeWindow(L"sgaWindowClass", 960, 0, big);
    { Vise v; v.load(); v.press(); check(only(closedNow(), game), "the game's class wins over a bigger window, a hidden one and an owned one"); v.shutdown(); }
    DestroyWindow(owned), DestroyWindow(hidden), DestroyWindow(game);
    HWND small = makeWindow(L"ExitGameTestSmall", 200);
    HWND overlay = makeWindow(L"ExitGameTestOverlay", 990, WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    { Vise v; v.load(); v.press(); check(only(closedNow(), big) && has(v.log, "largest"), "no window of the game's class: the largest plain one, not the overlay"); v.shutdown(); }
    DestroyWindow(big), DestroyWindow(small);
    { Vise v; v.load(); v.press(); check(closedNow().empty() && has(v.log, "was not found"), "only an overlay: nothing closed"); v.shutdown(); }
    DestroyWindow(overlay);
    game = makeWindow(L"sgaWindowClass", 100);
    {
        Vise v; v.load();
        int n = 0;  // a full queue is the one way to make Windows refuse a message to a good window
        while (n < 200000 && PostMessageW(game, WM_APP, 0, 0)) n++;
        v.press();
        check(n < 200000 && has(v.log, "refused"), "the message is refused: logged");
        check(closedNow().empty(), "and nothing closed");
        v.press();
        check(only(closedNow(), game), "and another press works");
        v.shutdown();
    }
    DestroyWindow(game);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);  // a crash must not lose the lines before it
    if (argc < 2) return printf("usage: exitgame_test <build folder>\\ (needs plugins\\ and mods\\ copies of ExitGame.asi in it)\n"), 2;
    wchar_t full[MAX_PATH];
    GetFullPathNameW(argv[1], MAX_PATH, full, nullptr);
    g_dir = std::wstring(full) + L"\\";
    const std::wstring asi = g_dir + L"Release\\ExitGame.asi";
    CreateDirectoryW((g_dir + L"copies").c_str(), nullptr);
    CreateDirectoryW((g_dir + L"copies\\plugins").c_str(), nullptr);
    CreateDirectoryW((g_dir + L"copies\\mods").c_str(), nullptr);
    g_plugins = g_dir + L"copies\\plugins\\ExitGame.asi", g_mods = g_dir + L"copies\\mods\\ExitGame.asi";
    if (!CopyFileW(asi.c_str(), g_plugins.c_str(), FALSE) || !CopyFileW(asi.c_str(), g_mods.c_str(), FALSE))
        return printf("FAIL: can't copy ExitGame.asi (Windows error %lu)\n", GetLastError()), 2;
    group("The file", fileChecks);
    group("VISE alone", viseAlone);
    group("VISE that can't take the row", viseTooOld);
    group("The row in the menu's layout", layoutRow);
    group("ViceHook alone, and its reload", hookAlone);
    group("ViceHook or a game that can't take the row", hookTrouble);
    group("Both in the game", bothHosts);
    group("Which window is closed", windowChoice);
    printf("A reload while the menu is being read\n");
    reloadInTheMiddle();
    printf("%s %d of %d\n", g_pass == g_total ? "PASS" : "FAIL", g_pass, g_total);
    return g_pass == g_total ? 0 : 1;
}
