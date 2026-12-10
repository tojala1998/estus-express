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
#include <Xinput.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <functional>
#include <unordered_map>
#include <vector>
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

bool is_game_exe() {
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) return false;
    auto name = std::wcsrchr(path, L'\\');
    return name && !_wcsicmp(name + 1, L"DarkSoulsII.exe");
}

bool read_bytes(uintptr_t address, void* out, size_t size) {
    SIZE_T bytes = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), out, size, &bytes) &&
           bytes == size;
}

template <class T> bool read_local(uintptr_t address, T& value) { return read_bytes(address, &value, sizeof(value)); }

bool ptr(uintptr_t owner, size_t offset, uintptr_t& result) {
    return owner && read_local(owner + offset, result) && result >= 0x10000 && !(result & 7);
}

// Nothing here depends on a file hash or a fixed address. At run time the DLL reads
// the game's own code to learn the layout it needs, cross-checks the findings, and
// only then touches anything. If a check fails it does nothing.
struct Layout {
    bool code_ready = false;           // patterns found in the game's code
    bool locked = false;               // manager chain and object identity verified
    size_t selected_off = 0;           // byte: selected quick-item slot
    size_t slot_count = 0;             // slots the game cycles through (10)
    uint32_t quick_type = 0;           // argument that asks the slot getter for the quick-item table
    size_t getter_slot_off = 0;        // vtable offset of that getter
    uintptr_t usable_fn = 0;           // absolute address of the "is the selected slot usable" method
    std::vector<uint32_t> candidates;  // RVAs of heavily used global pointers (one is the manager)
    uint32_t manager_rva = 0;
    size_t quick_off = 0;              // table of 10 slot pointers (null = empty slot)
};
Layout g_layout;

uint32_t u32_at(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

// Step 1: scan the game's code for the patterns that reveal the layout.
bool discover_code(uintptr_t image, Layout& out) {
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!read_local(image, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        !read_local(image + dos.e_lfanew, nt) || nt.Signature != IMAGE_NT_SIGNATURE) return false;
    const uintptr_t sections = image + dos.e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                               nt.FileHeader.SizeOfOptionalHeader;
    uint32_t text_rva = 0, text_size = 0;
    for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER s{};
        if (!read_local(sections + i * sizeof(s), s)) return false;
        if ((s.Characteristics & IMAGE_SCN_MEM_EXECUTE) && s.Misc.VirtualSize > text_size) {
            text_rva = s.VirtualAddress;
            text_size = s.Misc.VirtualSize;
        }
    }
    if (!text_size || text_size > 0x4000000) return false;
    std::vector<uint8_t> code(text_size);
    for (size_t off = 0; off < text_size; off += 0x100000)
        if (!read_bytes(image + text_rva + off, code.data() + off, std::min<size_t>(0x100000, text_size - off)))
            return false;
    const uint8_t* c = code.data();
    const size_t n = code.size();

    // The game's "is the selected quick slot usable" method:
    //   movsx rbx, byte [rcx+SELECTED]; cmp ebx, 9; ja ..; mov rax,[rcx]; mov edx, TYPE; call [rax+GETTER]
    bool found = false;
    for (size_t i = 0; i + 24 < n && !found; ++i) {
        if (c[i] != 0x48 || c[i + 1] != 0x0f || c[i + 2] != 0xbe || (c[i + 3] & 0xc0) != 0x80) continue;
        if (c[i + 8] != 0x83 || c[i + 10] != 0x09 || c[i + 11] != 0x77) continue;
        if (c[i + 13] != 0x48 || c[i + 14] != 0x8b || (c[i + 15] & 0xc0) != 0x00) continue;
        if (c[i + 16] != 0xba || c[i + 21] != 0xff || c[i + 22] != 0x50) continue;
        const uint32_t selected = u32_at(c + i + 4), type = u32_at(c + i + 17);
        if (selected < 0x100 || selected > 0x100000 || type > 16 || c[i + 23] % 8 != 0 || c[i + 23] >= 0x80) continue;
        out.selected_off = selected;
        out.quick_type = type;
        out.getter_slot_off = c[i + 23];
        out.usable_fn = image + text_rva + i;
        found = true;
    }
    if (!found) return false;

    // Cross-check with the game's cycle code: inc byte [r+SELECTED]; movzx; cmp byte [r+SELECTED], COUNT
    for (size_t i = 0; i + 20 < n; ++i) {
        if (c[i] != 0xfe || (c[i + 1] & 0xf8) != 0x80 || u32_at(c + i + 2) != out.selected_off) continue;
        const size_t j = i + 6;
        if (c[j] != 0x0f || c[j + 1] != 0xb6 || (c[j + 2] & 0xc0) != 0x80 || u32_at(c + j + 3) != out.selected_off) continue;
        const size_t k = j + 7;
        if (c[k] != 0x80 || (c[k + 1] & 0xf8) != 0xb8 || u32_at(c + k + 2) != out.selected_off) continue;
        out.slot_count = c[k + 6];
        break;
    }
    if (out.slot_count != kSlots) return false;

    // Candidate manager globals: the most used RIP-relative pointer loads in the code.
    std::unordered_map<uint32_t, int> votes;
    for (size_t i = 0; i + 7 < n; ++i) {
        if ((c[i] != 0x48 && c[i] != 0x4c) || c[i + 1] != 0x8b || (c[i + 2] & 0xc7) != 0x05) continue;
        const int64_t target = static_cast<int64_t>(text_rva) + static_cast<int64_t>(i) + 7 + static_cast<int32_t>(u32_at(c + i + 3));
        if (target <= 0 || target >= static_cast<int64_t>(nt.OptionalHeader.SizeOfImage)) continue;
        if (target >= text_rva && target < static_cast<int64_t>(text_rva) + text_size) continue;
        ++votes[static_cast<uint32_t>(target)];
    }
    std::vector<std::pair<int, uint32_t>> ranked;
    for (const auto& v : votes) if (v.second >= 100) ranked.emplace_back(v.second, v.first);
    std::sort(ranked.begin(), ranked.end(), std::greater<>());
    if (ranked.size() > 16) ranked.resize(16);
    out.candidates.clear();
    for (const auto& r : ranked) out.candidates.push_back(r.second);
    out.code_ready = !out.candidates.empty();
    return out.code_ready;
}

