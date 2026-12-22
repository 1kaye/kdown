#include "config.h"
#include "dl.h"
#include "ipc.h"
#include "kbit.h"
#include "kdown.h"
#include "rules.h"
#include "tor.h"
#include "ui.h"
#include "ytdlp.h"

#include <arpa/inet.h>
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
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

static void test_quality_and_enum_helpers(void) {
    kdown_quality_t q = QUAL_BEST;
    assert(kdown_quality_parse("best", &q) && q == QUAL_BEST);
    assert(kdown_quality_parse("4k", &q) && q == QUAL_2160P);
    assert(kdown_quality_parse("2160p", &q) && q == QUAL_2160P);
    assert(kdown_quality_parse("1440", &q) && q == QUAL_1440P);
    assert(kdown_quality_parse("1080P", &q) && q == QUAL_1080P);
    assert(kdown_quality_parse("720", &q) && q == QUAL_720P);
    assert(kdown_quality_parse("480p", &q) && q == QUAL_480P);
    assert(kdown_quality_parse("audio", &q) && q == QUAL_AUDIO);
    assert(!kdown_quality_parse("8k", &q));
    assert(!kdown_quality_parse("", &q));
    assert(!kdown_quality_parse(NULL, &q));

    for (int i = 0; i < QUAL_COUNT; i++) {
        kdown_quality_t parsed;
        assert(kdown_quality_parse(kdown_quality_key((kdown_quality_t)i), &parsed));
        assert((int)parsed == i);
        assert(kdown_quality_label((kdown_quality_t)i)[0] != '\0');
    }

    for (int i = 0; i < CAT_COUNT; i++) {
        kdown_cat_t cat;
        assert(kdown_cat_parse(kdown_cat_key((kdown_cat_t)i), &cat));
        assert((int)cat == i);
        assert(kdown_cat_label((kdown_cat_t)i)[0] != '\0');
    }

    for (int i = 0; i < PRIV_COUNT; i++) {
        kdown_privacy_mode_t pm;
        assert(kdown_privacy_parse(kdown_privacy_key((kdown_privacy_mode_t)i), &pm));
        assert((int)pm == i);
        assert(kdown_privacy_label((kdown_privacy_mode_t)i)[0] != '\0');
    }
    assert(!kdown_privacy_parse("vpn", NULL));
}

