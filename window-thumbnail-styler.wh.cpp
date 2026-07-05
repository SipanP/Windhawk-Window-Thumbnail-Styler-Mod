// ==WindhawkMod==
// @id              window-thumbnail-styler
// @name            Window Thumbnail Styler
// @description     Tint Windows 11 taskbar thumbnail previews and cycle per-window colors with right-click
// @version         0.1.0
// @author          Sipan Petrosyan
// @github          https://github.com/SipanP
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lcomctl32 -lole32 -loleaut32 -lruntimeobject -Wl,--export-all-symbols
// @license         MIT
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Window Thumbnail Styler

Tints the background of the Windows 11 taskbar thumbnail preview flyout and
lets you assign a color to each window:

* Hovering a taskbar button shows the thumbnail flyout tinted with the first
  palette color by default.
* **Right-click a thumbnail** to cycle it through the palette colors.
* The chosen color is remembered (persisted via Windhawk mod storage, so it
  survives explorer and machine restarts) and re-applied the next time you
  hover that window's thumbnail.

## Notes and limitations

* **Windows 11 only.** The mod refuses to load on older Windows versions.
* Colors are remembered per window **title** (the accessible name of the
  thumbnail). If a window's title changes (e.g. a browser tab switch), it is
  treated as a different window.
* If the thumbnail flyout was already shown before the mod was enabled, the
  styling may not apply until explorer.exe is restarted.
* Right-clicking a thumbnail may still show the system window menu in
  addition to cycling the color; suppressing that menu is not possible from
  the XAML side and would require additional hooks.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- defaultColorPalette: sunny-beach-day
  $options:
  - sunny-beach-day: "Sunny Beach Day"
  - vibrant-color-fiesta: "Vibrant Color Fiesta"
  - contrast-pop: "Contrast Pop"
  $name: Default Color Palette
- useCustomColorPalette: false
  $name: Use custom color palette?
  $description: When enabled, will use the custom color palette.
- customColorPalette: [""]
  $description: RGB hex colors, e.g. "#264653" or "e76f51" (optionally AARRGGBB).
  $name: Custom Color Palette
*/
// ==/WindhawkModSettings==

#undef GetCurrentTime

#include <windhawk_utils.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

using namespace winrt::Windows::UI::Xaml;

constexpr uint8_t PALETTE_ALPHA = 0xCC;

struct Color {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = PALETTE_ALPHA;
};

const std::unordered_map<std::wstring, std::vector<Color>> g_palettes = {
    {L"sunny-beach-day",
     {
         {0x26, 0x46, 0x53},
         {0x2a, 0x9d, 0x8f},
         {0xe9, 0xc4, 0x6a},
         {0xf4, 0xa2, 0x61},
         {0xe7, 0x6f, 0x51},
     }},
    {L"vibrant-color-fiesta",
     {
         {0xff, 0xbe, 0x0b},
         {0xfb, 0x56, 0x07},
         {0xff, 0x00, 0x6e},
         {0x83, 0x38, 0xec},
         {0x3a, 0x86, 0xff},
     }},
    {L"contrast-pop",
     {
         {0x01, 0x16, 0x27},
         {0xfd, 0xff, 0xfc},
         {0x2e, 0xc4, 0xb6},
         {0xe7, 0x1d, 0x36},
         {0xff, 0x9f, 0x1c},
     }},
};

std::atomic<bool> g_taskbarViewDllLoaded{false};
std::atomic<bool> g_unloading{false};

// Protects everything below it.
std::mutex g_dataMutex;
std::vector<Color> g_palette;
std::unordered_map<uint32_t, int> g_colorIndexCache;
std::wstring g_lastHoverKey;

struct BackgroundRectEntry {
    winrt::weak_ref<Shapes::Rectangle> rect;
    Media::Brush originalFill{nullptr};
};
std::vector<BackgroundRectEntry> g_backgroundRects;

struct RoutedHandlerEntry {
    winrt::weak_ref<UIElement> element;
    RoutedEvent routedEvent{nullptr};
    winrt::Windows::Foundation::IInspectable handler{nullptr};
};
std::vector<RoutedHandlerEntry> g_routedHandlers;

struct LoadedHandlerEntry {
    winrt::weak_ref<FrameworkElement> element;
    winrt::event_token token;
};
std::vector<LoadedHandlerEntry> g_loadedHandlers;

