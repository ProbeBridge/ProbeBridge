#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <glib.h>

#include "libsigrok.h"

#define DEFAULT_RES_DIR "/Users/franklong/esp/HBView/DSView/res"
#define DEFAULT_USER_DIR "/Users/franklong/ProbeBridge/skill/hb-dslogic-capture"

SR_API const struct sr_output_module *sr_output_find(char *id);
SR_API const struct sr_output *sr_output_new(const struct sr_output_module *omod,
                                             GHashTable *options,
                                             const struct sr_dev_inst *sdi);
SR_API int sr_output_send(const struct sr_output *o,
                          const struct sr_datafeed_packet *packet,
                          GString **out);
SR_API int sr_output_free(const struct sr_output *o);

typedef struct {
    const struct sr_output *srout;
    FILE *raw;
    uint64_t logic_packets;
    uint64_t logic_bytes;
    uint64_t end_packets;
    uint64_t overflow_packets;
    uint64_t trigger_packets;
    bool printed_logic_format;
    volatile sig_atomic_t stop_requested;
    volatile sig_atomic_t collect_done;
    int collect_error;
} capture_state_t;

static capture_state_t g_capture;

static void usage(const char *argv0)
{
    printf("Usage:\n");
    printf("  %s --scan [--res-dir DIR]\n", argv0);
    printf("  %s --samplerate RATE --samples N --channels LIST --raw-out FILE\n", argv0);
    printf("\n");
    printf("Options:\n");
    printf("  --scan                 List devices detected by HBView libsigrok4DSL\n");
    printf("  --res-dir DIR          Firmware/FPGA resource directory\n");
    printf("  --samplerate RATE      e.g. 100MHz, 500MHz, 1GHz, 100000000\n");
    printf("  --samples N            Capture sample count per enabled channel\n");
    printf("  --channels LIST        e.g. 0-15 or 0,1,2,3\n");
    printf("  --out FILE.sr          Deprecated; use skill/capture_dslogic_u2pro16.py for .sr/.dsl\n");
    printf("  --raw-out FILE         Also write raw logic payload bytes\n");
    printf("  --device-index N       Override device index; otherwise first DSLogic device is used\n");
    printf("  --threshold V          Optional threshold voltage, e.g. 1.8\n");
    printf("  --wait-upload 0|1      Optional wait-upload config\n");
    printf("  --trigger SPEC         Optional trigger, e.g. CH8=f or 8=falling\n");
    printf("  --trigger-pos PCT      Optional trigger position percent, default 10\n");
    printf("  --verbose              Print event/datafeed progress\n");
}

static uint64_t parse_scaled_u64(const char *text)
{
    char *end = NULL;
    errno = 0;
    double v = strtod(text, &end);
    if (errno != 0 || end == text || v < 0.0) {
        return 0;
    }

    while (*end == ' ' || *end == '\t') {
        end++;
    }

    double mul = 1.0;
    if (g_ascii_strcasecmp(end, "Hz") == 0 || *end == '\0') {
        mul = 1.0;
    } else if (g_ascii_strcasecmp(end, "kHz") == 0 || g_ascii_strcasecmp(end, "K") == 0) {
        mul = 1000.0;
    } else if (g_ascii_strcasecmp(end, "MHz") == 0 || g_ascii_strcasecmp(end, "M") == 0) {
        mul = 1000000.0;
    } else if (g_ascii_strcasecmp(end, "GHz") == 0 || g_ascii_strcasecmp(end, "G") == 0) {
        mul = 1000000000.0;
    } else {
        return 0;
    }

    return (uint64_t)(v * mul + 0.5);
}

static bool parse_channels(const char *text, bool enabled[64], int *max_index)
{
    char *copy = g_strdup(text);
    char *save = NULL;
    bool ok = true;

    memset(enabled, 0, 64 * sizeof(enabled[0]));
    *max_index = -1;

    for (char *tok = strtok_r(copy, ",", &save); tok != NULL; tok = strtok_r(NULL, ",", &save)) {
        int a = -1;
        int b = -1;
        if (sscanf(tok, "%d-%d", &a, &b) == 2) {
            if (a < 0 || b < a || b >= 64) {
                ok = false;
                break;
            }
            for (int i = a; i <= b; i++) {
                enabled[i] = true;
                if (i > *max_index) {
                    *max_index = i;
                }
            }
        } else if (sscanf(tok, "%d", &a) == 1) {
            if (a < 0 || a >= 64) {
                ok = false;
                break;
            }
            enabled[a] = true;
            if (a > *max_index) {
                *max_index = a;
            }
        } else {
            ok = false;
            break;
        }
    }

    g_free(copy);
    return ok && *max_index >= 0;
}

