// A stand-in for ViceHook 0.29.2 (src/core.cpp, src/visehost.cpp, src/pause.cpp): loads the .asi, calls its
// ViceHookOnLoad and then its vise_plugin_init, and undoes it all in the same order on a reload.
// Built with FAKE_OLD it is one without pause rows, like the ViceHook.dll that VISE brings.
#define VICEHOOK_BUILDING
#include "fake.h"
#include <cstdio>
#include <cstring>
#include <string>

namespace {
FakeState g_state;
// ---- the game: an image with only the pages the mod looks at, and its two functions
constexpr size_t kReader = 0x9DF920, kEvents = 0x1B96760, kImage = 0x1C00000;
struct Hook {
    int id;
    void* target;
    void* detour;
    void* trampoline;
} g_hook[4];
int g_nextId = 1;
uint8_t* g_image;

void stopHere(HANDLE until) { SetEvent(g_state.stopped), WaitForSingleObject(until, 10000); }
// Like MinHook's: the way to the game's own function, which is gone once the hook is removed
void* makeTrampoline(void* to) {
    auto p = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    const uint8_t jump[] = {0xFF, 0x25, 0, 0, 0, 0};
    memcpy(p, jump, 6), memcpy(p + 6, &to, 8);
    return p;
}
void drop(Hook& h) {
    if (h.id) VirtualFree(h.trampoline, 0, MEM_RELEASE);
    h = Hook{};
}

uint64_t gameReader(void*, void*, const uint8_t* data, int size, uint64_t a5, uint64_t a6) {
    if (g_state.stopInGame) stopHere(g_state.stopInGame);
    g_state.reads++;
    g_state.layout.assign(data && size > 0 ? static_cast<size_t>(size) : 0, '\0');
    SIZE_T got = 0;  // some tests give a bad address
    if (!ReadProcessMemory(GetCurrentProcess(), data, g_state.layout.data(), g_state.layout.size(), &got)) g_state.layout.clear();
    return a5 * 100 + a6;  // so a test sees that everything came through
}
uint8_t gameEvents(void*, uint32_t, const uint32_t*) { return g_state.posts++, uint8_t{0}; }

void makeImage() {
    if (!g_image) g_image = static_cast<uint8_t*>(VirtualAlloc(nullptr, kImage, MEM_RESERVE, PAGE_NOACCESS));
    for (size_t at : {size_t{0}, kReader, kEvents}) VirtualAlloc(g_image + at, 0x100, MEM_COMMIT, PAGE_READWRITE);
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(g_image);
    dos->e_magic = IMAGE_DOS_SIGNATURE, dos->e_lfanew = 0x80;
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(g_image + 0x80);
    nt->Signature = IMAGE_NT_SIGNATURE, nt->FileHeader.TimeDateStamp = g_state.otherBuild ? 1 : 1794606036;
    const uint8_t reader[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x38, 0x01, 0, 0, 0x41, 0x81, 0x38, 0x50, 0x53, 0x49, 0x4E};
    const uint8_t events[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x78};
    memcpy(g_image + kReader, reader, sizeof(reader)), memcpy(g_image + kEvents, events, sizeof(events));
    if (g_state.otherCode) g_image[kReader + 9] = 0x77;
    if (g_state.jumped)
        for (size_t at : {kReader, kEvents}) memcpy(g_image + at, "\xE9\x01\x02\x03\x04", 5);
}
void* detourAt(size_t rva) {
    for (const Hook& h : g_hook)
        if (h.id && h.target == g_image + rva) return h.detour;
    return nullptr;
}
void (*g_unload)();
HMODULE g_plugin;
vise_host_api_v1 g_host;

void VISE_CALL hLog(void*, vise_log_level_t, vise_str_view_t m) { g_state.log += std::string(m.data, m.len) + "\n"; }
vise_status_t VISE_CALL hQuery(void*, vise_str_view_t, int32_t* out) { return *out = 0, VISE_OK; }
vise_status_t VISE_CALL hRegister(void*, const vise_pause_entry_desc_v1*, vise_handle_t*) {
    g_state.viseRegisterCalls++;
    return VISE_ERR_NOT_SUPPORTED;
}
vise_status_t VISE_CALL hUnregister(void*, vise_handle_t) { return VISE_ERR_NOT_FOUND; }
void shutdownPlugin() {
    if (auto down = reinterpret_cast<vise_plugin_shutdown_fn>(GetProcAddress(g_plugin, "vise_plugin_shutdown"))) down(&g_host);
}
}  // namespace

