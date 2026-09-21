// ==WindhawkMod==
// @id              window-thumbnail-styler
// @name            Window Thumbnail Styler
// @description     Customise the background color of individual taskbar thumbnail cards. Shift+right-click any thumbnail to cycle its color independently.
// @version         1.0.0
// @author          Sipan Petrosyan
// @github          https://github.com/SipanP
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lole32 -loleaut32 -lruntimeobject -luser32 -Wl,--export-all-symbols
// @license         MIT
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Window Thumbnail Styler
Customise the background color of individual taskbar thumbnail preview cards.
**Shift+right-click** any thumbnail to cycle it through the active palette.

Each window tracks its own color independently, keyed by the window's title as
shown in the thumbnail. Colors persist across the flyout opening and closing,
and show a lighter/darker hover variant when the pointer is over the thumbnail.

While Shift is held, the normal right-click behaviour (context menu and window
activation, which would collapse the flyout) is suppressed so you can keep
cycling. A normal right-click (no Shift) still opens the window's context menu,
and a left-click still activates the window as usual.

Notes:
- Windows 11 only.
- Because colors are keyed by window title, two windows with the exact same
  title share a color, and a color follows a title if the window's title
  changes. Colors are remembered while Explorer runs; they reset on restart.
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
  $description: When enabled, cycles through the custom palette below instead of the preset.
- customColorPalette: ["#e76f51", "#2a9d8f", "#e9c46a"]
  $description: RGB hex colors, e.g. #RRGGBB or #RGB. One entry per color.
  $name: Custom Color Palette
*/
// ==/WindhawkModSettings==

#undef GetCurrentTime

#include <windhawk_utils.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xaml = winrt::Windows::UI::Xaml;
namespace controls = winrt::Windows::UI::Xaml::Controls;
namespace media = winrt::Windows::UI::Xaml::Media;

struct Color {
    uint8_t r, g, b;
};

constexpr uint8_t PALETTE_ALPHA = 0xCC;

const std::unordered_map<std::wstring, std::vector<Color>> g_palettes = {
    {L"sunny-beach-day",
     {{0x26, 0x46, 0x53},
      {0x2a, 0x9d, 0x8f},
      {0xe9, 0xc4, 0x6a},
      {0xf4, 0xa2, 0x61},
      {0xe7, 0x6f, 0x51}}},
    {L"vibrant-color-fiesta",
     {{0xff, 0xbe, 0x0b},
      {0xfb, 0x56, 0x07},
      {0xff, 0x00, 0x6e},
      {0x83, 0x38, 0xec},
      {0x3a, 0x86, 0xff}}},
    {L"contrast-pop",
     {{0x01, 0x16, 0x27},
      {0xfd, 0xff, 0xfc},
      {0x2e, 0xc4, 0xb6},
      {0xe7, 0x1d, 0x36},
      {0xff, 0x9f, 0x1c}}},
};

struct {
    std::vector<Color> palette;
} g_settings;

// Colors are keyed by window title (as shown under the thumbnail). This is a
// stable, update-proof identity reachable through public XAML APIs — the
// taskbar recreates the thumbnail views and their view-models on every flyout,
// so there is no usable per-window pointer to key on.
std::mutex g_mutex;
std::unordered_map<std::wstring, int> g_colorIndex;

// Thumbnail view instances (by pThis) that already have our event handlers.
// The taskbar pools and reuses these instances, so guarding by pointer avoids
// double-registration; the handlers read the title live each time, so a reused
// instance showing a different window still gets the correct color.
std::unordered_set<void*> g_handlersAdded;

// Unload safety. The event handlers we register (CurrentStateChanged,
// PointerEntered/Exited) point into this DLL; if the mod is unloaded without
// revoking them, the next hover makes explorer call freed memory and crash
// with a fail-fast (observed twice as 0xc0000409). Every registration is
// recorded here and revoked on the UI thread in Wh_ModUninit.
std::atomic<bool> g_unloading{false};

