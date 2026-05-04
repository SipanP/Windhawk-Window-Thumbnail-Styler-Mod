// ==WindhawkMod==
// @id              window-thumbnail-styler
// @name            Window Thumbnail Styler
// @description     Customize the background tint color for windows thumbnails.
// @version         0.0.1
// @author          Sipan Petrosyan
// @github          https://github.com/SipanP
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lcomctl32 -lole32 -loleaut32 -lruntimeobject -Wl,--export-all-symbols
// @license         MIT
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Your Awesome Mod
Customise the background tint color of taskbar thumbnail preview flyouts.

Windows 11 only.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- defaultColorPalette: test
  $options:
  - sunny-beach-day: "Sunny Beach Day"
  - vibrant-color-fiesta: "Vibrant Color Fiesta"
  - contrast-pop: "Contrast Pop"
  $name: Default Color Palette
- useCustomColorPalette: false
  $name: Use custom color palette?
  $description: When enabled, will use the custom color palette.
- customColorPalette: [""]
  $description: Use RGB Hex Color.
  $name: Custom Color Palette
# TODO: Make this dynamic coloring using the above
- tintColor: "#80004040"
  $name: Tint Color
  $description: "ARGB hex color (#AARRGGBB)"

*/
// ==/WindhawkModSettings==

#undef GetCurrentTime

#include <windhawk_utils.h>
// #include <vector>

#include <combaseapi.h>
#include <inspectable.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.h>

// #include <winrt/Windows.UI.Xaml.Controls.h>

// struct {
//     PCWSTR defaultColorPalette;
//     bool useCustomColorPalette;
//     std::vector<PCWSTR> customColorPalette;
// } settings;

// sunny-beach-day -> ["#264653","#2a9d8f","#e9c46a","#f4a261","#e76f51"]
// vibrant-color-fiesta -> ["#ffbe0b","#fb5607","#ff006e","#8338ec","#3a86ff"]
// contrast-pop -> ["#011627","#fdfffc","#2ec4b6","#e71d36","#ff9f1c"]

struct {
    uint8_t a = 0x80, r = 0x0, g = 0xff, b = 0x0;
} g_settings;  // TODO: Remove

// void LoadSettings() {
//     settings.defaultColorPalette =
//     Wh_GetStringSetting(L"defaultColorPalette");
// }

void LoadSettings() {
    auto s =
        std::wstring(WindhawkUtils::StringSetting::make(L"tintColor").get());
    if (s.size() >= 9 && s[0] == L'#') {
        unsigned long v = wcstoul(s.c_str() + 1, nullptr, 16);
        g_settings = {(uint8_t)((v >> 24) & 0xFF), (uint8_t)((v >> 16) & 0xFF),
                      (uint8_t)((v >> 8) & 0xFF), (uint8_t)(v & 0xFF)};
    }
}

/**
 * @brief Recursively searches the XAML visual tree for a FrameworkElement with
 *        the given name.
 *
 * Performs a depth-first traversal starting from @p parent, checking each
 * element's Name property. Returns the first match found.
 *
 * Prefer direct child indexing via VisualTreeHelper::GetChild when the exact
 * tree path is known and stable. Use this function when:
 * - The target element's depth or index may change across Windows builds
 * - The element is nested inside a templated control whose structure is
 *   not guaranteed (e.g. searching inside a TaskbarBackground after its
 *   template has been applied)
 * - You need to find an element by name without knowing its exact position
 *
 * @param parent  The root DependencyObject to begin searching from.
 * @param name    The x:Name of the target FrameworkElement.
 * @return        The first matching FrameworkElement, or nullptr if not found.
 */
winrt::Windows::UI::Xaml::FrameworkElement FindByName(
    winrt::Windows::UI::Xaml::DependencyObject parent,
    winrt::hstring const& name) {
    if (!parent)
        return nullptr;
    int n = winrt::Windows::UI::Xaml::Media::VisualTreeHelper::GetChildrenCount(
        parent);
    for (int i = 0; i < n; i++) {
        auto child =
            winrt::Windows::UI::Xaml::Media::VisualTreeHelper::GetChild(parent,
                                                                        i);
        if (auto fe =
                child.try_as<winrt::Windows::UI::Xaml::FrameworkElement>();
            fe && fe.Name() == name)
            return fe;
        if (auto r = FindByName(child, name))
            return r;
    }
    return nullptr;
}