static void test_rules_and_routing(void) {
    kdown_settings_t s;
    rules_default_settings(&s, "/home/tester");

    char dir[KDOWN_MAX_PATH];
    char lbl[KDOWN_MAX_RULE_LABEL];

    /* Built-in category defaults */
    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "report.pdf", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Documents") == 0);
    assert(strcmp(lbl, "Documents") == 0);

    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "ubuntu-24.04.ISO", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Downloads/Programs") == 0);
    assert(strcmp(lbl, "Programs") == 0);

    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "linux-6.12.tar.gz", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Downloads/Archives") == 0);
    assert(strcmp(lbl, "Archives") == 0);

    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "pkg-1.0.pkg.tar.zst", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Downloads/Programs") == 0);
    assert(strcmp(lbl, "Programs") == 0);

    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "photo.WEBP", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Pictures") == 0);

    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "song.flac", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Music") == 0);

    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "unknown.xyz", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Downloads") == 0);
    assert(strcmp(lbl, "Default") == 0);

    /* yt-dlp media routing */
    rules_resolve_dir(&s, DL_KIND_MEDIA, QUAL_1080P, NULL, "https://example.com/v",
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Videos") == 0);
    assert(strcmp(lbl, "Video") == 0);

    rules_resolve_dir(&s, DL_KIND_MEDIA, QUAL_AUDIO, NULL, "https://example.com/v",
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Music") == 0);
    assert(strcmp(lbl, "Audio") == 0);

    /* Custom extension rules override categories & longest suffix wins */
    assert(rules_set_ext_rule(&s, ".PDF", "/home/tester/Documents/PDF"));
    assert(rules_set_ext_rule(&s, "gz", "/home/tester/Downloads/Gzip"));
    assert(rules_set_ext_rule(&s, ".tar.gz", "/home/tester/Downloads/Tarballs"));
    assert(s.ext_rule_count == 3);

    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "Thesis.PDF", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Documents/PDF") == 0);
    assert(strcmp(lbl, ".pdf rule") == 0);

    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "src.tar.gz", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Downloads/Tarballs") == 0);
    assert(strcmp(lbl, ".tar.gz rule") == 0);

    rules_resolve_dir(&s, DL_KIND_FILE, QUAL_BEST, "log.gz", NULL,
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Downloads/Gzip") == 0);

    /* Update existing rule in place + remove */
    assert(rules_set_ext_rule(&s, "pdf", "/home/tester/PDFs"));
    assert(s.ext_rule_count == 3);
    assert(rules_remove_ext_rule(&s, 0));
    assert(s.ext_rule_count == 2);

    /* Kind auto-detection */
    assert(rules_detect_kind(&s, "https://example.com/book.pdf", NULL, "auto") == DL_KIND_FILE);
    assert(rules_detect_kind(&s, "https://example.com/app.AppImage?v=1", NULL, NULL) == DL_KIND_FILE);
    assert(rules_detect_kind(&s, "https://www.youtube.com/watch?v=abc", NULL, "auto") == DL_KIND_MEDIA);
    assert(rules_detect_kind(&s, "https://cdn.example.com/stream.m3u8", NULL, "auto") == DL_KIND_MEDIA);
    assert(rules_detect_kind(&s, "https://example.com/page.html", NULL, "auto") == DL_KIND_MEDIA);
    assert(rules_detect_kind(&s, "https://example.com/download?id=9", "archive.zip", "auto") == DL_KIND_FILE);
    assert(rules_detect_kind(&s, "https://example.com/dl", NULL, "file") == DL_KIND_FILE);
    assert(rules_detect_kind(&s, "https://example.com/video.mp4", NULL, "media") == DL_KIND_MEDIA);

    /* Filename sanitization & URL extraction */
    char fname[KDOWN_MAX_TITLE];
    rules_sanitize_filename("../../etc/passwd", fname, sizeof(fname));
    assert(strcmp(fname, "passwd") == 0);
    rules_sanitize_filename("..hidden\x01\x1f file.pdf", fname, sizeof(fname));
    assert(strcmp(fname, "hidden file.pdf") == 0);
    rules_sanitize_filename("...", fname, sizeof(fname));
    assert(strcmp(fname, "download.bin") == 0);
    rules_filename_from_url("https://example.com/files/My%20Report%202026.pdf?token=1",
                            fname, sizeof(fname));
    assert(strcmp(fname, "My Report 2026.pdf") == 0);

    /* Normalize ext rejects traversal */
    char ext[KDOWN_MAX_EXT];
    assert(rules_normalize_ext("  .Tar.GZ  ", ext, sizeof(ext)) && strcmp(ext, "tar.gz") == 0);
    assert(!rules_normalize_ext("../pdf", ext, sizeof(ext)));
    assert(!rules_normalize_ext("a..b", ext, sizeof(ext)));
    assert(!rules_normalize_ext("", ext, sizeof(ext)));

    /* Filename stem/extension splitting (protects extension during rename) */
    char stem[KDOWN_MAX_TITLE];
    char suf[KDOWN_MAX_EXT + 2];
    rules_split_filename_ext(&s, "report.pdf", stem, sizeof(stem), suf, sizeof(suf));
    assert(strcmp(stem, "report") == 0 && strcmp(suf, ".pdf") == 0);
    rules_split_filename_ext(&s, "linux-6.12.tar.gz", stem, sizeof(stem), suf, sizeof(suf));
    assert(strcmp(stem, "linux-6.12") == 0 && strcmp(suf, ".tar.gz") == 0);
    rules_split_filename_ext(&s, "pkg-1.0.pkg.tar.zst", stem, sizeof(stem), suf, sizeof(suf));
    assert(strcmp(stem, "pkg-1.0") == 0 && strcmp(suf, ".pkg.tar.zst") == 0);
    rules_split_filename_ext(&s, "MyApp.AppImage", stem, sizeof(stem), suf, sizeof(suf));
    assert(strcmp(stem, "MyApp") == 0 && strcmp(suf, ".AppImage") == 0);
    rules_split_filename_ext(&s, ".bashrc", stem, sizeof(stem), suf, sizeof(suf));
    assert(strcmp(stem, ".bashrc") == 0 && strcmp(suf, "") == 0);
    rules_split_filename_ext(&s, "Makefile", stem, sizeof(stem), suf, sizeof(suf));
    assert(strcmp(stem, "Makefile") == 0 && strcmp(suf, "") == 0);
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
        "[privacy]\n"
        "mode = \"proxy\"\n"
        "tor_proxy = \"socks5h://127.0.0.1:9150\"\n"
        "proxy_url = \"socks5h://127.0.0.1:1080\"\n"
        "doh_url = \"https://dns.quad9.net/dns-query\"\n"
        "https_only = true\n"
        "strict_privacy = true\n"
        "[categories]\n"
        "documents = \"/tmp/Docs\"\n"
        "video = \"/tmp/Vids\"\n"
        "[extensions]\n"
        "pdf = \"/tmp/Docs/PDF\"\n"
        "\"tar.gz\" = \"/tmp/Archives/Tar\"\n"
        "[other]\n"
        "max_concurrent = 1\n";

    assert(config_parse_buf(toml, strlen(toml), &cfg));
    assert(strcmp(cfg.download_dir, "/tmp/kdown test # not comment") == 0);
    assert(cfg.default_quality == QUAL_720P);
    assert(cfg.max_concurrent == 8); /* Clamped */
    assert(cfg.file_dialog == false);
    assert(cfg.settings.privacy.mode == PRIV_PROXY);
    assert(strcmp(cfg.settings.privacy.tor_proxy, "socks5h://127.0.0.1:9150") == 0);
    assert(strcmp(cfg.settings.privacy.proxy_url, "socks5h://127.0.0.1:1080") == 0);
    assert(cfg.settings.privacy.https_only == true);
    assert(cfg.settings.privacy.strict_privacy == true);
    assert(strcmp(cfg.settings.cat_dirs[CAT_DOCUMENTS], "/tmp/Docs") == 0);
    assert(strcmp(cfg.settings.cat_dirs[CAT_VIDEO], "/tmp/Vids") == 0);
    assert(cfg.settings.ext_rule_count == 2);
    assert(strcmp(cfg.settings.ext_rules[0].ext, "pdf") == 0);
    assert(strcmp(cfg.settings.ext_rules[1].ext, "tar.gz") == 0);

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
    assert(cfg2.settings.privacy.mode == PRIV_PROXY);
    assert(strcmp(cfg2.settings.privacy.proxy_url, "socks5h://127.0.0.1:1080") == 0);
    assert(strcmp(cfg2.settings.cat_dirs[CAT_DOCUMENTS], "/tmp/Docs") == 0);
    assert(cfg2.settings.ext_rule_count == 2);
    assert(strcmp(cfg2.settings.ext_rules[1].ext, "tar.gz") == 0);
    assert(strcmp(cfg2.settings.ext_rules[1].dir, "/tmp/Archives/Tar") == 0);

    /* Backwards compatibility with legacy [options]-only config */
    kdown_config_t legacy;
    config_default(&legacy);
    const char *old_toml = "[options]\ndownload_dir = \"/tmp/old\"\nmax_concurrent = 3\n";
    assert(config_parse_buf(old_toml, strlen(old_toml), &legacy));
    assert(strcmp(legacy.download_dir, "/tmp/old") == 0);
    assert(strcmp(legacy.settings.cat_dirs[CAT_DEFAULT], "/tmp/old") == 0);
    assert(legacy.settings.privacy.https_only == true);
    assert(legacy.settings.privacy.strict_privacy == true);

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

    assert(!config_mkdir_p(NULL));
    assert(!config_mkdir_p(""));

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

static void test_curl_progress_and_part_cleanup(void) {
    kdown_dl_t dl;
    memset(&dl, 0, sizeof(dl));

    /* curl 8.24 known length (12 columns) */
    assert(dl_parse_curl_line(
        " 45  3.00M  45  1.37M   0      0  1.37M      0   00:02   00:01   00:01  1.37M", &dl));
    assert(fabsf(dl.percent - 45.0f) < 0.01f);
    assert(strcmp(dl.size_str, "3.00M") == 0);
    assert(strcmp(dl.speed_str, "1.37M/s") == 0);
    assert(strcmp(dl.eta_str, "00:01") == 0);

    /* curl 8.24 blank Time Left (11 columns) */
    assert(dl_parse_curl_line(
        " 87  3.00M  87  2.62M   0      0  1.30M      0   00:02   00:02          1.30M", &dl));
    assert(fabsf(dl.percent - 87.0f) < 0.01f);
    assert(strcmp(dl.speed_str, "1.30M/s") == 0);
    assert(dl.eta_str[0] == '\0');

    /* curl 8.24 unknown Content-Length (10 columns: %Total=100, %Recv=0) */
    assert(dl_parse_curl_line(
        "100  1.37M   0  1.37M   0      0  1.25M      0           00:01          1.25M", &dl));
    assert(dl.percent == 0.0f);
    assert(strcmp(dl.size_str, "1.37M") == 0);
    assert(strcmp(dl.speed_str, "1.25M/s") == 0);

    /* Classic curl --:--:-- format */
    assert(dl_parse_curl_line(
        " 60 10.0M   60  6.0M    0     0   500k      0  0:00:20  0:00:12  0:00:08  512k", &dl));
    assert(fabsf(dl.percent - 60.0f) < 0.01f);
    assert(strcmp(dl.speed_str, "512k/s") == 0);
    assert(strcmp(dl.eta_str, "0:00:08") == 0);

    /* Curl error line */
    assert(dl_parse_curl_line("curl: (22) The requested URL returned error: 404", &dl));
    assert(strstr(dl.err_msg, "404") != NULL);

    /* Header lines are ignored */
    assert(!dl_parse_curl_line("  % Total    % Received % Xferd  Average Speed", &dl));

    /* Atomic finalize + collision auto-suffixing + cleanup */
    char dir[] = "/tmp/kdown-part-XXXXXX";
    assert(mkdtemp(dir) != NULL);

    char part1[KDOWN_MAX_PATH];
    assert(dl_make_part_path(dir, "archive.tar.gz", 1, part1, sizeof(part1)));
    FILE *f1 = fopen(part1, "w");
    assert(f1 != NULL);
    fputs("payload1", f1);
    fclose(f1);

    char final1[KDOWN_MAX_TITLE];
    assert(dl_finalize_part_file(part1, dir, "archive.tar.gz", final1, sizeof(final1)));
    assert(strcmp(final1, "archive.tar.gz") == 0);
    struct stat st;
    assert(lstat(part1, &st) != 0); /* part file gone */

    /* Second download with same filename gets " (1).tar.gz" */
    char part2[KDOWN_MAX_PATH];
    assert(dl_make_part_path(dir, "archive.tar.gz", 2, part2, sizeof(part2)));
    FILE *f2 = fopen(part2, "w");
    assert(f2 != NULL);
    fputs("payload2", f2);
    fclose(f2);
    char final2[KDOWN_MAX_TITLE];
    assert(dl_finalize_part_file(part2, dir, "archive.tar.gz", final2, sizeof(final2)));
    assert(strcmp(final2, "archive (1).tar.gz") == 0);

    /* .kdown-tmp-* recursive cleanup + safety guard */
    char tdir[KDOWN_MAX_PATH];
    snprintf(tdir, sizeof(tdir), "%s/.kdown-tmp-99", dir);
    char tsub[KDOWN_MAX_PATH + 16];
    snprintf(tsub, sizeof(tsub), "%s/nested", tdir);
    assert(config_mkdir_p(tsub));
    char tfile[KDOWN_MAX_PATH + 32];
    snprintf(tfile, sizeof(tfile), "%s/frag.part", tsub);
    FILE *tf = fopen(tfile, "w");
    assert(tf != NULL);
    fputs("frag", tf);
    fclose(tf);

    assert(!dl_rm_rf_temp_dir(dir)); /* Guard refuses non-.kdown-tmp-* path */
    assert(dl_rm_rf_temp_dir(tdir));
    assert(lstat(tdir, &st) != 0); /* Completely removed */

    /* Cleanup test dir */
    char p_rm[KDOWN_MAX_PATH];
    snprintf(p_rm, sizeof(p_rm), "%s/archive.tar.gz", dir);
    unlink(p_rm);
    snprintf(p_rm, sizeof(p_rm), "%s/archive (1).tar.gz", dir);
    unlink(p_rm);
    rmdir(dir);
}

static void test_live_curl_cancel_zero_garbage(void) {
    /* Start a local listening socket that accepts a connection and stalls,
     * launch curl against it (with https_only=false, mode=doh for local test),
     * cancel mid-flight, and verify ZERO .kdown.part files remain! */
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(lfd >= 0);
    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    assert(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    assert(listen(lfd, 4) == 0);
    socklen_t slen = sizeof(sa);
    assert(getsockname(lfd, (struct sockaddr *)&sa, &slen) == 0);
    uint16_t port = ntohs(sa.sin_port);

    pid_t srv_pid = fork();
    assert(srv_pid >= 0);
    if (srv_pid == 0) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd >= 0) {
            const char *hdr =
                "HTTP/1.1 200 OK\r\n"
                "Content-Length: 50000000\r\n"
                "Content-Type: application/octet-stream\r\n\r\n"
                "PARTIAL_DATA_BYTES";
            ssize_t u = write(cfd, hdr, strlen(hdr));
            (void)u;
            sleep(10);
            close(cfd);
        }
        close(lfd);
        _exit(0);
    }
    close(lfd);

    char dir[] = "/tmp/kdown-cancel-XXXXXX";
    assert(mkdtemp(dir) != NULL);

    kdown_privacy_t priv;
    memset(&priv, 0, sizeof(priv));
    priv.mode = PRIV_DOH;
    priv.https_only = false;
    priv.strict_privacy = false;

    kdown_dl_t dl;
    memset(&dl, 0, sizeof(dl));
    dl.id = 7;
    dl.kind = DL_KIND_FILE;
    dl.pipe_fd = -1;
    snprintf(dl.url, sizeof(dl.url), "http://127.0.0.1:%u/big.iso", (unsigned)port);
    snprintf(dl.filename, sizeof(dl.filename), "big.iso");
    snprintf(dl.dest_dir, sizeof(dl.dest_dir), "%s", dir);

    assert(dl_curl_start(&dl, &priv));
    assert(dl.status == DL_RUNNING);
    assert(dl.part_path[0] != '\0');

    /* Wait briefly for curl to connect and create the .kdown.part file */
    usleep(120000);
    dl_curl_cancel(&dl);
    assert(dl.status == DL_CANCELLED);
    assert(dl.part_path[0] == '\0');

    /* Verify destination directory is 100% empty (zero .kdown.part or other leftovers) */
    DIR *d = opendir(dir);
    assert(d != NULL);
    int entries = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            entries++;
        }
    }
    closedir(d);
    assert(entries == 0);

    kill(srv_pid, SIGTERM);
    waitpid(srv_pid, NULL, 0);
    rmdir(dir);
}

static void test_privacy_fail_closed(void) {
    assert(dl_is_https_url("https://example.com/file.pdf"));
    assert(!dl_is_https_url("http://example.com/file.pdf"));

    char norm[128];
    dl_ensure_socks5h("socks5://127.0.0.1:9050", norm, sizeof(norm));
    assert(strcmp(norm, "socks5h://127.0.0.1:9050") == 0);
    dl_ensure_socks5h("socks5h://127.0.0.1:9050", norm, sizeof(norm));
    assert(strcmp(norm, "socks5h://127.0.0.1:9050") == 0);

    char host[128];
    uint16_t port = 0;
    assert(dl_parse_proxy_host_port("socks5h://127.0.0.1:9050", host, sizeof(host), &port));
    assert(strcmp(host, "127.0.0.1") == 0 && port == 9050);
    assert(dl_parse_proxy_host_port("socks5h://[::1]:9050", host, sizeof(host), &port));
    assert(strcmp(host, "::1") == 0 && port == 9050);
    assert(dl_parse_proxy_host_port("http://user:pass@127.0.0.1:8080/", host, sizeof(host), &port));
    assert(strcmp(host, "127.0.0.1") == 0 && port == 8080);
    assert(!dl_parse_proxy_host_port("socks5h://127.0.0.1:99999", host, sizeof(host), &port));
    assert(!dl_parse_proxy_host_port("socks5h://127.0.0.1", host, sizeof(host), &port));

    /* Find an unused local port by binding & closing immediately */
    int tmpfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(tmpfd >= 0);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    assert(bind(tmpfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    socklen_t slen = sizeof(sa);
    assert(getsockname(tmpfd, (struct sockaddr *)&sa, &slen) == 0);
    uint16_t closed_port = ntohs(sa.sin_port);
    close(tmpfd);

    kdown_privacy_t priv;
    memset(&priv, 0, sizeof(priv));
    priv.mode = PRIV_TOR;
    snprintf(priv.tor_proxy, sizeof(priv.tor_proxy), "socks5h://127.0.0.1:%u", (unsigned)closed_port);
    snprintf(priv.doh_url, sizeof(priv.doh_url), "https://dns.quad9.net/dns-query");
    priv.https_only = true;
    priv.strict_privacy = true;

    char p_out[KDOWN_MAX_URL];
    char err[KDOWN_MAX_TITLE];
    bool use_proxy = false;

    /* 1. https_only rejects http:// */
    assert(!dl_privacy_validate(&priv, "http://example.com/a.pdf",
                                p_out, sizeof(p_out), &use_proxy, err, sizeof(err)));
    assert(strstr(err, "HTTPS-only") != NULL);

    /* 2. strict_privacy fails closed when Tor/proxy port is unreachable */
    assert(!dl_privacy_validate(&priv, "https://example.com/a.pdf",
                                p_out, sizeof(p_out), &use_proxy, err, sizeof(err)));
    assert(strstr(err, "unreachable") != NULL);

    /* 3. Reachable proxy succeeds and upgrades socks5:// -> socks5h:// */
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(lfd >= 0);
    sa.sin_port = 0;
    assert(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    assert(listen(lfd, 2) == 0);
    slen = sizeof(sa);
    assert(getsockname(lfd, (struct sockaddr *)&sa, &slen) == 0);
    uint16_t open_port = ntohs(sa.sin_port);

    priv.mode = PRIV_PROXY;
    snprintf(priv.proxy_url, sizeof(priv.proxy_url), "socks5://127.0.0.1:%u", (unsigned)open_port);
    assert(dl_privacy_validate(&priv, "https://example.com/a.pdf",
                               p_out, sizeof(p_out), &use_proxy, err, sizeof(err)));
    assert(use_proxy == true);
    assert(strncmp(p_out, "socks5h://127.0.0.1:", 20) == 0);
    close(lfd);

    /* 4. DoH mode allows https:// without proxy */
    priv.mode = PRIV_DOH;
    assert(dl_privacy_validate(&priv, "https://example.com/a.pdf",
                               p_out, sizeof(p_out), &use_proxy, err, sizeof(err)));
    assert(use_proxy == false);
}

static void test_ytdlp_parsers(void) {
    assert(ytdlp_is_valid_url("https://example.com/watch?v=123"));
    assert(ytdlp_is_valid_url("http://example.org/video.mp4"));
    assert(!ytdlp_is_valid_url("javascript:alert(1)"));
    assert(!ytdlp_is_valid_url("blob:https://example.com/123"));
    assert(!ytdlp_is_valid_url("--exec=evil"));
    assert(!ytdlp_is_valid_url("https://example.com/a b"));
    assert(!ytdlp_is_valid_url(""));

    assert(strstr(ytdlp_format_for_quality(QUAL_1080P, true), "1080") != NULL);
    assert(strstr(ytdlp_format_for_quality(QUAL_720P, false), "720") != NULL);
    assert(strstr(ytdlp_format_for_quality(QUAL_AUDIO, true), "ba") != NULL);

    kdown_candidate_t c;
    const char *pline =
        "KDOWN_ITEM\tBig Buck Bunny\thttps://example.com/v1\tNA\t09:56\t1920x1080\tv1";
    assert(ytdlp_parse_probe_line(pline, "https://example.com/page", &c));
    assert(strcmp(c.title, "Big Buck Bunny") == 0);
    assert(strcmp(c.url, "https://example.com/v1") == 0);
    assert(strcmp(c.duration, "09:56") == 0);
    assert(strcmp(c.format_summary, "1920x1080") == 0);
    assert(c.source == CAND_SRC_YTDLP);

    const char *pline2 = "KDOWN_ITEM\tNA\tNA\tNA\tNA\tNA\tclip42";
    assert(ytdlp_parse_probe_line(pline2, "https://example.com/page", &c));
    assert(strcmp(c.title, "clip42") == 0);
    assert(strcmp(c.url, "https://example.com/page") == 0);

    assert(!ytdlp_parse_probe_line("WARNING: something", "https://example.com/p", &c));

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
    assert(strcmp(dl_na.speed_str, "1.71MiB/s") == 0);
    assert(strcmp(dl_na.eta_str, "00:00") == 0);

    assert(ytdlp_parse_progress_line(
        "[download]  88.2% of ~ 50.0MiB at  3.10MiB/s ETA 00:02", &dl));
    assert(fabsf(dl.percent - 88.2f) < 0.01f);
    assert(ytdlp_parse_progress_line(
        "[download] Destination: /home/user/Downloads/my_video.mp4", &dl));
    assert(strcmp(dl.filename, "my_video.mp4") == 0);
    assert(ytdlp_parse_progress_line(
        "[Merger] Merging formats into \"/home/user/Downloads/merged.mkv\"", &dl));
    assert(strcmp(dl.filename, "merged.mkv") == 0);
    assert(ytdlp_parse_progress_line("ERROR: Video unavailable", &dl));
    assert(strcmp(dl.err_msg, "Video unavailable") == 0);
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

    kdown_candidate_t c2 = {0};
    snprintf(c2.url, sizeof(c2.url), "https://example.com/1");
    snprintf(c2.title, sizeof(c2.title), "Real Title");
    c2.source = CAND_SRC_YTDLP;
    c2.selected = false;
    assert(!kdown_state_add_candidate(&st, &c2));
    assert(st.cand_count == 1);
    assert(strcmp(st.cands[0].title, "Real Title") == 0);
    assert(st.cands[0].selected == true);

    assert(kdown_state_add_download(&st, "https://example.com/a", "A", "/tmp", QUAL_BEST));
    kdown_dl_t *fdl = kdown_state_add_file_download(
        &st, "https://example.com/spec.pdf", "spec.pdf", "/tmp/pdf", ".pdf rule");
    assert(fdl != NULL && fdl->kind == DL_KIND_FILE && strcmp(fdl->filename, "spec.pdf") == 0);
    assert(kdown_state_add_download(&st, "https://example.com/c", "C", "/tmp", QUAL_AUDIO));
    st.dl_sel = 2;
    kdown_state_remove_download(&st, 0);
    assert(st.dl_count == 2);
    assert(st.dl_sel == 1);
    assert(strcmp(st.dls[st.dl_sel].title, "C") == 0);

    kdown_state_free(&st);
}

static void test_native_messaging_and_ipc(void) {
    const char *json =
        "{\"url\":\"https://example.com/docs/spec.pdf\","
        "\"title\":\"Spec Doc\","
        "\"filename\":\"spec-v2.pdf\","
        "\"kind\":\"file\","
        "\"extra\":{\"nested\":[1,true,null,-3.5e2]},"
        "\"media\":[\"https://example.com/docs/spec.pdf\","
        "\"https://cdn.example.com/clip.mp4\","
        "\"blob:https://example.com/bad\"]}";

    ipc_native_msg_t msg;
    assert(ipc_parse_native_json(json, strlen(json), &msg));
    assert(strcmp(msg.url, "https://example.com/docs/spec.pdf") == 0);
    assert(strcmp(msg.filename, "spec-v2.pdf") == 0);
    assert(strcmp(msg.kind, "file") == 0);
    assert(msg.media_count == 1);
    assert(strcmp(msg.media[0], "https://cdn.example.com/clip.mp4") == 0);

    /* ADD2 wire protocol format + parse round-trip */
    char cmd[IPC_CLIENT_BUF_SIZE];
    size_t clen = 0;
    assert(ipc_format_add_cmd(&msg, cmd, sizeof(cmd), &clen));
    bool is_raise = false;
    ipc_native_msg_t decoded;
    assert(ipc_parse_line(cmd, &is_raise, &decoded));
    assert(!is_raise);
    assert(strcmp(decoded.kind, "file") == 0);
    assert(strcmp(decoded.url, msg.url) == 0);
    assert(strcmp(decoded.filename, "spec-v2.pdf") == 0);
    assert(strcmp(decoded.title, "Spec Doc") == 0);
    assert(decoded.media_count == 1);

    /* Legacy ADD line still parses cleanly */
    assert(ipc_parse_line("ADD\thttps://example.com/v\tLegacy Title\n", &is_raise, &decoded));
    assert(!is_raise && strcmp(decoded.url, "https://example.com/v") == 0);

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

    const char *p1 = "ADD2\tfile\thttps://examp";
    const char *p2 = "le.com/doc.pdf\tdoc.pdf\tMy Doc";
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
    assert(kbit_picker_decode_uri("file:///home/user/My%20Videos/", out, sizeof(out)));
    assert(strcmp(out, "/home/user/My Videos") == 0);
    assert(kbit_picker_decode_uri("file://localhost/tmp/a%2Bb", out, sizeof(out)));
    assert(strcmp(out, "/tmp/a+b") == 0);
    assert(kbit_picker_decode_uri("/tmp/plain_dir/", out, sizeof(out)));
    assert(strcmp(out, "/tmp/plain_dir") == 0);
    assert(kbit_picker_decode_uri("/", out, sizeof(out)));
    assert(strcmp(out, "/") == 0);
    assert(!kbit_picker_decode_uri("-", out, sizeof(out)));
    assert(!kbit_picker_decode_uri("  -  \n", out, sizeof(out)));
    assert(!kbit_picker_decode_uri("file:///tmp/bad%00nul", out, sizeof(out)));
    assert(!kbit_picker_decode_uri("", out, sizeof(out)));
}

static void test_ui_render_and_hit_test(void) {
    const int w = 780, h = 500;
    uint32_t *px = calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    assert(px != NULL);

    kdown_state_t st;
    kdown_state_init(&st);
    kdown_state_set_download_dir(&st, "/home/user/Downloads");
    assert(rules_set_ext_rule(&st.settings, "pdf", "/home/user/Documents/PDF"));
    assert(rules_set_ext_rule(&st.settings, "iso", "/home/user/Downloads/ISO"));

    /* Empty downloads + top bar privacy badge & settings button hits */
    st.privacy_proxy_ok = true;
    ui_render(px, w, h, w, 1, &st);
    bool found_priv = false, found_set = false;
    for (int x = 0; x < w; x += 4) {
        kdown_hit_t hit = ui_hit_test(w, h, 1, &st, x, 16);
        if (hit.kind == HIT_PRIVACY_BADGE) found_priv = true;
        if (hit.kind == HIT_SETTINGS_BTN)  found_set = true;
    }
    assert(found_priv);
    assert(found_set);

    /* Mixed media + direct file downloads */
    kdown_dl_t *dl1 = kdown_state_add_download(&st, "https://example.com/v",
                                               "Sample Video", "/home/user/Videos", QUAL_1080P);
    dl1->status = DL_RUNNING;
    dl1->percent = 55.0f;
    snprintf(dl1->speed_str, sizeof(dl1->speed_str), "3.2MiB/s");
    snprintf(dl1->eta_str, sizeof(dl1->eta_str), "00:15");
    kdown_dl_t *dl2 = kdown_state_add_file_download(&st, "https://example.com/arch.iso",
                                                    "arch.iso", "/home/user/Downloads/ISO",
                                                    ".iso rule");
    dl2->status = DL_CANCELLED;
    ui_render(px, w, h, w, 1, &st);
    ui_render(px, w, h, w, 2, &st);

    /* Probing mode */
    st.mode = MODE_PROBING;
    snprintf(st.probe_url, sizeof(st.probe_url), "https://example.com/watch?v=1");
    ui_render(px, w, h, w, 1, &st);

    /* Media picker mode + hit testing */
    st.mode = MODE_PICKER;
    st.picker_kind = DL_KIND_MEDIA;
    kdown_candidate_t c = {0};
    snprintf(c.url, sizeof(c.url), "https://example.com/v1");
    snprintf(c.title, sizeof(c.title), "Candidate 1");
    snprintf(c.dest_dir, sizeof(c.dest_dir), "/home/user/Videos");
    snprintf(c.rule_label, sizeof(c.rule_label), "Video");
    snprintf(c.duration, sizeof(c.duration), "05:10");
    c.kind = DL_KIND_MEDIA;
    c.selected = true;
    assert(kdown_state_add_candidate(&st, &c));
    ui_render(px, w, h, w, 1, &st);

    bool found_pill = false, found_cand = false, found_btn = false, found_pdir = false;
    for (int y = 0; y < h; y += 6) {
        for (int x = 0; x < w; x += 10) {
            kdown_hit_t hit = ui_hit_test(w, h, 1, &st, x, y);
            if (hit.kind == HIT_QUALITY_PILL) found_pill = true;
            if (hit.kind == HIT_CAND_ROW && hit.index == 0) found_cand = true;
            if (hit.kind == HIT_DOWNLOAD_BTN) found_btn = true;
            if (hit.kind == HIT_PICKER_DIR_BTN) found_pdir = true;
        }
    }
    assert(found_pill && found_cand && found_btn && found_pdir);

    /* File confirmation picker mode */
    kdown_state_clear_candidates(&st);
    st.picker_kind = DL_KIND_FILE;
    c.kind = DL_KIND_FILE;
    c.source = CAND_SRC_FILE;
    snprintf(c.filename, sizeof(c.filename), "manual.pdf");
    snprintf(c.dest_dir, sizeof(c.dest_dir), "/home/user/Documents/PDF");
    snprintf(c.rule_label, sizeof(c.rule_label), ".pdf rule");
    assert(kdown_state_add_candidate(&st, &c));
    ui_render(px, w, h, w, 1, &st);

    /* Settings mode + hit testing */
    st.mode = MODE_SETTINGS;
    st.settings_sel = SET_ROW_EXT_BASE;
    st.settings_scroll = 0;
    ui_render(px, w, h, w, 1, &st);
    bool found_srow = false;
    for (int y = 0; y < h; y += 6) {
        for (int x = 0; x < w; x += 10) {
            kdown_hit_t hit = ui_hit_test(w, h, 1, &st, x, y);
            if (hit.kind == HIT_SETTINGS_ROW) found_srow = true;
        }
    }
    assert(found_srow);
    assert(ui_visible_rows(h, 1, MODE_SETTINGS) >= 1);

    /* Inline edit rendering */
    st.edit_target = EDIT_SET_NEW_EXT;
    snprintf(st.edit_prompt, sizeof(st.edit_prompt), "Extension:");
    snprintf(st.edit_buf, sizeof(st.edit_buf), ".iso");
    ui_render(px, w, h, w, 1, &st);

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
    assert(waitpid(pid, NULL, WNOHANG) < 0);
}

static void test_tor_manager_parse_and_lifecycle(void) {
    assert(tor_mgr_is_loopback_host("127.0.0.1"));
    assert(tor_mgr_is_loopback_host("localhost"));
    assert(tor_mgr_is_loopback_host("LOCALHOST"));
    assert(tor_mgr_is_loopback_host("::1"));
    assert(!tor_mgr_is_loopback_host("192.168.1.10"));
    assert(!tor_mgr_is_loopback_host("example.com"));
    assert(!tor_mgr_is_loopback_host(""));
    assert(!tor_mgr_is_loopback_host(NULL));

    int pct = -1;
    bool ready = false;
    char err[128] = {0};

    assert(tor_mgr_parse_line(
        "Dec 18 14:48:33.000 [notice] Bootstrapped 45% (requesting_descriptors): Asking",
        &pct, &ready, err, sizeof(err)));
    assert(pct == 45 && !ready);

    assert(tor_mgr_parse_line(
        "Dec 18 14:48:35.000 [notice] Bootstrapped 100% (done): Done",
        &pct, &ready, err, sizeof(err)));
    assert(pct == 100 && ready);

    assert(tor_mgr_parse_line(
        "Dec 18 14:48:35.000 [err] Binding failed: Address already in use",
        &pct, &ready, err, sizeof(err)));
    assert(strcmp(err, "Binding failed: Address already in use") == 0);

    assert(!tor_mgr_parse_line(
        "Dec 18 14:48:33.000 [notice] Opened Socks listener connection",
        &pct, &ready, err, sizeof(err)));

    /* Live spawn + mode-switch clean termination check */
    if (ytdlp_has_binary("tor")) {
        char tmpdir[] = "/tmp/kdown-tor-unit-XXXXXX";
        assert(mkdtemp(tmpdir) != NULL);

        const char *old_xdg = getenv("XDG_CACHE_HOME");
        char saved_xdg[KDOWN_MAX_PATH] = {0};
        if (old_xdg) snprintf(saved_xdg, sizeof(saved_xdg), "%s", old_xdg);
        assert(setenv("XDG_CACHE_HOME", tmpdir, 1) == 0);

        kdown_tor_t tor;
        tor_mgr_init(&tor);

        kdown_privacy_t priv;
        memset(&priv, 0, sizeof(priv));
        priv.mode = PRIV_TOR;
        snprintf(priv.tor_proxy, sizeof(priv.tor_proxy), "socks5h://127.0.0.1:19155");
        priv.https_only = true;
        priv.strict_privacy = true;

        assert(tor_mgr_sync(&tor, &priv));
        assert(tor.pid > 0);
        assert(tor.pipe_fd >= 0);
        assert(tor_mgr_is_starting(&tor));
        pid_t child_pid = tor.pid;
        assert(kill(child_pid, 0) == 0);

        /* Switching away from Tor mode must immediately stop and reap the child */
        priv.mode = PRIV_DOH;
        assert(!tor_mgr_sync(&tor, &priv));
        assert(tor.pid == 0);
        assert(tor.pipe_fd < 0);
        assert(kill(child_pid, 0) != 0);

        if (old_xdg) {
            setenv("XDG_CACHE_HOME", saved_xdg, 1);
        } else {
            unsetenv("XDG_CACHE_HOME");
        }

        /* Best-effort cleanup of temp cache dir */
        char cmd[KDOWN_MAX_PATH + 32];
        snprintf(cmd, sizeof(cmd), "%s/kdown/tor", tmpdir);
        /* Remove files inside tmpdir safely using simple unlink/rmdir or system */
        char sub[KDOWN_MAX_PATH + 32];
        snprintf(sub, sizeof(sub), "%s/kdown", tmpdir);
        DIR *d = opendir(cmd);
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
                char f[KDOWN_MAX_PATH + 320];
                snprintf(f, sizeof(f), "%s/%s", cmd, ent->d_name);
                unlink(f);
            }
            closedir(d);
        }
        rmdir(cmd);
        rmdir(sub);
        rmdir(tmpdir);
    }
}

typedef struct {
    kdown_state_t *st;
    kdown_hit_t last_hit;
} kbit_test_ctx_t;

static void draw_for_kbit_test(kbit_ui_t *ui, void *user) {
    kbit_test_ctx_t *ctx = (kbit_test_ctx_t *)user;
    kdown_hit_t h = { .kind = HIT_NONE, .index = -1 };
    ui_draw(ui, ctx->st, &h);
    if (h.kind != HIT_NONE) {
        ctx->last_hit = h;
    }
}

static void assert_no_lint_issues(const kbit_ui_t *ui) {
    kbit_lint_issue_t issues[32];
    int n = kbit_test_lint(ui, issues, 32);
    if (n > 0) {
        for (int i = 0; i < n && i < 32; i++) {
            fprintf(stderr, "LINT[%d] kind=%d a=%s b=%s: %s\n",
                    i, (int)issues[i].kind, issues[i].id_a, issues[i].id_b, issues[i].detail);
        }
    }
    assert(n == 0);
}

static void test_kbit_headless_ui_and_lint(void) {
    kbit_test_t t;
    assert(kbit_test_init(&t, KDOWN_DEFAULT_W, KDOWN_DEFAULT_H, 1));

    kdown_state_t st;
    kdown_state_init(&st);
    kdown_state_set_download_dir(&st, "/home/user/Downloads");
    assert(rules_set_ext_rule(&st.settings, "pdf", "/home/user/Documents/PDF"));
    assert(rules_set_ext_rule(&st.settings, "iso", "/home/user/Downloads/ISO"));
    st.privacy_proxy_ok = true;

    kbit_test_ctx_t ctx = { .st = &st, .last_hit = { .kind = HIT_NONE, .index = -1 } };

    /* 1. Empty downloads mode */
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    assert(kbit_test_find(&t, "privacy_badge") != NULL);
    const kbit_node_t *set_btn = kbit_test_find(&t, "btn_settings");
    assert(set_btn != NULL);
    assert(set_btn->rect.x + set_btn->rect.w == KDOWN_DEFAULT_W - 14);
    assert(kbit_test_find(&t, "dir_bar") == NULL);
    assert(kbit_test_find(&t, "edit_top_dir") == NULL);

    /* Click privacy badge and settings button by ID */
    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "privacy_badge", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_PRIVACY_BADGE);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_settings", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_SETTINGS_BTN);

    /* 2. Populated downloads mode + PNG snapshot check */
    kdown_dl_t *dl1 = kdown_state_add_download(&st, "https://example.com/v",
                                               "Sample Video", "/home/user/Videos", QUAL_1080P);
    dl1->status = DL_RUNNING;
    dl1->percent = 62.5f;
    snprintf(dl1->speed_str, sizeof(dl1->speed_str), "4.1MiB/s");
    snprintf(dl1->eta_str, sizeof(dl1->eta_str), "00:12");
    kdown_dl_t *dl2 = kdown_state_add_file_download(&st, "https://example.com/arch.iso",
                                                    "arch.iso", "/home/user/Downloads/ISO",
                                                    ".iso rule");
    dl2->status = DL_DONE;
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    assert(kbit_test_find(&t, "dl_row_0") != NULL);
    assert(kbit_test_find(&t, "dl_row_1") != NULL);

    char json[16384];
    size_t jlen = kbit_test_tree_json(&t.ui, json, sizeof(json));
    assert(jlen > 50);
    assert(strstr(json, "\"privacy_badge\"") != NULL);
    assert(strstr(json, "\"dl_row_0\"") != NULL);

    char snap_path[128];
    snprintf(snap_path, sizeof(snap_path), "/tmp/kdown-test-snap-%ld.png", (long)getpid());
    assert(kbit_png_write(snap_path, t.px, t.w, t.h, t.w));
    FILE *fp = fopen(snap_path, "rb");
    assert(fp != NULL);
    uint8_t magic[8];
    assert(fread(magic, 1, 8, fp) == 8);
    fclose(fp);
    assert(magic[0] == 137 && magic[1] == 'P' && magic[2] == 'N' && magic[3] == 'G');
    unlink(snap_path);

    /* 3. Probing mode */
    st.mode = MODE_PROBING;
    snprintf(st.probe_url, sizeof(st.probe_url), "https://example.com/watch?v=42");
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_cancel", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_CANCEL_BTN);

    /* 4. Media picker mode */
    st.mode = MODE_PICKER;
    st.picker_kind = DL_KIND_MEDIA;
    kdown_candidate_t c = {0};
    snprintf(c.url, sizeof(c.url), "https://example.com/v1");
    snprintf(c.title, sizeof(c.title), "Candidate Video");
    snprintf(c.dest_dir, sizeof(c.dest_dir), "/home/user/Videos");
    snprintf(c.rule_label, sizeof(c.rule_label), "Video");
    snprintf(c.duration, sizeof(c.duration), "08:30");
    c.kind = DL_KIND_MEDIA;
    c.selected = true;
    assert(kdown_state_add_candidate(&st, &c));
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "qual_pill_4", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_QUALITY_PILL && ctx.last_hit.index == QUAL_720P);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_picker_name", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_PICKER_NAME_BTN);

    st.edit_target = EDIT_PICKER_NAME;
    snprintf(st.edit_buf, sizeof(st.edit_buf), "custom_video");
    snprintf(st.edit_suffix, sizeof(st.edit_suffix), ".mp4");
    kbit_ui_clear_focus(&t.ui);
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    assert(kbit_test_find(&t, "edit_picker_name") != NULL);
    /* Also verify omitted locked_suffix (unknown container ext) renders cleanly */
    st.edit_suffix[0] = '\0';
    kbit_ui_clear_focus(&t.ui);
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    assert(kbit_test_find(&t, "edit_picker_name") != NULL);
    st.edit_target = EDIT_NONE;
    st.edit_suffix[0] = '\0';
    kbit_ui_clear_focus(&t.ui);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_download", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_DOWNLOAD_BTN);

    /* 5. File confirmation picker mode */
    kdown_state_clear_candidates(&st);
    st.picker_kind = DL_KIND_FILE;
    c.kind = DL_KIND_FILE;
    c.source = CAND_SRC_FILE;
    snprintf(c.filename, sizeof(c.filename), "report.pdf");
    snprintf(c.dest_dir, sizeof(c.dest_dir), "/home/user/Documents/PDF");
    snprintf(c.rule_label, sizeof(c.rule_label), ".pdf rule");
    assert(kdown_state_add_candidate(&st, &c));
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_picker_name", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_PICKER_NAME_BTN);

    st.edit_target = EDIT_PICKER_NAME;
    snprintf(st.edit_buf, sizeof(st.edit_buf), "renamed_report");
    snprintf(st.edit_suffix, sizeof(st.edit_suffix), ".pdf");
    kbit_ui_clear_focus(&t.ui);
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    assert(kbit_test_find(&t, "edit_picker_name") != NULL);
    st.edit_target = EDIT_NONE;
    st.edit_suffix[0] = '\0';
    kbit_ui_clear_focus(&t.ui);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_picker_dir", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_PICKER_DIR_BTN);

    /* 6. Settings mode (scrolled so extension rules & [x] delete buttons are visible) */
    st.mode = MODE_SETTINGS;
    st.settings_sel = SET_ROW_EXT_BASE;
    st.settings_scroll = SET_ROW_CAT_BASE;
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "set_del_0", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_SETTINGS_DEL_BTN && ctx.last_hit.index == 0);

    /* 7. Settings inline edit mode */
    st.edit_target = EDIT_SET_NEW_EXT;
    snprintf(st.edit_prompt, sizeof(st.edit_prompt), "Ext: ");
    snprintf(st.edit_buf, sizeof(st.edit_buf), ".epub");
    kbit_ui_clear_focus(&t.ui);
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);

    kdown_state_free(&st);
    kbit_test_free(&t);
}

