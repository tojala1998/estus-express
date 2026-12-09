// Estus Express (Dark Souls II: Scholar of the First Sin, Steam build 1.03, 64-bit).
// Offline use only.
//
// Hold D-pad down for HoldDurationMs and the first equipped quick item becomes the
// selected one. A normal tap still behaves exactly as the game does. Press the menu
// key (F9 by default) to open a small settings window (mouse and keyboard work as in
// any Windows program) where the delay can be typed in; changes apply at once and
// are saved to EstusExpress.ini. An empty MenuKey= in the ini disables the menu.
//
// How the quick item is selected: the game keeps the equipped quick-item ids in a
// 10-entry int32 list (-1 = empty) and the selected index in one byte. This DLL
// reads the list and, after the stock D-pad cycle has been confirmed during the
// hold, writes that single byte. Input is read from the game's own XInput provider,
// so Steam Input mappings are untouched and no keyboard is emulated.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <Xinput.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include "confirmed_hold.h"
#include "selection.h"
#include "settings.h"

namespace {
using namespace estus_express;

HMODULE own_module = nullptr;
using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
FILE* g_log = nullptr;
ULONGLONG g_start = 0;

constexpr int kMinMs = 150;
constexpr int kMaxMs = 2000;
constexpr int kSlots = 10;
constexpr size_t kItemListOffset = 0x724;        // from the object at manager+0xa8
constexpr size_t kSelectedItemOffset = 0x259ee;  // from the object reached via a->+0x10 x3

std::atomic<bool> g_enabled{true};
std::atomic<int> g_hold_ms{500};
std::atomic<bool> g_menu_open{false};
std::atomic<HWND> g_menu{nullptr};
int g_menu_vk = VK_F9;  // 0 = menu disabled

void logf(const char* fmt, ...) {
    if (!g_log) return;
    std::fprintf(g_log, "%llu ms ", static_cast<unsigned long long>(GetTickCount64() - g_start));
    va_list args;
    va_start(args, fmt);
    std::vfprintf(g_log, fmt, args);
    va_end(args);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}

// ------------------------------------------------------------ game access ---

bool approved_build() {
    // SHA-256 of the verified Steam Scholar of the First Sin 1.03 executable.
    constexpr std::array<unsigned char, 32> expected{
        0x00,0x45,0x93,0x1b,0x89,0x14,0x50,0x45,0x31,0xb7,0x86,0x4a,0x94,0x88,0xd3,0x96,
        0xdc,0x50,0xcb,0xaf,0x52,0x49,0x64,0x01,0x6e,0x1d,0x69,0xc3,0xd1,0x17,0x31,0x31};
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) return false;
    auto name = std::wcsrchr(path, L'\\');
    if (!name || _wcsicmp(name + 1, L"DarkSoulsII.exe")) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::array<unsigned char, 32> actual{};
    bool valid = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0) {
        std::array<unsigned char, 64 * 1024> buffer{};
        DWORD n = 0;
        bool read_ok = true;
        while (true) {
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &n, nullptr)) { read_ok = false; break; }
            if (!n) break;
            if (BCryptHashData(hash, buffer.data(), n, 0) < 0) { read_ok = false; break; }
        }
        if (read_ok && BCryptFinishHash(hash, actual.data(), static_cast<ULONG>(actual.size()), 0) >= 0)
            valid = actual == expected;
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    return valid;
}

template <class T> bool read_local(uintptr_t address, T& value) {
    SIZE_T bytes = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                        &value, sizeof(value), &bytes) && bytes == sizeof(value);
}

bool ptr(uintptr_t owner, size_t offset, uintptr_t& result) {
    return owner && read_local(owner + offset, result) && result >= 0x10000 && !(result & 7);
}

struct Context {
    std::uint64_t generation = 0;
    int slot = -1;
    bool scene = false;
    uintptr_t slot_addr = 0;
    uintptr_t items_addr = 0;
};

