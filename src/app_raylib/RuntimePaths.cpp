#include "RuntimePaths.hpp"
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace farm {
    WindowArea WindowWorkArea(void* window,WindowArea fallback) {
#ifdef _WIN32
        auto handle=static_cast<HWND>(window);MONITORINFO monitor{sizeof(MONITORINFO)};RECT outer{},client{};POINT origin{};
        if(GetMonitorInfoW(MonitorFromWindow(handle,MONITOR_DEFAULTTONEAREST),&monitor) && GetWindowRect(handle,&outer) &&
           GetClientRect(handle,&client) && ClientToScreen(handle,&origin)) {
            return {monitor.rcWork.left,monitor.rcWork.top,monitor.rcWork.right-monitor.rcWork.left,monitor.rcWork.bottom-monitor.rcWork.top,
                origin.x-outer.left,origin.y-outer.top,outer.right-origin.x-client.right,outer.bottom-origin.y-client.bottom};
        }
#endif
        return fallback;
    }
    std::filesystem::path ApplicationDirectory() {
#ifdef _WIN32
        //单独放在此文件，避免Windows.h里的DrawText/CloseWindow与Raylib函数名冲突
        wchar_t path[32768]{};
        DWORD length = GetModuleFileNameW(nullptr, path, 32768);
        if (length == 0 || length >= 32768) throw std::runtime_error("Cannot locate executable");
        return std::filesystem::path(path).parent_path();
#else
        return std::filesystem::canonical("/proc/self/exe").parent_path();
#endif
    }
}
