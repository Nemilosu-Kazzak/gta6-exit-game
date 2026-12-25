// Exit Game: an "Exit Game" row in the game's own pause menu. One press closes the game, like Alt+F4.
//
// One file for two places. Each copy adds the row only in its own case, so there is never more than one:
//   - vodka\plugins\ExitGame.asi, loaded by VISE: vise_plugin_init registers a VISE pause entry.
//   - vodka\mods\ExitGame.asi, loaded by ViceHook: ViceHookOnLoad hooks two game functions, only without VISE. One reads
//     the menu's layout (the row goes in there, menu_row.h), the other posts the menu's events (a press of the row).
//     ViceHook's own pauseRowAdd is not used: its row is a copy of Settings that lights up and opens with it.
//
// It has no script, no keys, no DllMain and calls no natives. ViceHook's functions are looked up with GetProcAddress:
// importing ViceHook.dll would stop the file from loading under VISE alone.
#include <windows.h>
#include <intrin.h>
#include <psapi.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "main.h"  // ViceHook 0.29.2: types only, nothing linked
#include "vise.h"  // VISE 0.9.10
#include "menu_row.h"

#define MOD_NAME "Exit Game"
#define MOD_VERSION "1.0"

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {
constexpr char kLabel[] = "Exit Game";
constexpr ULONGLONG kPressAgainMs = 5000;  // presses this soon after a sent message are ignored; later ones try again
constexpr uint16_t kViseMinor = 5;                   // the first VISE interface with pause menu entries

using LogLineFn = decltype(&logLine);
using HookInstallFn = decltype(&hookInstall);
using HookRemoveFn = decltype(&hookRemove);
using ImageFn = decltype(&getGameImage);
using MemReadFn = decltype(&memRead);
using UnloadHandlerFn = decltype(&unloadHandlerRegister);

std::atomic<LogLineFn> g_logLine;                // ViceHook's log, when ViceHook loaded this copy
std::atomic<const vise_host_api_v1*> g_viseHost;  // VISE's table, when VISE did
std::atomic<bool> g_menuOn;      // the ViceHook copy's row: off, the two hooks only pass everything on
vise_handle_t g_viseEntry;       // id 0: none. Only touched in init and shutdown
bool g_viceHookDoor;             // ViceHook runs this copy, so vise_plugin_init has nothing to do
std::atomic<ULONGLONG> g_sentAt;  // when the close message was sent, 0: not sent

HMODULE self() { return reinterpret_cast<HMODULE>(&__ImageBase); }

void say(const char* format, ...) {
    char line[320] = "[ExitGame] ";
    const size_t start = strlen(line);
    va_list args;
    va_start(args, format);
    vsnprintf(line + start, sizeof(line) - start, format, args);
    va_end(args);
    if (const LogLineFn log = g_logLine) log(line);
    else if (const vise_host_api_v1* host = g_viseHost) host->log(host->ctx, VISE_LOG_INFO, {line, strlen(line)});
}

template <typename Fn>
Fn find(HMODULE module, const char* name) {
    return module ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(module, name))) : nullptr;
}

// ---------- Closing the game ----------

struct Search {
    HWND game = nullptr, other = nullptr;
    LONGLONG gameArea = -1, otherArea = 0;  // a fallback window has to have a size
};

BOOL CALLBACK lookAtWindow(HWND window, LPARAM param) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (process != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
    wchar_t name[64] = L"";
    GetClassNameW(window, name, ARRAYSIZE(name));
    RECT r{};
    GetWindowRect(window, &r);
    const LONGLONG area = static_cast<LONGLONG>(r.right - r.left) * (r.bottom - r.top);
    Search& s = *reinterpret_cast<Search*>(param);
    if (!wcscmp(name, L"sgaWindowClass")) {
        if (area > s.gameArea) s.game = window, s.gameArea = area;
        return TRUE;
    }
    // Not the game's class. Overlays and consoles live in this process too and are never the window to close.
    const LONG_PTR ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT)) return TRUE;
    if (!wcscmp(name, L"ConsoleWindowClass") || !wcscmp(name, L"PseudoConsoleWindow")) return TRUE;
    if (area > s.otherArea) s.other = window, s.otherArea = area;
    return TRUE;
}

