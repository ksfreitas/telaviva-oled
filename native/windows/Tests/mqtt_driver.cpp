#include "TestHarness.h"

#include "Fakes.h"
#include "Platform/IMqttTransport.h"
#include "Platform/MqttApi.h"
#include "Platform/MqttDriver.h"
#include "Platform/SensorSettings.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

using telaviva::FakeScheduler;
using telaviva::IMqttApi;
using telaviva::IMqttClock;
using telaviva::IMqttExecutor;
using telaviva::IMqttTransport;
using telaviva::IMqttTransportSink;
using telaviva::MqttBrowseSnapshot;
using telaviva::MqttConnection;
using telaviva::MqttDriver;
using telaviva::SensorItem;
using telaviva::SensorKind;
using telaviva::SensorServerSettings;
using telaviva::SerialExecutor;
using telaviva::UnbiasedInterruptClock;

namespace {

// A reply with nothing to do and no deadline.
const char* const kEmptyReply = R"json({"effects":[],"next_deadline_ms":null,"browse":null})json";

bool contains(const std::string& text, const std::string& needle)
{
    return text.find(needle) != std::string::npos;
}

// The "type" member of an event, or an empty string.
std::string eventType(const std::string& event)
{
    const std::string key = "\"type\":\"";
    const std::size_t at = event.find(key);
    if (at == std::string::npos) {
        return std::string();
    }
    const std::size_t start = at + key.size();
    const std::size_t end = event.find('"', start);
    return end == std::string::npos ? std::string() : event.substr(start, end - start);
}

std::string toHex(const std::vector<uint8_t>& bytes)
{
    static const char kDigits[] = "0123456789abcdef";
    std::string text;
    for (const uint8_t byte : bytes) {
        text.push_back(kDigits[byte >> 4]);
        text.push_back(kDigits[byte & 0xFu]);
    }
    return text;
}

// Effects for a reply, as the core writes them.
std::string openEffect(uint64_t connection)
{
    return "{\"type\":\"open\",\"connection\":" + std::to_string(connection) +
           ",\"host\":\"127.0.0.1\",\"port\":1883,\"tls\":false}";
}

std::string closeEffect(uint64_t connection)
{
    return "{\"type\":\"close\",\"connection\":" + std::to_string(connection) + "}";
}

std::string sendEffect(uint64_t connection, const std::string& hex)
{
    return "{\"type\":\"send\",\"connection\":" + std::to_string(connection) + ",\"hex\":\"" + hex + "\"}";
}

std::string submitEffect(const std::string& commandJson)
{
    // The command is a JSON string inside the reply, so its quotes are escaped.
    std::string escaped;
    for (const char c : commandJson) {
        if (c == '"') {
            escaped += "\\\"";
        } else {
            escaped.push_back(c);
        }
    }
    return "{\"type\":\"submit_command\",\"command_json\":\"" + escaped + "\"}";
}

std::string replyWith(const std::string& effects, const std::string& deadline)
{
    return "{\"effects\":[" + effects + "],\"next_deadline_ms\":" + deadline + ",\"browse\":null}";
}

std::string deadlineReply(uint64_t deadlineMs)
{
    return replyWith(std::string(), std::to_string(deadlineMs));
}

class FakeMqttClock final : public IMqttClock {
public:
    uint64_t nowMs() const override { return now; }
    uint64_t now = 1000;
};

// Inline executor: posted work runs before post() returns, which is how the tests drive the driver.
class InlineExecutor final : public IMqttExecutor {
public:
    void post(std::function<void()> work) override { work(); }
};

struct ReceiveCall {
    uint64_t connection = 0;
    uint64_t nowMs = 0;
    std::vector<uint8_t> bytes;
};

// Scripted core: queued replies go first, in call order, then byType, then an empty reply.
class FakeMqttApi final : public IMqttApi {
public:
    std::string step(const std::string& eventJson) override
    {
        events.push_back(eventJson);
        if (!queued.empty()) {
            const std::string reply = queued.front();
            queued.erase(queued.begin());
            return reply;
        }
        const auto found = byType.find(eventType(eventJson));
        return found != byType.end() ? found->second : std::string(kEmptyReply);
    }