std::vector<winrt::weak_ref<UIElement>> g_attachedRoots;

bool IsWindows11OrNewer() {
    using RtlGetVersion_t = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    auto pRtlGetVersion = (RtlGetVersion_t)GetProcAddress(
        GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (!pRtlGetVersion) {
        return false;
    }

    RTL_OSVERSIONINFOW versionInfo{};
    versionInfo.dwOSVersionInfoSize = sizeof(versionInfo);
    if (pRtlGetVersion(&versionInfo) != 0) {
        return false;
    }

    // Windows 11 is version 10.0 with build number 22000 or higher.
    return versionInfo.dwMajorVersion > 10 ||
           (versionInfo.dwMajorVersion == 10 &&
            versionInfo.dwBuildNumber >= 22000);
}

std::optional<Color> ParseColorString(std::wstring s) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t')) {
        s.erase(s.begin());
    }
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t')) {
        s.pop_back();
    }
    if (!s.empty() && s.front() == L'#') {
        s.erase(s.begin());
    }

    if (s.size() != 6 && s.size() != 8) {
        return std::nullopt;
    }

    auto hexDigit = [](wchar_t ch) -> int {
        if (ch >= L'0' && ch <= L'9') return ch - L'0';
        if (ch >= L'a' && ch <= L'f') return ch - L'a' + 10;
        if (ch >= L'A' && ch <= L'F') return ch - L'A' + 10;
        return -1;
    };

    uint8_t bytes[4];
    size_t numBytes = s.size() / 2;
    for (size_t i = 0; i < numBytes; i++) {
        int hi = hexDigit(s[i * 2]);
        int lo = hexDigit(s[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        bytes[i] = (uint8_t)((hi << 4) | lo);
    }

    Color c;
    if (numBytes == 4) {
        c.a = bytes[0];
        c.r = bytes[1];
        c.g = bytes[2];
        c.b = bytes[3];
    } else {
        c.r = bytes[0];
        c.g = bytes[1];
        c.b = bytes[2];
    }
    return c;
}

void LoadSettings() {
    std::vector<Color> palette;

    if (Wh_GetIntSetting(L"useCustomColorPalette")) {
        for (int i = 0;; i++) {
            PCWSTR value = Wh_GetStringSetting(L"customColorPalette[%d]", i);
            std::wstring colorString = value;
            Wh_FreeStringSetting(value);
            if (colorString.empty()) {
                break;
            }

            if (auto color = ParseColorString(colorString)) {
                palette.push_back(*color);
            } else {
                Wh_Log(L"Ignoring invalid custom color '%s'",
                       colorString.c_str());
            }
        }

        if (palette.empty()) {
            Wh_Log(L"Custom palette is empty, falling back to named palette");
        }
    }

    if (palette.empty()) {
        PCWSTR value = Wh_GetStringSetting(L"defaultColorPalette");
        std::wstring paletteName = value;
        Wh_FreeStringSetting(value);

        auto it = g_palettes.find(paletteName);
        if (it == g_palettes.end()) {
            Wh_Log(L"Unknown palette '%s', falling back to sunny-beach-day",
                   paletteName.c_str());
            it = g_palettes.find(L"sunny-beach-day");
        }
        palette = it->second;
    }

    Wh_Log(L"Loaded palette with %d colors", (int)palette.size());

    std::lock_guard<std::mutex> lock(g_dataMutex);
    g_palette = std::move(palette);
}

std::vector<Color> GetPalette() {
    std::lock_guard<std::mutex> lock(g_dataMutex);
    return g_palette;
}

uint32_t HashKey(std::wstring const& s) {
    // FNV-1a.
    uint32_t hash = 2166136261u;
    for (wchar_t ch : s) {
        hash ^= (uint32_t)ch;
        hash *= 16777619u;
    }
    return hash;
}

void StorageValueName(std::wstring const& key, wchar_t (&name)[32]) {
    swprintf(name, ARRAYSIZE(name), L"colorIndex_%08X", HashKey(key));
}

int GetStoredColorIndex(std::wstring const& key) {
    uint32_t hash = HashKey(key);
    {
        std::lock_guard<std::mutex> lock(g_dataMutex);
        auto it = g_colorIndexCache.find(hash);
        if (it != g_colorIndexCache.end()) {
            return it->second;
        }
    }

    wchar_t name[32];
    StorageValueName(key, name);
    int index = Wh_GetIntValue(name, 0);

    std::lock_guard<std::mutex> lock(g_dataMutex);
    g_colorIndexCache[hash] = index;
    return index;
}

void SetStoredColorIndex(std::wstring const& key, int index) {
    wchar_t name[32];
    StorageValueName(key, name);
    Wh_SetIntValue(name, index);

    std::lock_guard<std::mutex> lock(g_dataMutex);
    g_colorIndexCache[HashKey(key)] = index;
}

void SetRectColor(Shapes::Rectangle const& rect, Color c) {
    rect.Fill(Media::SolidColorBrush(
        winrt::Windows::UI::Color{c.a, c.r, c.g, c.b}));
}

void ApplyStoredColorForKey(Shapes::Rectangle const& rect,
                            std::wstring const& key) {
    auto palette = GetPalette();
    if (palette.empty()) {
        return;
    }

    int index = GetStoredColorIndex(key) % (int)palette.size();
    if (index < 0) {
        index = 0;
    }
    SetRectColor(rect, palette[index]);
}

FrameworkElement FindChildByName(DependencyObject const& parent,
                                 PCWSTR name) {
    if (!parent) {
        return nullptr;
    }
    int count = Media::VisualTreeHelper::GetChildrenCount(parent);
    for (int i = 0; i < count; i++) {
        auto child = Media::VisualTreeHelper::GetChild(parent, i);
        if (auto fe = child.try_as<FrameworkElement>();
            fe && fe.Name() == name) {
            return fe;
        }
        if (auto result = FindChildByName(child, name)) {
            return result;
        }
    }
    return nullptr;
}

Shapes::Rectangle FindBackgroundRect(FrameworkElement const& fe) {
    // Known tree: TaskbarBackground > Grid (child 0) > Rectangle
    // "BackgroundFill" (child 0).
    try {
        if (Media::VisualTreeHelper::GetChildrenCount(fe) > 0) {
            auto grid = Media::VisualTreeHelper::GetChild(fe, 0);
            if (grid && Media::VisualTreeHelper::GetChildrenCount(grid) > 0) {
                if (auto rect = Media::VisualTreeHelper::GetChild(grid, 0)
                                    .try_as<Shapes::Rectangle>()) {
                    return rect;
                }
            }
        }
    } catch (...) {
    }

    // Fallback in case the tree layout changes across builds.
    if (auto el = FindChildByName(fe, L"BackgroundFill")) {
        if (auto rect = el.try_as<Shapes::Rectangle>()) {
            return rect;
        }
    }
    return nullptr;
}

DependencyObject GetVisualRoot(DependencyObject const& obj) {
    DependencyObject current = obj;
    while (auto parent = Media::VisualTreeHelper::GetParent(current)) {
        current = parent;
    }
    return current;
}

// Walks up from the element under the pointer looking for the thumbnail item
// it belongs to, and returns a stable key for it (the thumbnail's accessible
// name, which is the window title).
std::optional<std::wstring> GetThumbnailKey(
    winrt::Windows::Foundation::IInspectable const& source,
    bool logChain) {
    auto obj = source.try_as<DependencyObject>();
    for (int depth = 0; obj && depth < 50; depth++) {
        winrt::hstring className = winrt::get_class_name(obj);
        if (logChain) {
            Wh_Log(L"ancestor[%d]: %s", depth, className.c_str());
        }

        if (wcsstr(className.c_str(), L"Thumbnail")) {
            winrt::hstring name =
                Automation::AutomationProperties::GetName(obj);
            if (!name.empty()) {
                return std::wstring(name);
            }
            // No accessible name; fall back to a shared per-type key so
            // cycling still works, just without per-window memory.
            return std::wstring(className);
        }

        obj = Media::VisualTreeHelper::GetParent(obj);
    }
    return std::nullopt;
}

// Attaches pointer handlers to the flyout's visual root. handledEventsToo is
// required because the thumbnail controls mark pointer events as handled
// before they bubble up to the root.
void AttachRootHandlers(UIElement const& root,
                        Shapes::Rectangle const& rect) {
    std::lock_guard<std::mutex> lock(g_dataMutex);

    for (auto it = g_attachedRoots.begin(); it != g_attachedRoots.end();) {
        auto existing = it->get();
        if (!existing) {
            it = g_attachedRoots.erase(it);
            continue;
        }
        if (existing == root) {
            return;
        }
        ++it;
    }
    g_attachedRoots.push_back(winrt::make_weak(root));

    auto weakRect = winrt::make_weak(rect);

    // Hovering a thumbnail re-applies its remembered color.
    Input::PointerEventHandler movedHandler =
        [weakRect](winrt::Windows::Foundation::IInspectable const&,
                   Input::PointerRoutedEventArgs const& e) {
            if (g_unloading) {
                return;
            }
            try {
                auto key = GetThumbnailKey(e.OriginalSource(), false);
                if (!key) {
                    return;
                }
                {
                    std::lock_guard<std::mutex> lock(g_dataMutex);
                    if (*key == g_lastHoverKey) {
                        return;
                    }
                    g_lastHoverKey = *key;
                }
                if (auto rect = weakRect.get()) {
                    ApplyStoredColorForKey(rect, *key);
                }
            } catch (...) {
            }
        };
    auto movedBoxed =
        winrt::box_value<Input::PointerEventHandler>(movedHandler);
    root.AddHandler(UIElement::PointerMovedEvent(), movedBoxed, true);
    g_routedHandlers.push_back(
        {winrt::make_weak(root), UIElement::PointerMovedEvent(), movedBoxed});

    // Right-clicking a thumbnail cycles its color and persists the choice.
    Input::PointerEventHandler pressedHandler =
        [weakRect](winrt::Windows::Foundation::IInspectable const&,
                   Input::PointerRoutedEventArgs const& e) {
            if (g_unloading) {
                return;
            }
            try {
                if (!e.GetCurrentPoint(nullptr)
                         .Properties()
                         .IsRightButtonPressed()) {
                    return;
                }

                auto key = GetThumbnailKey(e.OriginalSource(), false);
                if (!key) {
                    Wh_Log(L"Right-click did not hit a thumbnail; chain:");
                    GetThumbnailKey(e.OriginalSource(), true);
                    return;
                }

                auto palette = GetPalette();
                if (palette.empty()) {
                    return;
                }

                int index =
                    (GetStoredColorIndex(*key) + 1) % (int)palette.size();
                SetStoredColorIndex(*key, index);
                {
                    std::lock_guard<std::mutex> lock(g_dataMutex);
                    g_lastHoverKey = *key;
                }

                if (auto rect = weakRect.get()) {
                    SetRectColor(rect, palette[index]);
                }

                Color c = palette[index];
                Wh_Log(L"'%s' -> palette[%d] #%02X%02X%02X", key->c_str(),
                       index, c.r, c.g, c.b);

                e.Handled(true);
            } catch (...) {
                Wh_Log(L"Exception in PointerPressed handler");
            }
        };
    auto pressedBoxed =
        winrt::box_value<Input::PointerEventHandler>(pressedHandler);
    root.AddHandler(UIElement::PointerPressedEvent(), pressedBoxed, true);
    g_routedHandlers.push_back({winrt::make_weak(root),
                                UIElement::PointerPressedEvent(),
                                pressedBoxed});

    Wh_Log(L"Attached pointer handlers to flyout root");
}

void HandleHoverFlyoutBackground(FrameworkElement const& fe) {
    auto rect = FindBackgroundRect(fe);
    if (!rect) {
        Wh_Log(L"BackgroundFill rectangle not found");
        return;
    }

    // Remember the original fill (once per rectangle) so it can be restored
    // on unload.
    {
        std::lock_guard<std::mutex> lock(g_dataMutex);
        bool known = false;
        for (auto& entry : g_backgroundRects) {
            auto existing = entry.rect.get();
            if (existing && existing == rect) {
                known = true;
                break;
            }
        }
        if (!known) {
            g_backgroundRects.push_back({winrt::make_weak(rect), rect.Fill()});
        }
    }

    auto palette = GetPalette();
    if (!palette.empty()) {
        SetRectColor(rect, palette[0]);
    }
    Wh_Log(L"Applied default tint to BackgroundFill");

    // The thumbnails are siblings of this background control, so pointer
    // handlers must live on a common ancestor. Attach to the visual root now
    // if the control is already in the tree, and again on Loaded (attaching
    // is idempotent).
    if (Media::VisualTreeHelper::GetParent(fe)) {
        if (auto root = GetVisualRoot(fe).try_as<UIElement>()) {
            AttachRootHandlers(root, rect);
        }
    }

    auto weakFe = winrt::make_weak(fe);
    auto weakRect = winrt::make_weak(rect);
    auto token = fe.Loaded(
        [weakFe, weakRect](winrt::Windows::Foundation::IInspectable const&,
                           RoutedEventArgs const&) {
            if (g_unloading) {
                return;
            }
            try {
                auto fe = weakFe.get();
                auto rect = weakRect.get();
                if (!fe || !rect) {
                    return;
                }
                if (auto root = GetVisualRoot(fe).try_as<UIElement>()) {
                    AttachRootHandlers(root, rect);
                }
            } catch (...) {
            }
        });

    std::lock_guard<std::mutex> lock(g_dataMutex);
    g_loadedHandlers.push_back({winrt::make_weak(fe), token});
}

using TaskbarBg_OnApplyTemplate_t = void(WINAPI*)(void* pThis);
TaskbarBg_OnApplyTemplate_t TaskbarBg_OnApplyTemplate_Original;

void WINAPI TaskbarBg_OnApplyTemplate_Hook(void* pThis) {
    TaskbarBg_OnApplyTemplate_Original(pThis);

    if (g_unloading) {
        return;
    }

    try {
        // TaskbarBackground is a composable type. The ContentControl XAML
        // element is stored at slot [1] as m_inner.
        IUnknown* innerUnknown = *((IUnknown**)pThis + 1);
        if (!innerUnknown) {
            return;
        }

        FrameworkElement fe{nullptr};
        HRESULT hr = innerUnknown->QueryInterface(winrt::guid_of<FrameworkElement>(),
                                                  winrt::put_abi(fe));
        if (FAILED(hr) || !fe) {
            return;
        }

        // This hook fires for every TaskbarBackground (including the taskbar
        // itself); only the hover flyout's background is interesting.
        if (fe.Name() != L"HoverFlyoutBackgroundControl") {
            return;
        }

        Wh_Log(L"HoverFlyoutBackgroundControl template applied");
        HandleHoverFlyoutBackground(fe);
    } catch (winrt::hresult_error const& ex) {
        Wh_Log(L"Error: 0x%08X %s", (unsigned)ex.code(),
               ex.message().c_str());
    } catch (...) {
        Wh_Log(L"Unknown exception");
    }
}

HMODULE GetTaskbarViewModuleHandle() {
    HMODULE module = GetModuleHandleW(L"Taskbar.View.dll");
    if (!module) {
        module = GetModuleHandleW(L"ExplorerExtensions.dll");
    }
    return module;
}

bool HookTaskbarViewDllSymbols(HMODULE module) {
    WindhawkUtils::SYMBOL_HOOK hooks[] = {
        {
            {
                LR"(public: void __cdecl winrt::Taskbar::implementation::TaskbarBackground::OnApplyTemplate(void))",
            },
            (void**)&TaskbarBg_OnApplyTemplate_Original,
            (void*)TaskbarBg_OnApplyTemplate_Hook,
            false,
        },
    };

    if (!WindhawkUtils::HookSymbols(module, hooks, ARRAYSIZE(hooks))) {
        Wh_Log(L"HookSymbols failed");
        return false;
    }
    return true;
}

using LoadLibraryExW_t = decltype(&LoadLibraryExW);
LoadLibraryExW_t LoadLibraryExW_Original;

HMODULE WINAPI LoadLibraryExW_Hook(LPCWSTR lpLibFileName,
                                   HANDLE hFile,
                                   DWORD dwFlags) {
    HMODULE module = LoadLibraryExW_Original(lpLibFileName, hFile, dwFlags);
    if (module && !g_taskbarViewDllLoaded &&
        GetTaskbarViewModuleHandle() == module &&
        !g_taskbarViewDllLoaded.exchange(true)) {
        Wh_Log(L"Taskbar view module loaded");
        if (HookTaskbarViewDllSymbols(module)) {
            Wh_ApplyHookOperations();
        }
    }
    return module;
}

BOOL Wh_ModInit() {
    Wh_Log(L"Init");

    if (!IsWindows11OrNewer()) {
        Wh_Log(L"This mod requires Windows 11");
        return FALSE;
    }

    LoadSettings();

    if (HMODULE module = GetTaskbarViewModuleHandle()) {
        g_taskbarViewDllLoaded = true;
        if (!HookTaskbarViewDllSymbols(module)) {
            return FALSE;
        }
    } else {
        // The taskbar view module is loaded lazily by explorer. Hook
        // LoadLibraryExW to catch it when it loads instead of failing now.
        Wh_Log(L"Taskbar view module not loaded yet, waiting for it");

        HMODULE kernelBase = GetModuleHandleW(L"kernelbase.dll");
        auto pLoadLibraryExW = (LoadLibraryExW_t)GetProcAddress(
            kernelBase, "LoadLibraryExW");
        if (!pLoadLibraryExW) {
            Wh_Log(L"Failed to get LoadLibraryExW address");
            return FALSE;
        }

        Wh_SetFunctionHook((void*)pLoadLibraryExW,
                           (void*)LoadLibraryExW_Hook,
                           (void**)&LoadLibraryExW_Original);
    }

    return TRUE;
}

void Wh_ModAfterInit() {
    // Handle the race where the module loaded between Wh_ModInit checking for
    // it and the LoadLibraryExW hook being applied.
    if (!g_taskbarViewDllLoaded) {
        if (HMODULE module = GetTaskbarViewModuleHandle()) {
            if (!g_taskbarViewDllLoaded.exchange(true)) {
                if (HookTaskbarViewDllSymbols(module)) {
                    Wh_ApplyHookOperations();
                }
            }
        }
    }
}

void RunOnDispatcherSync(DependencyObject const& obj,
                         std::function<void()> func) {
    try {
        auto dispatcher = obj.Dispatcher();
        if (!dispatcher) {
            return;
        }
        if (dispatcher.HasThreadAccess()) {
            func();
            return;
        }

        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event) {
            return;
        }
        dispatcher.RunAsync(
            winrt::Windows::UI::Core::CoreDispatcherPriority::High,
            [func = std::move(func), event]() {
                try {
                    func();
                } catch (...) {
                }
                SetEvent(event);
            });
        if (WaitForSingleObject(event, 3000) == WAIT_OBJECT_0) {
            CloseHandle(event);
        }
        // On timeout the handle is intentionally leaked; the dispatcher
        // callback may still signal it later.
    } catch (...) {
    }
}

