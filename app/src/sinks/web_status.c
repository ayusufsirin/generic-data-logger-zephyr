#include "web_status.h"
#include "health_monitor.h"
#include "captive_dns.h"
#include "format_utils.h"
#include "storage_fs.h"
#include "storage_policy.h"
#include "storage_sink.h"
#include "mqtt_sink.h"
#include "wifi_ap.h"
#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(power_logger_web_status, LOG_LEVEL_INF);
#define HAS_STORAGE (IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV) || IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS))
#define GET_ONLY BIT(HTTP_GET)
#define STATUS_METHODS (BIT(HTTP_GET) | BIT(HTTP_HEAD))
static struct k_spinlock snapshot_lock;
static struct power_sample power_snapshot;
static bool have_power;
#if defined(CONFIG_GDL_MOTION_SOURCE)
static struct motion_sample motion_snapshot;
static bool have_motion;
#endif
/* Zephyr DHCP uses the socket service's own eventfd. HTTP needs a
 * separate stop eventfd, one listener per service, and all client slots. */
BUILD_ASSERT(CONFIG_ZVFS_EVENTFD_MAX >= 1 + IS_ENABLED(CONFIG_NET_SOCKETS_SERVICE),
             "Insufficient eventfds for HTTP and socket service");
BUILD_ASSERT(CONFIG_ZVFS_POLL_MAX >= 1 + CONFIG_HTTP_SERVER_NUM_SERVICES +
                                     CONFIG_HTTP_SERVER_MAX_CLIENTS,
             "Insufficient HTTP server poll entries");

static uint16_t http_port = CONFIG_POWER_LOGGER_WEB_STATUS_PORT;
static const struct http_header no_cache[] = {{"Cache-Control", "no-store"}};
static const struct http_header redirect_headers[] = {
    {"Location", "/"}, {"Cache-Control", "no-store"},
};
static const char index_page[] =
    "<!doctype html><html><head><meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\">"
    "<title>Generic Data Logger</title><style>body{font:16px system-ui;margin:1.5rem;max-width:55rem}"
    "pre{white-space:pre-wrap;background:#eee;padding:1rem}a{display:block;margin:.3rem}</style></head>"
    "<body><h1>Generic Data Logger</h1><p>Live status; downloads contain closed sessions only.</p>"
#if defined(CONFIG_GDL_POWER_SOURCE)
    "<h2>Power</h2><pre id=p>Waiting</pre>"
#endif
#if defined(CONFIG_GDL_MOTION_SOURCE)
    "<h2>Motion</h2><pre id=m>Waiting</pre>"
#endif
    "<h2>Health</h2><pre id=h>Waiting</pre><button id=refresh>Refresh closed logs</button><div id=logs></div>"
    "<script>async function timedFetch(url,ms){let c=new AbortController(),t=setTimeout(()=>c.abort(),ms);try{return await fetch(url,{cache:'no-store',signal:c.signal})}finally{clearTimeout(t)}}"
    "async function read(id,url){let e=document.getElementById(id);if(!e)return;"
    "try{let r=await timedFetch(url,4000);if(!r.ok)throw Error(r.status);"
    "e.textContent=JSON.stringify(await r.json(),null,2)}catch(e1){e.textContent='Unavailable: '+e1}}"
    "async function tick(){await Promise.all([read('p','/api/status'),read('m','/api/motion'),read('h','/api/health')]);setTimeout(tick,1000)}tick();"
    "document.getElementById('refresh').onclick=async()=>{let l=document.getElementById('logs');l.textContent='Loading';"
    "try{let r=await timedFetch('/api/logs',10000);if(!r.ok)throw Error(r.status);let a=await r.json();l.textContent='';"
    "for(let f of a){let e=document.createElement('a');e.textContent=f.name+' ('+f.size+' bytes)';e.href='/logs/'+encodeURIComponent(f.name);l.append(e)}}catch(e){l.textContent='Unavailable: '+e}};"
    "</script></body></html>";