struct StateHandlerReg {
    winrt::weak_ref<xaml::VisualStateGroup> group;
    winrt::event_token token;
};
struct PointerHandlerReg {
    winrt::weak_ref<xaml::FrameworkElement> elem;
    winrt::event_token enterToken;
    winrt::event_token exitToken;
};
std::vector<StateHandlerReg> g_stateHandlers;
std::vector<PointerHandlerReg> g_pointerHandlers;
winrt::agile_ref<winrt::Windows::UI::Core::CoreDispatcher> g_dispatcher{
    nullptr};

// ── helpers ──────────────────────────────────────────────────────────────────

static bool ShiftDown() {
    return (GetKeyState(VK_SHIFT) & 0x8000) != 0;
}

static Color HoverColor(Color base) {
    int lum = base.r * 299 + base.g * 587 + base.b * 114;
    if (lum > 127 * 1000) {
        return {static_cast<uint8_t>(base.r * 3 / 4),
                static_cast<uint8_t>(base.g * 3 / 4),
                static_cast<uint8_t>(base.b * 3 / 4)};
    } else {
        return {static_cast<uint8_t>(base.r + (255 - base.r) / 4),
                static_cast<uint8_t>(base.g + (255 - base.g) / 4),
                static_cast<uint8_t>(base.b + (255 - base.b) / 4)};
    }
}

// QI the hook's `this` (a TaskItemThumbnailView impl) to a FrameworkElement.
// pThis+sizeof(void*) holds the composable IInspectable base.
static xaml::FrameworkElement ViewFromThis(void* pThis) {
    try {
        IUnknown* inner = *reinterpret_cast<IUnknown**>(
            static_cast<uint8_t*>(pThis) + sizeof(void*));
        if (!inner)
            return nullptr;
        xaml::FrameworkElement fe{nullptr};
        if (SUCCEEDED(inner->QueryInterface(
                winrt::guid_of<xaml::FrameworkElement>(),
                winrt::put_abi(fe)))) {
            return fe;
        }
    } catch (...) {
    }
    return nullptr;
}

// TaskItemThumbnailView -> child[0] (Grid root) -> child[0] = BackgroundBorder.
static controls::Border GetBackgroundBorder(xaml::FrameworkElement const& fe) {
    auto root = media::VisualTreeHelper::GetChild(fe, 0);
    if (!root)
        return nullptr;
    auto bgNode = media::VisualTreeHelper::GetChild(root, 0);
    if (!bgNode)
        return nullptr;
    return bgNode.try_as<controls::Border>();
}

// The window title, read from the DisplayNameTextBlock in the thumbnail's
// template. This is the per-window key. Empty if not yet bound.
static std::wstring GetDisplayName(xaml::FrameworkElement const& fe) {
    try {
        auto root = media::VisualTreeHelper::GetChild(fe, 0);
        if (!root)
            return L"";
        int n = media::VisualTreeHelper::GetChildrenCount(root);
        for (int i = 0; i < n; i++) {
            auto ch = media::VisualTreeHelper::GetChild(root, i);
            if (auto tb = ch.try_as<controls::TextBlock>()) {
                if (tb.Name() == L"DisplayNameTextBlock")
                    return std::wstring(tb.Text());
            }
        }
    } catch (...) {
    }
    return L"";
}

// Animates BackgroundBorder.Background at animation priority so it beats any
// VisualState storyboard currently holding the background ("last started wins").
static void SetBorderColorViaStoryboard(controls::Border const& border, Color c) {
    // Don't touch an element that has been detached from a live tree (e.g. a
    // pooled thumbnail mid-teardown) — that can fault inside XAML.
    if (!border || !border.XamlRoot())
        return;
    using namespace winrt::Windows::UI::Xaml::Media::Animation;
    auto sb    = Storyboard{};
    auto anim  = ObjectAnimationUsingKeyFrames{};
    auto frame = DiscreteObjectKeyFrame{};
    frame.KeyTime(KeyTime{winrt::Windows::Foundation::TimeSpan{0}});
    frame.Value(media::SolidColorBrush({PALETTE_ALPHA, c.r, c.g, c.b}));
    anim.KeyFrames().Append(frame);
    Storyboard::SetTarget(anim, border);
    Storyboard::SetTargetProperty(anim, L"Background");
    sb.Children().Append(anim);
    sb.Begin();
}