typedef struct {
    char clip[2048];
    char primary[2048];
} mock_clip_t;

static bool mock_clip_read(void *user, char *buf, size_t cap, size_t *out_len) {
    mock_clip_t *mc = (mock_clip_t *)user;
    size_t n = strlen(mc->clip);
    if (n >= cap) n = cap - 1;
    memcpy(buf, mc->clip, n);
    buf[n] = '\0';
    if (out_len) *out_len = n;
    return n > 0;
}

static bool mock_clip_write(void *user, const char *utf8) {
    mock_clip_t *mc = (mock_clip_t *)user;
    snprintf(mc->clip, sizeof(mc->clip), "%s", utf8 ? utf8 : "");
    return true;
}

static bool mock_primary_write(void *user, const char *utf8) {
    mock_clip_t *mc = (mock_clip_t *)user;
    snprintf(mc->primary, sizeof(mc->primary), "%s", utf8 ? utf8 : "");
    return true;
}

static void test_kbit_v03_drag_select_scroll_and_dirty(void) {
    kbit_test_t t;
    assert(kbit_test_init(&t, KDOWN_DEFAULT_W, KDOWN_DEFAULT_H, 1));
    mock_clip_t mc;
    memset(&mc, 0, sizeof(mc));
    kbit_ui_set_clipboard(&t.ui, mock_clip_read, mock_clip_write, &mc);
    kbit_ui_set_primary_cb(&t.ui, NULL, mock_primary_write, &mc);

    kdown_state_t st;
    kdown_state_init(&st);
    kdown_state_set_download_dir(&st, "/home/user/Downloads");
    st.privacy_proxy_ok = true;
    kbit_test_ctx_t ctx = { .st = &st, .last_hit = { .kind = HIT_NONE, .index = -1 } };

    /* 1. kbit_ui_mouse_move dirty flag over empty background vs widget */
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    const kbit_node_t *set_btn = kbit_test_find(&t, "btn_settings");
    assert(set_btn != NULL);
    /* Move onto empty area once to enter, then move inside empty area => false */
    assert(kbit_ui_mouse_move(&t.ui, 400, 300));
    assert(!kbit_ui_mouse_move(&t.ui, 410, 305));
    /* Entering settings button => true; moving inside same button => false */
    int bx = set_btn->rect.x + set_btn->rect.w / 2;
    int by = set_btn->rect.y + set_btn->rect.h / 2;
    assert(kbit_ui_mouse_move(&t.ui, bx, by));
    assert(!kbit_ui_mouse_move(&t.ui, bx + 2, by + 1));

    /* 2. Drag-to-select & copy in edit_picker_name (locked .pdf suffix preserved) */
    st.mode = MODE_PICKER;
    st.picker_kind = DL_KIND_FILE;
    kdown_candidate_t c;
    memset(&c, 0, sizeof(c));
    c.kind = DL_KIND_FILE;
    c.source = CAND_SRC_FILE;
    c.selected = true;
    snprintf(c.url, sizeof(c.url), "https://example.org/files/annual-report.pdf");
    snprintf(c.filename, sizeof(c.filename), "annual-report.pdf");
    snprintf(c.dest_dir, sizeof(c.dest_dir), "/home/user/Documents/PDF");
    snprintf(c.rule_label, sizeof(c.rule_label), ".pdf rule");
    assert(kdown_state_add_candidate(&st, &c));

    st.edit_target = EDIT_PICKER_NAME;
    snprintf(st.edit_buf, sizeof(st.edit_buf), "annual-report");
    snprintf(st.edit_suffix, sizeof(st.edit_suffix), ".pdf");
    kbit_ui_clear_focus(&t.ui);
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);

    const kbit_node_t *ed = kbit_test_find(&t, "edit_picker_name");
    assert(ed != NULL);
    /* inner text starts at ed->rect.x + 8 (pad_x=8) */
    int ix = ed->rect.x + 8;
    int iy = ed->rect.y + ed->rect.h / 2;
    /* Drag across "annual" (first 6 chars * 8px = 48px) */
    kbit_test_drag_xy(&t, ix, iy, ix + 6 * 8, iy, 6, draw_for_kbit_test, &ctx);
    kbit_test_key(&t, 'c', KBIT_MOD_CTRL, draw_for_kbit_test, &ctx);
    assert(strcmp(mc.clip, "annual") == 0);
    assert(strcmp(st.edit_suffix, ".pdf") == 0);

    /* Double-click on "report" (around char 9) and replace by typing */
    mc.clip[0] = '\0';
    kbit_test_dblclick_xy(&t, ix + 9 * 8 + 4, iy, draw_for_kbit_test, &ctx);
    kbit_test_key(&t, 'c', KBIT_MOD_CTRL, draw_for_kbit_test, &ctx);
    assert(strcmp(mc.clip, "report") == 0);
    kbit_test_type(&t, "summary", draw_for_kbit_test, &ctx);
    assert(strcmp(st.edit_buf, "annual-summary") == 0);

    /* Enter emits HIT_EDIT_SUBMIT; Escape emits HIT_EDIT_CANCEL */
    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    kbit_test_key(&t, KBIT_KEY_RETURN, 0, draw_for_kbit_test, &ctx);
    assert(ctx.last_hit.kind == HIT_EDIT_SUBMIT);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    kbit_test_key(&t, KBIT_KEY_ESCAPE, 0, draw_for_kbit_test, &ctx);
    assert(ctx.last_hit.kind == HIT_EDIT_CANCEL);

    st.edit_target = EDIT_NONE;
    st.edit_suffix[0] = '\0';
    kbit_ui_clear_focus(&t.ui);

    /* 3. Drag-to-select & copy on selectable read-only URL label */
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    const kbit_node_t *url_node = kbit_test_find(&t, "file_url");
    assert(url_node != NULL);
    mc.clip[0] = '\0';
    kbit_test_drag_xy(&t, url_node->rect.x, url_node->rect.y + url_node->rect.h / 2,
                      url_node->rect.x + 8 * 8, url_node->rect.y + url_node->rect.h / 2,
                      4, draw_for_kbit_test, &ctx);
    kbit_test_key(&t, 'c', KBIT_MOD_CTRL, draw_for_kbit_test, &ctx);
    assert(strcmp(mc.clip, "https://") == 0);

    /* 4. Interactive scrollbar thumb drag & wheel scroll on dl_list */
    st.mode = MODE_DOWNLOADS;
    for (int i = 0; i < 20; i++) {
        char u[64], ti[64];
        snprintf(u, sizeof(u), "https://example.org/file_%d.bin", i);
        snprintf(ti, sizeof(ti), "Item %d", i);
        kdown_dl_t *dl = kdown_state_add_file_download(&st, u, ti,
                                                       "/home/user/Downloads", "");
        assert(dl != NULL);
        if (i == 0) {
            dl->status = DL_ERROR;
            snprintf(dl->err_msg, sizeof(dl->err_msg), "HTTP 404 Not Found");
        }
    }
    kbit_ui_clear_focus(&t.ui);
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);

    /* Selectable error message in dl_meta_0 */
    const kbit_node_t *err_node = kbit_test_find(&t, "dl_meta_0");
    assert(err_node != NULL);
    mc.clip[0] = '\0';
    kbit_test_drag_xy(&t, err_node->rect.x, err_node->rect.y + err_node->rect.h / 2,
                      err_node->rect.x + 15 * 8, err_node->rect.y + err_node->rect.h / 2,
                      4, draw_for_kbit_test, &ctx);
    kbit_test_key(&t, 'c', KBIT_MOD_CTRL, draw_for_kbit_test, &ctx);
    assert(strstr(mc.clip, "Error: HTTP 404") != NULL);

    /* Wheel scroll down */
    assert(st.dl_scroll_px == 0);
    assert(kbit_test_scroll(&t, "dl_list", 2.0, draw_for_kbit_test, &ctx));
    assert(st.dl_scroll_px > 0);
    int after_wheel = st.dl_scroll_px;

    /* Scrollbar thumb drag further down (compute current thumb center from scroll_px) */
    const kbit_node_t *dl_list = kbit_test_find(&t, "dl_list");
    assert(dl_list != NULL);
    int sb_x = dl_list->rect.x + dl_list->rect.w - 3;
    int total_h = 20 * 58;
    int view_h = dl_list->rect.h;
    int trk_y = dl_list->rect.y + 2;
    int trk_h = view_h - 4;
    int thm_h = (int)(((int64_t)trk_h * view_h) / total_h);
    int max_scr = total_h - view_h;
    int thm_y = trk_y + (int)(((int64_t)(trk_h - thm_h) * after_wheel) / max_scr);
    int y_bot = dl_list->rect.y + view_h - 20;
    kbit_test_drag_xy(&t, sb_x, thm_y + thm_h / 2, sb_x, y_bot, 6, draw_for_kbit_test, &ctx);
    assert(st.dl_scroll_px > after_wheel);

    /* Track click above thumb jumps up */
    int after_drag = st.dl_scroll_px;
    kbit_test_click_xy(&t, sb_x, dl_list->rect.y + 6, draw_for_kbit_test, &ctx);
    assert(st.dl_scroll_px < after_drag);

    /* 5. MODE_SETTINGS scrollbar thumb drag + selectable URL copy */
    st.mode = MODE_SETTINGS;
    snprintf(st.settings.privacy.proxy_url, sizeof(st.settings.privacy.proxy_url),
             "socks5h://127.0.0.1:9050");
    assert(rules_set_ext_rule(&st.settings, "pdf", "/home/user/Documents/PDF"));
    assert(rules_set_ext_rule(&st.settings, "iso", "/home/user/Downloads/ISO"));
    assert(rules_set_ext_rule(&st.settings, "epub", "/home/user/Books"));
    assert(rules_set_ext_rule(&st.settings, "mkv", "/home/user/Videos"));
    assert(rules_set_ext_rule(&st.settings, "flac", "/home/user/Music"));
    st.settings_scroll = 0;
    st.settings_scroll_px = 0;
    kbit_ui_clear_focus(&t.ui);
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);

    const kbit_node_t *proxy_val = kbit_test_find(&t, "set_val_3");
    assert(proxy_val != NULL);
    mc.clip[0] = '\0';
    kbit_test_drag_xy(&t, proxy_val->rect.x, proxy_val->rect.y + proxy_val->rect.h / 2,
                      proxy_val->rect.x + 9 * 8, proxy_val->rect.y + proxy_val->rect.h / 2,
                      4, draw_for_kbit_test, &ctx);
    kbit_test_key(&t, 'c', KBIT_MOD_CTRL, draw_for_kbit_test, &ctx);
    assert(strcmp(mc.clip, "socks5h:/") == 0);

    assert(kbit_test_scroll(&t, NULL, 2.0, draw_for_kbit_test, &ctx));
    assert(st.settings_scroll_px > 0);
    int set_after_wheel = st.settings_scroll_px;
    /* Drag settings scrollbar thumb down */
    int set_sb_x = KDOWN_DEFAULT_W - 3;
    int set_top_y = 32 + 34;
    int set_view_h = KDOWN_DEFAULT_H - 24 - set_top_y;
    int set_total_h = 3 * 24 + (int)kdown_settings_row_count(&st) * 30;
    int set_trk_y = set_top_y + 2;
    int set_trk_h = set_view_h - 4;
    int set_thm_h = (int)(((int64_t)set_trk_h * set_view_h) / set_total_h);
    int set_max_scr = set_total_h - set_view_h;
    int set_thm_y = set_trk_y + (int)(((int64_t)(set_trk_h - set_thm_h) * set_after_wheel) / set_max_scr);
    kbit_test_drag_xy(&t, set_sb_x, set_thm_y + set_thm_h / 2,
                      set_sb_x, set_top_y + set_view_h - 10, 6,
                      draw_for_kbit_test, &ctx);
    assert(st.settings_scroll_px > set_after_wheel);

    kdown_state_free(&st);
    kbit_test_free(&t);
}

