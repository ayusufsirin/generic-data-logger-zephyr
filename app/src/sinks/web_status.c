#include "web_status.h"

#include "captive_dns.h"
#include "format_utils.h"
#include "storage_fs.h"
#include "wifi_ap.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/util.h>

#include "sample_dispatcher.h"
#include "sampler.h"

#if IS_ENABLED(CONFIG_IMG_MANAGER)
#include <zephyr/dfu/flash_img.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/sys/reboot.h>
#endif

LOG_MODULE_REGISTER(power_logger_web_status, LOG_LEVEL_INF);

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS)

#define WEB_STATUS_THREAD_STACK_SIZE 12288
#define WEB_STATUS_THREAD_PRIORITY   6

K_THREAD_STACK_DEFINE(web_status_thread_stack, WEB_STATUS_THREAD_STACK_SIZE);
static struct k_thread web_status_thread_data;
static struct k_mutex web_status_lock;
static bool web_status_started;
static bool web_status_have_sample;
static struct power_sample web_status_latest_sample;
#if defined(CONFIG_GDL_MOTION_SOURCE)
static struct motion_sample web_status_latest_motion;
static bool web_status_have_motion;
#endif
#define WEB_HAS_STORAGE (IS_ENABLED(CONFIG_POWER_LOGGER_SD_CSV) || IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS))

struct web_request {
	bool head_only;
	bool is_post;
	bool is_delete;
	char path[192];
};

static const char web_status_fallback_page[] =
	"<!doctype html><html><head><meta charset=\"utf-8\">"
	"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
	"<title>Generic Data Logger</title>"
	"<style>body{font-family:system-ui,sans-serif;margin:24px;background:#f4efe4;"
	"color:#1f1a14}main{max-width:680px;margin:0 auto;background:#fffaf1;"
	"border:1px solid #d8ccb7;border-radius:18px;padding:18px 20px;"
	"box-shadow:0 12px 30px rgba(46,32,13,.08)}pre{background:#f1e7d4;"
	"padding:12px;border-radius:12px;overflow:auto}code{font-family:ui-monospace,monospace}"
	"</style></head><body><main><h1>Generic Data Logger</h1>"
	"<p>SD dashboard files are not available yet. This built-in page is polling "
	"<code>/status.json</code> directly.</p>"
#if defined(CONFIG_GDL_POWER_SOURCE)
    "<h2>Power</h2><pre id=\"status\">waiting...</pre>"
#endif
#if defined(CONFIG_GDL_MOTION_SOURCE)
    "<h2>Motion</h2><pre id=\"motion\">waiting...</pre>"
#endif
#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS)
	"<div style=\"margin-top:20px;border-top:1px solid #d8ccb7;padding-top:20px\">"
	"<strong>Upload new dashboard file:</strong><br><br>"
	"<input type=\"file\" id=\"f\"> <button onclick=\"upload()\">Upload File</button>"
	"<span id=\"upstat\" style=\"margin-left:10px\"></span>"
	"</div>"
#endif
#if IS_ENABLED(CONFIG_IMG_MANAGER)
	"<div style=\"margin-top:20px;border-top:1px solid #d8ccb7;padding-top:20px\">"
	"<strong>Upload OTA Firmware (.bin):</strong><br><br>"
	"<input type=\"file\" id=\"fw\"> <button onclick=\"upload_fw()\">Update Firmware</button>"
	"<span id=\"fwstat\" style=\"margin-left:10px\"></span>"
	"</div>"
	#endif
    "<script>async function show(id,url){const e=document.getElementById(id);if(!e)return;"
    "try{const r=await fetch(url,{cache:'no-store'});e.textContent=JSON.stringify(await r.json(),null,2);}"
    "catch(err){e.textContent='request failed: '+err;}}"
    "async function update(){await show('status','/status.json');await show('motion','/api/motion');}"
    "update();setInterval(update,1000);"
	"async function upload(){const f=document.getElementById('f').files[0];if(!f)return;"
	"const s=document.getElementById('upstat');s.textContent='Uploading...';"
	"try{const r=await fetch('/upload/'+encodeURIComponent(f.name),{method:'POST',body:f});"
	"if(r.ok){s.textContent='Done!';setTimeout(()=>location.reload(),1000);}"
	"else{s.textContent='Failed: '+r.status;}}catch(e){s.textContent='Error: '+e;}}"
	"async function upload_fw(){const f=document.getElementById('fw').files[0];if(!f)return;"
	"const s=document.getElementById('fwstat');s.textContent='Uploading...';"
	"try{const r=await fetch('/firmware',{method:'POST',body:f});"
	"if(r.ok){s.textContent='Done! Rebooting...';setTimeout(()=>location.reload(),3000);}"
	"else{s.textContent='Failed: '+r.status;}}catch(e){s.textContent='Error: '+e;}}"
	"</script></main></body></html>\n";

