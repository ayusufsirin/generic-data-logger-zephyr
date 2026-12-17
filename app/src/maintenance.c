#include <zephyr/shell/shell.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include "storage_sink.h"
#include "sampler.h"

static int cmd_stop(const struct shell *sh, size_t argc, char **argv)
{
    ARG_UNUSED(argc); ARG_UNUSED(argv);
#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    int ret = storage_sink_pause();
    if (ret < 0) shell_error(sh, "Stop not acknowledged: %d; do not remove power", ret);
    else shell_print(sh, "SD drained, synced, closed and unmounted. Acquisition continues without SD recording.");
    return ret;
#else
    shell_error(sh, "SD disabled"); return -ENOTSUP;
#endif
}

static int cmd_start(const struct shell *sh, size_t argc, char **argv)
{
    ARG_UNUSED(argc); ARG_UNUSED(argv);
#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    int ret = storage_sink_resume();
    if (ret < 0) {
        shell_error(sh, "Start failed: %d", ret);
    } else {
        struct storage_sink_status s = {0};
        (void)storage_sink_get_status(&s);
        shell_print(sh, "Recording started: motion=%s power=%s",
                    s.motion_file[0] ? s.motion_file : "-",
                    s.power_file[0] ? s.power_file : "-");
    }
    return ret;
#else
    shell_error(sh, "SD disabled"); return -ENOTSUP;
#endif
}

static int cmd_rotate(const struct shell *sh, size_t argc, char **argv)
{
    ARG_UNUSED(argc); ARG_UNUSED(argv);
#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    int ret = storage_sink_rotate();
    if (ret < 0) {
        shell_error(sh, "Rotate failed: %d", ret);
    } else {
        struct storage_sink_status s = {0};
        (void)storage_sink_get_status(&s);
        shell_print(sh, "Rotated to new session: motion=%s power=%s",
                    s.motion_file[0] ? s.motion_file : "-",
                    s.power_file[0] ? s.power_file : "-");
    }
    return ret;
#else
    shell_error(sh, "SD disabled"); return -ENOTSUP;
#endif
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
    ARG_UNUSED(argc); ARG_UNUSED(argv);
#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    struct storage_sink_status s = {0};
    int ret = storage_sink_get_status(&s);
    if (ret < 0) return ret;
    shell_print(sh,
                "state=%s ready=%d paused=%d motion_file=%s power_file=%s free_mb=%lu/%lu "
                "written=%lu synced=%lu dropped=%lu offline=%lu failed=%lu uncommitted=%lu "
                "queue=%lu high_water=%lu last_error=%d",
                storage_recording_state_str(s.state), s.ready, s.paused,
                s.motion_file[0] ? s.motion_file : "-",
                s.power_file[0] ? s.power_file : "-",
                (unsigned long)(s.free_bytes / (1024ULL * 1024ULL)),
                (unsigned long)(s.total_bytes / (1024ULL * 1024ULL)),
                (unsigned long)s.samples_written, (unsigned long)s.samples_synced,
                (unsigned long)s.queue_drops, (unsigned long)s.not_recording,
                (unsigned long)s.failed_records, (unsigned long)s.uncommitted,
                (unsigned long)s.queue_used, (unsigned long)s.queue_high_water, s.last_error);
#else
    shell_print(sh, "SD disabled");
#endif
    return 0;
}

#if defined(CONFIG_GDL_POWER_SOURCE)
static int cmd_calibrate(const struct shell *sh, size_t argc, char **argv)
{
    ARG_UNUSED(argc); ARG_UNUSED(argv);
    power_logger_request_calibration();
    shell_print(sh, "Calibration requested; keep current sensor at zero current."); return 0;
}
#endif

SHELL_STATIC_SUBCMD_SET_CREATE(gdl_commands,
    SHELL_CMD(stop, NULL, "Drain, sync, close and unmount SD recording", cmd_stop),
    SHELL_CMD(start, NULL, "Start a new SD recording after stop", cmd_start),
    SHELL_CMD(rotate, NULL, "Close current CSV and immediately open next session", cmd_rotate),
    SHELL_CMD(status, NULL, "Storage health counters and active files", cmd_status),
#if defined(CONFIG_GDL_POWER_SOURCE)
    SHELL_CMD(calibrate, NULL, "Request current zero calibration", cmd_calibrate),
#endif
    SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(gdl, &gdl_commands, "Local logger maintenance", NULL);