static bool terminal(enum http_transaction_status status)
{
    return status == HTTP_SERVER_TRANSACTION_ABORTED || status == HTTP_SERVER_TRANSACTION_COMPLETE;
}
static void reply(struct http_response_ctx *res, int code, const char *body, size_t len)
{
    res->status = (enum http_status)code;
    res->headers = no_cache;
    res->header_count = ARRAY_SIZE(no_cache);
    res->body = (const uint8_t *)body;
    res->body_len = len;
    res->final_chunk = true;
}
#if HAS_STORAGE
static void error_reply(struct http_response_ctx *res, int code)
{
    const char *body = code == 404 ? "Not found\n" : code == 409 ? "Active file or busy\n" : "Unavailable\n";
    reply(res, code, body, strlen(body));
}
#endif
static int page_cb(struct http_client_ctx *client, enum http_transaction_status status,
                   const struct http_request_ctx *req, struct http_response_ctx *res, void *data)
{
    ARG_UNUSED(client); ARG_UNUSED(req); ARG_UNUSED(data);
    if (!terminal(status)) reply(res, 200, index_page, sizeof(index_page) - 1);
    return 0;
}
static int power_cb(struct http_client_ctx *client, enum http_transaction_status status,
                    const struct http_request_ctx *req, struct http_response_ctx *res, void *data)
{
    ARG_UNUSED(client); ARG_UNUSED(req); ARG_UNUSED(data);
    static char body[384];
    if (terminal(status)) return 0;
    struct power_sample s;
    k_spinlock_key_t key = k_spin_lock(&snapshot_lock);
    bool have = have_power; s = power_snapshot;
    k_spin_unlock(&snapshot_lock, key);
    int n;
    if (!have) n = snprintk(body, sizeof(body), "{\"ready\":false}\n");
    else {
        char v[24], i[24], p[24], mah[24], wh[24];
        format_float_3(v,sizeof(v),s.voltage_v); format_float_3(i,sizeof(i),s.current_a);
        format_float_3(p,sizeof(p),s.power_w); format_float_3(mah,sizeof(mah),s.mah);
        format_float_3(wh,sizeof(wh),s.wh);
        n = snprintk(body,sizeof(body),"{\"ready\":true,\"time_ms\":%llu,\"voltage_v\":%s,\"current_a\":%s,\"power_w\":%s,\"mah\":%s,\"wh\":%s,\"raw_current_mv\":%ld,\"raw_voltage_mv\":%ld}\n",
            s.time_ms,v,i,p,mah,wh,(long)s.raw_current_mv,(long)s.raw_voltage_mv);
    }
    if (n < 0 || (size_t)n >= sizeof(body)) return -ENOMEM;
    reply(res, 200, body, (size_t)n); return 0;
}
#if defined(CONFIG_GDL_MOTION_SOURCE)
static int motion_cb(struct http_client_ctx *client, enum http_transaction_status status,
                     const struct http_request_ctx *req, struct http_response_ctx *res, void *data)
{
    ARG_UNUSED(client); ARG_UNUSED(req); ARG_UNUSED(data);
    static char body[MOTION_JSON_MAX];
    if (terminal(status)) return 0;
    struct motion_sample s;
    k_spinlock_key_t key = k_spin_lock(&snapshot_lock);
    bool have = have_motion; s = motion_snapshot;
    k_spin_unlock(&snapshot_lock, key);
    int n = have ? motion_format_json(body,sizeof(body),&s) : snprintk(body,sizeof(body),"{\"ready\":false}");
    if (n < 0 || (size_t)n >= sizeof(body)) return -ENOMEM;
    reply(res, 200, body, (size_t)n); return 0;
}
#endif
static int health_cb(struct http_client_ctx *client, enum http_transaction_status status,
                     const struct http_request_ctx *req, struct http_response_ctx *res, void *data)
{
    ARG_UNUSED(client); ARG_UNUSED(req); ARG_UNUSED(data);
    static char body[768];
    if (terminal(status)) return 0;
    struct storage_sink_status sd = {0}; struct mqtt_sink_status mqtt = {0};
#if IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV)
    (void)storage_sink_get_status(&sd);
#endif
#if IS_ENABLED(CONFIG_POWER_LOGGER_MQTT)
    (void)mqtt_sink_get_status(&mqtt);
#endif
    int n = snprintk(body,sizeof(body),"{\"uptime_ms\":%lld,\"sd\":{\"enabled\":%d,\"ready\":%d,\"written\":%lu,\"synced\":%lu,\"drops\":%lu,\"offline\":%lu,\"high_water\":%lu,\"write_errors\":%lu,\"close_errors\":%lu,\"failed_records\":%lu,\"uncommitted\":%lu,\"queue_used\":%lu,\"paused\":%d,\"last_error\":%d},\"mqtt\":{\"enabled\":%d,\"connected\":%d,\"published\":%lu,\"drops\":%lu,\"last_error\":%d},\"watchdog_faults\":%lu,\"remote_update\":false}",
        (long long)k_uptime_get(),IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV),sd.ready,
        (unsigned long)sd.samples_written,(unsigned long)sd.samples_synced,(unsigned long)sd.queue_drops,
        (unsigned long)sd.not_recording,(unsigned long)sd.queue_high_water,(unsigned long)sd.write_errors,
        (unsigned long)sd.close_errors,(unsigned long)sd.failed_records,(unsigned long)sd.uncommitted,(unsigned long)sd.queue_used,sd.paused,sd.last_error,IS_ENABLED(CONFIG_POWER_LOGGER_MQTT),mqtt.connected,
        (unsigned long)mqtt.published_samples,(unsigned long)mqtt.queue_drops,mqtt.last_error,(unsigned long)health_monitor_faults());
    if (n < 0 || (size_t)n >= sizeof(body)) return -ENOMEM;
    reply(res, 200, body, (size_t)n); return 0;
}
#if HAS_STORAGE
/* Native HTTP serializes access to each dynamic resource via its holder.
 * Release the filesystem object on COMPLETE and ABORTED, never during send. */