void Wh_ModUninit() {
    Wh_Log(L"Uninit");

    g_unloading = true;

    std::vector<RoutedHandlerEntry> routedHandlers;
    std::vector<LoadedHandlerEntry> loadedHandlers;
    std::vector<BackgroundRectEntry> backgroundRects;
    {
        std::lock_guard<std::mutex> lock(g_dataMutex);
        routedHandlers.swap(g_routedHandlers);
        loadedHandlers.swap(g_loadedHandlers);
        backgroundRects.swap(g_backgroundRects);
        g_attachedRoots.clear();
        g_colorIndexCache.clear();
    }

    // Remove all event handlers so they can't fire after the mod DLL is
    // unloaded, and restore the original background fills.
    for (auto& entry : routedHandlers) {
        if (auto element = entry.element.get()) {
            RunOnDispatcherSync(
                element,
                [element, routedEvent = entry.routedEvent,
                 handler = entry.handler]() {
                    element.RemoveHandler(routedEvent, handler);
                });
        }
    }

    for (auto& entry : loadedHandlers) {
        if (auto element = entry.element.get()) {
            RunOnDispatcherSync(element, [element, token = entry.token]() {
                element.Loaded(token);
            });
        }
    }

    for (auto& entry : backgroundRects) {
        if (auto rect = entry.rect.get()) {
            RunOnDispatcherSync(rect, [rect, fill = entry.originalFill]() {
                rect.Fill(fill);
            });
        }
    }
}

void Wh_ModSettingsChanged() {
    Wh_Log(L"Settings changed");
    // Reload in place instead of reloading the whole mod: the hover flyout's
    // template usually only applies once, so a full mod reload would lose the
    // styling until explorer restarts.
    LoadSettings();
}