// Narrow observations of the verified build. Everything must be consistent for one
// stable player or the result is "unknown", which the logic treats as unsafe.
Context observe(uintptr_t image) {
    uintptr_t manager = 0, player = 0, root = 0, leaf = 0, a = 0, b = 0, c = 0, d = 0, verify = 0;
    int32_t hp = 0, max_hp = 0, game_state = 0;
    uint8_t loading = 1;
    int8_t selected = -1;
    if (!ptr(image, 0x16148f0, manager) || !ptr(manager, 0xd0, player) ||
        !read_local(player + 0x168, hp) || !read_local(player + 0x170, max_hp) ||
        hp <= 0 || hp > max_hp || max_hp > 1000000 ||
        !read_local(manager + 0x24ac, game_state) || !ptr(manager, 0x80, root) ||
        !ptr(root, 8, leaf) || !read_local(leaf + 0xbb4, loading) || loading > 1 ||
        !ptr(manager, 0xa8, a) || !ptr(a, 0x10, b) || !ptr(b, 0x10, c) || !ptr(c, 0x10, d) ||
        !read_local(d + kSelectedItemOffset, selected) || selected < 0 || selected >= kSlots ||
        !ptr(manager, 0xd0, verify) || verify != player || !ptr(image, 0x16148f0, verify) || verify != manager)
        return {};
    Context result;
    result.generation = player;
    result.slot = static_cast<int>(selected);
    result.scene = game_state == 30 && loading == 0;
    result.slot_addr = d + kSelectedItemOffset;
    result.items_addr = a + kItemListOffset;
    return result;
}

// Selection port backed by the live game. snapshot() only reads; select() writes the
// single selected-slot byte and confirms the game kept it.
class GamePort final : public SelectionPort {
public:
    explicit GamePort(uintptr_t image) : image_(image) {}

    SlotSnapshot snapshot(SlotKind kind) noexcept override {
        SlotSnapshot s;
        s.kind = kind;
        if (kind != SlotKind::Item) return s;
        const Context ctx = observe(image_);
        if (!ctx.generation || !ctx.scene) return s;
        std::array<int32_t, kSlots> ids{};
        if (!read_local(ctx.items_addr, ids)) return s;
        s.player_generation = ctx.generation;
        s.playable = true;
        s.active = ctx.slot;
        s.size = kSlots;
        for (int i = 0; i < kSlots; ++i) s.occupied[i] = ids[i] > 0;
        return s;
    }

    bool select(const SelectionRequest& request) noexcept override {
        if (request.kind != SlotKind::Item) return false;
        const Context ctx = observe(image_);
        if (!ctx.generation || ctx.generation != request.player_generation || !ctx.scene ||
            ctx.slot != request.previous || request.destination >= kSlots) return false;
        const int8_t value = static_cast<int8_t>(request.destination);
        SIZE_T written = 0;
        if (!WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(ctx.slot_addr), &value, 1, &written) ||
            written != 1) return false;
        int8_t now = -1;
        return read_local(ctx.slot_addr, now) && now == value;
    }

private:
    uintptr_t image_;
};

bool foreground() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

// ------------------------------------------------------------- ini files ---

std::wstring sibling_path(const wchar_t* file) {
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(own_module, path, MAX_PATH)) return {};
    auto tail = std::wcsrchr(path, L'\\');
    if (!tail) return {};
    *(tail + 1) = 0;
    return std::wstring(path) + file;
}

std::string read_ini_text() {
    std::string text;
    const auto path = sibling_path(L"EstusExpress.ini");
    FILE* f = nullptr;
    if (path.empty() || _wfopen_s(&f, path.c_str(), L"rb") || !f) return text;
    char buffer[1024];
    size_t n;
    while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0 && text.size() < 64 * 1024) text.append(buffer, n);
    std::fclose(f);
    return text;
}

bool save_settings(bool enabled, int ms) {
    std::string text = set_ini_value(read_ini_text(), "Enabled", enabled ? "true" : "false");
    text = set_ini_value(text, "HoldDurationMs", std::to_string(ms));
    const auto path = sibling_path(L"EstusExpress.ini");
    FILE* f = nullptr;
    if (path.empty() || _wfopen_s(&f, path.c_str(), L"wb") || !f) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    std::fclose(f);
    return ok;
}

// ---------------------------------------------------------- settings menu ---
// A small normal window on its own thread. The game never sees its input because
// the window has focus; the hold gesture is paused while it is open.

constexpr UINT kToggleMenu = WM_APP + 1;
enum : int { kIdEnable = 101, kIdDelay = 102, kIdDefaults = 103, kIdStatus = 104 };
HWND g_enable_box = nullptr, g_delay_edit = nullptr, g_status = nullptr;
HFONT g_font = nullptr;

void set_status(const wchar_t* text) { if (g_status) SetWindowTextW(g_status, text); }