using TaskbarBg_OnApplyTemplate_t = void(WINAPI*)(void* pThis);
TaskbarBg_OnApplyTemplate_t TaskbarBg_OnApplyTemplate_Original;

void WINAPI TaskbarBg_OnApplyTemplate_Hook(void* pThis) {
    TaskbarBg_OnApplyTemplate_Original(pThis);

    try {
        // TaskbarBackground is composable type
        // The ContentControl XAML element is stored at slot [1] as m_inner
        IUnknown* innerUnknown = *((IUnknown**)pThis + 1);
        if (!innerUnknown) {
            Wh_Log(L"slot[1] is null");
            return;
        }

        Wh_Log(L"slot[1]=%p, trying QI for FrameworkElement...", innerUnknown);

        // Get the FrameworkElement to be able to get the name
        winrt::Windows::UI::Xaml::FrameworkElement fe{nullptr};
        HRESULT hr = innerUnknown->QueryInterface(
            winrt::guid_of<winrt::Windows::UI::Xaml::FrameworkElement>(),
            winrt::put_abi(fe));

        Wh_Log(L"QI hr=0x%08X, fe valid=%d", (unsigned)hr, (bool)fe);
        if (FAILED(hr) || !fe)
            return;

        winrt::hstring name = fe.Name();
        Wh_Log(L"name='%s'", name.c_str());

        if (name != L"HoverFlyoutBackgroundControl")
            return;

        auto grid =
            winrt::Windows::UI::Xaml::Media::VisualTreeHelper::GetChild(fe, 0);

        if (!grid) {
            Wh_Log(L"Grid not found at child 0");
            return;
        }

        auto rect = winrt::Windows::UI::Xaml::Media::VisualTreeHelper::GetChild(
            grid, 0);

        if (!rect) {
            Wh_Log(L"BackgroundFill not found at child 0 of Grid");
            return;
        }

        Wh_Log(L"Found BackgroundFill");
        rect.as<winrt::Windows::UI::Xaml::Shapes::Rectangle>().Fill(
            winrt::Windows::UI::Xaml::Media::SolidColorBrush(
                {g_settings.a, g_settings.r, g_settings.g, g_settings.b}));
        Wh_Log(L"Applied tint to BackgroundFill");
    } catch (winrt::hresult_error const& ex) {
        Wh_Log(L"Error: 0x%08X %s", (unsigned)ex.code(), ex.message().c_str());
    } catch (...) {
        Wh_Log(L"Unknown exception");
    }
}

BOOL Wh_ModInit() {
    Wh_Log(L"Init");

    LoadSettings();

    const wchar_t* moduleNames[] = {
        L"Taskbar.View.dll",
        L"Taskbar.dll",
        nullptr,
    };

    WindhawkUtils::SYMBOL_HOOK hook = {
        {
            LR"(public: void __cdecl winrt::Taskbar::implementation::TaskbarBackground::OnApplyTemplate(void))",
        },
        (void**)&TaskbarBg_OnApplyTemplate_Original,
        (void*)TaskbarBg_OnApplyTemplate_Hook,
        false,
    };

    for (size_t i = 0; i < ARRAYSIZE(moduleNames); i++) {
        HMODULE mod = GetModuleHandleW(moduleNames[i]);
        if (!mod)
            continue;

        const wchar_t* moduleName =
            moduleNames[i] ? moduleNames[i] : L"explorer.exe";
        Wh_Log(L"Attempting to hook in %s", moduleName);

        if (WindhawkUtils::HookSymbols(mod, &hook, 1)) {
            Wh_Log(L"Hooked successfully in %s", moduleName);
            return TRUE;
        }
    }

    Wh_Log(L"ERROR: Could not find symbol");
    return FALSE;
}

void Wh_ModUninit() {
    Wh_Log(L"Uninit");
}

BOOL Wh_ModSettingsChanged(BOOL* bReload) {
    Wh_Log(L"Settings changed");
    LoadSettings();
    *bReload = TRUE;
    return TRUE;
}