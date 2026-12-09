// WinMM API forwarder and timer proxy (separate translation unit for fast incremental builds).
#include <windows.h>
#include <mmsystem.h>
#include <string>

static HMODULE g_real_winmm = nullptr;

static void EnsureRealWinmm()
{
    if (g_real_winmm) return;
    wchar_t system_path[MAX_PATH] = {};
    GetSystemDirectoryW(system_path, MAX_PATH);
    std::wstring path(system_path);
    path += L"\\winmm.dll";
    g_real_winmm = LoadLibraryW(path.c_str());
}

// Every other WinMM export is a thunk (build/winmm_forward.h) that jumps to the
// system DLL's function, resolved on first call and cached.
extern "C" UINT __cdecl WosForwardMissing() { return 0; }
static void *WosForwardResolve(unsigned index, const char *const *names, void **table)
{
    EnsureRealWinmm();
    void *target = g_real_winmm ? reinterpret_cast<void *>(GetProcAddress(g_real_winmm, names[index])) : nullptr;
    if (!target) target = reinterpret_cast<void *>(&WosForwardMissing);
    table[index] = target;
    return target;
}
#include "../build/winmm_forward.h"

extern "C" MMRESULT WINAPI proxy_timeSetEvent(UINT delay, UINT resolution, LPTIMECALLBACK callback, DWORD_PTR user, UINT event)
{
    EnsureRealWinmm();
    using Fn = MMRESULT(WINAPI *)(UINT, UINT, LPTIMECALLBACK, DWORD_PTR, UINT);
    static Fn function = g_real_winmm ? reinterpret_cast<Fn>(GetProcAddress(g_real_winmm, "timeSetEvent")) : nullptr;
    return function ? function(delay, resolution, callback, user, event) : 0;
}

extern "C" MMRESULT WINAPI proxy_timeKillEvent(UINT timer)
{
    EnsureRealWinmm();
    using Fn = MMRESULT(WINAPI *)(UINT);
    static Fn function = g_real_winmm ? reinterpret_cast<Fn>(GetProcAddress(g_real_winmm, "timeKillEvent")) : nullptr;
    return function ? function(timer) : TIMERR_NOCANDO;
}

// Placeholder so the linker can bind the mmsystemGetVersion forwarder in the .def file;
// winmm.lib does not ship an import stub for this legacy export.
extern "C" UINT WINAPI mmsystemGetVersion(void)
{
    return 0;
}