// Runs on the game's UI thread, so nothing here waits: the message is only put in the window's queue.
void press() {
    const ULONGLONG now = GetTickCount64();
    ULONGLONG sent = g_sentAt;
    if ((sent && now - sent < kPressAgainMs) || !g_sentAt.compare_exchange_strong(sent, now)) return;
    Search s;
    EnumWindows(lookAtWindow, reinterpret_cast<LPARAM>(&s));
    const HWND window = s.game ? s.game : s.other;
    if (!window) {
        say("pressed, but the game's window was not found: nothing closed");
        g_sentAt = 0;
        return;
    }
    if (!PostMessageW(window, WM_CLOSE, 0, 0)) {
        say("pressed, but the close message was refused (Windows error %lu): nothing closed", GetLastError());
        g_sentAt = 0;
        return;
    }
    say("pressed: close message sent to window %p%s", static_cast<void*>(window),
        s.game ? "" : " (no window of the game's class: the largest one)");
}

// ---------- Door 1: VISE ----------

int32_t VISE_CALL onViseSelect(void*, vise_handle_t) {
    press();
    return 1;  // handled: 0 would open Settings
}

// Asks for a row of its own in the main list, with the game's Quit icon. Without VISE_PAUSE_ENTRY_FLAG_TOP_LEVEL, VISE
// puts the row inside its "VISE Plugins" menu. Older versions refuse what they don't know, so each try asks for less.
vise_status_t registerRow(const vise_host_api_v1* host, vise_handle_t* entry, const char** place) {
    vise_pause_entry_desc_v1 row{};
    row.size = sizeof(row);
    row.flags = VISE_PAUSE_ENTRY_FLAG_TOP_LEVEL;
    row.label = {kLabel, sizeof(kLabel) - 1};
    row.on_select = onViseSelect;
    row.icon_kind = VISE_PAUSE_ICON_STOCK;
    row.icon_index = 6;  // the game's Quit icon
    *place = "in the main list";
    vise_status_t status = host->register_pause_entry(host->ctx, &row, entry);
    if (status == VISE_OK) return status;
    row.icon_kind = VISE_PAUSE_ICON_DEFAULT;
    row.icon_index = 0;
    status = host->register_pause_entry(host->ctx, &row, entry);
    if (status == VISE_OK) return status;
    row.size = VISE_PAUSE_ENTRY_DESC_V15_SIZE;
    row.flags = VISE_PAUSE_ENTRY_FLAG_NONE;
    *place = "where this VISE puts it: it refused a place in the main list";
    return host->register_pause_entry(host->ctx, &row, entry);
}

// Another copy of this file in the game may have a ViceHook row, if VISE started after ViceHook. VISE's row replaces it.
void dropRowsOfOtherCopies() {
    static HMODULE modules[2048];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes)) return;
    const DWORD count = (bytes < sizeof(modules) ? bytes : static_cast<DWORD>(sizeof(modules))) / sizeof(HMODULE);
    for (DWORD i = 0; i < count; i++) {
        HMODULE held = nullptr;  // a reference, so that a reload can't unload it during the call
        if (modules[i] == self() ||
            !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(modules[i]), &held))
            continue;
        if (const auto drop = find<void (*)()>(held, "ExitGameDropViceHookRow")) drop();
        FreeLibrary(held);
    }
}

// ---------- Door 2: ViceHook ----------

// Build 1.0.2.1 only. Both functions are checked by their first bytes before anything is hooked.
constexpr uint32_t kBuild = 1794606036;
constexpr size_t kReadLayout = 0x9DF920;  // reads an interface layout from memory, and keeps none of its bytes
constexpr size_t kPostEvent = 0x1B96760;  // posts an interface event: manager, channel, six numbers
constexpr uint8_t kReadLayoutBytes[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x38, 0x01,
                                        0x00, 0x00, 0x41, 0x81, 0x38, 0x50, 0x53, 0x49, 0x4E};
constexpr uint8_t kPostEventBytes[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                       0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x78};
constexpr int kMostLayout = 4 << 20;  // the pause menu's is about 0.1 MB

using ReadLayoutFn = uint64_t (*)(void*, void*, const uint8_t*, int, uint64_t, uint64_t);
using PostEventFn = uint8_t (*)(void*, uint32_t, const uint32_t*);
ReadLayoutFn g_readLayout;  // the game's own functions, set by hookInstall before a hook is live
PostEventFn g_postEvent;
HookRemoveFn g_hookRemove;
int g_readHook, g_postHook;  // 0: none
std::atomic<int> g_inside;   // calls in our hooks now: the file must stay until they are out
std::atomic<int> g_said;     // layouts logged

