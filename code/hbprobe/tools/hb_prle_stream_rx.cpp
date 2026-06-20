#include <libusb.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr uint16_t kVid = 0x0D28;
constexpr uint16_t kPid = 0x0205;
constexpr int kInterfaceLa = 4;
constexpr uint8_t kEpLaIn0 = 0x85;
constexpr uint8_t kEpLaIn1 = 0x86;
constexpr uint8_t kReqLaReset = 0x33;
constexpr uint8_t kReqPrleConfig = 0x5D;
constexpr uint8_t kReqPrleStart = 0x5E;
constexpr uint8_t kReqPrleStop = 0x5F;
constexpr uint8_t kReqPrleStreamStart = 0x66;
constexpr uint8_t kReqPrleStreamStop = 0x67;
constexpr uint32_t kPrlbMagic = 0x424C5250;
constexpr size_t kBlockHeaderBytes = 64;
constexpr uint32_t kMaxVendorConfigValue = 0x0fffffffU;

uint16_t le16(const uint8_t *p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t le32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t le64(const uint8_t *p) {
    uint64_t value = 0;
    for (int i = 7; i >= 0; --i) {
        value = (value << 8) | p[i];
    }
    return value;
}

struct Options {
    int sample_rate = 40000000;
    double seconds = 1.0;
    uint32_t enabled_mask = 0x7f;
    uint32_t raw_mask = 0;
    int chunk_size = 512;
    int async_depth = 8;
    int timeout_ms = 100;
    int drain_ms = 3000;
    int psram_bytes = 30 * 1024 * 1024;
    int payload_bytes = 161280;
    bool quiet = false;
    bool reset_first = false;
    std::string output_path;
};

struct BlockHeader {
    uint16_t header_bytes = 0;
    uint32_t block_bytes = 0;
    uint32_t payload_bytes = 0;
    uint64_t sequence = 0;
};

struct StreamStats {
    uint64_t chunk_reads = 0;
    uint64_t chunk_bytes = 0;
    uint64_t by_ep[2] = {0, 0};
    uint64_t blocks = 0;
    uint64_t payload_bytes = 0;
    uint64_t bad_headers = 0;
    uint64_t invalid_payload_lengths = 0;
    uint64_t payload_short_blocks = 0;
    uint64_t payload_extra_bytes = 0;
    uint64_t resync_bytes = 0;
    uint64_t duplicate_sequences = 0;
    uint64_t sequence_errors = 0;
    uint64_t sorted_sequence_errors = 0;
    uint64_t missing_sequences = 0;
    uint64_t stale_initial_sequences = 0;
    uint64_t stale_future_sequences = 0;
    uint64_t async_completed = 0;
    uint64_t async_timeouts = 0;
    uint64_t async_errors = 0;
    uint64_t async_cancelled = 0;
    uint64_t async_ordered_high_watermark = 0;
    uint64_t last_sequence = 0;
    bool have_last_sequence = false;
    bool sequence_started = false;
    std::set<uint64_t> sequences;
    std::map<uint64_t, std::vector<uint8_t>> blocks_by_sequence;
};

bool decode_block_header(const uint8_t *data, size_t len, BlockHeader *header) {
    if (len < kBlockHeaderBytes || le32(data) != kPrlbMagic) {
        return false;
    }
    header->header_bytes = le16(data + 6);
    header->sequence = le64(data + 16);
    header->block_bytes = le32(data + 28);
    header->payload_bytes = le32(data + 32);
    if (header->header_bytes < kBlockHeaderBytes ||
        header->block_bytes < header->header_bytes ||
        header->payload_bytes > header->block_bytes - header->header_bytes) {
        return false;
    }
    return true;
}

class PrleReassembler {
  public:
    PrleReassembler(StreamStats *stats, bool capture_blocks)
        : stats_(stats), capture_blocks_(capture_blocks) {}

    void append(uint8_t ep, const uint8_t *data, size_t len) {
        const int ep_index = ep == kEpLaIn1 ? 1 : 0;
        stats_->chunk_reads++;
        stats_->chunk_bytes += len;
        stats_->by_ep[ep_index] += len;

        auto &buf = carry_[ep_index];
        buf.insert(buf.end(), data, data + len);
        parse(ep_index);
    }

    void flush() {
        for (int ep_index = 0; ep_index < 2; ++ep_index) {
            parse(ep_index);
            if (!carry_[ep_index].empty()) {
                stats_->payload_short_blocks++;
            }
        }
        finalize_sequence_stats();
    }

  private:
    void parse(int ep_index) {
        auto &buf = carry_[ep_index];
        while (buf.size() >= kBlockHeaderBytes) {
            if (le32(buf.data()) != kPrlbMagic) {
                size_t next = std::string::npos;
                for (size_t i = 1; i + 4 <= buf.size(); ++i) {
                    if (le32(buf.data() + i) == kPrlbMagic) {
                        next = i;
                        break;
                    }
                }
                if (next == std::string::npos) {
                    const size_t drop = buf.size() > 3 ? buf.size() - 3 : 0;
                    if (drop) {
                        stats_->bad_headers++;
                        stats_->resync_bytes += drop;
                        buf.erase(buf.begin(), buf.begin() + static_cast<long>(drop));
                    }
                    break;
                }
                stats_->bad_headers++;
                stats_->resync_bytes += next;
                buf.erase(buf.begin(), buf.begin() + static_cast<long>(next));
                if (buf.size() < kBlockHeaderBytes) {
                    break;
                }
            }

            BlockHeader header;
            if (!decode_block_header(buf.data(), buf.size(), &header)) {
                stats_->invalid_payload_lengths++;
                buf.erase(buf.begin());
                continue;
            }

            const size_t logical_len =
                static_cast<size_t>(header.header_bytes) + header.payload_bytes;
            if (buf.size() < logical_len) {
                break;
            }

            if (buf.size() > logical_len &&
                (buf.size() < logical_len + 4 ||
                 le32(buf.data() + logical_len) != kPrlbMagic)) {
                stats_->payload_extra_bytes += buf.size() - logical_len;
            }

            submit_block(header, buf.data(), logical_len);
            buf.erase(buf.begin(), buf.begin() + static_cast<long>(logical_len));
            while (!buf.empty() && buf.front() == 0) {
                if (buf.size() >= 4 && le32(buf.data()) == kPrlbMagic) {
                    break;
                }
                buf.erase(buf.begin());
            }
        }
    }

    void submit_block(const BlockHeader &header, const uint8_t *data, size_t len) {
        if (stats_->have_last_sequence &&
            header.sequence > stats_->last_sequence + 2048) {
            stats_->stale_future_sequences++;
            return;
        }
        stats_->sequence_started = true;

        if (stats_->have_last_sequence &&
            header.sequence != stats_->last_sequence + 1) {
            stats_->sequence_errors++;
        }
        stats_->last_sequence = header.sequence;
        stats_->have_last_sequence = true;

        if (!stats_->sequences.insert(header.sequence).second) {
            stats_->duplicate_sequences++;
            return;
        }

        stats_->blocks++;
        stats_->payload_bytes += header.payload_bytes;
        if (capture_blocks_) {
            stats_->blocks_by_sequence.emplace(
                header.sequence, std::vector<uint8_t>(data, data + len));
        }
    }

    void finalize_sequence_stats() {
        uint64_t expected = 0;
        bool started = false;
        for (uint64_t sequence : stats_->sequences) {
            if (!started) {
                started = true;
                expected = 0;
            }
            if (sequence != expected) {
                stats_->sorted_sequence_errors++;
                if (sequence > expected) {
                    stats_->missing_sequences += sequence - expected;
                }
                expected = sequence;
            }
            expected++;
        }
    }

    StreamStats *stats_;
    bool capture_blocks_;
    std::vector<uint8_t> carry_[2];
};

struct CompletedItem {
    uint8_t endpoint = 0;
    uint64_t order = 0;
    std::vector<uint8_t> data;
};

struct AsyncSlot {
    libusb_transfer *transfer = nullptr;
    std::vector<uint8_t> buffer;
    uint8_t endpoint = 0;
    uint64_t order = 0;
    class AsyncPrleReader *owner = nullptr;
};

class AsyncPrleReader {
  public:
    AsyncPrleReader(libusb_context *ctx, libusb_device_handle *handle,
                    const Options &opt,
                    StreamStats *stats)
        : ctx_(ctx),
          handle_(handle),
          opt_(opt),
          stats_(stats),
          reassembler_(stats, !opt.output_path.empty()) {}

    ~AsyncPrleReader() {
        close();
    }

    bool start() {
        const uint8_t eps[2] = {kEpLaIn0, kEpLaIn1};
        slots_.reserve(static_cast<size_t>(opt_.async_depth) * 2);
        for (uint8_t ep : eps) {
            for (int i = 0; i < opt_.async_depth; ++i) {
                slots_.push_back(new AsyncSlot());
                AsyncSlot *slot = slots_.back();
                slot->buffer.resize(static_cast<size_t>(opt_.chunk_size));
                slot->endpoint = ep;
                slot->owner = this;
                slot->transfer = libusb_alloc_transfer(0);
                if (slot->transfer == nullptr) {
                    std::fprintf(stderr, "libusb_alloc_transfer failed\n");
                    return false;
                }
                fill_and_submit(slot);
            }
        }
        return !error_;
    }

    void pump_for(std::chrono::milliseconds duration, bool parse = true) {
        const auto deadline = std::chrono::steady_clock::now() + duration;
        while (std::chrono::steady_clock::now() < deadline && !error_) {
            timeval tv;
            tv.tv_sec = 0;
            tv.tv_usec = 1000;
            const int ret = libusb_handle_events_timeout_completed(ctx_, &tv, nullptr);
            if (ret < 0 && ret != LIBUSB_ERROR_INTERRUPTED) {
                error_ = true;
                stats_->async_errors++;
                break;
            }
            if (parse) {
                drain_completed();
            }
        }
        if (parse) {
            drain_completed();
        }
    }

    void stop_submitting() {
        stop_requested_.store(true, std::memory_order_relaxed);
    }

    void close() {
        if (closed_) {
            return;
        }
        stop_submitting();
        for (AsyncSlot *slot : slots_) {
            if (slot->transfer != nullptr) {
                libusb_cancel_transfer(slot->transfer);
            }
        }
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(1000);
        while (std::chrono::steady_clock::now() < deadline) {
            bool any = false;
            for (AsyncSlot *slot : slots_) {
                if (slot->transfer != nullptr) {
                    any = true;
                    break;
                }
            }
            if (!any) {
                break;
            }
            timeval tv;
            tv.tv_sec = 0;
            tv.tv_usec = 10000;
            (void)libusb_handle_events_timeout_completed(ctx_, &tv, nullptr);
            drain_completed();
        }
        for (AsyncSlot *slot : slots_) {
            if (slot->transfer != nullptr) {
                libusb_free_transfer(slot->transfer);
                slot->transfer = nullptr;
            }
            delete slot;
        }
        slots_.clear();
        drain_completed();
        reassembler_.flush();
        closed_ = true;
    }

    bool write_output() const {
        if (opt_.output_path.empty()) {
            return true;
        }
        std::ofstream out(opt_.output_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::fprintf(stderr, "open output failed: %s\n", opt_.output_path.c_str());
            return false;
        }
        for (const auto &entry : stats_->blocks_by_sequence) {
            out.write(reinterpret_cast<const char *>(entry.second.data()),
                      static_cast<std::streamsize>(entry.second.size()));
            if (!out) {
                std::fprintf(stderr, "write output failed\n");
                return false;
            }
        }
        return true;
    }

    bool ok() const {
        return !error_;
    }

  private:
    static void LIBUSB_CALL on_complete(libusb_transfer *transfer) {
        AsyncSlot *slot = static_cast<AsyncSlot *>(transfer->user_data);
        slot->owner->complete(slot, transfer);
    }

    void fill_and_submit(AsyncSlot *slot) {
        const int ep_index = slot->endpoint == kEpLaIn1 ? 1 : 0;
        slot->order = next_submit_order_[ep_index]++;
        libusb_fill_bulk_transfer(slot->transfer, handle_, slot->endpoint,
                                  slot->buffer.data(), opt_.chunk_size,
                                  &AsyncPrleReader::on_complete, slot,
                                  opt_.timeout_ms);
        const int ret = libusb_submit_transfer(slot->transfer);
        if (ret != 0) {
            std::fprintf(stderr, "submit ep 0x%02x failed: %s\n",
                         slot->endpoint, libusb_error_name(ret));
            stats_->async_errors++;
            error_ = true;
        }
    }

    void complete(AsyncSlot *slot, libusb_transfer *transfer) {
        const int ep_index = slot->endpoint == kEpLaIn1 ? 1 : 0;
        switch (transfer->status) {
        case LIBUSB_TRANSFER_COMPLETED:
            stats_->async_completed++;
            completed_by_ep_[ep_index][slot->order] = CompletedItem{
                slot->endpoint,
                slot->order,
                std::vector<uint8_t>(slot->buffer.begin(),
                                     slot->buffer.begin() + transfer->actual_length),
            };
            stats_->async_ordered_high_watermark = std::max<uint64_t>(
                stats_->async_ordered_high_watermark,
                completed_by_ep_[ep_index].size());
            if (!stop_requested_.load(std::memory_order_relaxed)) {
                fill_and_submit(slot);
            }
            return;
        case LIBUSB_TRANSFER_TIMED_OUT:
            stats_->async_timeouts++;
            completed_by_ep_[ep_index][slot->order] =
                CompletedItem{slot->endpoint, slot->order, {}};
            if (!stop_requested_.load(std::memory_order_relaxed)) {
                fill_and_submit(slot);
            }
            return;
        case LIBUSB_TRANSFER_CANCELLED:
        case LIBUSB_TRANSFER_NO_DEVICE:
            stats_->async_cancelled++;
            transfer->user_data = nullptr;
            slot->transfer = nullptr;
            libusb_free_transfer(transfer);
            return;
        default:
            stats_->async_errors++;
            error_ = true;
            return;
        }
    }

    void drain_completed() {
        for (int ep_index = 0; ep_index < 2; ++ep_index) {
            auto &ordered = completed_by_ep_[ep_index];
            uint64_t &next = next_deliver_order_[ep_index];
            while (true) {
                auto it = ordered.find(next);
                if (it == ordered.end()) {
                    break;
                }
                CompletedItem item = std::move(it->second);
                ordered.erase(it);
                next++;
                if (!item.data.empty()) {
                    reassembler_.append(item.endpoint, item.data.data(),
                                        item.data.size());
                }
            }
        }
    }

    libusb_context *ctx_;
    libusb_device_handle *handle_;
    const Options &opt_;
    StreamStats *stats_;
    PrleReassembler reassembler_;
    std::vector<AsyncSlot *> slots_;
    std::map<uint64_t, CompletedItem> completed_by_ep_[2];
    uint64_t next_submit_order_[2] = {0, 0};
    uint64_t next_deliver_order_[2] = {0, 0};
    std::atomic<bool> stop_requested_{false};
    bool error_ = false;
    bool closed_ = false;
};

void usage(const char *argv0) {
    std::fprintf(stderr,
                 "usage: %s [options]\n"
                 "  --sample-rate N       default 40000000\n"
                 "  --seconds S           capture target seconds, default 1\n"
                 "  --enabled-mask HEX    physical channel mask, default 0x7f\n"
                 "  --raw-mask HEX        physical force-raw mask, default 0\n"
                 "  --chunk N             libusb transfer size, default 512\n"
                 "  --async-depth N       transfers per endpoint, default 8\n"
                 "  --timeout-ms N        bulk timeout, default 100\n"
                 "  --drain-ms N          post-stop drain window, default 3000\n"
                 "  --output PATH         write sorted PRLE blocks\n"
                 "  --reset-first         issue LA reset before start\n"
                 "  --quiet\n",
                 argv0);
}

bool parse_args(int argc, char **argv, Options *opt) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto need_value = [&](const char *name) -> const char * {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s needs a value\n", name);
                return nullptr;
            }
            return argv[++i];
        };
        if (arg == "--sample-rate") {
            const char *v = need_value("--sample-rate");
            if (!v) return false;
            opt->sample_rate = std::atoi(v);
        } else if (arg == "--seconds") {
            const char *v = need_value("--seconds");
            if (!v) return false;
            opt->seconds = std::atof(v);
        } else if (arg == "--chunk") {
            const char *v = need_value("--chunk");
            if (!v) return false;
            opt->chunk_size = std::atoi(v);
        } else if (arg == "--async-depth") {
            const char *v = need_value("--async-depth");
            if (!v) return false;
            opt->async_depth = std::atoi(v);
        } else if (arg == "--timeout-ms") {
            const char *v = need_value("--timeout-ms");
            if (!v) return false;
            opt->timeout_ms = std::atoi(v);
        } else if (arg == "--drain-ms") {
            const char *v = need_value("--drain-ms");
            if (!v) return false;
            opt->drain_ms = std::atoi(v);
        } else if (arg == "--enabled-mask") {
            const char *v = need_value("--enabled-mask");
            if (!v) return false;
            opt->enabled_mask = static_cast<uint32_t>(std::strtoul(v, nullptr, 0));
        } else if (arg == "--raw-mask") {
            const char *v = need_value("--raw-mask");
            if (!v) return false;
            opt->raw_mask = static_cast<uint32_t>(std::strtoul(v, nullptr, 0));
        } else if (arg == "--output") {
            const char *v = need_value("--output");
            if (!v) return false;
            opt->output_path = v;
        } else if (arg == "--reset-first") {
            opt->reset_first = true;
        } else if (arg == "--quiet") {
            opt->quiet = true;
        } else if (arg == "--help" || arg == "-h") {
            usage(argv[0]);
            std::exit(0);
        } else {
            std::fprintf(stderr, "unknown arg: %s\n", arg.c_str());
            return false;
        }
    }
    return opt->sample_rate > 0 && opt->seconds > 0.0 &&
           opt->chunk_size > 0 && opt->async_depth > 0 &&
           opt->timeout_ms > 0 && opt->drain_ms >= 0;
}