static int web_status_send_all(int client_fd, const char *buf, size_t len)
{
	while (len > 0U) {
		ssize_t sent = zsock_send(client_fd, buf, len, 0);

		if (sent < 0) {
			return -errno;
		}

		buf += sent;
		len -= (size_t)sent;
	}

	return 0;
}

static int web_status_send_headers(int client_fd, const char *status_line,
				       const char *content_type, size_t content_length,
				       const char *extra_headers)
{
	char response[512];
	int ret;

	ret = snprintk(response, sizeof(response),
		       "%s\r\n"
		       "Content-Type: %s\r\n"
		       "Cache-Control: no-store\r\n"
		       "Connection: close\r\n"
		       "Content-Length: %u\r\n"
		       "%s"
		       "\r\n",
		       status_line,
		       content_type,
		       (unsigned int)content_length,
		       extra_headers == NULL ? "" : extra_headers);
	if ((ret <= 0) || ((size_t)ret >= sizeof(response))) {
		return -ENOMEM;
	}

	return web_status_send_all(client_fd, response, (size_t)ret);
}

static int web_status_send_body_response(int client_fd, const char *status_line,
					 const char *content_type, const char *body,
					 size_t body_len, bool head_only,
					 const char *extra_headers)
{
	int ret;

	ret = web_status_send_headers(client_fd, status_line, content_type, body_len,
				      extra_headers);
	if (ret < 0 || head_only) {
		return ret;
	}

	return web_status_send_all(client_fd, body, body_len);
}

static int web_status_build_json(char *buf, size_t len)
{
	struct power_sample sample;
	bool have_sample;
	char voltage_v[24];
	char current_a[24];
	char power_w[24];
	char mah[24];
	char wh[24];

	k_mutex_lock(&web_status_lock, K_FOREVER);
	have_sample = web_status_have_sample;
	sample = web_status_latest_sample;
	k_mutex_unlock(&web_status_lock);

	if (!have_sample) {
		return snprintk(buf, len, "{\"ready\":false}\n");
	}

	format_float_3(voltage_v, sizeof(voltage_v), sample.voltage_v);
	format_float_3(current_a, sizeof(current_a), sample.current_a);
	format_float_3(power_w, sizeof(power_w), sample.power_w);
	format_float_3(mah, sizeof(mah), sample.mah);
	format_float_3(wh, sizeof(wh), sample.wh);

	return snprintk(buf, len,
			"{\"ready\":true,\"time_ms\":%llu,\"voltage_v\":%s,"
			"\"current_a\":%s,\"power_w\":%s,\"mah\":%s,\"wh\":%s,"
			"\"raw_current_mv\":%ld,\"raw_voltage_mv\":%ld}\n",
			sample.time_ms, voltage_v, current_a, power_w, mah, wh,
			(long)sample.raw_current_mv, (long)sample.raw_voltage_mv);
}