struct Inside {
    Inside() { g_inside++; }
    ~Inside() { g_inside--; }
};

bool holds(const uint8_t* data, size_t size, const char* text, size_t length) {
    const uint8_t* end = data + size;
    return std::search(data, end, text, text + length) != end;
}
// The game reads thousands of layouts; this lets only the pause menu's through. No C++ objects here: it has a __try.
bool isPauseMenu(const uint8_t* data, int size) {
    if (!data || size < 64 || size > kMostLayout) return false;
    __try {
        return !memcmp(data, "RBF0", 4) &&
               holds(data, static_cast<size_t>(size), menurow::kSettingsRow, sizeof(menurow::kSettingsRow) - 1) &&
               holds(data, static_cast<size_t>(size), menurow::kScreen, sizeof(menurow::kScreen) - 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool withRow(const uint8_t* data, int size, std::vector<uint8_t>& changed) {
    try {
        std::string why, note;
        const bool ok = menurow::addRow(data, static_cast<size_t>(size), kLabel, changed, why, note);
        if (g_said++ < 5) {  // the game reads the layout again when the menu opens
            if (ok) say("row put in the pause menu, after Settings (%d bytes to %zu; %s)", size, changed.size(), note.c_str());
            else say("no row: the pause menu is left as it is (%s)", why.c_str());
        }
        return ok;
    } catch (...) {
        return false;  // no memory: the game gets its own layout
    }
}

uint64_t onReadLayout(void* loader, void* out, const uint8_t* data, int size, uint64_t a5, uint64_t a6) {
    const Inside inside;
    std::vector<uint8_t> changed;  // has to live until the game has read it
    if (g_menuOn && isPauseMenu(data, size) && withRow(data, size, changed))
        return g_readLayout(loader, out, changed.data(), static_cast<int>(changed.size()), a5, a6);
    return g_readLayout(loader, out, data, size, a5, a6);
}

uint8_t onPostEvent(void* manager, uint32_t channel, const uint32_t* payload) {
    const Inside inside;
    if (g_menuOn && menurow::isOurPress(channel, payload)) {
        press();
        return 1;  // taken: the game has no use for it
    }
    return g_postEvent(manager, channel, payload);
}

// VISE came later and has the row now. The hooks stay and only pass everything on.
void dropViceHookRow() {
    if (g_menuOn.exchange(false)) say("row removed");
}

bool allOut() {
    const ULONGLONG until = GetTickCount64() + 500;
    while (g_inside && GetTickCount64() < until) Sleep(1);
    return !g_inside;
}

// Removing a hook frees the code g_readLayout and g_postEvent point to, so calls inside have to be out before it, and
// again before the file goes. A call that doesn't come out keeps the file in memory: ViceHook loads a copy each time.
void beforeUnload() {
    dropViceHookRow();
    bool out = allOut();
    if (out) {
        if (g_readHook) g_hookRemove(g_readHook);
        if (g_postHook) g_hookRemove(g_postHook);
        g_readHook = g_postHook = 0;
        out = allOut();
    }
    if (out) return;
    HMODULE kept = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&__ImageBase), &kept);
    say("the game is still in the menu's code: this copy stays in memory until the game closes");
}

// Null when the game's own bytes are there. Never on top of another mod's hook (a jump, 0xE9): unloading the two in the
// wrong order would leave a jump into nothing.
template <size_t N>
const char* notKnown(MemReadFn read, const uint8_t* at, const uint8_t (&bytes)[N]) {
    uint8_t have[N];
    if (!read(at, have, N)) return "the game's menu code can't be read";
    if (!memcmp(have, bytes, N)) return nullptr;
    return have[0] == 0xE9 ? "another mod is already changing the pause menu" : "the game's menu code is not the one known";
}

// Null when the row is in place, else why not. The press goes first: a row that does nothing must never show.
const char* startMenu(HMODULE host) {
    const auto install = find<HookInstallFn>(host, "hookInstall");
    const auto image = find<ImageFn>(host, "getGameImage");
    const auto read = find<MemReadFn>(host, "memRead");
    g_hookRemove = find<HookRemoveFn>(host, "hookRemove");
    if (!install || !image || !read || !g_hookRemove) return "this ViceHook can't hook game functions";
    size_t size = 0;
    auto* base = static_cast<uint8_t*>(image(&size));
    if (!base || size < kPostEvent + sizeof(kPostEventBytes)) return "ViceHook has not found the game";
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!read(base, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
        !read(base + dos.e_lfanew, &nt, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.TimeDateStamp != kBuild)
        return "this is not game build 1.0.2.1";
    if (const char* why = notKnown(read, base + kPostEvent, kPostEventBytes)) return why;
    if (const char* why = notKnown(read, base + kReadLayout, kReadLayoutBytes)) return why;
    g_postHook = install(self(), base + kPostEvent, reinterpret_cast<void*>(onPostEvent),
                         reinterpret_cast<void**>(&g_postEvent), nullptr, 0);
    if (!g_postHook) return "ViceHook could not hook the menu's events";
    g_readHook = install(self(), base + kReadLayout, reinterpret_cast<void*>(onReadLayout),
                         reinterpret_cast<void**>(&g_readLayout), nullptr, 0);
    if (!g_readHook) {
        g_hookRemove(g_postHook);
        g_postHook = 0;
        return "ViceHook could not hook the menu's layout";
    }
    g_menuOn = true;
    return nullptr;
}
}  // namespace

extern "C" __declspec(dllexport) void ExitGameDropViceHookRow() { dropViceHookRow(); }

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!host || !info || host->size < offsetof(vise_host_api_v1, log) + sizeof(host->log) ||
        host->abi_major != VISE_ABI_MAJOR)
        return VISE_ERR_ABI_MISMATCH;
    static constexpr char name[] = MOD_NAME, version[] = MOD_VERSION, author[] = "ModDev";
    *info = {sizeof(*info), VISE_ABI_MAJOR, kViseMinor, {name, sizeof(name) - 1}, {version, sizeof(version) - 1},
             {author, sizeof(author) - 1}};
    // ViceHook calls this too, right after ViceHookOnLoad, which has already done what there was to do
    if (g_viceHookDoor) return VISE_OK;
    g_viseHost = host;
    if (host->abi_minor < kViseMinor ||
        host->size < offsetof(vise_host_api_v1, unregister_pause_entry) + sizeof(host->unregister_pause_entry)) {
        say("no row: this VISE interface (%u.%u, %u bytes) has no pause menu entries", host->abi_major,
            host->abi_minor, host->size);
        return VISE_OK;
    }
    static constexpr char capability[] = "pause_menu";
    int32_t present = 0;
    if (host->query_capability(host->ctx, {capability, sizeof(capability) - 1}, &present) != VISE_OK || !present) {
        say("no row: the pause menu is not available from this host");
        return VISE_OK;
    }
    vise_handle_t entry{};
    const char* place = "";
    const vise_status_t status = registerRow(host, &entry, &place);
    if (status != VISE_OK) {
        say("no row: VISE refused it (%s)", vise_status_name(status));
        return VISE_OK;
    }
    g_viseEntry = entry;
    say("row added through VISE, %s", place);
    dropRowsOfOtherCopies();
    return VISE_OK;
}

