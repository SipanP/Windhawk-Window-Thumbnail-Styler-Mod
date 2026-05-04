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
  $description: Use RGB Hex Color.
  $name: Custom Color Palette
*/
// ==/WindhawkModSettings==

#undef GetCurrentTime

#include <windhawk_utils.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>

#include <string>
#include <unordered_map>
#include <vector>

// #include <winrt/Windows.UI.Xaml.Controls.h>

// struct {
//     PCWSTR defaultColorPalette;
//     bool useCustomColorPalette;
//     std::vector<PCWSTR> customColorPalette;
// } settings;

struct Color {
    uint8_t r, g, b;
};

constexpr uint8_t PALETTE_ALPHA = 0xCC;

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

struct {
    std::vector<Color> palette;
} g_settings;

int g_paletteIndex = 0;

void LoadSettings() {
    auto paletteName = std::wstring(
        WindhawkUtils::StringSetting::make(L"defaultColorPalette").get());

    auto it = g_palettes.find(paletteName);
    if (it != g_palettes.end()) {
        g_settings.palette = it->second;
        Wh_Log(L"Loaded palette: %s (%d colors)", paletteName.c_str(),
               (int)g_settings.palette.size());
    } else {
        g_settings.palette = g_palettes.at(L"sunny-beach-day");
        Wh_Log(L"Unknown palette '%s', falling back to sunny-beach-day",
               paletteName.c_str());
    }

    g_paletteIndex = 0;
}

void SetRectColor(winrt::Windows::UI::Xaml::DependencyObject const& rect,
                  Color c) {
    rect.as<winrt::Windows::UI::Xaml::Shapes::Rectangle>().Fill(
        winrt::Windows::UI::Xaml::Media::SolidColorBrush(
            {PALETTE_ALPHA, c.r, c.g, c.b}));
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

        // Get BackgroundFill: TaskbarBackground > Grid (child 0) > Rectangle
        // (child 0)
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

        // Apply the first palette color as the default tint
        if (!g_settings.palette.empty()) {
            SetRectColor(rect, g_settings.palette[0]);
        }
        Wh_Log(L"Applied default tint to BackgroundFill");

        // Right-click cycles through the selected palette.
        // PointerPressed fires before RightTapped/ContextRequested,
        // so we can intercept and handle it before the context menu appears.
        fe.PointerPressed([rect](
                winrt::Windows::Foundation::IInspectable const&,
                winrt::Windows::UI::Xaml::Input::PointerRoutedEventArgs const& e) {
            try {
                // Only handle right-click
                if (!e.GetCurrentPoint(nullptr).Properties().IsRightButtonPressed())
                    return;
 
                if (g_settings.palette.empty()) return;
 
                Color c = g_settings.palette[g_paletteIndex % g_settings.palette.size()];
                g_paletteIndex++;
 
                SetRectColor(rect, c);
                Wh_Log(L"Cycled to palette[%d]: #%02X%02X%02X",
                       (g_paletteIndex - 1) % (int)g_settings.palette.size(),
                       c.r, c.g, c.b);
 
                e.Handled(true);
            } catch (...) {
                Wh_Log(L"Exception in PointerPressed handler");
            }
        });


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

// /**
//  * @brief Recursively searches the XAML visual tree for a FrameworkElement
//  with
//  *        the given name.
//  *
//  * Performs a depth-first traversal starting from @p parent, checking each
//  * element's Name property. Returns the first match found.
//  *
//  * Prefer direct child indexing via VisualTreeHelper::GetChild when the exact
//  * tree path is known and stable. Use this function when:
//  * - The target element's depth or index may change across Windows builds
//  * - The element is nested inside a templated control whose structure is
//  *   not guaranteed (e.g. searching inside a TaskbarBackground after its
//  *   template has been applied)
//  * - You need to find an element by name without knowing its exact position
//  *
//  * @param parent  The root DependencyObject to begin searching from.
//  * @param name    The x:Name of the target FrameworkElement.
//  * @return        The first matching FrameworkElement, or nullptr if not
//  found.
//  */
// winrt::Windows::UI::Xaml::FrameworkElement FindByName(
//     winrt::Windows::UI::Xaml::DependencyObject parent,
//     winrt::hstring const& name) {
//     if (!parent)
//         return nullptr;
//     int n =
//     winrt::Windows::UI::Xaml::Media::VisualTreeHelper::GetChildrenCount(
//         parent);
//     for (int i = 0; i < n; i++) {
//         auto child =
//             winrt::Windows::UI::Xaml::Media::VisualTreeHelper::GetChild(parent,
//                                                                         i);
//         if (auto fe =
//                 child.try_as<winrt::Windows::UI::Xaml::FrameworkElement>();
//             fe && fe.Name() == name)
//             return fe;
//         if (auto r = FindByName(child, name))
//             return r;
//     }
//     return nullptr;
// }
