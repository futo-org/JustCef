#pragma once

#include "include/cef_v8.h"

inline constexpr char kCaptionButtonsEnabled[] = "justcefCaptionButtons";
inline constexpr char kCaptionMessage[] = "JustCef.Caption";

void InstallCaptionButtons(CefRefPtr<CefV8Context> context);
