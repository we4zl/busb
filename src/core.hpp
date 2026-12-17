#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <list>
#include <map>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace busb {
using Clock = std::chrono::steady_clock;
// Linux usbmon binary ABI. Setup words are USB little endian; other fields native endian.
struct Header {
    uint64_t id{};
    uint8_t type{}, transfer{}, endpoint{}, device{};
    uint16_t bus{};
    uint8_t setup_flag{}, data_flag{};
    int64_t seconds{};
    int32_t micros{}, status{};
    uint32_t length{}, captured{};
    std::array<uint8_t, 8> setup{};
    int32_t interval{}, start_frame{};
    uint32_t flags{}, descriptors{};
    double timestamp() const { return double(seconds) + micros / 1e6; }
};
static_assert(sizeof(Header) == 64);
static_assert(offsetof(Header, setup) == 40);
struct EventView {
    Header h;
    std::span<const uint8_t> data;
    double timestamp() const { return h.timestamp(); }
    bool input() const { return h.endpoint & 0x80; }
};
struct Event {
    Header h;
    std::vector<uint8_t> data;
    double timestamp() const { return h.timestamp(); }
    operator EventView() const { return {h, data}; }
};
struct Device {
    std::string port, name, vendor, product, serial, speed;
    std::string class_summary, interfaces_text;
    int bus{}, address{};
    std::vector<int> dfu_interfaces;
    bool connected{true}, hub{};
    double megabits{};
};
std::vector<Device> scan_devices(const std::filesystem::path &root = "/sys/bus/usb/devices");
std::string human(double value);
std::string status_name(int status);
std::string hex_preview(std::span<const uint8_t> data, size_t limit = 24);
std::string decode_setup(const Header &h, const Device *device, int forced_interface = -1);
std::string decode_dfu_status(std::span<const uint8_t> data);
std::string decode_bot(std::span<const uint8_t> data);

inline constexpr size_t rate_samples = 180;

struct Counters {
    uint64_t in{}, out{}, transfers{}, errors{};
    double latency_ms{}, max_latency_ms{};
    uint64_t paired{};
    std::deque<double> in_history, out_history;
    uint64_t previous_in{}, previous_out{}, previous_transfers{}, previous_errors{}, previous_paired{};
    double previous_latency_sum{}, pending_window_max{};
    int pending_error{};
    double in_rate{}, out_rate{}, transfer_rate{};
    double window_latency_ms{}, window_max_latency_ms{};
    int last_error{};
    void sample(double seconds);
};
// Only a short preview survives the current read. It is copied with its row
// and never points into the live or replay buffer.
struct Preview {
    std::array<uint8_t, 32> data{};
    uint8_t length{};
    std::span<const uint8_t> bytes() const { return {data.data(), length}; }
};
struct Transfer {
    uint64_t id{};
    double timestamp{};
    std::string port, description;
    int bus{}, address{}, endpoint{}, status{};
    uint32_t length{}, captured{};
    bool input{}, complete{}, dfu{}, has_setup{};
    double latency_ms{-1};
    std::string kind;
    Preview preview;
    std::array<uint8_t, 8> setup{};
};
// Overwrite old rows in place. Sparse ports only allocate the slots they use.
template <size_t Limit> class TransferLog {
    std::vector<Transfer> rows_;
    size_t next_{};

  public:
    size_t size() const { return rows_.size(); }
    const Transfer &newest(size_t offset) const {
        return rows_[(next_ + Limit - 1 - offset) % Limit];
    }
    const Transfer &back() const { return newest(0); }
    Transfer &append() {
        if (rows_.size() < Limit)
            rows_.emplace_back();
        auto &row = rows_[next_];
        next_ = (next_ + 1) % Limit;
        return row;
    }
};
struct PortStats {
    Device device;
    Counters counters;
    std::map<int, Counters> endpoints;
    std::string dfu_status;
    unsigned reconnects{};
};
struct Port : PortStats {
    TransferLog<128> transfers;
};
class Model {
    using Request = std::pair<int, uint64_t>;
    using ExpiryQueue = std::pmr::list<std::pair<Request, double>>;
    struct Pending {
        Header header;
        Preview preview;
        Port *port;
        std::string description;
        bool dfu;
        ExpiryQueue::iterator expiry;
    };
    // Only the capture thread uses these nodes. Recycle them as URBs complete.
    std::pmr::unsynchronized_pool_resource pool_;
    ExpiryQueue expiry_{&pool_};
    std::pmr::map<Request, Pending> pending_{&pool_};
    // Port nodes remain in the map across disconnects. Only the address
    // lookup is rebuilt, so late callbacks still reach their original port.
    std::map<std::pair<int, int>, Port *> addresses_;
    Port &resolve(const Header &h);

  public:
    std::map<std::string, Port> ports;
    Counters total;
    TransferLog<2000> transfers;
    std::deque<std::string> lifecycle;
    uint64_t dropped{}, interval_dropped{}, unpaired{}, expired{};
    int forced_interface{-1};
    void devices(const std::vector<Device> &snapshot, bool initial = false);
    void ingest(const EventView &e);
    void sample(double seconds);
    size_t pending() const { return pending_.size(); }
};

class Source {
  public:
    virtual ~Source() = default;
    // The payload is borrowed until the next read. Recording consumes it
    // synchronously and history retains only the bounded preview.
    virtual std::optional<EventView> next() = 0;
    // Called outside the display lock after next() drains the available batch.
    virtual void wait(int timeout_ms, int batch_ms) = 0;
    virtual bool topology_changed() { return false; }
    virtual uint32_t dropped() { return 0; }
    virtual bool finished() const { return false; }
    virtual std::string label() const = 0;
};
std::unique_ptr<Source> live_source(int bus, size_t snaplen);
std::unique_ptr<Source> demo_source();
std::unique_ptr<Source> replay_source(const std::string &path);
std::vector<Device> demo_devices();
class Recorder {
    int fd_{-1};
    std::array<uint8_t, 64 * 1024> buffer_;
    size_t used_{};
    void bytes(const void *data, size_t size);

  public:
    explicit Recorder(const std::string &path);
    ~Recorder();
    Recorder(const Recorder &) = delete;
    Recorder &operator=(const Recorder &) = delete;
    void append(const EventView &event);
    void flush();
};
struct Options {
    int bus{}, dfu_interface{-1};
    size_t snaplen{4096};
    bool demo{}, list{}, headless{};
    double duration{};
    std::string port, record, replay;
};
void run_ui(Source &source, Model &model, Recorder *recorder, const Options &options);
void run_headless(Source &source, Model &model, Recorder *recorder, const Options &options);
} // namespace busb
