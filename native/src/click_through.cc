#include "click_through.h"

#include "client_manager.h"
#include "client_util.h"
#include "click_through_common.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_app.h"
#include "include/cef_task.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <vector>

namespace click_through
{
namespace
{
using Clock = std::chrono::steady_clock;

constexpr int64_t kCursorIntervalMs = 16;
constexpr int64_t kVisibilityIntervalMs = 500;
constexpr int64_t kMinRegionIntervalMs = 50;
constexpr int64_t kMaxRegionIntervalMs = 2000;
constexpr int64_t kRegionBackoffMs = 200;
constexpr int64_t kRegionCostFactor = 10;
constexpr int64_t kLightRegionCostFactor = 50;
constexpr auto kRequeryInterval = std::chrono::milliseconds(100);
constexpr auto kCursorReplyTimeout = std::chrono::milliseconds(500);
constexpr auto kRegionReplyTimeout = std::chrono::seconds(2);
constexpr int kResizeBorderDip = 4;

CefRefPtr<CefWindow> GetWindow(CefRefPtr<CefBrowser> browser)
{
    CefRefPtr<CefBrowserView> browser_view = browser ? CefBrowserView::GetForBrowser(browser) : nullptr;
    return browser_view ? browser_view->GetWindow() : nullptr;
}

double ZoomFactor(CefRefPtr<CefBrowser> browser)
{
    return std::pow(1.2, browser->GetHost()->GetZoomLevel());
}

int NextQuery()
{
    static int sequence = 0;
    if (sequence == (std::numeric_limits<int>::max)())
        sequence = 0;
    return ++sequence;
}

class Tracker : public CefBaseRefCounted
{
public:
    Tracker(int browser_id, bool resizable, bool region_mode) : browser_id_(browser_id), resizable_(resizable), region_mode_(region_mode) {}

    void Refresh()
    {
        ++generation_;
        Schedule(0);
    }
    void Stop() { stopped_ = true; }

    void Reset(CefRefPtr<CefWindow> window)
    {
        pending_ = false;
        have_point_ = false;
        have_region_ = false;
        region_interval_ms_ = kMinRegionIntervalMs;
        have_state_ = false;
        passthrough_ = false;
        if (window)
            window->SetMouseInputPassthrough(false);
    }

    void OnHitTestResult(int sequence, bool interactive)
    {
        if (stopped_ || region_mode_ || sequence != sequence_ || !pending_)
            return;
        pending_ = false;
        if (!interactive && !passthrough_)
        {
            CefPoint cursor;
            bool down = false;
            if (!shared::PlatformGetCursorState(cursor, down) || down || cursor != query_cursor_)
            {
                have_point_ = false;
                return;
            }
        }
        Apply(!interactive);
    }

    void OnRegionResult(int sequence, CefRefPtr<CefListValue> values, int elapsed_ms)
    {
        if (stopped_ || !region_mode_ || sequence != sequence_ || !pending_)
            return;
        pending_ = false;
        const int64_t interval = std::clamp(elapsed_ms * kLightRegionCostFactor, kMinRegionIntervalMs, kRegionBackoffMs);
        region_interval_ms_ = std::clamp(elapsed_ms * kRegionCostFactor, interval, kMaxRegionIntervalMs);
        CefRefPtr<CefBrowser> browser = ClientManager::GetInstance()->AcquirePointer(browser_id_);
        CefRefPtr<CefWindow> window = GetWindow(browser);
        if (!window || !values)
            return;

        const double zoom = ZoomFactor(browser);
        const CefRect bounds = window->GetBoundsInScreen();
        const CefRect client = window->GetClientAreaBoundsInScreen();
        std::vector<CefRect> region;
        for (size_t i = 0; i + 3 < values->GetSize(); i += 4)
        {
            const int x = static_cast<int>(std::floor(values->GetInt(i) * zoom));
            const int y = static_cast<int>(std::floor(values->GetInt(i + 1) * zoom));
            const int right = static_cast<int>(std::ceil((values->GetInt(i) + values->GetInt(i + 2)) * zoom));
            const int bottom = static_cast<int>(std::ceil((values->GetInt(i + 1) + values->GetInt(i + 3)) * zoom));
            region.emplace_back(client.x - bounds.x + x, client.y - bounds.y + y, right - x, bottom - y);
        }
        if (resizable_ && !window->IsMaximized() && !window->IsFullscreen())
            AddResizeBorder(region, bounds.width, bounds.height);
        if (have_region_ && region == region_)
            return;
        region_ = std::move(region);
        have_region_ = true;
        if (!window->SetMouseInputRegion(region_))
            LOG(WARNING) << "Click-through input regions are unsupported for browser " << browser_id_ << ".";
    }

private:
    static void AddResizeBorder(std::vector<CefRect>& region, int width, int height)
    {
        region.emplace_back(0, 0, width, kResizeBorderDip);
        region.emplace_back(0, height - kResizeBorderDip, width, kResizeBorderDip);
        region.emplace_back(0, 0, kResizeBorderDip, height);
        region.emplace_back(width - kResizeBorderDip, 0, kResizeBorderDip, height);
    }