// Defers to the next dispatcher tick so our storyboard starts AFTER any
// VisualState storyboard that fired synchronously in the current tick.
static void SetBorderColorDeferred(controls::Border const& border, Color c) {
    if (g_unloading.load())
        return;
    border.Dispatcher().RunAsync(
        winrt::Windows::UI::Core::CoreDispatcherPriority::Normal,
        [border, c]() {
            try {
                if (g_unloading.load())
                    return;
                SetBorderColorViaStoryboard(border, c);
            } catch (...) {
            }
        });
}

// Looks up the stored color for this view's window and applies it (hover
// variant when `hovered`). No-op if the window has no assigned color.
static void ApplyStoredColor(xaml::FrameworkElement const& fe, bool hovered) {
    try {
        if (g_unloading.load() || g_settings.palette.empty())
            return;
        std::wstring title = GetDisplayName(fe);
        if (title.empty())
            return;
        int idx;
        {
            std::lock_guard lk(g_mutex);
            auto it = g_colorIndex.find(title);
            if (it == g_colorIndex.end())
                return;
            idx = it->second;
        }
        auto border = GetBackgroundBorder(fe);
        if (!border)
            return;
        Color c = g_settings.palette[idx % g_settings.palette.size()];
        if (hovered)
            c = HoverColor(c);
        SetBorderColorDeferred(border, c);
    } catch (...) {
    }
}

// Registers per-instance handlers once. They read the title live, so pooled
// views reused for a different window still resolve the right color.
static void RegisterHandlers(xaml::FrameworkElement const& fe, void* pThis) {
    if (g_unloading.load())
        return;
    {
        std::lock_guard lk(g_mutex);
        if (!g_handlersAdded.insert(pThis).second)
            return;
        if (!g_dispatcher) {
            try {
                g_dispatcher = winrt::agile_ref(fe.Dispatcher());
            } catch (...) {
            }
        }
    }

    try {
        auto weakFe  = winrt::make_weak(fe);
        auto hovered = std::make_shared<std::atomic<bool>>(false);

        // VisualStateGroup.CurrentStateChanged — fires on every GoToState
        // (flyout open -> Normal, hover, etc.), which restarts the VisualState
        // storyboard and wipes our color. Re-apply after, respecting hover.
        // This is the primary persistence and hover trigger.
        auto groups = xaml::VisualStateManager::GetVisualStateGroups(fe);
        if (groups.Size() == 0) {
            if (auto root = media::VisualTreeHelper::GetChild(fe, 0)) {
                if (auto rootFe = root.try_as<xaml::FrameworkElement>())
                    groups =
                        xaml::VisualStateManager::GetVisualStateGroups(rootFe);
            }
        }
        for (auto group : groups) {
            auto token = group.CurrentStateChanged(
                [weakFe, hovered](
                    winrt::Windows::Foundation::IInspectable const&,
                    xaml::VisualStateChangedEventArgs const& args) {
                    try {
                        if (g_unloading.load())
                            return;
                        auto fe2 = weakFe.get();
                        if (!fe2)
                            return;
                        bool hov = hovered->load();
                        if (auto ns = args.NewState()) {
                            if (ns.Name() == L"PointerOver")
                                hov = true;
                        }
                        ApplyStoredColor(fe2, hov);
                    } catch (...) {
                    }
                });
            std::lock_guard lk(g_mutex);
            g_stateHandlers.push_back({winrt::make_weak(group), token});
        }

        auto enterToken = fe.PointerEntered(
            [weakFe, hovered](winrt::Windows::Foundation::IInspectable const&,
                              xaml::Input::PointerRoutedEventArgs const&) {
                try {
                    if (g_unloading.load())
                        return;
                    hovered->store(true);
                    if (auto fe2 = weakFe.get())
                        ApplyStoredColor(fe2, true);
                } catch (...) {
                }
            });

        auto exitToken = fe.PointerExited(
            [weakFe, hovered](winrt::Windows::Foundation::IInspectable const&,
                              xaml::Input::PointerRoutedEventArgs const&) {
                try {
                    if (g_unloading.load())
                        return;
                    hovered->store(false);
                    if (auto fe2 = weakFe.get())
                        ApplyStoredColor(fe2, false);
                } catch (...) {
                }
            });

        std::lock_guard lk(g_mutex);
        g_pointerHandlers.push_back({weakFe, enterToken, exitToken});
    } catch (...) {
    }
}