void show_menu(HWND hwnd) {
    SetWindowTextW(g_delay_edit, std::to_wstring(g_hold_ms.load()).c_str());
    SendMessageW(g_enable_box, BM_SETCHECK, g_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    set_status(L"");
    RECT r{};
    GetWindowRect(hwnd, &r);
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(monitor, &mi);
    const int w = r.right - r.left, h = r.bottom - r.top;
    SetWindowPos(hwnd, HWND_TOPMOST, mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2,
                 mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    g_menu_open = true;
    SetForegroundWindow(hwnd);
    SetFocus(g_delay_edit);
    SendMessageW(g_delay_edit, EM_SETSEL, 0, -1);
    logf("menu opened");
}

void hide_menu(HWND hwnd) {
    ShowWindow(hwnd, SW_HIDE);
    g_menu_open = false;
    logf("menu closed");
}

void apply_menu() {
    wchar_t text[16]{};
    GetWindowTextW(g_delay_edit, text, 16);
    wchar_t* end = nullptr;
    const long v = std::wcstol(text, &end, 10);
    if (!text[0] || (end && *end) || v < kMinMs || v > kMaxMs) {
        set_status(L"Enter a whole number from 150 to 2000.");
        return;
    }
    const bool enabled = SendMessageW(g_enable_box, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_hold_ms = static_cast<int>(v);
    g_enabled = enabled;
    const bool saved = save_settings(enabled, static_cast<int>(v));
    logf("menu: enabled=%d hold=%ld ms saved=%d", enabled ? 1 : 0, v, saved ? 1 : 0);
    set_status(saved ? (std::wstring(L"Saved: ") + std::to_wstring(v) + L" ms. Active now.").c_str()
                     : L"Active now, but EstusExpress.ini could not be saved.");
}

LRESULT CALLBACK menu_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_CREATE: {
        const int dpi = static_cast<int>(GetDpiForWindow(hwnd));
        auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
        g_font = CreateFontW(-S(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
            HWND c = CreateWindowExW(cls[0] == L'E' ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style,
                                     S(x), S(y), S(w), S(h), hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     own_module, nullptr);
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
            return c;
        };
        make(L"STATIC", L"Estus Express", SS_LEFT, 16, 14, 488, 22, -1);
        g_enable_box = make(L"BUTTON", L"Hold D-pad DOWN to jump to your first quick item", BS_AUTOCHECKBOX | WS_TABSTOP,
                            16, 46, 488, 24, kIdEnable);
        make(L"STATIC", L"Hold delay (ms):", SS_LEFT, 16, 88, 130, 22, -1);
        g_delay_edit = make(L"EDIT", L"", ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, 150, 84, 76, 26, kIdDelay);
        SendMessageW(g_delay_edit, EM_SETLIMITTEXT, 4, 0);
        make(L"STATIC", L"allowed: 150 to 2000", SS_LEFT, 238, 88, 200, 22, -1);
        make(L"BUTTON", L"Apply", BS_DEFPUSHBUTTON | WS_TABSTOP, 16, 130, 100, 32, IDOK);
        make(L"BUTTON", L"Defaults (on, 500 ms)", BS_PUSHBUTTON | WS_TABSTOP, 126, 130, 190, 32, kIdDefaults);
        make(L"BUTTON", L"Close", BS_PUSHBUTTON | WS_TABSTOP, 326, 130, 100, 32, IDCANCEL);
        g_status = make(L"STATIC", L"", SS_LEFT, 16, 176, 488, 22, kIdStatus);
        make(L"STATIC", L"Enter = Apply. Esc or the menu key closes. Taps are unchanged.", SS_LEFT, 16, 204, 488, 22, -1);
        RECT frame{0, 0, S(520), S(240)};
        AdjustWindowRectExForDpi(&frame, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOPMOST, static_cast<UINT>(dpi));
        SetWindowPos(hwnd, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top, SWP_NOMOVE | SWP_NOZORDER);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case IDOK: apply_menu(); return 0;
        case kIdDefaults:
            SendMessageW(g_enable_box, BM_SETCHECK, BST_CHECKED, 0);
            SetWindowTextW(g_delay_edit, L"500");
            apply_menu();
            return 0;
        case kIdEnable:
            if (HIWORD(wparam) == BN_CLICKED) apply_menu();
            return 0;
        case IDCANCEL: hide_menu(hwnd); return 0;
        }
        break;
    case kToggleMenu:
        if (IsWindowVisible(hwnd)) hide_menu(hwnd); else show_menu(hwnd);
        return 0;
    case WM_CLOSE:
        hide_menu(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

DWORD WINAPI menu_thread(void*) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = menu_proc;
    wc.hInstance = own_module;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512) /* IDC_ARROW */);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"EstusExpressMenu";
    if (!RegisterClassExW(&wc)) return 1;
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"Estus Express", WS_CAPTION | WS_SYSMENU,
                                0, 0, 560, 320, nullptr, nullptr, own_module, nullptr);
    if (!hwnd) { logf("menu window could not be created"); return 1; }
    g_menu = hwnd;
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

// ---------------------------------------------------------------- worker ---

DWORD WINAPI worker(void*) {
    const auto log_path = sibling_path(L"EstusExpress.log");
    if (log_path.empty() || _wfopen_s(&g_log, log_path.c_str(), L"a") || !g_log) return 1;
    g_start = GetTickCount64();
    std::fprintf(g_log, "\nEstus Express; PID %lu\n", GetCurrentProcessId());
    if (!approved_build()) {
        std::fprintf(g_log, "Unsupported game build (needs Steam Scholar of the First Sin 1.03); disabled.\n");
        std::fclose(g_log);
        g_log = nullptr;
        return 1;
    }
    const Settings settings = parse_settings(read_ini_text());
    g_enabled = settings.enabled;
    g_hold_ms = static_cast<int>(settings.hold_duration.count());
    g_menu_vk = settings.menu_function_key > 0 ? VK_F1 + settings.menu_function_key - 1 : 0;
    if (g_menu_vk) logf("enabled=%d hold=%d ms menu=F%d", settings.enabled ? 1 : 0, g_hold_ms.load(), settings.menu_function_key);
    else logf("enabled=%d hold=%d ms menu=disabled (MenuKey is empty)", settings.enabled ? 1 : 0, g_hold_ms.load());
    if (g_menu_vk)
        if (HANDLE thread = CreateThread(nullptr, 0, menu_thread, nullptr, 0, nullptr)) CloseHandle(thread);

    const auto image = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    GamePort port(image);
    int hold_ms = g_hold_ms;
    ConfirmedItemHold hold{std::chrono::milliseconds{hold_ms}};
    GetState get_input = nullptr;
    bool menu_key_down = false;
    while (true) {
        if (!get_input) {
            if (HMODULE xinput = GetModuleHandleW(L"xinput1_3.dll"))
                get_input = reinterpret_cast<GetState>(GetProcAddress(xinput, "XInputGetState"));
        }
        if (g_hold_ms != hold_ms) {
            hold_ms = g_hold_ms;
            hold = ConfirmedItemHold{std::chrono::milliseconds{hold_ms}};
        }
        // The menu key works while the game or the menu window has focus.
        const bool key = g_menu_vk && (GetAsyncKeyState(g_menu_vk) & 0x8000) != 0;
        if (key && !menu_key_down && foreground())
            if (HWND menu = g_menu.load()) PostMessageW(menu, kToggleMenu, 0, 0);
        menu_key_down = key;

        const auto now = std::chrono::milliseconds{GetTickCount64() - g_start};
        XINPUT_STATE state{};
        bool down = false, up = false;
        const bool connected = get_input && get_input(0, &state) == ERROR_SUCCESS;
        if (connected) {
            down = (state.Gamepad.wButtons & XINPUT_GAMEPAD_DPAD_DOWN) != 0;
            up = (state.Gamepad.wButtons & XINPUT_GAMEPAD_DPAD_UP) != 0;
        }
        // Debug aid for keyboard testing; off unless EstusExpress.ini sets it.
        if (settings.debug_keyboard_down && !g_menu_open) {
            if (GetAsyncKeyState(VK_DOWN) & 0x8000) down = true;
            if (GetAsyncKeyState(VK_UP) & 0x8000) up = true;
        }
        const Context ctx = observe(image);
        const bool playable = g_enabled && !g_menu_open && (connected || settings.debug_keyboard_down) &&
                              foreground() && ctx.scene;
        if (hold.sample({now, ctx.generation, playable, down, up}, ctx.slot)) {
            const bool done = perform_reset(port, SlotKind::Item);
            logf(done ? "reset to first item done (from slot %d)" : "reset not performed (slot %d)", ctx.slot);
        }
        Sleep(15);
    }
}
}  // namespace

BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        own_module = module;
        DisableThreadLibraryCalls(module);
        if (HANDLE thread = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr)) CloseHandle(thread);
    }
    return TRUE;
}