// Leaves the ViceHook row alone: ViceHook also calls this when vise_plugin_init fails, and then the row must stay.
VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1*) {
    const vise_host_api_v1* host = g_viseHost;
    if (host && vise_handle_valid(g_viseEntry)) {
        host->unregister_pause_entry(host->ctx, g_viseEntry);
        g_viseEntry = {};
        say("row removed");
    }
    g_viseHost = nullptr;
}

extern "C" __declspec(dllexport) void ViceHookOnLoad() {
    // The ViceHook that called, not the first ViceHook.dll found: VISE brings one of its own, without pause rows
    HMODULE host = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       static_cast<LPCWSTR>(_ReturnAddress()), &host);
    g_logLine = find<LogLineFn>(host, "logLine");
    g_viceHookDoor = find<void*>(host, "pauseRowAdd") != nullptr;  // not VISE's own ViceHook.dll, which has none
    if (GetModuleHandleW(L"vise_core.dll")) {
        say("VISE is in the game: this copy adds no row, the one in the plugins folder does. No button? Run install.ps1 again");
        return;
    }
    if (!g_viceHookDoor) {
        say("no row: this ViceHook is too old (0.28.1 or newer is needed)");
        return;
    }
    if (const auto onUnload = find<UnloadHandlerFn>(host, "unloadHandlerRegister")) onUnload(self(), beforeUnload);
    if (const char* why = startMenu(host)) say("no row: %s", why);
    else say("ready: the row goes in when the game reads its pause menu");
}