    std::string receive(uint64_t connection, uint64_t nowMs, const std::vector<uint8_t>& bytes) override
    {
        receives.push_back(ReceiveCall{connection, nowMs, bytes});
        return std::string(kEmptyReply);
    }

    std::vector<std::string> events;
    std::vector<std::string> queued;
    std::map<std::string, std::string> byType;
    std::vector<ReceiveCall> receives;
};

struct SentPacket {
    uint64_t connection = 0;
    std::vector<uint8_t> bytes;
};

// Records every call in a shared trace, in order. The driver's sink is set by the driver.
class FakeTransport final : public IMqttTransport {
public:
    explicit FakeTransport(std::vector<std::string>& trace) : trace_(trace) {}

    void setSink(IMqttTransportSink* sink) override { sink_ = sink; }

    void open(uint64_t connection, const std::string& host, uint16_t port, bool tls) override
    {
        trace_.push_back("open " + std::to_string(connection) + " " + host + ":" + std::to_string(port) +
                         " tls=" + (tls ? std::string("1") : std::string("0")));
        opened.push_back(connection);
    }

    void send(uint64_t connection, const std::vector<uint8_t>& bytes) override
    {
        trace_.push_back("send " + std::to_string(connection) + " " + toHex(bytes));
        sent.push_back(SentPacket{connection, bytes});
    }

    void close(uint64_t connection) override
    {
        trace_.push_back("close " + std::to_string(connection));
        closed.push_back(connection);
    }

    IMqttTransportSink* sink() const { return sink_; }

    std::vector<uint64_t> opened;
    std::vector<uint64_t> closed;
    std::vector<SentPacket> sent;

private:
    std::vector<std::string>& trace_;
    IMqttTransportSink* sink_ = nullptr;
};

// The driver under test, wired to the fakes. Every submitted command is also recorded in the trace.
struct Rig {
    std::vector<std::string> trace;
    FakeMqttApi api;
    FakeTransport transport{trace};
    InlineExecutor executor;
    FakeScheduler scheduler;
    FakeMqttClock clock;
    std::vector<std::string> commands;
    MqttDriver driver;

    Rig()
        : driver(api, transport, executor, scheduler, clock, [this](const std::string& json) {
              trace.push_back("submit " + json);
              commands.push_back(json);
          })
    {
    }
};

// Moves the clock and the scheduler together, so each timer runs at its due clock time.
void advanceBoth(Rig& rig, int ms)
{
    rig.clock.now += static_cast<uint64_t>(ms);
    rig.scheduler.advance(std::chrono::milliseconds(ms));
}

int countEvents(const FakeMqttApi& api, const std::string& type)
{
    int count = 0;
    for (const std::string& event : api.events) {
        if (eventType(event) == type) {
            ++count;
        }
    }
    return count;
}

// The most recent event of the given type, or an empty string.
std::string lastEvent(const FakeMqttApi& api, const std::string& type)
{
    for (auto it = api.events.rbegin(); it != api.events.rend(); ++it) {
        if (eventType(*it) == type) {
            return *it;
        }
    }
    return std::string();
}

SensorServerSettings server(bool enabled, const std::string& host)
{
    SensorServerSettings settings;
    settings.enabled = enabled;
    settings.host = host;
    settings.port = 1883;
    return settings;
}

SensorItem numericItem()
{
    SensorItem item;
    item.id = "s-1f3a";
    item.name = "Office light";
    item.kind = SensorKind::Numeric;
    item.topic = "zigbee2mqtt/office";
    item.field = "/illuminance";
    item.availabilityTopic = "zigbee2mqtt/office/availability";
    return item;
}

SensorItem booleanItem()
{
    SensorItem item;
    item.id = "s-88c0";
    item.name = "Desk radar";
    item.kind = SensorKind::Boolean;
    item.topic = "zigbee2mqtt/desk";
    item.field = "/occupancy";
    item.present = std::string("true");
    item.absent = std::string("false");
    return item;
}

}  // namespace

