#ifndef JUSTCEF_CLICK_THROUGH_RENDERER_H_
#define JUSTCEF_CLICK_THROUGH_RENDERER_H_

#include "include/cef_browser.h"
#include "include/cef_process_message.h"
#include "include/cef_v8.h"

void ReleaseClickThroughContext(CefRefPtr<CefBrowser> browser, CefRefPtr<CefV8Context> context);
void ClearClickThroughState(CefRefPtr<CefBrowser> browser);

bool HandleClickThroughProcessMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefProcessMessage> message);

#endif