static void test_quality_filtering_and_video_rename_suffix(void) {
    /* 1. Probe parsing for height & ext (8-field + legacy 6-field + fallback) */
    kdown_candidate_t c720;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tClip 720\thttps://example.com/720\tNA\t03:10\t1280x720\tid720\t720\tmp4",
        "https://example.com/page", &c720));
    assert(c720.max_height == 720);
    assert(strcmp(c720.ext, "mp4") == 0);

    kdown_candidate_t c360;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tClip 360\thttps://example.com/360\tNA\t01:00\t640x360\tid360",
        "https://example.com/page", &c360));
    assert(c360.max_height == 360);
    assert(c360.ext[0] == '\0');

    kdown_candidate_t c1080;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tClip 1080\thttps://example.com/1080\tNA\t10:00\t1920x1080\tid1080\t1080\tmkv",
        "https://example.com/page", &c1080));
    assert(c1080.max_height == 1080);
    assert(strcmp(c1080.ext, "mkv") == 0);

    kdown_candidate_t caud;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tPodcast\thttps://example.com/aud\tNA\t45:00\taudio only\tidaud\tNA\tm4a",
        "https://example.com/page", &caud));
    assert(caud.max_height == 0);
    assert(ytdlp_candidate_is_audio_only(&caud));
    assert(strcmp(caud.ext, "m4a") == 0);

    kdown_candidate_t cunk;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tUnknown\thttps://example.com/u\tNA\tNA\tNA\tidu\tNA\tNA",
        "https://example.com/page", &cunk));
    assert(cunk.max_height == 0);
    assert(cunk.ext[0] == '\0');
    assert(!ytdlp_candidate_is_audio_only(&cunk));

    /* Literal placeholder ".ext" / "%(ext)s" must be rejected */
    kdown_candidate_t cbadext;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tBad\thttps://example.com/b\tNA\t01:00\t1280x720\tidb\t720\text",
        "https://example.com/page", &cbadext));
    assert(cbadext.ext[0] == '\0');
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tBad2\thttps://example.com/b2\tNA\t01:00\t1280x720\tidb2\t720\t%(ext)s",
        "https://example.com/page", &cbadext));
    assert(cbadext.ext[0] == '\0');

    /* 2. Availability filtering & clamping */
    assert(ytdlp_quality_available(QUAL_BEST, 720, false));
    assert(!ytdlp_quality_available(QUAL_1080P, 720, false));
    assert(ytdlp_quality_available(QUAL_720P, 720, false));
    assert(ytdlp_quality_available(QUAL_480P, 720, false));
    assert(ytdlp_quality_available(QUAL_AUDIO, 720, false));
    assert(ytdlp_clamp_quality(QUAL_1080P, 720, false) == QUAL_BEST);
    assert(ytdlp_clamp_quality(QUAL_720P, 720, false) == QUAL_720P);

    assert(ytdlp_quality_available(QUAL_BEST, 360, false));
    assert(!ytdlp_quality_available(QUAL_1080P, 360, false));
    assert(!ytdlp_quality_available(QUAL_720P, 360, false));
    assert(!ytdlp_quality_available(QUAL_480P, 360, false));
    assert(ytdlp_quality_available(QUAL_AUDIO, 360, false));

    /* Unknown height -> graceful fallback shows all presets */
    for (int i = 0; i < QUAL_COUNT; i++) {
        assert(ytdlp_quality_available((kdown_quality_t)i, 0, false));
    }

    /* Audio-only hides height presets */
    assert(ytdlp_quality_available(QUAL_BEST, 0, true));
    assert(ytdlp_quality_available(QUAL_AUDIO, 0, true));
    assert(!ytdlp_quality_available(QUAL_1080P, 0, true));
    assert(!ytdlp_quality_available(QUAL_720P, 0, true));
    assert(!ytdlp_quality_available(QUAL_480P, 0, true));

    /* 3. Rename suffix derivation (NEVER literal ".ext") */
    char suf[KDOWN_MAX_EXT + 2];
    ytdlp_candidate_rename_suffix(&c720, QUAL_BEST, suf, sizeof(suf));
    assert(strcmp(suf, ".mp4") == 0);
    ytdlp_candidate_rename_suffix(&c720, QUAL_720P, suf, sizeof(suf));
    assert(strcmp(suf, ".mp4") == 0);
    /* Lower cap than max_height may pick another container -> omit suffix */
    ytdlp_candidate_rename_suffix(&c1080, QUAL_BEST, suf, sizeof(suf));
    assert(strcmp(suf, ".mkv") == 0);
    ytdlp_candidate_rename_suffix(&c1080, QUAL_720P, suf, sizeof(suf));
    assert(suf[0] == '\0');
    /* Video in Audio mode -> omit suffix (never .mp4 or .ext) */
    ytdlp_candidate_rename_suffix(&c720, QUAL_AUDIO, suf, sizeof(suf));
    assert(suf[0] == '\0');
    /* Audio-only candidate keeps its real audio extension */
    ytdlp_candidate_rename_suffix(&caud, QUAL_AUDIO, suf, sizeof(suf));
    assert(strcmp(suf, ".m4a") == 0);
    /* Unknown ext omits suffix (never .ext) */
    ytdlp_candidate_rename_suffix(&cunk, QUAL_BEST, suf, sizeof(suf));
    assert(suf[0] == '\0');
    ytdlp_candidate_rename_suffix(&cbadext, QUAL_BEST, suf, sizeof(suf));
    assert(suf[0] == '\0');
    /* Direct DOM video URL infers real extension; m3u8 manifest does not */
    kdown_candidate_t cdom = {0};
    cdom.kind = DL_KIND_MEDIA;
    cdom.source = CAND_SRC_DOM;
    snprintf(cdom.url, sizeof(cdom.url), "https://cdn.example.com/clip.webm");
    ytdlp_candidate_rename_suffix(&cdom, QUAL_BEST, suf, sizeof(suf));
    assert(strcmp(suf, ".webm") == 0);
    ytdlp_candidate_rename_suffix(&cdom, QUAL_480P, suf, sizeof(suf));
    assert(strcmp(suf, ".webm") == 0);
    snprintf(cdom.url, sizeof(cdom.url), "https://cdn.example.com/stream.m3u8");
    ytdlp_candidate_rename_suffix(&cdom, QUAL_BEST, suf, sizeof(suf));
    assert(suf[0] == '\0');

    /* 4. Multi-candidate picker max_height resolution */
    kdown_state_t st;
    kdown_state_init(&st);
    st.mode = MODE_PICKER;
    st.picker_kind = DL_KIND_MEDIA;
    c720.selected = true;
    c1080.selected = false;
    kdown_state_add_candidate(&st, &c720);
    kdown_state_add_candidate(&st, &c1080);

    bool audio_only = false;
    assert(ytdlp_picker_max_height(&st, &audio_only) == 720 && !audio_only);

    /* Selecting 1080p candidate raises effective max height */
    st.cands[1].selected = true;
    assert(ytdlp_picker_max_height(&st, &audio_only) == 1080 && !audio_only);

    /* Adding & selecting an unknown-height candidate falls back to 0 (all presets) */
    cunk.selected = true;
    kdown_state_add_candidate(&st, &cunk);
    assert(ytdlp_picker_max_height(&st, &audio_only) == 0 && !audio_only);

    /* 5. Headless UI verification: 720p picker hides 1080p pill and stays lint-clean */
    kbit_test_t t;
    assert(kbit_test_init(&t, KDOWN_DEFAULT_W, KDOWN_DEFAULT_H, 1));
    kdown_state_clear_candidates(&st);
    c720.selected = true;
    kdown_state_add_candidate(&st, &c720);
    st.quality = QUAL_1080P; /* Simulate default_quality=1080p from config */

    kbit_test_ctx_t ctx = { .st = &st, .last_hit = { .kind = HIT_NONE, .index = -1 } };
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    assert(kbit_test_find(&t, "qual_pill_0") != NULL); /* Best */
    assert(kbit_test_find(&t, "qual_pill_1") == NULL); /* 4K MUST NOT appear */
    assert(kbit_test_find(&t, "qual_pill_2") == NULL); /* 1440p MUST NOT appear */
    assert(kbit_test_find(&t, "qual_pill_3") == NULL); /* 1080p MUST NOT appear */
    assert(kbit_test_find(&t, "qual_pill_4") != NULL); /* 720p */
    assert(kbit_test_find(&t, "qual_pill_5") != NULL); /* 480p */
    assert(kbit_test_find(&t, "mode_pills_0") != NULL); /* Video mode */
    assert(kbit_test_find(&t, "mode_pills_1") != NULL); /* Audio only mode */

    /* Audio-only picker switches to Audio mode with no video height pills */
    kdown_state_clear_candidates(&st);
    caud.selected = true;
    kdown_state_add_candidate(&st, &caud);
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    assert(kbit_test_find(&t, "mode_pills_0") != NULL);
    assert(kbit_test_find(&t, "mode_pills_1") != NULL);
    assert(kbit_test_find(&t, "qual_pill_0") == NULL);
    assert(kbit_test_find(&t, "qual_pill_1") == NULL);
    assert(kbit_test_find(&t, "qual_pill_2") == NULL);
    assert(kbit_test_find(&t, "qual_pill_3") == NULL);
    assert(kbit_test_find(&t, "qual_pill_4") == NULL);
    assert(kbit_test_find(&t, "qual_pill_5") == NULL);

    /* Unknown-height picker falls back to showing all video quality pills */
    kdown_state_clear_candidates(&st);
    cunk.selected = true;
    kdown_state_add_candidate(&st, &cunk);
    st.quality = QUAL_BEST;
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    for (int i = 0; i < QUAL_AUDIO; i++) {
        char id[24];
        snprintf(id, sizeof(id), "qual_pill_%d", i);
        assert(kbit_test_find(&t, id) != NULL);
    }

    kbit_test_free(&t);
    kdown_state_free(&st);
}

