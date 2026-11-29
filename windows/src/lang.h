// Dialogs, banners and other sentences follow the Windows display language: Korean on Korean Windows, English
// elsewhere. Panel labels (BYPASS, MODE, EDIT…) stay English everywhere as part of the hardware look.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

inline bool korean() {
    static const bool k = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_KOREAN;
    return k;
}

/// English or Korean text for the current display language.
inline const wchar_t *tr(const wchar_t *en, const wchar_t *ko) { return korean() ? ko : en; }