// Reads the slot getter's switch to learn where the quick-item table (10 pointers) lives.
bool decode_quick_table(uintptr_t image, const uintptr_t* vtable, uintptr_t object, const Layout& layout, size_t& quick) {
    uintptr_t getter = vtable[layout.getter_slot_off / 8];
    uint8_t code[0x80]{};
    if (!read_bytes(getter, code, 5)) return false;
    if (code[0] == 0xe9) getter = getter + 5 + static_cast<int32_t>(u32_at(code + 1));  // follow a jump thunk
    if (!read_bytes(getter, code, sizeof(code))) return false;
    int cases = -1;
    uint32_t table_rva = 0;
    for (size_t i = 0; i + 8 < sizeof(code); ++i) {
        if (cases < 0 && code[i] == 0x83 && code[i + 1] == 0xfa) cases = code[i + 2];
        if (!table_rva && code[i] == 0x41 && code[i + 1] == 0x8b && code[i + 2] == 0x94 && code[i + 3] == 0x81)
            table_rva = u32_at(code + i + 4);
    }
    if (cases < 0 || static_cast<int>(layout.quick_type) > cases || !table_rva) return false;
    uint32_t entry = 0;
    if (!read_local(image + table_rva + 4 * static_cast<size_t>(layout.quick_type), entry)) return false;
    uint8_t lea[7]{};
    if (!read_bytes(image + entry, lea, sizeof(lea)) || (lea[0] != 0x4c && lea[0] != 0x48) || lea[1] != 0x8d || lea[2] != 0x81)
        return false;
    const size_t offset = u32_at(lea + 3);
    if (offset < 0x100 || offset > 0x100000) return false;
    uint64_t slots[kSlots]{};
    if (!read_bytes(object + offset, slots, sizeof(slots))) return false;
    for (uint64_t s : slots)
        if (s && (s < 0x10000 || s >= 0x800000000000ULL)) return false;
    quick = offset;
    return true;
}