// Revokes every handler we registered. Must run on the XAML UI thread.
static void RevokeAllHandlers() {
    std::vector<StateHandlerReg> stateHandlers;
    std::vector<PointerHandlerReg> pointerHandlers;
    {
        std::lock_guard lk(g_mutex);
        stateHandlers.swap(g_stateHandlers);
        pointerHandlers.swap(g_pointerHandlers);
        g_handlersAdded.clear();
    }
    for (auto& reg : stateHandlers) {
        try {
            if (auto group = reg.group.get())
                group.CurrentStateChanged(reg.token);
        } catch (...) {
        }
    }
    for (auto& reg : pointerHandlers) {
        try {
            if (auto elem = reg.elem.get()) {
                elem.PointerEntered(reg.enterToken);
                elem.PointerExited(reg.exitToken);
            }
        } catch (...) {
        }
    }
    Wh_Log(L"Revoked %d state + %d pointer handler registrations",
           (int)stateHandlers.size(), (int)pointerHandlers.size());
}

// ── Settings ─────────────────────────────────────────────────────────────────

static bool ParseHexColor(std::wstring s, Color* out) {
    // Trim whitespace and a leading '#'.
    size_t a = s.find_first_not_of(L" \t");
    if (a == std::wstring::npos)
        return false;
    size_t b = s.find_last_not_of(L" \t");
    s = s.substr(a, b - a + 1);
    if (!s.empty() && s[0] == L'#')
        s.erase(0, 1);

    auto hex = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9')
            return c - L'0';
        if (c >= L'a' && c <= L'f')
            return c - L'a' + 10;
        if (c >= L'A' && c <= L'F')
            return c - L'A' + 10;
        return -1;
    };
    for (wchar_t c : s)
        if (hex(c) < 0)
            return false;

    if (s.size() == 3) {  // #RGB
        int r = hex(s[0]), g = hex(s[1]), bl = hex(s[2]);
        *out = {static_cast<uint8_t>(r * 17), static_cast<uint8_t>(g * 17),
                static_cast<uint8_t>(bl * 17)};
        return true;
    }
    if (s.size() == 6 || s.size() == 8) {  // #RRGGBB or #RRGGBBAA (alpha ignored)
        int r  = hex(s[0]) * 16 + hex(s[1]);
        int g  = hex(s[2]) * 16 + hex(s[3]);
        int bl = hex(s[4]) * 16 + hex(s[5]);
        *out = {static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                static_cast<uint8_t>(bl)};
        return true;
    }
    return false;
}

void LoadSettings() {
    bool useCustom = Wh_GetIntSetting(L"useCustomColorPalette") != 0;
    std::vector<Color> palette;

    if (useCustom) {
        for (int i = 0;; i++) {
            PCWSTR raw = Wh_GetStringSetting(L"customColorPalette[%d]", i);
            std::wstring s = raw ? raw : L"";
            Wh_FreeStringSetting(raw);
            // Trim to detect blank/whitespace-only entries as end-of-list.
            if (s.find_first_not_of(L" \t") == std::wstring::npos)
                break;
            Color c;
            if (ParseHexColor(s, &c))
                palette.push_back(c);
            if (i > 256)
                break;  // safety
        }
        Wh_Log(L"Custom palette: %d valid colors", (int)palette.size());
    }

    if (palette.empty()) {
        auto name = std::wstring(
            WindhawkUtils::StringSetting::make(L"defaultColorPalette").get());
        auto it = g_palettes.find(name);
        palette = (it != g_palettes.end()) ? it->second
                                           : g_palettes.at(L"sunny-beach-day");
        Wh_Log(L"Preset palette: %s (%d colors)", name.c_str(),
               (int)palette.size());
    }

    g_settings.palette = std::move(palette);
    std::lock_guard lk(g_mutex);
    g_colorIndex.clear();
}