    void Schedule(int64_t delay_ms)
    {
        CefPostDelayedTask(TID_UI, base::BindOnce(&Tracker::Tick, CefRefPtr<Tracker>(this), generation_), delay_ms);
    }

    void Tick(uint64_t generation)
    {
        if (stopped_ || generation != generation_)
            return;
        CefRefPtr<CefBrowser> browser = ClientManager::GetInstance()->AcquirePointer(browser_id_);
        CefRefPtr<CefWindow> window = GetWindow(browser);
        if (!window)
        {
            stopped_ = true;
            return;
        }

        if (!window->IsVisible() || window->IsMinimized())
        {
            if (pending_ || have_point_ || have_region_ || have_state_)
                Reset(window);
            Schedule(kVisibilityIntervalMs);
            return;
        }

        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - pending_since_);
        if (pending_)
        {
            if (elapsed < (region_mode_ ? kRegionReplyTimeout : kCursorReplyTimeout))
            {
                Schedule(region_mode_ ? kMinRegionIntervalMs : kCursorIntervalMs);
                return;
            }
            Reset(window);
        }

        if (region_mode_)
        {
            if (have_region_ && elapsed.count() < region_interval_ms_)
            {
                Schedule(region_interval_ms_ - elapsed.count());
                return;
            }
            RequestRegion(browser, window);
            Schedule(kMinRegionIntervalMs);
        }
        else
        {
            TrackCursor(browser, window);
            Schedule(kCursorIntervalMs);
        }
    }

    void TrackCursor(CefRefPtr<CefBrowser> browser, CefRefPtr<CefWindow> window)
    {
        CefPoint cursor;
        if (!shared::PlatformGetCursorState(cursor, button_down_))
            return;

        const CefRect bounds = window->GetBoundsInScreen();
        if (cursor.x < bounds.x || cursor.y < bounds.y || cursor.x >= bounds.x + bounds.width || cursor.y >= bounds.y + bounds.height)
            return;

        const int local_x = cursor.x - bounds.x;
        const int local_y = cursor.y - bounds.y;
        if (resizable_ && !window->IsMaximized() && !window->IsFullscreen() &&
            (local_x < kResizeBorderDip || local_y < kResizeBorderDip || local_x >= bounds.width - kResizeBorderDip ||
             local_y >= bounds.height - kResizeBorderDip))
        {
            Apply(false);
            return;
        }

        const CefRect client = window->GetClientAreaBoundsInScreen();
        if (cursor.x < client.x || cursor.y < client.y || cursor.x >= client.x + client.width || cursor.y >= client.y + client.height)
        {
            Apply(false);
            return;
        }

        const CefPoint point(cursor.x - client.x, cursor.y - client.y);
        if (have_point_ && point == last_point_ && Clock::now() - last_query_ < kRequeryInterval)
            return;

        CefRefPtr<CefFrame> frame = browser->GetMainFrame();
        if (!frame)
            return;
        const double zoom = ZoomFactor(browser);
        CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(kClickThroughHitTestMessageName);
        CefRefPtr<CefListValue> args = message->GetArgumentList();
        sequence_ = NextQuery();
        args->SetInt(0, sequence_);
        args->SetDouble(1, point.x / zoom);
        args->SetDouble(2, point.y / zoom);
        frame->SendProcessMessage(PID_RENDERER, message);

        pending_ = true;
        pending_since_ = last_query_ = Clock::now();
        last_point_ = point;
        query_cursor_ = cursor;
        have_point_ = true;
    }