TEST(mqtt_driver_executes_effects_in_order)
{
    Rig rig;
    rig.api.queued.push_back(replyWith(
        openEffect(7) + "," + sendEffect(7, "c000") + "," + submitEffect(R"json({"type":"sensor_state"})json") +
            "," + closeEffect(7),
        "null"));
    rig.driver.suspend();

    const std::vector<std::string> expected = {
        "open 7 127.0.0.1:1883 tls=0",
        "send 7 c000",
        "submit {\"type\":\"sensor_state\"}",
        "close 7",
    };
    CHECK(rig.trace == expected);
    CHECK_EQ(rig.commands.size(), std::size_t{1});
}

TEST(mqtt_driver_send_passes_decoded_bytes_and_skips_invalid_hex)
{
    Rig rig;
    rig.api.queued.push_back(replyWith(openEffect(7) + "," + sendEffect(7, "zz") + "," + sendEffect(7, "10"), "null"));
    rig.driver.suspend();

    // Odd-length and non-hex text are skipped; only the valid packet is sent.
    CHECK_EQ(rig.transport.sent.size(), std::size_t{1});
    if (!rig.transport.sent.empty()) {
        CHECK_EQ(rig.transport.sent[0].connection, uint64_t{7});
        CHECK(rig.transport.sent[0].bytes == std::vector<uint8_t>{0x10});
    }
}

TEST(mqtt_driver_next_deadline_arms_one_timer_and_sends_tick_at_the_deadline)
{
    Rig rig;
    rig.api.queued.push_back(deadlineReply(1500));
    rig.driver.suspend();
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});

    advanceBoth(rig, 499);
    CHECK_EQ(countEvents(rig.api, "tick"), 0);

    advanceBoth(rig, 1);
    CHECK_EQ(countEvents(rig.api, "tick"), 1);
    CHECK(contains(lastEvent(rig.api, "tick"), "\"now_ms\":1500"));
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{0});
}

TEST(mqtt_driver_changed_deadline_replaces_the_timer_and_equal_deadline_does_not_duplicate)
{
    Rig rig;
    rig.api.queued.push_back(deadlineReply(1500));
    rig.driver.suspend();
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});

    // The same deadline arms nothing new.
    rig.api.queued.push_back(deadlineReply(1500));
    rig.driver.resume();
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});

    // A later deadline replaces the timer; the old one must not fire.
    rig.api.queued.push_back(deadlineReply(2000));
    rig.driver.suspend();
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});

    advanceBoth(rig, 500);
    CHECK_EQ(countEvents(rig.api, "tick"), 0);

    advanceBoth(rig, 500);
    CHECK_EQ(countEvents(rig.api, "tick"), 1);
}

TEST(mqtt_driver_null_deadline_cancels_the_timer)
{
    Rig rig;
    rig.api.queued.push_back(deadlineReply(1500));
    rig.api.queued.push_back(replyWith(std::string(), "null"));
    rig.driver.suspend();
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});

    rig.driver.resume();
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{0});

    advanceBoth(rig, 1000);
    CHECK_EQ(countEvents(rig.api, "tick"), 0);
}

TEST(mqtt_driver_tick_reply_can_arm_the_next_deadline)
{
    Rig rig;
    rig.api.queued.push_back(deadlineReply(1500));
    rig.api.queued.push_back(deadlineReply(2000));
    rig.api.queued.push_back(replyWith(std::string(), "null"));
    rig.driver.suspend();

    advanceBoth(rig, 500);
    CHECK_EQ(countEvents(rig.api, "tick"), 1);
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});

    advanceBoth(rig, 500);
    CHECK_EQ(countEvents(rig.api, "tick"), 2);
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{0});
}

TEST(mqtt_driver_receive_passes_the_bytes_of_a_live_connection_to_the_core)
{
    Rig rig;
    rig.api.queued.push_back(replyWith(openEffect(7), "null"));
    rig.driver.suspend();

    rig.transport.sink()->onReceived(7, std::vector<uint8_t>{0x20, 0x02, 0x00, 0x00});

    CHECK_EQ(rig.api.receives.size(), std::size_t{1});
    if (!rig.api.receives.empty()) {
        CHECK_EQ(rig.api.receives[0].connection, uint64_t{7});
        CHECK_EQ(rig.api.receives[0].nowMs, uint64_t{1000});
        CHECK(rig.api.receives[0].bytes == (std::vector<uint8_t>{0x20, 0x02, 0x00, 0x00}));
    }
}

