// Foreground Raw Input takeover adapted from Reflex2 FrameWarp ReShade.
// Copyright (c) 2026 chasmlol. MIT License; see third_party/licenses/Reflex2-FrameWarp-ReShade-MIT.txt.
#include "addon/foreground_mouse.hpp"
#include <windows.h>
#include <atomic>
#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include "shared/protocol.hpp"

namespace fw {
namespace {
using GetRawInputDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using RegisterRawInputDevicesFn = BOOL(WINAPI*)(PCRAWINPUTDEVICE, UINT, UINT);

constexpr std::uintptr_t kSyntheticMask = 0xFF00000000000000ull;
constexpr std::uintptr_t kSyntheticTag  = 0xA700000000000000ull;
constexpr std::size_t kPacketCount = 4096;

std::atomic<Shared*> g_shared{nullptr};
std::atomic<HWND> g_window{nullptr};
std::atomic<HWND> g_game_window{nullptr};
std::atomic<HWND> g_mouse_target{nullptr};
std::atomic<DWORD> g_game_pid{0};
std::atomic<DWORD> g_mouse_flags{0};
std::atomic<bool> g_active{false};
std::atomic<bool> g_registered{false};
std::atomic<bool> g_capture_enabled{false};
std::atomic<bool> g_initial_registration{false};
std::mutex g_start_mutex;
std::atomic<std::uint64_t> g_packet_written{0};
std::array<RAWINPUT, kPacketCount> g_packets{};
HMODULE g_module = nullptr;
GetRawInputDataFn g_real_get_raw_input_data = nullptr;
RegisterRawInputDevicesFn g_real_register_raw_input_devices = nullptr;

void log_line(const char* message) { OutputDebugStringA(message); }

void** import_slot(HMODULE module, const char* dll, const char* name) {
    if (!module) return nullptr;
    auto* base = reinterpret_cast<std::uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return nullptr;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
    const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress) return nullptr;
    for (auto imports = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
         imports->Name != 0; ++imports) {
        if (_stricmp(reinterpret_cast<const char*>(base + imports->Name), dll) != 0 || !imports->OriginalFirstThunk)
            continue;
        auto names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + imports->OriginalFirstThunk);
        auto slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imports->FirstThunk);
        for (; names->u1.AddressOfData != 0; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const auto* by_name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(by_name->Name), name) == 0)
                return reinterpret_cast<void**>(&slots->u1.Function);
        }
    }
    return nullptr;
}

void* patch_import(HMODULE module, const char* dll, const char* name, void* replacement) {
    void** slot = import_slot(module, dll, name);
    if (!slot) return nullptr;
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return nullptr;
    void* previous = InterlockedExchangePointer(reinterpret_cast<void* volatile*>(slot), replacement);
    VirtualProtect(slot, sizeof(void*), old, &old);
    return previous;
}

bool has_import(HMODULE module, const char* name) {
    return import_slot(module, "USER32.dll", name) != nullptr;
}

