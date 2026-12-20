#include "caption_buttons.h"

#include "include/base/cef_logging.h"
#include "include/cef_frame.h"
#include "include/cef_process_message.h"

namespace
{
constexpr char kCaptionScript[] = R"JS((send => {
  const selector = 'button[data-justcef-caption]';
  const roles = ['minimize', 'maximize', 'close'];
  const role = button => roles.indexOf(button.getAttribute('data-justcef-caption'));
  const enabled = button => !button.matches(':disabled, [aria-disabled="true"]') && !button.closest('[inert]');
  let buttons = [];
  let previous = '';
  let pending = false;
  const tracked = new Set();
  const attributes = new MutationObserver(schedule);
  const resize = new ResizeObserver(schedule);
  const visibility = new IntersectionObserver(schedule, {threshold: [0, 1]});

  function measure() {
    pending = false;
    const bounds = Array(12).fill(0);
    for (const button of buttons) {
      const index = role(button) * 4;
      if (index < 0 || bounds[index + 2] || !button.isConnected || !enabled(button)) continue;
      if (!button.checkVisibility({opacityProperty: true, visibilityProperty: true}) ||
          getComputedStyle(button).pointerEvents === 'none') continue;
      const r = button.getBoundingClientRect();
      let left = Math.max(0, r.left), top = Math.max(0, r.top);
      let right = Math.min(innerWidth, r.right), bottom = Math.min(innerHeight, r.bottom);
      for (let parent = button.parentElement; parent; parent = parent.parentElement) {
        const style = getComputedStyle(parent);
        if (style.overflowX === 'visible' && style.overflowY === 'visible') continue;
        const clip = parent.getBoundingClientRect();
        if (style.overflowX !== 'visible') {
          left = Math.max(left, clip.left);
          right = Math.min(right, clip.right);
        }
        if (style.overflowY !== 'visible') {
          top = Math.max(top, clip.top);
          bottom = Math.min(bottom, clip.bottom);
        }
      }
      if (right <= left || bottom <= top) continue;
      bounds.splice(index, 4, left, top, right, bottom);
    }
    const key = [devicePixelRatio, ...bounds].join(',');
    if (key !== previous) {
      previous = key;
      send(...bounds);
    }
  }

  function schedule() {
    if (!pending) {
      pending = true;
      requestAnimationFrame(measure);
    }
  }

  function discover() {
    resize.disconnect();
    visibility.disconnect();
    attributes.disconnect();
    tracked.clear();
    buttons = [...document.querySelectorAll(selector)];
    for (const button of buttons) {
      visibility.observe(button);
      for (let node = button; node && !tracked.has(node); node = node.parentElement) {
        tracked.add(node);
        resize.observe(node);
        attributes.observe(node, {attributeFilter: ['class', 'style', 'hidden', 'disabled', 'aria-disabled', 'inert']});
      }
    }
    if (buttons.length || previous) schedule();
  }

  new MutationObserver(records => {
    for (const record of records) {
      if (record.attributeName === 'data-justcef-caption') return discover();
      if (tracked.has(record.target)) schedule();
      for (const node of record.removedNodes)
        if (tracked.has(node)) return discover();
      for (const node of record.addedNodes)
        if (node.nodeType === 1 && (node.matches(selector) || (node.firstElementChild && node.querySelector(selector)))) return discover();
    }
  }).observe(document, {subtree: true, childList: true, attributeFilter: ['data-justcef-caption']});

  window.addEventListener('pageshow', () => {
    previous = '';
    discover();
  });
  document.fonts.addEventListener('loadingdone', () => { if (buttons.length) schedule(); });
  window.addEventListener('scroll', event => {
    if (buttons.length && (event.target === document || tracked.has(event.target))) schedule();
  }, true);
  for (const type of ['resize', 'load'])
    window.addEventListener(type, () => { if (buttons.length) schedule(); }, true);
  for (const type of ['transitionend', 'transitioncancel', 'animationend', 'animationcancel'])
    window.addEventListener(type, event => { if (tracked.has(event.target)) schedule(); }, true);

  window.addEventListener('click', event => {
    if (!event.isTrusted || event.defaultPrevented || event.button !== 0) return;
    const button = event.target.closest?.(selector);
    if (!button || !enabled(button) || role(button) < 0) return;
    event.preventDefault();
    send(roles[role(button)]);
  });
  discover();
}))JS";

class CaptionHandler final : public CefV8Handler
{
public:
    bool Execute(const CefString&, CefRefPtr<CefV8Value>, const CefV8ValueList& arguments, CefRefPtr<CefV8Value>&, CefString&) override
    {
        auto frame = CefV8Context::GetCurrentContext()->GetFrame();
        if (!frame || !frame->IsMain() || (arguments.size() != 1 && arguments.size() != 12))
            return true;
        auto message = CefProcessMessage::Create(kCaptionMessage);
        auto args = message->GetArgumentList();
        if (arguments.size() == 1)
            args->SetString(0, arguments[0]->GetStringValue());
        else
            for (size_t i = 0; i < arguments.size(); ++i)
                args->SetDouble(i, arguments[i]->GetDoubleValue());
        frame->SendProcessMessage(PID_BROWSER, message);
        return true;
    }

    IMPLEMENT_REFCOUNTING(CaptionHandler);
};
}

void InstallCaptionButtons(CefRefPtr<CefV8Context> context)
{
    CefRefPtr<CefV8Value> install;
    CefRefPtr<CefV8Exception> exception;
    if (context->Eval(kCaptionScript, "justcef://caption/buttons.js", 1, install, exception) && install && install->IsFunction())
        install->ExecuteFunction(nullptr, {CefV8Value::CreateFunction("caption", new CaptionHandler)});
    else
        LOG(ERROR) << "Failed to install caption buttons: " << (exception ? exception->GetMessage().ToString() : "unknown error");
}