TEST(mqtt_driver_stale_transport_events_are_dropped)
{
    Rig rig;
    // Connection 7 is opened and then closed by the core.
    rig.api.queued.push_back(replyWith(openEffect(7) + "," + closeEffect(7), "null"));
    rig.driver.suspend();

    IMqttTransportSink* sink = rig.transport.sink();
    sink->onReceived(7, std::vector<uint8_t>{0x20});
    sink->onClosed(7, std::string("unreachable"));
    sink->onOpened(7);
    // A connection the driver never opened.
    sink->onClosed(9, std::nullopt);

    CHECK_EQ(rig.api.receives.size(), std::size_t{0});
    CHECK_EQ(countEvents(rig.api, "opened"), 0);
    CHECK_EQ(countEvents(rig.api, "closed"), 0);

    // A connection still open reports its failure once; a second report is stale.
    rig.api.queued.push_back(replyWith(openEffect(8), "null"));
    rig.driver.resume();
    sink->onClosed(8, std::string("unreachable"));
    sink->onClosed(8, std::nullopt);
    CHECK_EQ(countEvents(rig.api, "closed"), 1);
    CHECK(contains(lastEvent(rig.api, "closed"), "\"error\":\"unreachable\""));
}

TEST(mqtt_driver_opened_and_closed_events_carry_the_time)
{
    Rig rig;
    rig.api.queued.push_back(replyWith(openEffect(7), "null"));
    rig.driver.suspend();

    rig.clock.now = 2000;
    rig.transport.sink()->onOpened(7);
    CHECK(lastEvent(rig.api, "opened") == R"json({"type":"opened","now_ms":2000,"connection":7})json");

    rig.transport.sink()->onClosed(7, std::nullopt);
    CHECK(lastEvent(rig.api, "closed") == R"json({"type":"closed","now_ms":2000,"connection":7,"error":null})json");
}

TEST(mqtt_driver_suspend_and_resume_carry_the_time)
{
    Rig rig;
    rig.clock.now = 5000;
    rig.driver.suspend();
    CHECK(lastEvent(rig.api, "suspend") == R"json({"type":"suspend","now_ms":5000})json");

    rig.clock.now = 9000;
    rig.driver.resume();
    CHECK(lastEvent(rig.api, "resume") == R"json({"type":"resume","now_ms":9000})json");
}

TEST(mqtt_driver_configure_sends_only_real_changes)
{
    Rig rig;
    const std::vector<SensorItem> items{numericItem()};
    const SensorServerSettings enabled = server(true, "192.168.1.10");

    rig.driver.configure(enabled, "pw", items);
    CHECK_EQ(countEvents(rig.api, "configure"), 1);

    // Same server, password and items: nothing is sent.
    rig.driver.configure(enabled, "pw", items);
    CHECK_EQ(countEvents(rig.api, "configure"), 1);

    rig.driver.configure(server(true, "192.168.1.11"), "pw", items);
    CHECK_EQ(countEvents(rig.api, "configure"), 2);

    rig.driver.configure(server(true, "192.168.1.11"), "other", items);
    CHECK_EQ(countEvents(rig.api, "configure"), 3);

    rig.driver.configure(server(true, "192.168.1.11"), "other", {numericItem(), booleanItem()});
    CHECK_EQ(countEvents(rig.api, "configure"), 4);

    rig.driver.configure(server(true, "192.168.1.11"), "other", {numericItem(), booleanItem()});
    CHECK_EQ(countEvents(rig.api, "configure"), 4);

    // Disabling is a change too.
    rig.driver.configure(server(false, "192.168.1.11"), "other", {numericItem(), booleanItem()});
    CHECK_EQ(countEvents(rig.api, "configure"), 5);
    CHECK(contains(lastEvent(rig.api, "configure"), "\"enabled\":false"));
}

