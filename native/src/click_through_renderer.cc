#include "click_through_renderer.h"

#include "click_through_common.h"
#include "include/base/cef_logging.h"

#include <chrono>
#include <unordered_map>

namespace
{
constexpr char kClickThroughBootstrapScript[] = R"JS((() => {
  const elementFromPoint = Document.prototype.elementFromPoint;
  const hit = (x, y) => {
    const element = elementFromPoint.call(document, x, y);
    return element !== null && element !== document.documentElement && element !== document.body;
  };

  const region = (width, height) => {
    const rects = [];
    const covers = (rect, left, top, right, bottom) =>
      rect && left >= rect[0] && top >= rect[1] && right <= rect[2] && bottom <= rect[3];
    const walk = (element, enclosing, clip) => {
      const root = element === document.documentElement || element === document.body;
      let ownEnclosing = enclosing, ownClip = clip;
      if (!root) {
        const style = getComputedStyle(element);
        if (style.display === 'none') return;
        const box = element.getBoundingClientRect();
        if (style.display !== 'contents' && style.pointerEvents !== 'none' && style.visibility === 'visible' &&
            box.width > 0 && box.height > 0) {
          const left = Math.max(box.left, clip[0]), top = Math.max(box.top, clip[1]);
          const right = Math.min(box.right, clip[2]), bottom = Math.min(box.bottom, clip[3]);
          if (right > left && bottom > top && !covers(enclosing, left, top, right, bottom)) {
            const r = [Math.floor(left), Math.floor(top), Math.ceil(right), Math.ceil(bottom)];
            rects.push(r[0], r[1], r[2] - r[0], r[3] - r[1]);
            ownEnclosing = r;
          }
        }
        if (style.overflowX !== 'visible' || style.overflowY !== 'visible') {
          ownClip = clip.slice();
          if (style.overflowX !== 'visible') {
            ownClip[0] = Math.max(clip[0], box.left);
            ownClip[2] = Math.min(clip[2], box.right);
          }
          if (style.overflowY !== 'visible') {
            ownClip[1] = Math.max(clip[1], box.top);
            ownClip[3] = Math.min(clip[3], box.bottom);
          }
        }
      }
      if (ownClip[0] >= ownClip[2] || ownClip[1] >= ownClip[3] ||
          covers(ownEnclosing, ownClip[0], ownClip[1], ownClip[2], ownClip[3])) return;
      for (const child of element.children) walk(child, ownEnclosing, ownClip);
      if (element.shadowRoot) for (const child of element.shadowRoot.children) walk(child, ownEnclosing, ownClip);
    };
    walk(document.documentElement, null, [0, 0, width, height]);
    return rects;
  };

  return { hit, region };
})())JS";

struct ClickThroughContext
{
    CefRefPtr<CefV8Context> context;
    CefRefPtr<CefV8Value> hit;
    CefRefPtr<CefV8Value> region;
};

std::unordered_map<int, ClickThroughContext>& Contexts()
{
    static std::unordered_map<int, ClickThroughContext> contexts;
    return contexts;
}

template <typename Read>
void Query(int id, CefRefPtr<CefFrame> frame, bool hit_test, const CefV8ValueList& arguments, Read read)
{
    auto context = frame->GetV8Context();
    if (!context || !context->Enter())
        return;
    auto& contexts = Contexts();
    auto it = contexts.find(id);
    if (it == contexts.end() || !it->second.context->IsSame(context))
    {
        CefRefPtr<CefV8Value> api;
        CefRefPtr<CefV8Exception> exception;
        if (!context->Eval(kClickThroughBootstrapScript, "justcef://click-through/bootstrap.js", 1, api, exception) || !api || !api->IsObject())
        {
            LOG(ERROR) << "Failed to initialize click-through: " << (exception ? exception->GetMessage().ToString() : "unknown error");
            context->Exit();
            return;
        }
        it = contexts.insert_or_assign(id, ClickThroughContext{context, api->GetValue("hit"), api->GetValue("region")}).first;
    }
    auto function = hit_test ? it->second.hit : it->second.region;
    if (function && function->IsFunction())
        read(function->ExecuteFunction(nullptr, arguments));
    context->Exit();
}
}

void ReleaseClickThroughContext(CefRefPtr<CefBrowser> browser, CefRefPtr<CefV8Context> context)
{
    auto& contexts = Contexts();
    auto it = contexts.find(browser->GetIdentifier());
    if (it != contexts.end() && it->second.context->IsSame(context))
        contexts.erase(it);
}

void ClearClickThroughState(CefRefPtr<CefBrowser> browser)
{
    Contexts().erase(browser->GetIdentifier());
}

bool HandleClickThroughProcessMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefProcessMessage> message)
{
    const std::string name = message->GetName();
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    if (name == kClickThroughClearMessageName)
    {
        ClearClickThroughState(browser);
        return true;
    }
    const bool hit_test = name == kClickThroughHitTestMessageName;
    if (!hit_test && name != kClickThroughRegionMessageName)
        return false;

    if (!frame || !frame->IsMain() || !args || args->GetSize() < 3)
        return true;
    const int sequence = args->GetInt(0);
    const int id = browser->GetIdentifier();
    CefRefPtr<CefProcessMessage> reply;
    if (hit_test)
    {
        bool interactive = true;
        Query(id, frame, true, {CefV8Value::CreateDouble(args->GetDouble(1)), CefV8Value::CreateDouble(args->GetDouble(2))},
              [&](CefRefPtr<CefV8Value> result)
              {
                  if (result && result->IsBool())
                      interactive = result->GetBoolValue();
              });
        reply = CefProcessMessage::Create(kClickThroughHitTestResultMessageName);
        reply->GetArgumentList()->SetInt(0, sequence);
        reply->GetArgumentList()->SetBool(1, interactive);
    }
    else
    {
        const int width = args->GetInt(1);
        const int height = args->GetInt(2);
        CefRefPtr<CefListValue> rects = CefListValue::Create();
        const auto started = std::chrono::steady_clock::now();
        bool valid = false;
        Query(id, frame, false, {CefV8Value::CreateInt(width), CefV8Value::CreateInt(height)},
              [&](CefRefPtr<CefV8Value> result)
              {
                  const int count = result && result->IsArray() ? result->GetArrayLength() : -1;
                  if (count < 0 || count % 4 != 0)
                      return;
                  for (int i = 0; i < count; ++i)
                  {
                      auto value = result->GetValue(i);
                      if (!value || !value->IsInt())
                          return;
                      const int coordinate = value->GetIntValue();
                      if (coordinate < 0 || coordinate > (i % 2 ? height : width))
                          return;
                      rects->SetInt(i, coordinate);
                  }
                  valid = true;
              });
        if (!valid)
        {
            rects->Clear();
            rects->SetInt(0, 0);
            rects->SetInt(1, 0);
            rects->SetInt(2, width);
            rects->SetInt(3, height);
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
        reply = CefProcessMessage::Create(kClickThroughRegionResultMessageName);
        reply->GetArgumentList()->SetInt(0, sequence);
        reply->GetArgumentList()->SetList(1, rects);
        reply->GetArgumentList()->SetInt(2, static_cast<int>(elapsed.count()));
    }
    frame->SendProcessMessage(PID_BROWSER, reply);
    return true;
}