static bool parse_trigger_spec(const char *text, int *channel, char *trigger0, char *trigger1)
{
    char *copy = g_strdup(text);
    char *sep = strchr(copy, '=');
    if (sep == NULL) {
        sep = strchr(copy, ':');
    }
    if (sep == NULL) {
        g_free(copy);
        return false;
    }

    *sep = '\0';
    char *ch_text = g_strstrip(copy);
    char *edge_text = g_strstrip(sep + 1);
    if (g_ascii_strncasecmp(ch_text, "CH", 2) == 0) {
        ch_text += 2;
    }

    char *end = NULL;
    long ch = strtol(ch_text, &end, 0);
    if (end == ch_text || *end != '\0' || ch < 0 || ch >= 64) {
        g_free(copy);
        return false;
    }

    char edge = 'X';
    if (g_ascii_strcasecmp(edge_text, "f") == 0 ||
        g_ascii_strcasecmp(edge_text, "fall") == 0 ||
        g_ascii_strcasecmp(edge_text, "falling") == 0) {
        edge = 'F';
    } else if (g_ascii_strcasecmp(edge_text, "r") == 0 ||
               g_ascii_strcasecmp(edge_text, "rise") == 0 ||
               g_ascii_strcasecmp(edge_text, "rising") == 0) {
        edge = 'R';
    } else if (strcmp(edge_text, "1") == 0 ||
               g_ascii_strcasecmp(edge_text, "high") == 0) {
        edge = '1';
    } else if (strcmp(edge_text, "0") == 0 ||
               g_ascii_strcasecmp(edge_text, "low") == 0) {
        edge = '0';
    } else if (g_ascii_strcasecmp(edge_text, "c") == 0 ||
               g_ascii_strcasecmp(edge_text, "change") == 0) {
        edge = 'C';
    } else {
        g_free(copy);
        return false;
    }

    *channel = (int)ch;
    *trigger0 = edge;
    *trigger1 = 'X';
    g_free(copy);
    return true;
}

static void on_signal(int signo)
{
    (void)signo;
    g_capture.stop_requested = 1;
}

static void event_cb(int event)
{
    switch (event) {
    case DS_EV_COLLECT_TASK_END:
    case DS_EV_COLLECT_TASK_END_BY_DETACHED:
        g_capture.collect_done = 1;
        break;
    case DS_EV_COLLECT_TASK_END_BY_ERROR:
        g_capture.collect_error = 1;
        g_capture.collect_done = 1;
        break;
    default:
        break;
    }
}

static void datafeed_cb(const struct sr_dev_inst *sdi, const struct sr_datafeed_packet *packet)
{
    (void)sdi;
    if (packet == NULL) {
        return;
    }

    if (g_capture.srout != NULL) {
        GString *out = NULL;
        int ret = sr_output_send(g_capture.srout, packet, &out);
        if (ret != SR_OK) {
            fprintf(stderr, "srzip output error: %s\n", sr_error_name(ret));
            g_capture.collect_error = 1;
            g_capture.stop_requested = 1;
        }
        if (out != NULL) {
            g_string_free(out, TRUE);
        }
    }

    switch (packet->type) {
    case SR_DF_LOGIC: {
        const struct sr_datafeed_logic *logic = (const struct sr_datafeed_logic *)packet->payload;
        if (!g_capture.printed_logic_format) {
            fprintf(stderr,
                    "logic format: length=%" PRIu64 " unitsize=%u format=%d index=%u order=%u data_error=%u\n",
                    logic->length, logic->unitsize, logic->format,
                    logic->index, logic->order, logic->data_error);
            g_capture.printed_logic_format = true;
        }
        g_capture.logic_packets++;
        g_capture.logic_bytes += logic->length;
        if (g_capture.raw != NULL && logic->data != NULL && logic->length > 0) {
            fwrite(logic->data, 1, (size_t)logic->length, g_capture.raw);
        }
        break;
    }
    case SR_DF_TRIGGER:
        g_capture.trigger_packets++;
        break;
    case SR_DF_OVERFLOW:
        g_capture.overflow_packets++;
        break;
    case SR_DF_END:
        g_capture.end_packets++;
        break;
    default:
        break;
    }
}

