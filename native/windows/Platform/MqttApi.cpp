#include "MqttApi.h"

#include <telaviva_core.h>

#include <cstddef>
#include <cstdint>

namespace telaviva {

CoreMqttApi::CoreMqttApi()
{
    // Write to a local first, so a failed create never leaves a stale pointer in handle_.
    TvMqtt* created = nullptr;
    if (tv_mqtt_create(TV_CORE_ABI_VERSION, &created) == TV_OK) {
        handle_ = created;
    }
}

CoreMqttApi::~CoreMqttApi()
{
    // The destructor runs when no other thread can call the API, so it needs no lock.
    tv_mqtt_destroy(handle_);
}

std::string CoreMqttApi::step(const std::string& eventJson)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (handle_ == nullptr) {
        return std::string();
    }

    TvBuffer buffer{nullptr, 0};
    const int32_t status = tv_mqtt_step(handle_, reinterpret_cast<const uint8_t*>(eventJson.data()),
                                        eventJson.size(), &buffer);
    // The core writes no buffer when a step fails, so there is nothing to free.
    if (status != TV_OK) {
        return std::string();
    }

    std::string result;
    if (buffer.data != nullptr) {
        result.assign(reinterpret_cast<const char*>(buffer.data), buffer.len);
    }
    tv_buffer_free(&buffer);
    return result;
}

std::string CoreMqttApi::receive(uint64_t connection, uint64_t nowMs, const std::vector<uint8_t>& bytes)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (handle_ == nullptr) {
        return std::string();
    }

    TvBuffer buffer{nullptr, 0};
    const int32_t status = tv_mqtt_receive(handle_, connection, nowMs, bytes.data(), bytes.size(), &buffer);
    if (status != TV_OK) {
        return std::string();
    }

    std::string result;
    if (buffer.data != nullptr) {
        result.assign(reinterpret_cast<const char*>(buffer.data), buffer.len);
    }
    tv_buffer_free(&buffer);
    return result;
}

}  // namespace telaviva