static int web_status_parse_request(const char *request, struct web_request *parsed)
{
	char method[8];
	char target[sizeof(parsed->path)];
	char *query;
	int scanned;

	if ((request == NULL) || (parsed == NULL)) {
		return -EINVAL;
	}

	scanned = sscanf(request, "%7s %191s", method, target);
	if (scanned != 2) {
		return -EINVAL;
	}

	if (strcmp(method, "GET") == 0) {
		parsed->head_only = false;
		parsed->is_post = false;
		parsed->is_delete = false;
	} else if (strcmp(method, "HEAD") == 0) {
		parsed->head_only = true;
		parsed->is_post = false;
		parsed->is_delete = false;
	} else if ((strcmp(method, "POST") == 0) || (strcmp(method, "PUT") == 0)) {
		parsed->head_only = false;
		parsed->is_post = true;
		parsed->is_delete = false;
	} else if (strcmp(method, "DELETE") == 0) {
		parsed->head_only = false;
		parsed->is_post = false;
		parsed->is_delete = true;
	} else {
		return -ENOTSUP;
	}

	query = strchr(target, '?');
	if (query != NULL) {
		*query = '\0';
	}

	if ((target[0] != '/') || (strstr(target, "..") != NULL) ||
	    (strchr(target, '\\') != NULL)) {
		return -EINVAL;
	}

	(void)snprintk(parsed->path, sizeof(parsed->path), "%s", target);
	return 0;
}

static bool web_status_is_root_path(const char *path)
{
	return (strcmp(path, "/") == 0) || (strcmp(path, "/index.html") == 0);
}

static bool web_status_is_probe_path(const char *path)
{
	static const char *const probe_paths[] = {
		"/generate_204",
		"/gen_204",
		"/hotspot-detect.html",
		"/canonical.html",
		"/success.txt",
		"/ncsi.txt",
		"/connecttest.txt",
		"/redirect",
		"/fwlink",
	};

	for (size_t i = 0; i < ARRAY_SIZE(probe_paths); i++) {
		if (strcmp(path, probe_paths[i]) == 0) {
			return true;
		}
	}

	return false;
}

static const char *web_status_content_type_for_path(const char *path)
{
	const char *ext = strrchr(path, '.');

	if (ext == NULL) {
		return "application/octet-stream";
	}

	if ((strcmp(ext, ".html") == 0) || (strcmp(ext, ".htm") == 0)) {
		return "text/html; charset=utf-8";
	}
	if (strcmp(ext, ".css") == 0) {
		return "text/css; charset=utf-8";
	}
	if (strcmp(ext, ".js") == 0) {
		return "application/javascript; charset=utf-8";
	}
	if (strcmp(ext, ".json") == 0) {
		return "application/json; charset=utf-8";
	}
	if (strcmp(ext, ".svg") == 0) {
		return "image/svg+xml";
	}
	if (strcmp(ext, ".png") == 0) {
		return "image/png";
	}
	if ((strcmp(ext, ".jpg") == 0) || (strcmp(ext, ".jpeg") == 0)) {
		return "image/jpeg";
	}
	if (strcmp(ext, ".ico") == 0) {
		return "image/x-icon";
	}

	return "application/octet-stream";
}

static int web_status_build_redirect_location(char *buf, size_t len)
{
	if (CONFIG_POWER_LOGGER_WEB_STATUS_PORT == 80) {
		return snprintk(buf, len, "Location: http://%s/\r\n",
				CONFIG_POWER_LOGGER_WIFI_AP_IP_ADDRESS);
	}

	return snprintk(buf, len, "Location: http://%s:%d/\r\n",
			CONFIG_POWER_LOGGER_WIFI_AP_IP_ADDRESS,
			CONFIG_POWER_LOGGER_WEB_STATUS_PORT);
}

static int web_status_send_redirect(int client_fd, bool head_only)
{
	static const char body[] =
		"<!doctype html><html><body>"
		"<a href=\"/\">Open dashboard</a>"
		"</body></html>\n";
	char location[128];
	int ret;

	ret = web_status_build_redirect_location(location, sizeof(location));
	if ((ret <= 0) || ((size_t)ret >= sizeof(location))) {
		return -ENOMEM;
	}

	return web_status_send_body_response(client_fd, "HTTP/1.1 302 Found",
					     "text/html; charset=utf-8",
					     body, sizeof(body) - 1U, head_only,
					     location);
}