// ── Hook 1: TaskItemThumbnailView::OnApplyTemplate ───────────────────────────
// Fires per thumbnail as the flyout builds. Registers our handlers and applies
// the stored color. This is the primary persistence path.

using TITV_OnApplyTemplate_t = void(WINAPI*)(void*);
TITV_OnApplyTemplate_t TITV_OnApplyTemplate_Original;

void WINAPI TITV_OnApplyTemplate_Hook(void* pThis) {
    TITV_OnApplyTemplate_Original(pThis);
    try {
        auto fe = ViewFromThis(pThis);
        if (!fe)
            return;
        RegisterHandlers(fe, pThis);
        // Title is bound slightly after the template applies; defer the read.
        auto weakFe = winrt::make_weak(fe);
        fe.Dispatcher().RunAsync(
            winrt::Windows::UI::Core::CoreDispatcherPriority::Low, [weakFe]() {
                if (auto fe2 = weakFe.get())
                    ApplyStoredColor(fe2, false);
            });
    } catch (...) {
    }
}

// Advances this thumbnail's window to the next palette color and applies it.
static void CycleColor(void* pThis) {
    try {
        if (g_settings.palette.empty())
            return;
        auto fe = ViewFromThis(pThis);
        if (!fe) {
            Wh_Log(L"CycleColor: no FrameworkElement from pThis");
            return;
        }
        std::wstring title = GetDisplayName(fe);
        if (title.empty()) {
            Wh_Log(L"CycleColor: empty title, not cycling");
            return;
        }
        int newIdx;
        {
            std::lock_guard lk(g_mutex);
            int& idx = g_colorIndex[title];
            idx = (idx + 1) % static_cast<int>(g_settings.palette.size());
            newIdx = idx;
        }
        Wh_Log(L"CycleColor: '%s' -> index %d", title.c_str(), newIdx);
        RegisterHandlers(fe, pThis);
        ApplyStoredColor(fe, true);  // pointer is over the thumbnail
    } catch (...) {
    }
}

// Coordination between the right-click hooks. PointerPressed sees Shift
// reliably (synchronous with the mouse-down); the PointerReleased and
// ContextRequested events are delivered a moment later, by which time Shift may
// already be released. So we latch the time of a Shift+right-press here and
// honour it there. A normal (non-shift) press clears the latch so that a plain
// right-click immediately after a cycle still shows its menu. Interactions are
// serial, so global state is enough.
std::atomic<DWORD> g_lastShiftRightTick{0};
std::atomic<bool> g_swallowNextRelease{false};
constexpr DWORD SHIFT_RIGHT_WINDOW_MS = 1500;

// Marks a XAML routed-event args object as Handled. Suppressing our hooked
// class handler is not enough on its own: an event that is not marked Handled
// keeps bubbling to parent elements (the flyout host), whose own handlers
// activate the window / show a menu. The stock OnContextRequested marks its
// args Handled after showing the menu; we must do the same when suppressing.
// `pArgs` is how the hook received it: a pointer to the winrt wrapper, whose
// only member is the ABI pointer.
template <typename ArgsT>
static void MarkHandled(void* pArgs) {
    try {
        void* abi = *reinterpret_cast<void**>(pArgs);
        if (!abi)
            return;
        ArgsT args{nullptr};
        winrt::copy_from_abi(args, abi);
        args.Handled(true);
    } catch (...) {
    }
}

