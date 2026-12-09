#pragma once
#include "pch.h"
#include "Host/OsdWindow.h"
#include "Platform/MonitorHandles.h"
#include "Platform/OsdModel.h"

#include <atomic>
#include <memory>
#include <string>

namespace telaviva::host {

// Drives the on-screen indicator for the volume keys. The model, the window and the timers live on
// the UI thread. show and update may be called from any thread: they marshal to the dispatcher.
// The window is created lazily on the first show.
class OsdController {
public:
    OsdController(winrt::Microsoft::UI::Dispatching::DispatcherQueue const& dispatcher, std::shared_ptr<telaviva::MonitorHandles> handles);
    ~OsdController();
    OsdController(const OsdController&) = delete;
    OsdController& operator=(const OsdController&) = delete;

    // Any thread. Marshals to the UI thread, where the model decides between show and update.
    void show(telaviva::OsdContent content);
    // Any thread. Ignored while hidden, and for a monitor other than the one shown.
    void update(std::string const& monitorId, double value);
    // Any thread, lock-free.
    bool visible() const;

private:
    // UI thread only.
    void present(telaviva::OsdContent const& content);
    void applyContent(telaviva::OsdContent const& content);
    void announce(telaviva::OsdContent const& content);
    HMONITOR monitorFor(std::string const& monitorId) const;
    static telaviva::OsdSchedule makeSchedule(winrt::Microsoft::UI::Dispatching::DispatcherQueue const& dispatcher);

    winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher_{ nullptr };
    std::shared_ptr<telaviva::MonitorHandles> handles_;
    // Created on the first show. Declared before model_, so model_ is destroyed first and its timers stop before the window.
    std::unique_ptr<OsdWindow> window_;
    std::unique_ptr<telaviva::OsdModel> model_;
    // The monitor the window was last placed on, so a value change does not move the window.
    std::string placedMonitorId_;
    // Mirrors model_->visible(); read from any thread without the dispatcher.
    std::atomic<bool> visible_{ false };
    // Cleared first thing in the destructor. Each dispatched lambda copies it and returns when it is false.
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
};

}  // namespace telaviva::host
