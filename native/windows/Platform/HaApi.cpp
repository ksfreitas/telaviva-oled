#include "HaApi.h"

#include "JsonCodec.h"

#include <telaviva_core.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <vector>

namespace telaviva {

CoreHaApi::CoreHaApi()
{
    // Write to a local first, so a failed create never leaves a stale pointer in handle_.
    TvHa* created = nullptr;
    if (tv_ha_create(TV_CORE_ABI_VERSION, &created) == TV_OK) {
        handle_ = created;
    }
}

CoreHaApi::~CoreHaApi()
{
    // The destructor runs when no other thread can call the API, so it needs no lock.
    tv_ha_destroy(handle_);
}

std::string CoreHaApi::step(const std::string& eventJson)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (handle_ == nullptr) {
        return std::string();
    }

    TvBuffer buffer{nullptr, 0};
    const int32_t status = tv_ha_step(handle_, reinterpret_cast<const uint8_t*>(eventJson.data()),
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

HaReceiveReply CoreHaApi::receive(uint64_t connection, uint64_t nowMs, const std::string& text)
{
    std::lock_guard<std::mutex> lock(mutex_);
    HaReceiveReply reply;
    if (handle_ == nullptr) {
        return reply;
    }

    TvBuffer buffer{nullptr, 0};
    const int32_t status = tv_ha_receive(handle_, connection, nowMs, reinterpret_cast<const uint8_t*>(text.data()),
                                         text.size(), &buffer);
    // A message over the core's limit writes no buffer; the driver then closes the connection.
    if (status == TV_SIZE_LIMIT) {
        reply.tooLarge = true;
        return reply;
    }
    if (status != TV_OK) {
        return reply;
    }

    if (buffer.data != nullptr) {
        reply.json.assign(reinterpret_cast<const char*>(buffer.data), buffer.len);
    }
    tv_buffer_free(&buffer);
    return reply;
}

std::optional<std::string> normalizeHaAddress(const std::string& text)
{
    CoreHaApi api;
    const std::string reply = api.step("{\"type\":\"normalize_url\",\"now_ms\":0,\"text\":" + jsonQuote(text) + "}");
    if (reply.empty()) {
        return std::nullopt;
    }
    try {
        return parseHaStepResult(reply).url;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

}  // namespace telaviva