TEST(mqtt_driver_configure_event_carries_the_server_password_and_items)
{
    Rig rig;
    rig.clock.now = 1000;
    rig.driver.configure(server(true, "192.168.1.10"), "pw", {numericItem()});
    const std::string numeric = lastEvent(rig.api, "configure");
    CHECK(numeric.find("\"type\":\"configure\",\"now_ms\":1000,") == std::size_t{1});
    CHECK(contains(numeric, "\"host\":\"192.168.1.10\""));
    CHECK(contains(numeric, "\"port\":1883"));
    CHECK(contains(numeric, "\"password\":\"pw\""));
    CHECK(contains(numeric, "\"kind\":\"numeric\""));
    CHECK(contains(numeric, "\"availability_topic\":\"zigbee2mqtt/office/availability\""));
    // Numeric sensors never carry present or absent.
    CHECK(!contains(numeric, "\"present\""));

    rig.driver.configure(server(true, "192.168.1.10"), "pw", {booleanItem()});
    const std::string boolean = lastEvent(rig.api, "configure");
    CHECK(contains(boolean, "\"kind\":\"boolean\""));
    CHECK(contains(boolean, "\"present\":\"true\""));
    CHECK(contains(boolean, "\"absent\":\"false\""));
    CHECK(contains(boolean, "\"field\":\"/occupancy\""));
}

TEST(mqtt_driver_browse_events_run_in_order_and_list_the_topics)
{
    Rig rig;
    const std::string browseReply =
        R"json({"effects":[],"next_deadline_ms":null,"browse":{"state":"connected","error":null,"truncated":false,)json"
        R"json("topics":[{"topic":"zigbee2mqtt/office","retained":true,"fields":[{"field":"/illuminance","text":"142","kinds":["numeric"]}],)json"
        R"json("availability_topic":""}]}})json";
    rig.api.queued.push_back(kEmptyReply);
    rig.api.queued.push_back(kEmptyReply);
    rig.api.queued.push_back(browseReply);

    rig.driver.browseStart(server(true, "192.168.1.10"), "pw");
    rig.driver.browseStop();
    int calls = 0;
    MqttBrowseSnapshot received;
    rig.driver.browseList([&calls, &received](const MqttBrowseSnapshot& snapshot) {
        ++calls;
        received = snapshot;
    });

    const std::vector<std::string> types = {"browse_start", "browse_stop", "browse_list"};
    CHECK_EQ(rig.api.events.size(), std::size_t{3});
    for (std::size_t i = 0; i < rig.api.events.size() && i < types.size(); ++i) {
        CHECK_EQ(eventType(rig.api.events[i]), types[i]);
    }
    CHECK(contains(rig.api.events[0], "\"password\":\"pw\""));

    CHECK_EQ(calls, 1);
    CHECK(received.state == MqttConnection::Connected);
    CHECK(!received.truncated);
    CHECK_EQ(received.topics.size(), std::size_t{1});
    if (!received.topics.empty()) {
        CHECK(received.topics[0].topic == "zigbee2mqtt/office");
        CHECK(received.topics[0].retained);
        CHECK_EQ(received.topics[0].fields.size(), std::size_t{1});
        if (!received.topics[0].fields.empty()) {
            CHECK(received.topics[0].fields[0].field == "/illuminance");
            CHECK(received.topics[0].fields[0].text == "142");
        }
    }
}

TEST(mqtt_driver_sensor_tick_fires_after_the_delay_with_the_current_time)
{
    Rig rig;
    rig.driver.setSensorTick(1500);
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});

    advanceBoth(rig, 1499);
    CHECK_EQ(rig.commands.size(), std::size_t{0});

    advanceBoth(rig, 1);
    CHECK_EQ(rig.commands.size(), std::size_t{1});
    if (!rig.commands.empty()) {
        CHECK(rig.commands[0] == R"json({"type":"sensor_tick","at_ms":2500})json");
    }
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{0});
}