LRESULT CALLBACK mouse_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message != WM_INPUT || !g_real_get_raw_input_data)
        return DefWindowProcW(window, message, wparam, lparam);

    RAWINPUT raw{};
    UINT bytes = sizeof(raw);
    const UINT read = g_real_get_raw_input_data(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &raw, &bytes,
                                                 sizeof(RAWINPUTHEADER));
    if (read != UINT(-1) && read >= sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE) &&
        raw.header.dwType == RIM_TYPEMOUSE) {
        HWND target = g_mouse_target.load(std::memory_order_acquire);
        const DWORD game_pid = g_game_pid.load(std::memory_order_acquire);
        DWORD foreground_pid = 0;
        if (HWND foreground = GetForegroundWindow())
            GetWindowThreadProcessId(foreground, &foreground_pid);
        const bool foreground_game = game_pid != 0 && foreground_pid == game_pid;
        const DWORD original_flags = g_mouse_flags.load(std::memory_order_acquire);
        const bool background_requested = (original_flags & (RIDEV_INPUTSINK | RIDEV_EXINPUTSINK)) != 0;
        if (!target) target = g_game_window.load(std::memory_order_acquire);

        if (target && IsWindow(target) && (foreground_game || background_requested)) {
            const std::uint64_t sequence = g_packet_written.load(std::memory_order_relaxed) + 1;
            g_packets[sequence % kPacketCount] = raw;
            g_packet_written.store(sequence, std::memory_order_release);
            const LPARAM synthetic = static_cast<LPARAM>(kSyntheticTag | (sequence & ~kSyntheticMask));
            const WPARAM input_kind = foreground_game ? RIM_INPUT : RIM_INPUTSINK;
            if (PostMessageW(target, WM_INPUT, input_kind, synthetic)) {
                if (g_capture_enabled.load(std::memory_order_acquire) &&
                    !(raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) &&
                    (raw.data.mouse.lLastX || raw.data.mouse.lLastY)) {
                    if (Shared* shared = g_shared.load(std::memory_order_acquire)) {
                        if (shared->magic == kMagic) {
                            const bool starting = InterlockedCompareExchange(
                                &shared->foreground_mouse.observed, kForegroundMouseStarting,
                                kForegroundMouseFallback) == kForegroundMouseFallback;
                            push_foreground_mouse_event(shared->foreground_mouse, qpc_now(),
                                                        raw.data.mouse.lLastX, raw.data.mouse.lLastY);
                            if (starting)
                                InterlockedExchange(&shared->foreground_mouse.observed, kForegroundMouseActive);
                        }
                    }
                }
            }
        }
    }
    // The real handle belongs to this helper window. The game's posted handle is synthetic.
    return DefWindowProcW(window, message, wparam, lparam);
}

DWORD WINAPI mouse_window_thread(void* ready_event) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    WNDCLASSW cls{};
    cls.lpfnWndProc = mouse_window_proc;
    cls.hInstance = g_module;
    cls.lpszClassName = L"XPARForegroundRawInput";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        SetEvent(static_cast<HANDLE>(ready_event));
        return 1;
    }
    HWND window = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0,
                                  HWND_MESSAGE, nullptr, g_module, nullptr);
    g_window.store(window, std::memory_order_release);
    SetEvent(static_cast<HANDLE>(ready_event));
    if (!window) return 1;
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}

BOOL WINAPI hooked_register_raw_input_devices(PCRAWINPUTDEVICE devices, UINT count, UINT size) {
    if (!g_real_register_raw_input_devices) return FALSE;
    // Only redirect registrations that existed when takeover was installed, or re-registrations
    // after the helper has already taken ownership. If the game registers later, leave its normal
    // WM_INPUT path untouched so the foreground observer remains a working fallback.
    if (!g_initial_registration.load(std::memory_order_acquire) &&
        !g_capture_enabled.load(std::memory_order_acquire))
        return g_real_register_raw_input_devices(devices, count, size);
    if (!devices || count == 0 || count > 64 || size != sizeof(RAWINPUTDEVICE))
        return g_real_register_raw_input_devices(devices, count, size);

    RAWINPUTDEVICE redirected[64];
    std::memcpy(redirected, devices, count * sizeof(RAWINPUTDEVICE));
    bool mouse_registration = false, remove_mouse = false;
    HWND target = nullptr;
    DWORD original_flags = 0;
    for (UINT i = 0; i < count; ++i) {
        auto& device = redirected[i];
        if (device.usUsagePage != 0x01 || device.usUsage != 0x02) continue;
        if (device.dwFlags & RIDEV_REMOVE) {
            remove_mouse = true;
            continue;
        }
        if ((device.dwFlags & (RIDEV_EXCLUDE | RIDEV_PAGEONLY)) != 0) continue;
        mouse_registration = true;
        original_flags = device.dwFlags;
        target = device.hwndTarget ? device.hwndTarget : g_game_window.load(std::memory_order_acquire);
        device.hwndTarget = g_window.load(std::memory_order_acquire);
        if (!(device.dwFlags & (RIDEV_INPUTSINK | RIDEV_EXINPUTSINK)))
            device.dwFlags |= RIDEV_INPUTSINK;
    }
    const BOOL result = g_real_register_raw_input_devices(redirected, count, size);
    if (result && mouse_registration) {
        g_mouse_target.store(target, std::memory_order_release);
        g_mouse_flags.store(original_flags, std::memory_order_release);
        g_registered.store(true, std::memory_order_release);
        // Do not disable an already-active producer when the game re-registers its mouse.
        // On first registration this remains false until the observer has been removed
        // and activate_foreground_mouse_takeover() explicitly enables the helper thread.
    } else if (result && remove_mouse) {
        g_mouse_target.store(nullptr, std::memory_order_release);
        g_registered.store(false, std::memory_order_release);
        // Keep takeover armed: a later registration can be redirected again without
        // switching back to a second producer while the observer is already shut down.
    }
    return result;
}