static struct {
    struct fs_dir_t dir; bool open, first; int64_t deadline; char body[128];
} listing;
static struct {
    struct fs_file_t file; bool open; size_t remaining; int64_t deadline; char body[1024];
} download;
static int limit_send(struct http_client_ctx *client)
{
    struct zsock_timeval timeout = {.tv_sec = 3, .tv_usec = 0};
    return zsock_setsockopt(client->fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0 ? -errno : 0;
}
static int list_cb(struct http_client_ctx *client, enum http_transaction_status status,
                   const struct http_request_ctx *req, struct http_response_ctx *res, void *data)
{
    ARG_UNUSED(req); ARG_UNUSED(data);
    if (terminal(status)) {
        if (listing.open) (void)storage_fs_closedir(&listing.dir);
        listing.open = false; return 0;
    }
    if (!listing.open) {
        if (storage_fs_opendir(&listing.dir,"/SD:") < 0) { error_reply(res,503); return 0; }
        listing.open = true; listing.first = true; listing.deadline = k_uptime_get()+10000;
        if (limit_send(client)<0) return -EIO;
        res->body = (const uint8_t *)"["; res->body_len = 1; return 0;
    }
    struct fs_dirent e;
    while (k_uptime_get() < listing.deadline) {
        int ret = storage_fs_readdir(&listing.dir,&e);
        if (ret < 0) return ret;
        if (!e.name[0]) { res->body=(const uint8_t *)"]"; res->body_len=1; res->final_chunk=true; return 0; }
        if (e.type != FS_DIR_ENTRY_FILE || !gdl_log_name(e.name)) continue;
        char path[64]; snprintk(path,sizeof(path),"/SD:/%s",e.name);
        if (storage_fs_path_open(path)) continue;
        int n = snprintk(listing.body,sizeof(listing.body),"%s{\"name\":\"%s\",\"size\":%lu}",listing.first?"":",",e.name,(unsigned long)e.size);
        if (n < 0 || (size_t)n >= sizeof(listing.body)) return -ENOMEM;
        listing.first = false; res->body = (const uint8_t *)listing.body; res->body_len = (size_t)n; return 0;
    }
    return -ETIMEDOUT;
}
static int download_cb(struct http_client_ctx *client, enum http_transaction_status status,
                       const struct http_request_ctx *req, struct http_response_ctx *res, void *data)
{
    ARG_UNUSED(req); ARG_UNUSED(data);
    if (terminal(status)) {
        if (download.open) (void)storage_fs_close(&download.file);
        download.open = false; return 0;
    }
    if (!download.open) {
        const char *url = (const char *)client->url_buffer;
        if (strncmp(url,"/logs/",6) || !gdl_log_name(url+6)) {error_reply(res,404);return 0;}
        char path[64]; snprintk(path,sizeof(path),"/SD:/%s",url+6);
        int ret = storage_fs_open(&download.file,path,FS_O_READ);
        if (ret < 0) {error_reply(res,ret == -EBUSY ? 409 : ret == -ENOENT ? 404 : 503);return 0;}
        download.open = true;
        struct fs_dirent e;
        ret = storage_fs_stat(path,&e);
        if (ret < 0 || e.type != FS_DIR_ENTRY_FILE) return ret < 0 ? ret : -EINVAL;
        download.remaining = e.size;
        download.deadline = k_uptime_get()+120000;
        if (limit_send(client)<0) return -EIO;
    }
    if (k_uptime_get() >= download.deadline) return -ETIMEDOUT;
    if (download.remaining == 0) {res->final_chunk = true; return 0;}
    size_t amount = MIN(download.remaining,sizeof(download.body));
    ssize_t n = storage_fs_read(&download.file,download.body,amount);
    if (n < 0) return (int)n;
    if (n == 0) return -EIO;
    download.remaining -= (size_t)n;
    res->body = (const uint8_t *)download.body; res->body_len = (size_t)n;
    res->final_chunk = download.remaining == 0;
    return 0;
}
#endif
static int probe_cb(struct http_client_ctx *client, enum http_transaction_status status,
                    const struct http_request_ctx *req, struct http_response_ctx *res, void *data)
{
    ARG_UNUSED(client); ARG_UNUSED(req); ARG_UNUSED(data);
    if (!terminal(status)) {
        reply(res,302,"",0);
        res->headers=redirect_headers;res->header_count=ARRAY_SIZE(redirect_headers);
    }
    return 0;
}
#define DYNAMIC_RESOURCE(name, methods, mime, handler) \
    static struct http_resource_detail_dynamic name = { \
       .common = {.type = HTTP_RESOURCE_TYPE_DYNAMIC, .bitmask_of_supported_http_methods = methods, .content_type = mime}, \
       .cb = handler }
/* The logger AP is IPv4; do not depend on implicit IPv6/mapped sockets.
 * Wildcard IPv4 allows native HTTP to start before AP address assignment. */
HTTP_SERVICE_DEFINE(gdl_http, "0.0.0.0", &http_port, 2, 4, NULL, NULL, NULL);
#define PROBE(name,path) \
    DYNAMIC_RESOURCE(name##_detail,GET_ONLY,"text/plain",probe_cb); \
    HTTP_RESOURCE_DEFINE(name,gdl_http,path,&name##_detail)
PROBE(probe204,"/generate_204");
PROBE(probe204alias,"/gen_204");
PROBE(probeapple,"/hotspot-detect.html");
PROBE(probewindows,"/connecttest.txt");
PROBE(probencsi,"/ncsi.txt");
PROBE(probefw,"/fwlink");
PROBE(proberedirect,"/redirect");
DYNAMIC_RESOURCE(page,STATUS_METHODS,"text/html; charset=utf-8",page_cb);
HTTP_RESOURCE_DEFINE(root_page,gdl_http,"/",&page);
DYNAMIC_RESOURCE(index_alias,STATUS_METHODS,"text/html; charset=utf-8",page_cb);
HTTP_RESOURCE_DEFINE(index_html,gdl_http,"/index.html",&index_alias);
DYNAMIC_RESOURCE(power,STATUS_METHODS,"application/json",power_cb);
HTTP_RESOURCE_DEFINE(power_status,gdl_http,"/api/status",&power);
DYNAMIC_RESOURCE(power_alias,STATUS_METHODS,"application/json",power_cb);
HTTP_RESOURCE_DEFINE(legacy_status,gdl_http,"/status.json",&power_alias);
#if defined(CONFIG_GDL_MOTION_SOURCE)
DYNAMIC_RESOURCE(motion,STATUS_METHODS,"application/json",motion_cb);
HTTP_RESOURCE_DEFINE(motion_status,gdl_http,"/api/motion",&motion);
#endif
DYNAMIC_RESOURCE(health,STATUS_METHODS,"application/json",health_cb);
HTTP_RESOURCE_DEFINE(health_status,gdl_http,"/api/health",&health);
#if HAS_STORAGE
DYNAMIC_RESOURCE(log_list,GET_ONLY,"application/json",list_cb);
HTTP_RESOURCE_DEFINE(log_list_api,gdl_http,"/api/logs",&log_list);
DYNAMIC_RESOURCE(log_download,GET_ONLY,"text/csv",download_cb);
HTTP_RESOURCE_DEFINE(log_download_api,gdl_http,"/logs/*",&log_download);
#endif
int web_status_init(void)
{
#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_CAPTIVE_DNS)
    int ret = captive_dns_init();
    if (ret < 0) LOG_WRN("Captive DNS unavailable: %d", ret);
#endif
    int result = http_server_start();
    if (!result) {
        LOG_INF("Native HTTP server start requested (IPv4 port %u)", http_port);
    } else if (result != -EALREADY) {
        LOG_ERR("Native HTTP start request failed: %d", result);
    }
    return result == -EALREADY ? 0 : result;
}
int web_status_update(const struct power_sample *sample)
{
    if (!sample) return -EINVAL;
    k_spinlock_key_t key=k_spin_lock(&snapshot_lock);
    power_snapshot=*sample;have_power=true;
    k_spin_unlock(&snapshot_lock,key);return 0;
}
#if defined(CONFIG_GDL_MOTION_SOURCE)
int web_status_update_motion(const struct motion_sample *sample)
{
    if (!sample) return -EINVAL;
    k_spinlock_key_t key=k_spin_lock(&snapshot_lock);
    motion_snapshot=*sample;have_motion=true;
    k_spin_unlock(&snapshot_lock,key);return 0;
}
#endif
int web_status_flush(void) { return 0; }