static bool argv_contains(const ytdlp_argv_t *a, const char *needle) {
    for (int i = 0; i < a->argc; i++) {
        if (a->argv[i] && strcmp(a->argv[i], needle) == 0) return true;
    }
    return false;
}

static bool argv_has_pair(const ytdlp_argv_t *a, const char *flag, const char *val) {
    for (int i = 0; i + 1 < a->argc; i++) {
        if (a->argv[i] && strcmp(a->argv[i], flag) == 0 &&
            a->argv[i + 1] && strcmp(a->argv[i + 1], val) == 0) {
            return true;
        }
    }
    return false;
}

static void test_picker_upgrade_formats_opts_and_snapshots(void) {
    /* 1. Extended probe parsing (11 fields + legacy 6/8 field backwards compat) */
    kdown_candidate_t c4k;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tBig Buck Bunny 4K\thttps://example.com/4k\tNA\t09:56\t3840x2160\tid4k\t2160\twebm\t60.0\tav01.0.12M.08\t157286400",
        "https://example.com/page", &c4k));
    assert(c4k.max_height == 2160);
    assert(strcmp(c4k.ext, "webm") == 0);
    assert(c4k.fps == 60);
    assert(strcmp(c4k.codec, "AV1") == 0);
    assert(c4k.filesize_bytes == 157286400ULL);
    assert(strcmp(c4k.size_str, "150.0 MiB") == 0);

    char detail[256];
    ytdlp_format_candidate_detail(&c4k, detail, sizeof(detail));
    assert(strstr(detail, "3840x2160") != NULL);
    assert(strstr(detail, "60fps") != NULL);
    assert(strstr(detail, "AV1") != NULL);
    assert(strstr(detail, "WEBM") != NULL);
    assert(strstr(detail, "150.0 MiB") != NULL);

    kdown_candidate_t c1440;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tDemo 1440p\thttps://example.com/1440\tNA\t04:20\t2560x1440\tid1440\t1440\tmp4\t30\tavc1.640032\t41943040",
        "https://example.com/page", &c1440));
    assert(c1440.max_height == 1440);
    assert(c1440.fps == 30);
    assert(strcmp(c1440.codec, "H.264") == 0);
    assert(strcmp(c1440.size_str, "40.0 MiB") == 0);

    /* Legacy 6-field probe still parses with zeroed extended fields */
    kdown_candidate_t cleg;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tLegacy\thttps://example.com/leg\tNA\t02:00\t1280x720\tidleg",
        "https://example.com/page", &cleg));
    assert(cleg.max_height == 720);
    assert(cleg.fps == 0 && cleg.codec[0] == '\0' && cleg.size_str[0] == '\0');
    ytdlp_format_candidate_detail(&cleg, detail, sizeof(detail));
    assert(strcmp(detail, "1280x720") == 0);

    /* 2. Dynamic 4K / 1440p availability filtering */
    assert(ytdlp_quality_available(QUAL_2160P, 2160, false));
    assert(ytdlp_quality_available(QUAL_1440P, 2160, false));
    assert(!ytdlp_quality_available(QUAL_2160P, 1440, false));
    assert(ytdlp_quality_available(QUAL_1440P, 1440, false));
    assert(!ytdlp_quality_available(QUAL_1440P, 1080, false));
    assert(!ytdlp_quality_available(QUAL_2160P, 720, false));
    assert(ytdlp_clamp_quality(QUAL_2160P, 1440, false) == QUAL_BEST);

    /* 3. Rename suffix + argv generation for audio formats & video containers */
    kdown_dl_opts_t opts;
    kdown_dl_opts_default(&opts);
    char suf[KDOWN_MAX_EXT + 2];

    static const struct {
        kdown_audio_fmt_t fmt;
        const char *ext;
        const char *dot_ext;
    } afmts[] = {
        { AUD_FMT_MP3,  "mp3",  ".mp3" },
        { AUD_FMT_M4A,  "m4a",  ".m4a" },
        { AUD_FMT_OPUS, "opus", ".opus" },
        { AUD_FMT_FLAC, "flac", ".flac" },
    };
    for (size_t i = 0; i < sizeof(afmts) / sizeof(afmts[0]); i++) {
        kdown_dl_opts_default(&opts);
        opts.audio_fmt = afmts[i].fmt;
        ytdlp_candidate_rename_suffix_ex(&c4k, QUAL_AUDIO, &opts, suf, sizeof(suf));
        assert(strcmp(suf, afmts[i].dot_ext) == 0);

        kdown_dl_t dl = {0};
        dl.quality = QUAL_AUDIO;
        dl.opts = opts;
        snprintf(dl.url, sizeof(dl.url), "https://example.com/4k");
        ytdlp_argv_t cmd;
        char err[128];
        assert(ytdlp_build_dl_argv(&dl, true, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                                   &cmd, err, sizeof(err)));
        assert(argv_contains(&cmd, "-x"));
        assert(argv_has_pair(&cmd, "--audio-format", afmts[i].ext));
        assert(!argv_contains(&cmd, "--merge-output-format"));

        /* Without ffmpeg, explicit audio transcode fails closed with clear message */
        assert(!ytdlp_build_dl_argv(&dl, false, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                                    &cmd, err, sizeof(err)));
        assert(strstr(err, "ffmpeg") != NULL);
    }

    /* Audio Orig omits -x and --audio-format */
    kdown_dl_opts_default(&opts);
    kdown_dl_t dl_orig = {0};
    dl_orig.quality = QUAL_AUDIO;
    dl_orig.opts = opts;
    snprintf(dl_orig.url, sizeof(dl_orig.url), "https://example.com/4k");
    ytdlp_argv_t cmd;
    char err[128];
    assert(ytdlp_build_dl_argv(&dl_orig, true, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(!argv_contains(&cmd, "-x"));
    assert(!argv_contains(&cmd, "--audio-format"));
    assert(ytdlp_build_dl_argv(&dl_orig, false, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));

    /* Video container selection */
    static const struct {
        kdown_video_fmt_t fmt;
        const char *ext;
        const char *dot_ext;
    } vfmts[] = {
        { VID_FMT_MP4,  "mp4",  ".mp4" },
        { VID_FMT_MKV,  "mkv",  ".mkv" },
        { VID_FMT_WEBM, "webm", ".webm" },
    };
    for (size_t i = 0; i < sizeof(vfmts) / sizeof(vfmts[0]); i++) {
        kdown_dl_opts_default(&opts);
        opts.video_fmt = vfmts[i].fmt;
        ytdlp_candidate_rename_suffix_ex(&c4k, QUAL_1080P, &opts, suf, sizeof(suf));
        assert(strcmp(suf, vfmts[i].dot_ext) == 0);

        kdown_dl_t dl = {0};
        dl.quality = QUAL_1080P;
        dl.opts = opts;
        snprintf(dl.url, sizeof(dl.url), "https://example.com/4k");
        assert(ytdlp_build_dl_argv(&dl, true, true, "socks5h://127.0.0.1:9050",
                                   "home:/tmp", "temp:/tmp/t", "out.%(ext)s",
                                   &cmd, err, sizeof(err)));
        assert(argv_has_pair(&cmd, "--merge-output-format", vfmts[i].ext));
        assert(argv_has_pair(&cmd, "--proxy", "socks5h://127.0.0.1:9050"));
        assert(argv_has_pair(&cmd, "-o", "out.%(ext)s"));

        /* Without ffmpeg, omit --merge-output-format gracefully */
        assert(ytdlp_build_dl_argv(&dl, false, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                                   &cmd, err, sizeof(err)));
        assert(!argv_contains(&cmd, "--merge-output-format"));
    }

    /* Subtitles, Metadata, Thumbnail argv generation */
    kdown_dl_opts_default(&opts);
    opts.video_fmt = VID_FMT_MP4;
    opts.sub_mode = SUB_SAVE;
    opts.embed_metadata = true;
    opts.embed_thumbnail = true;
    assert(kdown_dl_opts_active_count(&opts) == 3);
    char sum[128];
    kdown_dl_opts_summary(QUAL_1080P, &opts, sum, sizeof(sum));
    assert(strstr(sum, "1080p") != NULL && strstr(sum, "MP4") != NULL &&
           strstr(sum, "Sub:Save") != NULL && strstr(sum, "Meta") != NULL &&
           strstr(sum, "Thumb") != NULL);

    kdown_dl_t dl_sub = {0};
    dl_sub.quality = QUAL_1080P;
    dl_sub.opts = opts;
    snprintf(dl_sub.url, sizeof(dl_sub.url), "https://example.com/4k");
    assert(ytdlp_build_dl_argv(&dl_sub, true, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(argv_contains(&cmd, "--write-subs"));
    assert(argv_contains(&cmd, "--write-auto-subs"));
    assert(argv_has_pair(&cmd, "--sub-langs", "en.*,id.*"));
    assert(argv_has_pair(&cmd, "--convert-subs", "srt"));
    assert(!argv_contains(&cmd, "--embed-subs"));
    assert(argv_contains(&cmd, "--embed-metadata"));
    assert(argv_contains(&cmd, "--embed-thumbnail"));

    /* Without ffmpeg, Save keeps --write-subs but skips convert/metadata/thumbnail */
    assert(ytdlp_build_dl_argv(&dl_sub, false, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(argv_contains(&cmd, "--write-subs"));
    assert(!argv_contains(&cmd, "--convert-subs"));
    assert(!argv_contains(&cmd, "--embed-metadata"));
    assert(!argv_contains(&cmd, "--embed-thumbnail"));

    /* Embed subtitles */
    dl_sub.opts.sub_mode = SUB_EMBED;
    assert(ytdlp_build_dl_argv(&dl_sub, true, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(argv_contains(&cmd, "--embed-subs"));
    assert(!argv_contains(&cmd, "--convert-subs"));

    /* 4. Headless UI lint across narrow (760x520), default (780x500), wide (960x640), 2x HiDPI */
    kdown_state_t st;
    kdown_state_init(&st);
    kdown_state_set_download_dir(&st, "/home/user/Downloads");
    st.privacy_proxy_ok = true;
    st.has_ffmpeg = true;
    st.has_ffmpeg_checked = true;
    st.mode = MODE_PICKER;
    st.picker_kind = DL_KIND_MEDIA;
    st.quality = QUAL_1080P;
    st.dl_opts.video_fmt = VID_FMT_MP4;
    st.dl_opts.sub_mode = SUB_EMBED;
    st.dl_opts.embed_metadata = true;
    st.dl_opts.embed_thumbnail = true;

    c4k.selected = true;
    c4k.sub_known = true;
    c4k.thumb_known = true;
    c4k.has_thumbnail = true;
    assert(ytdlp_candidate_add_sub_lang(&c4k, "en", false));
    assert(ytdlp_candidate_add_sub_lang(&c4k, "id", false));
    assert(ytdlp_candidate_add_sub_lang(&c4k, "ja", true));
    c1440.selected = false;
    c1440.sub_known = true;
    c1440.thumb_known = true;
    c1440.has_thumbnail = true;
    snprintf(c4k.dest_dir, sizeof(c4k.dest_dir), "/home/user/Videos");
    snprintf(c1440.dest_dir, sizeof(c1440.dest_dir), "/home/user/Videos");
    kdown_state_add_candidate(&st, &c4k);
    kdown_state_add_candidate(&st, &c1440);

    kbit_test_ctx_t ctx = { .st = &st, .last_hit = { .kind = HIT_NONE, .index = -1 } };
    static const struct { int w, h, sc; } sizes[] = {
        { 760, 520, 1 },
        { 780, 500, 1 },
        { 960, 640, 1 },
        { 1560, 1000, 2 },
    };

    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        kbit_test_t t;
        assert(kbit_test_init(&t, sizes[s].w, sizes[s].h, sizes[s].sc));

        /* Video mode with subs */
        st.quality = QUAL_1080P;
        st.dl_opts.video_fmt = VID_FMT_MP4;
        st.has_ffmpeg = true;
        st.cands[0].selected = true;
        st.cands[1].selected = false;
        st.edit_target = EDIT_NONE;
        kbit_test_frame(&t, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&t.ui);
        assert(kbit_test_find(&t, "vfmt_pill_1") != NULL);
        assert(kbit_test_find(&t, "sub_pill_2") != NULL);
        assert(kbit_test_find(&t, "btn_sub_lang") != NULL);
        assert(kbit_test_find(&t, "btn_meta_toggle") != NULL);
        assert(kbit_test_find(&t, "btn_thumb_toggle") != NULL);
        assert(kbit_test_find(&t, "btn_select_all") != NULL);
        assert(kbit_test_find(&t, "picker_preview_lbl") != NULL);

        /* Video mode NO subs (candidate 1 only) -> no dead subtitle controls! */
        st.cands[0].selected = false;
        st.cands[1].selected = true;
        kbit_test_frame(&t, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&t.ui);
        assert(kbit_test_find(&t, "sub_pill_0") == NULL);
        assert(kbit_test_find(&t, "btn_sub_lang") == NULL);

        /* Multi-select partial subs (1/2) */
        st.cands[0].selected = true;
        st.cands[1].selected = true;
        kbit_test_frame(&t, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&t.ui);
        assert(kbit_test_find(&t, "sub_pill_0") != NULL);

        /* WebM container disables Thumb */
        st.cands[0].selected = true;
        st.cands[1].selected = false;
        st.dl_opts.video_fmt = VID_FMT_WEBM;
        kbit_test_frame(&t, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&t.ui);

        /* Audio mode -> NO subtitle controls */
        st.quality = QUAL_AUDIO;
        st.dl_opts.audio_fmt = AUD_FMT_MP3;
        kbit_test_frame(&t, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&t.ui);
        assert(kbit_test_find(&t, "afmt_pill_1") != NULL);
        assert(kbit_test_find(&t, "vfmt_pill_0") == NULL);
        assert(kbit_test_find(&t, "sub_pill_0") == NULL);
        assert(kbit_test_find(&t, "btn_sub_lang") == NULL);

        /* Missing ffmpeg -> Audio mode wraps cleanly */
        st.has_ffmpeg = false;
        kbit_test_frame(&t, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&t.ui);

        /* Inline Rename & Folder edits */
        st.has_ffmpeg = true;
        st.quality = QUAL_1080P;
        st.dl_opts.video_fmt = VID_FMT_MP4;
        st.edit_target = EDIT_PICKER_NAME;
        snprintf(st.edit_buf, sizeof(st.edit_buf), "My Video");
        snprintf(st.edit_suffix, sizeof(st.edit_suffix), ".mp4");
        kbit_test_frame(&t, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&t.ui);
        st.edit_target = EDIT_PICKER_DIR;
        snprintf(st.edit_buf, sizeof(st.edit_buf), "/home/user/Videos");
        st.edit_suffix[0] = '\0';
        kbit_test_frame(&t, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&t.ui);
        st.edit_target = EDIT_NONE;

        kbit_test_free(&t);
    }

    /* Interactive click checks on redesigned controls */
    kbit_test_t t;
    assert(kbit_test_init(&t, 960, 640, 1));
    st.has_ffmpeg = true;
    st.quality = QUAL_1080P;
    st.dl_opts.video_fmt = VID_FMT_MP4;
    st.cands[0].selected = true;
    st.cands[1].selected = false;
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "vfmt_pill_2", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_VIDEO_FMT_PILL && ctx.last_hit.index == VID_FMT_MKV);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "sub_pill_1", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_SUB_MODE_PILL && ctx.last_hit.index == SUB_SAVE);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_sub_lang", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_SUB_LANG_BTN);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_meta_toggle", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_META_TOGGLE);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_thumb_toggle", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_THUMB_TOGGLE);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_select_all", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_SELECT_ALL_BTN);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "btn_select_none", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_SELECT_NONE_BTN);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "cand_chk_0", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_CAND_CHECK && ctx.last_hit.index == 0);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "cand_row_1", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_CAND_ROW && ctx.last_hit.index == 1);

    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    assert(kbit_test_click(&t, "mode_pills_1", draw_for_kbit_test, &ctx));
    assert(ctx.last_hit.kind == HIT_MODE_PILL && ctx.last_hit.index == 1);

    /* Filter input: non-matching filter shows empty state + Clear filter button */
    snprintf(st.cand_filter, sizeof(st.cand_filter), "zzznomatch");
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    assert_no_lint_issues(&t.ui);
    assert(!kbit_ui_overflowed(&t.ui));
    assert(kbit_test_find(&t, "btn_clear_filter") != NULL);
    assert(kbit_test_click(&t, "btn_clear_filter", draw_for_kbit_test, &ctx));
    assert(st.cand_filter[0] == '\0');

    /* Missing ffmpeg prevents disabled transcode / meta / thumb / embed-subs from firing hits */
    st.has_ffmpeg = false;
    st.quality = QUAL_1080P;
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    (void)kbit_test_click(&t, "sub_pill_2", draw_for_kbit_test, &ctx);
    assert(ctx.last_hit.kind == HIT_NONE);
    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    (void)kbit_test_click(&t, "btn_meta_toggle", draw_for_kbit_test, &ctx);
    assert(ctx.last_hit.kind == HIT_NONE);
    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    (void)kbit_test_click(&t, "btn_thumb_toggle", draw_for_kbit_test, &ctx);
    assert(ctx.last_hit.kind == HIT_NONE);
    st.quality = QUAL_AUDIO;
    kbit_test_frame(&t, draw_for_kbit_test, &ctx);
    ctx.last_hit = (kdown_hit_t){ HIT_NONE, -1 };
    (void)kbit_test_click(&t, "afmt_pill_1", draw_for_kbit_test, &ctx);
    assert(ctx.last_hit.kind == HIT_NONE);

    /* Optional PNG screenshot generation for visual inspection */
    const char *snap_dir = getenv("KDOWN_SNAP_DIR");
    if (snap_dir && snap_dir[0]) {
        kbit_test_t ts;
        assert(kbit_test_init(&ts, 780, 500, 1));
        char path_subs[KDOWN_MAX_PATH];
        char path_nosubs[KDOWN_MAX_PATH];
        char path_aud[KDOWN_MAX_PATH];
        snprintf(path_subs, sizeof(path_subs), "%s/picker-video-subs.png", snap_dir);
        snprintf(path_nosubs, sizeof(path_nosubs), "%s/picker-video-nosubs.png", snap_dir);
        snprintf(path_aud, sizeof(path_aud), "%s/picker-audio-mp3.png", snap_dir);

        st.has_ffmpeg = true;
        st.quality = QUAL_1080P;
        st.dl_opts.video_fmt = VID_FMT_MP4;
        st.dl_opts.sub_mode = SUB_EMBED;
        snprintf(st.dl_opts.sub_lang, sizeof(st.dl_opts.sub_lang), "en");
        st.dl_opts.embed_metadata = true;
        st.dl_opts.embed_thumbnail = true;
        st.cands[0].selected = true;
        st.cands[1].selected = false;
        st.cand_sel = 0;
        kbit_test_frame(&ts, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&ts.ui);
        assert(kbit_png_write(path_subs, ts.px, ts.w, ts.h, ts.w));

        st.cands[0].selected = false;
        st.cands[1].selected = true;
        st.cand_sel = 1;
        kbit_test_frame(&ts, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&ts.ui);
        assert(kbit_png_write(path_nosubs, ts.px, ts.w, ts.h, ts.w));

        st.quality = QUAL_AUDIO;
        st.dl_opts.audio_fmt = AUD_FMT_MP3;
        st.dl_opts.embed_metadata = true;
        st.dl_opts.embed_thumbnail = true;
        st.cands[0].selected = true;
        st.cands[1].selected = false;
        st.cand_sel = 0;
        snprintf(st.cands[0].dest_dir, sizeof(st.cands[0].dest_dir), "/home/user/Music");
        kbit_test_frame(&ts, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&ts.ui);
        assert(kbit_png_write(path_aud, ts.px, ts.w, ts.h, ts.w));

        /* Single-video card snapshot */
        char path_single[KDOWN_MAX_PATH];
        snprintf(path_single, sizeof(path_single), "%s/picker-single-video.png", snap_dir);
        kdown_state_clear_candidates(&st);
        st.picker_kind = DL_KIND_MEDIA;
        st.quality = QUAL_1080P;
        st.dl_opts.video_fmt = VID_FMT_MP4;
        st.dl_opts.sub_mode = SUB_EMBED;
        snprintf(st.dl_opts.sub_lang, sizeof(st.dl_opts.sub_lang), "en");
        c4k.selected = true;
        snprintf(c4k.dest_dir, sizeof(c4k.dest_dir), "/home/user/Videos");
        kdown_state_add_candidate(&st, &c4k);
        st.cand_sel = 0;
        kbit_test_frame(&ts, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&ts.ui);
        assert(kbit_png_write(path_single, ts.px, ts.w, ts.h, ts.w));

        /* 10-video playlist snapshot */
        char path_pl[KDOWN_MAX_PATH];
        snprintf(path_pl, sizeof(path_pl), "%s/picker-playlist.png", snap_dir);
        for (int pi = 1; pi < 10; pi++) {
            kdown_candidate_t pc = c1440;
            snprintf(pc.url, sizeof(pc.url), "https://example.com/pl/%d", pi);
            snprintf(pc.title, sizeof(pc.title), "Episode %02d - Wayland Deep Dive", pi);
            pc.selected = (pi % 3 == 0);
            pc.max_height = (pi % 2 == 0) ? 1080 : 720;
            pc.sub_known = true;
            pc.has_manual_subs = (pi % 2 == 0);
            pc.manual_total = pc.has_manual_subs ? 1 : 0;
            kdown_state_add_candidate(&st, &pc);
        }
        st.cand_sel = 0;
        st.cand_scroll_px = 0;
        kbit_test_frame(&ts, draw_for_kbit_test, &ctx);
        assert_no_lint_issues(&ts.ui);
        assert(kbit_png_write(path_pl, ts.px, ts.w, ts.h, ts.w));
        kbit_test_free(&ts);
    }

    kbit_test_free(&t);
    kdown_state_free(&st);
}

