#include <libusb.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
constexpr uint8_t kReqPrleConfig = 0x5D;
constexpr uint8_t kReqPrleStart = 0x5E;
constexpr uint8_t kReqPrleStop = 0x5F;
constexpr uint8_t kReqPrleStreamStart = 0x66;
constexpr uint8_t kReqPrleStreamStop = 0x67;
constexpr uint32_t kPrlbMagic = 0x424C5250;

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
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) {
        v = (v << 8) | p[i];
    }
    return v;
}

struct Options {
    int sample_rate = 40000000;
    double seconds = 1.0;
    int active_channels = 7;
    uint32_t enabled_mask = 0x7f;
    uint32_t raw_mask = 0;
    int chunk_size = 512;
    int timeout_ms = 100;
    int drain_ms = 1200;
    int psram_bytes = 30 * 1024 * 1024;
    int payload_bytes = 161280;
};

struct SharedStats {
    std::mutex mutex;
    std::set<uint64_t> sequences;
    uint64_t bytes = 0;
    uint64_t chunks = 0;
    uint64_t blocks = 0;
    uint64_t bad_headers = 0;
    uint64_t resync_bytes = 0;
    uint64_t by_ep[2] = {0, 0};
};

struct Reader {
    libusb_device_handle *handle = nullptr;
    uint8_t ep = 0;
    int ep_index = 0;
    int chunk_size = 512;
    int timeout_ms = 100;
    std::atomic<bool> *stop = nullptr;
    SharedStats *stats = nullptr;
    std::vector<uint8_t> reasm;

    void parse_buffer() {
        constexpr size_t kHeader = 64;
        while (reasm.size() >= kHeader) {
            if (le32(reasm.data()) != kPrlbMagic) {
                size_t next = std::string::npos;
                for (size_t i = 1; i + 4 <= reasm.size(); ++i) {
                    if (le32(reasm.data() + i) == kPrlbMagic) {
                        next = i;
                        break;
                    }
                }
                if (next == std::string::npos) {
                    size_t drop = reasm.size() > 3 ? reasm.size() - 3 : 0;
                    if (drop) {
                        std::lock_guard<std::mutex> lock(stats->mutex);
                        stats->bad_headers++;
                        stats->resync_bytes += drop;
                        reasm.erase(reasm.begin(), reasm.begin() + static_cast<long>(drop));
                    }
                    break;
                }
                {
                    std::lock_guard<std::mutex> lock(stats->mutex);
                    stats->bad_headers++;
                    stats->resync_bytes += next;
                }
                reasm.erase(reasm.begin(), reasm.begin() + static_cast<long>(next));
                if (reasm.size() < kHeader) {
                    break;
                }
            }

            uint16_t header_bytes = le16(reasm.data() + 6);
            uint32_t block_bytes = le32(reasm.data() + 28);
            uint32_t payload_bytes = le32(reasm.data() + 32);
            uint64_t sequence = le64(reasm.data() + 16);
            if (header_bytes < kHeader || block_bytes < header_bytes ||
                payload_bytes > block_bytes - header_bytes) {
                reasm.erase(reasm.begin());
                std::lock_guard<std::mutex> lock(stats->mutex);
                stats->bad_headers++;
                continue;
            }
            size_t logical = static_cast<size_t>(header_bytes) + payload_bytes;
            if (reasm.size() < logical) {
                break;
            }
            {
                std::lock_guard<std::mutex> lock(stats->mutex);
                stats->blocks++;
                stats->sequences.insert(sequence);
            }
            reasm.erase(reasm.begin(), reasm.begin() + static_cast<long>(logical));
            while (!reasm.empty() && reasm.front() == 0) {
                if (reasm.size() >= 4 && le32(reasm.data()) == kPrlbMagic) {
                    break;
                }
                reasm.erase(reasm.begin());
            }
        }
    }

    void operator()() {
        std::vector<uint8_t> buf(static_cast<size_t>(chunk_size));
        while (!stop->load(std::memory_order_relaxed)) {
            int transferred = 0;
            int ret = libusb_bulk_transfer(handle, ep, buf.data(), chunk_size,
                                           &transferred, timeout_ms);
            if (ret == LIBUSB_ERROR_TIMEOUT) {
                continue;
            }
            if (ret != 0) {
                if (!stop->load(std::memory_order_relaxed)) {
                    std::fprintf(stderr, "bulk ep 0x%02x error: %s\n", ep,
                                 libusb_error_name(ret));
                }
                break;
            }
            if (transferred > 0) {
                {
                    std::lock_guard<std::mutex> lock(stats->mutex);
                    stats->chunks++;
                    stats->bytes += static_cast<uint64_t>(transferred);
                    stats->by_ep[ep_index] += static_cast<uint64_t>(transferred);
                }
                reasm.insert(reasm.end(), buf.begin(), buf.begin() + transferred);
                parse_buffer();
            }
        }
        parse_buffer();
    }
};

void usage(const char *argv0) {
    std::fprintf(stderr,
                 "usage: %s [--sample-rate N] [--seconds S] [--chunk N] "
                 "[--enabled-mask HEX] [--raw-mask HEX]\n",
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
        } else if (arg == "--enabled-mask") {
            const char *v = need_value("--enabled-mask");
            if (!v) return false;
            opt->enabled_mask = static_cast<uint32_t>(std::strtoul(v, nullptr, 0));
        } else if (arg == "--raw-mask") {
            const char *v = need_value("--raw-mask");
            if (!v) return false;
            opt->raw_mask = static_cast<uint32_t>(std::strtoul(v, nullptr, 0));
        } else if (arg == "--help" || arg == "-h") {
            usage(argv[0]);
            std::exit(0);
        } else {
            std::fprintf(stderr, "unknown arg: %s\n", arg.c_str());
            return false;
        }
    }
    return opt->sample_rate > 0 && opt->seconds > 0.0 && opt->chunk_size > 0;
}