// Reads Shift and the right button from the pointer event itself. XAML island
// input arrives via a separate input pipeline, so thread-local GetKeyState is
// unreliable here (observed returning "up" mid right-click, which made presses
// leak through to the original handler and activate the window). The args
// carry the authoritative state.
static bool GetPressInfo(void* pArgs, bool* shift, bool* right) {
    try {
        void* abi = *reinterpret_cast<void**>(pArgs);
        if (!abi)
            return false;
        xaml::Input::PointerRoutedEventArgs args{nullptr};
        winrt::copy_from_abi(args, abi);
        using winrt::Windows::System::VirtualKeyModifiers;
        *shift = (args.KeyModifiers() & VirtualKeyModifiers::Shift) !=
                 VirtualKeyModifiers::None;
        *right = args.GetCurrentPoint(nullptr)
                     .Properties()
                     .IsRightButtonPressed();
        return true;
    } catch (...) {
        return false;
    }
}

// ── Hook 2: TaskItemThumbnailView::OnPointerPressed ──────────────────────────
// On Shift+right-click we cycle the color, mark the press Handled, and skip the
// original (which would latch the pressed state that the release handler uses
// to activate the window).

using TITV_OnPointerPressed_t = void(WINAPI*)(void*, void*);
TITV_OnPointerPressed_t TITV_OnPointerPressed_Original;

void WINAPI TITV_OnPointerPressed_Hook(void* pThis, void* pArgs) {
    try {
        bool shift, rbutton;
        if (!GetPressInfo(pArgs, &shift, &rbutton)) {
            // Fallback to (less reliable) thread key state.
            shift = ShiftDown();
            rbutton = (GetKeyState(VK_RBUTTON) & 0x8000) != 0;
        }
        if (shift && rbutton) {
            g_lastShiftRightTick.store(GetTickCount());
            g_swallowNextRelease.store(true);
            CycleColor(pThis);
            MarkHandled<xaml::Input::PointerRoutedEventArgs>(pArgs);
            return;  // suppress activation
        }
        // A normal press ends any shift-right interaction: stop suppressing
        // releases and context menus.
        g_lastShiftRightTick.store(0);
        g_swallowNextRelease.store(false);
    } catch (...) {
    }
    if (TITV_OnPointerPressed_Original)
        TITV_OnPointerPressed_Original(pThis, pArgs);
}

// ── Hook 3: TaskItemThumbnailView::OnPointerReleased ─────────────────────────
// Swallows exactly the release paired with a suppressed Shift+right press.
// The original would early-return anyway (its pressed flag was never set), but
// without marking the release Handled it bubbles to parent handlers that
// activate the window.

using TITV_OnPointerReleased_t = void(WINAPI*)(void*, void*);
TITV_OnPointerReleased_t TITV_OnPointerReleased_Original;

void WINAPI TITV_OnPointerReleased_Hook(void* pThis, void* pArgs) {
    try {
        if (g_swallowNextRelease.exchange(false)) {
            MarkHandled<xaml::Input::PointerRoutedEventArgs>(pArgs);
            return;
        }
    } catch (...) {
    }
    if (TITV_OnPointerReleased_Original)
        TITV_OnPointerReleased_Original(pThis, pArgs);
}

// ── Hook 4: TaskItemThumbnailView::OnContextRequested ────────────────────────
// The original shows the window's context menu and marks the args Handled.
// For a Shift+right-click we suppress the menu but must still mark the args
// Handled ourselves, otherwise the request bubbles up and a parent shows the
// menu instead. Without Shift: pass through.

using TITV_OnContextRequested_t = void(WINAPI*)(void*, void*, void*);
TITV_OnContextRequested_t TITV_OnContextRequested_Original;