static int web_status_send_status_json(int client_fd, bool head_only)
{
	char body[256];
	int body_len;

	body_len = web_status_build_json(body, sizeof(body));
	if ((body_len <= 0) || ((size_t)body_len >= sizeof(body))) {
		return -ENOMEM;
	}

	return web_status_send_body_response(client_fd, "HTTP/1.1 200 OK",
					     "application/json; charset=utf-8",
					     body, (size_t)body_len, head_only, NULL);
}

#if defined(CONFIG_GDL_MOTION_SOURCE)
static int web_status_send_motion_json(int fd, bool head_only)
{
    struct motion_sample sample;
    char body[MOTION_JSON_MAX];
    k_mutex_lock(&web_status_lock, K_FOREVER);
    bool have = web_status_have_motion;
    sample = web_status_latest_motion;
    k_mutex_unlock(&web_status_lock);
    int len = have ? motion_format_json(body, sizeof(body), &sample) :
              snprintk(body, sizeof(body), "{\"ready\":false}");
    if (len < 0 || (size_t)len >= sizeof(body)) return -ENOMEM;
    return web_status_send_body_response(fd, "HTTP/1.1 200 OK", "application/json", body,
                                         (size_t)len, head_only, NULL);
}
#endif

static int web_status_send_fallback_page(int client_fd, bool head_only)
{
	return web_status_send_body_response(client_fd, "HTTP/1.1 200 OK",
					     "text/html; charset=utf-8",
					     web_status_fallback_page,
					     sizeof(web_status_fallback_page) - 1U,
					     head_only, NULL);
}

static int web_status_build_fs_path(const char *path, char *buf, size_t len)
{
#if !IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS)
	ARG_UNUSED(path);
	ARG_UNUSED(buf);
	ARG_UNUSED(len);
	return -ENOTSUP;
#else
	int ret;

	if ((path == NULL) || (buf == NULL)) {
		return -EINVAL;
	}

	if (web_status_is_root_path(path)) {
		ret = snprintk(buf, len, "%s/index.html",
			       CONFIG_POWER_LOGGER_WEB_STATUS_FS_ROOT);
	} else if (path[strlen(path) - 1U] == '/') {
		ret = snprintk(buf, len, "%s%sindex.html",
			       CONFIG_POWER_LOGGER_WEB_STATUS_FS_ROOT, path);
	} else {
		ret = snprintk(buf, len, "%s%s",
			       CONFIG_POWER_LOGGER_WEB_STATUS_FS_ROOT, path);
	}

	if ((ret <= 0) || ((size_t)ret >= len)) {
		return -ENOMEM;
	}

	return 0;
#endif
}

static int web_status_try_serve_sd_asset(int client_fd, const char *path, bool head_only)
{
#if !IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS)
	ARG_UNUSED(client_fd);
	ARG_UNUSED(path);
	ARG_UNUSED(head_only);
	return -ENOTSUP;
#else
	struct fs_dirent entry;
	struct fs_file_t file;
	char fs_path[256];
	char buf[512];
	const char *content_type;
	int ret;

	ret = web_status_build_fs_path(path, fs_path, sizeof(fs_path));
	if (ret < 0) {
		return ret;
	}

	ret = storage_fs_stat(fs_path, &entry);
	if (ret < 0) {
		return ret;
	}

	if (entry.type != FS_DIR_ENTRY_FILE) {
		return -ENOENT;
	}

	ret = storage_fs_open(&file, fs_path, FS_O_READ);
	if (ret < 0) {
		return ret;
	}

	content_type = web_status_content_type_for_path(fs_path);
	ret = web_status_send_headers(client_fd, "HTTP/1.1 200 OK",
				      content_type, entry.size, NULL);
	if (ret < 0 || head_only) {
		(void)storage_fs_close(&file);
		return ret;
	}

	while (true) {
		ssize_t read_len = storage_fs_read(&file, buf, sizeof(buf));

		if (read_len < 0) {
			storage_fs_note_error((int)read_len);
			(void)storage_fs_close(&file);
			return (int)read_len;
		}

		if (read_len == 0) {
			break;
		}

		ret = web_status_send_all(client_fd, buf, (size_t)read_len);
		if (ret < 0) {
			(void)storage_fs_close(&file);
			return ret;
		}
	}

	ret = storage_fs_close(&file);
	return ret;
#endif
}