int ctrl_out(libusb_device_handle *h, uint8_t req, uint16_t value, uint16_t index) {
    return libusb_control_transfer(h, 0x40, req, value, index, nullptr, 0, 10000);
}

int prle_config(libusb_device_handle *h, uint32_t selector, uint32_t value) {
    if (value > kMaxVendorConfigValue) {
        std::fprintf(stderr,
                     "config selector %u value %u exceeds 28-bit vendor encoding\n",
                     selector, value);
        return LIBUSB_ERROR_INVALID_PARAM;
    }
    uint16_t w_value = static_cast<uint16_t>(((selector & 0x0f) << 12) |
                                             ((value >> 16) & 0x0fff));
    uint16_t w_index = static_cast<uint16_t>(value & 0xffff);
    return ctrl_out(h, kReqPrleConfig, w_value, w_index);
}

bool check_libusb(int ret, const char *what) {
    if (ret >= 0) {
        return true;
    }
    std::fprintf(stderr, "%s failed: %s\n", what, libusb_error_name(ret));
    return false;
}

}  // namespace

int main(int argc, char **argv) {
    Options opt;
    if (!parse_args(argc, argv, &opt)) {
        usage(argv[0]);
        return 2;
    }

    const uint64_t target64 =
        static_cast<uint64_t>(opt.seconds * static_cast<double>(opt.sample_rate)) *
        2ULL;
    if (target64 > kMaxVendorConfigValue) {
        std::fprintf(stderr,
                     "target bytes %llu exceeds current 28-bit vendor encoding; "
                     "reduce --seconds\n",
                     static_cast<unsigned long long>(target64));
        return 2;
    }
    const uint32_t target_bytes = static_cast<uint32_t>(target64) & ~127U;

    libusb_context *ctx = nullptr;
    int ret = libusb_init(&ctx);
    if (ret != 0) {
        std::fprintf(stderr, "libusb_init: %s\n", libusb_error_name(ret));
        return 1;
    }

    libusb_device_handle *handle = libusb_open_device_with_vid_pid(ctx, kVid, kPid);
    if (!handle) {
        std::fprintf(stderr, "device %04x:%04x not found\n", kVid, kPid);
        libusb_exit(ctx);
        return 1;
    }
    libusb_set_auto_detach_kernel_driver(handle, 1);
    ret = libusb_claim_interface(handle, kInterfaceLa);
    if (ret != 0 && ret != LIBUSB_ERROR_BUSY) {
        std::fprintf(stderr, "claim interface: %s\n", libusb_error_name(ret));
        libusb_close(handle);
        libusb_exit(ctx);
        return 1;
    }

    (void)ctrl_out(handle, kReqPrleStreamStop, 0, 0);
    (void)ctrl_out(handle, kReqPrleStop, 0, 0);
    if (opt.reset_first) {
        (void)ctrl_out(handle, kReqLaReset, 0, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    bool ok = true;
    ok = ok && check_libusb(prle_config(handle, 10, opt.enabled_mask), "enabled-mask");
    ok = ok && check_libusb(prle_config(handle, 11, opt.raw_mask), "raw-mask");
    ok = ok && check_libusb(prle_config(handle, 2, static_cast<uint32_t>(opt.psram_bytes)), "psram-bytes");
    ok = ok && check_libusb(prle_config(handle, 3, target_bytes), "target-bytes");
    ok = ok && check_libusb(prle_config(handle, 4, 2), "direct-internal-block mode");
    ok = ok && check_libusb(prle_config(handle, 5, static_cast<uint32_t>(opt.payload_bytes)), "payload-bytes");
    ok = ok && check_libusb(prle_config(handle, 6, 0), "cache-counters");
    ok = ok && check_libusb(prle_config(handle, 7, 0), "force-rle");
    ok = ok && check_libusb(prle_config(handle, 8, 0), "force-group-raw");
    if (!ok) {
        libusb_release_interface(handle, kInterfaceLa);
        libusb_close(handle);
        libusb_exit(ctx);
        return 1;
    }

    ret = ctrl_out(handle, kReqPrleStart,
                   static_cast<uint16_t>((opt.sample_rate >> 16) & 0xffff),
                   static_cast<uint16_t>(opt.sample_rate & 0xffff));
    if (!check_libusb(ret, "PRLE start")) {
        libusb_release_interface(handle, kInterfaceLa);
        libusb_close(handle);
        libusb_exit(ctx);
        return 1;
    }
    ret = ctrl_out(handle, kReqPrleStreamStart, 2, 0);
    if (!check_libusb(ret, "PRLE stream start")) {
        (void)ctrl_out(handle, kReqPrleStop, 0, 0);
        libusb_release_interface(handle, kInterfaceLa);
        libusb_close(handle);
        libusb_exit(ctx);
        return 1;
    }

    StreamStats stats;
    AsyncPrleReader reader(ctx, handle, opt, &stats);
    if (!reader.start()) {
        (void)ctrl_out(handle, kReqPrleStreamStop, 0, 0);
        (void)ctrl_out(handle, kReqPrleStop, 0, 0);
        libusb_release_interface(handle, kInterfaceLa);
        libusb_close(handle);
        libusb_exit(ctx);
        return 1;
    }

    const auto start = std::chrono::steady_clock::now();
    reader.pump_for(std::chrono::milliseconds(
        static_cast<int>(opt.seconds * 1000.0) + 250));
    (void)ctrl_out(handle, kReqPrleStop, 0, 0);
    reader.pump_for(std::chrono::milliseconds(opt.drain_ms));
    (void)ctrl_out(handle, kReqPrleStreamStop, 0, 0);
    reader.stop_submitting();
    reader.pump_for(std::chrono::milliseconds(200));
    reader.close();
    const auto end = std::chrono::steady_clock::now();

    const bool output_ok = reader.write_output();
    const double elapsed =
        std::chrono::duration<double>(end - start).count();
    const double mbps = elapsed > 0.0 ?
        static_cast<double>(stats.chunk_bytes) / elapsed / 1000000.0 : 0.0;

    std::printf("hb-prle-cpp: sample_rate=%d seconds=%.3f target=%u "
                "enabled=0x%04x raw=0x%04x chunk=%d async_depth=%d "
                "blocks=%llu payload=%llu chunks=%llu bytes=%llu "
                "rate=%.3fMB/s ep85=%llu ep86=%llu "
                "seqs=%zu missing=%llu sorted_errors=%llu sequence_errors=%llu "
                "duplicates=%llu stale_initial=%llu stale_future=%llu "
                "bad_headers=%llu invalid_payload=%llu short=%llu extra=%llu "
                "resync_bytes=%llu async_completed=%llu timeouts=%llu "
                "async_errors=%llu async_cancelled=%llu order_hwm=%llu "
                "output=%s\n",
                opt.sample_rate, opt.seconds, target_bytes,
                opt.enabled_mask & 0xffff, opt.raw_mask & 0xffff,
                opt.chunk_size, opt.async_depth,
                static_cast<unsigned long long>(stats.blocks),
                static_cast<unsigned long long>(stats.payload_bytes),
                static_cast<unsigned long long>(stats.chunk_reads),
                static_cast<unsigned long long>(stats.chunk_bytes),
                mbps,
                static_cast<unsigned long long>(stats.by_ep[0]),
                static_cast<unsigned long long>(stats.by_ep[1]),
                stats.sequences.size(),
                static_cast<unsigned long long>(stats.missing_sequences),
                static_cast<unsigned long long>(stats.sorted_sequence_errors),
                static_cast<unsigned long long>(stats.sequence_errors),
                static_cast<unsigned long long>(stats.duplicate_sequences),
                static_cast<unsigned long long>(stats.stale_initial_sequences),
                static_cast<unsigned long long>(stats.stale_future_sequences),
                static_cast<unsigned long long>(stats.bad_headers),
                static_cast<unsigned long long>(stats.invalid_payload_lengths),
                static_cast<unsigned long long>(stats.payload_short_blocks),
                static_cast<unsigned long long>(stats.payload_extra_bytes),
                static_cast<unsigned long long>(stats.resync_bytes),
                static_cast<unsigned long long>(stats.async_completed),
                static_cast<unsigned long long>(stats.async_timeouts),
                static_cast<unsigned long long>(stats.async_errors),
                static_cast<unsigned long long>(stats.async_cancelled),
                static_cast<unsigned long long>(stats.async_ordered_high_watermark),
                opt.output_path.empty() ? "-" : opt.output_path.c_str());

    libusb_release_interface(handle, kInterfaceLa);
    libusb_close(handle);
    libusb_exit(ctx);

    const bool clean = output_ok && reader.ok() &&
                       stats.missing_sequences == 0 &&
                       stats.sorted_sequence_errors == 0 &&
                       stats.bad_headers == 0 &&
                       stats.invalid_payload_lengths == 0 &&
                       stats.payload_short_blocks == 0;
    return clean ? 0 : 3;
}