// The clock starts at 1000 in these tests, so setSensorTick(500) is due at 1500.
TEST(mqtt_driver_sensor_tick_later_request_keeps_the_earlier_pending_tick)
{
    Rig rig;
    rig.driver.setSensorTick(500);
    // Snapshots keep asking for a later tick; the earlier one must not be postponed.
    rig.driver.setSensorTick(2000);
    rig.driver.setSensorTick(2000);
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});

    advanceBoth(rig, 499);
    CHECK_EQ(rig.commands.size(), std::size_t{0});
    advanceBoth(rig, 1);
    CHECK_EQ(rig.commands.size(), std::size_t{1});
    if (!rig.commands.empty()) {
        CHECK(rig.commands[0] == R"json({"type":"sensor_tick","at_ms":1500})json");
    }
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{0});
}

TEST(mqtt_driver_sensor_tick_earlier_request_replaces_the_pending_one)
{
    Rig rig;
    rig.driver.setSensorTick(2000);
    rig.driver.setSensorTick(500);
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});

    advanceBoth(rig, 500);
    CHECK_EQ(rig.commands.size(), std::size_t{1});
    if (!rig.commands.empty()) {
        CHECK(rig.commands[0] == R"json({"type":"sensor_tick","at_ms":1500})json");
    }

    // The replaced timer does not fire later.
    advanceBoth(rig, 5000);
    CHECK_EQ(rig.commands.size(), std::size_t{1});
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{0});
}

TEST(mqtt_driver_sensor_tick_next_request_schedules_normally_after_a_tick_fires)
{
    Rig rig;
    rig.driver.setSensorTick(500);
    advanceBoth(rig, 500);
    CHECK_EQ(rig.commands.size(), std::size_t{1});
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{0});

    // Requested at clock 1500, so due at 3500.
    rig.driver.setSensorTick(2000);
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{1});
    advanceBoth(rig, 1999);
    CHECK_EQ(rig.commands.size(), std::size_t{1});
    advanceBoth(rig, 1);
    CHECK_EQ(rig.commands.size(), std::size_t{2});
}

TEST(mqtt_driver_sensor_tick_nullopt_cancels_the_pending_one)
{
    Rig rig;
    rig.driver.setSensorTick(1000);
    rig.driver.setSensorTick(std::nullopt);
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{0});
    advanceBoth(rig, 5000);
    CHECK_EQ(rig.commands.size(), std::size_t{0});
}

TEST(mqtt_driver_shutdown_closes_everything_and_delivers_nothing_afterwards)
{
    Rig rig;
    rig.api.queued.push_back(replyWith(openEffect(7), "1500"));
    rig.driver.configure(server(true, "192.168.1.10"), "pw", {numericItem()});
    rig.driver.setSensorTick(2000);
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{2});

    rig.driver.shutdown();
    CHECK_EQ(rig.scheduler.pendingCount(), std::size_t{0});
    CHECK_EQ(countEvents(rig.api, "browse_stop"), 1);
    CHECK(contains(lastEvent(rig.api, "configure"), "\"enabled\":false"));
    CHECK_EQ(rig.transport.closed.size(), std::size_t{1});
    CHECK(rig.transport.closed == std::vector<uint64_t>{7});

    const std::size_t eventsAfterShutdown = rig.api.events.size();
    rig.transport.sink()->onReceived(7, std::vector<uint8_t>{0x20});
    rig.transport.sink()->onClosed(7, std::nullopt);
    rig.driver.suspend();
    rig.driver.resume();
    rig.driver.browseList([](const MqttBrowseSnapshot&) {});
    rig.driver.setSensorTick(5);
    rig.driver.configure(server(true, "192.168.1.12"), "pw", {numericItem()});
    advanceBoth(rig, 10000);

    CHECK_EQ(rig.api.events.size(), eventsAfterShutdown);
    CHECK_EQ(rig.api.receives.size(), std::size_t{0});
    CHECK_EQ(rig.commands.size(), std::size_t{0});
    CHECK_EQ(rig.transport.closed.size(), std::size_t{1});

    // A second shutdown does nothing.
    rig.driver.shutdown();
    CHECK_EQ(rig.api.events.size(), eventsAfterShutdown);
}