// Step 2 (needs the player in the world): find which candidate global really is the
// manager by checking the object it leads to is the quick-item class.
bool try_lock(uintptr_t image, Layout& layout) {
    for (uint32_t rva : layout.candidates) {
        uintptr_t manager = 0, a = 0, b = 0, c = 0, d = 0, vt = 0;
        if (!ptr(image, rva, manager) || !ptr(manager, 0xa8, a) || !ptr(a, 0x10, b) || !ptr(b, 0x10, c) ||
            !ptr(c, 0x10, d) || !ptr(d, 0, vt)) continue;
        uintptr_t vtable[48]{};
        if (!read_bytes(vt, vtable, sizeof(vtable))) continue;
        bool identity = false;
        // The pattern starts after the method's prologue (push/sub, a few bytes), so a
        // vtable entry just before it is the same function.
        for (uintptr_t entry : vtable)
            identity = identity || (entry <= layout.usable_fn && layout.usable_fn - entry <= 16);
        size_t quick = 0;
        if (!identity || !decode_quick_table(image, vtable, d, layout, quick)) continue;
        layout.manager_rva = rva;
        layout.quick_off = quick;
        layout.locked = true;
        return true;
    }
    return false;
}

struct Context {
    std::uint64_t generation = 0;
    int slot = -1;
    bool scene = false;
    uintptr_t slot_addr = 0;
    uintptr_t items_addr = 0;
};

// Narrow observations of the game. Everything must be consistent for one stable
// player or the result is "unknown", which the logic treats as unsafe.
Context observe(uintptr_t image) {
    if (!g_layout.locked) return {};
    uintptr_t manager = 0, player = 0, root = 0, leaf = 0, a = 0, b = 0, c = 0, d = 0, verify = 0;
    int32_t hp = 0, max_hp = 0, game_state = 0;
    uint8_t loading = 1;
    int8_t selected = -1;
    if (!ptr(image, g_layout.manager_rva, manager) || !ptr(manager, 0xd0, player) ||
        !read_local(player + 0x168, hp) || !read_local(player + 0x170, max_hp) ||
        hp <= 0 || hp > max_hp || max_hp > 1000000 ||
        !read_local(manager + 0x24ac, game_state) || !ptr(manager, 0x80, root) ||
        !ptr(root, 8, leaf) || !read_local(leaf + 0xbb4, loading) || loading > 1 ||
        !ptr(manager, 0xa8, a) || !ptr(a, 0x10, b) || !ptr(b, 0x10, c) || !ptr(c, 0x10, d) ||
        !read_local(d + g_layout.selected_off, selected) || selected < 0 || selected >= kSlots ||
        !ptr(manager, 0xd0, verify) || verify != player || !ptr(image, g_layout.manager_rva, verify) || verify != manager)
        return {};
    Context result;
    result.generation = player;
    result.slot = static_cast<int>(selected);
    result.scene = game_state == 30 && loading == 0;
    result.slot_addr = d + g_layout.selected_off;
    result.items_addr = d + g_layout.quick_off;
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
        std::array<uint64_t, kSlots> slots{};
        if (!read_local(ctx.items_addr, slots)) return s;
        s.player_generation = ctx.generation;
        s.playable = true;
        s.active = ctx.slot;
        s.size = kSlots;
        for (int i = 0; i < kSlots; ++i) s.occupied[i] = slots[i] >= 0x10000;  // non-null pointer = filled slot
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
    if (!is_game_exe()) {
        std::fprintf(g_log, "Not DarkSoulsII.exe; disabled.\n");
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
        // Learn the game's layout from its own code (retried until the code is readable,
        // since the game decrypts itself shortly after start), then lock onto the manager
        // once the player is in the world. Until both succeed the mod does nothing.
        {
            static ULONGLONG next_discover = 0, next_lock = 0;
            static bool search_logged = false;
            const ULONGLONG tick = GetTickCount64();
            if (!g_layout.code_ready && tick >= next_discover) {
                next_discover = tick + 3000;
                if (discover_code(image, g_layout))
                    logf("found layout in game code: selected-slot offset 0x%zx, %zu slots, table type %u, %zu manager candidates",
                         g_layout.selected_off, g_layout.slot_count, g_layout.quick_type, g_layout.candidates.size());
                else if (!search_logged) {
                    search_logged = true;
                    logf("searching the game code for the quick-item layout (retrying; does nothing until found)");
                }
            }
            if (g_layout.code_ready && !g_layout.locked && tick >= next_lock) {
                next_lock = tick + 250;
                if (try_lock(image, g_layout))
                    logf("locked: manager rva 0x%x, quick-item table offset 0x%zx", g_layout.manager_rva, g_layout.quick_off);
            }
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