    void RequestRegion(CefRefPtr<CefBrowser> browser, CefRefPtr<CefWindow> window)
    {
        CefRefPtr<CefFrame> frame = browser->GetMainFrame();
        if (!frame)
            return;
        const double zoom = ZoomFactor(browser);
        const CefRect client = window->GetClientAreaBoundsInScreen();
        CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(kClickThroughRegionMessageName);
        CefRefPtr<CefListValue> args = message->GetArgumentList();
        sequence_ = NextQuery();
        args->SetInt(0, sequence_);
        args->SetInt(1, static_cast<int>(std::ceil(client.width / zoom)));
        args->SetInt(2, static_cast<int>(std::ceil(client.height / zoom)));
        frame->SendProcessMessage(PID_RENDERER, message);
        pending_ = true;
        pending_since_ = Clock::now();
    }

    void Apply(bool passthrough)
    {
        if (passthrough && button_down_)
            return;
        if (have_state_ && passthrough == passthrough_)
            return;
        CefRefPtr<CefWindow> window = GetWindow(ClientManager::GetInstance()->AcquirePointer(browser_id_));
        if (!window)
            return;
        window->SetMouseInputPassthrough(passthrough);
        passthrough_ = passthrough;
        have_state_ = true;
    }

    const int browser_id_;
    const bool resizable_;
    const bool region_mode_;
    bool stopped_ = false;
    uint64_t generation_ = 0;

    int sequence_ = 0;
    bool pending_ = false;
    Clock::time_point pending_since_;

    bool button_down_ = false;
    bool have_point_ = false;
    CefPoint last_point_;
    CefPoint query_cursor_;
    Clock::time_point last_query_;

    bool have_state_ = false;
    bool passthrough_ = false;

    bool have_region_ = false;
    std::vector<CefRect> region_;
    int64_t region_interval_ms_ = kMinRegionIntervalMs;

    IMPLEMENT_REFCOUNTING(Tracker);
};

std::unordered_map<int, CefRefPtr<Tracker>>& Trackers()
{
    static std::unordered_map<int, CefRefPtr<Tracker>> trackers;
    return trackers;
}

void StopTracker(int browser_id)
{
    auto& trackers = Trackers();
    auto it = trackers.find(browser_id);
    if (it == trackers.end())
        return;
    it->second->Stop();
    trackers.erase(it);
}
}

ipc::StatusCode SetMode(CefRefPtr<CefBrowser> browser, Mode mode, bool resizable)
{
    CEF_REQUIRE_UI_THREAD();
    CefRefPtr<CefWindow> window = GetWindow(browser);
    if (!window)
        return ipc::StatusCode::Unsupported;

    const int browser_id = browser->GetIdentifier();
    const bool was_content = (Trackers().count(browser_id) != 0);
    StopTracker(browser_id);
    window->SetMouseInputPassthrough(mode == Mode::Window);

    if (was_content && mode != Mode::Content)
    {
        if (auto frame = browser->GetMainFrame())
            frame->SendProcessMessage(PID_RENDERER, CefProcessMessage::Create(kClickThroughClearMessageName));
    }
    if (mode == Mode::Content)
    {
        CefRefPtr<Tracker> tracker = new Tracker(browser_id, resizable, shared::PlatformUsesInputRegionForClickThrough());
        Trackers()[browser_id] = tracker;
        tracker->Refresh();
    }
    return ipc::StatusCode::Ok;
}

bool HandleProcessMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefProcessMessage> message)
{
    const std::string name = message->GetName();
    const bool hit_test = name == kClickThroughHitTestResultMessageName;
    if (!hit_test && name != kClickThroughRegionResultMessageName)
        return false;

    CEF_REQUIRE_UI_THREAD();
    auto& trackers = Trackers();
    auto it = trackers.find(browser->GetIdentifier());
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    if (it == trackers.end() || !args || args->GetSize() < 2)
        return true;
    if (hit_test)
        it->second->OnHitTestResult(args->GetInt(0), args->GetBool(1));
    else
        it->second->OnRegionResult(args->GetInt(0), args->GetList(1), args->GetSize() > 2 ? args->GetInt(2) : 0);
    return true;
}

void OnWindowStateChanged(CefRefPtr<CefBrowser> browser)
{
    CEF_REQUIRE_UI_THREAD();
    auto& trackers = Trackers();
    auto it = trackers.find(browser->GetIdentifier());
    if (it != trackers.end())
        it->second->Refresh();
}

void ResetDocument(CefRefPtr<CefBrowser> browser)
{
    CEF_REQUIRE_UI_THREAD();
    auto& trackers = Trackers();
    auto it = trackers.find(browser->GetIdentifier());
    if (it == trackers.end())
        return;
    it->second->Reset(GetWindow(browser));
    it->second->Refresh();
}

void OnBrowserClosed(int browser_id)
{
    CEF_REQUIRE_UI_THREAD();
    StopTracker(browser_id);
}
}