TEST(mqtt_driver_shutdown_runs_only_close_effects)
{
    Rig rig;
    rig.api.queued.push_back(replyWith(openEffect(7), "null"));
    rig.driver.suspend();
    // The replies to shutdown's own events would submit a command and close connection 7.
    rig.api.byType["browse_stop"] = replyWith(submitEffect(R"json({"type":"sensor_state"})json"), "null");
    rig.api.byType["configure"] = replyWith(
        submitEffect(R"json({"type":"sensor_state"})json") + "," + closeEffect(7), "null");

    rig.driver.shutdown();

    CHECK_EQ(rig.commands.size(), std::size_t{0});
    // Connection 7 is closed once, by the core's close effect; shutdown does not close it again.
    CHECK_EQ(rig.transport.closed.size(), std::size_t{1});
}

TEST(mqtt_driver_serial_executor_runs_posted_work_in_order)
{
    std::vector<int> order;
    {
        SerialExecutor executor;
        for (int i = 0; i < 50; ++i) {
            executor.post([&order, i] { order.push_back(i); });
        }
        // The destructor runs the queued work before it joins the thread.
    }
    CHECK_EQ(order.size(), std::size_t{50});
    bool inOrder = true;
    for (std::size_t i = 0; i < order.size(); ++i) {
        inOrder = inOrder && order[i] == static_cast<int>(i);
    }
    CHECK(inOrder);
}

TEST(mqtt_driver_clock_is_monotonic_in_milliseconds)
{
    UnbiasedInterruptClock clock;
    const uint64_t first = clock.nowMs();
    const uint64_t second = clock.nowMs();
    CHECK(first > uint64_t{0});
    CHECK(second >= first);
}

TEST(mqtt_driver_destruction_with_timers_pending_cancels_them)
{
    FakeScheduler scheduler;
    FakeMqttClock clock;
    FakeMqttApi api;
    std::vector<std::string> trace;
    FakeTransport transport(trace);
    InlineExecutor executor;
    {
        MqttDriver driver(api, transport, executor, scheduler, clock, [](const std::string&) {});
        api.queued.push_back(deadlineReply(1500));
        driver.suspend();
        driver.setSensorTick(3000);
        CHECK_EQ(scheduler.pendingCount(), std::size_t{2});
    }
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    CHECK(transport.sink() == nullptr);
}

TEST(mqtt_driver_with_the_real_core_opens_and_sends_connect)
{
    telaviva::CoreMqttApi api;
    FakeScheduler scheduler;
    FakeMqttClock clock;
    std::vector<std::string> trace;
    FakeTransport transport(trace);
    InlineExecutor executor;
    std::vector<std::string> commands;
    MqttDriver driver(api, transport, executor, scheduler, clock,
                      [&commands](const std::string& json) { commands.push_back(json); });

    driver.configure(server(true, "127.0.0.1"), "", {});
    CHECK_EQ(transport.opened.size(), std::size_t{1});
    if (transport.opened.empty()) {
        return;
    }
    const uint64_t connection = transport.opened[0];
    CHECK(contains(trace[0], "127.0.0.1:1883"));

    transport.sink()->onOpened(connection);
    // The first packet the core sends is CONNECT (type 1, first byte 0x10), with the protocol name "MQTT".
    CHECK_EQ(transport.sent.size(), std::size_t{1});
    if (!transport.sent.empty()) {
        const std::vector<uint8_t>& packet = transport.sent[0].bytes;
        CHECK(!packet.empty() && packet[0] == 0x10);
        const std::vector<uint8_t> protocol{0x00, 0x04, 'M', 'Q', 'T', 'T'};
        CHECK(std::search(packet.begin(), packet.end(), protocol.begin(), protocol.end()) != packet.end());
    }

    driver.shutdown();
    CHECK(transport.closed == std::vector<uint64_t>{connection});
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    // The core reports its connection state as sensor_state commands; the driver submits them unchanged.
    for (const std::string& command : commands) {
        CHECK(contains(command, "\"type\":\"sensor_state\""));
    }
}
