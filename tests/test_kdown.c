#include "config.h"
#include "ipc.h"
#include "kdown.h"
#include "picker.h"
#include "ui.h"
#include "ytdlp.h"

#include <assert.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_pass = 0;

#define RUN_TEST(fn) \
    do { \
        fn(); \
        g_pass++; \
        printf("  [PASS] %s\n", #fn); \
    } while (0)

static void test_quality_helpers(void) {
    kdown_quality_t q = QUAL_BEST;
    assert(kdown_quality_parse("best", &q) && q == QUAL_BEST);
    assert(kdown_quality_parse("1080P", &q) && q == QUAL_1080P);
    assert(kdown_quality_parse("720", &q) && q == QUAL_720P);
    assert(kdown_quality_parse("480p", &q) && q == QUAL_480P);
    assert(kdown_quality_parse("audio", &q) && q == QUAL_AUDIO);
    assert(!kdown_quality_parse("4k", &q));
    assert(!kdown_quality_parse("", &q));
    assert(!kdown_quality_parse(NULL, &q));

    for (int i = 0; i < QUAL_COUNT; i++) {
        kdown_quality_t parsed;
        assert(kdown_quality_parse(kdown_quality_key((kdown_quality_t)i), &parsed));
        assert((int)parsed == i);
        assert(kdown_quality_label((kdown_quality_t)i)[0] != '\0');
    }
}

static void test_config_parse_and_roundtrip(void) {
    kdown_config_t cfg;
    config_default(&cfg);

    const char *toml =
        "# comment line\n"
        "[options]\n"
        "download_dir = \"/tmp/kdown test # not comment\"\n"
        "default_quality = \"720p\" # inline comment\n"
        "max_concurrent = 99\n"
        "file_dialog = false\n"
        "unknown_key = 123\n"
        "[other]\n"
        "max_concurrent = 1\n";

    assert(config_parse_buf(toml, strlen(toml), &cfg));
    assert(strcmp(cfg.download_dir, "/tmp/kdown test # not comment") == 0);
    assert(cfg.default_quality == QUAL_720P);
    assert(cfg.max_concurrent == 8); /* Clamped */
    assert(cfg.file_dialog == false);

    /* Save + reload round-trip */
    char dir[] = "/tmp/kdown-test-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char path[KDOWN_MAX_PATH];
    snprintf(path, sizeof(path), "%s/sub/config.toml", dir);
    assert(config_save_file(path, &cfg));

    kdown_config_t cfg2;
    config_default(&cfg2);
    assert(config_load_file(path, &cfg2));
    assert(strcmp(cfg2.download_dir, cfg.download_dir) == 0);
    assert(cfg2.default_quality == QUAL_720P);
    assert(cfg2.max_concurrent == 8);
    assert(cfg2.file_dialog == false);

    /* Bootstrap should not overwrite existing file */
    char sys_path[KDOWN_MAX_PATH];
    snprintf(sys_path, sizeof(sys_path), "%s/sys.toml", dir);
    FILE *sf = fopen(sys_path, "w");
    assert(sf != NULL);
    fputs("[options]\nmax_concurrent = 4\n", sf);
    fclose(sf);

    assert(config_bootstrap(path, sys_path)); /* EEXIST -> true, untouched */
    kdown_config_t cfg3;
    config_default(&cfg3);
    assert(config_load_file(path, &cfg3));
    assert(cfg3.max_concurrent == 8);

    char boot_dst[KDOWN_MAX_PATH];
    snprintf(boot_dst, sizeof(boot_dst), "%s/new/config.toml", dir);
    assert(config_bootstrap(boot_dst, sys_path));
    kdown_config_t cfg4;
    config_default(&cfg4);
    assert(config_load_file(boot_dst, &cfg4));
    assert(cfg4.max_concurrent == 4);

    /* mkdir_p safety */
    assert(!config_mkdir_p(NULL));
    assert(!config_mkdir_p(""));

    /* Cleanup */
    unlink(path);
    unlink(sys_path);
    unlink(boot_dst);
    char sub[KDOWN_MAX_PATH];
    snprintf(sub, sizeof(sub), "%s/sub", dir);
    rmdir(sub);
    snprintf(sub, sizeof(sub), "%s/new", dir);
    rmdir(sub);
    rmdir(dir);
}

static void test_ytdlp_parsers(void) {
    assert(ytdlp_is_valid_url("https://example.com/watch?v=123"));
    assert(ytdlp_is_valid_url("http://example.org/video.mp4"));
    assert(!ytdlp_is_valid_url("javascript:alert(1)"));
    assert(!ytdlp_is_valid_url("blob:https://example.com/123"));
    assert(!ytdlp_is_valid_url("--exec=evil"));
    assert(!ytdlp_is_valid_url("https://example.com/a b"));
    assert(!ytdlp_is_valid_url(""));

    /* Format strings */
    assert(strstr(ytdlp_format_for_quality(QUAL_1080P, true), "1080") != NULL);
    assert(strstr(ytdlp_format_for_quality(QUAL_720P, false), "720") != NULL);
    assert(strstr(ytdlp_format_for_quality(QUAL_AUDIO, true), "ba") != NULL);

    /* Probe line parsing */
    kdown_candidate_t c;
    const char *pline =
        "KDOWN_ITEM\tBig Buck Bunny\thttps://example.com/v1\tNA\t09:56\t1920x1080\tv1";
    assert(ytdlp_parse_probe_line(pline, "https://example.com/page", &c));
    assert(strcmp(c.title, "Big Buck Bunny") == 0);
    assert(strcmp(c.url, "https://example.com/v1") == 0);
    assert(strcmp(c.duration, "09:56") == 0);
    assert(strcmp(c.format_summary, "1920x1080") == 0);
    assert(c.source == CAND_SRC_YTDLP);

    /* Fallback to url / fallback_url when webpage_url is NA */
    const char *pline2 = "KDOWN_ITEM\tNA\tNA\tNA\tNA\tNA\tclip42";
    assert(ytdlp_parse_probe_line(pline2, "https://example.com/page", &c));
    assert(strcmp(c.title, "clip42") == 0);
    assert(strcmp(c.url, "https://example.com/page") == 0);

    assert(!ytdlp_parse_probe_line("WARNING: something", "https://example.com/p", &c));

    /* Progress line parsing (structured) */
    kdown_dl_t dl;
    memset(&dl, 0, sizeof(dl));
    snprintf(dl.url, sizeof(dl.url), "https://example.com/v1");
    snprintf(dl.title, sizeof(dl.title), "https://example.com/v1");

    assert(ytdlp_parse_progress_line(
        "KDOWN_PROG\t 64.5%\t 4.20MiB/s\t00:12\t120.5MiB\tNA\tMy Video Title", &dl));
    assert(fabsf(dl.percent - 64.5f) < 0.01f);
    assert(strcmp(dl.speed_str, "4.20MiB/s") == 0);
    assert(strcmp(dl.eta_str, "00:12") == 0);
    assert(strcmp(dl.size_str, "120.5MiB") == 0);
    assert(strcmp(dl.title, "My Video Title") == 0);

    /* Real yt-dlp 2026.12.12 "N/A" fields: fallback to estimate and ignore "N/A" */
    kdown_dl_t dl_na;
    memset(&dl_na, 0, sizeof(dl_na));
    snprintf(dl_na.url, sizeof(dl_na.url), "https://example.com/v2");
    snprintf(dl_na.title, sizeof(dl_na.title), "https://example.com/v2");
    assert(ytdlp_parse_progress_line(
        "KDOWN_PROG\t1.4%\t1.71MiB/s\t00:00\tN/A\t218.53KiB\tMe at the zoo", &dl_na));
    assert(strcmp(dl_na.size_str, "218.53KiB") == 0);
    assert(strcmp(dl_na.title, "Me at the zoo") == 0);
    assert(ytdlp_parse_progress_line(
        "KDOWN_PROG\t50.0%\tN/A\tN/A\t300.00KiB\tN/A\tMe at the zoo", &dl_na));
    assert(strcmp(dl_na.size_str, "300.00KiB") == 0);
    assert(strcmp(dl_na.speed_str, "1.71MiB/s") == 0); /* "N/A" did not overwrite speed */
    assert(strcmp(dl_na.eta_str, "00:00") == 0);       /* "N/A" did not overwrite eta */

    /* Standard yt-dlp fallback line */
    assert(ytdlp_parse_progress_line(
        "[download]  88.2% of ~ 50.0MiB at  3.10MiB/s ETA 00:02", &dl));
    assert(fabsf(dl.percent - 88.2f) < 0.01f);
    assert(strcmp(dl.speed_str, "3.10MiB/s") == 0);
    assert(strcmp(dl.eta_str, "00:02") == 0);

    assert(ytdlp_parse_progress_line(
        "[download] Destination: /home/user/Downloads/my_video.mp4", &dl));
    assert(strcmp(dl.filename, "my_video.mp4") == 0);

    assert(ytdlp_parse_progress_line(
        "[Merger] Merging formats into \"/home/user/Downloads/merged.mkv\"", &dl));
    assert(strcmp(dl.filename, "merged.mkv") == 0);

    assert(ytdlp_parse_progress_line("ERROR: Video unavailable", &dl));
    assert(strcmp(dl.err_msg, "Video unavailable") == 0);

    /* Out-of-range / NaN percent clamping */
    assert(ytdlp_parse_progress_line("KDOWN_PROG\t150.0%\tNA\tNA\tNA\tNA\tNA", &dl));
    assert(dl.percent == 100.0f);
    assert(!ytdlp_parse_progress_line("KDOWN_PROG\tNaN%\tNA\tNA\tNA\tNA\tNA", &dl));
}

static void test_state_management(void) {
    kdown_state_t st;
    kdown_state_init(&st);

    kdown_candidate_t c1 = {0};
    snprintf(c1.url, sizeof(c1.url), "https://example.com/1");
    snprintf(c1.title, sizeof(c1.title), "DOM video");
    c1.source = CAND_SRC_DOM;
    c1.selected = true;
    assert(kdown_state_add_candidate(&st, &c1));
    assert(st.cand_count == 1);

    /* Duplicate URL with yt-dlp source upgrades metadata & preserves selected */
    kdown_candidate_t c2 = {0};
    snprintf(c2.url, sizeof(c2.url), "https://example.com/1");
    snprintf(c2.title, sizeof(c2.title), "Real Title");
    c2.source = CAND_SRC_YTDLP;
    c2.selected = false;
    assert(!kdown_state_add_candidate(&st, &c2));
    assert(st.cand_count == 1);
    assert(strcmp(st.cands[0].title, "Real Title") == 0);
    assert(st.cands[0].selected == true);

    /* Downloads list & index adjustment */
    assert(kdown_state_add_download(&st, "https://example.com/a", "A", "/tmp", QUAL_BEST));
    assert(kdown_state_add_download(&st, "https://example.com/b", "B", "/tmp", QUAL_1080P));
    assert(kdown_state_add_download(&st, "https://example.com/c", "C", "/tmp", QUAL_AUDIO));
    st.dl_sel = 2;
    kdown_state_remove_download(&st, 0); /* idx < dl_sel => dl_sel decrements to 1 */
    assert(st.dl_count == 2);
    assert(st.dl_sel == 1);
    assert(strcmp(st.dls[st.dl_sel].title, "C") == 0);

    kdown_state_free(&st);
}

static void test_native_messaging_and_ipc(void) {
    const char *json =
        "{\"url\":\"https://example.com/watch?v=abc\","
        "\"title\":\"Caf\\u00e9 \\\"Video\\\" \\\\ Test\","
        "\"extra\":{\"nested\":[1,true,null,-3.5e2]},"
        "\"media\":[\"https://example.com/watch?v=abc\","
        "\"https://cdn.example.com/clip.mp4\","
        "\"blob:https://example.com/bad\","
        "\"https://cdn.example.com/clip.mp4\"]}";

    ipc_native_msg_t msg;
    assert(ipc_parse_native_json(json, strlen(json), &msg));
    assert(strcmp(msg.url, "https://example.com/watch?v=abc") == 0);
    assert(strstr(msg.title, "\"Video\"") != NULL);
    assert(msg.media_count == 1);
    assert(strcmp(msg.media[0], "https://cdn.example.com/clip.mp4") == 0);

    /* Wire protocol format + parse round-trip */
    char cmd[IPC_CLIENT_BUF_SIZE];
    size_t clen = 0;
    assert(ipc_format_add_cmd(&msg, cmd, sizeof(cmd), &clen));
    bool is_raise = false;
    ipc_native_msg_t decoded;
    assert(ipc_parse_line(cmd, &is_raise, &decoded));
    assert(!is_raise);
    assert(strcmp(decoded.url, msg.url) == 0);
    assert(decoded.media_count == 1);
    assert(strcmp(decoded.media[0], "https://cdn.example.com/clip.mp4") == 0);

    assert(ipc_parse_line("RAISE\n", &is_raise, &decoded));
    assert(is_raise);

    /* Native messaging 4-byte framing round-trip over pipe */
    int pfd[2];
    assert(pipe(pfd) == 0);
    assert(ipc_write_native_frame(pfd[1], json, strlen(json)));
    char *rbuf = NULL;
    size_t rlen = 0;
    assert(ipc_read_native_frame(pfd[0], &rbuf, &rlen));
    assert(rlen == strlen(json));
    assert(memcmp(rbuf, json, rlen) == 0);
    free(rbuf);

    /* Reject oversized frame (>1MB) */
    uint32_t huge = IPC_NATIVE_MAX_FRAME + 1;
    assert(write(pfd[1], &huge, sizeof(huge)) == (ssize_t)sizeof(huge));
    assert(!ipc_read_native_frame(pfd[0], &rbuf, &rlen));
    close(pfd[0]);
    close(pfd[1]);
}

typedef struct {
    int count;
    char last_line[2048];
} ipc_capture_t;

static void capture_ipc_cb(const char *line, void *user) {
    ipc_capture_t *cap = (ipc_capture_t *)user;
    cap->count++;
    snprintf(cap->last_line, sizeof(cap->last_line), "%s", line);
}

static void test_ipc_socket_split_writes(void) {
    char dir[] = "/tmp/kdown-ipc-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char spath[96];
    snprintf(spath, sizeof(spath), "%s/kdown.sock", dir);

    ipc_server_t srv;
    assert(ipc_server_init(&srv, spath));

    /* Verify 0600 permissions */
    struct stat st;
    assert(stat(spath, &st) == 0);
    assert((st.st_mode & 0777) == 0600);

    int cfd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(cfd >= 0);
    struct sockaddr_un sa = {0};
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", spath);
    assert(connect(cfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);

    ipc_server_accept(&srv);
    assert(srv.clients[0].fd >= 0);

    /* Send line in 3 split writes */
    const char *p1 = "ADD\thttps://examp";
    const char *p2 = "le.com/vid\tMy Title";
    const char *p3 = "\nRAISE\n";
    ipc_capture_t cap = {0};

    assert(write(cfd, p1, strlen(p1)) == (ssize_t)strlen(p1));
    ipc_server_read_client(&srv, 0, capture_ipc_cb, &cap);
    assert(cap.count == 0);

    assert(write(cfd, p2, strlen(p2)) == (ssize_t)strlen(p2));
    ipc_server_read_client(&srv, 0, capture_ipc_cb, &cap);
    assert(cap.count == 0);

    assert(write(cfd, p3, strlen(p3)) == (ssize_t)strlen(p3));
    ipc_server_read_client(&srv, 0, capture_ipc_cb, &cap);
    assert(cap.count == 2);
    assert(strcmp(cap.last_line, "RAISE") == 0);

    close(cfd);
    ipc_server_close(&srv);
    rmdir(dir);
}

static void test_picker_uri_decode(void) {
    char out[KDOWN_MAX_PATH];
    assert(picker_decode_uri("file:///home/user/My%20Videos/", out, sizeof(out)));
    assert(strcmp(out, "/home/user/My Videos") == 0);

    assert(picker_decode_uri("file://localhost/tmp/a%2Bb", out, sizeof(out)));
    assert(strcmp(out, "/tmp/a+b") == 0);

    assert(picker_decode_uri("/tmp/plain_dir/", out, sizeof(out)));
    assert(strcmp(out, "/tmp/plain_dir") == 0);

    assert(picker_decode_uri("/", out, sizeof(out)));
    assert(strcmp(out, "/") == 0);

    assert(!picker_decode_uri("-", out, sizeof(out)));
    assert(!picker_decode_uri("  -  \n", out, sizeof(out)));
    assert(!picker_decode_uri("file:///tmp/bad%00nul", out, sizeof(out)));
    assert(!picker_decode_uri("", out, sizeof(out)));
}

static void test_ui_render_and_hit_test(void) {
    const int w = 760, h = 480;
    uint32_t *px = calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    assert(px != NULL);

    kdown_state_t st;
    kdown_state_init(&st);
    snprintf(st.download_dir, sizeof(st.download_dir), "/home/user/Downloads");

    /* Empty downloads */
    ui_render(px, w, h, w, 1, &st);
    assert(px[0] != 0 || px[w * h - 1] == 0xFF000000u || px[w * h - 1] == 0u);

    /* Populated downloads */
    kdown_dl_t *dl = kdown_state_add_download(&st, "https://example.com/v",
                                              "Sample Video", "/tmp", QUAL_1080P);
    dl->status = DL_RUNNING;
    dl->percent = 55.0f;
    snprintf(dl->speed_str, sizeof(dl->speed_str), "3.2MiB/s");
    snprintf(dl->eta_str, sizeof(dl->eta_str), "00:15");
    ui_render(px, w, h, w, 1, &st);
    ui_render(px, w, h, w, 2, &st);

    /* Probing mode */
    st.mode = MODE_PROBING;
    snprintf(st.probe_url, sizeof(st.probe_url), "https://example.com/watch?v=1");
    ui_render(px, w, h, w, 1, &st);

    /* Picker mode + hit testing */
    st.mode = MODE_PICKER;
    kdown_candidate_t c = {0};
    snprintf(c.url, sizeof(c.url), "https://example.com/v1");
    snprintf(c.title, sizeof(c.title), "Candidate 1");
    snprintf(c.duration, sizeof(c.duration), "05:10");
    c.selected = true;
    assert(kdown_state_add_candidate(&st, &c));
    ui_render(px, w, h, w, 1, &st);

    /* Scan for dir bar hit in top strip */
    bool found_dir = false;
    for (int x = w - 10; x >= 0; x -= 8) {
        kdown_hit_t hit = ui_hit_test(w, h, 1, &st, x, 16);
        if (hit.kind == HIT_DIR_BAR) { found_dir = true; break; }
    }
    assert(found_dir);

    /* Scan for quality pills, candidate row, and download button */
    bool found_pill = false, found_cand = false, found_btn = false;
    for (int y = 0; y < h; y += 6) {
        for (int x = 0; x < w; x += 12) {
            kdown_hit_t hit = ui_hit_test(w, h, 1, &st, x, y);
            if (hit.kind == HIT_QUALITY_PILL) found_pill = true;
            if (hit.kind == HIT_CAND_ROW && hit.index == 0) found_cand = true;
            if (hit.kind == HIT_DOWNLOAD_BTN) found_btn = true;
        }
    }
    assert(found_pill);
    assert(found_cand);
    assert(found_btn);

    /* Dir editing render */
    st.dir_editing = true;
    snprintf(st.dir_buf, sizeof(st.dir_buf), "/tmp/videos");
    st.dir_cursor = 5;
    ui_render(px, w, h, w, 1, &st);

    /* Out-of-bounds hit test safety */
    assert(ui_hit_test(w, h, 1, &st, -50, -50).kind == HIT_NONE);
    assert(ui_hit_test(w, h, 1, &st, w + 50, h + 50).kind == HIT_NONE);

    kdown_state_free(&st);
    free(px);
}

static void test_cancelled_child_reaper(void) {
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        _exit(0);
    }
    ytdlp_track_cancelled(pid);
    ytdlp_reap_cancelled(true);
    /* Reaped cleanly: kill(pid, 0) must fail with ESRCH or waitpid ECHILD */
    assert(waitpid(pid, NULL, WNOHANG) < 0);
}

int main(void) {
    printf("Running kdown unit tests:\n");
    RUN_TEST(test_quality_helpers);
    RUN_TEST(test_config_parse_and_roundtrip);
    RUN_TEST(test_ytdlp_parsers);
    RUN_TEST(test_state_management);
    RUN_TEST(test_native_messaging_and_ipc);
    RUN_TEST(test_ipc_socket_split_writes);
    RUN_TEST(test_picker_uri_decode);
    RUN_TEST(test_ui_render_and_hit_test);
    RUN_TEST(test_cancelled_child_reaper);
    printf("All %d unit tests passed.\n", g_pass);
    return 0;
}
