#pragma once
// Scripted camera for tests. The test decides when frames, failures and device
// changes happen; the fake records open and close calls and counts deliveries.
// Not thread-safe; tests drive it from one thread. The one exception is a test that runs open() on a second thread
// while the first open() is held in its hook; that test joins the thread before it reads the recorded calls.
#include "Platform/CameraSelection.h"
#include "Platform/CameraSensor.h"
#include "Platform/CameraStatus.h"
#include "Platform/ICameraBackend.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace telaviva {

class FakeCamera final : public ICameraBackend {
public:
    struct OpenCall {
        std::string id;
        double targetFps;
    };

    struct Counters {
        int enumerate = 0;
        int open = 0;
        int close = 0;
        int frames = 0;
        int failures = 0;
        int devicesChanged = 0;
    };

    std::vector<CameraInfo> enumerate() override
    {
        ++counters_.enumerate;
        return devices_;
    }

    bool open(const std::string& cameraId, double targetFps, CameraSensor sensor,
              ICameraBackendCallbacks& callbacks) override
    {
        RunningOpenScope running(*this);
        ++counters_.open;
        openCalls_.push_back(OpenCall{cameraId, targetFps});
        openedSensors_.push_back(sensor);
        if (openHook_) {
            // Moved out and cleared first, so the hook runs once even if it makes another open() call.
            std::function<void()> hook = std::move(openHook_);
            openHook_ = nullptr;
            // Runs before the camera is marked open, as a backend that is still starting does.
            hook();
        }
        if (openFailure_) {
            callbacks.onFailure(*openFailure_);
            return false;
        }
        callbacks_ = &callbacks;
        open_ = true;
        activeSensor_ = sensor;
        return true;
    }

    void close() override
    {
        ++counters_.close;
        if (closeHook_) {
            // Moved out and cleared first, so the hook runs once even if it makes another close() call.
            std::function<void()> hook = std::move(closeHook_);
            closeHook_ = nullptr;
            // Runs before the camera is marked closed, so a stream the hook opens is ended by this close.
            hook();
        }
        open_ = false;
        callbacks_ = nullptr;
    }

    bool isOpen() const override { return open_; }

    void setDevices(std::vector<CameraInfo> devices) { devices_ = std::move(devices); }

    // Makes the next open() calls fail with this failure until cleared.
    void setOpenFailure(const CameraFailure& failure) { openFailure_ = failure; }
    void clearOpenFailure() { openFailure_.reset(); }

    // Runs once, inside the next open() call, after the call is recorded and before the camera is marked open. Lets a
    // test deliver a snapshot or a close while the open is still starting, as a real backend can see them.
    void setOpenHook(std::function<void()> hook) { openHook_ = std::move(hook); }

    // Runs once, inside the next close() call, after the call is recorded and before the camera is marked closed.
    // A stream that the hook opens is ended by this close, as a real backend would end it.
    void setCloseHook(std::function<void()> hook) { closeHook_ = std::move(hook); }

    // Builds a BGRA frame with every pixel set to the same value. Events are
    // dropped while closed, matching a backend that has stopped delivering.
    void emitFrame(int width, int height, uint8_t value, double steadySeconds = 0.0)
    {
        if (!open_ || callbacks_ == nullptr) {
            return;
        }
        CameraFrame frame;
        frame.width = width;
        frame.height = height;
        frame.stride = width * 4;
        frame.steadySeconds = steadySeconds;
        const std::size_t length = static_cast<std::size_t>(frame.stride) * static_cast<std::size_t>(height);
        frame.pixels.assign(length, value);
        for (std::size_t i = 3; i < length; i += 4) {
            frame.pixels[i] = 0xFF;
        }
        ++counters_.frames;
        callbacks_->onFrame(frame);
    }

    // Builds an infrared Gray8 frame with every pixel set to the same gray value, one byte
    // per pixel and stride equal to width. Events are dropped while closed, like emitFrame.
    void emitGray8Frame(int width, int height, uint8_t value, double steadySeconds = 0.0)
    {
        if (!open_ || callbacks_ == nullptr) {
            return;
        }
        CameraFrame frame;
        frame.width = width;
        frame.height = height;
        frame.stride = width;
        frame.steadySeconds = steadySeconds;
        frame.sensor = CameraSensor::Infrared;
        frame.layout = PixelLayout::Gray8;
        const std::size_t length = static_cast<std::size_t>(frame.stride) * static_cast<std::size_t>(height);
        frame.pixels.assign(length, value);
        ++counters_.frames;
        callbacks_->onFrame(frame);
    }

    void emitFailure(const CameraFailure& failure)
    {
        if (!open_ || callbacks_ == nullptr) {
            return;
        }
        ++counters_.failures;
        callbacks_->onFailure(failure);
    }

    void emitDevicesChanged()
    {
        if (!open_ || callbacks_ == nullptr) {
            return;
        }
        ++counters_.devicesChanged;
        callbacks_->onDevicesChanged();
    }

    const std::vector<OpenCall>& openCalls() const { return openCalls_; }
    // The sensor requested by each open() call, in call order.
    const std::vector<CameraSensor>& openedSensors() const { return openedSensors_; }
    // The sensor of the stream the latest successful open() started. Meaningful while isOpen().
    CameraSensor activeSensor() const { return activeSensor_; }
    // The largest number of open() calls that have run at the same time.
    int maxConcurrentOpens() const { return maxConcurrentOpens_.load(); }
    const Counters& counters() const { return counters_; }

private:
    // Counts one open() call as running from its start to its return, and keeps the largest count seen.
    class RunningOpenScope {
    public:
        explicit RunningOpenScope(FakeCamera& camera) : camera_(camera)
        {
            const int running = ++camera_.openersRunning_;
            int seen = camera_.maxConcurrentOpens_.load();
            while (running > seen && !camera_.maxConcurrentOpens_.compare_exchange_weak(seen, running)) {
            }
        }
        ~RunningOpenScope() { --camera_.openersRunning_; }
        RunningOpenScope(const RunningOpenScope&) = delete;
        RunningOpenScope& operator=(const RunningOpenScope&) = delete;

    private:
        FakeCamera& camera_;
    };

    std::vector<CameraInfo> devices_;
    std::optional<CameraFailure> openFailure_;
    std::vector<OpenCall> openCalls_;
    std::vector<CameraSensor> openedSensors_;
    Counters counters_;
    ICameraBackendCallbacks* callbacks_ = nullptr;
    bool open_ = false;
    CameraSensor activeSensor_ = CameraSensor::Color;
    std::function<void()> openHook_;
    std::function<void()> closeHook_;
    // open() calls running now, and the largest count seen. Atomic, so two open() calls can overlap in a test.
    std::atomic<int> openersRunning_{0};
    std::atomic<int> maxConcurrentOpens_{0};
};

}  // namespace telaviva
