#pragma once
// Thin RAII wrapper over the core Home Assistant ABI (tv_ha_*). It adds no policy: each call sends one JSON event
// or one complete WebSocket text message, and returns the core's result text unchanged. normalizeHaAddress is the
// synchronous address check of the Settings page; it uses its own short-lived handle and opens nothing.
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

// Opaque handle defined by the core in include/telaviva_core.h.
struct TvHa;

namespace telaviva {

// The outcome of one receive call: the JSON result, or tooLarge when the core refused the message's size.
struct HaReceiveReply {
    // Empty when the ABI call failed.
    std::string json;
    bool tooLarge = false;
};

// Seam for the Home Assistant driver, so tests can replace the real core.
struct IHaApi {
    virtual ~IHaApi() = default;
    // One JSON event in, one JSON result out. An empty string means the ABI call failed.
    virtual std::string step(const std::string& eventJson) = 0;
    // One complete WebSocket text message received on one connection.
    virtual HaReceiveReply receive(uint64_t connection, uint64_t nowMs, const std::string& text) = 0;
};

// Owns one TvHa. Created in the constructor and destroyed in the destructor.
// Calls are serialized by a mutex, because the core's handle may not be used from two threads at once.
class CoreHaApi final : public IHaApi {
public:
    CoreHaApi();
    ~CoreHaApi() override;

    CoreHaApi(const CoreHaApi&) = delete;
    CoreHaApi& operator=(const CoreHaApi&) = delete;

    std::string step(const std::string& eventJson) override;
    HaReceiveReply receive(uint64_t connection, uint64_t nowMs, const std::string& text) override;

private:
    std::mutex mutex_;
    // Null when creation failed; every call then returns an empty string.
    TvHa* handle_ = nullptr;
};

// The core's address rules for the text the user typed: the normalized address, or nullopt when the core refuses it.
// Each call creates and destroys its own handle, so it needs no session.
std::optional<std::string> normalizeHaAddress(const std::string& text);

}  // namespace telaviva