static void test_subtitles_probe_compat_and_huge_json(void) {
    /* 1. 14-field probe line with full info & thumbnail vs flat playlist */
    kdown_candidate_t full;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tFull Vid\thttps://example.com/v1\tNA\t05:00\t1920x1080\tv1\t1080\tmp4\t30\tavc1\t1048576\t18\thttps://example.com/t.jpg\tvideo",
        "https://example.com/page", &full));
    assert(full.sub_known);
    assert(!ytdlp_candidate_has_subs(&full));
    assert(full.thumb_known && full.has_thumbnail);

    kdown_candidate_t nothumb;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tNo Thumb\thttps://example.com/v2\tNA\t03:00\t1280x720\tv2\t720\tmp4\t30\tavc1\tNA\t18\tNA\tvideo",
        "https://example.com/page", &nothumb));
    assert(nothumb.sub_known && nothumb.thumb_known && !nothumb.has_thumbnail);

    kdown_candidate_t flat;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tFlat Entry\thttps://example.com/v3\tNA\t02:00\tNA\tv3\tNA\tNA\tNA\tNA\tNA\tNA\tNA\turl",
        "https://example.com/pl", &flat));
    assert(!flat.sub_known && !flat.thumb_known);

    /* 2. Parsing manual subs, auto subs, ignoring live_chat/danmaku/empty/flag-injection */
    assert(ytdlp_parse_subs_line(
        "KDOWN_SUBS\t{\"live_chat\": [{\"ext\": \"json\"}], \"danmaku\": [{\"ext\": \"xml\"}], \"empty\": [], \"-bad\": [{\"ext\":\"vtt\"}], \"ja\": [{\"ext\": \"vtt\"}]}",
        &full));
    assert(full.has_manual_subs && !full.has_auto_subs);
    assert(full.manual_total == 1);
    assert(full.manual_lang_count == 1 && strcmp(full.manual_langs[0], "ja") == 0);

    assert(ytdlp_parse_subs_line(
        "KDOWN_AUTOSUBS\t{\"en-orig\": [{\"ext\": \"vtt\"}], \"live_chat\": [{\"ext\": \"json\"}], \"es\": [{\"ext\": \"vtt\"}]}",
        &full));
    assert(full.has_auto_subs && full.auto_total == 2);
    assert(strcmp(full.auto_langs[0], "en-orig") == 0);

    /* 3. live_chat-only video reports definitely NO subtitles */
    kdown_candidate_t live;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tStream Replay\thttps://example.com/live\tNA\t1:00:00\t1920x1080\tlv\t1080\tmp4\t30\tavc1\tNA\t22\thttps://example.com/t.jpg\tvideo",
        "https://example.com/live", &live));
    assert(ytdlp_parse_subs_line("KDOWN_SUBS\t{\"live_chat\": [{\"ext\": \"json\"}]}", &live));
    assert(ytdlp_parse_subs_line("KDOWN_AUTOSUBS\tNA", &live));
    assert(live.sub_known && !ytdlp_candidate_has_subs(&live));

    /* 4. Huge streaming JSON over a real pipe (150+ languages, > 150 KB single line) */
    int pfd[2];
    assert(pipe2(pfd, O_CLOEXEC) == 0);
    int fl = fcntl(pfd[0], F_GETFL, 0);
    assert(fl >= 0 && fcntl(pfd[0], F_SETFL, fl | O_NONBLOCK) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(pfd[0]);
        FILE *wf = fdopen(pfd[1], "w");
        fputs("KDOWN_ITEM\tHuge Subs\thttps://example.com/huge\tNA\t10:00\t1920x1080\th1\t1080\twebm\t60\tav01\t52428800\t248\thttps://example.com/t.jpg\tvideo\n", wf);
        fputs("KDOWN_SUBS\tNA\n", wf);
        fputs("KDOWN_AUTOSUBS\t{", wf);
        for (int i = 0; i < 160; i++) {
            if (i > 0) fputs(", ", wf);
            char code[16];
            if (i == 120) snprintf(code, sizeof(code), "id");
            else if (i == 135) snprintf(code, sizeof(code), "en-orig");
            else if (i == 145) snprintf(code, sizeof(code), "ja");
            else snprintf(code, sizeof(code), "x%03d", i);
            fprintf(wf, "\"%s\": [{\"ext\": \"vtt\", \"url\": \"https://example.com/", code);
            for (int k = 0; k < 25; k++) fputs("0123456789abcdef0123456789abcdef", wf);
            fputs("\"}]", wf);
        }
        fputs("}\n", wf);
        fclose(wf);
        _exit(0);
    }
    close(pfd[1]);

    kdown_state_t st;
    kdown_state_init(&st);
    ytdlp_probe_t probe;
    ytdlp_probe_init(&probe);
    probe.pid = pid;
    probe.pipe_fd = pfd[0];
    probe.active = true;
    snprintf(st.probe_url, sizeof(st.probe_url), "https://example.com/huge");

    bool finished = false;
    for (int iter = 0; iter < 500 && !finished; iter++) {
        (void)ytdlp_probe_poll(&probe, &st, &finished);
        if (!finished) usleep(1000);
    }
    assert(finished && st.cand_count == 1);
    const kdown_candidate_t *hc = &st.cands[0];
    assert(hc->sub_known && hc->has_auto_subs && !hc->has_manual_subs);
    assert(hc->auto_total == 160);
    /* Priority eviction preserved id, en-orig, and ja even though they were at index 120..145! */
    bool found_id = false, found_en = false, found_ja = false;
    for (size_t i = 0; i < hc->auto_lang_count; i++) {
        if (strcmp(hc->auto_langs[i], "id") == 0) found_id = true;
        if (strcmp(hc->auto_langs[i], "en-orig") == 0) found_en = true;
        if (strcmp(hc->auto_langs[i], "ja") == 0) found_ja = true;
    }
    assert(found_id && found_en && found_ja);

    /* 5. Effective options & argv accuracy checks */
    kdown_picker_info_t info;
    kdown_effective_opts_t eff;
    st.cands[0].selected = true;
    st.dl_opts.sub_mode = SUB_EMBED;
    st.dl_opts.embed_metadata = true;
    st.dl_opts.embed_thumbnail = true;
    st.dl_opts.video_fmt = VID_FMT_WEBM;
    ytdlp_compute_picker_info(&st, QUAL_1080P, VID_FMT_WEBM, true, &info);
    assert(info.can_subs && info.can_embed_subs && !info.can_thumb);
    assert(strcmp(info.thumb_disabled_reason, "WebM") == 0);
    ytdlp_resolve_effective_opts(QUAL_1080P, &st.dl_opts, &info, true, &eff);
    assert(eff.is_webm && !eff.embed_thumbnail);
    assert(strcmp(eff.sub_lang, "id") == 0);
    assert(eff.write_auto && !eff.write_manual);

    char sum[128];
    kdown_dl_opts_summary_eff(QUAL_1080P, &eff, sum, sizeof(sum));
    assert(strstr(sum, "Sub:Embed(id)") != NULL);
    assert(strstr(sum, "Thumb") == NULL);

    /* Language cycling: id -> en-orig -> ja -> ... -> all -> id */
    snprintf(st.dl_opts.sub_lang, sizeof(st.dl_opts.sub_lang), "%s", info.sub_langs[0]);
    ytdlp_cycle_sub_lang(&info, st.dl_opts.sub_lang, sizeof(st.dl_opts.sub_lang));
    assert(strcmp(st.dl_opts.sub_lang, info.sub_langs[1]) == 0);
    snprintf(st.dl_opts.sub_lang, sizeof(st.dl_opts.sub_lang), "%s",
             info.sub_langs[info.sub_lang_count - 1]);
    ytdlp_cycle_sub_lang(&info, st.dl_opts.sub_lang, sizeof(st.dl_opts.sub_lang));
    assert(strcmp(st.dl_opts.sub_lang, "all") == 0);
    ytdlp_cycle_sub_lang(&info, st.dl_opts.sub_lang, sizeof(st.dl_opts.sub_lang));
    assert(strcmp(st.dl_opts.sub_lang, info.sub_langs[0]) == 0);

    /* WebM embed-subs argv uses --sub-format vtt/best, NO --convert-subs srt, NO --embed-thumbnail */
    kdown_dl_t dl = {0};
    dl.quality = QUAL_1080P;
    dl.opts.video_fmt = VID_FMT_WEBM;
    dl.opts.sub_mode = SUB_EMBED;
    snprintf(dl.opts.sub_lang, sizeof(dl.opts.sub_lang), "ja");
    dl.opts.embed_thumbnail = true;
    dl.sub_known = true;
    dl.has_auto_subs = true;
    dl.has_manual_subs = false;
    dl.thumb_known = true;
    dl.has_thumbnail = true;
    snprintf(dl.url, sizeof(dl.url), "https://example.com/huge");
    ytdlp_argv_t cmd;
    char err[128];
    assert(ytdlp_build_dl_argv(&dl, true, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(!argv_contains(&cmd, "--write-subs"));
    assert(argv_contains(&cmd, "--write-auto-subs"));
    assert(argv_has_pair(&cmd, "--sub-langs", "ja"));
    assert(argv_has_pair(&cmd, "--sub-format", "vtt/best"));
    assert(argv_contains(&cmd, "--embed-subs"));
    assert(!argv_contains(&cmd, "--convert-subs"));
    assert(!argv_contains(&cmd, "--embed-thumbnail"));

    /* "all" expands safely to all,-live_chat,-danmaku */
    snprintf(dl.opts.sub_lang, sizeof(dl.opts.sub_lang), "all");
    assert(ytdlp_build_dl_argv(&dl, true, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(argv_has_pair(&cmd, "--sub-langs", "all,-live_chat,-danmaku"));

    /* No subs -> ZERO sub flags in argv even if caller left sub_mode != SUB_OFF */
    dl.has_auto_subs = false;
    dl.has_manual_subs = false;
    assert(ytdlp_build_dl_argv(&dl, true, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(!argv_contains(&cmd, "--write-subs"));
    assert(!argv_contains(&cmd, "--write-auto-subs"));
    assert(!argv_contains(&cmd, "--embed-subs"));
    assert(!argv_contains(&cmd, "--sub-langs"));

    /* Audio mode -> ZERO sub flags even if video has subs */
    dl.quality = QUAL_AUDIO;
    dl.has_manual_subs = true;
    dl.opts.sub_mode = SUB_EMBED;
    dl.opts.audio_fmt = AUD_FMT_MP3;
    assert(ytdlp_build_dl_argv(&dl, true, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(!argv_contains(&cmd, "--write-subs"));
    assert(!argv_contains(&cmd, "--embed-subs"));
    assert(!argv_contains(&cmd, "--sub-langs"));

    /* No thumbnail -> ZERO --embed-thumbnail */
    dl.quality = QUAL_1080P;
    dl.opts.video_fmt = VID_FMT_MP4;
    dl.thumb_known = true;
    dl.has_thumbnail = false;
    dl.opts.embed_thumbnail = true;
    assert(ytdlp_build_dl_argv(&dl, true, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(!argv_contains(&cmd, "--embed-thumbnail"));

    /* Candidate lang fallback when requested lang missing on candidate */
    char resolved[KDOWN_MAX_SUB_LANG_LEN];
    ytdlp_candidate_resolve_sub_lang(&full, "fr", resolved, sizeof(resolved));
    assert(strcmp(resolved, "ja") == 0);
    ytdlp_candidate_resolve_sub_lang(&full, "es", resolved, sizeof(resolved));
    assert(strcmp(resolved, "es") == 0);
    ytdlp_candidate_resolve_sub_lang(&full, "all", resolved, sizeof(resolved));
    assert(strcmp(resolved, "all") == 0);

    kdown_state_free(&st);
}

static void test_gif_routing_and_mixed_page_probe(void) {
    kdown_settings_t s;
    rules_default_settings(&s, "/home/tester");

    assert(rules_detect_kind(&s, "https://cdn.example.com/cat.gif", NULL, "media") == DL_KIND_FILE);
    assert(rules_detect_kind(&s, "https://cdn.example.com/cat.GIF?token=1", NULL, "media") == DL_KIND_FILE);
    assert(rules_detect_kind(&s, "https://cdn.example.com/blob", "anim.gif", "media") == DL_KIND_FILE);
    assert(rules_detect_kind(&s, "https://pbs.twimg.com/media/xyz?format=gif&name=orig", NULL, "media") == DL_KIND_FILE);
    assert(rules_detect_kind(&s, "https://cdn.example.com/clip.mp4", NULL, "media") == DL_KIND_MEDIA);
    assert(rules_detect_kind(&s, "https://cdn.example.com/clip.mp4?format=gif", NULL, "media") == DL_KIND_MEDIA);
    assert(rules_detect_kind(&s, "https://example.com/post.html?format=gif", NULL, "media") == DL_KIND_MEDIA);
    assert(rules_detect_kind(&s, "https://i.imgur.com/abc.gifv", NULL, "media") == DL_KIND_MEDIA);
    assert(rules_detect_kind(&s, "https://tenor.com/view/cat-1234", NULL, "media") == DL_KIND_MEDIA);

    assert(rules_is_gif_url("https://media.tenor.com/abc/tenor.gif"));
    assert(rules_is_gif_url("https://media1.giphy.com/media/xyz/giphy.mp4"));
    assert(rules_is_gif_url("https://thumbs.gfycat.com/Foo-size_restricted.gif"));
    assert(rules_is_gif_url("https://video.twimg.com/tweet_video/AbCdEf.mp4"));
    assert(rules_is_gif_url("https://i.imgur.com/abc.gifv"));
    assert(!rules_is_gif_url("https://video.twimg.com/ext_tw_video/123/pu/vid/720x1280/a.mp4"));
    assert(!rules_is_gif_url("https://example.com/blog/tenor.com-history.mp4"));
    assert(!rules_is_gif_url("https://cdn.example.com/file.gif.mp4"));

    char fn[KDOWN_MAX_TITLE];
    rules_filename_from_url("https://pbs.twimg.com/media/xyz?format=gif&name=orig", fn, sizeof(fn));
    assert(strcmp(fn, "xyz.gif") == 0);
    rules_filename_from_url("https://example.com/?format=gif", fn, sizeof(fn));
    assert(strcmp(fn, "download.bin") == 0);

    char dir[KDOWN_MAX_PATH], lbl[KDOWN_MAX_RULE_LABEL];
    rules_resolve_dir(&s, DL_KIND_MEDIA, QUAL_1080P, NULL, "https://cdn.example.com/a.gif",
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Pictures") == 0 && strcmp(lbl, "Images") == 0);
    rules_resolve_dir(&s, DL_KIND_MEDIA, QUAL_AUDIO, NULL, "https://cdn.example.com/a.gif?cid=1",
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Pictures") == 0 && strcmp(lbl, "Images") == 0);
    rules_resolve_dir(&s, DL_KIND_MEDIA, QUAL_BEST, NULL, "https://video.twimg.com/tweet_video/Abc.mp4",
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Pictures") == 0 && strcmp(lbl, "Images") == 0);
    rules_resolve_dir(&s, DL_KIND_MEDIA, QUAL_BEST, NULL, "https://i.imgur.com/abc.gifv",
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Pictures") == 0 && strcmp(lbl, "Images") == 0);

    assert(rules_set_ext_rule(&s, "gif", "/home/tester/Pictures/GIFs"));
    rules_resolve_dir(&s, DL_KIND_MEDIA, QUAL_BEST, NULL, "https://cdn.example.com/a.gif",
                      dir, sizeof(dir), lbl, sizeof(lbl));
    assert(strcmp(dir, "/home/tester/Pictures/GIFs") == 0);

    kdown_candidate_t cg;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tFunny Cat\thttps://example.com/view/cat\tNA\t00:03\t480x270\tc1\t270\tgif",
        "https://example.com/page", &cg));
    assert(ytdlp_candidate_is_gif(&cg));
    assert(strcmp(cg.ext, "gif") == 0);

    kdown_candidate_t cg2;
    assert(ytdlp_parse_probe_line(
        "KDOWN_ITEM\tCat2\thttps://example.com/page\thttps://cdn.example.com/cat.gif\t00:02\t320x240\tc2\t240\tNA",
        "https://example.com/page", &cg2));
    assert(ytdlp_candidate_is_gif(&cg2));

    kdown_dl_opts_t opts;
    kdown_dl_opts_default(&opts);
    opts.video_fmt = VID_FMT_MP4;
    char suf[KDOWN_MAX_EXT + 2];
    ytdlp_candidate_rename_suffix_ex(&cg, QUAL_1080P, &opts, suf, sizeof(suf));
    assert(strcmp(suf, ".gif") == 0);

    kdown_state_t dst;
    kdown_state_init(&dst);
    rules_default_settings(&dst.settings, "/home/tester");
    kdown_dl_t *gdl = kdown_state_add_download(
        &dst, "https://cdn.example.com/funny.gif", "funny.gif", NULL, QUAL_AUDIO);
    assert(gdl != NULL);
    assert(strcmp(gdl->dest_dir, "/home/tester/Pictures") == 0);
    assert(strcmp(gdl->rule_label, "Images") == 0);
    gdl->opts.audio_fmt = AUD_FMT_MP3;
    gdl->opts.sub_mode = SUB_EMBED;
    gdl->opts.embed_metadata = true;
    gdl->opts.embed_thumbnail = true;
    ytdlp_argv_t cmd;
    char err[128];
    assert(ytdlp_build_dl_argv(gdl, false, false, NULL, "home:/tmp", "temp:/tmp/t", "",
                               &cmd, err, sizeof(err)));
    assert(!argv_contains(&cmd, "-f"));
    assert(!argv_contains(&cmd, "-x"));
    assert(!argv_contains(&cmd, "--audio-format"));
    assert(!argv_contains(&cmd, "--merge-output-format"));
    assert(!argv_contains(&cmd, "--embed-subs"));
    assert(!argv_contains(&cmd, "--embed-metadata"));
    assert(!argv_contains(&cmd, "--embed-thumbnail"));
    kdown_state_free(&dst);

    /* Mixed-page fake yt-dlp probe polls */
    const char *cases_out[4] = {
        /* (a) 1 real video + GIF probe items + GIF extras -> ONLY real video kept */
        "KDOWN_ITEM\tReal Talk\thttps://example.com/v/real\tNA\t08:15\t1920x1080\tr1\t1080\tmp4\t30\tavc1\t52428800\t18\thttps://example.com/t.jpg\tvideo\n"
        "KDOWN_ITEM\tReact GIF\thttps://media.tenor.com/abc/react.gif\tNA\t00:02\t320x240\tg1\t240\tgif\n"
        "KDOWN_ITEM\tTweet Loop\thttps://video.twimg.com/tweet_video/Loop1.mp4\tNA\t00:03\t480x480\tg2\t480\tmp4\n",
        /* (b) 0 yt-dlp + 1 real .mp4 extra + GIF extras -> ONLY .mp4 extra kept */
        "",
        /* (c) pure GIF page -> keeps 1 candidate routed to ~/Pictures ("Images") */
        "KDOWN_ITEM\tPure GIF\thttps://media.giphy.com/media/abc/giphy.gif\tNA\t00:02\t400x300\tpg1\t300\tgif\n",
        /* (d) 0 yt-dlp + ONLY GIF extras -> drops back to MODE_DOWNLOADS */
        "",
    };

    for (int ci = 0; ci < 4; ci++) {
        int pfd[2];
        assert(pipe2(pfd, O_CLOEXEC) == 0);
        int fl = fcntl(pfd[0], F_GETFL, 0);
        assert(fl >= 0 && fcntl(pfd[0], F_SETFL, fl | O_NONBLOCK) == 0);
        pid_t pid = fork();
        assert(pid >= 0);
        if (pid == 0) {
            close(pfd[0]);
            if (cases_out[ci][0]) {
                ssize_t u = write(pfd[1], cases_out[ci], strlen(cases_out[ci]));
                (void)u;
            }
            close(pfd[1]);
            _exit(0);
        }
        close(pfd[1]);

        kdown_state_t pst;
        kdown_state_init(&pst);
        rules_default_settings(&pst.settings, "/home/tester");
        pst.mode = MODE_PROBING;
        pst.picker_kind = DL_KIND_MEDIA;
        snprintf(pst.probe_url, sizeof(pst.probe_url), "https://example.com/post");

        ytdlp_probe_t probe;
        ytdlp_probe_init(&probe);
        probe.pid = pid;
        probe.pipe_fd = pfd[0];
        probe.active = true;
        snprintf(probe.extra_urls[probe.extra_count++], KDOWN_MAX_URL,
                 "https://media.tenor.com/x/sticker.gif");
        snprintf(probe.extra_urls[probe.extra_count++], KDOWN_MAX_URL,
                 "https://video.twimg.com/tweet_video/Zzz.mp4");
        if (ci == 1) {
            snprintf(probe.extra_urls[probe.extra_count++], KDOWN_MAX_URL,
                     "https://cdn.example.com/real_video.mp4");
        }

        bool finished = false;
        for (int iter = 0; iter < 500 && !finished; iter++) {
            (void)ytdlp_probe_poll(&probe, &pst, &finished);
            if (!finished) usleep(1000);
        }
        assert(finished);

        if (ci == 0) {
            assert(pst.mode == MODE_PICKER && pst.cand_count == 1);
            assert(strcmp(pst.cands[0].url, "https://example.com/v/real") == 0);
            assert(strcmp(pst.cands[0].dest_dir, "/home/tester/Videos") == 0);
        } else if (ci == 1) {
            assert(pst.mode == MODE_PICKER && pst.cand_count == 1);
            assert(strcmp(pst.cands[0].url, "https://cdn.example.com/real_video.mp4") == 0);
        } else if (ci == 2) {
            assert(pst.mode == MODE_PICKER && pst.cand_count == 1);
            assert(strcmp(pst.cands[0].dest_dir, "/home/tester/Pictures") == 0);
            assert(strcmp(pst.cands[0].rule_label, "Images") == 0);
        } else {
            assert(pst.mode == MODE_DOWNLOADS && pst.cand_count == 0);
        }
        kdown_state_free(&pst);
    }
}

int main(void) {
    printf("Running kdown unit tests:\n");
    RUN_TEST(test_quality_and_enum_helpers);
    RUN_TEST(test_rules_and_routing);
    RUN_TEST(test_config_parse_and_roundtrip);
    RUN_TEST(test_curl_progress_and_part_cleanup);
    RUN_TEST(test_live_curl_cancel_zero_garbage);
    RUN_TEST(test_privacy_fail_closed);
    RUN_TEST(test_ytdlp_parsers);
    RUN_TEST(test_quality_filtering_and_video_rename_suffix);
    RUN_TEST(test_picker_upgrade_formats_opts_and_snapshots);
    RUN_TEST(test_subtitles_probe_compat_and_huge_json);
    RUN_TEST(test_gif_routing_and_mixed_page_probe);
    RUN_TEST(test_state_management);
    RUN_TEST(test_native_messaging_and_ipc);
    RUN_TEST(test_ipc_socket_split_writes);
    RUN_TEST(test_picker_uri_decode);
    RUN_TEST(test_ui_render_and_hit_test);
    RUN_TEST(test_kbit_headless_ui_and_lint);
    RUN_TEST(test_kbit_v03_drag_select_scroll_and_dirty);
    RUN_TEST(test_cancelled_child_reaper);
    RUN_TEST(test_tor_manager_parse_and_lifecycle);
    printf("All %d unit tests passed.\n", g_pass);
    return 0;
}