void WINAPI TITV_OnContextRequested_Hook(void* pThis, void* param2,
                                         void* param3) {
    bool recentShiftRight =
        (GetTickCount() - g_lastShiftRightTick.load()) < SHIFT_RIGHT_WINDOW_MS;
    bool shift = ShiftDown();
    if (recentShiftRight || shift) {
        MarkHandled<xaml::Input::ContextRequestedEventArgs>(param3);
        return;  // suppress the menu; cycling already happened in PointerPressed
    }
    if (TITV_OnContextRequested_Original)
        TITV_OnContextRequested_Original(pThis, param2, param3);
}

// ── Windhawk lifecycle ───────────────────────────────────────────────────────

static bool HookTaskbarViewSymbols(HMODULE viewDll) {
    WindhawkUtils::SYMBOL_HOOK applyHook[] = {{
        {
            LR"(public: void __cdecl winrt::Taskbar::implementation::TaskItemThumbnailView::OnApplyTemplate(void) __ptr64)",
            LR"(public: void __cdecl winrt::Taskbar::implementation::TaskItemThumbnailView::OnApplyTemplate(void))",
        },
        (void**)&TITV_OnApplyTemplate_Original,
        (void*)TITV_OnApplyTemplate_Hook,
        false,
    }};
    bool okApply = WindhawkUtils::HookSymbols(viewDll, applyHook, 1);
    Wh_Log(L"Hook OnApplyTemplate: %d", (int)okApply);

    WindhawkUtils::SYMBOL_HOOK pointerPressedHook[] = {{
        {
            LR"(public: void __cdecl winrt::Taskbar::implementation::TaskItemThumbnailView::OnPointerPressed(struct winrt::Windows::UI::Xaml::Input::PointerRoutedEventArgs const & __ptr64) __ptr64)",
            LR"(public: void __cdecl winrt::Taskbar::implementation::TaskItemThumbnailView::OnPointerPressed(struct winrt::Windows::UI::Xaml::Input::PointerRoutedEventArgs const &))",
        },
        (void**)&TITV_OnPointerPressed_Original,
        (void*)TITV_OnPointerPressed_Hook,
        false,
    }};
    bool okPP = WindhawkUtils::HookSymbols(viewDll, pointerPressedHook, 1);
    Wh_Log(L"Hook OnPointerPressed: %d", (int)okPP);

    WindhawkUtils::SYMBOL_HOOK pointerReleasedHook[] = {{
        {
            LR"(public: void __cdecl winrt::Taskbar::implementation::TaskItemThumbnailView::OnPointerReleased(struct winrt::Windows::UI::Xaml::Input::PointerRoutedEventArgs const & __ptr64) __ptr64)",
            LR"(public: void __cdecl winrt::Taskbar::implementation::TaskItemThumbnailView::OnPointerReleased(struct winrt::Windows::UI::Xaml::Input::PointerRoutedEventArgs const &))",
        },
        (void**)&TITV_OnPointerReleased_Original,
        (void*)TITV_OnPointerReleased_Hook,
        false,
    }};
    bool okPR = WindhawkUtils::HookSymbols(viewDll, pointerReleasedHook, 1);
    Wh_Log(L"Hook OnPointerReleased: %d", (int)okPR);

    WindhawkUtils::SYMBOL_HOOK contextHook[] = {{
        {
            LR"(public: void __cdecl winrt::Taskbar::implementation::TaskItemThumbnailView::OnContextRequested(struct winrt::Windows::UI::Xaml::UIElement,struct winrt::Windows::UI::Xaml::Input::ContextRequestedEventArgs const & __ptr64) __ptr64)",
            LR"(public: void __cdecl winrt::Taskbar::implementation::TaskItemThumbnailView::OnContextRequested(struct winrt::Windows::UI::Xaml::UIElement,struct winrt::Windows::UI::Xaml::Input::ContextRequestedEventArgs const &))",
        },
        (void**)&TITV_OnContextRequested_Original,
        (void*)TITV_OnContextRequested_Hook,
        false,
    }};
    bool okCtx = WindhawkUtils::HookSymbols(viewDll, contextHook, 1);
    Wh_Log(L"Hook OnContextRequested: %d", (int)okCtx);

    if (!okApply || !okCtx || !okPP || !okPR) {
        Wh_Log(L"ERROR: essential hooks failed (apply=%d ctx=%d pp=%d pr=%d)",
               (int)okApply, (int)okCtx, (int)okPP, (int)okPR);
        return false;
    }
    return true;
}