int ctrl_out(libusb_device_handle *h, uint8_t req, uint16_t value, uint16_t index) {
    return libusb_control_transfer(h, 0x40, req, value, index, nullptr, 0, 5000);
}

int prle_config(libusb_device_handle *h, uint32_t selector, uint32_t value) {
    uint16_t w_value = static_cast<uint16_t>(((selector & 0x0f) << 12) |
                                             ((value >> 16) & 0x0fff));
    uint16_t w_index = static_cast<uint16_t>(value & 0xffff);
    return ctrl_out(h, kReqPrleConfig, w_value, w_index);
}

}  // namespace

int main(int argc, char **argv) {
    Options opt;
    if (!parse_args(argc, argv, &opt)) {
        usage(argv[0]);
        return 2;
    }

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

    uint32_t target_bytes = static_cast<uint32_t>(
        static_cast<uint64_t>(opt.seconds * opt.sample_rate) * 2ULL);
    target_bytes &= ~127U;

    prle_config(handle, 10, opt.enabled_mask);
    prle_config(handle, 11, opt.raw_mask);
    prle_config(handle, 2, static_cast<uint32_t>(opt.psram_bytes));
    prle_config(handle, 3, target_bytes);
    prle_config(handle, 4, 2);  // direct-internal-block
    prle_config(handle, 5, static_cast<uint32_t>(opt.payload_bytes));
    prle_config(handle, 6, 0);
    prle_config(handle, 7, 0);
    prle_config(handle, 8, 0);

    ret = ctrl_out(handle, kReqPrleStart,
                   static_cast<uint16_t>((opt.sample_rate >> 16) & 0xffff),
                   static_cast<uint16_t>(opt.sample_rate & 0xffff));
    if (ret < 0) {
        std::fprintf(stderr, "PRLE start failed: %s\n", libusb_error_name(ret));
        libusb_release_interface(handle, kInterfaceLa);
        libusb_close(handle);
        libusb_exit(ctx);
        return 1;
    }
    ret = ctrl_out(handle, kReqPrleStreamStart, 2, 0);
    if (ret < 0) {
        std::fprintf(stderr, "stream start failed: %s\n", libusb_error_name(ret));
        (void)ctrl_out(handle, kReqPrleStop, 0, 0);
        libusb_release_interface(handle, kInterfaceLa);
        libusb_close(handle);
        libusb_exit(ctx);
        return 1;
    }

    SharedStats stats;
    std::atomic<bool> stop{false};
    Reader r0{handle, kEpLaIn0, 0, opt.chunk_size, opt.timeout_ms, &stop, &stats};
    Reader r1{handle, kEpLaIn1, 1, opt.chunk_size, opt.timeout_ms, &stop, &stats};
    std::thread t0(std::ref(r0));
    std::thread t1(std::ref(r1));

    std::this_thread::sleep_for(std::chrono::milliseconds(
        static_cast<int>(opt.seconds * 1000.0) + 250));
    (void)ctrl_out(handle, kReqPrleStop, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(opt.drain_ms));
    (void)ctrl_out(handle, kReqPrleStreamStop, 0, 0);
    stop.store(true, std::memory_order_relaxed);
    t0.join();
    t1.join();

    uint64_t missing = 0;
    uint64_t sorted_errors = 0;
    uint64_t expected = 0;
    uint64_t last = 0;
    bool have_last = false;
    {
        std::lock_guard<std::mutex> lock(stats.mutex);
        for (uint64_t seq : stats.sequences) {
            if (seq != expected) {
                sorted_errors++;
                if (seq > expected) {
                    missing += seq - expected;
                }
                expected = seq;
            }
            expected++;
            last = seq;
            have_last = true;
        }
        std::printf("hb-prle-cpp: sample_rate=%d seconds=%.3f target=%u chunk=%d "
                    "blocks=%llu seqs=%zu missing=%llu sorted_errors=%llu "
                    "bad_headers=%llu resync_bytes=%llu chunks=%llu bytes=%llu "
                    "ep85=%llu ep86=%llu last=%llu\n",
                    opt.sample_rate, opt.seconds, target_bytes, opt.chunk_size,
                    static_cast<unsigned long long>(stats.blocks),
                    stats.sequences.size(),
                    static_cast<unsigned long long>(missing),
                    static_cast<unsigned long long>(sorted_errors),
                    static_cast<unsigned long long>(stats.bad_headers),
                    static_cast<unsigned long long>(stats.resync_bytes),
                    static_cast<unsigned long long>(stats.chunks),
                    static_cast<unsigned long long>(stats.bytes),
                    static_cast<unsigned long long>(stats.by_ep[0]),
                    static_cast<unsigned long long>(stats.by_ep[1]),
                    static_cast<unsigned long long>(have_last ? last : 0));
    }

    libusb_release_interface(handle, kInterfaceLa);
    libusb_close(handle);
    libusb_exit(ctx);
    return (missing == 0 && sorted_errors == 0 && stats.bad_headers == 0) ? 0 : 3;
}