static int print_devices(void)
{
    struct ds_device_base_info *list = NULL;
    int count = 0;
    int ret = ds_get_device_list(&list, &count);
    if (ret != SR_OK) {
        fprintf(stderr, "ds_get_device_list failed: %s\n", sr_error_name(ret));
        return 1;
    }

    printf("devices: %d\n", count);
    for (int i = 0; i < count; i++) {
        printf("  [%d] %s handle=0x%llx\n", i, list[i].name,
               (unsigned long long)list[i].handle);
    }
    g_free(list);
    return 0;
}

static int find_dslogic_device_index(void)
{
    struct ds_device_base_info *list = NULL;
    int count = 0;
    int ret = ds_get_device_list(&list, &count);
    if (ret != SR_OK) {
        fprintf(stderr, "ds_get_device_list failed: %s\n", sr_error_name(ret));
        return -1;
    }

    int found = -1;
    for (int i = 0; i < count; i++) {
        if (strstr(list[i].name, "DSLogic") != NULL) {
            found = i;
            break;
        }
    }
    g_free(list);
    return found;
}

static int configure_channels(const bool enabled[64], int max_index)
{
    GSList *channels = ds_get_actived_device_channels();
    for (GSList *l = channels; l != NULL; l = l->next) {
        struct sr_channel *ch = (struct sr_channel *)l->data;
        bool en = ch->index <= max_index && enabled[ch->index];
        int ret = ds_enable_device_channel(ch, en ? TRUE : FALSE);
        if (ret != SR_OK) {
            fprintf(stderr, "failed to %s channel %u: %s\n",
                    en ? "enable" : "disable", ch->index, sr_error_name(ret));
            return ret;
        }
    }
    return SR_OK;
}