#if WEB_HAS_STORAGE
static int web_status_serve_log_file(int client_fd, const char *filename, bool head_only)
{
	struct fs_dirent entry;
	struct fs_file_t file;
	char fs_path[256];
	char buf[512];
	const char *content_type;
	int ret;

	if ((strchr(filename, '/') != NULL) || (strchr(filename, '\\') != NULL)) {
		return -EINVAL;
	}

	snprintk(fs_path, sizeof(fs_path), "/SD:/%s", filename);

	ret = storage_fs_stat(fs_path, &entry);
	if (ret < 0) {
		return ret;
	}

	if (entry.type != FS_DIR_ENTRY_FILE) {
		return -ENOENT;
	}

	ret = storage_fs_open(&file, fs_path, FS_O_READ);
	if (ret < 0) {
		return ret;
	}

	content_type = web_status_content_type_for_path(fs_path);
	ret = web_status_send_headers(client_fd, "HTTP/1.1 200 OK",
				      content_type, entry.size, NULL);
	if (ret < 0 || head_only) {
		(void)storage_fs_close(&file);
		return ret;
	}

	while (true) {
		ssize_t read_len = storage_fs_read(&file, buf, sizeof(buf));

		if (read_len < 0) {
			storage_fs_note_error((int)read_len);
			(void)storage_fs_close(&file);
			return (int)read_len;
		}

		if (read_len == 0) {
			break;
		}

		ret = web_status_send_all(client_fd, buf, (size_t)read_len);
		if (ret < 0) {
			(void)storage_fs_close(&file);
			return ret;
		}
	}

	ret = storage_fs_close(&file);
	return ret;
}

