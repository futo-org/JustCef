#ifndef JUSTCEF_CLICK_THROUGH_H_
#define JUSTCEF_CLICK_THROUGH_H_

#include "include/cef_browser.h"
#include "include/cef_process_message.h"
#include "ipc_types.h"

#include <cstdint>

namespace click_through
{
enum class Mode : uint8_t
{
    Off = 0,
    Window = 1,
    Content = 2,
};

ipc::StatusCode SetMode(CefRefPtr<CefBrowser> browser, Mode mode, bool resizable);

bool HandleProcessMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefProcessMessage> message);

void OnWindowStateChanged(CefRefPtr<CefBrowser> browser);

void ResetDocument(CefRefPtr<CefBrowser> browser);

void OnBrowserClosed(int browser_id);
}

#endif