VH_API void logLine(const char* line) {
    g_state.log += std::string(line) + "\n";
    if (g_state.stopInMod && strstr(line, "row put in")) stopHere(g_state.stopInMod);
}
VH_API uint32_t getHookVersion() { return 0x001D02; }
VH_API void unloadHandlerRegister(HMODULE, void (*fn)()) { g_unload = fn; }

#ifndef FAKE_OLD
VH_API int pauseRowAdd(const char*, const char*, VhPauseRowFn, void*) { return ++g_state.rows; }
#endif
VH_API void* getGameImage(size_t* size) { return *size = g_state.noImage ? 0 : kImage, g_state.noImage ? nullptr : g_image; }
VH_API BOOL memRead(const void* at, void* out, size_t size) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), at, out, size, &got) && got == size;
}
VH_API int hookInstall(HMODULE, void* target, void* detour, void** original, const void*, int) {
    const bool reader = target == g_image + kReader;
    if ((!reader && target != g_image + kEvents) || (reader ? g_state.refuseReader : g_state.refuseEvents)) return 0;
    for (Hook& h : g_hook)
        if (!h.id) {
            *original = makeTrampoline(reader ? reinterpret_cast<void*>(gameReader) : reinterpret_cast<void*>(gameEvents));
            h = {g_nextId++, target, detour, *original}, g_state.hooks++;
            return h.id;
        }
    return 0;
}
VH_API BOOL hookRemove(int id) {
    for (Hook& h : g_hook)
        if (id && h.id == id) return drop(h), g_state.hooks--, TRUE;
    return FALSE;
}

extern "C" __declspec(dllexport) FakeState* fakeState() { return &g_state; }

// The game reads a layout, or posts a menu event
extern "C" __declspec(dllexport) uint64_t fakeRead(const uint8_t* data, int size) {
    auto fn = reinterpret_cast<decltype(&gameReader)>(detourAt(kReader));
    return (fn ? fn : gameReader)(nullptr, nullptr, data, size, 7, 9);
}
extern "C" __declspec(dllexport) int fakePost(uint32_t channel, const uint32_t* payload) {
    auto fn = reinterpret_cast<decltype(&gameEvents)>(detourAt(kEvents));
    return (fn ? fn : gameEvents)(nullptr, channel, payload);
}

extern "C" __declspec(dllexport) HMODULE fakeLoad(const wchar_t* path) {
    makeImage();
    g_plugin = LoadLibraryW(path);
    if (!g_plugin) return nullptr;
    __try {  // as core.cpp's callOnLoad, so the call is not a tail call
        if (auto onLoad = reinterpret_cast<void (*)()>(GetProcAddress(g_plugin, "ViceHookOnLoad"))) onLoad();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_state.faulted = true;
    }
    g_host = {};
    g_host.size = sizeof(g_host), g_host.abi_major = g_state.major, g_host.abi_minor = 8;
    g_host.log = hLog, g_host.query_capability = hQuery;
    g_host.register_pause_entry = hRegister, g_host.unregister_pause_entry = hUnregister;
    vise_plugin_info_v1 info{};
    auto init = reinterpret_cast<vise_plugin_entry_fn>(GetProcAddress(g_plugin, "vise_plugin_init"));
    g_state.initStatus = init(&g_host, &info);
    if (g_state.initStatus != VISE_OK) shutdownPlugin();
    return g_plugin;
}

// The first half of reloadPlugins. The hooks the plugin left are counted before ViceHook would drop them itself.
extern "C" __declspec(dllexport) int fakeUnload() {
    if (g_unload) g_unload();
    g_unload = nullptr;
    shutdownPlugin();
    const int left = g_state.hooks;
    for (Hook& h : g_hook) drop(h);
    g_state.hooks = 0;
    FreeLibrary(g_plugin);
    g_plugin = nullptr;
    return left;
}
