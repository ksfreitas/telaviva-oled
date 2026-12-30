#pragma once
// Thin RAII wrapper over the core MQTT ABI (tv_mqtt_*). It adds no policy: each call sends one
// JSON event or one chunk of received bytes and returns the core's result text unchanged.
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// Opaque handle defined by the core in include/telaviva_core.h.
struct TvMqtt;

namespace telaviva {

// Seam for the MQTT driver, so tests can replace the real core.
struct IMqttApi {
    virtual ~IMqttApi() = default;
    // One JSON event in, one JSON result out. An empty string means the ABI call failed.
    virtual std::string step(const std::string& eventJson) = 0;
    // Bytes received on one connection. An empty string means the ABI call failed.
    virtual std::string receive(uint64_t connection, uint64_t nowMs, const std::vector<uint8_t>& bytes) = 0;
};

// Owns one TvMqtt. Created in the constructor and destroyed in the destructor.
// Calls are serialized by a mutex, because the core's handle may not be used from two threads at once.
class CoreMqttApi final : public IMqttApi {
public:
    CoreMqttApi();
    ~CoreMqttApi() override;

    CoreMqttApi(const CoreMqttApi&) = delete;
    CoreMqttApi& operator=(const CoreMqttApi&) = delete;

    std::string step(const std::string& eventJson) override;
    std::string receive(uint64_t connection, uint64_t nowMs, const std::vector<uint8_t>& bytes) override;

private:
    std::mutex mutex_;
    // Null when creation failed; every call then returns an empty string.
    TvMqtt* handle_ = nullptr;
};

}  // namespace telaviva