static int web_status_send_logs_list(int client_fd)
{
	struct fs_dir_t dirp;
	struct fs_dirent entry;
	char buf[256];
	int ret;

	fs_dir_t_init(&dirp);
	ret = storage_fs_opendir(&dirp, "/SD:");
	if (ret < 0) {
		return web_status_send_body_response(client_fd, "HTTP/1.1 500 Error", "application/json", "[]", 2, false, NULL);
	}

	const char headers[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n[";
	ret = web_status_send_all(client_fd, headers, sizeof(headers) - 1);
	if (ret < 0) { storage_fs_closedir(&dirp); return ret; }

	bool first = true;
	while (storage_fs_readdir(&dirp, &entry) == 0 && entry.name[0] != 0) {
		if (entry.type == FS_DIR_ENTRY_FILE && (strncmp(entry.name, "log_", 4) == 0 || strncmp(entry.name, "motion_", 7) == 0) && strstr(entry.name, ".csv") != NULL) {
			int len = snprintk(buf, sizeof(buf), "%s{\"name\":\"%s\",\"size\":%lu}", first ? "" : ",", entry.name, (unsigned long)entry.size);
			first = false;
			web_status_send_all(client_fd, buf, len);
		}
	}
	storage_fs_closedir(&dirp);

	web_status_send_all(client_fd, "]", 1);
	return 0;
}

#endif

static bool casecmp_prefix(const char *str, const char *prefix)
{
	while (*prefix) {
		char c1 = *str++;
		char c2 = *prefix++;
		if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
		if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
		if (c1 != c2) return false;
	}
	return true;
}

static const char *find_content_length(const char *buf)
{
	const char *p = buf;
	while (p && *p) {
		if (casecmp_prefix(p, "Content-Length:")) {
			return p;
		}
		p = strchr(p, '\n');
		if (p) {
			p++;
		}
	}
	return NULL;
}

typedef int (*write_cb_t)(void *ctx, const void *data, size_t len, bool flush);

static int web_status_process_upload_body(int client_fd, const char *initial_buf,
					  ssize_t initial_received, write_cb_t write_cb, void *ctx)
{
	const char *body_start = strstr(initial_buf, "\r\n\r\n");
	if (body_start == NULL) {
		return -EINVAL;
	}
	body_start += 4;

	const char *cl_ptr = find_content_length(initial_buf);
	if (cl_ptr == NULL) {
		return -EINVAL;
	}

	size_t content_length = (size_t)strtoul(cl_ptr + 15, NULL, 10);
	size_t initial_body_len = 0;
	if (initial_received > (body_start - initial_buf)) {
		initial_body_len = initial_received - (body_start - initial_buf);
	}

	size_t written_total = 0;
	int ret = 0;

	atomic_set(&power_logger_sinks_suspended, 1);

	if (initial_body_len > 0) {
		bool flush = (written_total + initial_body_len == content_length);
		ret = write_cb(ctx, body_start, initial_body_len, flush);
		if (ret < 0) {
			atomic_set(&power_logger_sinks_suspended, 0);
			return ret;
		}
		written_total += initial_body_len;
	}

	char buf[512];
	while (written_total < content_length) {
		size_t to_read = sizeof(buf);
		if (content_length - written_total < to_read) {
			to_read = content_length - written_total;
		}

		ssize_t r = zsock_recv(client_fd, buf, to_read, 0);
		if (r <= 0) {
			ret = (r == 0) ? -ECONNRESET : -errno;
			break;
		}

		bool flush = (written_total + r == content_length);
		ret = write_cb(ctx, buf, r, flush);
		if (ret < 0) {
			break;
		}
		written_total += r;
	}

	atomic_set(&power_logger_sinks_suspended, 0);

	if (ret < 0) {
		return ret;
	}

	const char response[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nOK";
	return web_status_send_all(client_fd, response, sizeof(response) - 1);
}

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS)
static int fs_write_cb(void *ctx, const void *data, size_t len, bool flush)
{
	struct fs_file_t *file = ctx;
	ARG_UNUSED(flush);

	ssize_t w = storage_fs_write(file, data, len);
	if (w < 0) {
		return (int)w;
	}
	return ((size_t)w == len) ? 0 : -EIO;
}

#endif

static int web_status_handle_upload(int client_fd, const char *initial_buf,
				    ssize_t initial_received, const char *filename)
{
#if !IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS)
	ARG_UNUSED(client_fd);
	ARG_UNUSED(initial_buf);
	ARG_UNUSED(initial_received);
	ARG_UNUSED(filename);
	return -ENOTSUP;
#else
	struct fs_file_t file;
	char fs_path[256];
	char target_path[128];
	int ret;

	if ((filename == NULL) || (filename[0] == '\0')) {
		return -EINVAL;
	}

	(void)snprintk(target_path, sizeof(target_path), "/%s", filename);

	ret = web_status_build_fs_path(target_path, fs_path, sizeof(fs_path));
	if (ret < 0) {
		return ret;
	}

	/* Ensure the directory exists (ignore error if it already exists) */
	(void)fs_mkdir(CONFIG_POWER_LOGGER_WEB_STATUS_FS_ROOT);

	ret = storage_fs_open(&file, fs_path, FS_O_CREATE | FS_O_WRITE);
	if (ret < 0) {
		atomic_set(&power_logger_sinks_suspended, 0);
		return ret;
	}

	ret = web_status_process_upload_body(client_fd, initial_buf, initial_received,
					     fs_write_cb, &file);

	(void)storage_fs_close(&file);
	atomic_set(&power_logger_sinks_suspended, 0);
	return ret;
#endif
}

#if IS_ENABLED(CONFIG_IMG_MANAGER)
static int flash_write_cb(void *ctx, const void *data, size_t len, bool flush)
{
	struct flash_img_context *f_ctx = ctx;
	return flash_img_buffered_write(f_ctx, data, len, flush);
}

static int web_status_handle_firmware_upload(int client_fd, const char *initial_buf,
					     ssize_t initial_received)
{
	struct flash_img_context ctx;
	int ret;

	ret = flash_img_init(&ctx);
	if (ret < 0) {
		return ret;
	}

	ret = web_status_process_upload_body(client_fd, initial_buf, initial_received,
					     flash_write_cb, &ctx);
	if (ret == 0) {
		boot_request_upgrade(BOOT_UPGRADE_TEST);
		sys_reboot(SYS_REBOOT_COLD);
	}

	return ret;
}
#endif

static int web_status_handle_client(int client_fd)
{
	char request[4096];
	struct web_request parsed;
	int ret;
	ssize_t received = 0;

	while (received < sizeof(request) - 1) {
		ssize_t r = zsock_recv(client_fd, request + received, sizeof(request) - 1 - received, 0);
		if (r < 0) {
			if (received > 0) break;
			return -errno;
		}
		if (r == 0) {
			if (received > 0) break;
			return -ECONNRESET;
		}
		received += r;
		request[received] = '\0';
		if (strstr(request, "\r\n\r\n") != NULL) {
			break;
		}
	}

	ret = web_status_parse_request(request, &parsed);
	if (ret == -ENOTSUP) {
		static const char body[] = "Method Not Allowed\n";

		return web_status_send_body_response(client_fd,
						     "HTTP/1.1 405 Method Not Allowed",
						     "text/plain; charset=utf-8",
						     body, sizeof(body) - 1U, false, NULL);
	}
	if (ret < 0) {
		return web_status_send_redirect(client_fd, false);
	}

	if (parsed.is_post) {
		if (strncmp(parsed.path, "/upload/", 8) == 0) {
			return web_status_handle_upload(client_fd, request, received, parsed.path + 8);
		} else if (strcmp(parsed.path, "/upload") == 0) {
			return web_status_handle_upload(client_fd, request, received, "index.html");
		} else if (strcmp(parsed.path, "/api/calibrate") == 0) {
#if defined(CONFIG_GDL_POWER_SOURCE)
            power_logger_request_calibration();
			return web_status_send_body_response(client_fd,
							     "HTTP/1.1 200 OK",
							     "application/json",
							     "{\"status\":\"ok\"}", 15, false, NULL);
#else
            static const char disabled[] = "{\"error\":\"power source disabled\"}";
            return web_status_send_body_response(client_fd, "HTTP/1.1 404 Not Found", "application/json",
                                                 disabled, sizeof(disabled) - 1, false, NULL);
#endif
		}
#if IS_ENABLED(CONFIG_IMG_MANAGER)
		if ((strcmp(parsed.path, "/firmware") == 0) ||
		    (strcmp(parsed.path, "/api/firmware") == 0)) {
			return web_status_handle_firmware_upload(client_fd, request, received);
		}
#endif
		return web_status_send_redirect(client_fd, false);
	}

	if (parsed.is_delete) {
#if WEB_HAS_STORAGE
		if (strncmp(parsed.path, "/api/logs/", 10) == 0) {
			char path[256];
			if (strchr(parsed.path + 10, '/') != NULL || strchr(parsed.path + 10, '\\') != NULL) {
				return web_status_send_redirect(client_fd, false);
			}
			snprintk(path, sizeof(path), "/SD:/%s", parsed.path + 10);
			fs_unlink(path);
			return web_status_send_body_response(client_fd, "HTTP/1.1 200 OK", "application/json", "{\"status\":\"ok\"}", 15, false, NULL);
		}
#endif
        return web_status_send_redirect(client_fd, false);
    }
#if defined(CONFIG_GDL_MOTION_SOURCE)
    if (strcmp(parsed.path, "/api/motion") == 0) {
        return web_status_send_motion_json(client_fd, parsed.head_only);
    }
#endif

	if ((strcmp(parsed.path, "/status.json") == 0) ||
	    (strcmp(parsed.path, "/api/status") == 0)) {
		return web_status_send_status_json(client_fd, parsed.head_only);
	}

	#if WEB_HAS_STORAGE
	if (strcmp(parsed.path, "/api/logs") == 0) {
		return web_status_send_logs_list(client_fd);
	}

	if (strncmp(parsed.path, "/logs/", 6) == 0) {
		return web_status_serve_log_file(client_fd, parsed.path + 6, parsed.head_only);
	}

	#endif
	if (web_status_is_probe_path(parsed.path)) {
		return web_status_send_redirect(client_fd, parsed.head_only);
	}

	ret = web_status_try_serve_sd_asset(client_fd, parsed.path, parsed.head_only);
	if (ret == 0) {
		return 0;
	}

	if (web_status_is_root_path(parsed.path)) {
		return web_status_send_fallback_page(client_fd, parsed.head_only);
	}

	return web_status_send_redirect(client_fd, parsed.head_only);
}

static void web_status_thread_entry(void *arg1, void *arg2, void *arg3)
{
	int server_fd = -1;

	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	while (true) {
		struct sockaddr_in addr = { 0 };
		int client_fd;
		int ret;
		int opt = 1;

		ret = wifi_ap_start();
		if (ret < 0) {
			LOG_WRN("Wi-Fi AP start failed: %d", ret);
			k_sleep(K_SECONDS(2));
			continue;
		}

		server_fd = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (server_fd < 0) {
			LOG_ERR("HTTP socket create failed: %d", errno);
			k_sleep(K_SECONDS(2));
			continue;
		}

		(void)zsock_setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt,
				       sizeof(opt));

		addr.sin_family = AF_INET;
		addr.sin_port = htons(CONFIG_POWER_LOGGER_WEB_STATUS_PORT);
		addr.sin_addr.s_addr = htonl(INADDR_ANY);

		ret = zsock_bind(server_fd, (struct sockaddr *)&addr, sizeof(addr));
		if (ret < 0) {
			LOG_ERR("HTTP bind failed: %d", errno);
			(void)zsock_close(server_fd);
			k_sleep(K_SECONDS(2));
			continue;
		}

		ret = zsock_listen(server_fd, 4);
		if (ret < 0) {
			LOG_ERR("HTTP listen failed: %d", errno);
			(void)zsock_close(server_fd);
			k_sleep(K_SECONDS(2));
			continue;
		}

		LOG_INF("Web status server listening on port %d",
			CONFIG_POWER_LOGGER_WEB_STATUS_PORT);

		while (true) {
			client_fd = zsock_accept(server_fd, NULL, NULL);
			if (client_fd < 0) {
				LOG_WRN("HTTP accept failed: %d", errno);
				break;
			}

			ret = web_status_handle_client(client_fd);
			if (ret < 0) {
				LOG_WRN("HTTP client handling failed: %d", ret);
			}

			(void)zsock_close(client_fd);
		}

		(void)zsock_close(server_fd);
		k_sleep(K_SECONDS(2));
	}
}

int web_status_init(void)
{
	int ret;

	k_mutex_init(&web_status_lock);

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS)
	ret = storage_fs_init();
	if (ret < 0) {
		return ret;
	}
#endif

#if IS_ENABLED(CONFIG_POWER_LOGGER_WEB_STATUS_CAPTIVE_DNS)
	ret = captive_dns_init();
	if (ret < 0) {
		return ret;
	}
#endif

	if (!web_status_started) {
		k_thread_create(&web_status_thread_data, web_status_thread_stack,
				K_THREAD_STACK_SIZEOF(web_status_thread_stack),
				web_status_thread_entry, NULL, NULL, NULL,
				WEB_STATUS_THREAD_PRIORITY, 0, K_NO_WAIT);
		web_status_started = true;
	}

	return 0;
}

int web_status_update(const struct power_sample *sample)
{
	if (sample == NULL) {
		return -EINVAL;
	}

	k_mutex_lock(&web_status_lock, K_FOREVER);
	web_status_latest_sample = *sample;
	web_status_have_sample = true;
	k_mutex_unlock(&web_status_lock);

	return 0;
}

#if defined(CONFIG_GDL_MOTION_SOURCE)
int web_status_update_motion(const struct motion_sample *sample)
{
    if (!sample) return -EINVAL;
    k_mutex_lock(&web_status_lock, K_FOREVER);
    web_status_latest_motion = *sample;
    web_status_have_motion = true;
    k_mutex_unlock(&web_status_lock);
    return 0;
}
#endif
int web_status_flush(void)
{
	return 0;
}

#else

int web_status_init(void)
{
	return -ENOTSUP;
}

int web_status_update(const struct power_sample *sample)
{
	ARG_UNUSED(sample);
	return -ENOTSUP;
}

int web_status_flush(void)
{
	return -ENOTSUP;
}

#endif