// Taskbar.View.dll loads a little after explorer starts, so at injection time
// it may not be present yet (this made earlier versions fail permanently on
// every explorer restart). In that case watch module loads and apply the
// symbol hooks once it appears.
std::atomic<bool> g_viewDllHooked{false};

using LoadLibraryExW_t = HMODULE(WINAPI*)(LPCWSTR, HANDLE, DWORD);
LoadLibraryExW_t LoadLibraryExW_Original;

HMODULE WINAPI LoadLibraryExW_Hook(LPCWSTR lpLibFileName, HANDLE hFile,
                                   DWORD dwFlags) {
    HMODULE module = LoadLibraryExW_Original(lpLibFileName, hFile, dwFlags);
    if (module && !g_viewDllHooked.load()) {
        HMODULE viewDll = GetModuleHandleW(L"Taskbar.View.dll");
        if (viewDll && !g_viewDllHooked.exchange(true)) {
            Wh_Log(L"Taskbar.View.dll loaded late; applying hooks");
            if (HookTaskbarViewSymbols(viewDll)) {
                Wh_ApplyHookOperations();
                Wh_Log(L"Late hook init complete");
            } else {
                Wh_Log(L"ERROR: late symbol hooking failed");
            }
        }
    }
    return module;
}

BOOL Wh_ModInit() {
    Wh_Log(L"Init");
    LoadSettings();

    HMODULE viewDll = GetModuleHandleW(L"Taskbar.View.dll");
    if (viewDll) {
        if (!HookTaskbarViewSymbols(viewDll))
            return FALSE;
        g_viewDllHooked.store(true);
        Wh_Log(L"Init complete");
    } else {
        Wh_Log(L"Taskbar.View.dll not loaded yet; waiting via LoadLibraryExW");
        HMODULE kernelBase = GetModuleHandleW(L"kernelbase.dll");
        FARPROC pLoadLibraryExW =
            GetProcAddress(kernelBase, "LoadLibraryExW");
        if (!pLoadLibraryExW) {
            Wh_Log(L"ERROR: LoadLibraryExW not found");
            return FALSE;
        }
        Wh_SetFunctionHook((void*)pLoadLibraryExW, (void*)LoadLibraryExW_Hook,
                           (void**)&LoadLibraryExW_Original);
    }
    return TRUE;
}

void Wh_ModUninit() {
    Wh_Log(L"Uninit");
    g_unloading.store(true);

    // Revoke our XAML event handlers on the UI thread before this DLL is
    // freed; a leftover handler means explorer faults on the next hover. The
    // Low dispatcher priority also drains any color-apply callbacks we queued
    // earlier, so nothing of ours can run after this returns.
    winrt::agile_ref<winrt::Windows::UI::Core::CoreDispatcher> dispatcher{
        nullptr};
    {
        std::lock_guard lk(g_mutex);
        dispatcher = g_dispatcher;
    }
    if (!dispatcher)
        return;
    try {
        auto disp = dispatcher.get();
        if (disp.HasThreadAccess()) {
            RevokeAllHandlers();
            return;
        }
        HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!done)
            return;
        disp.RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::Low,
                      [done]() {
                          try {
                              RevokeAllHandlers();
                          } catch (...) {
                          }
                          SetEvent(done);
                      });
        DWORD wait = WaitForSingleObject(done, 5000);
        Wh_Log(L"Handler revocation wait: %u", wait);
        if (wait == WAIT_OBJECT_0)
            CloseHandle(done);  // on timeout, leak it: the callback still owns it
    } catch (...) {
    }
}

BOOL Wh_ModSettingsChanged(BOOL* bReload) {
    Wh_Log(L"Settings changed");
    LoadSettings();
    *bReload = TRUE;
    return TRUE;
}
