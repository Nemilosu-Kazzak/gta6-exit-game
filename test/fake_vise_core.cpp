// Stands for vise_core.dll: the mod only looks whether a module of that name is loaded.
extern "C" __declspec(dllexport) int fakeViseCore() { return 1; }