int main(int argc, char **argv)
{
    const char *res_dir = DEFAULT_RES_DIR;
    const char *out_path = NULL;
    const char *raw_path = NULL;
    const char *channels_text = "0-15";
    uint64_t samplerate = 0;
    uint64_t samples = 0;
    double threshold = -1.0;
    int wait_upload = -1;
    int channel_mode = 23; /* DSLogic U2Pro16: DSL_BUFFER500x16 */
    int device_index = -1;
    int trigger_channel = -1;
    int trigger_pos = 10;
    char trigger0 = 'X';
    char trigger1 = 'X';
    bool scan_only = false;
    bool verbose = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--scan") == 0) {
            scan_only = true;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            verbose = true;
        } else if (strcmp(argv[i], "--res-dir") == 0 && i + 1 < argc) {
            res_dir = argv[++i];
        } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "--raw-out") == 0 && i + 1 < argc) {
            raw_path = argv[++i];
        } else if (strcmp(argv[i], "--device-index") == 0 && i + 1 < argc) {
            device_index = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--samplerate") == 0 && i + 1 < argc) {
            samplerate = parse_scaled_u64(argv[++i]);
        } else if (strcmp(argv[i], "--samples") == 0 && i + 1 < argc) {
            samples = parse_scaled_u64(argv[++i]);
        } else if (strcmp(argv[i], "--channels") == 0 && i + 1 < argc) {
            channels_text = argv[++i];
        } else if (strcmp(argv[i], "--threshold") == 0 && i + 1 < argc) {
            threshold = strtod(argv[++i], NULL);
        } else if (strcmp(argv[i], "--wait-upload") == 0 && i + 1 < argc) {
            wait_upload = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--trigger") == 0 && i + 1 < argc) {
            if (!parse_trigger_spec(argv[++i], &trigger_channel, &trigger0, &trigger1)) {
                fprintf(stderr, "invalid --trigger value; expected CH8=f, 8=falling, CH8=r, CH8=0, CH8=1, or CH8=c\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--trigger-pos") == 0 && i + 1 < argc) {
            trigger_pos = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--channel-mode") == 0 && i + 1 < argc) {
            channel_mode = atoi(argv[++i]);
        } else {
            fprintf(stderr, "unknown or incomplete option: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }

    if (!scan_only && out_path != NULL) {
        fprintf(stderr, "--out is disabled in this raw backend; use skill/capture_dslogic_u2pro16.py for .sr/.dsl output\n");
        return 2;
    }
    if (!scan_only && raw_path == NULL) {
        fprintf(stderr, "capture requires --raw-out\n");
        return 2;
    }
    if (!scan_only && (samplerate == 0 || samples == 0)) {
        fprintf(stderr, "capture requires valid --samplerate and --samples\n");
        return 2;
    }

    bool channels_enabled[64];
    int max_channel = -1;
    if (!parse_channels(channels_text, channels_enabled, &max_channel)) {
        fprintf(stderr, "invalid --channels value: %s\n", channels_text);
        return 2;
    }
    if (trigger_channel >= 0) {
        if (trigger_channel > max_channel || !channels_enabled[trigger_channel]) {
            fprintf(stderr, "trigger channel CH%d is not enabled by --channels %s\n",
                    trigger_channel, channels_text);
            return 2;
        }
        if (trigger_pos < 0 || trigger_pos > 100) {
            fprintf(stderr, "--trigger-pos must be 0..100\n");
            return 2;
        }
    }

    ds_set_firmware_resource_dir(res_dir);
    ds_set_user_data_dir(DEFAULT_USER_DIR);
    ds_set_event_callback(event_cb);
    ds_set_datafeed_callback(datafeed_cb);

    int ret = ds_lib_init();
    if (ret != SR_OK) {
        fprintf(stderr, "ds_lib_init failed: %s\n", sr_error_name(ret));
        return 1;
    }

    int exit_code = 0;
    if (scan_only) {
        exit_code = print_devices();
        goto out;
    }

    if (device_index < 0) {
        device_index = find_dslogic_device_index();
        if (device_index < 0) {
            fprintf(stderr, "no DSLogic device found; use --scan to inspect devices\n");
            exit_code = 1;
            goto out;
        }
    }

    ret = ds_active_device_by_index(device_index);
    if (ret != SR_OK) {
        fprintf(stderr, "ds_active_device_by_index failed: %s\n", sr_error_name(ret));
        exit_code = 1;
        goto out;
    }

    struct ds_device_full_info info;
    memset(&info, 0, sizeof(info));
    ret = ds_get_actived_device_info(&info);
    if (ret != SR_OK || info.di == NULL) {
        fprintf(stderr, "failed to get active device info: %s\n", sr_error_name(ret));
        exit_code = 1;
        goto out;
    }
    if (verbose) {
        printf("active: %s driver=%s type=%d\n", info.name, info.driver_name, info.dev_type);
    }

    ret = ds_set_actived_device_config(NULL, NULL, SR_CONF_DEVICE_MODE, g_variant_new_int16(LOGIC));
    if (ret != SR_OK) {
        fprintf(stderr, "set logic device mode failed: %s\n", sr_error_name(ret));
        exit_code = 1;
        goto out;
    }

    ret = ds_set_actived_device_config(NULL, NULL, SR_CONF_OPERATION_MODE, g_variant_new_int16(LO_OP_BUFFER));
    if (ret != SR_OK) {
        fprintf(stderr, "set buffer operation mode failed: %s\n", sr_error_name(ret));
        exit_code = 1;
        goto out;
    }

    ret = ds_set_actived_device_config(NULL, NULL, SR_CONF_CHANNEL_MODE, g_variant_new_int16((int16_t)channel_mode));
    if (ret != SR_OK) {
        fprintf(stderr, "set channel mode %d failed: %s\n", channel_mode, sr_error_name(ret));
        exit_code = 1;
        goto out;
    }

    ret = configure_channels(channels_enabled, max_channel);
    if (ret != SR_OK) {
        exit_code = 1;
        goto out;
    }

    ret = ds_set_actived_device_config(NULL, NULL, SR_CONF_SAMPLERATE, g_variant_new_uint64(samplerate));
    if (ret != SR_OK) {
        fprintf(stderr, "set samplerate failed: %s\n", sr_error_name(ret));
        exit_code = 1;
        goto out;
    }

    ret = ds_set_actived_device_config(NULL, NULL, SR_CONF_LIMIT_SAMPLES, g_variant_new_uint64(samples));
    if (ret != SR_OK) {
        fprintf(stderr, "set samples failed: %s\n", sr_error_name(ret));
        exit_code = 1;
        goto out;
    }

    if (threshold >= 0.0) {
        ret = ds_set_actived_device_config(NULL, NULL, SR_CONF_VTH, g_variant_new_double(threshold));
        if (ret != SR_OK) {
            fprintf(stderr, "set threshold failed: %s\n", sr_error_name(ret));
            exit_code = 1;
            goto out;
        }
    }

    if (wait_upload >= 0) {
        ret = ds_set_actived_device_config(NULL, NULL, SR_CONF_WAIT_UPLOAD,
                                           g_variant_new_boolean(wait_upload ? TRUE : FALSE));
        if (ret != SR_OK) {
            fprintf(stderr, "set wait-upload failed: %s\n", sr_error_name(ret));
            exit_code = 1;
            goto out;
        }
    }

    ret = ds_trigger_reset();
    if (ret != SR_OK) {
        fprintf(stderr, "reset trigger failed: %s\n", sr_error_name(ret));
        exit_code = 1;
        goto out;
    }
    if (trigger_channel >= 0) {
        ret = ds_trigger_set_pos((uint16_t)trigger_pos);
        if (ret != SR_OK) {
            fprintf(stderr, "set trigger position failed: %s\n", sr_error_name(ret));
            exit_code = 1;
            goto out;
        }
        ret = ds_trigger_probe_set((uint16_t)trigger_channel,
                                   (unsigned char)trigger0,
                                   (unsigned char)trigger1);
        if (ret != SR_OK) {
            fprintf(stderr, "set trigger CH%d=%c failed: %s\n",
                    trigger_channel, trigger0, sr_error_name(ret));
            exit_code = 1;
            goto out;
        }
        ret = ds_trigger_set_en(1);
        if (ret != SR_OK) {
            fprintf(stderr, "enable trigger failed: %s\n", sr_error_name(ret));
            exit_code = 1;
            goto out;
        }
        if (verbose) {
            printf("trigger: CH%d=%c pos=%d%%\n", trigger_channel, trigger0, trigger_pos);
        }
    }

    if (raw_path != NULL) {
        g_capture.raw = fopen(raw_path, "wb");
        if (g_capture.raw == NULL) {
            fprintf(stderr, "open raw output failed: %s\n", strerror(errno));
            exit_code = 1;
            goto out;
        }
    }

    if (out_path != NULL) {
        const struct sr_output_module *omod = sr_output_find("srzip");
        if (omod == NULL) {
            fprintf(stderr, "srzip output module not found\n");
            exit_code = 1;
            goto out;
        }
        GHashTable *options = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                                    (GDestroyNotify)g_variant_unref);
        g_hash_table_insert(options, g_strdup("filename"),
                            g_variant_ref_sink(g_variant_new_bytestring(out_path)));
        g_capture.srout = sr_output_new(omod, options, info.di);
        g_hash_table_destroy(options);
        if (g_capture.srout == NULL) {
            fprintf(stderr, "sr_output_new(srzip) failed\n");
            exit_code = 1;
            goto out;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    ret = ds_start_collect();
    if (ret != SR_OK) {
        fprintf(stderr, "ds_start_collect failed: %s\n", sr_error_name(ret));
        exit_code = 1;
        goto out;
    }

    while (!g_capture.collect_done) {
        if (g_capture.stop_requested) {
            if (ds_is_collecting()) {
                ds_stop_collect();
            }
            break;
        }
        usleep(100000);
        if (verbose && g_capture.logic_packets != 0 &&
            (g_capture.logic_packets % 128U) == 0U) {
            fprintf(stderr, "logic packets=%" PRIu64 " bytes=%" PRIu64 "\r",
                    g_capture.logic_packets, g_capture.logic_bytes);
        }
    }

    if (ds_is_collecting()) {
        ds_stop_collect();
    }

    if (g_capture.collect_error) {
        exit_code = 1;
    }

    printf("logic_packets=%" PRIu64 " logic_bytes=%" PRIu64
           " triggers=%" PRIu64 " overflow=%" PRIu64 " end=%" PRIu64 "\n",
           g_capture.logic_packets, g_capture.logic_bytes,
           g_capture.trigger_packets, g_capture.overflow_packets, g_capture.end_packets);

out:
    if (g_capture.srout != NULL) {
        sr_output_free(g_capture.srout);
        g_capture.srout = NULL;
    }
    if (g_capture.raw != NULL) {
        fclose(g_capture.raw);
        g_capture.raw = NULL;
    }
    ds_lib_exit();
    return exit_code;
}