UINT WINAPI hooked_get_raw_input_data(HRAWINPUT input, UINT command, LPVOID data, PUINT size, UINT header_size) {
    if (!g_real_get_raw_input_data) return UINT(-1);
    const std::uintptr_t handle = reinterpret_cast<std::uintptr_t>(input);
    if ((handle & kSyntheticMask) != kSyntheticTag)
        return g_real_get_raw_input_data(input, command, data, size, header_size);

    const std::uint64_t sequence = handle & ~kSyntheticMask;
    const std::uint64_t newest = g_packet_written.load(std::memory_order_acquire);
    if (!sequence || sequence > newest || newest - sequence >= kPacketCount || !size ||
        header_size != sizeof(RAWINPUTHEADER) || (command != RID_INPUT && command != RID_HEADER)) {
        SetLastError(ERROR_INVALID_HANDLE);
        return UINT(-1);
    }
    const RAWINPUT& raw = g_packets[sequence % kPacketCount];
    const UINT required = command == RID_HEADER ? sizeof(RAWINPUTHEADER) : sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE);
    if (!data) { *size = required; return 0; }
    if (*size < required) {
        *size = required;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return UINT(-1);
    }
    std::memcpy(data, &raw, required);
    return required;
}
} // namespace

bool start_foreground_mouse_takeover(Shared* shared, HMODULE module) {
    if (!shared || shared->magic != kMagic || !module) return false;
    std::lock_guard<std::mutex> start_lock(g_start_mutex);
    if (g_active.load(std::memory_order_acquire)) {
        g_shared.store(shared, std::memory_order_release);
        return g_registered.load(std::memory_order_acquire);
    }
    g_shared.store(shared, std::memory_order_release);
    g_module = module;
    g_game_window.store(reinterpret_cast<HWND>(shared->game_hwnd), std::memory_order_release);
    g_game_pid.store(shared->producer_pid, std::memory_order_release);

    if (!g_window.load(std::memory_order_acquire)) {
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE thread = ready ? CreateThread(nullptr, 0, mouse_window_thread, ready, 0, nullptr) : nullptr;
        if (!thread || WaitForSingleObject(ready, 2000) != WAIT_OBJECT_0 ||
            !g_window.load(std::memory_order_acquire)) {
            if (thread) CloseHandle(thread);
            if (ready) CloseHandle(ready);
            log_line("XPAR: foreground Raw Input takeover could not create its message window; keeping observer fallback.\n");
            return false;
        }
        CloseHandle(thread); // The message thread intentionally lives for the game process lifetime.
        CloseHandle(ready);
    }

    HMODULE game = GetModuleHandleW(nullptr);
    // Buffered input cannot be forwarded by this backend; retain the non-invasive observer for such games.
    if (has_import(game, "GetRawInputBuffer")) {
        log_line("XPAR: game executable imports GetRawInputBuffer; foreground takeover skipped.\n");
        return false;
    }
    void** get_slot = import_slot(game, "USER32.dll", "GetRawInputData");
    void** register_slot = import_slot(game, "USER32.dll", "RegisterRawInputDevices");
    if (!get_slot || !register_slot) {
        log_line("XPAR: game executable does not import both Raw Input APIs; foreground takeover skipped.\n");
        return false;
    }
    g_real_get_raw_input_data = reinterpret_cast<GetRawInputDataFn>(*get_slot);
    g_real_register_raw_input_devices = reinterpret_cast<RegisterRawInputDevicesFn>(*register_slot);
    if (!g_real_get_raw_input_data || !g_real_register_raw_input_devices) return false;

    void* old_get = patch_import(game, "USER32.dll", "GetRawInputData",
                                 reinterpret_cast<void*>(&hooked_get_raw_input_data));
    if (!old_get) return false;
    void* old_register = patch_import(game, "USER32.dll", "RegisterRawInputDevices",
                                      reinterpret_cast<void*>(&hooked_register_raw_input_devices));
    if (!old_register) {
        patch_import(game, "USER32.dll", "GetRawInputData", old_get);
        g_real_get_raw_input_data = nullptr;
        g_real_register_raw_input_devices = nullptr;
        return false;
    }

    UINT count = 0;
    if (GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE)) == UINT(-1) || count > 128) {
        patch_import(game, "USER32.dll", "RegisterRawInputDevices", old_register);
        patch_import(game, "USER32.dll", "GetRawInputData", old_get);
        g_real_get_raw_input_data = nullptr;
        g_real_register_raw_input_devices = nullptr;
        return false;
    }
    if (count > 0) {
        std::array<RAWINPUTDEVICE, 128> devices{};
        UINT actual = count;
        if (GetRegisteredRawInputDevices(devices.data(), &actual, sizeof(RAWINPUTDEVICE)) == UINT(-1)) {
            patch_import(game, "USER32.dll", "RegisterRawInputDevices", old_register);
            patch_import(game, "USER32.dll", "GetRawInputData", old_get);
            g_real_get_raw_input_data = nullptr;
            g_real_register_raw_input_devices = nullptr;
            return false;
        }
        for (UINT i = 0; i < actual; ++i) {
            if (devices[i].usUsagePage == 0x01 && devices[i].usUsage == 0x02 &&
                !(devices[i].dwFlags & (RIDEV_REMOVE | RIDEV_EXCLUDE | RIDEV_PAGEONLY))) {
                g_initial_registration.store(true, std::memory_order_release);
                const BOOL registered = hooked_register_raw_input_devices(&devices[i], 1, sizeof(RAWINPUTDEVICE));
                g_initial_registration.store(false, std::memory_order_release);
                if (!registered) {
                    patch_import(game, "USER32.dll", "RegisterRawInputDevices", old_register);
                    patch_import(game, "USER32.dll", "GetRawInputData", old_get);
                    g_real_get_raw_input_data = nullptr;
                    g_real_register_raw_input_devices = nullptr;
                    return false;
                }
                break;
            }
        }
    }
    g_active.store(true, std::memory_order_release);
    if (g_registered.load(std::memory_order_acquire))
        log_line("XPAR: foreground Raw Input takeover active; per-event helper-thread capture enabled.\n");
    else
        log_line("XPAR: Raw Input takeover hooks installed; waiting for the game to register its mouse. Observer fallback remains active.\n");
    return g_registered.load(std::memory_order_acquire);
}

bool foreground_mouse_takeover_active() {
    return g_active.load(std::memory_order_acquire) &&
           g_registered.load(std::memory_order_acquire) &&
           g_capture_enabled.load(std::memory_order_acquire);
}

void activate_foreground_mouse_takeover() {
    if (g_active.load(std::memory_order_acquire) && g_registered.load(std::memory_order_acquire))
        g_capture_enabled.store(true, std::memory_order_release);
}
} // namespace fw
